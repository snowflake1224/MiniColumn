#pragma once

#include <cstdint>
#include <vector>

#include "minicol/common/schema.hpp"
#include "minicol/common/types.hpp"

namespace minicol {

// Constants and in-memory metadata structures for the MCOL educational columnar file
// format. See docs/mcol-format.md for the byte-level layout. MCOL is NOT Parquet and is
// not compatible with it.

inline constexpr char kMcolMagic[4] = {'M', 'C', 'O', 'L'};
inline constexpr char kMcolTrailerMagic[4] = {'M', 'E', 'N', 'D'};
inline constexpr char kMcolFooterMagic[4] = {'M', 'F', 'T', 'R'};
inline constexpr uint32_t kMcolVersion = 1;

// magic(4) version(4) column_count(4) row_group_count(4) footer_offset(8) footer_length(8)
inline constexpr size_t kMcolFixedHeaderSize = 32;
inline constexpr size_t kMcolMaxColumns = 65535;
inline constexpr size_t kMcolMaxColumnNameBytes = 4096;
// Strings longer than this are not stored in min/max statistics (the chunk then has no stats).
inline constexpr size_t kMcolMaxStatsStringBytes = 1024;
inline constexpr size_t kDefaultRowGroupSize = 65536;

// Footer entry for one column chunk of one row group.
struct ColumnChunkMeta {
  DataType type = DataType::INT64;
  uint64_t offset = 0;  // absolute file offset of the chunk
  uint64_t length = 0;  // chunk length in bytes
  uint64_t null_count = 0;
  // Min/max over the non-NULL values. has_stats is false when the chunk is all NULL, a
  // float chunk contains NaN, or a string min/max is longer than kMcolMaxStatsStringBytes.
  // When false, readers must assume nothing about the values (pruning must not skip).
  bool has_stats = false;
  Value min;
  Value max;
};

struct RowGroupMeta {
  uint64_t row_count = 0;
  std::vector<ColumnChunkMeta> columns;
};

struct McolMetadata {
  uint32_t version = kMcolVersion;
  Schema schema;
  std::vector<RowGroupMeta> row_groups;
  uint64_t total_rows = 0;
  uint64_t file_size = 0;
};

}  // namespace minicol
