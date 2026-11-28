#include "minicol/storage/column_codec.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

#include "minicol/storage/byte_io.hpp"

namespace minicol {

namespace {

// type(1) + row_count(8) + validity_len(8)
constexpr uint64_t kChunkPrefix = 1 + 8 + 8;

uint64_t validity_bytes(uint64_t rows) {
  return (rows + 7) / 8;
}

template <class T, class Less>
void track_min_max(bool& first, T& mn, T& mx, const T& v, Less less) {
  if (first) {
    mn = v;
    mx = v;
    first = false;
    return;
  }
  if (less(v, mn)) mn = v;
  if (less(mx, v)) mx = v;
}

}  // namespace

uint64_t fixed_encoded_chunk_size(DataType type, uint64_t rows) {
  switch (type) {
    case DataType::INT64:
    case DataType::FLOAT64:
      return kChunkPrefix + validity_bytes(rows) + rows * 8;
    case DataType::BOOLEAN:
      return kChunkPrefix + validity_bytes(rows) + rows;
    case DataType::STRING:
      return 0;
  }
  return 0;
}

uint64_t min_encoded_chunk_size(DataType type, uint64_t rows) {
  if (type == DataType::STRING) {
    // data_len(8) + (rows + 1) u32 offsets
    return kChunkPrefix + validity_bytes(rows) + 8 + 4 * (rows + 1);
  }
  return fixed_encoded_chunk_size(type, rows);
}

EncodedChunk encode_column_chunk(const ColumnVector& column) {
  EncodedChunk out;
  const size_t n = column.size();
  const ValidityBitmap& validity = column.validity();
  out.null_count = validity.null_count();

  ByteWriter w;
  w.reserve(static_cast<size_t>(kChunkPrefix) + (n + 7) / 8 + n * 8);
  w.u8(static_cast<uint8_t>(column.type()));
  w.u64(n);
  const std::vector<uint8_t> vbytes = validity.to_bytes();
  w.u64(vbytes.size());
  w.bytes(vbytes.data(), vbytes.size());

  const bool has_nulls = validity.has_nulls();
  bool first = true;

  switch (column.type()) {
    case DataType::INT64: {
      auto data = column.int64_data();
      int64_t mn = 0, mx = 0;
      for (size_t i = 0; i < n; ++i) {
        if (has_nulls && !validity.get_unchecked(i)) continue;
        track_min_max(first, mn, mx, data[i], std::less<int64_t>());
      }
      if (has_nulls) {
        // Deterministic bytes: NULL slots are written as zero regardless of the placeholder.
        std::vector<int64_t> clean(data.begin(), data.end());
        for (size_t i = 0; i < n; ++i) {
          if (!validity.get_unchecked(i)) clean[i] = 0;
        }
        w.i64_array(clean.data(), n);
      } else {
        w.i64_array(data.data(), n);
      }
      if (!first) {
        out.has_stats = true;
        out.min = Value{mn};
        out.max = Value{mx};
      }
      break;
    }
    case DataType::FLOAT64: {
      auto data = column.float64_data();
      double mn = 0, mx = 0;
      bool saw_nan = false;
      for (size_t i = 0; i < n; ++i) {
        if (has_nulls && !validity.get_unchecked(i)) continue;
        if (std::isnan(data[i])) {
          saw_nan = true;
          continue;
        }
        track_min_max(first, mn, mx, data[i], std::less<double>());
      }
      if (has_nulls) {
        std::vector<double> clean(data.begin(), data.end());
        for (size_t i = 0; i < n; ++i) {
          if (!validity.get_unchecked(i)) clean[i] = 0.0;
        }
        w.f64_array(clean.data(), n);
      } else {
        w.f64_array(data.data(), n);
      }
      // NaN breaks ordering, so a chunk containing one carries no statistics at all.
      if (!first && !saw_nan) {
        out.has_stats = true;
        out.min = Value{mn};
        out.max = Value{mx};
      }
      break;
    }
    case DataType::BOOLEAN: {
      auto data = column.bool_data();
      uint8_t mn = 0, mx = 0;
      for (size_t i = 0; i < n; ++i) {
        const bool valid = !has_nulls || validity.get_unchecked(i);
        const uint8_t v = valid ? (data[i] != 0 ? 1 : 0) : 0;
        if (valid) track_min_max(first, mn, mx, v, std::less<uint8_t>());
        w.u8(v);
      }
      if (!first) {
        out.has_stats = true;
        out.min = Value{mn != 0};
        out.max = Value{mx != 0};
      }
      break;
    }
    case DataType::STRING: {
      auto data = column.string_data();
      uint64_t total = 0;
      for (size_t i = 0; i < n; ++i) {
        if (!has_nulls || validity.get_unchecked(i)) total += data[i].size();
      }
      if (total > std::numeric_limits<uint32_t>::max()) {
        throw MinicolError("string column chunk exceeds 4 GiB; use a smaller row group size");
      }
      w.u64(total);
      uint32_t offset = 0;
      w.u32(offset);
      std::string mn, mx;
      for (size_t i = 0; i < n; ++i) {
        const bool valid = !has_nulls || validity.get_unchecked(i);
        if (valid) {
          offset += static_cast<uint32_t>(data[i].size());
          track_min_max(first, mn, mx, data[i], std::less<std::string>());
        }
        w.u32(offset);
      }
      for (size_t i = 0; i < n; ++i) {
        if (!has_nulls || validity.get_unchecked(i)) w.bytes(data[i].data(), data[i].size());
      }
      if (!first && mn.size() <= kMcolMaxStatsStringBytes &&
          mx.size() <= kMcolMaxStatsStringBytes) {
        out.has_stats = true;
        out.min = Value{mn};
        out.max = Value{mx};
      }
      break;
    }
  }
  out.bytes = w.take();
  return out;
}

ColumnVector decode_column_chunk(const uint8_t* data, size_t length, DataType expected_type,
                                 uint64_t expected_rows) {
  ByteReader r(data, length, "column chunk");
  const uint8_t tag = r.u8();
  if (!is_valid_type_tag(tag)) {
    throw FormatError("column chunk has invalid type tag " + std::to_string(tag));
  }
  if (static_cast<DataType>(tag) != expected_type) {
    throw FormatError(std::string("column chunk type ") + to_string(static_cast<DataType>(tag)) +
                      " does not match schema type " + to_string(expected_type));
  }
  const uint64_t rows = r.u64();
  if (rows != expected_rows) {
    throw FormatError("column chunk row count " + std::to_string(rows) +
                      " does not match footer row count " + std::to_string(expected_rows));
  }
  // Every row needs at least one bit of validity, so rows is bounded by the chunk length.
  if (rows > length * 8) throw FormatError("column chunk row count is impossibly large");
  const size_t n = static_cast<size_t>(rows);
  const uint64_t vlen = r.u64();
  if (vlen != validity_bytes(rows)) {
    throw FormatError("column chunk validity length " + std::to_string(vlen) +
                      " does not match row count");
  }
  const uint8_t* vptr = r.take(static_cast<size_t>(vlen));
  ValidityBitmap validity = ValidityBitmap::from_bytes(vptr, static_cast<size_t>(vlen), n);

  switch (expected_type) {
    case DataType::INT64: {
      if (n > r.remaining() / 8) throw FormatError("INT64 chunk is truncated");
      const uint8_t* p = r.take(n * 8);
      ColumnVector::Int64Buffer values(n);
      for (size_t i = 0; i < n; ++i) values[i] = static_cast<int64_t>(load_u64(p + i * 8));
      if (r.remaining() != 0) throw FormatError("INT64 chunk has trailing bytes");
      return ColumnVector::from_int64(std::move(values), std::move(validity));
    }
    case DataType::FLOAT64: {
      if (n > r.remaining() / 8) throw FormatError("FLOAT64 chunk is truncated");
      const uint8_t* p = r.take(n * 8);
      ColumnVector::Float64Buffer values(n);
      for (size_t i = 0; i < n; ++i) values[i] = std::bit_cast<double>(load_u64(p + i * 8));
      if (r.remaining() != 0) throw FormatError("FLOAT64 chunk has trailing bytes");
      return ColumnVector::from_float64(std::move(values), std::move(validity));
    }
    case DataType::BOOLEAN: {
      if (n > r.remaining()) throw FormatError("BOOLEAN chunk is truncated");
      const uint8_t* p = r.take(n);
      ColumnVector::BoolBuffer values(p, p + n);
      for (uint8_t v : values) {
        if (v > 1) throw FormatError("BOOLEAN chunk contains a value other than 0 or 1");
      }
      if (r.remaining() != 0) throw FormatError("BOOLEAN chunk has trailing bytes");
      return ColumnVector::from_bool(std::move(values), std::move(validity));
    }
    case DataType::STRING: {
      const uint64_t data_len = r.u64();
      if (n + 1 > r.remaining() / 4) throw FormatError("STRING chunk offsets are truncated");
      const uint8_t* offs = r.take((n + 1) * 4);
      if (data_len != r.remaining()) {
        throw FormatError("STRING chunk data length " + std::to_string(data_len) +
                          " does not match the bytes present (" + std::to_string(r.remaining()) +
                          ")");
      }
      const uint8_t* bytes = r.take(static_cast<size_t>(data_len));
      std::vector<uint32_t> offsets(n + 1);
      for (size_t i = 0; i <= n; ++i) offsets[i] = load_u32(offs + i * 4);
      if (offsets[0] != 0) throw FormatError("STRING chunk first offset must be 0");
      for (size_t i = 0; i < n; ++i) {
        if (offsets[i + 1] < offsets[i])
          throw FormatError("STRING chunk offsets are not monotonic");
      }
      if (offsets[n] != data_len) throw FormatError("STRING chunk final offset mismatch");
      ColumnVector::StringBuffer values(n);
      for (size_t i = 0; i < n; ++i) {
        values[i].assign(reinterpret_cast<const char*>(bytes) + offsets[i],
                         offsets[i + 1] - offsets[i]);
      }
      return ColumnVector::from_string(std::move(values), std::move(validity));
    }
  }
  throw FormatError("unreachable column type");
}

}  // namespace minicol
