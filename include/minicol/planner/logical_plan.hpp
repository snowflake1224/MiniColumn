#pragma once
// Logical plan: a linear chain of relational operators describing *what* to compute, with no
// commitment to how. The binder output is turned into
//
//   Limit? <- Sort? <- Projection <- Aggregate? <- Filter? <- Scan
//
// Column references inside a node are positions in the output chunk of that node's child.
// Before optimisation the scan outputs every table column, so positions equal table indices.
#include <memory>
#include <string>
#include <vector>

#include "minicol/planner/binder.hpp"

namespace minicol {

enum class LogicalKind : uint8_t { Scan, Filter, Aggregate, Projection, Sort, Limit };

struct LogicalNode {
  explicit LogicalNode(LogicalKind k) : kind(k) {}
  virtual ~LogicalNode() = default;
  LogicalNode(const LogicalNode&) = delete;
  LogicalNode& operator=(const LogicalNode&) = delete;

  LogicalKind kind;
  std::unique_ptr<LogicalNode> child;
};

struct LogicalScan : LogicalNode {
  LogicalScan() : LogicalNode(LogicalKind::Scan) {}
  std::string table;
  Schema schema;                // full table schema
  std::vector<size_t> columns;  // table columns this scan outputs, in output order
  ExprPtr pushed_predicate;     // evaluated inside the scan, positions = scan output
  ExprPtr prune_predicate;      // consulted against row-group min/max statistics before reading
};

struct LogicalFilter : LogicalNode {
  LogicalFilter() : LogicalNode(LogicalKind::Filter) {}
  ExprPtr predicate;
};

struct LogicalAggregate : LogicalNode {
  LogicalAggregate() : LogicalNode(LogicalKind::Aggregate) {}
  std::vector<size_t> group_keys;  // input positions
  std::vector<DataType> key_types;
  std::vector<std::string> key_names;
  std::vector<BoundAggregate> aggregates;  // arg_column = input position (or -1)
  // Output layout: [group keys..., aggregates...].
};

struct ProjectionItem {
  size_t input = 0;  // position in the child's output
  std::string name;
  DataType type = DataType::INT64;
};

struct LogicalProjection : LogicalNode {
  LogicalProjection() : LogicalNode(LogicalKind::Projection) {}
  std::vector<ProjectionItem> items;
};

struct LogicalSort : LogicalNode {
  LogicalSort() : LogicalNode(LogicalKind::Sort) {}
  size_t key = 0;  // output position of the projection
  bool descending = false;
  std::string key_name;
};

struct LogicalLimit : LogicalNode {
  LogicalLimit() : LogicalNode(LogicalKind::Limit) {}
  uint64_t limit = 0;
};

/// Builds the straightforward, unoptimised plan (scan reads every column, filter above it).
std::unique_ptr<LogicalNode> build_logical_plan(BoundQuery query);

/// Indented tree, root first.
std::string print_logical_plan(const LogicalNode& root);

/// Names of the table columns the scan outputs, e.g. "region, amount".
std::string scan_column_names(const LogicalScan& scan);

}  // namespace minicol
