#pragma once

#include <cstddef>
#include <istream>
#include <string>
#include <vector>

namespace minicol {

struct CsvField {
  std::string text;
  // A quoted field is never treated as a NULL token: "" is an empty string, an empty
  // unquoted field is NULL.
  bool quoted = false;
};

// Streaming RFC-4180 style CSV record reader. It holds one 64 KiB buffer and one record at a
// time, so memory use is independent of file size.
//
// Supported: quoted fields, "" escapes, delimiters and newlines inside quotes, LF / CRLF / CR
// line endings, a missing final newline. Blank lines are skipped.
// Rejected with CsvError: a quote in the middle of an unquoted field, text after a closing
// quote, and an unterminated quoted field.
class CsvParser {
 public:
  explicit CsvParser(std::istream& in, char delimiter = ',');

  // Reads the next record into `fields`. Returns false at end of input.
  bool read_record(std::vector<CsvField>& fields);

  // 1-based line number on which the most recent record started.
  size_t record_line() const noexcept { return record_line_; }

 private:
  int peek();
  int get();
  void fill();

  std::istream& in_;
  char delimiter_;
  std::vector<char> buffer_;
  size_t pos_ = 0;
  size_t len_ = 0;
  bool eof_ = false;
  size_t line_ = 1;
  size_t record_line_ = 1;
};

}  // namespace minicol
