#include "minicol/execution/operators.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <type_traits>

#include "minicol/common/error.hpp"
#include "minicol/execution/expression_eval.hpp"

namespace minicol {

bool PhysicalOperator::next(DataChunk& out) {
  Stopwatch sw;
  const bool produced = next_impl(out);
  inclusive_ns_ += sw.elapsed_ns();
  if (produced) rows_out_ += out.size();
  return produced;
}

// ---- TableScan ------------------------------------------------------------------------------

TableScanOperator::TableScanOperator(const McolReader& reader, ScanSpec spec)
    : reader_(reader), spec_(std::move(spec)) {
  for (size_t c : spec_.columns) types_.push_back(reader_.schema().column(c).type);
  if (spec_.batch_size == 0) throw ExecutionError("batch size must be positive");
}

bool TableScanOperator::load_next_group() {
  if (next_group_ >= spec_.row_groups.size()) return false;
  const size_t rg = spec_.row_groups[next_group_++];
  group_ = reader_.read_row_group(rg, spec_.columns);
  const RowGroupMeta& meta = reader_.metadata().row_groups[rg];
  group_rows_ = static_cast<size_t>(meta.row_count);
  offset_ = 0;
  for (size_t c : spec_.columns) bytes_read_ += meta.columns[c].length;
  ++groups_read_;
  return true;
}

bool TableScanOperator::next_impl(DataChunk& out) {
  for (;;) {
    if (offset_ >= group_rows_) {
      if (!load_next_group()) return false;
      if (group_rows_ == 0) continue;
    }
    const size_t n = std::min(spec_.batch_size, group_rows_ - offset_);
    rows_read_ += n;
    if (!spec_.predicate) {
      out.reset(types_);
      out.append_slice(group_, offset_, n);
      offset_ += n;
      return true;
    }
    raw_.reset(types_);
    raw_.append_slice(group_, offset_, n);
    offset_ += n;
    evaluate_predicate(*spec_.predicate, raw_, tri_);
    collect_true_rows(tri_, selection_);
    rows_filtered_ += n - selection_.size();
    if (selection_.empty()) continue;  // whole batch filtered out: pull the next one
    out.reset(types_);
    out.append_selected(raw_, selection_.data(), selection_.size());
    return true;
  }
}

// ---- Filter ---------------------------------------------------------------------------------

bool FilterOperator::next_impl(DataChunk& out) {
  while (child_->next(in_)) {
    evaluate_predicate(*predicate_, in_, tri_);
    collect_true_rows(tri_, selection_);
    rows_filtered_ += in_.size() - selection_.size();
    if (selection_.empty()) continue;
    out.reset(in_.types());
    out.append_selected(in_, selection_.data(), selection_.size());
    return true;
  }
  return false;
}

// ---- Projection -----------------------------------------------------------------------------

bool ProjectionOperator::next_impl(DataChunk& out) {
  if (!child_->next(in_)) return false;
  // Move columns out of the input batch instead of copying them; a column selected twice is
  // moved the first time and copied afterwards.
  std::vector<ColumnVector> cols;
  cols.reserve(inputs_.size());
  std::vector<int> moved_to(in_.column_count(), -1);
  for (size_t i = 0; i < inputs_.size(); ++i) {
    const size_t src = inputs_[i];
    if (moved_to[src] < 0) {
      moved_to[src] = static_cast<int>(i);
      cols.push_back(std::move(in_.column(src)));
    } else {
      cols.push_back(cols[static_cast<size_t>(moved_to[src])]);
    }
  }
  out = DataChunk();
  for (auto& c : cols) out.append_column(std::move(c));
  return true;
}

// ---- HashAggregate --------------------------------------------------------------------------

HashAggregateOperator::HashAggregateOperator(std::unique_ptr<PhysicalOperator> child,
                                             AggregateTable table, size_t batch_size)
    : PhysicalOperator(std::move(child)), table_(std::move(table)), batch_size_(batch_size) {}

HashAggregateOperator::HashAggregateOperator(AggregateTable merged, size_t batch_size)
    : PhysicalOperator(nullptr),
      table_(std::move(merged)),
      batch_size_(batch_size),
      drained_(true) {}

void HashAggregateOperator::drain_impl() {
  if (drained_) return;
  while (child_ && child_->next(in_)) table_.consume(in_);
  drained_ = true;
}

void HashAggregateOperator::drain() {
  Stopwatch sw;
  drain_impl();
  add_inclusive_ns(sw.elapsed_ns());
}

AggregateTable HashAggregateOperator::release_table() {
  drain_impl();
  return std::move(table_);
}

bool HashAggregateOperator::next_impl(DataChunk& out) {
  drain_impl();
  return table_.emit(out, batch_size_);
}

// ---- Sort -----------------------------------------------------------------------------------

namespace {

// NaN compares false against everything, which breaks the strict weak ordering std::stable_sort
// requires. NaN is ordered after every number, as in PostgreSQL.
template <class T>
bool value_less(const T& a, const T& b) {
  if constexpr (std::is_floating_point_v<T>) {
    if (std::isnan(a)) return false;
    if (std::isnan(b)) return true;
  }
  return a < b;
}

template <class T>
void sort_order(std::vector<uint32_t>& order, const ColumnVector& col, std::span<const T> data,
                bool desc) {
  const ValidityBitmap& v = col.validity();
  // NULLs sort last regardless of direction. stable_sort keeps input order for ties, which makes
  // the result deterministic.
  std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
    const bool na = !v.get_unchecked(a);
    const bool nb = !v.get_unchecked(b);
    if (na || nb) return !na && nb;
    return desc ? value_less(data[b], data[a]) : value_less(data[a], data[b]);
  });
}

}  // namespace

bool SortOperator::next_impl(DataChunk& out) {
  if (!sorted_) {
    DataChunk in;
    bool first = true;
    while (child_->next(in)) {
      if (first) {
        all_.reset(in.types());
        first = false;
      }
      all_.append_slice(in, 0, in.size());
    }
    order_.resize(all_.size());
    std::iota(order_.begin(), order_.end(), 0u);
    if (all_.size() > 1) {
      const ColumnVector& col = all_.column(key_);
      switch (col.type()) {
        case DataType::INT64:
          sort_order<int64_t>(order_, col, col.int64_data(), descending_);
          break;
        case DataType::FLOAT64:
          sort_order<double>(order_, col, col.float64_data(), descending_);
          break;
        case DataType::BOOLEAN:
          sort_order<uint8_t>(order_, col, col.bool_data(), descending_);
          break;
        case DataType::STRING:
          sort_order<std::string>(order_, col, col.string_data(), descending_);
          break;
      }
    }
    sorted_ = true;
  }
  if (cursor_ >= order_.size()) return false;
  const size_t n = std::min(batch_size_, order_.size() - cursor_);
  out.reset(all_.types());
  out.append_selected(all_, order_.data() + cursor_, n);
  cursor_ += n;
  return true;
}

// ---- Limit ----------------------------------------------------------------------------------

bool LimitOperator::next_impl(DataChunk& out) {
  if (remaining_ == 0) return false;
  if (!child_->next(in_)) return false;
  const size_t take = static_cast<size_t>(std::min<uint64_t>(remaining_, in_.size()));
  out.reset(in_.types());
  out.append_slice(in_, 0, take);
  remaining_ -= take;
  return true;
}

// ---- ChunkSource ----------------------------------------------------------------------------

bool ChunkSourceOperator::next_impl(DataChunk& out) {
  while (cursor_ < chunks_.size()) {
    DataChunk& c = chunks_[cursor_++];
    if (c.empty()) continue;
    out = std::move(c);
    return true;
  }
  return false;
}

}  // namespace minicol
