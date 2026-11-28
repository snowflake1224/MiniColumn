#include "minicol/ingestion/value_parser.hpp"

#include <charconv>
#include <cmath>

#include "minicol/common/string_util.hpp"

namespace minicol {

bool parse_int64(std::string_view text, int64_t& out) {
  text = trim(text);
  if (text.empty()) return false;
  bool negative = false;
  size_t i = 0;
  if (text[0] == '+' || text[0] == '-') {
    negative = text[0] == '-';
    i = 1;
  }
  if (i >= text.size()) return false;
  for (size_t k = i; k < text.size(); ++k) {
    if (text[k] < '0' || text[k] > '9') return false;
  }
  // from_chars handles the sign '-' itself but not '+', so re-assemble the digits explicitly.
  int64_t value = 0;
  const char* first = text.data() + (negative ? 0 : i);
  const char* last = text.data() + text.size();
  auto res = std::from_chars(first, last, value);
  if (res.ec != std::errc() || res.ptr != last) return false;
  out = value;
  return true;
}

bool parse_float64(std::string_view text, double& out) {
  text = trim(text);
  if (text.empty()) return false;
  size_t i = 0;
  if (text[0] == '+' || text[0] == '-') i = 1;
  if (i >= text.size()) return false;
  // Must start like a number: rejects "nan", "inf", "infinity", hex floats.
  if (!((text[i] >= '0' && text[i] <= '9') || text[i] == '.')) return false;
  for (size_t k = i; k < text.size(); ++k) {
    const char c = text[k];
    const bool ok =
        (c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-';
    if (!ok) return false;
  }
  const char* first = text.data() + (text[0] == '+' ? 1 : 0);
  const char* last = text.data() + text.size();
  double value = 0;
  auto res = std::from_chars(first, last, value);
  if (res.ec != std::errc() || res.ptr != last) return false;
  if (!std::isfinite(value)) return false;
  out = value;
  return true;
}

bool parse_bool(std::string_view text, bool& out) {
  text = trim(text);
  if (iequals(text, "true")) {
    out = true;
    return true;
  }
  if (iequals(text, "false")) {
    out = false;
    return true;
  }
  return false;
}

}  // namespace minicol
