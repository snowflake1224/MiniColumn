#pragma once
// Physical plan: the optimised logical chain, plus factories that instantiate it as pull-based
// operator pipelines.
//
//   per row group (parallelisable):   TableScan [-> Filter] [-> HashAggregate (partial)]
//   coordinator, once:                merge partials / concatenate  -> Projection -> Sort -> Limit
//
// The logical/physical split lets the optimiser rewrite a plain description of the query without
// knowing about threads, batches or file I/O, and lets the executor decide *how* to run it.
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "minicol/execution/operators.hpp"
#include "minicol/optimizer/optimizer.hpp"
#include "minicol/planner/logical_plan.hpp"

namespace minicol {

struct RowGroupSelection {
  std::vector<size_t> kept;
  size_t total = 0;
  size_t skipped = 0;
};

// The operators of one scan fragment; the raw pointers are non-owning views into `root`.
struct Fragment {
  std::unique_ptr<PhysicalOperator> root;
  TableScanOperator* scan = nullptr;
  FilterOperator* filter = nullptr;
  HashAggregateOperator* aggregate = nullptr;
};

struct PostPipeline {
  std::unique_ptr<PhysicalOperator> root;
  PhysicalOperator* projection = nullptr;
  PhysicalOperator* sort = nullptr;
  PhysicalOperator* limit = nullptr;
};

class PhysicalPlan {
 public:
  explicit PhysicalPlan(std::unique_ptr<LogicalNode> logical);

  const LogicalNode& logical() const { return *root_; }
  const LogicalScan& scan() const { return *scan_; }
  bool has_aggregate() const { return aggregate_ != nullptr; }
  bool has_sort() const { return sort_ != nullptr; }
  std::optional<uint64_t> limit() const;
  /// The WHERE predicate wherever it lives (inside the scan or in a Filter node); may be null.
  const Expr* predicate() const;

  const std::vector<std::string>& output_names() const { return output_names_; }
  const std::vector<DataType>& output_types() const { return output_types_; }

  /// Applies min/max pruning (if the scan has a prune predicate) to decide which row groups to
  /// read.
  RowGroupSelection select_row_groups(const McolMetadata& meta) const;

  Fragment make_fragment(const McolReader& reader, std::vector<size_t> row_groups,
                         size_t batch_size) const;
  AggregateTable make_aggregate_table() const;
  PostPipeline make_post_pipeline(std::unique_ptr<PhysicalOperator> source,
                                  size_t batch_size) const;

  /// EXPLAIN text for the physical operator tree. With a profile, each line carries measured
  /// rows and time. `selection` (optional) adds the pruning outcome to the scan line.
  std::string describe(const QueryProfile* profile = nullptr) const;

 private:
  std::unique_ptr<LogicalNode> root_;
  LogicalScan* scan_ = nullptr;
  LogicalFilter* filter_ = nullptr;
  LogicalAggregate* aggregate_ = nullptr;
  LogicalProjection* projection_ = nullptr;
  LogicalSort* sort_ = nullptr;
  LogicalLimit* limit_ = nullptr;
  std::vector<std::string> output_names_;
  std::vector<DataType> output_types_;
};

}  // namespace minicol
