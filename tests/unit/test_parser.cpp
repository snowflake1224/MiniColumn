#include <gtest/gtest.h>

#include "minicol/common/error.hpp"
#include "minicol/parser/lexer.hpp"
#include "minicol/parser/parser.hpp"

using namespace minicol;

TEST(Lexer, KeywordsAreCaseInsensitiveIdentifiersKeepCase) {
  auto t = tokenize("select Region FROM sales");
  ASSERT_EQ(t.size(), 5u);
  EXPECT_EQ(t[0].type, TokenType::Keyword);
  EXPECT_EQ(t[0].text, "SELECT");
  EXPECT_EQ(t[1].type, TokenType::Identifier);
  EXPECT_EQ(t[1].text, "Region");
  EXPECT_EQ(t[4].type, TokenType::End);
}

TEST(Lexer, NumbersStringsAndOperators) {
  auto t = tokenize("12 3.5 1e3 'it''s' <> <= >= != .5");
  EXPECT_EQ(t[0].type, TokenType::Integer);
  EXPECT_EQ(t[0].int_value, 12);
  EXPECT_EQ(t[1].type, TokenType::Float);
  EXPECT_DOUBLE_EQ(t[2].float_value, 1000.0);
  EXPECT_EQ(t[3].type, TokenType::String);
  EXPECT_EQ(t[3].text, "it's");
  EXPECT_EQ(t[4].text, "!=");
  EXPECT_EQ(t[5].text, "<=");
  EXPECT_EQ(t[6].text, ">=");
  EXPECT_EQ(t[7].text, "!=");
  EXPECT_DOUBLE_EQ(t[8].float_value, 0.5);
}

TEST(Lexer, QuotedIdentifier) {
  auto t = tokenize("\"my col\"");
  EXPECT_EQ(t[0].type, TokenType::Identifier);
  EXPECT_EQ(t[0].text, "my col");
}

TEST(Lexer, Errors) {
  EXPECT_THROW(tokenize("'abc"), ParseError);
  EXPECT_THROW(tokenize("a # b"), ParseError);
  EXPECT_THROW(tokenize("99999999999999999999"), ParseError);
  EXPECT_THROW(tokenize("12abc"), ParseError);
  EXPECT_THROW(tokenize("a ! b"), ParseError);
}

TEST(Parser, FullStatement) {
  auto s = parse_sql(
      "SELECT region, SUM(amount) AS total, COUNT(*) orders FROM sales WHERE amount > 100 "
      "GROUP BY region ORDER BY total DESC LIMIT 10;");
  EXPECT_FALSE(s.explain);
  ASSERT_EQ(s.items.size(), 3u);
  EXPECT_EQ(s.items[0].expr->kind, ExprKind::Column);
  EXPECT_EQ(s.items[1].alias, "total");
  EXPECT_EQ(s.items[1].expr->agg, AggFunc::Sum);
  EXPECT_EQ(s.items[2].alias, "orders");
  EXPECT_EQ(s.items[2].expr->agg, AggFunc::CountStar);
  EXPECT_EQ(s.table, "sales");
  ASSERT_TRUE(s.where);
  EXPECT_EQ(s.where->to_string(), "amount > 100");
  ASSERT_EQ(s.group_by.size(), 1u);
  ASSERT_TRUE(s.order_by);
  EXPECT_TRUE(s.order_by->descending);
  EXPECT_EQ(*s.limit, 10u);
}

TEST(Parser, ExplainPrefixes) {
  auto a = parse_sql("EXPLAIN SELECT a FROM t");
  EXPECT_TRUE(a.explain);
  EXPECT_FALSE(a.analyze);
  auto b = parse_sql("explain analyze select a from t");
  EXPECT_TRUE(b.explain);
  EXPECT_TRUE(b.analyze);
}

TEST(Parser, PrecedenceAndOverOr) {
  auto s = parse_sql("SELECT a FROM t WHERE a = 1 OR b = 2 AND c = 3");
  ASSERT_EQ(s.where->kind, ExprKind::Or);
  EXPECT_EQ(s.where->children[1]->kind, ExprKind::And);
  EXPECT_EQ(s.where->to_string(), "a = 1 OR (b = 2 AND c = 3)");
}

TEST(Parser, ParenthesesOverridePrecedence) {
  auto s = parse_sql("SELECT a FROM t WHERE (a = 1 OR b = 2) AND c = 3");
  ASSERT_EQ(s.where->kind, ExprKind::And);
  EXPECT_EQ(s.where->children[0]->kind, ExprKind::Or);
  EXPECT_EQ(s.where->to_string(), "(a = 1 OR b = 2) AND c = 3");
}

TEST(Parser, ToStringRoundTrips) {
  const char* conds[] = {
      "a > 1 AND (b < 2 OR c IS NULL)", "NOT (a = 1)", "x IS NOT NULL", "s = 'it''s'", "a >= -5",
      "flag = true OR flag = false"};
  for (const char* c : conds) {
    auto s1 = parse_sql(std::string("SELECT a FROM t WHERE ") + c);
    auto s2 = parse_sql("SELECT a FROM t WHERE " + s1.where->to_string());
    EXPECT_TRUE(s1.where->equals(*s2.where)) << c;
  }
}

TEST(Parser, Literals) {
  auto s =
      parse_sql("SELECT a FROM t WHERE a = -3 AND b = 2.5 AND c = 'x' AND d = TRUE AND e = NULL");
  EXPECT_EQ(s.where->to_string(), "a = -3 AND b = 2.5 AND c = 'x' AND d = true AND e = NULL");
}

TEST(Parser, IsNullForms) {
  auto s = parse_sql("SELECT COUNT(*) FROM t WHERE a IS NULL AND b IS NOT NULL");
  EXPECT_EQ(s.where->children[0]->kind, ExprKind::IsNull);
  EXPECT_FALSE(s.where->children[0]->negated);
  EXPECT_TRUE(s.where->children[1]->negated);
}

TEST(Parser, StarAndMultipleGroupColumns) {
  auto s = parse_sql("SELECT * FROM t");
  EXPECT_TRUE(s.items[0].is_star);
  auto g = parse_sql("SELECT a, b, COUNT(*) FROM t GROUP BY a, b");
  EXPECT_EQ(g.group_by.size(), 2u);
}

TEST(Parser, NotEqualsBothSpellings) {
  EXPECT_EQ(parse_sql("SELECT a FROM t WHERE a <> 1").where->cmp, CmpOp::Ne);
  EXPECT_EQ(parse_sql("SELECT a FROM t WHERE a != 1").where->cmp, CmpOp::Ne);
}

TEST(Parser, ErrorsCarryPosition) {
  try {
    parse_sql("SELECT a FROM");
    FAIL();
  } catch (const ParseError& e) {
    EXPECT_EQ(e.position(), 13u);
    EXPECT_NE(std::string(e.what()).find("table name"), std::string::npos);
  }
}

TEST(Parser, RejectsInvalidStatements) {
  const char* bad[] = {
      "",
      "SELECT",
      "SELECT a",
      "SELECT a FROM",
      "SELECT a FROM t WHERE",
      "SELECT a FROM t WHERE a >",
      "SELECT a FROM t GROUP a",
      "SELECT a FROM t ORDER BY a, b",
      "SELECT a FROM t LIMIT x",
      "SELECT a FROM t LIMIT -1",
      "SELECT a FROM t extra",
      "SELECT SUM(*) FROM t",
      "SELECT MEDIAN(a) FROM t",
      "SELECT COUNT(DISTINCT a) FROM t",
      "SELECT a FROM t WHERE (a = 1",
      "SELECT a FROM t JOIN u",
      "SELECT a FROM t WHERE a IS 5",
      "SELECT FROM t",
  };
  for (const char* q : bad) EXPECT_THROW(parse_sql(q), ParseError) << q;
}

TEST(Parser, FormatParseErrorShowsCaret) {
  const std::string sql = "SELECT a FROM t WHERE";
  const std::string msg = format_parse_error(sql, "boom", 21);
  EXPECT_NE(msg.find(sql), std::string::npos);
  EXPECT_NE(msg.find('^'), std::string::npos);
}

TEST(Ast, CloneIsDeepAndEqual) {
  auto s = parse_sql("SELECT a FROM t WHERE a > 1 AND (b = 'x' OR c IS NULL)");
  auto copy = s.where->clone();
  EXPECT_TRUE(copy->equals(*s.where));
  copy->children[0]->children[1]->literal = Value{int64_t{9}};
  EXPECT_FALSE(copy->equals(*s.where));
}
