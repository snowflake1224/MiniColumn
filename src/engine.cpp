#include "minicol/engine.hpp"

#include <cstdio>
#include <sstream>

namespace minicol {

Engine::Prepared Engine::prepare(std::string_view sql, const OptimizerOptions& opt) const {
  Prepared p;
  p.statement = parse_sql(sql);
  BoundQuery bound = bind_select(p.statement, reader_.schema());
  auto logical = build_logical_plan(std::move(bound));
  p.unoptimized_plan = print_logical_plan(*logical);
  logical = optimize_plan(std::move(logical), opt, p.report);
  p.plan = std::make_unique<PhysicalPlan>(std::move(logical));
  return p;
}

QueryResult Engine::run(const Prepared& p, const QueryOptions& o) const {
  if (o.row_baseline) return execute_row_baseline(*p.plan, reader_, o.batch_size);
  return execute_plan(*p.plan, reader_, ExecutionOptions{o.threads, o.batch_size});
}

namespace {
std::string ms(double v) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.3f ms", v);
  return buf;
}
}  // namespace

std::string Engine::explain(std::string_view sql, const QueryOptions& options, bool analyze) const {
  Prepared p = prepare(sql, options.optimizer);
  std::ostringstream out;
  out << "== Logical plan (before optimisation) ==\n" << p.unoptimized_plan;
  out << "\n== Optimisations ==\n" << p.report.to_string();
  out << "\n== Optimised logical plan ==\n" << print_logical_plan(p.plan->logical());
  if (!analyze) {
    out << "\n== Physical plan ==\n" << p.plan->describe();
    return out.str();
  }
  QueryResult r = run(p, options);
  const QueryProfile& q = r.profile;
  out << "\n== Physical plan (EXPLAIN ANALYZE) ==\n" << p.plan->describe(&q);
  out << "\n== Execution summary ==\n";
  out << "  total execution time : " << ms(q.total_ms) << "\n";
  out << "  worker threads       : " << q.threads << "\n";
  out << "  row groups           : " << q.row_groups_total << " considered, "
      << q.row_groups_skipped << " skipped by min/max pruning\n";
  out << "  columns read         : " << q.columns_read << " of " << reader_.schema().size() << "\n";
  out << "  bytes read           : " << q.bytes_read << " (of "
      << std::filesystem::file_size(reader_.path()) << " file bytes)\n";
  out << "  rows read            : " << q.rows_read << "\n";
  out << "  rows filtered out    : " << q.rows_filtered << "\n";
  out << "  rows emitted         : " << q.rows_emitted << "\n";
  out << "  note: per-operator 'self time' for scan/filter/partial aggregate is summed over all\n"
         "        row-group tasks (CPU time), so it can exceed wall-clock time with several "
         "threads.\n";
  return out.str();
}

QueryResult Engine::execute(std::string_view sql, const QueryOptions& options) const {
  SelectStatement stmt = parse_sql(sql);
  if (stmt.explain) {
    // Re-parse inside explain(): it needs the SELECT without the EXPLAIN prefix semantics, which
    // prepare() ignores anyway.
    const std::string text = explain(sql, options, stmt.analyze);
    QueryResult r;
    r.column_names.emplace_back("plan");
    r.column_types.push_back(DataType::STRING);
    DataChunk c;
    c.reset({DataType::STRING});
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) c.column(0).append(Value{line});
    r.chunks.push_back(std::move(c));
    return r;
  }
  Prepared p = prepare(sql, options.optimizer);
  return run(p, options);
}

}  // namespace minicol
