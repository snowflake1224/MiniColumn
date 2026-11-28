#pragma once
// Core type system: DataType, Value (a nullable scalar), Row, comparison helpers.
// Schema lives in schema.hpp.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace minicol {

// The numeric values are the on-disk type tags of the MCOL format. Do not renumber.
enum class DataType : uint8_t { INT64 = 1, FLOAT64 = 2, BOOLEAN = 3, STRING = 4 };

const char* to_string(DataType t);  // "INT64", "FLOAT64", "BOOLEAN", "STRING"
/// Accepts int64/int/bigint, float64/double/float/real, bool/boolean, string/text/varchar
/// (case-insensitive, surrounding whitespace ignored).
std::optional<DataType> data_type_from_string(std::string_view s);
bool is_valid_type_tag(uint8_t tag);
bool is_numeric(DataType t);
/// Numeric types compare with each other; BOOLEAN and STRING only with themselves.
bool types_comparable(DataType a, DataType b);

/// A single nullable scalar. std::monostate means SQL NULL.
using Value = std::variant<std::monostate, int64_t, double, bool, std::string>;
using Row = std::vector<Value>;

inline bool is_null(const Value& v) {
  return std::holds_alternative<std::monostate>(v);
}
/// Type of a non-NULL value. Throws TypeError for NULL (NULL has no type).
DataType value_type(const Value& v);
std::string format_double(double d);  // shortest round-trip form, always has '.', 'e' or "inf"
std::string value_to_string(const Value& v);  // NULL -> "NULL", true -> "true"

/// Exact comparison of an int64 with a double (no precision loss above 2^53).
/// Returns -1, 0, 1. NaN compares greater than every number.
int compare_int_double(int64_t a, double b);
/// Three-way comparison of two non-NULL, comparable values (numeric types compare exactly
/// with each other). Throws TypeError otherwise.
int compare_values(const Value& a, const Value& b);

/// Hash / equality for use as hash-table keys (group keys). NULL == NULL here (SQL GROUP BY
/// puts all NULLs into one group), and -0.0 hashes/compares equal to 0.0.
size_t hash_value(const Value& v);
bool values_identical(const Value& a, const Value& b);

enum class CmpOp : uint8_t { Eq, Ne, Lt, Le, Gt, Ge };
const char* cmp_op_symbol(CmpOp op);
CmpOp flip_cmp_op(CmpOp op);  // a < b  <=>  b > a

enum class AggFunc : uint8_t { Count, CountStar, Sum, Avg, Min, Max };
const char* agg_func_name(AggFunc f);

}  // namespace minicol
