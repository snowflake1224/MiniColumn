#include "minicol/storage/mcol_writer.hpp"

#include <system_error>

#include "minicol/common/error.hpp"
#include "minicol/storage/byte_io.hpp"
#include "minicol/storage/column_codec.hpp"

namespace minicol {

namespace {

void write_stats(ByteWriter& w, DataType type, const Value& v) {
  switch (type) {
    case DataType::INT64:
      w.i64(std::get<int64_t>(v));
      break;
    case DataType::FLOAT64:
      w.f64(std::get<double>(v));
      break;
    case DataType::BOOLEAN:
      w.u8(std::get<bool>(v) ? 1 : 0);
      break;
    case DataType::STRING: {
      const auto& s = std::get<std::string>(v);
      w.u32(static_cast<uint32_t>(s.size()));
      w.bytes(s.data(), s.size());
      break;
    }
  }
}

}  // namespace

McolWriter::McolWriter(std::filesystem::path path, Schema schema)
    : final_path_(std::move(path)), schema_(std::move(schema)) {
  if (schema_.empty()) throw MinicolError("cannot write an MCOL file with no columns");
  if (schema_.size() > kMcolMaxColumns) throw MinicolError("too many columns for MCOL");
  tmp_path_ = final_path_;
  tmp_path_ += ".tmp";

  out_.open(tmp_path_, std::ios::binary | std::ios::trunc | std::ios::out);
  if (!out_) throw IoError("cannot open '" + tmp_path_.string() + "' for writing");

  try {
    // Provisional header: row_group_count, footer_offset and footer_length are patched in finish().
    ByteWriter h;
    h.bytes(kMcolMagic, 4);
    h.u32(kMcolVersion);
    h.u32(static_cast<uint32_t>(schema_.size()));
    h.u32(0);  // row_group_count
    h.u64(0);  // footer_offset (0 == incomplete file)
    h.u64(0);  // footer_length
    for (const auto& col : schema_.columns()) {
      if (col.name.size() > kMcolMaxColumnNameBytes) {
        throw MinicolError("column name too long: '" + col.name.substr(0, 32) + "...'");
      }
      h.u32(static_cast<uint32_t>(col.name.size()));
      h.bytes(col.name.data(), col.name.size());
      h.u8(static_cast<uint8_t>(col.type));
    }
    write_bytes(h.data().data(), h.size());
  } catch (...) {
    abort_and_cleanup();
    throw;
  }
}

McolWriter::~McolWriter() {
  if (!finished_) abort_and_cleanup();
}

void McolWriter::abort_and_cleanup() noexcept {
  if (out_.is_open()) out_.close();
  std::error_code ec;
  std::filesystem::remove(tmp_path_, ec);
}

void McolWriter::write_bytes(const void* data, size_t n) {
  out_.write(static_cast<const char*>(data), static_cast<std::streamsize>(n));
  if (!out_) throw IoError("write to '" + tmp_path_.string() + "' failed (disk full?)");
  offset_ += n;
}

void McolWriter::write_row_group(const DataChunk& chunk) {
  if (finished_) throw MinicolError("write_row_group after finish()");
  if (chunk.column_count() != schema_.size()) {
    throw TypeError("row group has " + std::to_string(chunk.column_count()) +
                    " columns, schema has " + std::to_string(schema_.size()));
  }
  chunk.validate();
  for (size_t i = 0; i < schema_.size(); ++i) {
    if (chunk.column(i).type() != schema_.column(i).type) {
      throw TypeError("row group column '" + schema_.column(i).name + "' is " +
                      to_string(chunk.column(i).type()) + ", schema says " +
                      to_string(schema_.column(i).type));
    }
  }
  if (chunk.size() == 0) return;

  try {
    RowGroupMeta group;
    group.row_count = chunk.size();
    for (size_t i = 0; i < schema_.size(); ++i) {
      EncodedChunk enc = encode_column_chunk(chunk.column(i));
      ColumnChunkMeta meta;
      meta.type = schema_.column(i).type;
      meta.offset = offset_;
      meta.length = enc.bytes.size();
      meta.null_count = enc.null_count;
      meta.has_stats = enc.has_stats;
      meta.min = std::move(enc.min);
      meta.max = std::move(enc.max);
      write_bytes(enc.bytes.data(), enc.bytes.size());
      group.columns.push_back(std::move(meta));
    }
    rows_written_ += group.row_count;
    groups_.push_back(std::move(group));
  } catch (...) {
    abort_and_cleanup();
    finished_ = true;  // poisoned: nothing more may be written
    throw;
  }
}

void McolWriter::finish() {
  if (finished_) throw MinicolError("finish() called twice");
  try {
    ByteWriter f;
    f.bytes(kMcolFooterMagic, 4);
    for (const auto& g : groups_) {
      f.u64(g.row_count);
      for (const auto& c : g.columns) {
        f.u8(static_cast<uint8_t>(c.type));
        f.u64(c.offset);
        f.u64(c.length);
        f.u64(c.null_count);
        f.u8(c.has_stats ? 1 : 0);
        if (c.has_stats) {
          write_stats(f, c.type, c.min);
          write_stats(f, c.type, c.max);
        }
      }
    }
    const uint64_t footer_offset = offset_;
    const uint64_t footer_length = f.size();
    write_bytes(f.data().data(), f.size());
    write_bytes(kMcolTrailerMagic, 4);

    // Seek back and patch the header now that the footer location is known.
    uint8_t patch[20];
    store_u32(patch, static_cast<uint32_t>(groups_.size()));
    store_u64(patch + 4, footer_offset);
    store_u64(patch + 12, footer_length);
    out_.seekp(12);
    out_.write(reinterpret_cast<const char*>(patch), sizeof(patch));
    out_.flush();
    if (!out_) throw IoError("failed to finalise '" + tmp_path_.string() + "'");
    out_.close();
    if (out_.fail()) throw IoError("failed to close '" + tmp_path_.string() + "'");

    // rename(2) is atomic on POSIX filesystems: readers see the old file or the complete new one.
    std::error_code ec;
    std::filesystem::rename(tmp_path_, final_path_, ec);
    if (ec) {
      throw IoError("cannot rename '" + tmp_path_.string() + "' to '" + final_path_.string() +
                    "': " + ec.message());
    }
    finished_ = true;
  } catch (...) {
    abort_and_cleanup();
    finished_ = true;
    throw;
  }
}

void write_mcol_file(const std::filesystem::path& path, const Schema& schema,
                     const std::vector<DataChunk>& row_groups) {
  McolWriter writer(path, schema);
  for (const auto& g : row_groups) writer.write_row_group(g);
  writer.finish();
}

}  // namespace minicol
