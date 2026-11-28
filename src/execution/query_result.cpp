#include "minicol/execution/query_result.hpp"

#include <algorithm>
#include <cstdio>

namespace minicol {

size_t QueryResult::row_count() const {
  size_t n = 0;
  for (const auto& c : chunks) n += c.size();
  return n;
}

std::vector<Row> QueryResult::rows() const {
  std::vector<Row> out;
  out.reserve(row_count());
  for (const auto& c : chunks) {
    for (size_t i = 0; i < c.size(); ++i) out.push_back(c.row(i));
  }
  return out;
}

namespace {

std::string display(const Value& v) {
  if (const auto* d = std::get_if<double>(&v)) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.4f", *d);
    return buf;
  }
  return value_to_string(v);
}

std::string csv_field(const Value& v) {
  if (is_null(v)) return "";
  std::string s = value_to_string(v);
  if (std::holds_alternative<std::string>(v) &&
      (s.empty() || s.find_first_of(",\"\n\r") != std::string::npos)) {
    std::string q = "\"";
    for (char c : s) {
      if (c == '"') q += '"';
      q += c;
    }
    return q + "\"";
  }
  return s;
}

std::string json_string(const std::string& s) {
  std::string out = "\"";
  for (char raw : s) {
    const auto c = static_cast<unsigned char>(raw);
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out += static_cast<char>(c);
        }
    }
  }
  return out + "\"";
}

std::string json_value(const Value& v) {
  if (is_null(v)) return "null";
  if (std::holds_alternative<std::string>(v)) return json_string(std::get<std::string>(v));
  return value_to_string(v);
}

}  // namespace

std::string QueryResult::to_table() const {
  const auto data = rows();
  std::vector<size_t> width(column_names.size());
  std::vector<bool> right(column_names.size());
  for (size_t c = 0; c < column_names.size(); ++c) {
    width[c] = column_names[c].size();
    right[c] = column_types[c] == DataType::INT64 || column_types[c] == DataType::FLOAT64;
  }
  std::vector<std::vector<std::string>> cells;
  for (const auto& r : data) {
    std::vector<std::string> line;
    for (size_t c = 0; c < r.size(); ++c) {
      line.push_back(display(r[c]));
      width[c] = std::max(width[c], line.back().size());
    }
    cells.push_back(std::move(line));
  }
  auto pad = [&](const std::string& s, size_t c, bool align_right) {
    const std::string fill(width[c] - s.size(), ' ');
    return align_right ? fill + s : s + fill;
  };
  std::string out;
  for (size_t c = 0; c < column_names.size(); ++c)
    out += (c ? " | " : "") + pad(column_names[c], c, false);
  out += "\n";
  for (size_t c = 0; c < column_names.size(); ++c)
    out += (c ? "-+-" : "") + std::string(width[c], '-');
  out += "\n";
  for (const auto& line : cells) {
    for (size_t c = 0; c < line.size(); ++c) out += (c ? " | " : "") + pad(line[c], c, right[c]);
    out += "\n";
  }
  out += "(" + std::to_string(data.size()) + (data.size() == 1 ? " row)\n" : " rows)\n");
  return out;
}

std::string QueryResult::to_csv() const {
  std::string out;
  for (size_t c = 0; c < column_names.size(); ++c)
    out += (c ? "," : "") + csv_field(Value{column_names[c]});
  out += "\n";
  for (const auto& ch : chunks) {
    for (size_t i = 0; i < ch.size(); ++i) {
      for (size_t c = 0; c < ch.column_count(); ++c)
        out += (c ? "," : "") + csv_field(ch.column(c).get(i));
      out += "\n";
    }
  }
  return out;
}

std::string QueryResult::to_json() const {
  std::string out = "{\"columns\":[";
  for (size_t c = 0; c < column_names.size(); ++c) {
    out += (c ? "," : "") + json_string(column_names[c]);
  }
  out += "],\"rows\":[";
  bool first = true;
  for (const auto& ch : chunks) {
    for (size_t i = 0; i < ch.size(); ++i) {
      out += first ? "[" : ",[";
      first = false;
      for (size_t c = 0; c < ch.column_count(); ++c)
        out += (c ? "," : "") + json_value(ch.column(c).get(i));
      out += "]";
    }
  }
  return out + "]}\n";
}

}  // namespace minicol
