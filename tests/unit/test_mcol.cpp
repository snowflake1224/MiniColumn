#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <random>

#include "minicol/common/error.hpp"
#include "minicol/storage/byte_io.hpp"
#include "minicol/storage/column_codec.hpp"
#include "minicol/storage/mcol_reader.hpp"
#include "minicol/storage/mcol_writer.hpp"
#include "test_util.hpp"

using namespace minicol;
using minicol_test::TempDir;

namespace {

Schema mixed_schema() {
  return Schema({{"i", DataType::INT64},
                 {"f", DataType::FLOAT64},
                 {"b", DataType::BOOLEAN},
                 {"s", DataType::STRING}});
}

DataChunk mixed_chunk(size_t rows, size_t offset = 0) {
  DataChunk c(mixed_schema().types());
  for (size_t k = 0; k < rows; ++k) {
    const size_t i = offset + k;
    if (i % 7 == 3) {
      c.column(0).append_null();
    } else {
      c.column(0).append_int64(static_cast<int64_t>(i) - 50);
    }
    if (i % 5 == 1) {
      c.column(1).append_null();
    } else {
      c.column(1).append_float64(static_cast<double>(i) * 0.25 - 3.0);
    }
    if (i % 11 == 0) {
      c.column(2).append_null();
    } else {
      c.column(2).append_bool(i % 2 == 0);
    }
    if (i % 4 == 2) {
      c.column(3).append_null();
    } else if (i % 9 == 0) {
      c.column(3).append_string("");
    } else {
      c.column(3).append_string("str" + std::to_string(i) + (i % 3 == 0 ? "\xC3\xA9" : ""));
    }
  }
  return c;
}

std::vector<uint8_t> slurp(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
}
void spit(const std::filesystem::path& p, const std::vector<uint8_t>& bytes) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
}

// Opens the file and decodes every chunk. Any outcome other than success or MinicolError
// (e.g. std::bad_alloc, std::out_of_range, a crash caught by ASan) is a test failure.
void open_and_read_everything(const std::filesystem::path& p) {
  McolReader r(p);
  for (size_t g = 0; g < r.row_group_count(); ++g) {
    for (size_t c = 0; c < r.schema().size(); ++c) (void)r.read_column_chunk(g, c);
  }
}

}  // namespace

TEST(McolRoundTrip, ValuesAndNullsSurvive) {
  TempDir dir;
  std::vector<DataChunk> groups{mixed_chunk(100, 0), mixed_chunk(37, 100), mixed_chunk(1, 137)};
  write_mcol_file(dir.file("a.mcol"), mixed_schema(), groups);

  McolReader r(dir.file("a.mcol"));
  EXPECT_EQ(r.schema(), mixed_schema());
  EXPECT_EQ(r.row_group_count(), 3u);
  EXPECT_EQ(r.row_count(), 138u);
  EXPECT_EQ(r.metadata().version, kMcolVersion);
  for (size_t g = 0; g < groups.size(); ++g) {
    DataChunk back = r.read_row_group(g, {0, 1, 2, 3});
    ASSERT_EQ(back.size(), groups[g].size());
    for (size_t c = 0; c < 4; ++c) {
      EXPECT_EQ(back.column(c), groups[g].column(c)) << "group " << g << " column " << c;
      EXPECT_EQ(back.column(c).null_count(), groups[g].column(c).null_count());
    }
  }
}

TEST(McolRoundTrip, SelectedColumnsInRequestedOrder) {
  TempDir dir;
  DataChunk g = mixed_chunk(20);
  write_mcol_file(dir.file("a.mcol"), mixed_schema(), {g});
  McolReader r(dir.file("a.mcol"));
  DataChunk back = r.read_row_group(0, {3, 0});
  ASSERT_EQ(back.column_count(), 2u);
  EXPECT_EQ(back.column(0), g.column(3));
  EXPECT_EQ(back.column(1), g.column(0));
  DataChunk none = r.read_row_group(0, {});
  EXPECT_EQ(none.column_count(), 0u);
  EXPECT_EQ(none.size(), 20u);
  EXPECT_THROW(r.read_row_group(1, {0}), std::out_of_range);
  EXPECT_THROW(r.read_column_chunk(0, 9), std::out_of_range);
}

TEST(McolRoundTrip, EmptyStringIsNotNullAndUnicodeSurvives) {
  TempDir dir;
  DataChunk g({DataType::STRING});
  g.column(0).append_string("");
  g.column(0).append_null();
  g.column(0).append_string("caf\xC3\xA9 \xE2\x9C\x93");
  g.column(0).append_string(std::string("a\0b", 3));  // embedded NUL byte
  write_mcol_file(dir.file("a.mcol"), Schema({{"s", DataType::STRING}}), {g});
  McolReader r(dir.file("a.mcol"));
  auto col = r.read_column_chunk(0, 0);
  EXPECT_EQ(col.get(0), Value{std::string("")});
  EXPECT_TRUE(col.is_null(1));
  EXPECT_EQ(col.get(2), Value{std::string("caf\xC3\xA9 \xE2\x9C\x93")});
  EXPECT_EQ(std::get<std::string>(col.get(3)).size(), 3u);
}

TEST(McolRoundTrip, AllNullColumnsAndLargeGroups) {
  TempDir dir;
  DataChunk g({DataType::INT64, DataType::STRING});
  for (int i = 0; i < 5000; ++i) {
    g.column(0).append_null();
    g.column(1).append_null();
  }
  write_mcol_file(dir.file("a.mcol"), Schema({{"a", DataType::INT64}, {"b", DataType::STRING}}),
                  {g});
  McolReader r(dir.file("a.mcol"));
  EXPECT_EQ(r.read_column_chunk(0, 0).null_count(), 5000u);
  EXPECT_EQ(r.read_column_chunk(0, 1).null_count(), 5000u);
  EXPECT_FALSE(r.metadata().row_groups[0].columns[0].has_stats);
  EXPECT_EQ(r.metadata().row_groups[0].columns[0].null_count, 5000u);
}

TEST(McolRoundTrip, ZeroRowGroupFile) {
  TempDir dir;
  write_mcol_file(dir.file("a.mcol"), mixed_schema(), {});
  McolReader r(dir.file("a.mcol"));
  EXPECT_EQ(r.row_group_count(), 0u);
  EXPECT_EQ(r.row_count(), 0u);
  EXPECT_EQ(r.schema(), mixed_schema());
}

TEST(McolRoundTrip, BitmapBoundaryRowCounts) {
  for (size_t rows : {1u, 7u, 8u, 9u, 63u, 64u, 65u, 127u, 128u, 129u}) {
    TempDir dir;
    DataChunk g = mixed_chunk(rows);
    write_mcol_file(dir.file("a.mcol"), mixed_schema(), {g});
    McolReader r(dir.file("a.mcol"));
    DataChunk back = r.read_row_group(0, {0, 1, 2, 3});
    for (size_t c = 0; c < 4; ++c) EXPECT_EQ(back.column(c), g.column(c)) << rows << " rows";
  }
}

TEST(McolStats, MinMaxAndNullCounts) {
  TempDir dir;
  DataChunk g(mixed_schema().types());
  const int64_t ints[] = {5, -2, 99, 7};
  const double floats[] = {2.5, -1.25, 8.0, 0.0};
  const char* strs[] = {"pear", "apple", "zebra", "mango"};
  for (int i = 0; i < 4; ++i) {
    g.column(0).append_int64(ints[i]);
    g.column(1).append_float64(floats[i]);
    g.column(2).append_bool(i == 2);
    g.column(3).append_string(strs[i]);
  }
  g.column(0).append_null();
  g.column(1).append_null();
  g.column(2).append_null();
  g.column(3).append_null();
  write_mcol_file(dir.file("a.mcol"), mixed_schema(), {g});
  McolReader r(dir.file("a.mcol"));
  const auto& cols = r.metadata().row_groups[0].columns;
  ASSERT_EQ(cols.size(), 4u);
  for (const auto& c : cols) {
    EXPECT_TRUE(c.has_stats);
    EXPECT_EQ(c.null_count, 1u);
  }
  EXPECT_EQ(cols[0].min, Value{int64_t{-2}});
  EXPECT_EQ(cols[0].max, Value{int64_t{99}});
  EXPECT_EQ(cols[1].min, Value{-1.25});
  EXPECT_EQ(cols[1].max, Value{8.0});
  EXPECT_EQ(cols[2].min, Value{false});
  EXPECT_EQ(cols[2].max, Value{true});
  EXPECT_EQ(cols[3].min, Value{std::string("apple")});
  EXPECT_EQ(cols[3].max, Value{std::string("zebra")});
}

TEST(McolStats, NaNAndOversizedStringsDisableStats) {
  TempDir dir;
  DataChunk g({DataType::FLOAT64, DataType::STRING});
  g.column(0).append_float64(1.0);
  g.column(0).append_float64(std::nan(""));
  g.column(1).append_string("a");
  g.column(1).append_string(std::string(2000, 'z'));
  write_mcol_file(dir.file("a.mcol"), Schema({{"f", DataType::FLOAT64}, {"s", DataType::STRING}}),
                  {g});
  McolReader r(dir.file("a.mcol"));
  EXPECT_FALSE(r.metadata().row_groups[0].columns[0].has_stats);
  EXPECT_FALSE(r.metadata().row_groups[0].columns[1].has_stats);
  // The data itself must still round-trip.
  EXPECT_EQ(std::get<std::string>(r.read_column_chunk(0, 1).get(1)).size(), 2000u);
}

TEST(McolStats, PerRowGroupStatistics) {
  TempDir dir;
  auto groups = minicol_test::make_sales_groups(300, 100);
  write_mcol_file(dir.file("s.mcol"), minicol_test::sales_schema(), groups);
  McolReader r(dir.file("s.mcol"));
  ASSERT_EQ(r.row_group_count(), 3u);
  // order_id is 1..300 in order, so the groups have disjoint ranges.
  EXPECT_EQ(r.metadata().row_groups[0].columns[0].min, Value{int64_t{1}});
  EXPECT_EQ(r.metadata().row_groups[0].columns[0].max, Value{int64_t{100}});
  EXPECT_EQ(r.metadata().row_groups[2].columns[0].min, Value{int64_t{201}});
  EXPECT_EQ(r.metadata().row_groups[2].columns[0].max, Value{int64_t{300}});
}

TEST(McolWriter, RejectsBadChunks) {
  TempDir dir;
  McolWriter w(dir.file("a.mcol"), mixed_schema());
  DataChunk wrong_count({DataType::INT64});
  wrong_count.column(0).append_int64(1);
  EXPECT_THROW(w.write_row_group(wrong_count), TypeError);
  DataChunk wrong_type({DataType::INT64, DataType::INT64, DataType::BOOLEAN, DataType::STRING});
  wrong_type.column(0).append_int64(1);
  wrong_type.column(1).append_int64(1);
  wrong_type.column(2).append_bool(true);
  wrong_type.column(3).append_string("x");
  EXPECT_THROW(w.write_row_group(wrong_type), TypeError);
  DataChunk ragged(mixed_schema().types());
  ragged.column(0).append_int64(1);
  EXPECT_THROW(w.write_row_group(ragged), MinicolError);
  EXPECT_THROW(McolWriter(dir.file("b.mcol"), Schema{}), MinicolError);
}

TEST(McolWriter, TempFileLifecycle) {
  TempDir dir;
  const auto final_path = dir.file("a.mcol");
  auto tmp_path = final_path;
  tmp_path += ".tmp";
  {
    McolWriter w(final_path, mixed_schema());
    w.write_row_group(mixed_chunk(10));
    EXPECT_TRUE(std::filesystem::exists(tmp_path));
    EXPECT_FALSE(std::filesystem::exists(final_path))
        << "final path must not exist before finish()";
    // Destroyed without finish(): the partial file must vanish.
  }
  EXPECT_FALSE(std::filesystem::exists(tmp_path));
  EXPECT_FALSE(std::filesystem::exists(final_path));

  {
    McolWriter w(final_path, mixed_schema());
    w.write_row_group(mixed_chunk(10));
    w.finish();
    EXPECT_THROW(w.finish(), MinicolError);
    EXPECT_THROW(w.write_row_group(mixed_chunk(1)), MinicolError);
  }
  EXPECT_TRUE(std::filesystem::exists(final_path));
  EXPECT_FALSE(std::filesystem::exists(tmp_path));
}

TEST(McolWriter, FailedWriteKeepsPreviousFileIntact) {
  TempDir dir;
  const auto path = dir.file("a.mcol");
  write_mcol_file(path, mixed_schema(), {mixed_chunk(10)});
  const auto before = slurp(path);
  {
    McolWriter w(path, mixed_schema());
    w.write_row_group(mixed_chunk(99));
    // abandon
  }
  EXPECT_EQ(slurp(path), before) << "an abandoned rewrite must not touch the existing file";
}

TEST(McolWriter, OutputIsDeterministic) {
  TempDir dir;
  write_mcol_file(dir.file("a.mcol"), mixed_schema(), {mixed_chunk(200)});
  write_mcol_file(dir.file("b.mcol"), mixed_schema(), {mixed_chunk(200)});
  EXPECT_EQ(slurp(dir.file("a.mcol")), slurp(dir.file("b.mcol")));
}

TEST(McolFormat, HeaderBytesAreExplicitLittleEndian) {
  TempDir dir;
  write_mcol_file(dir.file("a.mcol"), Schema({{"x", DataType::INT64}}), {[] {
                    DataChunk g({DataType::INT64});
                    g.column(0).append_int64(0x0102030405060708LL);
                    return g;
                  }()});
  auto bytes = slurp(dir.file("a.mcol"));
  EXPECT_EQ(std::memcmp(bytes.data(), "MCOL", 4), 0);
  EXPECT_EQ(load_u32(bytes.data() + 4), 1u);   // version
  EXPECT_EQ(load_u32(bytes.data() + 8), 1u);   // columns
  EXPECT_EQ(load_u32(bytes.data() + 12), 1u);  // row groups
  EXPECT_EQ(bytes[4], 1);                      // low byte first
  EXPECT_EQ(bytes[5], 0);
  EXPECT_EQ(std::memcmp(bytes.data() + bytes.size() - 4, "MEND", 4), 0);
  // The INT64 payload is stored low byte first: 08 07 06 05 04 03 02 01.
  const uint8_t needle[] = {8, 7, 6, 5, 4, 3, 2, 1};
  auto it = std::search(bytes.begin(), bytes.end(), std::begin(needle), std::end(needle));
  EXPECT_NE(it, bytes.end());
}

// ---- corrupt / hostile files ------------------------------------------------------------------

TEST(McolReader, MissingFileIsIoError) {
  TempDir dir;
  EXPECT_THROW(McolReader(dir.file("nope.mcol")), IoError);
}

TEST(McolReader, RejectsBadMagic) {
  TempDir dir;
  write_mcol_file(dir.file("a.mcol"), mixed_schema(), {mixed_chunk(10)});
  auto bytes = slurp(dir.file("a.mcol"));
  bytes[0] = 'X';
  spit(dir.file("b.mcol"), bytes);
  try {
    McolReader r(dir.file("b.mcol"));
    FAIL() << "expected FormatError";
  } catch (const FormatError& e) {
    EXPECT_NE(std::string(e.what()).find("magic"), std::string::npos) << e.what();
  }
}

TEST(McolReader, RejectsUnsupportedVersion) {
  TempDir dir;
  write_mcol_file(dir.file("a.mcol"), mixed_schema(), {mixed_chunk(10)});
  auto bytes = slurp(dir.file("a.mcol"));
  bytes[4] = 99;
  spit(dir.file("b.mcol"), bytes);
  try {
    McolReader r(dir.file("b.mcol"));
    FAIL() << "expected FormatError";
  } catch (const FormatError& e) {
    EXPECT_NE(std::string(e.what()).find("version"), std::string::npos) << e.what();
  }
}

TEST(McolReader, RejectsNonMcolAndTinyFiles) {
  TempDir dir;
  minicol_test::write_text_file(dir.file("t.txt"),
                                "hello world this is plainly not an mcol file at all");
  EXPECT_THROW(McolReader(dir.file("t.txt")), FormatError);
  minicol_test::write_text_file(dir.file("tiny"), "MCOL");
  EXPECT_THROW(McolReader(dir.file("tiny")), FormatError);
  minicol_test::write_text_file(dir.file("empty"), "");
  EXPECT_THROW(McolReader(dir.file("empty")), FormatError);
}

TEST(McolReader, EveryTruncationIsDetected) {
  TempDir dir;
  write_mcol_file(dir.file("a.mcol"), mixed_schema(), {mixed_chunk(40), mixed_chunk(25, 40)});
  const auto bytes = slurp(dir.file("a.mcol"));
  // Cutting the file at *any* length short of the full size must be rejected cleanly.
  for (size_t len = 0; len < bytes.size(); ++len) {
    spit(dir.file("cut.mcol"),
         std::vector<uint8_t>(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(len)));
    EXPECT_THROW(McolReader(dir.file("cut.mcol")), FormatError)
        << "truncated to " << len << " bytes";
  }
}

TEST(McolReader, IncompleteHeaderFooterOffsetZeroIsRejected) {
  TempDir dir;
  write_mcol_file(dir.file("a.mcol"), mixed_schema(), {mixed_chunk(10)});
  auto bytes = slurp(dir.file("a.mcol"));
  store_u64(bytes.data() + 16, 0);  // pretend the writer never patched the footer offset
  spit(dir.file("b.mcol"), bytes);
  EXPECT_THROW(McolReader(dir.file("b.mcol")), FormatError);
}

TEST(McolReader, RejectsInvalidTypeTagAndOffsets) {
  TempDir dir;
  write_mcol_file(dir.file("a.mcol"), Schema({{"x", DataType::INT64}}), {[] {
                    DataChunk g({DataType::INT64});
                    g.column(0).append_int64(1);
                    return g;
                  }()});
  auto bytes = slurp(dir.file("a.mcol"));
  // Schema entry: 32 header + 4 name len + 1 name byte -> type tag at offset 37.
  ASSERT_EQ(bytes[37], 1);
  auto bad_type = bytes;
  bad_type[37] = 9;
  spit(dir.file("t.mcol"), bad_type);
  EXPECT_THROW(McolReader(dir.file("t.mcol")), FormatError);

  // Footer offset beyond EOF.
  auto bad_off = bytes;
  store_u64(bad_off.data() + 16, bytes.size() + 100);
  spit(dir.file("o.mcol"), bad_off);
  EXPECT_THROW(McolReader(dir.file("o.mcol")), FormatError);

  // Zero columns.
  auto zero_cols = bytes;
  store_u32(zero_cols.data() + 8, 0);
  spit(dir.file("z.mcol"), zero_cols);
  EXPECT_THROW(McolReader(dir.file("z.mcol")), FormatError);

  // Absurd row-group count must not trigger a huge allocation.
  auto many = bytes;
  store_u32(many.data() + 12, 0xFFFFFFFFu);
  spit(dir.file("m.mcol"), many);
  EXPECT_THROW(McolReader(dir.file("m.mcol")), FormatError);
}

TEST(McolReader, SingleByteCorruptionNeverCrashes) {
  TempDir dir;
  write_mcol_file(dir.file("a.mcol"), mixed_schema(), {mixed_chunk(70), mixed_chunk(33, 70)});
  const auto original = slurp(dir.file("a.mcol"));
  std::mt19937_64 rng(1234);
  size_t rejected = 0, accepted = 0;
  for (int trial = 0; trial < 600; ++trial) {
    auto bytes = original;
    const size_t pos = rng() % bytes.size();
    bytes[pos] = static_cast<uint8_t>(bytes[pos] ^ (1u << (rng() % 8)));
    spit(dir.file("c.mcol"), bytes);
    try {
      open_and_read_everything(dir.file("c.mcol"));
      ++accepted;  // e.g. a flipped bit inside a value: legal, just different data
    } catch (const MinicolError&) {
      ++rejected;
    }
  }
  EXPECT_GT(rejected, 0u);
  EXPECT_EQ(rejected + accepted, 600u);
}

TEST(McolReader, ConcurrentChunkReadsAreSafe) {
  TempDir dir;
  auto groups = minicol_test::make_sales_groups(5000, 500);
  write_mcol_file(dir.file("s.mcol"), minicol_test::sales_schema(), groups);
  McolReader r(dir.file("s.mcol"));
  std::vector<std::thread> threads;
  std::atomic<int> failures{0};
  for (int t = 0; t < 4; ++t) {
    threads.emplace_back([&] {
      for (size_t g = 0; g < r.row_group_count(); ++g) {
        DataChunk c = r.read_row_group(g, {0, 2, 4});
        if (c.size() != groups[g].size() || !(c.column(2) == groups[g].column(4))) ++failures;
      }
    });
  }
  for (auto& th : threads) th.join();
  EXPECT_EQ(failures.load(), 0);
}

// ---- codec-level checks -----------------------------------------------------------------------

TEST(ColumnCodec, DecodeRejectsMismatchedTypeAndRowCount) {
  ColumnVector col(DataType::INT64);
  for (int i = 0; i < 10; ++i) col.append_int64(i);
  EncodedChunk enc = encode_column_chunk(col);
  EXPECT_NO_THROW(decode_column_chunk(enc.bytes.data(), enc.bytes.size(), DataType::INT64, 10));
  EXPECT_THROW(decode_column_chunk(enc.bytes.data(), enc.bytes.size(), DataType::FLOAT64, 10),
               FormatError);
  EXPECT_THROW(decode_column_chunk(enc.bytes.data(), enc.bytes.size(), DataType::INT64, 11),
               FormatError);
  EXPECT_THROW(decode_column_chunk(enc.bytes.data(), enc.bytes.size() - 1, DataType::INT64, 10),
               FormatError);
  auto extra = enc.bytes;
  extra.push_back(0);
  EXPECT_THROW(decode_column_chunk(extra.data(), extra.size(), DataType::INT64, 10), FormatError);
}

TEST(ColumnCodec, StringOffsetCorruptionIsCaught) {
  ColumnVector col(DataType::STRING);
  col.append_string("abc");
  col.append_string("de");
  EncodedChunk enc = encode_column_chunk(col);
  // Layout: type(1) rows(8) vlen(8) validity(1) data_len(8) offsets(3*4) bytes(5)
  const size_t offsets_pos = 1 + 8 + 8 + 1 + 8;
  auto bad = enc.bytes;
  store_u32(bad.data() + offsets_pos + 4, 100);  // offset[1] beyond the data
  EXPECT_THROW(decode_column_chunk(bad.data(), bad.size(), DataType::STRING, 2), FormatError);
  bad = enc.bytes;
  store_u32(bad.data() + offsets_pos, 1);  // first offset must be zero
  EXPECT_THROW(decode_column_chunk(bad.data(), bad.size(), DataType::STRING, 2), FormatError);
}

TEST(ColumnCodec, BooleanPayloadMustBeZeroOrOne) {
  ColumnVector col(DataType::BOOLEAN);
  col.append_bool(true);
  EncodedChunk enc = encode_column_chunk(col);
  auto bad = enc.bytes;
  bad.back() = 2;
  EXPECT_THROW(decode_column_chunk(bad.data(), bad.size(), DataType::BOOLEAN, 1), FormatError);
}

TEST(ByteIo, ReaderIsBoundsChecked) {
  const uint8_t data[] = {1, 2, 3};
  ByteReader r(data, 3, "test");
  EXPECT_EQ(r.u8(), 1);
  EXPECT_THROW(r.u32(), FormatError);
  EXPECT_EQ(r.remaining(), 2u);  // a failed read must not consume anything
  EXPECT_EQ(r.u8(), 2);
}

TEST(ByteIo, LittleEndianEncoding) {
  ByteWriter w;
  w.u32(0x11223344u);
  w.u64(0x0102030405060708ull);
  w.f64(1.0);
  const auto& d = w.data();
  EXPECT_EQ(d[0], 0x44);
  EXPECT_EQ(d[3], 0x11);
  EXPECT_EQ(d[4], 0x08);
  EXPECT_EQ(d[11], 0x01);
  ByteReader r(d.data(), d.size(), "t");
  EXPECT_EQ(r.u32(), 0x11223344u);
  EXPECT_EQ(r.u64(), 0x0102030405060708ull);
  EXPECT_DOUBLE_EQ(r.f64(), 1.0);
}
