#pragma once

#include <string>
#include <vector>

#include "minicol/common/data_chunk.hpp"
#include "minicol/profiling/profile.hpp"

namespace minicol {

struct QueryResult {
  std::vector<std::string> column_names;
  std::vector<DataType> column_types;
  std::vector<DataChunk> chunks;
  QueryProfile profile;

  size_t row_count() const;
  /// All rows as boxed values (tests, printing). Not for large results.
  std::vector<Row> rows() const;

  /// Aligned text table; doubles are shown with 4 decimals.
  std::string to_table() const;
  /// RFC-4180 CSV with a header row. NULL is an empty unquoted field; doubles round-trip exactly.
  std::string to_csv() const;
  /// {"columns":[...],"rows":[[...],...]} with exact doubles and JSON null.
  std::string to_json() const;
};

}  // namespace minicol
