#include "minicol/benchmark/harness.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <ostream>
#include <sstream>
#include <thread>

#include "minicol/benchmark/dataset_generator.hpp"
#include "minicol/engine.hpp"

namespace minicol {

namespace {

struct Query {
  std::string id, sql;
};

struct Variant {
  std::string name;
  QueryOptions options;
};

std::vector<Query> workload_queries() {
  return {
      {"Q1", "SELECT region, SUM(amount) AS total FROM sales GROUP BY region"},
      {"Q2", "SELECT category, COUNT(*) AS total FROM sales WHERE amount > 500 GROUP BY category"},
      {"Q3",
       "SELECT region, AVG(amount) AS avg_amount FROM sales WHERE quantity >= 3 AND cancelled = "
       "false GROUP BY region"},
      {"Q4", "SELECT COUNT(*) FROM sales WHERE amount > 1000"},
      {"Q5",
       "SELECT category, MIN(amount) AS minimum, MAX(amount) AS maximum FROM sales GROUP BY "
       "category"},
  };
}

std::vector<Query> pruning_queries(uint64_t rows) {
  const uint64_t cut = rows - rows / 10;  // last 10% of order ids
  const uint64_t lo = rows / 2, hi = lo + rows / 20;
  return {
      {"P1", "SELECT COUNT(*) FROM sales WHERE order_id > " + std::to_string(cut)},
      {"P2", "SELECT region, SUM(amount) AS total FROM sales WHERE order_id >= " +
                 std::to_string(lo) + " AND order_id < " + std::to_string(hi) + " GROUP BY region"},
  };
}

QueryOptions make_options(size_t threads, size_t batch, OptimizerOptions opt, bool row = false) {
  QueryOptions o;
  o.threads = threads;
  o.batch_size = batch;
  o.optimizer = opt;
  o.row_baseline = row;
  return o;
}

}  // namespace

std::vector<BenchRecord> run_benchmarks(const BenchConfig& cfg, std::ostream& log) {
  std::filesystem::create_directories(cfg.work_dir);
  const auto path = cfg.work_dir / ("sales_" + std::to_string(cfg.rows) + ".mcol");
  log << "generating " << cfg.rows << " rows (seed " << cfg.seed << ") -> " << path.string()
      << "\n";
  generate_sales_mcol(path, cfg.rows, cfg.row_group_size, cfg.seed);
  Engine engine(path);
  const uint64_t file_bytes = std::filesystem::file_size(path);
  log << "dataset: " << file_bytes << " bytes, " << engine.reader().row_group_count()
      << " row groups\n";

  std::vector<BenchRecord> out;
  auto run_group = [&](const std::string& comparison, const std::vector<Query>& queries,
                       const std::vector<Variant>& variants) {
    for (const auto& q : queries) {
      for (const auto& v : variants) {
        (void)engine.execute(q.sql, v.options);  // warm-up (page cache, allocator)
        std::vector<double> times;
        QueryProfile last;
        for (size_t r = 0; r < cfg.repetitions; ++r) {
          QueryResult res = engine.execute(q.sql, v.options);
          times.push_back(res.profile.total_ms);
          last = res.profile;
        }
        std::sort(times.begin(), times.end());
        BenchRecord rec;
        rec.comparison = comparison;
        rec.query_id = q.id;
        rec.query = q.sql;
        rec.variant = v.name;
        rec.rows = cfg.rows;
        rec.dataset_bytes = file_bytes;
        rec.threads = last.threads;
        rec.batch_size = v.options.batch_size;
        rec.row_groups_total = last.row_groups_total;
        rec.row_groups_skipped = last.row_groups_skipped;
        rec.bytes_read = last.bytes_read;
        rec.repetitions = times.size();
        rec.median_ms = times.size() % 2
                            ? times[times.size() / 2]
                            : (times[times.size() / 2 - 1] + times[times.size() / 2]) / 2;
        rec.min_ms = times.front();
        rec.max_ms = times.back();
        rec.rows_per_sec =
            rec.median_ms > 0 ? static_cast<double>(cfg.rows) / (rec.median_ms / 1000.0) : 0;
        char buf[160];
        std::snprintf(buf, sizeof(buf), "  %-16s %-3s %-26s median %9.3f ms\n", comparison.c_str(),
                      q.id.c_str(), v.name.c_str(), rec.median_ms);
        log << buf << std::flush;
        out.push_back(std::move(rec));
      }
    }
  };

  const size_t B = cfg.batch_size;
  const OptimizerOptions all_on;
  const auto queries = workload_queries();

  // A: row-at-a-time baseline vs columnar vectorised (both single-threaded)
  run_group("row_vs_columnar", queries,
            {{"row_baseline", make_options(1, B, OptimizerOptions::none(), true)},
             {"columnar_unoptimized", make_options(1, B, OptimizerOptions::none())},
             {"columnar_optimized", make_options(1, B, all_on)}});

  // B: thread scaling
  std::vector<Variant> scaling;
  std::vector<size_t> counts;
  for (size_t t = 1; t < cfg.threads; t *= 2) counts.push_back(t);
  counts.push_back(cfg.threads);
  for (size_t t : counts)
    scaling.push_back(
        {std::to_string(t) + "_thread" + (t > 1 ? "s" : ""), make_options(t, B, all_on)});
  run_group("threads", queries, scaling);

  // C: optimiser rules, cumulative-ish (single thread)
  OptimizerOptions proj_only{false, true, false}, pred_only{true, false, false};
  run_group("optimizer", queries,
            {{"none", make_options(1, B, OptimizerOptions::none())},
             {"projection_pushdown_only", make_options(1, B, proj_only)},
             {"predicate_pushdown_only", make_options(1, B, pred_only)},
             {"all_rules", make_options(1, B, all_on)}});

  // D: projection pushdown on vs off, everything else on
  OptimizerOptions no_proj{true, false, true};
  run_group("projection", queries,
            {{"all_columns_read", make_options(1, B, no_proj)},
             {"required_columns_only", make_options(1, B, all_on)}});

  // E: row-group pruning on vs off, on queries over the clustered order_id column
  OptimizerOptions no_prune{true, true, false};
  run_group(
      "pruning", pruning_queries(cfg.rows),
      {{"pruning_off", make_options(1, B, no_prune)}, {"pruning_on", make_options(1, B, all_on)}});

  return out;
}

namespace {
std::string csv_quote(const std::string& s) {
  std::string o = "\"";
  for (char c : s) {
    if (c == '"') o += '"';
    o += c;
  }
  return o + "\"";
}
}  // namespace

std::string benchmark_csv(const std::vector<BenchRecord>& recs) {
  std::ostringstream o;
  o << "comparison,query_id,variant,dataset_rows,dataset_bytes,query,threads,batch_size,"
       "row_groups_total,row_groups_skipped,bytes_read,repetitions,median_ms,min_ms,max_ms,rows_"
       "per_sec\n";
  for (const auto& r : recs) {
    char nums[200];
    std::snprintf(nums, sizeof(nums), "%.4f,%.4f,%.4f,%.0f", r.median_ms, r.min_ms, r.max_ms,
                  r.rows_per_sec);
    o << r.comparison << ',' << r.query_id << ',' << r.variant << ',' << r.rows << ','
      << r.dataset_bytes << ',' << csv_quote(r.query) << ',' << r.threads << ',' << r.batch_size
      << ',' << r.row_groups_total << ',' << r.row_groups_skipped << ',' << r.bytes_read << ','
      << r.repetitions << ',' << nums << '\n';
  }
  return o.str();
}

std::string benchmark_markdown(const BenchConfig& cfg, const std::vector<BenchRecord>& recs) {
  std::ostringstream o;
  o << "# MiniColumn benchmark results\n\n";
  o << "- dataset rows: " << cfg.rows << ", row group size: " << cfg.row_group_size
    << ", batch size: " << cfg.batch_size << ", seed: " << cfg.seed << "\n";
  o << "- repetitions per measurement: " << cfg.repetitions
    << " (after 1 warm-up); reported time is the **median**\n";
  o << "- hardware threads on this machine: " << std::thread::hardware_concurrency() << "\n";
#ifdef NDEBUG
  o << "- build: optimised (NDEBUG)\n";
#else
  o << "- build: **not optimised (assertions on)** - do not quote these numbers\n";
#endif
  o << "- compiler: " << __VERSION__ << "\n\n";

  std::map<std::string, std::vector<const BenchRecord*>> by_cmp;
  std::vector<std::string> order;
  for (const auto& r : recs) {
    if (!by_cmp.count(r.comparison)) order.push_back(r.comparison);
    by_cmp[r.comparison].push_back(&r);
  }
  for (const auto& name : order) {
    o << "## " << name << "\n\n";
    o << "| query | variant | threads | median ms | min ms | max ms | Mrows/s | speed-up vs first "
         "variant | row groups skipped | MB read |\n";
    o << "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|\n";
    std::map<std::string, double> baseline;
    for (const BenchRecord* r : by_cmp[name]) {
      if (!baseline.count(r->query_id)) baseline[r->query_id] = r->median_ms;
      char row[400];
      std::snprintf(row, sizeof(row),
                    "| %s | %s | %zu | %.2f | %.2f | %.2f | %.1f | %.2fx | %zu / %zu | %.1f |\n",
                    r->query_id.c_str(), r->variant.c_str(), r->threads, r->median_ms, r->min_ms,
                    r->max_ms, r->rows_per_sec / 1e6, baseline[r->query_id] / r->median_ms,
                    r->row_groups_skipped, r->row_groups_total,
                    static_cast<double>(r->bytes_read) / 1e6);
      o << row;
    }
    o << "\n";
  }
  o << "## Queries\n\n";
  std::map<std::string, std::string> seen;
  for (const auto& r : recs) seen.emplace(r.query_id, r.query);
  for (const auto& [id, sql] : seen) o << "- **" << id << "**: `" << sql << "`\n";
  return o.str();
}

}  // namespace minicol
