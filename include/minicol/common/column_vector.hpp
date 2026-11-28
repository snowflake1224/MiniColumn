#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include "minicol/common/types.hpp"
#include "minicol/common/validity_bitmap.hpp"

namespace minicol {

// A typed, contiguous column of values plus a validity bitmap.
//
//   INT64   -> std::vector<int64_t>
//   FLOAT64 -> std::vector<double>
//   BOOLEAN -> std::vector<uint8_t>     (never std::vector<bool>)
//   STRING  -> std::vector<std::string> (the on-disk form uses offsets + bytes)
//
// A NULL slot still occupies a position in the value buffer (holding 0 / false / "")
// so row i of the values always lines up with bit i of the bitmap. The bitmap, not
// the value, decides whether a row is NULL.
class ColumnVector {
 public:
  using Int64Buffer = std::vector<int64_t>;
  using Float64Buffer = std::vector<double>;
  using BoolBuffer = std::vector<uint8_t>;
  using StringBuffer = std::vector<std::string>;

  explicit ColumnVector(DataType type = DataType::INT64);

  // Adopt pre-built buffers (used by the MCOL reader). Sizes must match.
  static ColumnVector from_int64(Int64Buffer values, ValidityBitmap validity);
  static ColumnVector from_float64(Float64Buffer values, ValidityBitmap validity);
  static ColumnVector from_bool(BoolBuffer values, ValidityBitmap validity);
  static ColumnVector from_string(StringBuffer values, ValidityBitmap validity);

  DataType type() const noexcept { return type_; }
  size_t size() const noexcept { return validity_.size(); }
  bool empty() const noexcept { return validity_.empty(); }
  size_t capacity() const noexcept;
  size_t null_count() const noexcept { return validity_.null_count(); }
  const ValidityBitmap& validity() const noexcept { return validity_; }

  bool is_null(size_t i) const { return !validity_.is_valid(i); }
  bool is_valid(size_t i) const { return validity_.is_valid(i); }

  // Boxed access; slow, meant for tests, row baseline and result printing.
  Value get(size_t i) const;

  // Strict appends: the Value must be NULL or exactly this column's type.
  void append(const Value& v);
  void append_null();
  void append_int64(int64_t v);
  void append_float64(double v);
  void append_bool(bool v);
  void append_string(std::string v);

  // Copies of existing rows (types must match, otherwise TypeError).
  void append_from(const ColumnVector& src, size_t row);
  void append_range(const ColumnVector& src, size_t offset, size_t count);
  void append_selected(const ColumnVector& src, const uint32_t* selection, size_t count);

  // Grows with NULL rows or truncates.
  void resize(size_t new_size);
  void clear() noexcept;
  void reserve(size_t n);

  // Typed views. Throw TypeError if the column has a different type.
  std::span<const int64_t> int64_data() const;
  std::span<const double> float64_data() const;
  std::span<const uint8_t> bool_data() const;
  std::span<const std::string> string_data() const;

  // Approximate heap footprint (value buffers + bitmap).
  size_t memory_bytes() const;

  bool operator==(const ColumnVector& o) const;

 private:
  using Storage = std::variant<Int64Buffer, Float64Buffer, BoolBuffer, StringBuffer>;
  static Storage make_storage(DataType type);
  void require(DataType expected) const;

  DataType type_;
  Storage data_;
  ValidityBitmap validity_;
};

}  // namespace minicol
