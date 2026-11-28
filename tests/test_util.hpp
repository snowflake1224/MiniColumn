#pragma once

#include <atomic>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>

#include "minicol/common/data_chunk.hpp"
#include "minicol/common/schema.hpp"

namespace minicol_test {

// A unique scratch directory that is removed when the object goes out of scope.
class TempDir {
 public:
  TempDir() {
    static std::atomic<unsigned> counter{0};
    std::random_device rd;
    path_ = std::filesystem::temp_directory_path() /
            ("minicol_test_" + std::to_string(rd()) + "_" + std::to_string(counter++));
    std::filesystem::create_directories(path_);
  }
  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
  }
  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;

  const std::filesystem::path& path() const { return path_; }
  std::filesystem::path file(const std::string& name) const { return path_ / name; }

 private:
  std::filesystem::path path_;
};

inline void write_text_file(const std::filesystem::path& p, const std::string& content) {
  std::ofstream out(p, std::ios::binary);
  out << content;
}

inline std::string read_text_file(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// The schema used by most engine tests; mirrors the benchmark "sales" table.
inline minicol::Schema sales_schema() {
  using minicol::DataType;
  return minicol::Schema({{"order_id", DataType::INT64},
                          {"customer_id", DataType::INT64},
                          {"region", DataType::STRING},
                          {"category", DataType::STRING},
                          {"amount", DataType::FLOAT64},
                          {"quantity", DataType::INT64},
                          {"cancelled", DataType::BOOLEAN}});
}

// Deterministic pseudo-random sales rows in row groups of `group_size` rows. NULLs appear in
// customer_id, region, amount, quantity and cancelled. order_id increases monotonically so
// min/max pruning on order_id has something to prune.
inline std::vector<minicol::DataChunk> make_sales_groups(size_t rows, size_t group_size,
                                                         uint64_t seed = 7) {
  using namespace minicol;
  std::mt19937_64 rng(seed);
  static const char* kRegions[] = {"north", "south", "east", "west", "central"};
  static const char* kCategories[] = {"books", "toys", "games", "tools", "garden", "food"};
  std::vector<DataChunk> groups;
  DataChunk chunk(sales_schema().types());
  for (size_t i = 0; i < rows; ++i) {
    chunk.column(0).append_int64(static_cast<int64_t>(i + 1));
    if (rng() % 50 == 0) {
      chunk.column(1).append_null();
    } else {
      chunk.column(1).append_int64(static_cast<int64_t>(rng() % 500));
    }
    if (rng() % 40 == 0) {
      chunk.column(2).append_null();
    } else {
      chunk.column(2).append_string(kRegions[rng() % 5]);
    }
    chunk.column(3).append_string(kCategories[rng() % 6]);
    if (rng() % 25 == 0) {
      chunk.column(4).append_null();
    } else {
      chunk.column(4).append_float64(static_cast<double>(rng() % 100000) / 100.0);
    }
    if (rng() % 30 == 0) {
      chunk.column(5).append_null();
    } else {
      chunk.column(5).append_int64(static_cast<int64_t>(1 + rng() % 8));
    }
    if (rng() % 35 == 0) {
      chunk.column(6).append_null();
    } else {
      chunk.column(6).append_bool(rng() % 10 == 0);
    }
    if (chunk.size() == group_size) {
      groups.push_back(std::move(chunk));
      chunk = DataChunk(sales_schema().types());
    }
  }
  if (chunk.size() > 0) groups.push_back(std::move(chunk));
  return groups;
}

}  // namespace minicol_test
