#pragma once
// Hash aggregation state: group key -> one accumulator per aggregate.
//
// The table is deliberately a plain value type with no shared state. In parallel execution each
// worker owns its own table (a *partial* aggregate); the coordinator then merge()s the partials.
// How each aggregate merges:
//
//   COUNT(*) / COUNT(col) : add the counts
//   SUM                    : add the sums (and the non-null counts, so "no input" stays NULL)
//   AVG                    : keep (sum, count) and add both; divide only when finalising -
//                            averaging partial averages would be wrong
//   MIN / MAX              : take the smaller / larger of the two extremes (ignoring empty ones)
//
// NULL handling: COUNT(*) counts rows; every other aggregate ignores NULL inputs. A group whose
// inputs are all NULL yields NULL for SUM/AVG/MIN/MAX and 0 for COUNT. With no GROUP BY there is
// always exactly one output row, even over empty input (COUNT = 0, the rest NULL). With GROUP BY,
// empty input produces no rows.
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "minicol/common/data_chunk.hpp"

namespace minicol {

struct AggregateSpec {
  AggFunc func = AggFunc::CountStar;
  int arg = -1;  // input chunk position, -1 for COUNT(*)
  DataType arg_type = DataType::INT64;
  DataType result_type = DataType::INT64;
};

struct AggAccumulator {
  int64_t count = 0;  // rows (COUNT(*)) or non-NULL inputs (everything else)
  int64_t isum = 0;   // SUM of INT64, or current INT64 min/max
  double dsum = 0.0;  // SUM/AVG of numbers, or current FLOAT64 min/max
  std::string sval;   // current STRING min/max
};

class AggregateTable {
 public:
  AggregateTable(std::vector<size_t> key_columns, std::vector<DataType> key_types,
                 std::vector<AggregateSpec> aggregates);

  AggregateTable(AggregateTable&&) = default;
  AggregateTable& operator=(AggregateTable&&) = default;

  /// Folds a whole batch into the table (the vectorised path).
  void consume(const DataChunk& chunk);
  /// Folds one boxed row (the row-oriented baseline).
  void consume_row(const Row& row);
  /// Adds every group of `other` into this table, in other's first-seen order.
  void merge(const AggregateTable& other);

  size_t group_count() const { return keys_.size(); }
  std::vector<DataType> output_types() const;

  /// Emits the next up-to-`batch_size` finalised groups as [keys..., aggregates...].
  /// Returns false when everything has been emitted.
  bool emit(DataChunk& out, size_t batch_size);

  /// Final value of aggregate `j` for group `g` (exposed for tests).
  Value finalize(size_t group, size_t j) const;

 private:
  struct KeyHash {
    size_t operator()(const std::vector<Value>& k) const;
  };
  struct KeyEq {
    bool operator()(const std::vector<Value>& a, const std::vector<Value>& b) const;
  };

  size_t find_or_add(const std::vector<Value>& key);
  AggAccumulator& acc(size_t group, size_t j) { return accs_[group * specs_.size() + j]; }
  const AggAccumulator& acc(size_t group, size_t j) const {
    return accs_[group * specs_.size() + j];
  }
  void add_value(AggAccumulator& a, const AggregateSpec& s, const Value& v);
  void merge_acc(AggAccumulator& into, const AggAccumulator& from, const AggregateSpec& s);

  std::vector<size_t> key_columns_;
  std::vector<DataType> key_types_;
  std::vector<AggregateSpec> specs_;
  std::unordered_map<std::vector<Value>, uint32_t, KeyHash, KeyEq> index_;
  std::vector<std::vector<Value>> keys_;  // groups in first-seen order
  std::vector<AggAccumulator> accs_;      // groups x aggregates, row-major
  std::vector<Value> probe_;              // reusable lookup key
  std::vector<uint32_t> slots_;           // reusable per-batch group ids
  size_t emit_cursor_ = 0;
};

}  // namespace minicol
