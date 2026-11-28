#pragma once

#include <cstdint>
#include <filesystem>

#include "minicol/common/schema.hpp"

namespace minicol {

/// order_id INT64, customer_id INT64, region STRING, category STRING, amount FLOAT64,
/// quantity INT64, cancelled BOOLEAN
Schema sales_schema();

/// Writes a deterministic synthetic sales table straight to an MCOL file. The generator uses its
/// own SplitMix64 PRNG (not <random> distributions, whose output differs between standard
/// libraries), so the same (rows, seed) gives byte-identical files everywhere.
///
/// Distributions: order_id is 1..rows ascending (so row groups cluster by order_id and min/max
/// pruning works on it); 6 regions and 8 categories with skewed weights; customer_id uniform in
/// [1, rows/20] (repeated customers); amount = 5 + 1995*u^3 rounded to cents (right-skewed),
/// ~2% NULL; quantity 1..10, ~1% NULL; cancelled true for ~8%, ~0.5% NULL.
void generate_sales_mcol(const std::filesystem::path& path, uint64_t rows, size_t row_group_size,
                         uint64_t seed = 42);

}  // namespace minicol
