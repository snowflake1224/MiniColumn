#include <gtest/gtest.h>

#include <stdexcept>

#include "minicol/common/error.hpp"
#include "minicol/common/validity_bitmap.hpp"

using minicol::FormatError;
using minicol::ValidityBitmap;

TEST(ValidityBitmap, DefaultIsEmpty) {
  ValidityBitmap bm;
  EXPECT_EQ(bm.size(), 0u);
  EXPECT_TRUE(bm.empty());
  EXPECT_EQ(bm.null_count(), 0u);
  EXPECT_FALSE(bm.has_nulls());
  EXPECT_THROW(bm.is_valid(0), std::out_of_range);
}

TEST(ValidityBitmap, ConstructAllValidOrAllNull) {
  ValidityBitmap valid(130, true);
  EXPECT_EQ(valid.size(), 130u);
  EXPECT_EQ(valid.null_count(), 0u);
  for (size_t i = 0; i < 130; ++i) EXPECT_TRUE(valid.is_valid(i));

  ValidityBitmap nulls(130, false);
  EXPECT_EQ(nulls.null_count(), 130u);
  for (size_t i = 0; i < 130; ++i) EXPECT_TRUE(nulls.is_null(i));
}

TEST(ValidityBitmap, SetValidAndNullTrackNullCount) {
  ValidityBitmap bm(10, true);
  bm.set_null(3);
  bm.set_null(3);  // idempotent
  EXPECT_EQ(bm.null_count(), 1u);
  EXPECT_TRUE(bm.is_null(3));
  bm.set_null(9);
  EXPECT_EQ(bm.null_count(), 2u);
  bm.set_valid(3);
  bm.set_valid(3);
  EXPECT_EQ(bm.null_count(), 1u);
  EXPECT_TRUE(bm.is_valid(3));
  EXPECT_TRUE(bm.is_null(9));
}

TEST(ValidityBitmap, WordBoundaries) {
  // 63, 64, 65, 127, 128, 129 straddle 64-bit word edges.
  ValidityBitmap bm(200, true);
  for (size_t i : {0u, 63u, 64u, 65u, 127u, 128u, 129u, 199u}) bm.set_null(i);
  EXPECT_EQ(bm.null_count(), 8u);
  for (size_t i = 0; i < 200; ++i) {
    const bool expect_null =
        i == 0 || i == 63 || i == 64 || i == 65 || i == 127 || i == 128 || i == 129 || i == 199;
    EXPECT_EQ(bm.is_null(i), expect_null) << "row " << i;
  }
}

TEST(ValidityBitmap, OutOfRangeThrows) {
  ValidityBitmap bm(64, true);
  EXPECT_NO_THROW(bm.is_valid(63));
  EXPECT_THROW(bm.is_valid(64), std::out_of_range);
  EXPECT_THROW(bm.set_null(64), std::out_of_range);
  EXPECT_THROW(bm.set_valid(1000), std::out_of_range);
}

TEST(ValidityBitmap, AppendAcrossWordBoundary) {
  ValidityBitmap bm;
  for (size_t i = 0; i < 130; ++i) bm.append(i % 3 != 0);
  EXPECT_EQ(bm.size(), 130u);
  size_t expected_nulls = 0;
  for (size_t i = 0; i < 130; ++i) {
    EXPECT_EQ(bm.is_valid(i), i % 3 != 0);
    if (i % 3 == 0) ++expected_nulls;
  }
  EXPECT_EQ(bm.null_count(), expected_nulls);
}

TEST(ValidityBitmap, ResizeGrowWithValidAndNull) {
  ValidityBitmap bm(5, true);
  bm.resize(70, false);
  EXPECT_EQ(bm.size(), 70u);
  EXPECT_EQ(bm.null_count(), 65u);
  for (size_t i = 0; i < 5; ++i) EXPECT_TRUE(bm.is_valid(i));
  for (size_t i = 5; i < 70; ++i) EXPECT_TRUE(bm.is_null(i));
  bm.resize(100, true);
  EXPECT_EQ(bm.null_count(), 65u);
  for (size_t i = 70; i < 100; ++i) EXPECT_TRUE(bm.is_valid(i));
}

TEST(ValidityBitmap, ResizeShrinkClearsTailBits) {
  ValidityBitmap bm(100, false);
  bm.resize(10);  // shrinking discards; recounts
  EXPECT_EQ(bm.size(), 10u);
  EXPECT_EQ(bm.null_count(), 10u);
  bm.resize(80, true);  // regrow: previously discarded bits must not resurface as null
  EXPECT_EQ(bm.null_count(), 10u);
  for (size_t i = 10; i < 80; ++i) EXPECT_TRUE(bm.is_valid(i));
  bm.resize(0);
  EXPECT_TRUE(bm.empty());
  EXPECT_EQ(bm.null_count(), 0u);
}

TEST(ValidityBitmap, AppendRange) {
  ValidityBitmap src;
  for (size_t i = 0; i < 100; ++i) src.append(i % 2 == 0);
  ValidityBitmap dst;
  dst.append(false);
  dst.append_range(src, 10, 50);
  EXPECT_EQ(dst.size(), 51u);
  EXPECT_TRUE(dst.is_null(0));
  for (size_t i = 0; i < 50; ++i) EXPECT_EQ(dst.is_valid(i + 1), (10 + i) % 2 == 0);
  EXPECT_THROW(dst.append_range(src, 90, 20), std::out_of_range);
}

TEST(ValidityBitmap, AppendRangeFromSelfIsSafe) {
  ValidityBitmap bm;
  for (int i = 0; i < 10; ++i) bm.append(i % 2 == 0);
  bm.append_range(bm, 0, 10);
  EXPECT_EQ(bm.size(), 20u);
  for (size_t i = 0; i < 10; ++i) EXPECT_EQ(bm.is_valid(i), bm.is_valid(i + 10));
}

TEST(ValidityBitmap, ByteSerialisationRoundTrip) {
  for (size_t n : {0u, 1u, 7u, 8u, 9u, 63u, 64u, 65u, 1000u}) {
    ValidityBitmap bm;
    for (size_t i = 0; i < n; ++i) bm.append((i * 7) % 5 != 0);
    auto bytes = bm.to_bytes();
    EXPECT_EQ(bytes.size(), (n + 7) / 8);
    auto back = ValidityBitmap::from_bytes(bytes.data(), bytes.size(), n);
    EXPECT_EQ(back, bm) << "n=" << n;
    EXPECT_EQ(back.null_count(), bm.null_count());
  }
}

TEST(ValidityBitmap, FromBytesRejectsBadLengthAndPadding) {
  std::vector<uint8_t> bytes{0xFF, 0x01};
  // 9 bits need 2 bytes; byte 1 may only use bit 0.
  EXPECT_NO_THROW(ValidityBitmap::from_bytes(bytes.data(), 2, 9));
  bytes[1] = 0x03;  // padding bit set
  EXPECT_THROW(ValidityBitmap::from_bytes(bytes.data(), 2, 9), FormatError);
  EXPECT_THROW(ValidityBitmap::from_bytes(bytes.data(), 2, 20), FormatError);
}

TEST(ValidityBitmap, ClearResetsEverything) {
  ValidityBitmap bm(70, false);
  bm.clear();
  EXPECT_EQ(bm.size(), 0u);
  EXPECT_EQ(bm.null_count(), 0u);
  bm.append(true);
  EXPECT_EQ(bm.size(), 1u);
}

TEST(ValidityBitmap, CopyIsIndependent) {
  ValidityBitmap a(10, true);
  ValidityBitmap b = a;
  b.set_null(2);
  EXPECT_TRUE(a.is_valid(2));
  EXPECT_TRUE(b.is_null(2));
  ValidityBitmap c = std::move(b);
  EXPECT_TRUE(c.is_null(2));
}

TEST(ValidityBitmap, MovedFromIsEmptyAndReusable) {
  ValidityBitmap a(70, false);
  ValidityBitmap b = std::move(a);
  EXPECT_EQ(b.size(), 70u);
  EXPECT_EQ(b.null_count(), 70u);
  EXPECT_EQ(a.size(), 0u);
  EXPECT_EQ(a.null_count(), 0u);
  EXPECT_TRUE(a.words().empty());
  EXPECT_THROW(a.is_valid(0), std::out_of_range);
  a.append(false);
  EXPECT_EQ(a.size(), 1u);
  EXPECT_EQ(a.null_count(), 1u);

  ValidityBitmap c(5, true);
  c = std::move(b);
  EXPECT_EQ(c.size(), 70u);
  EXPECT_EQ(c.null_count(), 70u);
  EXPECT_EQ(b.size(), 0u);
  EXPECT_EQ(b.null_count(), 0u);
  EXPECT_EQ(b, ValidityBitmap());
}
