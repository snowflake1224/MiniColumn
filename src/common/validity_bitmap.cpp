#include "minicol/common/validity_bitmap.hpp"

#include <bit>
#include <stdexcept>
#include <string>

#include "minicol/common/error.hpp"

namespace minicol {

ValidityBitmap::ValidityBitmap(size_t size, bool valid) {
  resize(size, valid);
}

void ValidityBitmap::check_index(size_t i) const {
  if (i >= size_) {
    throw std::out_of_range("ValidityBitmap index " + std::to_string(i) + " out of range (size " +
                            std::to_string(size_) + ")");
  }
}

bool ValidityBitmap::is_valid(size_t i) const {
  check_index(i);
  return get_unchecked(i);
}

void ValidityBitmap::set(size_t i, bool valid) {
  check_index(i);
  const bool current = get_unchecked(i);
  if (current == valid) return;
  const uint64_t mask = uint64_t{1} << (i & 63);
  if (valid) {
    words_[i >> 6] |= mask;
    --null_count_;
  } else {
    words_[i >> 6] &= ~mask;
    ++null_count_;
  }
}

void ValidityBitmap::append(bool valid) {
  if ((size_ & 63) == 0) words_.push_back(0);
  if (valid) {
    words_[size_ >> 6] |= uint64_t{1} << (size_ & 63);
  } else {
    ++null_count_;
  }
  ++size_;
}

void ValidityBitmap::append_range(const ValidityBitmap& src, size_t offset, size_t count) {
  if (offset > src.size_ || count > src.size_ - offset) {
    throw std::out_of_range("ValidityBitmap::append_range out of range");
  }
  if (&src == this) {
    const ValidityBitmap copy = src;
    append_range(copy, offset, count);
    return;
  }
  reserve(size_ + count);
  if (!src.has_nulls()) {
    for (size_t i = 0; i < count; ++i) append(true);
  } else {
    for (size_t i = 0; i < count; ++i) append(src.get_unchecked(offset + i));
  }
}

void ValidityBitmap::recount() noexcept {
  size_t valid = 0;
  for (uint64_t w : words_) valid += static_cast<size_t>(std::popcount(w));
  null_count_ = size_ - valid;
}

void ValidityBitmap::resize(size_t new_size, bool valid) {
  if (new_size < size_) {
    size_ = new_size;
    words_.resize((new_size + 63) / 64);
    if (new_size % 64 != 0) words_.back() &= (uint64_t{1} << (new_size % 64)) - 1;
    recount();
  } else if (new_size > size_) {
    const size_t old_size = size_;
    words_.resize((new_size + 63) / 64, 0);
    if (valid) {
      for (size_t i = old_size; i < new_size; ++i) words_[i >> 6] |= uint64_t{1} << (i & 63);
    } else {
      null_count_ += new_size - old_size;
    }
    size_ = new_size;
  }
}

void ValidityBitmap::clear() noexcept {
  words_.clear();
  size_ = 0;
  null_count_ = 0;
}

void ValidityBitmap::reserve(size_t bits) {
  words_.reserve((bits + 63) / 64);
}

std::vector<uint8_t> ValidityBitmap::to_bytes() const {
  const size_t byte_count = (size_ + 7) / 8;
  std::vector<uint8_t> out(byte_count);
  for (size_t k = 0; k < byte_count; ++k) {
    out[k] = static_cast<uint8_t>((words_[k / 8] >> (8 * (k % 8))) & 0xFFu);
  }
  return out;
}

ValidityBitmap ValidityBitmap::from_bytes(const uint8_t* data, size_t byte_count,
                                          size_t bit_count) {
  if (byte_count != (bit_count + 7) / 8) {
    throw FormatError("validity bitmap byte length " + std::to_string(byte_count) +
                      " does not match row count " + std::to_string(bit_count));
  }
  ValidityBitmap bm;
  bm.size_ = bit_count;
  bm.words_.assign((bit_count + 63) / 64, 0);
  for (size_t k = 0; k < byte_count; ++k) {
    bm.words_[k / 8] |= static_cast<uint64_t>(data[k]) << (8 * (k % 8));
  }
  if (bit_count % 64 != 0 && !bm.words_.empty()) {
    const uint64_t padding_mask = ~((uint64_t{1} << (bit_count % 64)) - 1);
    if ((bm.words_.back() & padding_mask) != 0) {
      throw FormatError("validity bitmap has non-zero padding bits");
    }
  }
  bm.recount();
  return bm;
}

}  // namespace minicol
