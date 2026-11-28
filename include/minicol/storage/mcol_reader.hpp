#pragma once

#include <filesystem>
#include <vector>

#include "minicol/common/data_chunk.hpp"
#include "minicol/storage/mcol_format.hpp"

namespace minicol {

// Opens an MCOL file, validates the header and footer, and serves column chunks on demand.
//
// Construction reads only the header, schema and footer (never the data). Column chunks are
// fetched with pread(2), which carries its own offset and therefore makes every const method
// safe to call concurrently from several threads on the same reader.
class McolReader {
 public:
  explicit McolReader(const std::filesystem::path& path);
  ~McolReader();
  McolReader(const McolReader&) = delete;
  McolReader& operator=(const McolReader&) = delete;

  const McolMetadata& metadata() const noexcept { return metadata_; }
  const Schema& schema() const noexcept { return metadata_.schema; }
  size_t row_group_count() const noexcept { return metadata_.row_groups.size(); }
  uint64_t row_count() const noexcept { return metadata_.total_rows; }
  const std::filesystem::path& path() const noexcept { return path_; }

  // Reads and decodes one column chunk. Throws FormatError if the bytes are inconsistent.
  ColumnVector read_column_chunk(size_t row_group, size_t column) const;

  // Reads only the listed columns (in that order) of one row group.
  DataChunk read_row_group(size_t row_group, const std::vector<size_t>& columns) const;

 private:
  void read_exact(uint64_t offset, void* dst, size_t length) const;

  std::filesystem::path path_;
  int fd_ = -1;
  McolMetadata metadata_;
};

}  // namespace minicol
