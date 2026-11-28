#include "minicol/parser/ast.hpp"

#include "minicol/common/string_util.hpp"

namespace minicol {

ExprPtr Expr::make_column(std::string name, size_t pos) {
  auto e = std::make_unique<Expr>();
  e->kind = ExprKind::Column;
  e->name = std::move(name);
  e->position = pos;
  return e;
}

ExprPtr Expr::make_literal(Value v, size_t pos) {
  auto e = std::make_unique<Expr>();
  e->kind = ExprKind::Literal;
  if (!is_null(v)) e->type = value_type(v);
  e->literal = std::move(v);
  e->position = pos;
  return e;
}

static ExprPtr make_binary(ExprKind k, ExprPtr l, ExprPtr r) {
  auto e = std::make_unique<Expr>();
  e->kind = k;
  e->position = l ? l->position : 0;
  e->children.push_back(std::move(l));
  e->children.push_back(std::move(r));
  return e;
}

ExprPtr Expr::make_compare(CmpOp op, ExprPtr l, ExprPtr r) {
  auto e = make_binary(ExprKind::Compare, std::move(l), std::move(r));
  e->cmp = op;
  return e;
}
ExprPtr Expr::make_and(ExprPtr l, ExprPtr r) {
  return make_binary(ExprKind::And, std::move(l), std::move(r));
}
ExprPtr Expr::make_or(ExprPtr l, ExprPtr r) {
  return make_binary(ExprKind::Or, std::move(l), std::move(r));
}

ExprPtr Expr::make_not(ExprPtr c) {
  auto e = std::make_unique<Expr>();
  e->kind = ExprKind::Not;
  e->position = c->position;
  e->children.push_back(std::move(c));
  return e;
}

ExprPtr Expr::make_is_null(ExprPtr c, bool negated) {
  auto e = std::make_unique<Expr>();
  e->kind = ExprKind::IsNull;
  e->negated = negated;
  e->position = c->position;
  e->children.push_back(std::move(c));
  return e;
}

ExprPtr Expr::make_aggregate(AggFunc f, ExprPtr arg, size_t pos) {
  auto e = std::make_unique<Expr>();
  e->kind = ExprKind::Aggregate;
  e->agg = f;
  e->position = pos;
  if (arg) e->children.push_back(std::move(arg));
  return e;
}

ExprPtr Expr::clone() const {
  auto e = std::make_unique<Expr>();
  e->kind = kind;
  e->name = name;
  e->column = column;
  e->literal = literal;
  e->cmp = cmp;
  e->negated = negated;
  e->agg = agg;
  e->type = type;
  e->position = position;
  e->children.reserve(children.size());
  for (const auto& c : children) e->children.push_back(c->clone());
  return e;
}

namespace {
std::string quote_string(const std::string& s) {
  std::string out = "'";
  for (char c : s) {
    if (c == '\'') out += '\'';
    out += c;
  }
  return out + "'";
}
bool is_logical(const Expr& e) {
  return e.kind == ExprKind::And || e.kind == ExprKind::Or;
}
}  // namespace

std::string Expr::to_string() const {
  switch (kind) {
    case ExprKind::Column:
      return name;
    case ExprKind::Literal:
      if (is_null(literal)) return "NULL";
      if (std::holds_alternative<std::string>(literal))
        return quote_string(std::get<std::string>(literal));
      return value_to_string(literal);
    case ExprKind::Compare:
      return children[0]->to_string() + " " + cmp_op_symbol(cmp) + " " + children[1]->to_string();
    case ExprKind::And:
    case ExprKind::Or: {
      auto side = [&](const Expr& c) {
        // Parenthesise a nested logical node of the other kind so the text re-parses the same.
        return is_logical(c) && c.kind != kind ? "(" + c.to_string() + ")" : c.to_string();
      };
      return side(*children[0]) + (kind == ExprKind::And ? " AND " : " OR ") + side(*children[1]);
    }
    case ExprKind::Not: {
      const Expr& c = *children[0];
      const bool simple = c.kind == ExprKind::Column || c.kind == ExprKind::IsNull;
      return simple ? "NOT " + c.to_string() : "NOT (" + c.to_string() + ")";
    }
    case ExprKind::IsNull:
      return children[0]->to_string() + (negated ? " IS NOT NULL" : " IS NULL");
    case ExprKind::Aggregate:
      return std::string(agg_func_name(agg)) + "(" +
             (children.empty() ? "*" : children[0]->to_string()) + ")";
  }
  return "?";
}

bool Expr::equals(const Expr& o) const {
  if (kind != o.kind || children.size() != o.children.size()) return false;
  switch (kind) {
    case ExprKind::Column:
      if (!iequals(name, o.name)) return false;
      break;
    case ExprKind::Literal:
      if (!values_identical(literal, o.literal)) return false;
      break;
    case ExprKind::Compare:
      if (cmp != o.cmp) return false;
      break;
    case ExprKind::IsNull:
      if (negated != o.negated) return false;
      break;
    case ExprKind::Aggregate:
      if (agg != o.agg) return false;
      break;
    default:
      break;
  }
  for (size_t i = 0; i < children.size(); ++i) {
    if (!children[i]->equals(*o.children[i])) return false;
  }
  return true;
}

bool Expr::contains_aggregate() const {
  if (kind == ExprKind::Aggregate) return true;
  for (const auto& c : children) {
    if (c->contains_aggregate()) return true;
  }
  return false;
}

}  // namespace minicol
