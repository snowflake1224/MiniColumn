#include "minicol/benchmark/dataset_generator.hpp"

#include <cmath>

#include "minicol/storage/mcol_writer.hpp"

namespace minicol {

Schema sales_schema() {
  return Schema({{"order_id", DataType::INT64},
                 {"customer_id", DataType::INT64},
                 {"region", DataType::STRING},
                 {"category", DataType::STRING},
                 {"amount", DataType::FLOAT64},
                 {"quantity", DataType::INT64},
                 {"cancelled", DataType::BOOLEAN}});
}

namespace {

class SplitMix64 {
 public:
  explicit SplitMix64(uint64_t seed) : s_(seed) {}
  uint64_t next() {
    uint64_t z = (s_ += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
  }
  double uniform() {
    return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0);
  }  // [0,1)
  uint64_t below(uint64_t n) { return next() % n; }

 private:
  uint64_t s_;
};

const char* const kRegions[] = {"north", "south", "east", "west", "central", "overseas"};
const double kRegionCdf[] = {0.25, 0.47, 0.69, 0.89, 0.97, 1.0};
const char* const kCategories[] = {"electronics", "grocery", "clothing", "home",
                                   "toys",        "books",   "sports",   "beauty"};
const double kCategoryCdf[] = {0.18, 0.40, 0.58, 0.72, 0.82, 0.90, 0.96, 1.0};

template <size_t N>
size_t pick(double u, const double (&cdf)[N]) {
  for (size_t i = 0; i < N; ++i) {
    if (u < cdf[i]) return i;
  }
  return N - 1;
}

}  // namespace

void generate_sales_mcol(const std::filesystem::path& path, uint64_t rows, size_t row_group_size,
                         uint64_t seed) {
  const Schema schema = sales_schema();
  McolWriter writer(path, schema);
  SplitMix64 rng(seed);
  const uint64_t customers = std::max<uint64_t>(1, rows / 20);

  DataChunk chunk;
  chunk.reset(schema.types());
  for (uint64_t i = 0; i < rows; ++i) {
    chunk.column(0).append(Value{static_cast<int64_t>(i + 1)});
    chunk.column(1).append(Value{static_cast<int64_t>(1 + rng.below(customers))});
    chunk.column(2).append(Value{std::string(kRegions[pick(rng.uniform(), kRegionCdf)])});
    chunk.column(3).append(Value{std::string(kCategories[pick(rng.uniform(), kCategoryCdf)])});
    const double u = rng.uniform();
    const double amount = std::round((5.0 + 1995.0 * u * u * u) * 100.0) / 100.0;
    if (rng.below(100) < 2)
      chunk.column(4).append(Value{});
    else
      chunk.column(4).append(Value{amount});
    if (rng.below(100) < 1)
      chunk.column(5).append(Value{});
    else
      chunk.column(5).append(Value{static_cast<int64_t>(1 + rng.below(10))});
    const uint64_t c = rng.below(1000);
    if (c < 5)
      chunk.column(6).append(Value{});
    else
      chunk.column(6).append(Value{c < 85});
    if (chunk.size() == row_group_size) {
      writer.write_row_group(chunk);
      chunk.reset(schema.types());
    }
  }
  writer.write_row_group(chunk);  // ignored if empty
  writer.finish();
}

}  // namespace minicol
