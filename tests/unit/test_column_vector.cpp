#include <gtest/gtest.h>

#include "minicol/common/column_vector.hpp"
#include "minicol/common/error.hpp"

using namespace minicol;

TEST(ColumnVector, EmptyColumn) {
  for (DataType t : {DataType::INT64, DataType::FLOAT64, DataType::BOOLEAN, DataType::STRING}) {
    ColumnVector c(t);
    EXPECT_EQ(c.size(), 0u);
    EXPECT_TRUE(c.empty());
    EXPECT_EQ(c.null_count(), 0u);
    EXPECT_THROW(c.get(0), std::out_of_range);
  }
}

TEST(ColumnVector, Int64ValuesAndNulls) {
  ColumnVector c(DataType::INT64);
  c.append_int64(10);
  c.append_null();
  c.append_int64(0);
  EXPECT_EQ(c.size(), 3u);
  EXPECT_EQ(c.null_count(), 1u);
  EXPECT_EQ(c.get(0), Value{int64_t{10}});
  EXPECT_TRUE(is_null(c.get(1)));
  // A NULL must not be confused with the value 0.
  EXPECT_EQ(c.get(2), Value{int64_t{0}});
  EXPECT_FALSE(c.is_null(2));
  EXPECT_TRUE(c.is_null(1));
}

TEST(ColumnVector, BooleanFalseIsNotNull) {
  ColumnVector c(DataType::BOOLEAN);
  c.append_bool(false);
  c.append_null();
  c.append_bool(true);
  EXPECT_EQ(c.get(0), Value{false});
  EXPECT_TRUE(is_null(c.get(1)));
  EXPECT_EQ(c.get(2), Value{true});
  EXPECT_EQ(c.bool_data()[0], 0);
  EXPECT_EQ(c.bool_data()[2], 1);
}

TEST(ColumnVector, EmptyStringIsNotNull) {
  ColumnVector c(DataType::STRING);
  c.append_string("");
  c.append_null();
  c.append_string("abc");
  EXPECT_EQ(c.get(0), Value{std::string("")});
  EXPECT_TRUE(is_null(c.get(1)));
  EXPECT_EQ(c.get(2), Value{std::string("abc")});
  EXPECT_EQ(c.null_count(), 1u);
}

TEST(ColumnVector, Float64) {
  ColumnVector c(DataType::FLOAT64);
  c.append_float64(1.5);
  c.append_float64(-0.25);
  c.append_null();
  EXPECT_EQ(c.float64_data().size(), 3u);
  EXPECT_DOUBLE_EQ(c.float64_data()[1], -0.25);
  EXPECT_TRUE(is_null(c.get(2)));
}

TEST(ColumnVector, TypeMismatchThrows) {
  ColumnVector c(DataType::INT64);
  EXPECT_THROW(c.append_string("x"), TypeError);
  EXPECT_THROW(c.append_float64(1.0), TypeError);
  EXPECT_THROW(c.append_bool(true), TypeError);
  EXPECT_THROW(c.append(Value{std::string("x")}), TypeError);
  EXPECT_THROW(c.append(Value{1.5}), TypeError);
  EXPECT_THROW(c.float64_data(), TypeError);
  EXPECT_THROW(c.string_data(), TypeError);
  EXPECT_THROW(c.bool_data(), TypeError);
  EXPECT_NO_THROW(c.int64_data());
  EXPECT_EQ(c.size(), 0u) << "failed appends must not change the column";
}

TEST(ColumnVector, AppendValueAcceptsNullForAnyType) {
  for (DataType t : {DataType::INT64, DataType::FLOAT64, DataType::BOOLEAN, DataType::STRING}) {
    ColumnVector c(t);
    c.append(Value{});
    EXPECT_EQ(c.size(), 1u);
    EXPECT_EQ(c.null_count(), 1u);
  }
}

TEST(ColumnVector, AppendFromAndRange) {
  ColumnVector src(DataType::STRING);
  for (int i = 0; i < 10; ++i) {
    if (i % 4 == 0) {
      src.append_null();
    } else {
      src.append_string("s" + std::to_string(i));
    }
  }
  ColumnVector dst(DataType::STRING);
  dst.append_from(src, 3);
  dst.append_range(src, 4, 4);
  ASSERT_EQ(dst.size(), 5u);
  EXPECT_EQ(dst.get(0), Value{std::string("s3")});
  EXPECT_TRUE(dst.is_null(1));  // src row 4
  EXPECT_EQ(dst.get(2), Value{std::string("s5")});
  EXPECT_THROW(dst.append_range(src, 8, 5), std::out_of_range);
  ColumnVector wrong(DataType::INT64);
  EXPECT_THROW(wrong.append_from(src, 0), TypeError);
  EXPECT_THROW(wrong.append_range(src, 0, 1), TypeError);
}

TEST(ColumnVector, AppendSelectedGathersRows) {
  ColumnVector src(DataType::INT64);
  for (int i = 0; i < 8; ++i) {
    if (i == 5) {
      src.append_null();
    } else {
      src.append_int64(i * 10);
    }
  }
  const uint32_t sel[] = {7, 5, 0, 5};
  ColumnVector dst(DataType::INT64);
  dst.append_selected(src, sel, 4);
  ASSERT_EQ(dst.size(), 4u);
  EXPECT_EQ(dst.get(0), Value{int64_t{70}});
  EXPECT_TRUE(dst.is_null(1));
  EXPECT_EQ(dst.get(2), Value{int64_t{0}});
  EXPECT_TRUE(dst.is_null(3));
}

TEST(ColumnVector, ResizeGrowsWithNullsAndShrinks) {
  ColumnVector c(DataType::INT64);
  c.append_int64(1);
  c.resize(4);
  EXPECT_EQ(c.size(), 4u);
  EXPECT_EQ(c.null_count(), 3u);
  EXPECT_EQ(c.get(0), Value{int64_t{1}});
  c.resize(1);
  EXPECT_EQ(c.size(), 1u);
  EXPECT_EQ(c.null_count(), 0u);
  c.resize(0);
  EXPECT_TRUE(c.empty());
}

TEST(ColumnVector, ClearKeepsTypeAndAllowsReuse) {
  ColumnVector c(DataType::STRING);
  c.append_string("a");
  c.append_null();
  c.clear();
  EXPECT_EQ(c.size(), 0u);
  EXPECT_EQ(c.null_count(), 0u);
  EXPECT_EQ(c.type(), DataType::STRING);
  c.append_string("b");
  EXPECT_EQ(c.get(0), Value{std::string("b")});
}

TEST(ColumnVector, CopyIsDeepAndMoveTransfers) {
  ColumnVector a(DataType::INT64);
  a.append_int64(1);
  a.append_null();
  ColumnVector b = a;
  b.append_int64(3);
  EXPECT_EQ(a.size(), 2u);
  EXPECT_EQ(b.size(), 3u);
  ColumnVector c = std::move(b);
  EXPECT_EQ(c.size(), 3u);
  EXPECT_EQ(c.get(2), Value{int64_t{3}});
  EXPECT_EQ(c.type(), DataType::INT64);
  ColumnVector d(DataType::BOOLEAN);
  d = c;  // copy-assignment may change the dynamic type
  EXPECT_EQ(d.type(), DataType::INT64);
  EXPECT_EQ(d, c);
}

TEST(ColumnVector, FromBuffersValidatesSizes) {
  ValidityBitmap bm(3, true);
  bm.set_null(1);
  auto c = ColumnVector::from_int64({5, 0, 7}, bm);
  EXPECT_EQ(c.size(), 3u);
  EXPECT_TRUE(c.is_null(1));
  EXPECT_THROW(ColumnVector::from_int64({1, 2}, bm), TypeError);
  EXPECT_THROW(ColumnVector::from_string({"a"}, bm), TypeError);
}

TEST(ColumnVector, EqualityIgnoresPlaceholderUnderNull) {
  ValidityBitmap bm(2, true);
  bm.set_null(1);
  auto a = ColumnVector::from_int64({1, 111}, bm);
  auto b = ColumnVector::from_int64({1, 222}, bm);
  EXPECT_EQ(a, b);
}

TEST(ColumnVector, BulkLargeAppendMatchesExpectation) {
  ColumnVector c(DataType::INT64);
  for (int64_t i = 0; i < 10000; ++i) {
    if (i % 17 == 0) {
      c.append_null();
    } else {
      c.append_int64(i);
    }
  }
  size_t nulls = 0;
  for (int64_t i = 0; i < 10000; ++i) {
    if (i % 17 == 0) {
      ++nulls;
      EXPECT_TRUE(c.is_null(static_cast<size_t>(i)));
    } else {
      EXPECT_EQ(c.int64_data()[static_cast<size_t>(i)], i);
    }
  }
  EXPECT_EQ(c.null_count(), nulls);
}

TEST(ColumnVector, MovedFromIsEmptyAndReusable) {
  ColumnVector a(DataType::STRING);
  a.append_string("x");
  a.append_null();
  ColumnVector b = std::move(a);
  EXPECT_EQ(b.size(), 2u);
  EXPECT_EQ(b.null_count(), 1u);
  EXPECT_EQ(a.size(), 0u);
  EXPECT_EQ(a.null_count(), 0u);
  a.append_string("y");
  EXPECT_EQ(a.size(), 1u);
  EXPECT_EQ(a.string_data()[0], "y");
}