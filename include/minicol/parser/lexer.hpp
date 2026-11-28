#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace minicol {

enum class TokenType : uint8_t {
  Identifier,  // plain or "double quoted"
  Keyword,     // text is upper-cased
  Integer,
  Float,
  String,  // 'single quoted', '' escapes a quote; text holds the unescaped contents
  Symbol,  // ( ) , * ; - = != < <= > >=   ("<>" is normalised to "!=")
  End,
};

struct Token {
  TokenType type = TokenType::End;
  std::string text;
  size_t pos = 0;  // 0-based offset of the first character
  int64_t int_value = 0;
  double float_value = 0.0;
};

/// Splits SQL text into tokens (always ends with an End token). Keywords are case-insensitive.
/// Throws ParseError on an unterminated string, a stray character or an out-of-range integer.
std::vector<Token> tokenize(std::string_view sql);

bool is_keyword(std::string_view upper_text);

}  // namespace minicol
