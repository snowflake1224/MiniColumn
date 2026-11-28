#include "minicol/common/schema.hpp"

#include "minicol/common/error.hpp"
#include "minicol/common/string_util.hpp"

namespace minicol {

Schema::Schema(std::vector<ColumnDef> columns) : columns_(std::move(columns)) {
  for (size_t i = 0; i < columns_.size(); ++i) {
    if (columns_[i].name.empty()) throw MinicolError("schema column names must not be empty");
    auto [it, inserted] = index_.emplace(to_lower(columns_[i].name), i);
    if (!inserted) {
      throw MinicolError("duplicate column name in schema: '" + columns_[i].name + "'");
    }
  }
}

std::vector<DataType> Schema::types() const {
  std::vector<DataType> out;
  out.reserve(columns_.size());
  for (const auto& c : columns_) out.push_back(c.type);
  return out;
}

std::vector<std::string> Schema::names() const {
  std::vector<std::string> out;
  out.reserve(columns_.size());
  for (const auto& c : columns_) out.push_back(c.name);
  return out;
}

std::optional<size_t> Schema::find(std::string_view name) const {
  auto it = index_.find(to_lower(name));
  if (it == index_.end()) return std::nullopt;
  return it->second;
}

Schema Schema::parse(std::string_view spec) {
  std::vector<ColumnDef> cols;
  for (const auto& part : split(spec, ',')) {
    const std::string_view item = trim(part);
    const size_t colon = item.rfind(':');
    if (colon == std::string_view::npos) {
      throw MinicolError("bad schema entry '" + std::string(item) + "' (expected name:type)");
    }
    const std::string name(trim(item.substr(0, colon)));
    auto type = data_type_from_string(item.substr(colon + 1));
    if (!type) {
      throw MinicolError("unknown type '" + std::string(item.substr(colon + 1)) +
                         "' in schema entry '" + std::string(item) + "'");
    }
    cols.push_back(ColumnDef{name, *type});
  }
  return Schema(std::move(cols));
}

std::string Schema::to_string() const {
  std::string out;
  for (size_t i = 0; i < columns_.size(); ++i) {
    if (i) out += ", ";
    out += columns_[i].name + ":" + minicol::to_string(columns_[i].type);
  }
  return out;
}

}  // namespace minicol
