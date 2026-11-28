#include "minicol/planner/binder.hpp"

#include <algorithm>

#include "minicol/common/error.hpp"
#include "minicol/common/string_util.hpp"

namespace minicol {

namespace {

std::string available_columns(const Schema& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (i) out += ", ";
    out += s.column(i).name;
  }
  return out;
}

size_t resolve_column(const Schema& schema, const std::string& name, const char* where) {
  auto idx = schema.find(name);
  if (!idx) {
    throw BindError("unknown column '" + name + "' in " + where +
                    " (available columns: " + available_columns(schema) + ")");
  }
  return *idx;
}

void resolve_leaf(Expr& e, const Schema& schema, const char* where) {
  if (e.kind == ExprKind::Column) {
    const size_t idx = resolve_column(schema, e.name, where);
    e.column = static_cast<int>(idx);
    e.type = schema.column(idx).type;
  }
}

// Binds a boolean expression (WHERE). Operands of comparisons / IS NULL must be columns or
// literals, because the engine has no arithmetic.
void bind_predicate(Expr& e, const Schema& schema) {
  switch (e.kind) {
    case ExprKind::Column:
      resolve_leaf(e, schema, "WHERE");
      if (e.type != DataType::BOOLEAN) {
        throw BindError("column '" + e.name + "' is " + to_string(*e.type) +
                        " and cannot be used as a condition; compare it with a value instead");
      }
      return;
    case ExprKind::Literal:
      if (!is_null(e.literal) && !std::holds_alternative<bool>(e.literal)) {
        throw BindError("a " + std::string(to_string(*e.type)) + " literal (" + e.to_string() +
                        ") cannot be used as a condition");
      }
      return;
    case ExprKind::Compare: {
      for (auto& c : e.children) {
        if (c->kind != ExprKind::Column && c->kind != ExprKind::Literal) {
          throw BindError("unsupported operand in comparison '" + e.to_string() +
                          "': only columns and literals can be compared");
        }
        resolve_leaf(*c, schema, "WHERE");
      }
      const auto& l = *e.children[0];
      const auto& r = *e.children[1];
      if (l.type && r.type && !types_comparable(*l.type, *r.type)) {
        throw BindError("cannot compare " + std::string(to_string(*l.type)) + " with " +
                        to_string(*r.type) + " in '" + e.to_string() + "'");
      }
      return;
    }
    case ExprKind::And:
    case ExprKind::Or:
    case ExprKind::Not:
      for (auto& c : e.children) bind_predicate(*c, schema);
      return;
    case ExprKind::IsNull: {
      auto& c = *e.children[0];
      if (c.kind != ExprKind::Column && c.kind != ExprKind::Literal) {
        throw BindError("IS NULL requires a column or literal operand");
      }
      resolve_leaf(c, schema, "WHERE");
      return;
    }
    case ExprKind::Aggregate:
      throw BindError("aggregate functions are not allowed in WHERE (found " + e.to_string() + ")");
  }
}

DataType agg_result_type(AggFunc f, DataType arg) {
  switch (f) {
    case AggFunc::Count:
    case AggFunc::CountStar:
      return DataType::INT64;
    case AggFunc::Sum:
      return arg;  // INT64 -> INT64, FLOAT64 -> FLOAT64
    case AggFunc::Avg:
      return DataType::FLOAT64;
    case AggFunc::Min:
    case AggFunc::Max:
      return arg;
  }
  return arg;
}

BoundAggregate bind_aggregate(const Expr& e, const Schema& schema) {
  BoundAggregate a;
  a.func = e.agg;
  a.label = e.to_string();
  if (e.agg == AggFunc::CountStar) {
    a.result_type = DataType::INT64;
    return a;
  }
  const size_t idx = resolve_column(schema, e.children[0]->name, "aggregate argument");
  a.arg_column = static_cast<int>(idx);
  a.arg_type = schema.column(idx).type;
  // Normalise the label to the schema's spelling of the column name.
  a.label = std::string(agg_func_name(e.agg)) + "(" + schema.column(idx).name + ")";
  if ((e.agg == AggFunc::Sum || e.agg == AggFunc::Avg) && !is_numeric(a.arg_type)) {
    throw BindError(std::string(agg_func_name(e.agg)) + " requires a numeric column, but '" +
                    schema.column(idx).name + "' is " + to_string(a.arg_type));
  }
  if ((e.agg == AggFunc::Min || e.agg == AggFunc::Max) && a.arg_type == DataType::BOOLEAN) {
    throw BindError(std::string(agg_func_name(e.agg)) + " is not supported on BOOLEAN column '" +
                    schema.column(idx).name + "'");
  }
  a.result_type = agg_result_type(e.agg, a.arg_type);
  return a;
}

size_t add_aggregate(std::vector<BoundAggregate>& aggs, BoundAggregate a) {
  for (size_t i = 0; i < aggs.size(); ++i) {
    if (aggs[i].func == a.func && aggs[i].arg_column == a.arg_column) return i;
  }
  aggs.push_back(std::move(a));
  return aggs.size() - 1;
}

}  // namespace

BoundQuery bind_select(const SelectStatement& stmt, const Schema& schema) {
  BoundQuery q;
  q.table = stmt.table;
  q.schema = schema;
  q.limit = stmt.limit;

  if (stmt.where) {
    q.where = stmt.where->clone();
    bind_predicate(*q.where, schema);
  }

  bool has_agg = false;
  for (const auto& item : stmt.items) {
    if (item.expr && item.expr->contains_aggregate()) has_agg = true;
  }
  q.is_aggregate = has_agg || !stmt.group_by.empty();

  for (const auto& name : stmt.group_by) {
    const size_t idx = resolve_column(schema, name, "GROUP BY");
    if (std::find(q.group_keys.begin(), q.group_keys.end(), idx) == q.group_keys.end()) {
      q.group_keys.push_back(idx);
    }
  }

  for (const auto& item : stmt.items) {
    if (item.is_star) {
      if (q.is_aggregate)
        throw BindError("SELECT * cannot be combined with GROUP BY or aggregates");
      for (size_t i = 0; i < schema.size(); ++i) {
        q.select.push_back(
            {BoundSelectItem::Source::Column, i, schema.column(i).name, schema.column(i).type});
      }
      continue;
    }
    const Expr& e = *item.expr;
    BoundSelectItem out;
    if (e.kind == ExprKind::Column) {
      const size_t idx = resolve_column(schema, e.name, "SELECT");
      out.name = item.alias.empty() ? schema.column(idx).name : item.alias;
      out.type = schema.column(idx).type;
      if (q.is_aggregate) {
        auto it = std::find(q.group_keys.begin(), q.group_keys.end(), idx);
        if (it == q.group_keys.end()) {
          throw BindError(
              "column '" + schema.column(idx).name +
              "' must appear in the GROUP BY clause or be used in an aggregate function");
        }
        out.source = BoundSelectItem::Source::GroupKey;
        out.index = static_cast<size_t>(it - q.group_keys.begin());
      } else {
        out.source = BoundSelectItem::Source::Column;
        out.index = idx;
      }
    } else if (e.kind == ExprKind::Aggregate) {
      BoundAggregate a = bind_aggregate(e, schema);
      out.name = item.alias.empty() ? a.label : item.alias;
      out.type = a.result_type;
      out.source = BoundSelectItem::Source::Aggregate;
      out.index = add_aggregate(q.aggregates, std::move(a));
    } else {
      throw BindError("SELECT items must be column references or aggregate functions, found '" +
                      e.to_string() + "'");
    }
    q.select.push_back(std::move(out));
  }

  if (stmt.order_by) {
    const Expr& e = *stmt.order_by->expr;
    q.order_desc = stmt.order_by->descending;
    std::optional<size_t> found;
    if (e.kind == ExprKind::Column) {
      // 1) an output alias / output name, 2) the same underlying column.
      for (size_t i = 0; i < q.select.size() && !found; ++i) {
        if (iequals(q.select[i].name, e.name)) found = i;
      }
      if (!found) {
        const size_t idx = resolve_column(schema, e.name, "ORDER BY");
        for (size_t i = 0; i < q.select.size() && !found; ++i) {
          const auto& s = q.select[i];
          const bool same =
              (s.source == BoundSelectItem::Source::Column && s.index == idx) ||
              (s.source == BoundSelectItem::Source::GroupKey && q.group_keys[s.index] == idx);
          if (same) found = i;
        }
      }
    } else {
      BoundAggregate a = bind_aggregate(e, schema);
      for (size_t i = 0; i < q.select.size() && !found; ++i) {
        const auto& s = q.select[i];
        if (s.source == BoundSelectItem::Source::Aggregate &&
            q.aggregates[s.index].func == a.func &&
            q.aggregates[s.index].arg_column == a.arg_column) {
          found = i;
        }
      }
    }
    if (!found) {
      throw BindError("ORDER BY expression '" + e.to_string() +
                      "' must be one of the selected output columns");
    }
    q.order_item = found;
  }
  return q;
}

}  // namespace minicol
