#pragma once
// Predicate evaluation with SQL three-valued logic.
//
// A predicate yields one of three results per row: TRUE, FALSE or UNKNOWN (what a comparison
// with NULL produces). WHERE keeps only TRUE rows. AND / OR / NOT follow the SQL truth tables:
//
//   AND : FALSE if either side FALSE, else UNKNOWN if either UNKNOWN, else TRUE
//   OR  : TRUE  if either side TRUE,  else UNKNOWN if either UNKNOWN, else FALSE
//   NOT : swaps TRUE/FALSE, UNKNOWN stays UNKNOWN
#include <cstdint>
#include <vector>

#include "minicol/common/data_chunk.hpp"
#include "minicol/parser/ast.hpp"

namespace minicol {

inline constexpr uint8_t kTriFalse = 0;
inline constexpr uint8_t kTriTrue = 1;
inline constexpr uint8_t kTriUnknown = 2;

/// Vectorised: evaluates `predicate` for every row of `chunk` (column positions must already be
/// resolved to chunk positions). `out` is resized to chunk.size().
void evaluate_predicate(const Expr& predicate, const DataChunk& chunk, std::vector<uint8_t>& out);

/// Collects the row numbers whose tri-state is TRUE.
void collect_true_rows(const std::vector<uint8_t>& tri, std::vector<uint32_t>& selection);

/// Row-at-a-time evaluation over boxed values; used by the row-oriented baseline and as an
/// independent oracle in tests.
uint8_t evaluate_predicate_row(const Expr& predicate, const Row& row);

}  // namespace minicol
