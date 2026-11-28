#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "minicol/common/types.hpp"

namespace minicol {

struct ColumnDef {
  std::string name;
  DataType type = DataType::INT64;
  bool operator==(const ColumnDef& o) const { return name == o.name && type == o.type; }
};

// An ordered list of uniquely-named, typed columns. Name lookup is
// case-insensitive (like SQL identifiers).
class Schema {
 public:
  Schema() = default;
  explicit Schema(std::vector<ColumnDef> columns);

  size_t size() const noexcept { return columns_.size(); }
  bool empty() const noexcept { return columns_.empty(); }
  const ColumnDef& column(size_t i) const { return columns_.at(i); }
  const std::vector<ColumnDef>& columns() const noexcept { return columns_; }
  std::vector<DataType> types() const;
  std::vector<std::string> names() const;

  std::optional<size_t> find(std::string_view name) const;

  // Parses "id:int64,name:string". Throws MinicolError on malformed input.
  static Schema parse(std::string_view spec);
  std::string to_string() const;

  bool operator==(const Schema& o) const { return columns_ == o.columns_; }

 private:
  std::vector<ColumnDef> columns_;
  std::unordered_map<std::string, size_t> index_;  // lower-cased name -> position
};

}  // namespace minicol
