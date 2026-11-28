#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "minicol/common/schema.hpp"
#include "minicol/storage/mcol_format.hpp"

namespace minicol {

struct CsvOptions {
  char delimiter = ',';
  bool has_header = true;
  // Unquoted fields equal to one of these tokens are NULL.
  std::vector<std::string> null_tokens = {"", "NULL", "null"};
  // When set, types are not inferred. Only the column count must match the file.
  std::optional<Schema> schema;
  size_t row_group_size = kDefaultRowGroupSize;
};

struct ImportSummary {
  Schema schema;
  uint64_t rows = 0;
  size_t row_groups = 0;
  uint64_t file_bytes = 0;
  double seconds = 0.0;
  bool schema_was_inferred = true;
};

// Pass 1: streams the whole file and infers one type per column: BOOLEAN if every non-null
// value is true/false, else INT64 if all parse as integers, else FLOAT64 if all parse as
// numbers, else STRING (also used for all-NULL columns).
Schema infer_csv_schema(const std::filesystem::path& csv_path, const CsvOptions& options);

// Pass 2: streams the file again, converts each record and writes one row group per
// `row_group_size` rows. Memory stays bounded by one row group. Throws CsvError (with line
// and column) on malformed rows; on any error no output file is left behind.
ImportSummary import_csv(const std::filesystem::path& csv_path,
                         const std::filesystem::path& mcol_path, const CsvOptions& options);

}  // namespace minicol
