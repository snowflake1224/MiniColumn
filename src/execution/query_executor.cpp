#include "minicol/execution/query_executor.hpp"

#include <algorithm>
#include <exception>
#include <future>

#include "minicol/concurrency/thread_pool.hpp"
#include "minicol/execution/expression_eval.hpp"

namespace minicol {

namespace {

// Everything one row-group task produces. Owned by the task, handed to the coordinator on return.
struct FragmentOutput {
  std::optional<AggregateTable> table;
  std::vector<DataChunk> chunks;
  uint64_t rows_read = 0, rows_filtered = 0, bytes_read = 0;
  uint64_t scan_rows = 0, scan_ns = 0;
  uint64_t filter_rows = 0, filter_ns = 0;
  uint64_t agg_groups = 0, agg_ns = 0;
  bool has_filter = false;
};

FragmentOutput run_fragment(const PhysicalPlan& plan, const McolReader& reader, size_t row_group,
                            size_t batch_size) {
  Fragment f = plan.make_fragment(reader, {row_group}, batch_size);
  FragmentOutput o;
  if (f.aggregate) {
    f.aggregate->drain();
    o.agg_ns = f.aggregate->self_ns();
    AggregateTable t = f.aggregate->release_table();
    o.agg_groups = t.group_count();
    o.table = std::move(t);
  } else {
    DataChunk c;
    while (f.root->next(c)) o.chunks.push_back(std::move(c));
  }
  o.rows_read = f.scan->rows_read();
  o.rows_filtered = f.scan->rows_filtered();
  o.bytes_read = f.scan->bytes_read();
  o.scan_rows = f.scan->rows_out();
  o.scan_ns = f.scan->self_ns();
  if (f.filter) {
    o.has_filter = true;
    o.rows_filtered += f.filter->rows_filtered();
    o.filter_rows = f.filter->rows_out();
    o.filter_ns = f.filter->self_ns();
  }
  return o;
}

void fill_result_schema(const PhysicalPlan& plan, QueryResult& r) {
  r.column_names = plan.output_names();
  r.column_types = plan.output_types();
}

void drain_into(PhysicalOperator& root, QueryResult& r) {
  DataChunk c;
  while (root.next(c)) r.chunks.push_back(std::move(c));
}

void add_post_profile(const PostPipeline& post, QueryProfile& p) {
  auto add = [&](const char* key, const PhysicalOperator* op) {
    if (!op) return;
    auto& e = p.get_or_add(key);
    e.rows_out += op->rows_out();
    e.self_ns += op->self_ns();
  };
  add("limit", post.limit);
  add("sort", post.sort);
  add("projection", post.projection);
}

// Top-down order of operators in profile output.
void order_profile(QueryProfile& p) {
  static const char* kOrder[] = {
      "limit", "sort", "projection", "aggregate_final", "aggregate_partial", "filter", "scan"};
  std::vector<OperatorProfile> sorted;
  for (const char* k : kOrder) {
    if (const OperatorProfile* o = p.find(k)) sorted.push_back(*o);
  }
  p.operators = std::move(sorted);
}

}  // namespace

QueryResult execute_plan(const PhysicalPlan& plan, const McolReader& reader,
                         const ExecutionOptions& options) {
  Stopwatch total;
  QueryResult result;
  fill_result_schema(plan, result);
  QueryProfile& prof = result.profile;
  const size_t batch = options.batch_size;

  const RowGroupSelection sel = plan.select_row_groups(reader.metadata());
  prof.row_groups_total = sel.total;
  prof.row_groups_skipped = sel.skipped;
  prof.columns_read = plan.scan().columns.size();

  const bool short_circuit = !plan.has_aggregate() && !plan.has_sort() && plan.limit().has_value();
  size_t threads = std::max<size_t>(1, options.threads);
  if (short_circuit) threads = 1;
  threads = std::min(threads, std::max<size_t>(1, sel.kept.size()));
  prof.threads = threads;

  std::vector<FragmentOutput> outs;
  outs.reserve(sel.kept.size());
  if (threads == 1) {
    uint64_t rows = 0;
    for (size_t rg : sel.kept) {
      outs.push_back(run_fragment(plan, reader, rg, batch));
      for (const auto& c : outs.back().chunks) rows += c.size();
      if (short_circuit && rows >= *plan.limit()) break;
    }
  } else {
    ThreadPool pool(threads);
    std::vector<std::future<FragmentOutput>> futures;
    futures.reserve(sel.kept.size());
    for (size_t rg : sel.kept) {
      futures.push_back(pool.submit(
          [&plan, &reader, rg, batch] { return run_fragment(plan, reader, rg, batch); }));
    }
    // Wait for every task before propagating an error: tasks reference this frame's locals.
    std::exception_ptr first_error;
    for (auto& fut : futures) {
      try {
        outs.push_back(fut.get());
      } catch (...) {
        if (!first_error) first_error = std::current_exception();
      }
    }
    if (first_error) std::rethrow_exception(first_error);
  }

  // Fragment-level metrics.
  bool any_filter = false;
  for (const auto& o : outs) {
    prof.rows_read += o.rows_read;
    prof.rows_filtered += o.rows_filtered;
    prof.bytes_read += o.bytes_read;
    auto& scan = prof.get_or_add("scan");
    scan.rows_out += o.scan_rows;
    scan.self_ns += o.scan_ns;
    if (o.has_filter) {
      any_filter = true;
      auto& f = prof.get_or_add("filter");
      f.rows_out += o.filter_rows;
      f.self_ns += o.filter_ns;
    }
    if (plan.has_aggregate()) {
      auto& a = prof.get_or_add("aggregate_partial");
      a.rows_out += o.agg_groups;
      a.self_ns += o.agg_ns;
    }
  }
  (void)any_filter;
  if (outs.empty()) prof.get_or_add("scan");

  // Coordinator: merge in row-group order, then run the post pipeline.
  std::unique_ptr<PhysicalOperator> source;
  HashAggregateOperator* final_agg = nullptr;
  uint64_t merge_ns = 0;
  if (plan.has_aggregate()) {
    Stopwatch sw;
    AggregateTable merged = plan.make_aggregate_table();
    for (const auto& o : outs) merged.merge(*o.table);
    merge_ns = sw.elapsed_ns();
    auto agg = std::make_unique<HashAggregateOperator>(std::move(merged), batch);
    final_agg = agg.get();
    source = std::move(agg);
  } else {
    std::vector<DataChunk> all;
    for (auto& o : outs) {
      for (auto& c : o.chunks) all.push_back(std::move(c));
    }
    source = std::make_unique<ChunkSourceOperator>(std::move(all));
  }
  PostPipeline post = plan.make_post_pipeline(std::move(source), batch);
  drain_into(*post.root, result);

  if (final_agg) {
    auto& e = prof.get_or_add("aggregate_final");
    e.rows_out = final_agg->rows_out();
    e.self_ns = final_agg->self_ns() + merge_ns;
  }
  add_post_profile(post, prof);
  order_profile(prof);
  prof.rows_emitted = result.row_count();
  prof.total_ms = total.elapsed_ms();
  return result;
}

QueryResult execute_row_baseline(const PhysicalPlan& plan, const McolReader& reader,
                                 size_t batch_size) {
  Stopwatch total;
  QueryResult result;
  fill_result_schema(plan, result);
  QueryProfile& prof = result.profile;
  const LogicalScan& scan = plan.scan();
  const Expr* pred = plan.predicate();
  prof.threads = 1;
  prof.row_groups_total = reader.metadata().row_groups.size();
  prof.columns_read = scan.columns.size();

  std::vector<DataType> scan_types;
  for (size_t c : scan.columns) scan_types.push_back(reader.schema().column(c).type);

  std::optional<AggregateTable> table;
  if (plan.has_aggregate()) table = plan.make_aggregate_table();
  std::vector<DataChunk> kept;

  for (size_t rg = 0; rg < prof.row_groups_total; ++rg) {
    DataChunk group = reader.read_row_group(rg, scan.columns);
    const RowGroupMeta& meta = reader.metadata().row_groups[rg];
    for (size_t c : scan.columns) prof.bytes_read += meta.columns[c].length;
    for (size_t i = 0; i < group.size(); ++i) {
      Row row = group.row(i);  // one boxed row at a time
      ++prof.rows_read;
      if (pred && evaluate_predicate_row(*pred, row) != kTriTrue) {
        ++prof.rows_filtered;
        continue;
      }
      if (table) {
        table->consume_row(row);
      } else {
        if (kept.empty() || kept.back().size() >= batch_size) {
          kept.emplace_back();
          kept.back().reset(scan_types);
        }
        kept.back().append_row(row);
      }
    }
  }

  std::unique_ptr<PhysicalOperator> source;
  if (table)
    source = std::make_unique<HashAggregateOperator>(std::move(*table), batch_size);
  else
    source = std::make_unique<ChunkSourceOperator>(std::move(kept));
  PostPipeline post = plan.make_post_pipeline(std::move(source), batch_size);
  drain_into(*post.root, result);
  prof.rows_emitted = result.row_count();
  prof.total_ms = total.elapsed_ms();
  return result;
}

}  // namespace minicol
