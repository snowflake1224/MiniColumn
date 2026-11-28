#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

#include "minicol/common/data_chunk.hpp"
#include "minicol/common/schema.hpp"
#include "minicol/storage/mcol_format.hpp"

namespace minicol {

// Writes an MCOL file one row group at a time.
//
//   1. constructor: opens "<path>.tmp" and writes a provisional header (footer_offset = 0)
//   2. write_row_group(): appends one column chunk per schema column
//   3. finish(): writes the footer + trailer, seeks back to patch the header, flushes, and
//      atomically renames the temp file onto the final path
//
// If the writer is destroyed without finish() (or any step throws), the temp file is deleted,
// so a crashed import can never leave something that looks like a valid file behind.
class McolWriter {
 public:
  McolWriter(std::filesystem::path path, Schema schema);
  ~McolWriter();
  McolWriter(const McolWriter&) = delete;
  McolWriter& operator=(const McolWriter&) = delete;

  // `chunk` must have exactly the schema's column layout. Empty chunks are ignored.
  void write_row_group(const DataChunk& chunk);
  void finish();

  const Schema& schema() const noexcept { return schema_; }
  uint64_t rows_written() const noexcept { return rows_written_; }
  size_t row_groups_written() const noexcept { return groups_.size(); }

 private:
  void write_bytes(const void* data, size_t n);
  void abort_and_cleanup() noexcept;

  std::filesystem::path final_path_;
  std::filesystem::path tmp_path_;
  Schema schema_;
  std::ofstream out_;
  uint64_t offset_ = 0;
  uint64_t rows_written_ = 0;
  std::vector<RowGroupMeta> groups_;
  bool finished_ = false;
};

// Convenience for tests and tools: writes all chunks as row groups and finishes.
void write_mcol_file(const std::filesystem::path& path, const Schema& schema,
                     const std::vector<DataChunk>& row_groups);

}  // namespace minicol
