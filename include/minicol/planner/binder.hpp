#pragma once

#include <optional>
#include <string>
#include <vector>

#include "minicol/common/schema.hpp"
#include "minicol/parser/ast.hpp"

namespace minicol {

struct BoundAggregate {
  AggFunc func = AggFunc::CountStar;
  int arg_column = -1;                  // table column index; -1 for COUNT(*)
  DataType arg_type = DataType::INT64;  // meaningless for COUNT(*)
  DataType result_type = DataType::INT64;
  std::string label;  // e.g. "SUM(amount)"
};

struct BoundSelectItem {
  enum class Source { Column, GroupKey, Aggregate };
  Source source = Source::Column;
  size_t index =
      0;  // Column: table column; GroupKey: index into group_keys; Aggregate: into aggregates
  std::string name;  // output column name (alias or default)
  DataType type = DataType::INT64;
};

// A SELECT whose names and types have been resolved against a table schema.
struct BoundQuery {
  std::string table;
  Schema schema;
  ExprPtr where;  // column indices resolved to table positions; may be null
  bool is_aggregate = false;
  std::vector<size_t> group_keys;          // table column indices
  std::vector<BoundAggregate> aggregates;  // distinct (func, column) pairs
  std::vector<BoundSelectItem> select;
  std::optional<size_t> order_item;  // index into `select`
  bool order_desc = false;
  std::optional<uint64_t> limit;
};

/// Resolves column names, checks types and the GROUP BY / aggregate rules. Throws BindError with
/// a message that names the offending column or construct.
BoundQuery bind_select(const SelectStatement& stmt, const Schema& schema);

}  // namespace minicol
