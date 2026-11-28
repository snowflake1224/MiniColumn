#include "minicol/ingestion/csv_importer.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <memory>

#include "minicol/common/data_chunk.hpp"
#include "minicol/common/error.hpp"
#include "minicol/common/string_util.hpp"
#include "minicol/ingestion/csv_reader.hpp"
#include "minicol/ingestion/value_parser.hpp"
#include "minicol/storage/mcol_writer.hpp"

namespace minicol {

namespace {

bool is_null_field(const CsvField& f, const CsvOptions& opt) {
  if (f.quoted) return false;
  return std::find(opt.null_tokens.begin(), opt.null_tokens.end(), f.text) != opt.null_tokens.end();
}

struct OpenCsv {
  std::ifstream stream;
  std::vector<std::string> header;  // column names (from the header row or synthesised)
  std::vector<CsvField> first_record;
  bool has_first_record = false;
};

// Opens the file, reads the header (or the first record when there is none) and returns the
// parser positioned at the first data record.
std::unique_ptr<CsvParser> open_csv(const std::filesystem::path& path, const CsvOptions& opt,
                                    OpenCsv& state) {
  state.stream.open(path, std::ios::binary);
  if (!state.stream) throw IoError("cannot open CSV file '" + path.string() + "'");
  auto parser = std::make_unique<CsvParser>(state.stream, opt.delimiter);
  std::vector<CsvField> first;
  if (!parser->read_record(first)) throw CsvError("CSV file '" + path.string() + "' is empty");
  if (opt.has_header) {
    for (const auto& f : first) state.header.emplace_back(trim(f.text));
  } else {
    for (size_t i = 0; i < first.size(); ++i)
      state.header.push_back("column" + std::to_string(i + 1));
    state.first_record = std::move(first);
    state.has_first_record = true;
  }
  return parser;
}

void check_field_count(size_t line, size_t found, size_t expected) {
  if (found != expected) {
    throw CsvError("line " + std::to_string(line) + ": expected " + std::to_string(expected) +
                   " fields but found " + std::to_string(found));
  }
}

struct TypeCandidates {
  bool seen_value = false;
  bool is_bool = true;
  bool is_int = true;
  bool is_float = true;

  void observe(const std::string& text) {
    seen_value = true;
    if (is_bool) {
      bool b;
      is_bool = parse_bool(text, b);
    }
    if (is_int) {
      int64_t i;
      is_int = parse_int64(text, i);
    }
    if (is_float) {
      double d;
      is_float = parse_float64(text, d);
    }
  }
  DataType resolve() const {
    if (!seen_value) return DataType::STRING;
    if (is_bool) return DataType::BOOLEAN;
    if (is_int) return DataType::INT64;
    if (is_float) return DataType::FLOAT64;
    return DataType::STRING;
  }
};

Schema build_schema_from_header(const std::vector<std::string>& names,
                                const std::vector<DataType>& types) {
  std::vector<ColumnDef> cols;
  for (size_t i = 0; i < names.size(); ++i) {
    if (names[i].empty()) {
      throw CsvError("header column " + std::to_string(i + 1) + " has an empty name");
    }
    cols.push_back(ColumnDef{names[i], types[i]});
  }
  try {
    return Schema(std::move(cols));
  } catch (const MinicolError& e) {
    throw CsvError(std::string("invalid CSV header: ") + e.what());
  }
}

void append_field(ColumnVector& col, const CsvField& field, const ColumnDef& def,
                  const CsvOptions& opt, size_t line) {
  if (is_null_field(field, opt)) {
    col.append_null();
    return;
  }
  auto fail = [&]() {
    throw CsvError("line " + std::to_string(line) + ", column '" + def.name + "': cannot parse '" +
                   field.text.substr(0, 40) + "' as " + to_string(def.type));
  };
  switch (def.type) {
    case DataType::INT64: {
      int64_t v;
      if (!parse_int64(field.text, v)) fail();
      col.append_int64(v);
      break;
    }
    case DataType::FLOAT64: {
      double v;
      if (!parse_float64(field.text, v)) fail();
      col.append_float64(v);
      break;
    }
    case DataType::BOOLEAN: {
      bool v;
      if (!parse_bool(field.text, v)) fail();
      col.append_bool(v);
      break;
    }
    case DataType::STRING:
      col.append_string(field.text);
      break;
  }
}

}  // namespace

Schema infer_csv_schema(const std::filesystem::path& csv_path, const CsvOptions& options) {
  OpenCsv state;
  auto parser = open_csv(csv_path, options, state);
  const size_t ncols = state.header.size();
  if (options.schema) {
    if (options.schema->size() != ncols) {
      throw CsvError("explicit schema has " + std::to_string(options.schema->size()) +
                     " columns but the CSV has " + std::to_string(ncols));
    }
    return *options.schema;
  }
  std::vector<TypeCandidates> cand(ncols);
  auto observe_record = [&](const std::vector<CsvField>& rec, size_t line) {
    check_field_count(line, rec.size(), ncols);
    for (size_t c = 0; c < ncols; ++c) {
      if (!is_null_field(rec[c], options)) cand[c].observe(rec[c].text);
    }
  };
  if (state.has_first_record) observe_record(state.first_record, 1);
  std::vector<CsvField> rec;
  while (parser->read_record(rec)) observe_record(rec, parser->record_line());

  std::vector<DataType> types;
  for (const auto& c : cand) types.push_back(c.resolve());
  return build_schema_from_header(state.header, types);
}

ImportSummary import_csv(const std::filesystem::path& csv_path,
                         const std::filesystem::path& mcol_path, const CsvOptions& options) {
  if (options.row_group_size == 0) throw MinicolError("row group size must be positive");
  const auto start = std::chrono::steady_clock::now();

  ImportSummary summary;
  summary.schema_was_inferred = !options.schema.has_value();
  summary.schema = infer_csv_schema(csv_path, options);  // pass 1
  const Schema& schema = summary.schema;

  OpenCsv state;  // pass 2
  auto parser = open_csv(csv_path, options, state);
  const size_t ncols = schema.size();

  McolWriter writer(mcol_path, schema);
  DataChunk group(schema.types());

  auto flush = [&]() {
    if (group.size() == 0) return;
    writer.write_row_group(group);
    ++summary.row_groups;
    group.clear();
  };
  auto add_record = [&](const std::vector<CsvField>& rec, size_t line) {
    check_field_count(line, rec.size(), ncols);
    // A conversion failure throws CsvError and aborts the whole import: the McolWriter
    // destructor deletes the temp file, so a half-converted row is never persisted.
    for (size_t c = 0; c < ncols; ++c) {
      append_field(group.column(c), rec[c], schema.column(c), options, line);
    }
    ++summary.rows;
    if (group.size() >= options.row_group_size) flush();
  };

  if (state.has_first_record) add_record(state.first_record, 1);
  std::vector<CsvField> rec;
  while (parser->read_record(rec)) add_record(rec, parser->record_line());
  flush();
  writer.finish();

  summary.file_bytes = std::filesystem::file_size(mcol_path);
  summary.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  return summary;
}

}  // namespace minicol
