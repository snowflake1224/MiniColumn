#include "minicol/execution/physical_plan.hpp"

#include <cstdio>

#include "minicol/common/error.hpp"

namespace minicol {

PhysicalPlan::PhysicalPlan(std::unique_ptr<LogicalNode> logical) : root_(std::move(logical)) {
  for (LogicalNode* n = root_.get(); n != nullptr; n = n->child.get()) {
    switch (n->kind) {
      case LogicalKind::Scan:
        scan_ = static_cast<LogicalScan*>(n);
        break;
      case LogicalKind::Filter:
        filter_ = static_cast<LogicalFilter*>(n);
        break;
      case LogicalKind::Aggregate:
        aggregate_ = static_cast<LogicalAggregate*>(n);
        break;
      case LogicalKind::Projection:
        projection_ = static_cast<LogicalProjection*>(n);
        break;
      case LogicalKind::Sort:
        sort_ = static_cast<LogicalSort*>(n);
        break;
      case LogicalKind::Limit:
        limit_ = static_cast<LogicalLimit*>(n);
        break;
    }
  }
  if (!scan_ || !projection_) throw ExecutionError("malformed logical plan");
  for (const auto& it : projection_->items) {
    output_names_.push_back(it.name);
    output_types_.push_back(it.type);
  }
}

std::optional<uint64_t> PhysicalPlan::limit() const {
  if (!limit_) return std::nullopt;
  return limit_->limit;
}

const Expr* PhysicalPlan::predicate() const {
  if (scan_->pushed_predicate) return scan_->pushed_predicate.get();
  if (filter_) return filter_->predicate.get();
  return nullptr;
}

RowGroupSelection PhysicalPlan::select_row_groups(const McolMetadata& meta) const {
  RowGroupSelection sel;
  sel.total = meta.row_groups.size();
  for (size_t rg = 0; rg < meta.row_groups.size(); ++rg) {
    if (scan_->prune_predicate &&
        can_skip_row_group(*scan_->prune_predicate, scan_->columns, meta.row_groups[rg])) {
      ++sel.skipped;
    } else {
      sel.kept.push_back(rg);
    }
  }
  return sel;
}

AggregateTable PhysicalPlan::make_aggregate_table() const {
  if (!aggregate_) throw ExecutionError("plan has no aggregate");
  std::vector<AggregateSpec> specs;
  for (const auto& a : aggregate_->aggregates) {
    specs.push_back({a.func, a.arg_column, a.arg_type, a.result_type});
  }
  return AggregateTable(aggregate_->group_keys, aggregate_->key_types, std::move(specs));
}

Fragment PhysicalPlan::make_fragment(const McolReader& reader, std::vector<size_t> row_groups,
                                     size_t batch_size) const {
  Fragment f;
  ScanSpec spec;
  spec.columns = scan_->columns;
  spec.predicate = scan_->pushed_predicate.get();
  spec.row_groups = std::move(row_groups);
  spec.batch_size = batch_size;
  auto scan = std::make_unique<TableScanOperator>(reader, std::move(spec));
  f.scan = scan.get();
  std::unique_ptr<PhysicalOperator> top = std::move(scan);

  if (filter_) {
    auto filter = std::make_unique<FilterOperator>(std::move(top), filter_->predicate.get());
    f.filter = filter.get();
    top = std::move(filter);
  }
  if (aggregate_) {
    auto agg =
        std::make_unique<HashAggregateOperator>(std::move(top), make_aggregate_table(), batch_size);
    f.aggregate = agg.get();
    top = std::move(agg);
  }
  f.root = std::move(top);
  return f;
}

PostPipeline PhysicalPlan::make_post_pipeline(std::unique_ptr<PhysicalOperator> source,
                                              size_t batch_size) const {
  PostPipeline p;
  std::vector<size_t> inputs;
  for (const auto& it : projection_->items) inputs.push_back(it.input);
  auto proj = std::make_unique<ProjectionOperator>(std::move(source), std::move(inputs));
  p.projection = proj.get();
  std::unique_ptr<PhysicalOperator> top = std::move(proj);
  if (sort_) {
    auto s =
        std::make_unique<SortOperator>(std::move(top), sort_->key, sort_->descending, batch_size);
    p.sort = s.get();
    top = std::move(s);
  }
  if (limit_) {
    auto l = std::make_unique<LimitOperator>(std::move(top), limit_->limit);
    p.limit = l.get();
    top = std::move(l);
  }
  p.root = std::move(top);
  return p;
}

namespace {

std::string fmt_ms(uint64_t ns) {
  char buf[48];
  std::snprintf(buf, sizeof(buf), "%.3f ms", static_cast<double>(ns) / 1e6);
  return buf;
}

std::string metrics(const QueryProfile* prof, const char* key) {
  if (!prof) return "";
  const OperatorProfile* o = prof->find(key);
  if (!o) return "";
  return "   [rows out: " + std::to_string(o->rows_out) + ", self time: " + fmt_ms(o->self_ns) +
         "]";
}

}  // namespace

std::string PhysicalPlan::describe(const QueryProfile* prof) const {
  std::string out;
  int depth = 0;
  auto line = [&](const std::string& text, const char* key) {
    out += std::string(static_cast<size_t>(depth) * 2, ' ') + text + metrics(prof, key) + "\n";
    ++depth;
  };
  if (limit_) line("Limit " + std::to_string(limit_->limit), "limit");
  if (sort_)
    line("Sort " + sort_->key_name + (sort_->descending ? " DESC" : " ASC") + " (NULLs last)",
         "sort");
  {
    std::string cols;
    for (size_t i = 0; i < projection_->items.size(); ++i)
      cols += (i ? ", " : "") + projection_->items[i].name;
    line("Projection [" + cols + "]", "projection");
  }
  if (aggregate_) {
    std::string keys, aggs;
    for (size_t i = 0; i < aggregate_->key_names.size(); ++i)
      keys += (i ? ", " : "") + aggregate_->key_names[i];
    for (size_t i = 0; i < aggregate_->aggregates.size(); ++i)
      aggs += (i ? ", " : "") + aggregate_->aggregates[i].label;
    line("HashAggregate final: merge partial states, keys=[" + keys + "] aggs=[" + aggs + "]",
         "aggregate_final");
    line("HashAggregate partial (one local hash table per row group)", "aggregate_partial");
  } else {
    line("Concatenate row-group results in row-group order", "");
  }
  if (filter_) line("Filter " + filter_->predicate->to_string(), "filter");
  {
    std::string t = "TableScan " + scan_->table + " columns=[" + scan_column_names(*scan_) + "] (" +
                    std::to_string(scan_->columns.size()) + " of " +
                    std::to_string(scan_->schema.size()) + ")";
    if (scan_->pushed_predicate) t += " pushed filter: " + scan_->pushed_predicate->to_string();
    if (scan_->prune_predicate) {
      t += " | row-group pruning on: " + scan_->prune_predicate->to_string();
    }
    if (prof) {
      t += " | row groups: " + std::to_string(prof->row_groups_total - prof->row_groups_skipped) +
           " read, " + std::to_string(prof->row_groups_skipped) + " skipped of " +
           std::to_string(prof->row_groups_total);
    }
    line(t, "scan");
  }
  return out;
}

}  // namespace minicol
