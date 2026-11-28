#include <gtest/gtest.h>

#include "minicol/common/error.hpp"
#include "minicol/execution/aggregate_table.hpp"
#include "minicol/execution/expression_eval.hpp"
#include "minicol/parser/parser.hpp"
#include "minicol/planner/binder.hpp"

using namespace minicol;

namespace {

const Schema& schema() {
  static const Schema s({{"i", DataType::INT64},
                         {"d", DataType::FLOAT64},
                         {"s", DataType::STRING},
                         {"b", DataType::BOOLEAN}});
  return s;
}

// 5 rows with NULLs sprinkled in.
DataChunk sample() {
  DataChunk c;
  c.reset(schema().types());
  auto add = [&](Value i, Value d, Value s, Value b) {
    c.column(0).append(i);
    c.column(1).append(d);
    c.column(2).append(s);
    c.column(3).append(b);
  };
  add(int64_t{1}, 1.5, std::string("a"), true);
  add(int64_t{2}, 2.5, std::string("b"), false);
  add(Value{}, Value{}, Value{}, Value{});
  add(int64_t{4}, 4.5, std::string("a"), true);
  add(int64_t{5}, Value{}, std::string("c"), Value{});
  return c;
}

std::vector<uint8_t> eval(const std::string& cond, const DataChunk& c) {
  auto stmt = parse_sql("SELECT i FROM t WHERE " + cond);
  auto q = bind_select(stmt, schema());
  std::vector<uint8_t> out;
  evaluate_predicate(*q.where, c, out);
  return out;
}

using V = std::vector<uint8_t>;
constexpr uint8_t T = kTriTrue, F = kTriFalse, U = kTriUnknown;

}  // namespace

TEST(Eval, ComparisonsProduceUnknownForNull) {
  auto c = sample();
  EXPECT_EQ(eval("i > 1", c), (V{F, T, U, T, T}));
  EXPECT_EQ(eval("i = 2", c), (V{F, T, U, F, F}));
  EXPECT_EQ(eval("i != 2", c), (V{T, F, U, T, T}));  // NULL != 2 is UNKNOWN, not TRUE
  EXPECT_EQ(eval("i <= 2", c), (V{T, T, U, F, F}));
  EXPECT_EQ(eval("2 < i", c), (V{F, F, U, T, T}));  // literal on the left
  EXPECT_EQ(eval("s = 'a'", c), (V{T, F, U, T, F}));
  EXPECT_EQ(eval("s > 'a'", c), (V{F, T, U, F, T}));
  EXPECT_EQ(eval("b = true", c), (V{T, F, U, T, U}));
  EXPECT_EQ(eval("b", c), (V{T, F, U, T, U}));
}

TEST(Eval, MixedIntFloatComparison) {
  auto c = sample();
  EXPECT_EQ(eval("d > 2", c), (V{F, T, U, T, U}));    // float column vs int literal
  EXPECT_EQ(eval("i > 1.5", c), (V{F, T, U, T, T}));  // int column vs float literal
  EXPECT_EQ(eval("i < d", c), (V{T, T, U, T, U}));    // column vs column
  EXPECT_EQ(eval("d >= i", c), (V{T, T, U, T, U}));
  EXPECT_EQ(eval("i = 2.0", c), (V{F, T, U, F, F}));
}

TEST(Eval, LargeIntegersCompareExactlyWithFloats) {
  DataChunk c;
  c.reset({DataType::INT64});
  const int64_t big = (int64_t{1} << 62) + 1;  // not representable as a double
  c.column(0).append(Value{big});
  c.column(0).append(Value{big - 1});
  Schema s({{"i", DataType::INT64}});
  auto q = bind_select(parse_sql("SELECT i FROM t WHERE i > 4611686018427387904.0"), s);
  std::vector<uint8_t> out;
  evaluate_predicate(*q.where, c, out);
  EXPECT_EQ(out, (V{T, F}));  // 2^62+1 > 2^62 but 2^62 is not > 2^62
}

TEST(Eval, ThreeValuedAndOr) {
  auto c = sample();
  // row:            0  1  2  3  4
  // i > 1:          F  T  U  T  T
  // b:              T  F  U  T  U
  EXPECT_EQ(eval("i > 1 AND b", c), (V{F, F, U, T, U}));
  EXPECT_EQ(eval("i > 1 OR b", c), (V{T, T, U, T, T}));
  EXPECT_EQ(eval("NOT b", c), (V{F, T, U, F, U}));
  EXPECT_EQ(eval("NOT (i > 1 AND b)", c), (V{T, T, U, F, U}));
}

TEST(Eval, IsNull) {
  auto c = sample();
  EXPECT_EQ(eval("i IS NULL", c), (V{F, F, T, F, F}));
  EXPECT_EQ(eval("d IS NOT NULL", c), (V{T, T, F, T, F}));
  EXPECT_EQ(eval("s IS NULL OR i > 4", c), (V{F, F, T, F, T}));
}

TEST(Eval, NullLiteralComparisonIsAlwaysUnknown) {
  auto c = sample();
  EXPECT_EQ(eval("i = NULL", c), (V(5, U)));
  EXPECT_EQ(eval("NULL = NULL", c), (V(5, U)));
  EXPECT_EQ(eval("i = NULL OR i = 1", c), (V{T, U, U, U, U}));
}

TEST(Eval, ConstantComparisons) {
  auto c = sample();
  EXPECT_EQ(eval("1 = 1", c), (V(5, T)));
  EXPECT_EQ(eval("1 > 2", c), (V(5, F)));
  EXPECT_EQ(eval("TRUE", c), (V(5, T)));
}

TEST(Eval, WhereKeepsOnlyTrue) {
  std::vector<uint32_t> sel;
  collect_true_rows({T, F, U, T}, sel);
  EXPECT_EQ(sel, (std::vector<uint32_t>{0, 3}));
}

TEST(Eval, VectorisedMatchesRowAtATimeOnEveryRow) {
  auto c = sample();
  const char* conds[] = {"i > 1 AND b",
                         "i > 1 OR b",
                         "NOT (d < 3 OR s = 'a')",
                         "i != 2 AND s IS NOT NULL",
                         "d >= i OR b = false",
                         "s < 'b' AND NOT b"};
  for (const char* cond : conds) {
    auto stmt = parse_sql(std::string("SELECT i FROM t WHERE ") + cond);
    auto q = bind_select(stmt, schema());
    std::vector<uint8_t> vec;
    evaluate_predicate(*q.where, c, vec);
    for (size_t r = 0; r < c.size(); ++r) {
      EXPECT_EQ(vec[r], evaluate_predicate_row(*q.where, c.row(r))) << cond << " row " << r;
    }
  }
}

// ---- aggregation -----------------------------------------------------------------------------

namespace {
AggregateTable make_table(std::vector<size_t> keys, std::vector<DataType> key_types) {
  std::vector<AggregateSpec> specs = {
      {AggFunc::CountStar, -1, DataType::INT64, DataType::INT64},
      {AggFunc::Count, 1, DataType::FLOAT64, DataType::INT64},
      {AggFunc::Sum, 1, DataType::FLOAT64, DataType::FLOAT64},
      {AggFunc::Avg, 1, DataType::FLOAT64, DataType::FLOAT64},
      {AggFunc::Min, 0, DataType::INT64, DataType::INT64},
      {AggFunc::Max, 2, DataType::STRING, DataType::STRING},
  };
  return AggregateTable(std::move(keys), std::move(key_types), std::move(specs));
}
}  // namespace

TEST(Aggregate, GlobalAggregateIgnoresNullsExceptCountStar) {
  auto t = make_table({}, {});
  t.consume(sample());
  EXPECT_EQ(t.group_count(), 1u);
  EXPECT_EQ(std::get<int64_t>(t.finalize(0, 0)), 5);  // COUNT(*) counts the all-NULL row
  EXPECT_EQ(std::get<int64_t>(t.finalize(0, 1)), 3);  // COUNT(d): 3 non-null
  EXPECT_DOUBLE_EQ(std::get<double>(t.finalize(0, 2)), 8.5);
  EXPECT_DOUBLE_EQ(std::get<double>(t.finalize(0, 3)), 8.5 / 3);
  EXPECT_EQ(std::get<int64_t>(t.finalize(0, 4)), 1);
  EXPECT_EQ(std::get<std::string>(t.finalize(0, 5)), "c");
}

TEST(Aggregate, EmptyInputGlobalGivesOneRowCountZeroOthersNull) {
  auto t = make_table({}, {});
  DataChunk out;
  ASSERT_TRUE(t.emit(out, 10));
  ASSERT_EQ(out.size(), 1u);
  EXPECT_EQ(std::get<int64_t>(out.column(0).get(0)), 0);
  EXPECT_EQ(std::get<int64_t>(out.column(1).get(0)), 0);
  for (size_t j = 2; j < 6; ++j) EXPECT_TRUE(is_null(out.column(j).get(0))) << j;
}

TEST(Aggregate, EmptyInputWithGroupByGivesNoRows) {
  auto t = make_table({2}, {DataType::STRING});
  DataChunk out;
  EXPECT_FALSE(t.emit(out, 10));
}

TEST(Aggregate, AllNullGroupYieldsNullSum) {
  DataChunk c;
  c.reset(schema().types());
  c.column(0).append(Value{int64_t{1}});
  c.column(1).append(Value{});
  c.column(2).append(Value{std::string("g")});
  c.column(3).append(Value{true});
  auto t = make_table({2}, {DataType::STRING});
  t.consume(c);
  EXPECT_EQ(std::get<int64_t>(t.finalize(0, 0)), 1);
  EXPECT_EQ(std::get<int64_t>(t.finalize(0, 1)), 0);
  EXPECT_TRUE(is_null(t.finalize(0, 2)));
  EXPECT_TRUE(is_null(t.finalize(0, 3)));
}

TEST(Aggregate, GroupByNullFormsItsOwnGroup) {
  auto t = make_table({2}, {DataType::STRING});
  t.consume(sample());
  EXPECT_EQ(t.group_count(), 4u);  // a, b, NULL, c
  DataChunk out;
  ASSERT_TRUE(t.emit(out, 100));
  EXPECT_EQ(std::get<std::string>(out.column(0).get(0)), "a");  // first-seen order
  EXPECT_TRUE(is_null(out.column(0).get(2)));
  EXPECT_EQ(std::get<int64_t>(out.column(1).get(0)), 2);  // COUNT(*) for 'a'
}

TEST(Aggregate, MergeOfPartialsEqualsSingleTable) {
  auto whole = make_table({2}, {DataType::STRING});
  whole.consume(sample());

  // Split the same rows over two partial tables.
  auto c = sample();
  DataChunk a, b;
  a.reset(schema().types());
  b.reset(schema().types());
  a.append_slice(c, 0, 2);
  b.append_slice(c, 2, 3);
  auto pa = make_table({2}, {DataType::STRING});
  auto pb = make_table({2}, {DataType::STRING});
  pa.consume(a);
  pb.consume(b);
  auto merged = make_table({2}, {DataType::STRING});
  merged.merge(pa);
  merged.merge(pb);

  ASSERT_EQ(merged.group_count(), whole.group_count());
  DataChunk x, y;
  whole.emit(x, 100);
  merged.emit(y, 100);
  for (size_t r = 0; r < x.size(); ++r) {
    for (size_t col = 0; col < x.column_count(); ++col) {
      const Value vx = x.column(col).get(r), vy = y.column(col).get(r);
      EXPECT_TRUE(values_identical(vx, vy)) << "row " << r << " col " << col;
    }
  }
}

TEST(Aggregate, AvgMergeUsesSumAndCountNotAverageOfAverages) {
  DataChunk a, b;
  a.reset({DataType::FLOAT64});
  b.reset({DataType::FLOAT64});
  a.column(0).append(Value{10.0});                              // partial avg 10
  for (int i = 0; i < 3; ++i) b.column(0).append(Value{20.0});  // partial avg 20
  std::vector<AggregateSpec> spec = {{AggFunc::Avg, 0, DataType::FLOAT64, DataType::FLOAT64}};
  AggregateTable pa({}, {}, spec), pb({}, {}, spec), m({}, {}, spec);
  pa.consume(a);
  pb.consume(b);
  m.merge(pa);
  m.merge(pb);
  EXPECT_DOUBLE_EQ(std::get<double>(m.finalize(0, 0)), 17.5);  // not (10+20)/2 = 15
}

TEST(Aggregate, IntSumOverflowIsAnError) {
  DataChunk c;
  c.reset({DataType::INT64});
  c.column(0).append(Value{INT64_MAX});
  c.column(0).append(Value{int64_t{1}});
  AggregateTable t({}, {}, {{AggFunc::Sum, 0, DataType::INT64, DataType::INT64}});
  EXPECT_THROW(t.consume(c), ExecutionError);
}

TEST(Aggregate, MinMaxOnStringsAndNegativeNumbers) {
  DataChunk c;
  c.reset({DataType::INT64, DataType::STRING});
  for (int64_t v : {-5, 3, -9, 7}) c.column(0).append(Value{v});
  for (const char* s : {"pear", "apple", "zebra", "mango"})
    c.column(1).append(Value{std::string(s)});
  AggregateTable t({}, {},
                   {{AggFunc::Min, 0, DataType::INT64, DataType::INT64},
                    {AggFunc::Max, 0, DataType::INT64, DataType::INT64},
                    {AggFunc::Min, 1, DataType::STRING, DataType::STRING},
                    {AggFunc::Max, 1, DataType::STRING, DataType::STRING}});
  t.consume(c);
  EXPECT_EQ(std::get<int64_t>(t.finalize(0, 0)), -9);
  EXPECT_EQ(std::get<int64_t>(t.finalize(0, 1)), 7);
  EXPECT_EQ(std::get<std::string>(t.finalize(0, 2)), "apple");
  EXPECT_EQ(std::get<std::string>(t.finalize(0, 3)), "zebra");
}
