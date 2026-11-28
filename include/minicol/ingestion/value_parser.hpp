#pragma once

#include <cstdint>
#include <string_view>

namespace minicol {

// Strict scalar parsers used by CSV schema inference and loading. Surrounding whitespace is
// ignored; anything else that is not a complete, in-range literal makes the parser return false.

// Optional sign + decimal digits that fit in int64.
bool parse_int64(std::string_view text, int64_t& out);
// Decimal or scientific notation. "nan", "inf" and out-of-range magnitudes are rejected.
bool parse_float64(std::string_view text, double& out);
// "true" / "false", case-insensitive.
bool parse_bool(std::string_view text, bool& out);

}  // namespace minicol
