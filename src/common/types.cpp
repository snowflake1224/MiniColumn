#include "minicol/common/types.hpp"

#include <charconv>
#include <cmath>
#include <functional>

#include "minicol/common/error.hpp"
#include "minicol/common/string_util.hpp"

namespace minicol {

const char* to_string(DataType t) {
  switch (t) {
    case DataType::INT64:
      return "INT64";
    case DataType::FLOAT64:
      return "FLOAT64";
    case DataType::BOOLEAN:
      return "BOOLEAN";
    case DataType::STRING:
      return "STRING";
  }
  return "UNKNOWN";
}

std::optional<DataType> data_type_from_string(std::string_view s) {
  const std::string k = to_lower(trim(s));
  if (k == "int64" || k == "int" || k == "bigint" || k == "integer") return DataType::INT64;
  if (k == "float64" || k == "double" || k == "float" || k == "real") return DataType::FLOAT64;
  if (k == "bool" || k == "boolean") return DataType::BOOLEAN;
  if (k == "string" || k == "text" || k == "varchar") return DataType::STRING;
  return std::nullopt;
}

bool is_valid_type_tag(uint8_t tag) {
  return tag >= 1 && tag <= 4;
}
bool is_numeric(DataType t) {
  return t == DataType::INT64 || t == DataType::FLOAT64;
}

bool types_comparable(DataType a, DataType b) {
  if (is_numeric(a) && is_numeric(b)) return true;
  return a == b;
}

DataType value_type(const Value& v) {
  switch (v.index()) {
    case 1:
      return DataType::INT64;
    case 2:
      return DataType::FLOAT64;
    case 3:
      return DataType::BOOLEAN;
    case 4:
      return DataType::STRING;
    default:
      throw TypeError("NULL has no data type");
  }
}

std::string format_double(double d) {
  if (std::isnan(d)) return "nan";
  if (std::isinf(d)) return d > 0 ? "inf" : "-inf";
  char buf[64];
  auto res = std::to_chars(buf, buf + sizeof(buf), d);
  std::string s(buf, res.ptr);
  if (s.find_first_of(".eE") == std::string::npos) s += ".0";
  return s;
}

std::string value_to_string(const Value& v) {
  switch (v.index()) {
    case 0:
      return "NULL";
    case 1:
      return std::to_string(std::get<int64_t>(v));
    case 2:
      return format_double(std::get<double>(v));
    case 3:
      return std::get<bool>(v) ? "true" : "false";
    default:
      return std::get<std::string>(v);
  }
}

int compare_int_double(int64_t a, double b) {
  if (std::isnan(b)) return -1;
  constexpr double kTwo63 = 9223372036854775808.0;  // 2^63 is exactly representable
  if (b >= kTwo63) return -1;
  if (b < -kTwo63) return 1;
  double ipart;
  double frac = std::modf(b, &ipart);
  auto bi = static_cast<int64_t>(ipart);  // in range, exact
  if (a < bi) return -1;
  if (a > bi) return 1;
  if (frac > 0) return -1;
  if (frac < 0) return 1;
  return 0;
}

int compare_values(const Value& a, const Value& b) {
  auto three = [](auto x, auto y) { return x < y ? -1 : (x > y ? 1 : 0); };
  if (std::holds_alternative<int64_t>(a)) {
    if (std::holds_alternative<int64_t>(b))
      return three(std::get<int64_t>(a), std::get<int64_t>(b));
    if (std::holds_alternative<double>(b))
      return compare_int_double(std::get<int64_t>(a), std::get<double>(b));
  } else if (std::holds_alternative<double>(a)) {
    if (std::holds_alternative<double>(b)) return three(std::get<double>(a), std::get<double>(b));
    if (std::holds_alternative<int64_t>(b))
      return -compare_int_double(std::get<int64_t>(b), std::get<double>(a));
  } else if (std::holds_alternative<bool>(a) && std::holds_alternative<bool>(b)) {
    return three(static_cast<int>(std::get<bool>(a)), static_cast<int>(std::get<bool>(b)));
  } else if (std::holds_alternative<std::string>(a) && std::holds_alternative<std::string>(b)) {
    int c = std::get<std::string>(a).compare(std::get<std::string>(b));
    return c < 0 ? -1 : (c > 0 ? 1 : 0);
  }
  throw TypeError("compare_values: incomparable or NULL values");
}

size_t hash_value(const Value& v) {
  switch (v.index()) {
    case 0:
      return 0x9e3779b97f4a7c15ULL;
    case 1:
      return std::hash<int64_t>{}(std::get<int64_t>(v));
    case 2: {
      double d = std::get<double>(v);
      if (d == 0.0) d = 0.0;  // fold -0.0 into +0.0
      return std::hash<double>{}(d);
    }
    case 3:
      return std::get<bool>(v) ? 0x51ed270bULL : 0x1b873593ULL;
    default:
      return std::hash<std::string>{}(std::get<std::string>(v));
  }
}

bool values_identical(const Value& a, const Value& b) {
  if (a.index() != b.index()) return false;
  switch (a.index()) {
    case 0:
      return true;
    case 1:
      return std::get<int64_t>(a) == std::get<int64_t>(b);
    case 2:
      return std::get<double>(a) == std::get<double>(b);
    case 3:
      return std::get<bool>(a) == std::get<bool>(b);
    default:
      return std::get<std::string>(a) == std::get<std::string>(b);
  }
}

const char* cmp_op_symbol(CmpOp op) {
  switch (op) {
    case CmpOp::Eq:
      return "=";
    case CmpOp::Ne:
      return "!=";
    case CmpOp::Lt:
      return "<";
    case CmpOp::Le:
      return "<=";
    case CmpOp::Gt:
      return ">";
    case CmpOp::Ge:
      return ">=";
  }
  return "?";
}

CmpOp flip_cmp_op(CmpOp op) {
  switch (op) {
    case CmpOp::Lt:
      return CmpOp::Gt;
    case CmpOp::Le:
      return CmpOp::Ge;
    case CmpOp::Gt:
      return CmpOp::Lt;
    case CmpOp::Ge:
      return CmpOp::Le;
    default:
      return op;
  }
}

const char* agg_func_name(AggFunc f) {
  switch (f) {
    case AggFunc::Count:
    case AggFunc::CountStar:
      return "COUNT";
    case AggFunc::Sum:
      return "SUM";
    case AggFunc::Avg:
      return "AVG";
    case AggFunc::Min:
      return "MIN";
    case AggFunc::Max:
      return "MAX";
  }
  return "?";
}

}  // namespace minicol
