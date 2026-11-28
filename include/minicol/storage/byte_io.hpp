#pragma once

#include <bit>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "minicol/common/error.hpp"

namespace minicol {

// Explicit little-endian encoding. We never memcpy a C++ struct to disk: padding and
// byte order are platform details, the file format must not depend on them.

inline void store_u32(uint8_t* out, uint32_t v) {
  for (int i = 0; i < 4; ++i) out[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFFu);
}
inline void store_u64(uint8_t* out, uint64_t v) {
  for (int i = 0; i < 8; ++i) out[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFFu);
}
inline uint32_t load_u32(const uint8_t* in) {
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(in[i]) << (8 * i);
  return v;
}
inline uint64_t load_u64(const uint8_t* in) {
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(in[i]) << (8 * i);
  return v;
}

// Appends little-endian values to a growing buffer.
class ByteWriter {
 public:
  void u8(uint8_t v) {
    const size_t pos = buf_.size();
    buf_.resize(pos + 1);
    buf_[pos] = v;
  }
  void u32(uint32_t v) {
    uint8_t tmp[4];
    store_u32(tmp, v);
    bytes(tmp, 4);
  }
  void u64(uint64_t v) {
    uint8_t tmp[8];
    store_u64(tmp, v);
    bytes(tmp, 8);
  }
  void i64(int64_t v) { u64(static_cast<uint64_t>(v)); }
  void f64(double v) { u64(std::bit_cast<uint64_t>(v)); }
  void bytes(const void* data, size_t n) {
    if (n == 0) return;
    const size_t pos = buf_.size();
    buf_.resize(pos + n);
    std::memcpy(buf_.data() + pos, data, n);
  }
  void reserve(size_t n) { buf_.reserve(n); }

  // Bulk encoders: a straight memcpy on little-endian hosts, a loop elsewhere.
  void i64_array(const int64_t* values, size_t n) {
    if constexpr (std::endian::native == std::endian::little) {
      bytes(values, n * sizeof(int64_t));
    } else {
      for (size_t i = 0; i < n; ++i) i64(values[i]);
    }
  }
  void f64_array(const double* values, size_t n) {
    if constexpr (std::endian::native == std::endian::little) {
      bytes(values, n * sizeof(double));
    } else {
      for (size_t i = 0; i < n; ++i) f64(values[i]);
    }
  }

  size_t size() const noexcept { return buf_.size(); }
  const std::vector<uint8_t>& data() const noexcept { return buf_; }
  std::vector<uint8_t> take() { return std::move(buf_); }

 private:
  std::vector<uint8_t> buf_;
};

// Bounds-checked sequential reader over a byte range. Every read that would run past
// the end throws FormatError instead of reading out of bounds.
class ByteReader {
 public:
  ByteReader(const uint8_t* data, size_t size, std::string context)
      : data_(data), size_(size), context_(std::move(context)) {}

  size_t position() const noexcept { return pos_; }
  size_t remaining() const noexcept { return size_ - pos_; }

  uint8_t u8() { return *take(1); }
  uint32_t u32() { return load_u32(take(4)); }
  uint64_t u64() { return load_u64(take(8)); }
  int64_t i64() { return static_cast<int64_t>(u64()); }
  double f64() { return std::bit_cast<double>(u64()); }

  // Returns a pointer to the next n bytes and advances.
  const uint8_t* take(size_t n) {
    if (n > remaining()) {
      throw FormatError("truncated data in " + context_ + ": need " + std::to_string(n) +
                        " bytes at offset " + std::to_string(pos_) + " but only " +
                        std::to_string(remaining()) + " remain");
    }
    const uint8_t* p = data_ + pos_;
    pos_ += n;
    return p;
  }

 private:
  const uint8_t* data_;
  size_t size_;
  size_t pos_ = 0;
  std::string context_;
};

}  // namespace minicol
