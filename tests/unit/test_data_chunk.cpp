#include <gtest/gtest.h>

#include "minicol/common/data_chunk.hpp"
#include "minicol/common/error.hpp"

using namespace minicol;

namespace {
DataChunk make_chunk(int rows) {
  DataChunk chunk({DataType::INT64, DataType::STRING, DataType::FLOAT64});
  for (int i = 0; i < rows; ++i) {
    chunk.column(0).append_int64(i);
    if (i % 3 == 0) {
      chunk.column(1).append_null();
    } else {
      chunk.column(1).append_string("row" + std::to_string(i));
    }
    chunk.column(2).append_float64(i * 0.5);
  }
  return chunk;
}
}  // namespace

TEST(DataChunk, BatchSizeConstant) {
  EXPECT_EQ(kBatchSize, 2048u);
}

TEST(DataChunk, ConstructFromTypes) {
  DataChunk chunk({DataType::INT64, DataType::BOOLEAN});
  EXPECT_EQ(chunk.column_count(), 2u);
  EXPECT_EQ(chunk.size(), 0u);
  EXPECT_TRUE(chunk.empty());
  auto types = chunk.types();
  EXPECT_EQ(types[0], DataType::INT64);
  EXPECT_EQ(types[1], DataType::BOOLEAN);
}

TEST(DataChunk, ValidateDetectsRaggedColumns) {
  DataChunk chunk({DataType::INT64, DataType::INT64});
  chunk.column(0).append_int64(1);
  EXPECT_THROW(chunk.validate(), MinicolError);
  chunk.column(1).append_int64(2);
  EXPECT_NO_THROW(chunk.validate());
}

TEST(DataChunk, AppendColumnRequiresMatchingLength) {
  DataChunk chunk;
  ColumnVector a(DataType::INT64);
  a.append_int64(1);
  a.append_int64(2);
  chunk.append_column(a);
  EXPECT_EQ(chunk.size(), 2u);
  ColumnVector b(DataType::INT64);
  b.append_int64(1);
  EXPECT_THROW(chunk.append_column(b), TypeError);
  b.append_int64(2);
  EXPECT_NO_THROW(chunk.append_column(b));
  EXPECT_EQ(chunk.column_count(), 2u);
}

TEST(DataChunk, AppendSliceAndSelectedAndRow) {
  DataChunk src = make_chunk(10);
  DataChunk dst(src.types());
  dst.append_slice(src, 2, 3);
  EXPECT_EQ(dst.size(), 3u);
  EXPECT_NO_THROW(dst.validate());
  EXPECT_EQ(dst.column(0).get(0), Value{int64_t{2}});

  const uint32_t sel[] = {9, 0};
  dst.append_selected(src, sel, 2);
  EXPECT_EQ(dst.size(), 5u);
  EXPECT_EQ(dst.column(0).get(3), Value{int64_t{9}});
  EXPECT_TRUE(dst.column(1).is_null(4));  // src row 0 is NULL

  dst.append_row_from(src, 4);
  EXPECT_EQ(dst.size(), 6u);
  EXPECT_NO_THROW(dst.validate());
  EXPECT_THROW(dst.append_slice(src, 8, 5), std::out_of_range);
  EXPECT_THROW(dst.append_row_from(src, 10), std::out_of_range);
}

TEST(DataChunk, LayoutMismatchThrows) {
  DataChunk a({DataType::INT64});
  DataChunk b({DataType::STRING});
  b.column(0).append_string("x");
  EXPECT_THROW(a.append_slice(b, 0, 1), TypeError);
  DataChunk c({DataType::INT64, DataType::INT64});
  EXPECT_THROW(a.append_row_from(c, 0), TypeError);
}

TEST(DataChunk, ClearKeepsLayoutResetChangesIt) {
  DataChunk chunk = make_chunk(5);
  chunk.clear();
  EXPECT_EQ(chunk.size(), 0u);
  EXPECT_EQ(chunk.column_count(), 3u);
  chunk.reset({DataType::BOOLEAN});
  EXPECT_EQ(chunk.column_count(), 1u);
  EXPECT_EQ(chunk.column(0).type(), DataType::BOOLEAN);
  chunk.column(0).append_bool(true);
  chunk.reset({DataType::BOOLEAN});  // same layout: just clears
  EXPECT_EQ(chunk.size(), 0u);
}

TEST(DataChunk, ZeroColumnChunkKeepsRowCount) {
  DataChunk chunk;
  chunk.set_row_count(100);
  EXPECT_EQ(chunk.size(), 100u);
  DataChunk out;
  out.append_slice(chunk, 10, 30);
  EXPECT_EQ(out.size(), 30u);
  chunk.clear();
  EXPECT_EQ(chunk.size(), 0u);
  DataChunk with_cols({DataType::INT64});
  EXPECT_THROW(with_cols.set_row_count(3), TypeError);
}

TEST(DataChunk, RowAccessAndAppendRow) {
  DataChunk chunk = make_chunk(4);
  Row r0 = chunk.row(0);
  ASSERT_EQ(r0.size(), 3u);
  EXPECT_EQ(r0[0], Value{int64_t{0}});
  EXPECT_TRUE(is_null(r0[1]));
  EXPECT_THROW(chunk.row(4), std::out_of_range);

  DataChunk dst(chunk.types());
  dst.append_row(chunk.row(1));
  EXPECT_EQ(dst.size(), 1u);
  EXPECT_THROW(dst.append_row(Row{Value{int64_t{1}}}), TypeError);
  // Wrong type in the middle must not leave ragged columns behind.
  EXPECT_THROW(dst.append_row(Row{Value{int64_t{1}}, Value{int64_t{2}}, Value{1.0}}), TypeError);
  EXPECT_NO_THROW(dst.validate());
  EXPECT_EQ(dst.size(), 1u);
}

TEST(DataChunk, CopyAndMoveSemantics) {
  DataChunk a = make_chunk(6);
  DataChunk b = a;  // deep copy
  b.column(0).append_int64(99);
  EXPECT_EQ(a.column(0).size(), 6u);
  EXPECT_EQ(b.column(0).size(), 7u);

  DataChunk c = std::move(b);
  EXPECT_EQ(c.column_count(), 3u);
  EXPECT_EQ(c.column(0).size(), 7u);

  DataChunk d;
  d.swap(a);
  EXPECT_EQ(d.size(), 6u);
  EXPECT_EQ(a.column_count(), 0u);
}

TEST(DataChunk, MovingColumnsOutBetweenChunks) {
  DataChunk in = make_chunk(5);
  DataChunk out;
  out.append_column(std::move(in.column(2)));
  out.append_column(std::move(in.column(0)));
  EXPECT_EQ(out.size(), 5u);
  EXPECT_EQ(out.column(0).type(), DataType::FLOAT64);
  EXPECT_EQ(out.column(1).type(), DataType::INT64);
}
