// minicol: command-line front end.
#include <charconv>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <thread>

#include "minicol/benchmark/dataset_generator.hpp"
#include "minicol/benchmark/harness.hpp"
#include "minicol/common/error.hpp"
#include "minicol/engine.hpp"
#include "minicol/ingestion/csv_importer.hpp"

using namespace minicol;

namespace {

constexpr const char* kUsage = R"(minicol - a small vectorised, parallel columnar query engine

usage:
  minicol import <file.csv> --output <file.mcol> [--row-group-size N] [--schema "a:int64,b:string"]
  minicol query   <file.mcol> "<SQL>" [--threads N] [--format table|csv|json] [--batch-size N]
                                       [--no-optimize] [--row-baseline]
  minicol explain <file.mcol> "<SQL>" [--analyze] [--threads N] [--no-optimize]
  minicol info    <file.mcol>
  minicol generate --rows N --output <file.mcol> [--row-group-size N] [--seed N]
  minicol benchmark [--rows N] [--threads N] [--reps N] [--out-dir DIR] [--work-dir DIR]

Queries may also start with EXPLAIN [ANALYZE]. Exit status is non-zero on any error.
)";

struct Args {
  std::vector<std::string> positional;
  std::map<std::string, std::string> options;
  std::set<std::string> flags;
};

const std::set<std::string> kFlagNames = {"analyze", "no-optimize", "row-baseline", "help"};

Args parse_args(int argc, char** argv, int first) {
  Args a;
  for (int i = first; i < argc; ++i) {
    std::string s = argv[i];
    if (s.rfind("--", 0) == 0) {
      const std::string name = s.substr(2);
      if (kFlagNames.count(name)) {
        a.flags.insert(name);
      } else {
        if (i + 1 >= argc) throw MinicolError("option --" + name + " needs a value");
        a.options[name] = argv[++i];
      }
    } else {
      a.positional.push_back(std::move(s));
    }
  }
  return a;
}

uint64_t to_uint(const std::string& s, const char* what) {
  uint64_t v = 0;
  auto r = std::from_chars(s.data(), s.data() + s.size(), v);
  if (r.ec != std::errc() || r.ptr != s.data() + s.size() || v == 0) {
    throw MinicolError(std::string("invalid value for ") + what + ": '" + s +
                       "' (expected a positive integer)");
  }
  return v;
}

std::string opt(const Args& a, const std::string& k, const std::string& def = "") {
  auto it = a.options.find(k);
  return it == a.options.end() ? def : it->second;
}

QueryOptions query_options(const Args& a) {
  QueryOptions o;
  const size_t hw = std::max(1u, std::thread::hardware_concurrency());
  o.threads = a.options.count("threads") ? to_uint(opt(a, "threads"), "--threads") : hw;
  if (a.options.count("batch-size")) o.batch_size = to_uint(opt(a, "batch-size"), "--batch-size");
  if (a.flags.count("no-optimize")) o.optimizer = OptimizerOptions::none();
  o.row_baseline = a.flags.count("row-baseline") > 0;
  return o;
}

std::string human_bytes(uint64_t b) {
  char buf[32];
  if (b >= (1u << 20))
    std::snprintf(buf, sizeof(buf), "%.2f MiB", static_cast<double>(b) / (1 << 20));
  else
    std::snprintf(buf, sizeof(buf), "%.1f KiB", static_cast<double>(b) / 1024);
  return buf;
}

int cmd_import(const Args& a) {
  if (a.positional.size() != 1 || !a.options.count("output"))
    throw MinicolError("usage: minicol import <file.csv> --output <file.mcol>");
  CsvOptions co;
  if (a.options.count("row-group-size"))
    co.row_group_size = to_uint(opt(a, "row-group-size"), "--row-group-size");
  if (a.options.count("schema")) co.schema = Schema::parse(opt(a, "schema"));
  ImportSummary s = import_csv(a.positional[0], opt(a, "output"), co);
  std::printf("rows imported : %llu\n", static_cast<unsigned long long>(s.rows));
  std::printf("columns       : %zu (%s)\n", s.schema.size(),
              s.schema_was_inferred ? "schema inferred" : "explicit schema");
  std::printf("schema        : %s\n", s.schema.to_string().c_str());
  std::printf("row groups    : %zu (row group size %zu)\n", s.row_groups, co.row_group_size);
  std::printf("file size     : %s (%llu bytes)\n", human_bytes(s.file_bytes).c_str(),
              static_cast<unsigned long long>(s.file_bytes));
  std::printf("import time   : %.3f s\n", s.seconds);
  return 0;
}

int cmd_query(const Args& a) {
  if (a.positional.size() != 2) throw MinicolError("usage: minicol query <file.mcol> \"<SQL>\"");
  Engine engine(a.positional[0]);
  const std::string fmt = opt(a, "format", "table");
  QueryResult r;
  try {
    r = engine.execute(a.positional[1], query_options(a));
  } catch (const ParseError& e) {
    throw MinicolError(format_parse_error(a.positional[1], e.what(), e.position()));
  }
  if (fmt == "csv")
    std::cout << r.to_csv();
  else if (fmt == "json")
    std::cout << r.to_json();
  else if (fmt == "table") {
    if (r.column_names.size() == 1 && r.column_names[0] == "plan") {
      for (const auto& row : r.rows()) std::cout << std::get<std::string>(row[0]) << "\n";
    } else {
      std::cout << r.to_table();
    }
  } else {
    throw MinicolError("unknown --format '" + fmt + "' (use table, csv or json)");
  }
  return 0;
}

int cmd_explain(const Args& a) {
  if (a.positional.size() != 2)
    throw MinicolError("usage: minicol explain <file.mcol> \"<SQL>\" [--analyze]");
  Engine engine(a.positional[0]);
  try {
    // Accept both `explain ... "SELECT ..."` and a query that already starts with EXPLAIN.
    SelectStatement st = parse_sql(a.positional[1]);
    const bool analyze = a.flags.count("analyze") > 0 || st.analyze;
    std::cout << engine.explain(a.positional[1], query_options(a), analyze);
  } catch (const ParseError& e) {
    throw MinicolError(format_parse_error(a.positional[1], e.what(), e.position()));
  }
  return 0;
}

int cmd_info(const Args& a) {
  if (a.positional.size() != 1) throw MinicolError("usage: minicol info <file.mcol>");
  McolReader r(a.positional[0]);
  const auto& m = r.metadata();
  std::printf("file       : %s (%s)\n", a.positional[0].c_str(),
              human_bytes(std::filesystem::file_size(a.positional[0])).c_str());
  std::printf("schema     : %s\n", r.schema().to_string().c_str());
  std::printf("row groups : %zu\n", m.row_groups.size());
  uint64_t rows = 0;
  for (const auto& g : m.row_groups) rows += g.row_count;
  std::printf("rows       : %llu\n", static_cast<unsigned long long>(rows));
  for (size_t g = 0; g < m.row_groups.size() && g < 8; ++g) {
    const auto& rg = m.row_groups[g];
    std::printf("  row group %zu: %llu rows\n", g, static_cast<unsigned long long>(rg.row_count));
    for (size_t c = 0; c < rg.columns.size(); ++c) {
      const auto& cm = rg.columns[c];
      std::printf("    %-12s nulls=%-6llu", r.schema().column(c).name.c_str(),
                  static_cast<unsigned long long>(cm.null_count));
      if (cm.has_stats)
        std::printf(" min=%s max=%s", value_to_string(cm.min).c_str(),
                    value_to_string(cm.max).c_str());
      std::printf("\n");
    }
  }
  if (m.row_groups.size() > 8) std::printf("  ... %zu more row groups\n", m.row_groups.size() - 8);
  return 0;
}

int cmd_generate(const Args& a) {
  if (!a.options.count("rows") || !a.options.count("output"))
    throw MinicolError("usage: minicol generate --rows N --output <file.mcol>");
  const uint64_t rows = to_uint(opt(a, "rows"), "--rows");
  const size_t rgs = a.options.count("row-group-size")
                         ? to_uint(opt(a, "row-group-size"), "--row-group-size")
                         : 65536;
  const uint64_t seed = a.options.count("seed") ? to_uint(opt(a, "seed"), "--seed") : 42;
  generate_sales_mcol(opt(a, "output"), rows, rgs, seed);
  std::printf("wrote %llu rows to %s\n", static_cast<unsigned long long>(rows),
              opt(a, "output").c_str());
  return 0;
}

int cmd_benchmark(const Args& a) {
  BenchConfig cfg;
  if (a.options.count("rows")) cfg.rows = to_uint(opt(a, "rows"), "--rows");
  if (a.options.count("threads")) cfg.threads = to_uint(opt(a, "threads"), "--threads");
  if (a.options.count("reps")) cfg.repetitions = to_uint(opt(a, "reps"), "--reps");
  if (a.options.count("work-dir")) cfg.work_dir = opt(a, "work-dir");
  const std::filesystem::path out_dir = opt(a, "out-dir", "benchmarks/results");
  std::filesystem::create_directories(out_dir);
  auto records = run_benchmarks(cfg, std::cerr);
  std::ofstream(out_dir / "results.csv") << benchmark_csv(records);
  std::ofstream(out_dir / "summary.md") << benchmark_markdown(cfg, records);
  std::printf("wrote %s and %s\n", (out_dir / "results.csv").string().c_str(),
              (out_dir / "summary.md").string().c_str());
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2 || std::string(argv[1]) == "--help" || std::string(argv[1]) == "help") {
    std::fputs(kUsage, argc < 2 ? stderr : stdout);
    return argc < 2 ? 2 : 0;
  }
  const std::string cmd = argv[1];
  try {
    Args a = parse_args(argc, argv, 2);
    if (a.flags.count("help")) {
      std::fputs(kUsage, stdout);
      return 0;
    }
    if (cmd == "import") return cmd_import(a);
    if (cmd == "query") return cmd_query(a);
    if (cmd == "explain") return cmd_explain(a);
    if (cmd == "info") return cmd_info(a);
    if (cmd == "generate") return cmd_generate(a);
    if (cmd == "benchmark") return cmd_benchmark(a);
    std::fprintf(stderr, "unknown command '%s'\n\n%s", cmd.c_str(), kUsage);
    return 2;
  } catch (const MinicolError& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "internal error: %s\n", e.what());
    return 70;
  }
}
