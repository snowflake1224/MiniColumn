#pragma once
// End-to-end benchmark harness behind `minicol benchmark`.
//
// For every (comparison, query, variant) it runs one untimed warm-up and then `repetitions`
// timed runs, and reports the MEDIAN wall-clock time (plus min/max) so a single noisy run cannot
// drive a conclusion. The data file is in the OS page cache after the warm-up, so results show
// CPU / memory cost, not disk speed.
#include <filesystem>
#include <iosfwd>
#include <string>
#include <vector>

namespace minicol {

struct BenchConfig {
  uint64_t rows = 1'000'000;
  size_t threads = 4;  // highest thread count in the scaling comparison
  size_t repetitions = 5;
  size_t row_group_size = 65'536;
  size_t batch_size = 2048;
  uint64_t seed = 42;
  std::filesystem::path work_dir = "bench_work";
};

struct BenchRecord {
  std::string comparison;  // row_vs_columnar | threads | optimizer | projection | pruning
  std::string query_id;
  std::string query;
  std::string variant;
  uint64_t rows = 0;
  uint64_t dataset_bytes = 0;
  size_t threads = 1;
  size_t batch_size = 0;
  size_t row_groups_total = 0;
  size_t row_groups_skipped = 0;
  uint64_t bytes_read = 0;
  size_t repetitions = 0;
  double median_ms = 0, min_ms = 0, max_ms = 0;
  double rows_per_sec = 0;  // dataset rows / median time
};

std::vector<BenchRecord> run_benchmarks(const BenchConfig& cfg, std::ostream& log);
std::string benchmark_csv(const std::vector<BenchRecord>& records);
std::string benchmark_markdown(const BenchConfig& cfg, const std::vector<BenchRecord>& records);

}  // namespace minicol
