#include "minicol/execution/aggregate_table.hpp"

#include <algorithm>

#include "minicol/common/error.hpp"

namespace minicol {

size_t AggregateTable::KeyHash::operator()(const std::vector<Value>& k) const {
  size_t h = 0x84222325cbf29ce4ULL;
  for (const auto& v : k) h = (h ^ hash_value(v)) * 0x100000001b3ULL + (h >> 29);
  return h;
}

bool AggregateTable::KeyEq::operator()(const std::vector<Value>& a,
                                       const std::vector<Value>& b) const {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (!values_identical(a[i], b[i])) return false;
  }
  return true;
}

AggregateTable::AggregateTable(std::vector<size_t> key_columns, std::vector<DataType> key_types,
                               std::vector<AggregateSpec> aggregates)
    : key_columns_(std::move(key_columns)),
      key_types_(std::move(key_types)),
      specs_(std::move(aggregates)),
      probe_(key_columns_.size()) {
  if (key_columns_.empty()) find_or_add({});  // global aggregate: the single group always exists
}

std::vector<DataType> AggregateTable::output_types() const {
  std::vector<DataType> t = key_types_;
  for (const auto& s : specs_) t.push_back(s.result_type);
  return t;
}

size_t AggregateTable::find_or_add(const std::vector<Value>& key) {
  auto it = index_.find(key);
  if (it != index_.end()) return it->second;
  const auto id = static_cast<uint32_t>(keys_.size());
  index_.emplace(key, id);
  keys_.push_back(key);
  accs_.resize(accs_.size() + specs_.size());
  return id;
}

namespace {

[[noreturn]] void overflow() {
  throw ExecutionError("integer overflow in SUM");
}

void set_probe_value(Value& dst, const ColumnVector& col, size_t i) {
  if (col.is_null(i)) {
    dst = Value{};
    return;
  }
  switch (col.type()) {
    case DataType::INT64:
      dst = col.int64_data()[i];
      break;
    case DataType::FLOAT64:
      dst = col.float64_data()[i];
      break;
    case DataType::BOOLEAN:
      dst = static_cast<bool>(col.bool_data()[i]);
      break;
    case DataType::STRING: {
      const std::string& s = col.string_data()[i];
      if (auto* cur = std::get_if<std::string>(&dst))
        cur->assign(s);  // reuse the buffer
      else
        dst = s;
      break;
    }
  }
}

}  // namespace

void AggregateTable::consume(const DataChunk& chunk) {
  const size_t n = chunk.size();
  if (n == 0) return;

  // 1) Group id per row.
  slots_.resize(n);
  if (key_columns_.empty()) {
    std::fill(slots_.begin(), slots_.end(), 0u);
  } else {
    for (size_t i = 0; i < n; ++i) {
      for (size_t k = 0; k < key_columns_.size(); ++k) {
        set_probe_value(probe_[k], chunk.column(key_columns_[k]), i);
      }
      auto it = index_.find(probe_);
      if (it != index_.end()) {
        slots_[i] = it->second;
      } else {
        slots_[i] = static_cast<uint32_t>(find_or_add(probe_));
      }
    }
  }

  // 2) One tight loop per aggregate over the whole batch.
  const size_t stride = specs_.size();
  for (size_t j = 0; j < stride; ++j) {
    const AggregateSpec& s = specs_[j];
    AggAccumulator* base = accs_.data() + j;
    if (s.func == AggFunc::CountStar) {
      for (size_t i = 0; i < n; ++i) ++base[slots_[i] * stride].count;
      continue;
    }
    const ColumnVector& col = chunk.column(static_cast<size_t>(s.arg));
    const ValidityBitmap& valid = col.validity();
    const bool all_valid = !valid.has_nulls();
    auto live = [&](size_t i) { return all_valid || valid.get_unchecked(i); };

    switch (s.func) {
      case AggFunc::Count:
        for (size_t i = 0; i < n; ++i) {
          if (live(i)) ++base[slots_[i] * stride].count;
        }
        break;
      case AggFunc::Sum:
      case AggFunc::Avg:
        if (s.arg_type == DataType::INT64) {
          const auto d = col.int64_data();
          for (size_t i = 0; i < n; ++i) {
            if (!live(i)) continue;
            AggAccumulator& a = base[slots_[i] * stride];
            ++a.count;
            if (s.func == AggFunc::Sum) {
              if (__builtin_add_overflow(a.isum, d[i], &a.isum)) overflow();
            } else {
              a.dsum += static_cast<double>(d[i]);
            }
          }
        } else {
          const auto d = col.float64_data();
          for (size_t i = 0; i < n; ++i) {
            if (!live(i)) continue;
            AggAccumulator& a = base[slots_[i] * stride];
            ++a.count;
            a.dsum += d[i];
          }
        }
        break;
      case AggFunc::Min:
      case AggFunc::Max: {
        const bool is_min = s.func == AggFunc::Min;
        if (s.arg_type == DataType::INT64) {
          const auto d = col.int64_data();
          for (size_t i = 0; i < n; ++i) {
            if (!live(i)) continue;
            AggAccumulator& a = base[slots_[i] * stride];
            if (a.count++ == 0 || (is_min ? d[i] < a.isum : d[i] > a.isum)) a.isum = d[i];
          }
        } else if (s.arg_type == DataType::FLOAT64) {
          const auto d = col.float64_data();
          for (size_t i = 0; i < n; ++i) {
            if (!live(i)) continue;
            AggAccumulator& a = base[slots_[i] * stride];
            if (a.count++ == 0 || (is_min ? d[i] < a.dsum : d[i] > a.dsum)) a.dsum = d[i];
          }
        } else {
          const auto d = col.string_data();
          for (size_t i = 0; i < n; ++i) {
            if (!live(i)) continue;
            AggAccumulator& a = base[slots_[i] * stride];
            if (a.count++ == 0 || (is_min ? d[i] < a.sval : d[i] > a.sval)) a.sval = d[i];
          }
        }
        break;
      }
      case AggFunc::CountStar:
        break;
    }
  }
}

void AggregateTable::add_value(AggAccumulator& a, const AggregateSpec& s, const Value& v) {
  if (s.func == AggFunc::CountStar) {
    ++a.count;
    return;
  }
  if (is_null(v)) return;
  switch (s.func) {
    case AggFunc::Count:
      ++a.count;
      break;
    case AggFunc::Sum:
    case AggFunc::Avg:
      ++a.count;
      if (s.arg_type == DataType::INT64) {
        if (s.func == AggFunc::Sum) {
          if (__builtin_add_overflow(a.isum, std::get<int64_t>(v), &a.isum)) overflow();
        } else {
          a.dsum += static_cast<double>(std::get<int64_t>(v));
        }
      } else {
        a.dsum += std::get<double>(v);
      }
      break;
    case AggFunc::Min:
    case AggFunc::Max: {
      const bool is_min = s.func == AggFunc::Min;
      const bool first = a.count++ == 0;
      if (s.arg_type == DataType::INT64) {
        const int64_t x = std::get<int64_t>(v);
        if (first || (is_min ? x < a.isum : x > a.isum)) a.isum = x;
      } else if (s.arg_type == DataType::FLOAT64) {
        const double x = std::get<double>(v);
        if (first || (is_min ? x < a.dsum : x > a.dsum)) a.dsum = x;
      } else {
        const auto& x = std::get<std::string>(v);
        if (first || (is_min ? x < a.sval : x > a.sval)) a.sval = x;
      }
      break;
    }
    case AggFunc::CountStar:
      break;
  }
}

void AggregateTable::consume_row(const Row& row) {
  std::vector<Value> key;
  key.reserve(key_columns_.size());
  for (size_t k : key_columns_) key.push_back(row.at(k));
  const size_t g = find_or_add(key);
  for (size_t j = 0; j < specs_.size(); ++j) {
    const AggregateSpec& s = specs_[j];
    add_value(acc(g, j), s, s.arg >= 0 ? row.at(static_cast<size_t>(s.arg)) : Value{});
  }
}

void AggregateTable::merge_acc(AggAccumulator& into, const AggAccumulator& from,
                               const AggregateSpec& s) {
  if (from.count == 0) return;
  switch (s.func) {
    case AggFunc::Count:
    case AggFunc::CountStar:
      into.count += from.count;
      break;
    case AggFunc::Sum:
    case AggFunc::Avg:
      into.count += from.count;
      if (__builtin_add_overflow(into.isum, from.isum, &into.isum)) overflow();
      into.dsum += from.dsum;
      break;
    case AggFunc::Min:
    case AggFunc::Max: {
      const bool is_min = s.func == AggFunc::Min;
      const bool first = into.count == 0;
      if (s.arg_type == DataType::INT64) {
        if (first || (is_min ? from.isum < into.isum : from.isum > into.isum))
          into.isum = from.isum;
      } else if (s.arg_type == DataType::FLOAT64) {
        if (first || (is_min ? from.dsum < into.dsum : from.dsum > into.dsum))
          into.dsum = from.dsum;
      } else {
        if (first || (is_min ? from.sval < into.sval : from.sval > into.sval))
          into.sval = from.sval;
      }
      into.count += from.count;
      break;
    }
  }
}

void AggregateTable::merge(const AggregateTable& other) {
  if (other.specs_.size() != specs_.size() || other.key_columns_.size() != key_columns_.size()) {
    throw ExecutionError("cannot merge aggregate tables with different shapes");
  }
  for (size_t g = 0; g < other.keys_.size(); ++g) {
    const size_t mine = find_or_add(other.keys_[g]);
    for (size_t j = 0; j < specs_.size(); ++j) merge_acc(acc(mine, j), other.acc(g, j), specs_[j]);
  }
}

Value AggregateTable::finalize(size_t g, size_t j) const {
  const AggregateSpec& s = specs_[j];
  const AggAccumulator& a = acc(g, j);
  switch (s.func) {
    case AggFunc::Count:
    case AggFunc::CountStar:
      return Value{a.count};
    case AggFunc::Sum:
      if (a.count == 0) return Value{};
      return s.arg_type == DataType::INT64 ? Value{a.isum} : Value{a.dsum};
    case AggFunc::Avg:
      if (a.count == 0) return Value{};
      return Value{a.dsum / static_cast<double>(a.count)};
    case AggFunc::Min:
    case AggFunc::Max:
      if (a.count == 0) return Value{};
      if (s.arg_type == DataType::INT64) return Value{a.isum};
      if (s.arg_type == DataType::FLOAT64) return Value{a.dsum};
      return Value{a.sval};
  }
  return Value{};
}

bool AggregateTable::emit(DataChunk& out, size_t batch_size) {
  out.reset(output_types());
  if (emit_cursor_ >= keys_.size()) return false;
  const size_t end = std::min(keys_.size(), emit_cursor_ + batch_size);
  for (size_t g = emit_cursor_; g < end; ++g) {
    for (size_t k = 0; k < key_columns_.size(); ++k) out.column(k).append(keys_[g][k]);
    for (size_t j = 0; j < specs_.size(); ++j)
      out.column(key_columns_.size() + j).append(finalize(g, j));
  }
  emit_cursor_ = end;
  return true;
}

}  // namespace minicol
