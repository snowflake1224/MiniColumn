#pragma once

#include "minicol/execution/physical_plan.hpp"
#include "minicol/execution/query_result.hpp"

namespace minicol {

struct ExecutionOptions {
  size_t threads = 1;  // >1 runs row-group fragments on a ThreadPool
  size_t batch_size = kBatchSize;
};

/// Vectorised execution. Work is split per surviving row group: every fragment (scan, filter,
/// partial aggregate) owns its local state; the coordinator merges fragment outputs in row-group
/// order and runs projection/sort/limit. Because merging happens in row-group order, the result
/// (including floating-point sums) is bit-identical for any thread count.
///
/// Special case: a query with LIMIT but no ORDER BY and no aggregate runs sequentially and stops
/// as soon as enough rows were produced.
QueryResult execute_plan(const PhysicalPlan& plan, const McolReader& reader,
                         const ExecutionOptions& options);

/// Intentionally simple baseline: materialises boxed rows one row group at a time and evaluates
/// the predicate / aggregates one row at a time. No pruning, single thread.
QueryResult execute_row_baseline(const PhysicalPlan& plan, const McolReader& reader,
                                 size_t batch_size = kBatchSize);

}  // namespace minicol
