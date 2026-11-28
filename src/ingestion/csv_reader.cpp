#include "minicol/ingestion/csv_reader.hpp"

#include "minicol/common/error.hpp"

namespace minicol {

CsvParser::CsvParser(std::istream& in, char delimiter)
    : in_(in), delimiter_(delimiter), buffer_(64 * 1024) {}

void CsvParser::fill() {
  if (eof_) return;
  in_.read(buffer_.data(), static_cast<std::streamsize>(buffer_.size()));
  len_ = static_cast<size_t>(in_.gcount());
  pos_ = 0;
  if (len_ == 0) eof_ = true;
}

int CsvParser::peek() {
  if (pos_ >= len_) fill();
  if (pos_ >= len_) return -1;
  return static_cast<unsigned char>(buffer_[pos_]);
}

int CsvParser::get() {
  const int c = peek();
  if (c < 0) return -1;
  ++pos_;
  if (c == '\n') ++line_;
  return c;
}

bool CsvParser::read_record(std::vector<CsvField>& fields) {
  fields.clear();

  // Skip blank lines.
  while (true) {
    const int c = peek();
    if (c < 0) return false;
    if (c == '\n' || c == '\r') {
      get();
      continue;
    }
    break;
  }
  record_line_ = line_;

  while (true) {
    CsvField field;
    if (peek() == '"') {
      get();
      field.quoted = true;
      while (true) {
        const int c = get();
        if (c < 0) {
          throw CsvError("line " + std::to_string(record_line_) +
                         ": unterminated quoted field (missing closing quote)");
        }
        if (c == '"') {
          if (peek() == '"') {
            get();
            field.text.push_back('"');
          } else {
            break;
          }
        } else {
          field.text.push_back(static_cast<char>(c));
        }
      }
      const int after = peek();
      if (after >= 0 && after != delimiter_ && after != '\n' && after != '\r') {
        throw CsvError("line " + std::to_string(line_) +
                       ": unexpected character after closing quote");
      }
    } else {
      while (true) {
        const int c = peek();
        if (c < 0 || c == delimiter_ || c == '\n' || c == '\r') break;
        if (c == '"') {
          throw CsvError("line " + std::to_string(line_) +
                         ": quote character inside an unquoted field (quote the whole field and "
                         "double the inner quotes)");
        }
        field.text.push_back(static_cast<char>(get()));
      }
    }
    fields.push_back(std::move(field));

    const int c = peek();
    if (c == delimiter_) {
      get();
      continue;  // another field follows (possibly empty)
    }
    // End of record: consume LF, CRLF or CR.
    if (c == '\r') {
      get();
      if (peek() == '\n') get();
    } else if (c == '\n') {
      get();
    }
    return true;
  }
}

}  // namespace minicol
