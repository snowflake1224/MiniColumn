#pragma once

#include <memory>
#include <string>
#include <vector>

#include "minicol/planner/logical_plan.hpp"
#include "minicol/storage/mcol_format.hpp"

namespace minicol {

struct OptimizerOptions {
  bool predicate_pushdown = true;   // move the WHERE filter into the scan
  bool projection_pushdown = true;  // read only the columns the query needs
  bool row_group_pruning = true;    // skip row groups whose min/max statistics rule out a match

  static OptimizerOptions none() { return {false, false, false}; }
};

// Human-readable record of what the optimiser did (or declined to do) and why.
struct OptimizationReport {
  struct Entry {
    std::string rule;
    bool applied = false;
    std::string detail;
  };
  std::vector<Entry> entries;
  std::string to_string() const;
};

/// Rewrites the plan produced by build_logical_plan():
///   * predicate pushdown:  Filter above Scan  ->  predicate evaluated inside the Scan
///   * projection pushdown: Scan outputs only the columns used above it; every column position
///                          in the plan is remapped accordingly
///   * row-group pruning:   Scan gets a copy of the predicate to test against min/max statistics
std::unique_ptr<LogicalNode> optimize_plan(std::unique_ptr<LogicalNode> plan,
                                           const OptimizerOptions& options,
                                           OptimizationReport& report);

/// True when the min/max/null statistics of `rg` prove that no row can satisfy `predicate`
/// (i.e. the predicate is FALSE or UNKNOWN for every row). Conservative: returns false whenever
/// it cannot prove that. `scan_columns[i]` maps a predicate column position to a table column.
bool can_skip_row_group(const Expr& predicate, const std::vector<size_t>& scan_columns,
                        const RowGroupMeta& rg);

}  // namespace minicol
