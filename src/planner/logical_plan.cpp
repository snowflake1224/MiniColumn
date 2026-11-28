#include "minicol/planner/logical_plan.hpp"

namespace minicol {

std::unique_ptr<LogicalNode> build_logical_plan(BoundQuery q) {
  auto scan = std::make_unique<LogicalScan>();
  scan->table = q.table;
  scan->schema = q.schema;
  for (size_t i = 0; i < q.schema.size(); ++i) scan->columns.push_back(i);

  std::unique_ptr<LogicalNode> top = std::move(scan);

  if (q.where) {
    auto f = std::make_unique<LogicalFilter>();
    f->predicate = std::move(q.where);
    f->child = std::move(top);
    top = std::move(f);
  }

  if (q.is_aggregate) {
    auto a = std::make_unique<LogicalAggregate>();
    for (size_t k : q.group_keys) {
      a->group_keys.push_back(k);
      a->key_types.push_back(q.schema.column(k).type);
      a->key_names.push_back(q.schema.column(k).name);
    }
    a->aggregates = q.aggregates;  // arg_column already a table index == scan position
    a->child = std::move(top);
    top = std::move(a);
  }

  auto proj = std::make_unique<LogicalProjection>();
  for (const auto& s : q.select) {
    ProjectionItem item;
    item.name = s.name;
    item.type = s.type;
    switch (s.source) {
      case BoundSelectItem::Source::Column:
        item.input = s.index;
        break;
      case BoundSelectItem::Source::GroupKey:
        item.input = s.index;
        break;
      case BoundSelectItem::Source::Aggregate:
        item.input = q.group_keys.size() + s.index;
        break;
    }
    proj->items.push_back(std::move(item));
  }
  proj->child = std::move(top);
  top = std::move(proj);

  if (q.order_item) {
    auto s = std::make_unique<LogicalSort>();
    s->key = *q.order_item;
    s->descending = q.order_desc;
    s->key_name = q.select[*q.order_item].name;
    s->child = std::move(top);
    top = std::move(s);
  }
  if (q.limit) {
    auto l = std::make_unique<LogicalLimit>();
    l->limit = *q.limit;
    l->child = std::move(top);
    top = std::move(l);
  }
  return top;
}

std::string scan_column_names(const LogicalScan& scan) {
  std::string out;
  for (size_t i = 0; i < scan.columns.size(); ++i) {
    if (i) out += ", ";
    out += scan.schema.column(scan.columns[i]).name;
  }
  return out;
}

namespace {

std::string expr_text(const Expr& e) {
  return e.to_string();
}

void print_node(const LogicalNode& n, int depth, std::string& out) {
  out += std::string(static_cast<size_t>(depth) * 2, ' ');
  switch (n.kind) {
    case LogicalKind::Scan: {
      const auto& s = static_cast<const LogicalScan&>(n);
      out += "Scan " + s.table + " [columns: " +
             (s.columns.size() == s.schema.size()
                  ? "all " + std::to_string(s.columns.size())
                  : std::to_string(s.columns.size()) + " of " + std::to_string(s.schema.size())) +
             (s.columns.empty() ? "" : " = " + scan_column_names(s)) + "]";
      if (s.pushed_predicate) out += " filter: " + expr_text(*s.pushed_predicate);
      if (s.prune_predicate) out += " row-group pruning: " + expr_text(*s.prune_predicate);
      break;
    }
    case LogicalKind::Filter:
      out += "Filter " + expr_text(*static_cast<const LogicalFilter&>(n).predicate);
      break;
    case LogicalKind::Aggregate: {
      const auto& a = static_cast<const LogicalAggregate&>(n);
      out += "Aggregate keys=[";
      for (size_t i = 0; i < a.key_names.size(); ++i) out += (i ? ", " : "") + a.key_names[i];
      out += "] aggs=[";
      for (size_t i = 0; i < a.aggregates.size(); ++i)
        out += (i ? ", " : "") + a.aggregates[i].label;
      out += "]";
      break;
    }
    case LogicalKind::Projection: {
      const auto& p = static_cast<const LogicalProjection&>(n);
      out += "Projection [";
      for (size_t i = 0; i < p.items.size(); ++i) out += (i ? ", " : "") + p.items[i].name;
      out += "]";
      break;
    }
    case LogicalKind::Sort: {
      const auto& s = static_cast<const LogicalSort&>(n);
      out += "Sort " + s.key_name + (s.descending ? " DESC" : " ASC");
      break;
    }
    case LogicalKind::Limit:
      out += "Limit " + std::to_string(static_cast<const LogicalLimit&>(n).limit);
      break;
  }
  out += "\n";
  if (n.child) print_node(*n.child, depth + 1, out);
}

}  // namespace

std::string print_logical_plan(const LogicalNode& root) {
  std::string out;
  print_node(root, 0, out);
  return out;
}

}  // namespace minicol
