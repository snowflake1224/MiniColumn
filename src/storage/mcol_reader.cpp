#include "minicol/storage/mcol_reader.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <limits>

#include "minicol/common/error.hpp"
#include "minicol/storage/byte_io.hpp"
#include "minicol/storage/column_codec.hpp"

namespace minicol {

namespace {

Value read_stats_value(ByteReader& r, DataType type) {
  switch (type) {
    case DataType::INT64:
      return Value{r.i64()};
    case DataType::FLOAT64:
      return Value{r.f64()};
    case DataType::BOOLEAN: {
      const uint8_t b = r.u8();
      if (b > 1) throw FormatError("BOOLEAN statistic is not 0 or 1");
      return Value{b != 0};
    }
    case DataType::STRING: {
      const uint32_t len = r.u32();
      if (len > kMcolMaxStatsStringBytes) throw FormatError("string statistic is too long");
      const uint8_t* p = r.take(len);
      return Value{std::string(reinterpret_cast<const char*>(p), len)};
    }
  }
  throw FormatError("invalid statistic type");
}

bool stats_ordered(const Value& mn, const Value& mx) {
  // Same-alternative variants compare with operator<=, which is what we want here.
  return mn <= mx;
}

}  // namespace

McolReader::McolReader(const std::filesystem::path& path) : path_(path) {
  fd_ = ::open(path_.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd_ < 0) {
    throw IoError("cannot open '" + path_.string() + "': " + std::strerror(errno));
  }
  try {
    struct stat st {};
    if (::fstat(fd_, &st) != 0) {
      throw IoError("cannot stat '" + path_.string() + "': " + std::strerror(errno));
    }
    const uint64_t file_size = static_cast<uint64_t>(st.st_size);
    metadata_.file_size = file_size;
    if (file_size < kMcolFixedHeaderSize + 4) {
      throw FormatError("file is too small to be an MCOL file (" + std::to_string(file_size) +
                        " bytes)");
    }

    // ---- fixed header ---------------------------------------------------------------
    uint8_t header[kMcolFixedHeaderSize];
    read_exact(0, header, sizeof(header));
    if (std::memcmp(header, kMcolMagic, 4) != 0) {
      throw FormatError("bad magic bytes: not an MCOL file");
    }
    const uint32_t version = load_u32(header + 4);
    if (version != kMcolVersion) {
      throw FormatError("unsupported MCOL format version " + std::to_string(version) +
                        " (this build reads version " + std::to_string(kMcolVersion) + ")");
    }
    metadata_.version = version;
    const uint32_t column_count = load_u32(header + 8);
    const uint32_t row_group_count = load_u32(header + 12);
    const uint64_t footer_offset = load_u64(header + 16);
    const uint64_t footer_length = load_u64(header + 24);
    if (column_count == 0 || column_count > kMcolMaxColumns) {
      throw FormatError("invalid column count " + std::to_string(column_count));
    }

    // ---- trailer / footer location ----------------------------------------------------
    uint8_t trailer[4];
    read_exact(file_size - 4, trailer, 4);
    if (std::memcmp(trailer, kMcolTrailerMagic, 4) != 0) {
      throw FormatError("missing end-of-file marker: file is truncated or corrupt");
    }
    if (footer_offset == 0) {
      throw FormatError("incomplete file: footer offset was never written");
    }
    if (footer_length < 4 || footer_offset < kMcolFixedHeaderSize || footer_offset > file_size ||
        footer_length > file_size - footer_offset ||
        footer_offset + footer_length + 4 != file_size) {
      throw FormatError("footer location is inconsistent with the file size");
    }

    // ---- schema ---------------------------------------------------------------------
    std::vector<ColumnDef> cols;
    uint64_t pos = kMcolFixedHeaderSize;
    for (uint32_t i = 0; i < column_count; ++i) {
      if (pos + 4 > footer_offset) throw FormatError("schema runs into the footer");
      uint8_t len_bytes[4];
      read_exact(pos, len_bytes, 4);
      const uint32_t name_len = load_u32(len_bytes);
      pos += 4;
      if (name_len == 0 || name_len > kMcolMaxColumnNameBytes) {
        throw FormatError("invalid column name length " + std::to_string(name_len));
      }
      if (pos + name_len + 1 > footer_offset) throw FormatError("schema runs into the footer");
      std::string name(name_len, '\0');
      read_exact(pos, name.data(), name_len);
      pos += name_len;
      uint8_t tag = 0;
      read_exact(pos, &tag, 1);
      pos += 1;
      if (!is_valid_type_tag(tag)) {
        throw FormatError("column '" + name + "' has invalid type tag " + std::to_string(tag));
      }
      cols.push_back(ColumnDef{std::move(name), static_cast<DataType>(tag)});
    }
    try {
      metadata_.schema = Schema(std::move(cols));
    } catch (const MinicolError& e) {
      throw FormatError(std::string("invalid schema: ") + e.what());
    }
    const uint64_t data_start = pos;

    // ---- footer ---------------------------------------------------------------------
    // Each row group needs at least row_count(8) + per column 26 bytes of entry.
    const uint64_t min_group_bytes = 8 + 26ull * column_count;
    if (row_group_count > footer_length / min_group_bytes) {
      throw FormatError("footer is too small for " + std::to_string(row_group_count) +
                        " row groups");
    }
    std::vector<uint8_t> footer(static_cast<size_t>(footer_length));
    read_exact(footer_offset, footer.data(), footer.size());
    ByteReader r(footer.data(), footer.size(), "footer");
    if (std::memcmp(r.take(4), kMcolFooterMagic, 4) != 0) {
      throw FormatError("bad footer magic");
    }
    uint64_t total_rows = 0;
    for (uint32_t g = 0; g < row_group_count; ++g) {
      RowGroupMeta group;
      group.row_count = r.u64();
      if (group.row_count == 0) throw FormatError("row group " + std::to_string(g) + " is empty");
      if (group.row_count > std::numeric_limits<uint64_t>::max() - total_rows ||
          group.row_count > (uint64_t{1} << 40)) {
        throw FormatError("row count overflow in row group " + std::to_string(g));
      }
      total_rows += group.row_count;
      for (uint32_t c = 0; c < column_count; ++c) {
        ColumnChunkMeta meta;
        const uint8_t tag = r.u8();
        if (!is_valid_type_tag(tag)) throw FormatError("footer has invalid type tag");
        meta.type = static_cast<DataType>(tag);
        if (meta.type != metadata_.schema.column(c).type) {
          throw FormatError("footer type for column " + std::to_string(c) +
                            " disagrees with the schema");
        }
        meta.offset = r.u64();
        meta.length = r.u64();
        meta.null_count = r.u64();
        const uint8_t has_stats = r.u8();
        if (has_stats > 1) throw FormatError("footer has_stats flag is not 0 or 1");
        meta.has_stats = has_stats == 1;
        if (meta.has_stats) {
          meta.min = read_stats_value(r, meta.type);
          meta.max = read_stats_value(r, meta.type);
          if (!stats_ordered(meta.min, meta.max)) throw FormatError("statistics have min > max");
          if (meta.null_count == group.row_count) {
            throw FormatError("all-NULL chunk claims min/max statistics");
          }
        }
        if (meta.null_count > group.row_count) throw FormatError("null_count exceeds row count");
        // Range checks: the chunk must lie entirely between the schema and the footer.
        if (meta.offset < data_start || meta.offset > footer_offset ||
            meta.length > footer_offset - meta.offset) {
          throw FormatError("column chunk lies outside the data region");
        }
        const uint64_t min_len = min_encoded_chunk_size(meta.type, group.row_count);
        if (meta.length < min_len)
          throw FormatError("column chunk is shorter than its row count needs");
        if (meta.type != DataType::STRING &&
            meta.length != fixed_encoded_chunk_size(meta.type, group.row_count)) {
          throw FormatError("fixed-width column chunk has the wrong length");
        }
        group.columns.push_back(std::move(meta));
      }
      metadata_.row_groups.push_back(std::move(group));
    }
    if (r.remaining() != 0) throw FormatError("footer has trailing bytes");
    metadata_.total_rows = total_rows;
  } catch (...) {
    ::close(fd_);
    fd_ = -1;
    throw;
  }
}

McolReader::~McolReader() {
  if (fd_ >= 0) ::close(fd_);
}

void McolReader::read_exact(uint64_t offset, void* dst, size_t length) const {
  auto* p = static_cast<uint8_t*>(dst);
  size_t done = 0;
  while (done < length) {
    const ssize_t n = ::pread(fd_, p + done, length - done, static_cast<off_t>(offset + done));
    if (n < 0) {
      if (errno == EINTR) continue;
      throw IoError("read from '" + path_.string() + "' failed: " + std::strerror(errno));
    }
    if (n == 0) throw FormatError("unexpected end of file (file is truncated)");
    done += static_cast<size_t>(n);
  }
}

ColumnVector McolReader::read_column_chunk(size_t row_group, size_t column) const {
  if (row_group >= metadata_.row_groups.size()) throw std::out_of_range("row group out of range");
  const RowGroupMeta& g = metadata_.row_groups[row_group];
  if (column >= g.columns.size()) throw std::out_of_range("column out of range");
  const ColumnChunkMeta& meta = g.columns[column];
  std::vector<uint8_t> buf(static_cast<size_t>(meta.length));
  read_exact(meta.offset, buf.data(), buf.size());
  ColumnVector col = decode_column_chunk(buf.data(), buf.size(), meta.type, g.row_count);
  if (col.null_count() != meta.null_count) {
    throw FormatError("chunk null count disagrees with the footer");
  }
  return col;
}

DataChunk McolReader::read_row_group(size_t row_group, const std::vector<size_t>& columns) const {
  if (row_group >= metadata_.row_groups.size()) throw std::out_of_range("row group out of range");
  DataChunk chunk;
  for (size_t c : columns) chunk.append_column(read_column_chunk(row_group, c));
  if (columns.empty())
    chunk.set_row_count(static_cast<size_t>(metadata_.row_groups[row_group].row_count));
  return chunk;
}

}  // namespace minicol
