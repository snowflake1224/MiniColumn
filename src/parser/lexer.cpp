#include "minicol/parser/lexer.hpp"

#include <cctype>
#include <charconv>
#include <unordered_set>

#include "minicol/common/error.hpp"
#include "minicol/common/string_util.hpp"

namespace minicol {

bool is_keyword(std::string_view u) {
  static const std::unordered_set<std::string_view> kKeywords = {
      "SELECT", "FROM", "WHERE", "GROUP", "BY",   "ORDER", "ASC", "DESC",    "LIMIT",  "AND",
      "OR",     "NOT",  "IS",    "NULL",  "TRUE", "FALSE", "AS",  "EXPLAIN", "ANALYZE"};
  return kKeywords.count(u) != 0;
}

namespace {
bool is_ident_start(char c) {
  return std::isalpha(static_cast<unsigned char>(c)) || c == '_';
}
bool is_ident_char(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}
bool is_digit(char c) {
  return c >= '0' && c <= '9';
}
}  // namespace

std::vector<Token> tokenize(std::string_view sql) {
  std::vector<Token> out;
  size_t i = 0;
  const size_t n = sql.size();
  while (i < n) {
    const char c = sql[i];
    if (std::isspace(static_cast<unsigned char>(c))) {
      ++i;
      continue;
    }
    Token t;
    t.pos = i;
    if (is_ident_start(c)) {
      size_t j = i;
      while (j < n && is_ident_char(sql[j])) ++j;
      std::string word(sql.substr(i, j - i));
      std::string upper = to_upper(word);
      if (is_keyword(upper)) {
        t.type = TokenType::Keyword;
        t.text = std::move(upper);
      } else {
        t.type = TokenType::Identifier;
        t.text = std::move(word);
      }
      i = j;
    } else if (c == '"') {
      size_t j = i + 1;
      std::string text;
      for (;; ++j) {
        if (j >= n) throw ParseError("unterminated quoted identifier", i);
        if (sql[j] == '"') {
          if (j + 1 < n && sql[j + 1] == '"') {
            text += '"';
            ++j;
            continue;
          }
          break;
        }
        text += sql[j];
      }
      if (text.empty()) throw ParseError("empty quoted identifier", i);
      t.type = TokenType::Identifier;
      t.text = std::move(text);
      i = j + 1;
    } else if (c == '\'') {
      size_t j = i + 1;
      std::string text;
      for (;; ++j) {
        if (j >= n) throw ParseError("unterminated string literal", i);
        if (sql[j] == '\'') {
          if (j + 1 < n && sql[j + 1] == '\'') {
            text += '\'';
            ++j;
            continue;
          }
          break;
        }
        text += sql[j];
      }
      t.type = TokenType::String;
      t.text = std::move(text);
      i = j + 1;
    } else if (is_digit(c) || (c == '.' && i + 1 < n && is_digit(sql[i + 1]))) {
      size_t j = i;
      bool is_float = false;
      while (j < n && is_digit(sql[j])) ++j;
      if (j < n && sql[j] == '.') {
        is_float = true;
        ++j;
        while (j < n && is_digit(sql[j])) ++j;
      }
      if (j < n && (sql[j] == 'e' || sql[j] == 'E')) {
        size_t k = j + 1;
        if (k < n && (sql[k] == '+' || sql[k] == '-')) ++k;
        if (k < n && is_digit(sql[k])) {
          is_float = true;
          while (k < n && is_digit(sql[k])) ++k;
          j = k;
        }
      }
      if (j < n && is_ident_start(sql[j])) {
        throw ParseError("invalid numeric literal '" + std::string(sql.substr(i, j + 1 - i)) + "'",
                         i);
      }
      t.text = std::string(sql.substr(i, j - i));
      const char* b = t.text.data();
      const char* e = b + t.text.size();
      if (is_float) {
        auto r = std::from_chars(b, e, t.float_value);
        if (r.ec != std::errc() || r.ptr != e) {
          throw ParseError("invalid or out-of-range number '" + t.text + "'", i);
        }
        t.type = TokenType::Float;
      } else {
        auto r = std::from_chars(b, e, t.int_value);
        if (r.ec != std::errc() || r.ptr != e) {
          throw ParseError("integer literal '" + t.text + "' is out of range", i);
        }
        t.type = TokenType::Integer;
      }
      i = j;
    } else {
      t.type = TokenType::Symbol;
      auto two = [&](char second) { return i + 1 < n && sql[i + 1] == second; };
      switch (c) {
        case '(':
        case ')':
        case ',':
        case '*':
        case ';':
        case '-':
        case '=':
          t.text = std::string(1, c);
          ++i;
          break;
        case '!':
          if (!two('=')) throw ParseError("unexpected character '!' (did you mean '!='?)", i);
          t.text = "!=";
          i += 2;
          break;
        case '<':
          if (two('=')) {
            t.text = "<=";
            i += 2;
          } else if (two('>')) {
            t.text = "!=";
            i += 2;
          } else {
            t.text = "<";
            ++i;
          }
          break;
        case '>':
          if (two('=')) {
            t.text = ">=";
            i += 2;
          } else {
            t.text = ">";
            ++i;
          }
          break;
        default:
          throw ParseError(std::string("unexpected character '") + c + "'", i);
      }
    }
    out.push_back(std::move(t));
  }
  Token end;
  end.type = TokenType::End;
  end.pos = n;
  out.push_back(std::move(end));
  return out;
}

}  // namespace minicol
