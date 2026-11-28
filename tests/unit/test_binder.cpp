#include <gtest/gtest.h>

#include "minicol/common/error.hpp"
#include "minicol/optimizer/optimizer.hpp"
#include "minicol/parser/parser.hpp"
#include "minicol/planner/binder.hpp"
#include "minicol/planner/logical_plan.hpp"

using namespace minicol;

namespace {
Schema sales() {
  return Schema({{"id", DataType::INT64},
                 {"region", DataType::STRING},
                 {"amount", DataType::FLOAT64},
                 {"qty", DataType::INT64},
                 {"cancelled", DataType::BOOLEAN}});
}
BoundQuery bind(const std::string& sql) {
  return bind_select(parse_sql(sql), sales());
}
}  // namespace

TEST(Binder, ResolvesColumnsCaseInsensitively) {
  auto q = bind("SELECT REGION, Amount FROM sales");
  ASSERT_EQ(q.select.size(), 2u);
  EXPECT_EQ(q.select[0].name, "region");  // canonical schema spelling
  EXPECT_EQ(q.select[1].index, 2u);
  EXPECT_FALSE(q.is_aggregate);
}

TEST(Binder, UnknownColumnMessageListsAvailable) {
  try {
    bind("SELECT nope FROM sales");
    FAIL();
  } catch (const BindError& e) {
    const std::string m = e.what();
    EXPECT_NE(m.find("unknown column 'nope'"), std::string::npos);
    EXPECT_NE(m.find("amount"), std::string::npos);
  }
  EXPECT_THROW(bind("SELECT id FROM sales WHERE nope > 1"), BindError);
  EXPECT_THROW(bind("SELECT region, COUNT(*) FROM sales GROUP BY nope"), BindError);
  EXPECT_THROW(bind("SELECT SUM(nope) FROM sales"), BindError);
}

TEST(Binder, TypeValidation) {
  EXPECT_THROW(bind("SELECT id FROM sales WHERE region > 5"), BindError);
  EXPECT_THROW(bind("SELECT id FROM sales WHERE cancelled = 1"), BindError);
  EXPECT_THROW(bind("SELECT id FROM sales WHERE amount = 'x'"), BindError);
  EXPECT_THROW(bind("SELECT SUM(region) FROM sales"), BindError);
  EXPECT_THROW(bind("SELECT AVG(cancelled) FROM sales"), BindError);
  EXPECT_THROW(bind("SELECT MIN(cancelled) FROM sales"), BindError);
  EXPECT_THROW(bind("SELECT id FROM sales WHERE id"), BindError);    // INT64 is not a condition
  EXPECT_NO_THROW(bind("SELECT id FROM sales WHERE qty > amount"));  // numeric vs numeric
  EXPECT_NO_THROW(bind("SELECT id FROM sales WHERE cancelled"));
  EXPECT_NO_THROW(bind("SELECT MIN(region), MAX(region) FROM sales"));
  EXPECT_NO_THROW(bind("SELECT id FROM sales WHERE amount = NULL"));
}

TEST(Binder, AggregatesNotAllowedInWhere) {
  EXPECT_THROW(bind("SELECT region FROM sales WHERE SUM(amount) > 1"), BindError);
}

TEST(Binder, GroupByRules) {
  EXPECT_THROW(bind("SELECT region, SUM(amount) FROM sales"), BindError);
  EXPECT_THROW(bind("SELECT id, SUM(amount) FROM sales GROUP BY region"), BindError);
  EXPECT_THROW(bind("SELECT * FROM sales GROUP BY region"), BindError);
  auto q = bind("SELECT region, SUM(amount) AS t, COUNT(*) FROM sales GROUP BY region");
  EXPECT_TRUE(q.is_aggregate);
  EXPECT_EQ(q.group_keys.size(), 1u);
  EXPECT_EQ(q.aggregates.size(), 2u);
  EXPECT_EQ(q.select[1].name, "t");
  EXPECT_EQ(q.select[2].name, "COUNT(*)");
  EXPECT_EQ(q.select[1].type, DataType::FLOAT64);
}

TEST(Binder, ResultTypes) {
  auto q = bind("SELECT SUM(qty), AVG(qty), MIN(amount), COUNT(region), SUM(amount) FROM sales");
  EXPECT_EQ(q.select[0].type, DataType::INT64);
  EXPECT_EQ(q.select[1].type, DataType::FLOAT64);
  EXPECT_EQ(q.select[2].type, DataType::FLOAT64);
  EXPECT_EQ(q.select[3].type, DataType::INT64);
  EXPECT_EQ(q.select[4].type, DataType::FLOAT64);
}

TEST(Binder, DuplicateAggregatesShareOneAccumulator) {
  auto q = bind("SELECT SUM(amount), SUM(amount) AS again FROM sales");
  EXPECT_EQ(q.aggregates.size(), 1u);
  EXPECT_EQ(q.select.size(), 2u);
}

TEST(Binder, OrderByResolution) {
  auto q =
      bind("SELECT region, SUM(amount) AS total FROM sales GROUP BY region ORDER BY total DESC");
  EXPECT_EQ(*q.order_item, 1u);
  EXPECT_TRUE(q.order_desc);
  auto q2 = bind("SELECT region, SUM(amount) FROM sales GROUP BY region ORDER BY SUM(amount)");
  EXPECT_EQ(*q2.order_item, 1u);
  auto q3 = bind("SELECT region, qty FROM sales ORDER BY region");
  EXPECT_EQ(*q3.order_item, 0u);
  EXPECT_THROW(bind("SELECT region FROM sales ORDER BY amount"), BindError);
  EXPECT_THROW(bind("SELECT region, COUNT(*) FROM sales GROUP BY region ORDER BY SUM(amount)"),
               BindError);
}

TEST(Binder, StarExpandsInNonAggregateQueries) {
  EXPECT_EQ(bind("SELECT * FROM sales").select.size(), 5u);
}

TEST(Planner, BuildsChainAndPrintsIt) {
  auto plan = build_logical_plan(
      bind("SELECT region, SUM(amount) AS total FROM sales WHERE amount > 1 GROUP BY region "
           "ORDER BY total DESC LIMIT 5"));
  const std::string text = print_logical_plan(*plan);
  EXPECT_LT(text.find("Limit 5"), text.find("Sort total DESC"));
  EXPECT_LT(text.find("Sort"), text.find("Projection"));
  EXPECT_LT(text.find("Projection"), text.find("Aggregate"));
  EXPECT_LT(text.find("Aggregate"), text.find("Filter amount > 1"));
  EXPECT_LT(text.find("Filter"), text.find("Scan sales"));
}

// ---- optimiser -------------------------------------------------------------------------------

namespace {
struct Opt {
  std::unique_ptr<LogicalNode> plan;
  OptimizationReport report;
};
Opt optimise(const std::string& sql, OptimizerOptions o = {}) {
  Opt r;
  r.plan = optimize_plan(build_logical_plan(bind(sql)), o, r.report);
  return r;
}
const LogicalScan& find_scan(const LogicalNode& n) {
  const LogicalNode* p = &n;
  while (p->kind != LogicalKind::Scan) p = p->child.get();
  return static_cast<const LogicalScan&>(*p);
}
bool has_filter_node(const LogicalNode& n) {
  for (const LogicalNode* p = &n; p; p = p->child.get()) {
    if (p->kind == LogicalKind::Filter) return true;
  }
  return false;
}
}  // namespace

TEST(Optimizer, PredicatePushdownRemovesFilterNode) {
  auto o = optimise("SELECT region FROM sales WHERE amount > 5");
  EXPECT_FALSE(has_filter_node(*o.plan));
  EXPECT_TRUE(find_scan(*o.plan).pushed_predicate != nullptr);
  auto off = optimise("SELECT region FROM sales WHERE amount > 5", {false, true, true});
  EXPECT_TRUE(has_filter_node(*off.plan));
  EXPECT_TRUE(find_scan(*off.plan).pushed_predicate == nullptr);
}

TEST(Optimizer, ProjectionPushdownReadsOnlyNeededColumns) {
  auto o = optimise("SELECT region, SUM(amount) FROM sales WHERE qty >= 3 GROUP BY region");
  const auto& scan = find_scan(*o.plan);
  EXPECT_EQ(scan.columns, (std::vector<size_t>{1, 2, 3}));  // region, amount, qty
  // Positions inside the plan were remapped: predicate now refers to scan position 2 (qty).
  EXPECT_EQ(scan.pushed_predicate->children[0]->column, 2);
  auto none = optimise("SELECT region, SUM(amount) FROM sales WHERE qty >= 3 GROUP BY region",
                       OptimizerOptions::none());
  EXPECT_EQ(find_scan(*none.plan).columns.size(), 5u);
}

TEST(Optimizer, CountStarNeedsNoColumns) {
  auto o = optimise("SELECT COUNT(*) FROM sales");
  EXPECT_TRUE(find_scan(*o.plan).columns.empty());
}

TEST(Optimizer, NonAggregateProjectionIsRemapped) {
  auto o = optimise("SELECT qty, region FROM sales");
  const auto& scan = find_scan(*o.plan);
  EXPECT_EQ(scan.columns, (std::vector<size_t>{1, 3}));
  const auto& proj = static_cast<const LogicalProjection&>(*o.plan);
  EXPECT_EQ(proj.items[0].input, 1u);  // qty is now scan position 1
  EXPECT_EQ(proj.items[1].input, 0u);
}

TEST(Optimizer, ReportListsEveryRule) {
  auto o = optimise("SELECT id FROM sales WHERE id > 1");
  ASSERT_EQ(o.report.entries.size(), 3u);
  for (const auto& e : o.report.entries) EXPECT_TRUE(e.applied) << e.rule;
  auto none = optimise("SELECT id FROM sales", OptimizerOptions::none());
  for (const auto& e : none.report.entries) EXPECT_FALSE(e.applied) << e.rule;
}
