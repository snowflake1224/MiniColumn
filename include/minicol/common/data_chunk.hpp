#pragma once

#include <cstddef>
#include <vector>

#include "minicol/common/column_vector.hpp"
#include "minicol/common/types.hpp"

namespace minicol {

// Default number of rows an operator produces per call (the "vector size").
// 2048 keeps a batch of a few columns inside L1/L2 cache while still amortising the
// per-call virtual-dispatch and bookkeeping overhead over thousands of rows.
constexpr size_t kBatchSize = 2048;

// A horizontal slice of a table: one ColumnVector per column, all with the same
// number of rows. The unit of data that flows between physical operators.
//
// A chunk may have zero columns but a non-zero row count (e.g. the scan feeding
// `SELECT COUNT(*) FROM t` reads no columns, only row counts).
class DataChunk {
 public:
  DataChunk() = default;
  explicit DataChunk(const std::vector<DataType>& types);

  size_t column_count() const noexcept { return columns_.size(); }
  size_t size() const noexcept { return columns_.empty() ? zero_column_rows_ : columns_[0].size(); }
  bool empty() const noexcept { return size() == 0; }

  ColumnVector& column(size_t i) { return columns_.at(i); }
  const ColumnVector& column(size_t i) const { return columns_.at(i); }
  std::vector<DataType> types() const;

  // Only meaningful for chunks without columns.
  void set_row_count(size_t rows);

  // Removes all rows but keeps the column layout (and buffer capacity).
  void clear() noexcept;
  // Makes the chunk empty with exactly this layout; reuses buffers if it already matches.
  void reset(const std::vector<DataType>& types);

  // Adds a column; its length must equal size() unless the chunk has no columns.
  void append_column(ColumnVector column);

  void append_row_from(const DataChunk& src, size_t row);
  void append_slice(const DataChunk& src, size_t offset, size_t count);
  void append_selected(const DataChunk& src, const uint32_t* selection, size_t count);

  Row row(size_t i) const;
  void append_row(const Row& row);

  // Throws MinicolError if the columns disagree about the number of rows.
  void validate() const;

  void swap(DataChunk& other) noexcept {
    columns_.swap(other.columns_);
    std::swap(zero_column_rows_, other.zero_column_rows_);
  }

 private:
  void require_same_layout(const DataChunk& src) const;

  std::vector<ColumnVector> columns_;
  size_t zero_column_rows_ = 0;
};

}  // namespace minicol
