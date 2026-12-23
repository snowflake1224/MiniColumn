#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace minicol {

// One bit per row: 1 = valid (non-null), 0 = NULL. This is the same polarity
// Apache Arrow uses for its validity buffers.
//
// Invariants:
//   * words_.size() == ceil(size_ / 64)
//   * every bit at position >= size_ is zero (so equality and serialisation are simple)
//   * null_count_ == number of zero bits in [0, size_)
class ValidityBitmap {
 public:
  ValidityBitmap() = default;
  explicit ValidityBitmap(size_t size, bool valid = true);

  ValidityBitmap(const ValidityBitmap&) = default;
  ValidityBitmap& operator=(const ValidityBitmap&) = default;
  // Defaulted moves would leave size_ and null_count_ behind after words_ is emptied. These leave
  // the source empty, so a moved-from bitmap (and ColumnVector) still satisfies the invariants.
  ValidityBitmap(ValidityBitmap&& o) noexcept
      : words_(std::exchange(o.words_, {})),
        size_(std::exchange(o.size_, 0)),
        null_count_(std::exchange(o.null_count_, 0)) {}
  ValidityBitmap& operator=(ValidityBitmap&& o) noexcept {
    if (this != &o) {
      words_ = std::exchange(o.words_, {});
      size_ = std::exchange(o.size_, 0);
      null_count_ = std::exchange(o.null_count_, 0);
    }
    return *this;
  }

  size_t size() const noexcept { return size_; }
  bool empty() const noexcept { return size_ == 0; }
  size_t null_count() const noexcept { return null_count_; }
  bool has_nulls() const noexcept { return null_count_ != 0; }

  // Bounds-checked access (throws std::out_of_range).
  bool is_valid(size_t i) const;
  bool is_null(size_t i) const { return !is_valid(i); }

  // Unchecked access for hot loops. Caller guarantees i < size().
  bool get_unchecked(size_t i) const noexcept { return (words_[i >> 6] >> (i & 63)) & 1u; }

  void set_valid(size_t i) { set(i, true); }
  void set_null(size_t i) { set(i, false); }
  void set(size_t i, bool valid);

  void append(bool valid);
  // Appends src[offset, offset + count).
  void append_range(const ValidityBitmap& src, size_t offset, size_t count);

  // New bits take the value `valid`. Shrinking discards trailing bits.
  void resize(size_t new_size, bool valid = true);
  void clear() noexcept;
  void reserve(size_t bits);

  const std::vector<uint64_t>& words() const noexcept { return words_; }

  // Serialisation: ceil(size/8) bytes, bit j of byte k is row 8k+j. Padding bits are zero.
  std::vector<uint8_t> to_bytes() const;
  // Throws FormatError if byte_count != ceil(bit_count/8) or padding bits are non-zero.
  static ValidityBitmap from_bytes(const uint8_t* data, size_t byte_count, size_t bit_count);

  bool operator==(const ValidityBitmap& o) const { return size_ == o.size_ && words_ == o.words_; }

 private:
  void check_index(size_t i) const;
  void recount() noexcept;

  std::vector<uint64_t> words_;
  size_t size_ = 0;
  size_t null_count_ = 0;
};

}  // namespace minicol
