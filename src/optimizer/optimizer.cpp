#include "minicol/optimizer/optimizer.hpp"

#include <algorithm>
#include <set>

#include "minicol/common/error.hpp"

namespace minicol {

std::string OptimizationReport::to_string() const {
  std::string out;
  for (const auto& e : entries) {
    out += std::string("  [") + (e.applied ? "x" : " ") + "] " + e.rule + ": " + e.detail + "\n";
  }
  return out;
}

namespace {

void collect_columns(const Expr& e, std::set<size_t>& out) {
  if (e.kind == ExprKind::Column) out.insert(static_cast<size_t>(e.column));
  for (const auto& c : e.children) collect_columns(*c, out);
}

void remap_columns(Expr& e, const std::vector<int>& mapping) {
  if (e.kind == ExprKind::Column) {
    const int to = mapping.at(static_cast<size_t>(e.column));
    MINICOL_ASSERT(to >= 0);
    e.column = to;
  }
  for (auto& c : e.children) remap_columns(*c, mapping);
}

// The plan is a chain; collect typed pointers to whichever nodes exist.
struct PlanView {
  LogicalScan* scan = nullptr;
  LogicalFilter* filter = nullptr;
  LogicalAggregate* aggregate = nullptr;
  LogicalProjection* projection = nullptr;
  LogicalNode* filter_parent = nullptr;  // node whose child is the Filter
};

PlanView inspect(LogicalNode& root) {
  PlanView v;
  LogicalNode* parent = nullptr;
  for (LogicalNode* n = &root; n != nullptr; parent = n, n = n->child.get()) {
    switch (n->kind) {
      case LogicalKind::Scan:
        v.scan = static_cast<LogicalScan*>(n);
        break;
      case LogicalKind::Filter:
        v.filter = static_cast<LogicalFilter*>(n);
        v.filter_parent = parent;
        break;
      case LogicalKind::Aggregate:
        v.aggregate = static_cast<LogicalAggregate*>(n);
        break;
      case LogicalKind::Projection:
        v.projection = static_cast<LogicalProjection*>(n);
        break;
      default:
        break;
    }
  }
  return v;
}

}  // namespace

std::unique_ptr<LogicalNode> optimize_plan(std::unique_ptr<LogicalNode> plan,
                                           const OptimizerOptions& options,
                                           OptimizationReport& report) {
  PlanView v = inspect(*plan);
  MINICOL_ASSERT(v.scan && v.projection);
  LogicalScan& scan = *v.scan;
  const size_t total_columns = scan.schema.size();

  // The predicate, wherever it currently lives (needed for pruning and pushdown).
  const Expr* predicate = v.filter ? v.filter->predicate.get() : nullptr;
  const std::string predicate_text = predicate ? predicate->to_string() : "";

  // --- predicate pushdown -----------------------------------------------------------------
  if (!predicate) {
    report.entries.push_back({"predicate pushdown", false, "query has no WHERE clause"});
  } else if (!options.predicate_pushdown) {
    report.entries.push_back({"predicate pushdown", false, "disabled"});
  } else {
    // Single-table plan: nothing sits between the filter and the scan, so the whole predicate
    // is safe to evaluate inside the scan. Unlink the Filter node.
    scan.pushed_predicate = std::move(v.filter->predicate);
    LogicalNode* parent = v.filter_parent;
    MINICOL_ASSERT(parent != nullptr);
    parent->child = std::move(v.filter->child);
    v.filter = nullptr;
    predicate = scan.pushed_predicate.get();
    report.entries.push_back({"predicate pushdown", true,
                              "`" + predicate_text + "` is evaluated inside the scan, per batch"});
  }

  // --- row-group pruning ------------------------------------------------------------------
  if (!predicate) {
    report.entries.push_back(
        {"row-group pruning", false, "no predicate to test against statistics"});
  } else if (!options.row_group_pruning) {
    report.entries.push_back({"row-group pruning", false, "disabled"});
  } else {
    scan.prune_predicate = predicate->clone();
    report.entries.push_back({"row-group pruning", true,
                              "min/max/null statistics are checked against `" + predicate_text +
                                  "` before any data is read"});
  }

  // --- projection pushdown ----------------------------------------------------------------
  if (!options.projection_pushdown) {
    report.entries.push_back(
        {"projection pushdown", false,
         "disabled (all " + std::to_string(total_columns) + " columns are read)"});
  } else {
    std::set<size_t> needed;
    if (scan.pushed_predicate) collect_columns(*scan.pushed_predicate, needed);
    if (v.filter) collect_columns(*v.filter->predicate, needed);
    if (v.aggregate) {
      for (size_t k : v.aggregate->group_keys) needed.insert(k);
      for (const auto& a : v.aggregate->aggregates) {
        if (a.arg_column >= 0) needed.insert(static_cast<size_t>(a.arg_column));
      }
    } else {
      for (const auto& it : v.projection->items) needed.insert(it.input);
    }

    std::vector<int> mapping(total_columns, -1);
    std::vector<size_t> new_columns;
    for (size_t c : needed) {
      mapping[c] = static_cast<int>(new_columns.size());
      new_columns.push_back(c);
    }
    if (scan.pushed_predicate) remap_columns(*scan.pushed_predicate, mapping);
    if (scan.prune_predicate) remap_columns(*scan.prune_predicate, mapping);
    if (v.filter) remap_columns(*v.filter->predicate, mapping);
    if (v.aggregate) {
      for (auto& k : v.aggregate->group_keys) k = static_cast<size_t>(mapping[k]);
      for (auto& a : v.aggregate->aggregates) {
        if (a.arg_column >= 0) a.arg_column = mapping[static_cast<size_t>(a.arg_column)];
      }
    } else {
      for (auto& it : v.projection->items) it.input = static_cast<size_t>(mapping[it.input]);
    }
    scan.columns = std::move(new_columns);
    report.entries.push_back(
        {"projection pushdown", true,
         std::to_string(total_columns) + " -> " + std::to_string(scan.columns.size()) +
             " columns read" +
             (scan.columns.empty() ? " (row counts only)" : " (" + scan_column_names(scan) + ")")});
  }
  return plan;
}

}  // namespace minicol
