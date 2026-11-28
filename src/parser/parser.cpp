#include "minicol/parser/parser.hpp"

#include "minicol/common/error.hpp"
#include "minicol/common/string_util.hpp"
#include "minicol/parser/lexer.hpp"

namespace minicol {

namespace {

class Parser {
 public:
  explicit Parser(std::string_view sql) : tokens_(tokenize(sql)) {}

  SelectStatement parse_statement() {
    SelectStatement stmt;
    if (accept_keyword("EXPLAIN")) {
      stmt.explain = true;
      stmt.analyze = accept_keyword("ANALYZE");
    }
    expect_keyword("SELECT");
    do {
      stmt.items.push_back(parse_select_item());
    } while (accept_symbol(","));

    expect_keyword("FROM");
    stmt.table = expect_identifier("a table name after FROM");

    if (accept_keyword("WHERE")) stmt.where = parse_or();

    if (accept_keyword("GROUP")) {
      expect_keyword("BY");
      do {
        stmt.group_by.push_back(expect_identifier("a column name in GROUP BY"));
      } while (accept_symbol(","));
    }

    if (accept_keyword("ORDER")) {
      expect_keyword("BY");
      OrderBy ob;
      ob.expr = parse_primary();
      if (ob.expr->kind != ExprKind::Column && ob.expr->kind != ExprKind::Aggregate) {
        fail_at(ob.expr->position, "ORDER BY supports a column or an aggregate");
      }
      if (accept_keyword("DESC"))
        ob.descending = true;
      else
        accept_keyword("ASC");
      if (peek().type == TokenType::Symbol && peek().text == ",") {
        fail_at(peek().pos, "ORDER BY supports a single column");
      }
      stmt.order_by = std::move(ob);
    }

    if (accept_keyword("LIMIT")) {
      const Token& t = peek();
      if (t.type != TokenType::Integer) fail_expected("a non-negative integer after LIMIT");
      stmt.limit = static_cast<uint64_t>(t.int_value);
      ++pos_;
    }

    accept_symbol(";");
    if (peek().type != TokenType::End) {
      fail_at(peek().pos, "unexpected " + describe(peek()) + " after the end of the statement");
    }
    return stmt;
  }

 private:
  const Token& peek() const { return tokens_[pos_]; }
  const Token& peek_next() const { return tokens_[std::min(pos_ + 1, tokens_.size() - 1)]; }

  static std::string describe(const Token& t) {
    switch (t.type) {
      case TokenType::End:
        return "end of input";
      case TokenType::String:
        return "string literal '" + t.text + "'";
      default:
        return "'" + t.text + "'";
    }
  }

  [[noreturn]] void fail_at(size_t pos, const std::string& msg) const {
    throw ParseError(msg + " (at position " + std::to_string(pos) + ")", pos);
  }
  [[noreturn]] void fail_expected(const std::string& what) const {
    fail_at(peek().pos, "expected " + what + " but found " + describe(peek()));
  }

  bool is_keyword(const char* kw) const {
    return peek().type == TokenType::Keyword && peek().text == kw;
  }
  bool accept_keyword(const char* kw) {
    if (!is_keyword(kw)) return false;
    ++pos_;
    return true;
  }
  void expect_keyword(const char* kw) {
    if (!accept_keyword(kw)) fail_expected(std::string("keyword ") + kw);
  }
  bool is_symbol(const char* s) const {
    return peek().type == TokenType::Symbol && peek().text == s;
  }
  bool accept_symbol(const char* s) {
    if (!is_symbol(s)) return false;
    ++pos_;
    return true;
  }
  void expect_symbol(const char* s) {
    if (!accept_symbol(s)) fail_expected(std::string("'") + s + "'");
  }
  std::string expect_identifier(const char* what) {
    if (peek().type != TokenType::Identifier) fail_expected(what);
    return tokens_[pos_++].text;
  }

  SelectItem parse_select_item() {
    SelectItem item;
    if (accept_symbol("*")) {
      item.is_star = true;
      return item;
    }
    item.expr = parse_primary();
    if (accept_keyword("AS")) {
      item.alias = expect_identifier("an alias after AS");
    } else if (peek().type == TokenType::Identifier) {
      item.alias = tokens_[pos_++].text;
    }
    return item;
  }

  ExprPtr parse_or() {
    ExprPtr left = parse_and();
    while (accept_keyword("OR")) left = Expr::make_or(std::move(left), parse_and());
    return left;
  }
  ExprPtr parse_and() {
    ExprPtr left = parse_not();
    while (accept_keyword("AND")) left = Expr::make_and(std::move(left), parse_not());
    return left;
  }
  ExprPtr parse_not() {
    if (accept_keyword("NOT")) return Expr::make_not(parse_not());
    return parse_predicate();
  }

  ExprPtr parse_predicate() {
    ExprPtr left = parse_primary();
    if (peek().type == TokenType::Symbol) {
      const std::string& s = peek().text;
      std::optional<CmpOp> op;
      if (s == "=")
        op = CmpOp::Eq;
      else if (s == "!=")
        op = CmpOp::Ne;
      else if (s == "<")
        op = CmpOp::Lt;
      else if (s == "<=")
        op = CmpOp::Le;
      else if (s == ">")
        op = CmpOp::Gt;
      else if (s == ">=")
        op = CmpOp::Ge;
      if (op) {
        ++pos_;
        return Expr::make_compare(*op, std::move(left), parse_primary());
      }
    }
    if (accept_keyword("IS")) {
      const bool negated = accept_keyword("NOT");
      expect_keyword("NULL");
      return Expr::make_is_null(std::move(left), negated);
    }
    return left;
  }

  ExprPtr parse_primary() {
    const Token& t = peek();
    const size_t pos = t.pos;
    switch (t.type) {
      case TokenType::Integer:
        ++pos_;
        return Expr::make_literal(Value{t.int_value}, pos);
      case TokenType::Float:
        ++pos_;
        return Expr::make_literal(Value{t.float_value}, pos);
      case TokenType::String:
        ++pos_;
        return Expr::make_literal(Value{t.text}, pos);
      case TokenType::Keyword:
        if (t.text == "TRUE") {
          ++pos_;
          return Expr::make_literal(Value{true}, pos);
        }
        if (t.text == "FALSE") {
          ++pos_;
          return Expr::make_literal(Value{false}, pos);
        }
        if (t.text == "NULL") {
          ++pos_;
          return Expr::make_literal(Value{}, pos);
        }
        break;
      case TokenType::Symbol:
        if (t.text == "-") {
          ++pos_;
          const Token& n = peek();
          if (n.type == TokenType::Integer) {
            ++pos_;
            return Expr::make_literal(Value{-n.int_value}, pos);
          }
          if (n.type == TokenType::Float) {
            ++pos_;
            return Expr::make_literal(Value{-n.float_value}, pos);
          }
          fail_expected("a number after '-'");
        }
        if (t.text == "(") {
          ++pos_;
          ExprPtr inner = parse_or();
          expect_symbol(")");
          return inner;
        }
        break;
      case TokenType::Identifier: {
        if (peek_next().type == TokenType::Symbol && peek_next().text == "(") {
          return parse_aggregate();
        }
        ++pos_;
        return Expr::make_column(t.text, pos);
      }
      default:
        break;
    }
    fail_expected("a column, literal or aggregate");
  }

  ExprPtr parse_aggregate() {
    const Token name = tokens_[pos_];
    const std::string upper = to_upper(name.text);
    AggFunc f;
    if (upper == "COUNT")
      f = AggFunc::Count;
    else if (upper == "SUM")
      f = AggFunc::Sum;
    else if (upper == "AVG")
      f = AggFunc::Avg;
    else if (upper == "MIN")
      f = AggFunc::Min;
    else if (upper == "MAX")
      f = AggFunc::Max;
    else
      fail_at(name.pos,
              "unknown function '" + name.text + "' (supported: COUNT, SUM, AVG, MIN, MAX)");
    pos_ += 2;  // name and '('
    ExprPtr arg;
    if (is_symbol("*")) {
      if (f != AggFunc::Count) fail_at(peek().pos, upper + "(*) is not valid; only COUNT(*) is");
      ++pos_;
      f = AggFunc::CountStar;
    } else {
      const Token& a = peek();
      if (a.type != TokenType::Identifier)
        fail_expected("a column name or '*' inside " + upper + "(...)");
      arg = Expr::make_column(a.text, a.pos);
      ++pos_;
    }
    expect_symbol(")");
    return Expr::make_aggregate(f, std::move(arg), name.pos);
  }

  std::vector<Token> tokens_;
  size_t pos_ = 0;
};

}  // namespace

SelectStatement parse_sql(std::string_view sql) {
  Parser p(sql);
  return p.parse_statement();
}

std::string format_parse_error(std::string_view sql, const std::string& message, size_t position) {
  if (position > sql.size()) position = sql.size();
  size_t line_start = sql.rfind('\n', position == 0 ? 0 : position - 1);
  line_start = (line_start == std::string_view::npos || position == 0) ? 0 : line_start + 1;
  size_t line_end = sql.find('\n', position);
  if (line_end == std::string_view::npos) line_end = sql.size();
  std::string out =
      message + "\n  " + std::string(sql.substr(line_start, line_end - line_start)) + "\n  ";
  out += std::string(position - line_start, ' ') + "^";
  return out;
}

}  // namespace minicol
