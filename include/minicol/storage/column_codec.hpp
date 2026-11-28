#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "minicol/common/column_vector.hpp"
#include "minicol/storage/mcol_format.hpp"

namespace minicol {

struct EncodedChunk {
  std::vector<uint8_t> bytes;
  uint64_t null_count = 0;
  bool has_stats = false;
  Value min;
  Value max;
};

// Serialises one column of one row group (type tag, row count, validity bitmap, values)
// and computes its statistics in the same pass.
EncodedChunk encode_column_chunk(const ColumnVector& column);

// Smallest possible encoded size of a chunk with this type and row count. Used by the reader
// to reject impossible footer entries before touching the data.
uint64_t min_encoded_chunk_size(DataType type, uint64_t rows);
// Exact encoded size for fixed-width types (INT64, FLOAT64, BOOLEAN). Strings return 0.
uint64_t fixed_encoded_chunk_size(DataType type, uint64_t rows);

// Parses a chunk, validating the type tag, row count, bitmap, offsets and trailing bytes.
// Throws FormatError on any inconsistency; never reads outside [data, data + length).
ColumnVector decode_column_chunk(const uint8_t* data, size_t length, DataType expected_type,
                                 uint64_t expected_rows);

}  // namespace minicol
