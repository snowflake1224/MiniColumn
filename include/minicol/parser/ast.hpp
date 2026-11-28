#pragma once
// Abstract syntax tree for the supported SQL subset.
//
// Expressions are one tagged node type (`Expr`) rather than a class hierarchy: the grammar is
// tiny, the optimiser needs to clone / compare / rewrite trees, and a single concrete type
// keeps those operations short. Children are owned through std::unique_ptr.
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "minicol/common/types.hpp"

namespace minicol {

enum class ExprKind : uint8_t {
  Column,     // name
  Literal,    // literal (may be NULL)
  Compare,    // cmp, children = {left, right}
  And,        // children = {left, right}
  Or,         // children = {left, right}
  Not,        // children = {operand}
  IsNull,     // negated => IS NOT NULL, children = {operand}
  Aggregate,  // agg, children = {argument} (empty for COUNT(*))
};

struct Expr;
using ExprPtr = std::unique_ptr<Expr>;

struct Expr {
  ExprKind kind = ExprKind::Literal;
  std::string name;              // Column: identifier as written in the query
  int column = -1;               // Column: set by the binder, later remapped by the optimiser
  Value literal;                 // Literal
  CmpOp cmp = CmpOp::Eq;         // Compare
  bool negated = false;          // IsNull
  AggFunc agg = AggFunc::Count;  // Aggregate
  std::optional<DataType> type;  // set by the binder; nullopt for the untyped NULL literal
  std::vector<ExprPtr> children;
  size_t position = 0;  // character offset in the SQL text (for error messages)

  static ExprPtr make_column(std::string name, size_t pos = 0);
  static ExprPtr make_literal(Value v, size_t pos = 0);
  static ExprPtr make_compare(CmpOp op, ExprPtr l, ExprPtr r);
  static ExprPtr make_and(ExprPtr l, ExprPtr r);
  static ExprPtr make_or(ExprPtr l, ExprPtr r);
  static ExprPtr make_not(ExprPtr e);
  static ExprPtr make_is_null(ExprPtr e, bool negated);
  static ExprPtr make_aggregate(AggFunc f, ExprPtr arg, size_t pos = 0);  // arg null for COUNT(*)

  ExprPtr clone() const;
  /// SQL-like text, e.g. `amount > 100 AND (region = 'x' OR region IS NULL)`.
  std::string to_string() const;
  /// Structural equality (column names compared case-insensitively).
  bool equals(const Expr& other) const;
  bool contains_aggregate() const;
};

struct SelectItem {
  ExprPtr expr;  // null when is_star
  std::string alias;
  bool is_star = false;
};

struct OrderBy {
  ExprPtr expr;  // a column or an aggregate
  bool descending = false;
};

struct SelectStatement {
  bool explain = false;
  bool analyze = false;
  std::vector<SelectItem> items;
  std::string table;
  ExprPtr where;                      // may be null
  std::vector<std::string> group_by;  // column names
  std::optional<OrderBy> order_by;
  std::optional<uint64_t> limit;
};

}  // namespace minicol
