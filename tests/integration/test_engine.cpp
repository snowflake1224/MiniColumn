#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <random>

#include "minicol/common/error.hpp"
#include "minicol/engine.hpp"
#include "minicol/storage/mcol_writer.hpp"
#include "test_util.hpp"

using namespace minicol;
using minicol_test::TempDir;

namespace {

// Exact comparison, row order included.
::testing::AssertionResult same_rows(const std::vector<Row>& a, const std::vector<Row>& b,
                                     double tol = 0) {
  if (a.size() != b.size())
    return ::testing::AssertionFailure() << "row count " << a.size() << " vs " << b.size();
  for (size_t r = 0; r < a.size(); ++r) {
    for (size_t c = 0; c < a[r].size(); ++c) {
      const Value& x = a[r][c];
      const Value& y = b[r][c];
      bool eq = values_identical(x, y);
      if (!eq && tol > 0 && std::holds_alternative<double>(x) &&
          std::holds_alternative<double>(y)) {
        const double dx = std::get<double>(x), dy = std::get<double>(y);
        eq = std::fabs(dx - dy) <= tol * std::max({1.0, std::fabs(dx), std::fabs(dy)});
      }
      if (!eq) {
        return ::testing::AssertionFailure() << "row " << r << " col " << c << ": "
                                             << value_to_string(x) << " vs " << value_to_string(y);
      }
    }
  }
  return ::testing::AssertionSuccess();
}

std::vector<Row> sorted(std::vector<Row> rows) {
  std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
    for (size_t i = 0; i < a.size(); ++i) {
      const bool na = is_null(a[i]), nb = is_null(b[i]);
      if (na != nb) return na;
      if (na) continue;
      const int c = compare_values(a[i], b[i]);
      if (c != 0) return c < 0;
    }
    return false;
  });
  return rows;
}

struct SalesDb {
  TempDir dir;
  std::filesystem::path path;
  std::unique_ptr<Engine> engine;
  SalesDb(size_t rows, size_t group_size, uint64_t seed = 7) {
    path = dir.file("sales.mcol");
    write_mcol_file(path, minicol_test::sales_schema(),
                    minicol_test::make_sales_groups(rows, group_size, seed));
    engine = std::make_unique<Engine>(path);
  }
  std::vector<Row> run(const std::string& sql, const QueryOptions& o = {}) const {
    return engine->execute(sql, o).rows();
  }
};

}  // namespace

// ---- a tiny table with hand-computed answers -------------------------------------------------

namespace {
struct TinyDb {
  TempDir dir;
  std::unique_ptr<Engine> engine;
  TinyDb() {
    Schema s({{"id", DataType::INT64},
              {"g", DataType::STRING},
              {"x", DataType::FLOAT64},
              {"ok", DataType::BOOLEAN}});
    auto mk = [&](std::vector<Row> rows) {
      DataChunk c(s.types());
      for (auto& r : rows) c.append_row(r);
      return c;
    };
    const Value N{};
    std::vector<DataChunk> groups;
    groups.push_back(mk({{int64_t{1}, std::string("a"), 10.0, true},
                         {int64_t{2}, std::string("b"), 20.0, false},
                         {int64_t{3}, std::string("a"), N, true}}));
    groups.push_back(mk({{int64_t{4}, N, 5.0, N},
                         {int64_t{5}, std::string("b"), 40.0, true},
                         {int64_t{6}, std::string("a"), 1.5, false}}));
    write_mcol_file(dir.file("t.mcol"), s, groups);
    engine = std::make_unique<Engine>(dir.file("t.mcol"));
  }
  std::vector<Row> run(const std::string& sql, size_t threads = 1) const {
    QueryOptions o;
    o.threads = threads;
    return engine->execute(sql, o).rows();
  }
};
}  // namespace

TEST(EngineTiny, SelectColumnsAndWhere) {
  TinyDb db;
  auto r = db.run("SELECT id, g FROM t WHERE x > 5");
  ASSERT_EQ(r.size(), 3u);  // rows 1, 2, 5 (x=5.0 is not > 5; NULL x dropped)
  EXPECT_EQ(std::get<int64_t>(r[0][0]), 1);
  EXPECT_EQ(std::get<int64_t>(r[1][0]), 2);
  EXPECT_EQ(std::get<int64_t>(r[2][0]), 5);
}

TEST(EngineTiny, GroupByAggregatesWithNulls) {
  TinyDb db;
  auto r = sorted(
      db.run("SELECT g, COUNT(*), COUNT(x), SUM(x), AVG(x), MIN(x), MAX(x) FROM t GROUP BY g"));
  ASSERT_EQ(r.size(), 3u);
  // NULL group: id 4 only
  EXPECT_TRUE(is_null(r[0][0]));
  EXPECT_EQ(std::get<int64_t>(r[0][1]), 1);
  EXPECT_DOUBLE_EQ(std::get<double>(r[0][3]), 5.0);
  // 'a': ids 1,3,6 -> x = 10, NULL, 1.5
  EXPECT_EQ(std::get<std::string>(r[1][0]), "a");
  EXPECT_EQ(std::get<int64_t>(r[1][1]), 3);
  EXPECT_EQ(std::get<int64_t>(r[1][2]), 2);
  EXPECT_DOUBLE_EQ(std::get<double>(r[1][3]), 11.5);
  EXPECT_DOUBLE_EQ(std::get<double>(r[1][4]), 5.75);
  EXPECT_DOUBLE_EQ(std::get<double>(r[1][5]), 1.5);
  EXPECT_DOUBLE_EQ(std::get<double>(r[1][6]), 10.0);
  // 'b': 20, 40
  EXPECT_DOUBLE_EQ(std::get<double>(r[2][3]), 60.0);
}

TEST(EngineTiny, GlobalAggregates) {
  TinyDb db;
  auto r = db.run("SELECT COUNT(*), COUNT(x), SUM(x), MAX(g) FROM t");
  ASSERT_EQ(r.size(), 1u);
  EXPECT_EQ(std::get<int64_t>(r[0][0]), 6);
  EXPECT_EQ(std::get<int64_t>(r[0][1]), 5);
  EXPECT_DOUBLE_EQ(std::get<double>(r[0][2]), 76.5);
  EXPECT_EQ(std::get<std::string>(r[0][3]), "b");
}

TEST(EngineTiny, EmptyResultAggregatesFollowSqlRules) {
  TinyDb db;
  auto g = db.run("SELECT COUNT(*), SUM(x), AVG(x), MIN(x) FROM t WHERE id > 100");
  ASSERT_EQ(g.size(), 1u);
  EXPECT_EQ(std::get<int64_t>(g[0][0]), 0);
  for (size_t i = 1; i < 4; ++i) EXPECT_TRUE(is_null(g[0][i]));
  EXPECT_TRUE(db.run("SELECT g, COUNT(*) FROM t WHERE id > 100 GROUP BY g").empty());
  EXPECT_TRUE(db.run("SELECT id FROM t WHERE id > 100").empty());
}

TEST(EngineTiny, CountStarWithNoColumnsRead) {
  TinyDb db;
  EXPECT_EQ(std::get<int64_t>(db.run("SELECT COUNT(*) FROM t")[0][0]), 6);
  auto res = db.engine->execute("SELECT COUNT(*) FROM t");
  EXPECT_EQ(res.profile.columns_read, 0u);
  EXPECT_EQ(res.profile.bytes_read, 0u);
}

TEST(EngineTiny, IsNullAndNotNull) {
  TinyDb db;
  EXPECT_EQ(std::get<int64_t>(db.run("SELECT COUNT(*) FROM t WHERE x IS NULL")[0][0]), 1);
  EXPECT_EQ(std::get<int64_t>(db.run("SELECT COUNT(*) FROM t WHERE g IS NOT NULL")[0][0]), 5);
}

TEST(EngineTiny, ThreeValuedLogicInWhere) {
  TinyDb db;
  // ok: T F T N T F ; x>5: T T N F T F
  EXPECT_EQ(db.run("SELECT id FROM t WHERE ok AND x > 5").size(), 2u);  // ids 1, 5
  EXPECT_EQ(db.run("SELECT id FROM t WHERE ok OR x > 5").size(), 4u);   // ids 1,2,3,5
  EXPECT_EQ(db.run("SELECT id FROM t WHERE NOT ok").size(), 2u);        // ids 2, 6 (NULL stays out)
  EXPECT_EQ(db.run("SELECT id FROM t WHERE ok = false OR ok IS NULL").size(), 3u);
  EXPECT_TRUE(db.run("SELECT id FROM t WHERE x = NULL").empty());
}

TEST(EngineTiny, OrderByNullsLastAndLimit) {
  TinyDb db;
  auto asc = db.run("SELECT id, x FROM t ORDER BY x");
  EXPECT_DOUBLE_EQ(std::get<double>(asc[0][1]), 1.5);
  EXPECT_TRUE(is_null(asc[5][1]));  // NULL last
  auto desc = db.run("SELECT id, x FROM t ORDER BY x DESC");
  EXPECT_DOUBLE_EQ(std::get<double>(desc[0][1]), 40.0);
  EXPECT_TRUE(is_null(desc[5][1]));  // NULL last in DESC too
  auto lim = db.run("SELECT id, x FROM t ORDER BY x DESC LIMIT 2");
  ASSERT_EQ(lim.size(), 2u);
  EXPECT_EQ(std::get<int64_t>(lim[0][0]), 5);
  EXPECT_EQ(std::get<int64_t>(lim[1][0]), 2);
}

TEST(EngineTiny, OrderByAggregateAndAlias) {
  TinyDb db;
  auto r = db.run("SELECT g, SUM(x) AS s FROM t WHERE g IS NOT NULL GROUP BY g ORDER BY s DESC");
  ASSERT_EQ(r.size(), 2u);
  EXPECT_EQ(std::get<std::string>(r[0][0]), "b");
  auto r2 = db.run("SELECT g, COUNT(*) FROM t GROUP BY g ORDER BY COUNT(*) DESC LIMIT 1");
  EXPECT_EQ(std::get<std::string>(r2[0][0]), "a");
}

TEST(EngineTiny, SelectStarAndSameColumnTwice) {
  TinyDb db;
  EXPECT_EQ(db.run("SELECT * FROM t").size(), 6u);
  auto r = db.run("SELECT id, id AS again FROM t WHERE id = 3");
  ASSERT_EQ(r.size(), 1u);
  EXPECT_EQ(std::get<int64_t>(r[0][1]), 3);
}

TEST(EngineTiny, MultipleGroupColumns) {
  TinyDb db;
  auto r = db.run("SELECT g, ok, COUNT(*) FROM t GROUP BY g, ok");
  int64_t total = 0;
  for (auto& row : r) total += std::get<int64_t>(row[2]);
  EXPECT_EQ(total, 6);
  EXPECT_EQ(r.size(), 5u);  // (a,T) (b,F) (NULL,NULL) (b,T) (a,F)
}

TEST(EngineTiny, ExplainReturnsPlanText) {
  TinyDb db;
  auto res = db.engine->execute("EXPLAIN SELECT g, SUM(x) FROM t WHERE id > 2 GROUP BY g");
  ASSERT_EQ(res.column_names.size(), 1u);
  std::string all;
  for (auto& r : res.rows()) all += std::get<std::string>(r[0]) + "\n";
  EXPECT_NE(all.find("Logical plan"), std::string::npos);
  EXPECT_NE(all.find("projection pushdown"), std::string::npos);
  EXPECT_NE(all.find("TableScan"), std::string::npos);
  EXPECT_EQ(all.find("EXPLAIN ANALYZE"), std::string::npos);
}

// ---- optimisations: results unchanged, plan changed, metrics changed -------------------------

TEST(Optimizations, ProjectionPushdownReducesColumnsAndBytes) {
  SalesDb db(20000, 2000);
  const std::string q = "SELECT region, SUM(amount) FROM sales GROUP BY region";
  QueryOptions off, on;
  off.optimizer = OptimizerOptions::none();
  auto r_off = db.engine->execute(q, off);
  auto r_on = db.engine->execute(q, on);
  EXPECT_TRUE(same_rows(r_off.rows(), r_on.rows()));  // 1) result unchanged
  EXPECT_EQ(r_off.profile.columns_read, 7u);          // 2) plan changed
  EXPECT_EQ(r_on.profile.columns_read, 2u);
  EXPECT_LT(r_on.profile.bytes_read, r_off.profile.bytes_read / 2);  // 3) I/O changed
}

TEST(Optimizations, RowGroupPruningSkipsGroupsAndBytes) {
  SalesDb db(20000, 1000);  // 20 row groups, order_id ascending
  const std::string q = "SELECT COUNT(*), SUM(amount) FROM sales WHERE order_id > 18000";
  QueryOptions off, on;
  off.optimizer.row_group_pruning = false;
  auto r_off = db.engine->execute(q, off);
  auto r_on = db.engine->execute(q, on);
  EXPECT_TRUE(same_rows(r_off.rows(), r_on.rows()));
  EXPECT_EQ(r_off.profile.row_groups_skipped, 0u);
  EXPECT_EQ(r_on.profile.row_groups_skipped, 18u);  // groups 1..18 end at order_id <= 18000
  EXPECT_LT(r_on.profile.bytes_read, r_off.profile.bytes_read / 5);
  EXPECT_LT(r_on.profile.rows_read, r_off.profile.rows_read / 5);
  EXPECT_EQ(std::get<int64_t>(r_on.rows()[0][0]), 2000);
}

TEST(Optimizations, PruningBoundariesAreConservative) {
  SalesDb db(1000, 100);  // group g holds ids 100g+1 .. 100g+100
  auto skipped = [&](const std::string& cond) {
    return db.engine->execute("SELECT COUNT(*) FROM sales WHERE " + cond)
        .profile.row_groups_skipped;
  };
  EXPECT_EQ(skipped("order_id > 900"), 9u);   // max of group 8 is exactly 900: no value > 900
  EXPECT_EQ(skipped("order_id >= 900"), 8u);  // group 8 contains 900
  EXPECT_EQ(skipped("order_id < 101"),
            9u);  // group 1 contains 101? min is 101 -> not < 101: skipped
  EXPECT_EQ(skipped("order_id <= 101"), 8u);
  EXPECT_EQ(skipped("order_id = 250"), 9u);
  EXPECT_EQ(skipped("order_id != 250"), 0u);  // can't rule anything out
  EXPECT_EQ(skipped("order_id > 5 AND order_id < 50"), 9u);
  EXPECT_EQ(skipped("order_id < 50 OR order_id > 950"), 8u);  // OR: both sides must fail
  EXPECT_EQ(skipped("order_id < 50 OR quantity = 3"), 0u);    // other side unprovable
  EXPECT_EQ(skipped("NOT (order_id > 5)"), 0u);               // NOT is not analysed
  EXPECT_EQ(skipped("500 < order_id"), 5u);                   // literal on the left
  EXPECT_EQ(skipped("order_id = NULL"), 10u);                 // always UNKNOWN
}

TEST(Optimizations, NullStatisticsPrune) {
  TinyDb db;
  auto skipped = [&](const std::string& cond) {
    return db.engine->execute("SELECT COUNT(*) FROM t WHERE " + cond).profile.row_groups_skipped;
  };
  EXPECT_EQ(skipped("g IS NULL"), 1u);  // group 0 has no NULL g
  EXPECT_EQ(skipped("x IS NULL"), 1u);  // group 1 has no NULL x
  EXPECT_EQ(skipped("id IS NULL"), 2u);
  EXPECT_EQ(skipped("id IS NOT NULL"), 0u);
}

TEST(Optimizations, PredicatePushdownRowsFilteredAccounting) {
  SalesDb db(5000, 1000);
  const std::string q = "SELECT COUNT(*) FROM sales WHERE quantity > 5";
  QueryOptions off;
  off.optimizer.predicate_pushdown = false;
  auto a = db.engine->execute(q, off);
  auto b = db.engine->execute(q);
  EXPECT_TRUE(same_rows(a.rows(), b.rows()));
  EXPECT_EQ(a.profile.rows_filtered, b.profile.rows_filtered);
  EXPECT_NE(a.profile.find("filter"), nullptr);  // separate Filter operator
  EXPECT_EQ(b.profile.find("filter"), nullptr);  // folded into the scan
}

// ---- equivalence across every execution configuration ----------------------------------------

namespace {
const char* kQueries[] = {
    "SELECT region, SUM(amount) AS total FROM sales GROUP BY region",
    "SELECT category, COUNT(*) AS n FROM sales WHERE amount > 500 GROUP BY category",
    "SELECT region, AVG(amount) FROM sales WHERE quantity >= 3 AND cancelled = false GROUP BY "
    "region",
    "SELECT COUNT(*) FROM sales WHERE amount > 1000",
    "SELECT category, MIN(amount), MAX(amount) FROM sales GROUP BY category",
    "SELECT region, category, COUNT(*), SUM(quantity) FROM sales GROUP BY region, category",
    "SELECT region, SUM(amount) AS t, COUNT(*) FROM sales WHERE amount > 100 GROUP BY region ORDER "
    "BY t DESC LIMIT 3",
    "SELECT COUNT(*) FROM sales WHERE amount IS NULL",
    "SELECT customer_id, SUM(amount) FROM sales WHERE order_id > 7000 AND (region = 'north' OR "
    "region IS NULL) GROUP BY customer_id",
    "SELECT order_id, region, amount FROM sales WHERE amount < 20 AND NOT cancelled",
    "SELECT order_id, amount FROM sales WHERE order_id > 3000 ORDER BY amount DESC LIMIT 15",
    "SELECT order_id FROM sales WHERE quantity = 4 LIMIT 25",
    "SELECT COUNT(amount), COUNT(*), SUM(quantity), MIN(region), MAX(region) FROM sales",
    "SELECT region FROM sales WHERE order_id < 0",
    "SELECT cancelled, COUNT(*) FROM sales GROUP BY cancelled ORDER BY cancelled",
    "SELECT order_id FROM sales WHERE customer_id > 400 OR amount >= 1990.5",
};
}

TEST(Equivalence, EveryConfigurationReturnsIdenticalRows) {
  SalesDb db(12345, 1000);
  for (const char* q : kQueries) {
    QueryOptions ref;  // optimised, 1 thread, batch 2048
    const auto expected = db.run(q, ref);
    for (int mask = 0; mask < 8; ++mask) {
      for (size_t threads : {size_t{1}, size_t{3}}) {
        for (size_t batch : {size_t{3}, size_t{2048}}) {
          QueryOptions o;
          o.optimizer = {(mask & 1) != 0, (mask & 2) != 0, (mask & 4) != 0};
          o.threads = threads;
          o.batch_size = batch;
          ASSERT_TRUE(same_rows(expected, db.run(q, o)))
              << q << " mask=" << mask << " threads=" << threads << " batch=" << batch;
        }
      }
    }
  }
}

TEST(Equivalence, RowBaselineAgreesWithVectorisedEngine) {
  SalesDb db(8000, 1500);
  for (const char* q : kQueries) {
    QueryOptions base;
    base.row_baseline = true;
    base.optimizer = OptimizerOptions::none();
    const bool ordered = std::string(q).find("ORDER BY") != std::string::npos;
    auto a = db.run(q);
    auto b = db.run(q, base);
    if (!ordered) {
      a = sorted(a);
      b = sorted(b);
    }
    // LIMIT without ORDER BY picks "the first N rows" which both engines define the same way.
    EXPECT_TRUE(same_rows(a, b, 1e-9)) << q;
  }
}

TEST(Equivalence, LimitWithoutOrderIsPrefixOfFullScanOrder) {
  SalesDb db(10000, 700);
  auto all = db.run("SELECT order_id FROM sales WHERE quantity = 4");
  QueryOptions par;
  par.threads = 4;
  auto lim = db.run("SELECT order_id FROM sales WHERE quantity = 4 LIMIT 30", par);
  ASSERT_EQ(lim.size(), 30u);
  for (size_t i = 0; i < lim.size(); ++i) EXPECT_TRUE(values_identical(lim[i][0], all[i][0]));
}

TEST(Equivalence, LimitShortCircuitStopsReadingEarly) {
  SalesDb db(20000, 1000);
  auto full = db.engine->execute("SELECT order_id FROM sales");
  auto lim = db.engine->execute("SELECT order_id FROM sales LIMIT 10");
  EXPECT_EQ(lim.row_count(), 10u);
  EXPECT_LT(lim.profile.rows_read, full.profile.rows_read / 5);
}

// ---- randomised pruning soundness -----------------------------------------------------------

TEST(Property, PruningNeverChangesResults) {
  SalesDb db(6000, 250, 99);
  std::mt19937_64 rng(2024);
  const char* ops[] = {"=", "!=", "<", "<=", ">", ">="};
  const char* cols[] = {"order_id", "customer_id", "quantity", "amount"};
  for (int trial = 0; trial < 300; ++trial) {
    auto atom = [&]() {
      const char* col = cols[rng() % 4];
      std::string lit = std::string(col) == "amount"
                            ? std::to_string(static_cast<double>(rng() % 2200) / 1.0)
                            : std::to_string(static_cast<int64_t>(rng() % 6500) - 100);
      if (std::string(col) == "quantity") lit = std::to_string(rng() % 12);
      if (rng() % 10 == 0) return std::string(col) + (rng() % 2 ? " IS NULL" : " IS NOT NULL");
      return std::string(col) + " " + ops[rng() % 6] + " " + lit;
    };
    std::string cond = atom();
    for (int k = rng() % 3; k > 0; --k)
      cond = "(" + cond + (rng() % 2 ? " AND " : " OR ") + atom() + ")";
    if (rng() % 6 == 0) cond = "NOT " + cond;
    const std::string q = "SELECT COUNT(*), SUM(quantity), MIN(order_id) FROM sales WHERE " + cond;
    QueryOptions off, on;
    off.optimizer.row_group_pruning = false;
    ASSERT_TRUE(same_rows(db.run(q, off), db.run(q, on))) << q;
  }
}

TEST(Property, SequentialAndParallelAgreeRepeatedly) {
  SalesDb db(30000, 1500, 5);
  const std::string q =
      "SELECT region, category, SUM(amount), AVG(amount), COUNT(*) FROM sales GROUP BY region, "
      "category";
  const auto expected = db.run(q);
  for (int i = 0; i < 25; ++i) {
    QueryOptions o;
    o.threads = 2 + static_cast<size_t>(i % 4);
    ASSERT_TRUE(same_rows(expected, db.run(q, o))) << "run " << i;
  }
}

// ---- failures --------------------------------------------------------------------------------

TEST(Failures, WorkerExceptionPropagatesToCaller) {
  SalesDb db(10000, 1000);
  std::filesystem::resize_file(db.path,
                               64);  // truncate under the open reader: chunk reads now fail
  QueryOptions o;
  o.threads = 4;
  EXPECT_THROW(db.engine->execute("SELECT SUM(amount) FROM sales", o), MinicolError);
  // The process is still healthy: a fresh pool works for the next query on a valid file.
  SalesDb ok(1000, 100);
  EXPECT_NO_THROW(ok.engine->execute("SELECT SUM(amount) FROM sales", o));
}

TEST(Failures, IntegerSumOverflowSurfacesAsExecutionError) {
  TempDir dir;
  Schema s({{"v", DataType::INT64}});
  std::vector<DataChunk> groups;
  for (int g = 0; g < 2; ++g) {
    DataChunk c(s.types());
    c.append_row({Value{INT64_MAX / 2 + 1}});
    groups.push_back(std::move(c));
  }
  write_mcol_file(dir.file("o.mcol"), s, groups);
  Engine e(dir.file("o.mcol"));
  QueryOptions o;
  o.threads = 2;
  EXPECT_THROW(e.execute("SELECT SUM(v) FROM o", o),
               ExecutionError);  // overflow found while merging
}

TEST(Profile, AnalyzeNumbersMatchTheQuery) {
  SalesDb db(10000, 1000);
  QueryOptions o;
  o.threads = 3;
  auto res = db.engine->execute(
      "SELECT region, COUNT(*) FROM sales WHERE order_id > 5000 GROUP BY region", o);
  const auto& p = res.profile;
  EXPECT_EQ(p.threads, 3u);
  EXPECT_EQ(p.row_groups_total, 10u);
  EXPECT_EQ(p.row_groups_skipped, 5u);
  EXPECT_EQ(p.rows_read, 5000u);
  EXPECT_EQ(p.rows_filtered + p.find("scan")->rows_out, p.rows_read);
  int64_t counted = 0;
  for (auto& r : res.rows()) counted += std::get<int64_t>(r[1]);
  EXPECT_EQ(static_cast<uint64_t>(counted), p.find("scan")->rows_out);
  EXPECT_EQ(p.rows_emitted, res.row_count());
  EXPECT_GT(p.total_ms, 0.0);
  const std::string text = db.engine->explain(
      "SELECT region, COUNT(*) FROM sales WHERE order_id > 5000 GROUP BY region", o, true);
  EXPECT_NE(text.find("5 skipped of 10"), std::string::npos);
  EXPECT_NE(text.find("worker threads       : 3"), std::string::npos);
}
