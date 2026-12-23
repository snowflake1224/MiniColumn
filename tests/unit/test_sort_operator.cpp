#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "minicol/common/data_chunk.hpp"
#include "minicol/execution/operators.hpp"

using namespace minicol;

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

// Sorts one FLOAT64 column (NaN and NULL can only reach the operator through the C++ API) and
// returns it as optionals, with NaN kept as NaN.
std::vector<std::optional<double>> sort_values(const std::vector<std::optional<double>>& values,
                                               bool descending, size_t batch_size = kBatchSize) {
  DataChunk chunk({DataType::FLOAT64});
  for (const auto& v : values) {
    if (v) {
      chunk.column(0).append_float64(*v);
    } else {
      chunk.column(0).append_null();
    }
  }
  std::vector<DataChunk> chunks;
  chunks.push_back(std::move(chunk));
  SortOperator sort(std::make_unique<ChunkSourceOperator>(std::move(chunks)), 0, descending,
                    batch_size);
  std::vector<std::optional<double>> out;
  DataChunk batch;
  while (sort.next(batch)) {
    const ColumnVector& col = batch.column(0);
    for (size_t i = 0; i < col.size(); ++i) {
      out.push_back(col.is_null(i) ? std::nullopt : std::optional(col.float64_data()[i]));
    }
  }
  return out;
}

void expect_same(const std::vector<std::optional<double>>& actual,
                 const std::vector<std::optional<double>>& expected) {
  ASSERT_EQ(actual.size(), expected.size());
  for (size_t i = 0; i < expected.size(); ++i) {
    ASSERT_EQ(actual[i].has_value(), expected[i].has_value()) << "row " << i;
    if (!expected[i]) continue;
    if (std::isnan(*expected[i])) {
      EXPECT_TRUE(std::isnan(*actual[i])) << "row " << i;
    } else {
      EXPECT_EQ(*actual[i], *expected[i]) << "row " << i;
    }
  }
}

}  // namespace

TEST(SortOperator, NaNSortsAfterNumbersAndNullsStayLast) {
  const std::vector<std::optional<double>> input = {
      3.0, kNaN, -1.0, std::nullopt, kInf, kNaN, -kInf, 2.0, 0.0, kNaN, std::nullopt, -2.5};
  expect_same(sort_values(input, false), {-kInf, -2.5, -1.0, 0.0, 2.0, 3.0, kInf, kNaN, kNaN, kNaN,
                                          std::nullopt, std::nullopt});
  expect_same(sort_values(input, true), {kNaN, kNaN, kNaN, kInf, 3.0, 2.0, 0.0, -1.0, -2.5, -kInf,
                                         std::nullopt, std::nullopt});
}

TEST(SortOperator, ManyNaNsKeepAValidOrder) {
  // Large enough for std::stable_sort to merge many runs; an invalid comparator misorders this.
  std::vector<std::optional<double>> input;
  for (int i = 0; i < 5000; ++i) input.push_back(i % 7 == 0 ? kNaN : static_cast<double>(i % 101));
  const auto sorted = sort_values(input, false, 1024);
  ASSERT_EQ(sorted.size(), input.size());
  size_t first_nan = sorted.size();
  for (size_t i = 0; i < sorted.size(); ++i) {
    if (std::isnan(*sorted[i])) {
      first_nan = std::min(first_nan, i);
    } else {
      ASSERT_LT(i, first_nan) << "number after NaN at row " << i;
      if (i > 0) ASSERT_LE(*sorted[i - 1], *sorted[i]) << "row " << i;
    }
  }
  EXPECT_EQ(sorted.size() - first_nan, 715u);
}
