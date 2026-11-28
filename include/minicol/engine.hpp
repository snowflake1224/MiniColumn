#pragma once
// High-level facade: SQL text -> parse -> bind -> logical plan -> optimise -> physical plan ->
// execute. This is the single entry point used by the CLI, tests and benchmarks.
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

#include "minicol/execution/query_executor.hpp"
#include "minicol/parser/parser.hpp"

namespace minicol {

struct QueryOptions {
  size_t threads = 1;
  size_t batch_size = kBatchSize;
  OptimizerOptions optimizer;  // defaults: every optimisation on
  bool row_baseline = false;   // use the row-at-a-time baseline executor
};

class Engine {
 public:
  explicit Engine(const std::filesystem::path& mcol_file) : reader_(mcol_file) {}

  const McolReader& reader() const { return reader_; }
  const Schema& schema() const { return reader_.schema(); }

  struct Prepared {
    SelectStatement statement;
    std::string unoptimized_plan;  // printed logical plan before optimisation
    OptimizationReport report;
    std::unique_ptr<PhysicalPlan> plan;
  };
  Prepared prepare(std::string_view sql, const OptimizerOptions& opt) const;

  /// Runs a query. `EXPLAIN [ANALYZE] SELECT ...` returns the explanation as a one-column result.
  QueryResult execute(std::string_view sql, const QueryOptions& options = {}) const;

  /// Text of EXPLAIN (or EXPLAIN ANALYZE, which also executes the query).
  std::string explain(std::string_view sql, const QueryOptions& options, bool analyze) const;

 private:
  QueryResult run(const Prepared& p, const QueryOptions& options) const;
  McolReader reader_;
};

}  // namespace minicol
