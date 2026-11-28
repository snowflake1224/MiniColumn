#include "minicol/common/column_vector.hpp"

#include <algorithm>
#include <stdexcept>

#include "minicol/common/error.hpp"

namespace minicol {

ColumnVector::Storage ColumnVector::make_storage(DataType type) {
  switch (type) {
    case DataType::INT64:
      return Int64Buffer{};
    case DataType::FLOAT64:
      return Float64Buffer{};
    case DataType::BOOLEAN:
      return BoolBuffer{};
    case DataType::STRING:
      return StringBuffer{};
  }
  throw TypeError("invalid data type");
}

ColumnVector::ColumnVector(DataType type) : type_(type), data_(make_storage(type)) {}

void ColumnVector::require(DataType expected) const {
  if (type_ != expected) {
    throw TypeError(std::string("column is ") + to_string(type_) + " but " + to_string(expected) +
                    " was requested");
  }
}

namespace {
template <class Buf>
void check_sizes(const Buf& values, const ValidityBitmap& validity) {
  if (values.size() != validity.size()) {
    throw TypeError("value buffer size " + std::to_string(values.size()) +
                    " does not match validity size " + std::to_string(validity.size()));
  }
}
}  // namespace

ColumnVector ColumnVector::from_int64(Int64Buffer values, ValidityBitmap validity) {
  check_sizes(values, validity);
  ColumnVector c(DataType::INT64);
  c.data_ = std::move(values);
  c.validity_ = std::move(validity);
  return c;
}
ColumnVector ColumnVector::from_float64(Float64Buffer values, ValidityBitmap validity) {
  check_sizes(values, validity);
  ColumnVector c(DataType::FLOAT64);
  c.data_ = std::move(values);
  c.validity_ = std::move(validity);
  return c;
}
ColumnVector ColumnVector::from_bool(BoolBuffer values, ValidityBitmap validity) {
  check_sizes(values, validity);
  ColumnVector c(DataType::BOOLEAN);
  c.data_ = std::move(values);
  c.validity_ = std::move(validity);
  return c;
}
ColumnVector ColumnVector::from_string(StringBuffer values, ValidityBitmap validity) {
  check_sizes(values, validity);
  ColumnVector c(DataType::STRING);
  c.data_ = std::move(values);
  c.validity_ = std::move(validity);
  return c;
}

size_t ColumnVector::capacity() const noexcept {
  return std::visit([](const auto& buf) { return buf.capacity(); }, data_);
}

Value ColumnVector::get(size_t i) const {
  if (!validity_.is_valid(i)) return Value{};
  switch (type_) {
    case DataType::INT64:
      return Value{std::get<Int64Buffer>(data_)[i]};
    case DataType::FLOAT64:
      return Value{std::get<Float64Buffer>(data_)[i]};
    case DataType::BOOLEAN:
      return Value{std::get<BoolBuffer>(data_)[i] != 0};
    case DataType::STRING:
      return Value{std::get<StringBuffer>(data_)[i]};
  }
  return Value{};
}

void ColumnVector::append_null() {
  std::visit(
      [](auto& buf) {
        using T = typename std::decay_t<decltype(buf)>::value_type;
        buf.push_back(T{});
      },
      data_);
  validity_.append(false);
}

void ColumnVector::append_int64(int64_t v) {
  require(DataType::INT64);
  std::get<Int64Buffer>(data_).push_back(v);
  validity_.append(true);
}
void ColumnVector::append_float64(double v) {
  require(DataType::FLOAT64);
  std::get<Float64Buffer>(data_).push_back(v);
  validity_.append(true);
}
void ColumnVector::append_bool(bool v) {
  require(DataType::BOOLEAN);
  std::get<BoolBuffer>(data_).push_back(v ? 1 : 0);
  validity_.append(true);
}
void ColumnVector::append_string(std::string v) {
  require(DataType::STRING);
  std::get<StringBuffer>(data_).push_back(std::move(v));
  validity_.append(true);
}

void ColumnVector::append(const Value& v) {
  if (minicol::is_null(v)) {  // qualified: the member is_null(size_t) would hide the free function
    append_null();
    return;
  }
  const DataType vt = value_type(v);
  if (vt != type_) {
    throw TypeError(std::string("cannot append ") + to_string(vt) + " value to " +
                    to_string(type_) + " column");
  }
  switch (type_) {
    case DataType::INT64:
      append_int64(std::get<int64_t>(v));
      break;
    case DataType::FLOAT64:
      append_float64(std::get<double>(v));
      break;
    case DataType::BOOLEAN:
      append_bool(std::get<bool>(v));
      break;
    case DataType::STRING:
      append_string(std::get<std::string>(v));
      break;
  }
}

void ColumnVector::append_from(const ColumnVector& src, size_t row) {
  if (src.type_ != type_) {
    throw TypeError(std::string("append_from type mismatch: ") + to_string(type_) + " <- " +
                    to_string(src.type_));
  }
  if (row >= src.size()) throw std::out_of_range("append_from: row out of range");
  const bool valid = src.validity_.get_unchecked(row);
  switch (type_) {
    case DataType::INT64:
      std::get<Int64Buffer>(data_).push_back(std::get<Int64Buffer>(src.data_)[row]);
      break;
    case DataType::FLOAT64:
      std::get<Float64Buffer>(data_).push_back(std::get<Float64Buffer>(src.data_)[row]);
      break;
    case DataType::BOOLEAN:
      std::get<BoolBuffer>(data_).push_back(std::get<BoolBuffer>(src.data_)[row]);
      break;
    case DataType::STRING:
      std::get<StringBuffer>(data_).push_back(std::get<StringBuffer>(src.data_)[row]);
      break;
  }
  validity_.append(valid);
}

void ColumnVector::append_range(const ColumnVector& src, size_t offset, size_t count) {
  if (src.type_ != type_) {
    throw TypeError(std::string("append_range type mismatch: ") + to_string(type_) + " <- " +
                    to_string(src.type_));
  }
  if (offset > src.size() || count > src.size() - offset) {
    throw std::out_of_range("append_range out of range");
  }
  if (&src == this) {
    const ColumnVector copy = src;
    append_range(copy, offset, count);
    return;
  }
  std::visit(
      [&](auto& dst) {
        using Buf = std::decay_t<decltype(dst)>;
        const auto& s = std::get<Buf>(src.data_);
        dst.insert(dst.end(), s.begin() + static_cast<std::ptrdiff_t>(offset),
                   s.begin() + static_cast<std::ptrdiff_t>(offset + count));
      },
      data_);
  validity_.append_range(src.validity_, offset, count);
}

void ColumnVector::append_selected(const ColumnVector& src, const uint32_t* selection,
                                   size_t count) {
  if (src.type_ != type_) {
    throw TypeError(std::string("append_selected type mismatch: ") + to_string(type_) + " <- " +
                    to_string(src.type_));
  }
  if (&src == this) throw std::logic_error("append_selected from self is not supported");
  std::visit(
      [&](auto& dst) {
        using Buf = std::decay_t<decltype(dst)>;
        const auto& s = std::get<Buf>(src.data_);
        dst.reserve(dst.size() + count);
        for (size_t k = 0; k < count; ++k) {
          MINICOL_ASSERT(selection[k] < s.size());
          dst.push_back(s[selection[k]]);
        }
      },
      data_);
  validity_.reserve(validity_.size() + count);
  if (!src.validity_.has_nulls()) {
    for (size_t k = 0; k < count; ++k) validity_.append(true);
  } else {
    for (size_t k = 0; k < count; ++k) validity_.append(src.validity_.get_unchecked(selection[k]));
  }
}

void ColumnVector::resize(size_t new_size) {
  const size_t old_size = size();
  std::visit(
      [&](auto& buf) {
        using T = typename std::decay_t<decltype(buf)>::value_type;
        buf.resize(new_size, T{});
      },
      data_);
  validity_.resize(new_size, /*valid=*/false);
  (void)old_size;
}

void ColumnVector::clear() noexcept {
  std::visit([](auto& buf) { buf.clear(); }, data_);
  validity_.clear();
}

void ColumnVector::reserve(size_t n) {
  std::visit([&](auto& buf) { buf.reserve(n); }, data_);
  validity_.reserve(n);
}

std::span<const int64_t> ColumnVector::int64_data() const {
  require(DataType::INT64);
  return std::get<Int64Buffer>(data_);
}
std::span<const double> ColumnVector::float64_data() const {
  require(DataType::FLOAT64);
  return std::get<Float64Buffer>(data_);
}
std::span<const uint8_t> ColumnVector::bool_data() const {
  require(DataType::BOOLEAN);
  return std::get<BoolBuffer>(data_);
}
std::span<const std::string> ColumnVector::string_data() const {
  require(DataType::STRING);
  return std::get<StringBuffer>(data_);
}

size_t ColumnVector::memory_bytes() const {
  size_t bytes = validity_.words().size() * sizeof(uint64_t);
  switch (type_) {
    case DataType::INT64:
      bytes += std::get<Int64Buffer>(data_).size() * sizeof(int64_t);
      break;
    case DataType::FLOAT64:
      bytes += std::get<Float64Buffer>(data_).size() * sizeof(double);
      break;
    case DataType::BOOLEAN:
      bytes += std::get<BoolBuffer>(data_).size();
      break;
    case DataType::STRING:
      for (const auto& s : std::get<StringBuffer>(data_)) bytes += sizeof(std::string) + s.size();
      break;
  }
  return bytes;
}

bool ColumnVector::operator==(const ColumnVector& o) const {
  if (type_ != o.type_ || size() != o.size()) return false;
  for (size_t i = 0; i < size(); ++i) {
    const bool vi = validity_.get_unchecked(i);
    if (vi != o.validity_.get_unchecked(i)) return false;
    if (!vi) continue;  // NULL slots compare equal regardless of the placeholder value
    if (get(i) != o.get(i)) return false;
  }
  return true;
}

}  // namespace minicol
