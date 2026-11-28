#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace minicol {

/// Wall-clock timer on std::chrono::steady_clock (monotonic).
class Stopwatch {
 public:
  Stopwatch() : start_(std::chrono::steady_clock::now()) {}
  uint64_t elapsed_ns() const {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     std::chrono::steady_clock::now() - start_)
                                     .count());
  }
  double elapsed_ms() const { return static_cast<double>(elapsed_ns()) / 1e6; }

 private:
  std::chrono::steady_clock::time_point start_;
};

// Per-operator measurements. `key` identifies the operator role in the physical plan:
//   scan, filter, aggregate_partial, aggregate_final, projection, sort, limit
// `self_ns` is time spent in the operator itself, excluding its children. For operators that run
// once per row group (scan, filter, aggregate_partial) it is summed over all tasks, i.e. it is
// CPU time and can exceed wall-clock time when several threads run.
struct OperatorProfile {
  std::string key;
  uint64_t rows_out = 0;
  uint64_t self_ns = 0;
};

struct QueryProfile {
  double total_ms = 0.0;  // wall-clock execution time (planning excluded)
  size_t threads = 1;     // worker threads actually used
  size_t row_groups_total = 0;
  size_t row_groups_skipped = 0;  // pruned using min/max statistics
  uint64_t rows_read = 0;         // rows decoded from non-skipped row groups
  uint64_t rows_filtered = 0;     // rows removed by the WHERE predicate
  uint64_t rows_emitted = 0;      // rows in the final result
  size_t columns_read = 0;        // columns fetched per row group
  uint64_t bytes_read = 0;        // encoded column-chunk bytes read from the file
  std::vector<OperatorProfile> operators;

  const OperatorProfile* find(const std::string& key) const {
    for (const auto& o : operators) {
      if (o.key == key) return &o;
    }
    return nullptr;
  }
  OperatorProfile& get_or_add(const std::string& key) {
    for (auto& o : operators) {
      if (o.key == key) return o;
    }
    operators.push_back({key, 0, 0});
    return operators.back();
  }
};

}  // namespace minicol
