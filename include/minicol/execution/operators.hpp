#pragma once
// Pull-based vectorised physical operators.
//
// Each operator exposes next(out): it fills `out` with the next batch (at most the batch size,
// always at least one row) and returns true, or returns false once exhausted. Parents pull from
// children, so a pipeline is a tree of unique_ptr-owned operators (RAII ownership).
//
// next() is a non-virtual wrapper (the "template method" pattern) so that every operator is timed
// and counted the same way; subclasses implement next_impl().
#include <cstdint>
#include <memory>
#include <vector>

#include "minicol/common/data_chunk.hpp"
#include "minicol/execution/aggregate_table.hpp"
#include "minicol/parser/ast.hpp"
#include "minicol/profiling/profile.hpp"
#include "minicol/storage/mcol_reader.hpp"

namespace minicol {

class PhysicalOperator {
 public:
  explicit PhysicalOperator(std::unique_ptr<PhysicalOperator> child = nullptr)
      : child_(std::move(child)) {}
  virtual ~PhysicalOperator() = default;
  PhysicalOperator(const PhysicalOperator&) = delete;
  PhysicalOperator& operator=(const PhysicalOperator&) = delete;

  bool next(DataChunk& out);

  uint64_t rows_out() const { return rows_out_; }
  uint64_t inclusive_ns() const { return inclusive_ns_; }
  /// Time spent in this operator excluding the time its child spent producing input.
  uint64_t self_ns() const {
    const uint64_t c = child_ ? child_->inclusive_ns() : 0;
    return inclusive_ns_ > c ? inclusive_ns_ - c : 0;
  }

 protected:
  virtual bool next_impl(DataChunk& out) = 0;
  void add_inclusive_ns(uint64_t ns) { inclusive_ns_ += ns; }
  std::unique_ptr<PhysicalOperator> child_;

 private:
  uint64_t rows_out_ = 0;
  uint64_t inclusive_ns_ = 0;
};

struct ScanSpec {
  std::vector<size_t> columns;      // table columns to read, in output order
  const Expr* predicate = nullptr;  // optional: evaluated per batch inside the scan
  std::vector<size_t> row_groups;   // row groups to read (already pruned)
  size_t batch_size = kBatchSize;
};

class TableScanOperator : public PhysicalOperator {
 public:
  TableScanOperator(const McolReader& reader, ScanSpec spec);

  uint64_t rows_read() const { return rows_read_; }
  uint64_t rows_filtered() const { return rows_filtered_; }
  uint64_t bytes_read() const { return bytes_read_; }
  size_t row_groups_read() const { return groups_read_; }

 protected:
  bool next_impl(DataChunk& out) override;

 private:
  bool load_next_group();

  const McolReader& reader_;
  ScanSpec spec_;
  std::vector<DataType> types_;
  size_t next_group_ = 0;  // index into spec_.row_groups
  DataChunk group_;        // the currently loaded row group
  size_t group_rows_ = 0;
  size_t offset_ = 0;
  DataChunk raw_;  // unfiltered batch (only used with a predicate)
  std::vector<uint8_t> tri_;
  std::vector<uint32_t> selection_;
  uint64_t rows_read_ = 0, rows_filtered_ = 0, bytes_read_ = 0;
  size_t groups_read_ = 0;
};

class FilterOperator : public PhysicalOperator {
 public:
  FilterOperator(std::unique_ptr<PhysicalOperator> child, const Expr* predicate)
      : PhysicalOperator(std::move(child)), predicate_(predicate) {}
  uint64_t rows_filtered() const { return rows_filtered_; }

 protected:
  bool next_impl(DataChunk& out) override;

 private:
  const Expr* predicate_;
  DataChunk in_;
  std::vector<uint8_t> tri_;
  std::vector<uint32_t> selection_;
  uint64_t rows_filtered_ = 0;
};

class ProjectionOperator : public PhysicalOperator {
 public:
  ProjectionOperator(std::unique_ptr<PhysicalOperator> child, std::vector<size_t> inputs)
      : PhysicalOperator(std::move(child)), inputs_(std::move(inputs)) {}

 protected:
  bool next_impl(DataChunk& out) override;

 private:
  std::vector<size_t> inputs_;
  DataChunk in_;
};

// Consumes its whole input on the first call, then emits the finalised groups. It can also be
// built directly from an already-merged table (the final stage of a parallel aggregation).
class HashAggregateOperator : public PhysicalOperator {
 public:
  HashAggregateOperator(std::unique_ptr<PhysicalOperator> child, AggregateTable table,
                        size_t batch_size);
  HashAggregateOperator(AggregateTable merged, size_t batch_size);

  /// Pulls the whole child pipeline into the table (idempotent). Used by parallel tasks, which
  /// hand the partial table to the coordinator instead of emitting rows.
  void drain();  // timed like next(): the time shows up in inclusive_ns()/self_ns()
  AggregateTable release_table();

 protected:
  bool next_impl(DataChunk& out) override;

 private:
  void drain_impl();

  AggregateTable table_;
  size_t batch_size_;
  bool drained_ = false;
  DataChunk in_;
};

class SortOperator : public PhysicalOperator {
 public:
  SortOperator(std::unique_ptr<PhysicalOperator> child, size_t key, bool descending,
               size_t batch_size)
      : PhysicalOperator(std::move(child)),
        key_(key),
        descending_(descending),
        batch_size_(batch_size) {}

 protected:
  bool next_impl(DataChunk& out) override;

 private:
  size_t key_;
  bool descending_;
  size_t batch_size_;
  bool sorted_ = false;
  DataChunk all_;
  std::vector<uint32_t> order_;
  size_t cursor_ = 0;
};

class LimitOperator : public PhysicalOperator {
 public:
  LimitOperator(std::unique_ptr<PhysicalOperator> child, uint64_t limit)
      : PhysicalOperator(std::move(child)), remaining_(limit) {}

 protected:
  bool next_impl(DataChunk& out) override;

 private:
  uint64_t remaining_;
  DataChunk in_;
};

// Replays pre-computed chunks (the merged output of parallel fragments).
class ChunkSourceOperator : public PhysicalOperator {
 public:
  explicit ChunkSourceOperator(std::vector<DataChunk> chunks)
      : PhysicalOperator(nullptr), chunks_(std::move(chunks)) {}

 protected:
  bool next_impl(DataChunk& out) override;

 private:
  std::vector<DataChunk> chunks_;
  size_t cursor_ = 0;
};

}  // namespace minicol
