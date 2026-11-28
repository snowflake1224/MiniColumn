#include "minicol/common/data_chunk.hpp"

#include <stdexcept>

#include "minicol/common/error.hpp"

namespace minicol {

DataChunk::DataChunk(const std::vector<DataType>& types) {
  columns_.reserve(types.size());
  for (DataType t : types) columns_.emplace_back(t);
}

std::vector<DataType> DataChunk::types() const {
  std::vector<DataType> out;
  out.reserve(columns_.size());
  for (const auto& c : columns_) out.push_back(c.type());
  return out;
}

void DataChunk::set_row_count(size_t rows) {
  if (!columns_.empty()) throw TypeError("set_row_count is only valid for chunks without columns");
  zero_column_rows_ = rows;
}

void DataChunk::clear() noexcept {
  for (auto& c : columns_) c.clear();
  zero_column_rows_ = 0;
}

void DataChunk::reset(const std::vector<DataType>& types) {
  bool same = columns_.size() == types.size();
  for (size_t i = 0; same && i < types.size(); ++i) same = columns_[i].type() == types[i];
  if (same) {
    clear();
    return;
  }
  columns_.clear();
  columns_.reserve(types.size());
  for (DataType t : types) columns_.emplace_back(t);
  zero_column_rows_ = 0;
}

void DataChunk::append_column(ColumnVector column) {
  if (!columns_.empty() && column.size() != size()) {
    throw TypeError("append_column: column has " + std::to_string(column.size()) +
                    " rows but chunk has " + std::to_string(size()));
  }
  columns_.push_back(std::move(column));
}

void DataChunk::require_same_layout(const DataChunk& src) const {
  if (src.columns_.size() != columns_.size()) {
    throw TypeError("DataChunk column count mismatch: " + std::to_string(columns_.size()) + " vs " +
                    std::to_string(src.columns_.size()));
  }
  for (size_t i = 0; i < columns_.size(); ++i) {
    if (columns_[i].type() != src.columns_[i].type()) {
      throw TypeError("DataChunk column " + std::to_string(i) + " type mismatch");
    }
  }
}

void DataChunk::append_row_from(const DataChunk& src, size_t row) {
  require_same_layout(src);
  if (row >= src.size()) throw std::out_of_range("append_row_from: row out of range");
  if (columns_.empty()) {
    ++zero_column_rows_;
    return;
  }
  for (size_t i = 0; i < columns_.size(); ++i) columns_[i].append_from(src.columns_[i], row);
}

void DataChunk::append_slice(const DataChunk& src, size_t offset, size_t count) {
  require_same_layout(src);
  if (offset > src.size() || count > src.size() - offset) {
    throw std::out_of_range("append_slice out of range");
  }
  if (columns_.empty()) {
    zero_column_rows_ += count;
    return;
  }
  for (size_t i = 0; i < columns_.size(); ++i)
    columns_[i].append_range(src.columns_[i], offset, count);
}

void DataChunk::append_selected(const DataChunk& src, const uint32_t* selection, size_t count) {
  require_same_layout(src);
  if (columns_.empty()) {
    zero_column_rows_ += count;
    return;
  }
  for (size_t i = 0; i < columns_.size(); ++i) {
    columns_[i].append_selected(src.columns_[i], selection, count);
  }
}

Row DataChunk::row(size_t i) const {
  if (i >= size()) throw std::out_of_range("DataChunk::row out of range");
  Row r;
  r.reserve(columns_.size());
  for (const auto& c : columns_) r.push_back(c.get(i));
  return r;
}

void DataChunk::append_row(const Row& row) {
  if (row.size() != columns_.size()) {
    throw TypeError("append_row: expected " + std::to_string(columns_.size()) + " values, got " +
                    std::to_string(row.size()));
  }
  if (columns_.empty()) {
    ++zero_column_rows_;
    return;
  }
  // Validate every value first so a failure cannot leave the columns ragged.
  for (size_t i = 0; i < row.size(); ++i) {
    if (!is_null(row[i]) && value_type(row[i]) != columns_[i].type()) {
      throw TypeError("append_row: value " + std::to_string(i) + " has wrong type");
    }
  }
  for (size_t i = 0; i < row.size(); ++i) columns_[i].append(row[i]);
}

void DataChunk::validate() const {
  for (size_t i = 1; i < columns_.size(); ++i) {
    if (columns_[i].size() != columns_[0].size()) {
      throw MinicolError("inconsistent DataChunk: column " + std::to_string(i) + " has " +
                         std::to_string(columns_[i].size()) + " rows, column 0 has " +
                         std::to_string(columns_[0].size()));
    }
  }
}

}  // namespace minicol
