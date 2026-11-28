#pragma once
// Exception hierarchy. Every error raised by MiniColumn derives from MinicolError,
// so the CLI can catch one type and print a clean message.
#include <cassert>
#include <cstddef>
#include <stdexcept>
#include <string>

// Internal invariant check: active in Debug builds, free in Release.
#define MINICOL_ASSERT(cond) assert(cond)

namespace minicol {

class MinicolError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

/// Malformed CSV input or a value that does not fit the schema.
class CsvError : public MinicolError {
 public:
  using MinicolError::MinicolError;
};

/// Corrupt, truncated or unsupported MCOL file.
class FormatError : public MinicolError {
 public:
  using MinicolError::MinicolError;
};

/// An operating-system level I/O failure (missing file, read error, ...).
class IoError : public MinicolError {
 public:
  using MinicolError::MinicolError;
};

/// Misuse of a typed container (e.g. appending a string to an INT64 column).
class TypeError : public MinicolError {
 public:
  using MinicolError::MinicolError;
};

/// SQL syntax error. `position()` is a 0-based character offset in the SQL text.
class ParseError : public MinicolError {
 public:
  ParseError(const std::string& msg, size_t position) : MinicolError(msg), position_(position) {}
  size_t position() const { return position_; }

 private:
  size_t position_;
};

/// Semantic error: unknown column, type mismatch, unsupported construct.
class BindError : public MinicolError {
 public:
  using MinicolError::MinicolError;
};

/// Runtime failure during query execution (e.g. integer overflow in SUM).
class ExecutionError : public MinicolError {
 public:
  using MinicolError::MinicolError;
};

}  // namespace minicol
