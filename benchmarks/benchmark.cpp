// Google Benchmark micro-benchmarks for individual building blocks.
// (The end-to-end, median-of-N comparisons live in `minicol benchmark`.)
#include <benchmark/benchmark.h>

#include <filesystem>
#include <random>

#include "minicol/benchmark/dataset_generator.hpp"
#include "minicol/common/validity_bitmap.hpp"
#include "minicol/concurrency/thread_pool.hpp"
#include "minicol/engine.hpp"
#include "minicol/execution/expression_eval.hpp"

using namespace minicol;

namespace {

const Engine& shared_engine() {
  static const std::filesystem::path path = [] {
    auto p = std::filesystem::temp_directory_path() / "minicol_microbench_200k.mcol";
    generate_sales_mcol(p, 200'000, 65'536);
    return p;
  }();
  static const Engine e(path);
  return e;
}

void BM_BitmapSetAndCount(benchmark::State& state) {
  const size_t n = static_cast<size_t>(state.range(0));
  for (auto _ : state) {
    ValidityBitmap b(n, true);
    for (size_t i = 0; i < n; i += 3) b.set_null(i);
    benchmark::DoNotOptimize(b.null_count());
  }
  state.SetItemsProcessed(state.iterations() * static_cast<int64_t>(n));
}
BENCHMARK(BM_BitmapSetAndCount)->Arg(2048)->Arg(65536);

// Predicate evaluation on one batch of `batch` rows: `amount > 500 AND quantity >= 3`.
void BM_FilterBatch(benchmark::State& state) {
  const size_t batch = static_cast<size_t>(state.range(0));
  DataChunk c({DataType::FLOAT64, DataType::INT64});
  std::mt19937_64 rng(1);
  for (size_t i = 0; i < batch; ++i) {
    c.column(0).append(Value{static_cast<double>(rng() % 2000)});
    c.column(1).append(Value{static_cast<int64_t>(rng() % 10)});
  }
  Schema s({{"amount", DataType::FLOAT64}, {"quantity", DataType::INT64}});
  auto q = bind_select(parse_sql("SELECT amount FROM t WHERE amount > 500 AND quantity >= 3"), s);
  std::vector<uint8_t> tri;
  for (auto _ : state) {
    evaluate_predicate(*q.where, c, tri);
    benchmark::DoNotOptimize(tri.data());
  }
  state.SetItemsProcessed(state.iterations() * static_cast<int64_t>(batch));
}
BENCHMARK(BM_FilterBatch)->Arg(256)->Arg(2048)->Arg(16384);

void BM_ThreadPoolSubmitRoundTrip(benchmark::State& state) {
  ThreadPool pool(static_cast<size_t>(state.range(0)));
  for (auto _ : state) benchmark::DoNotOptimize(pool.submit([] { return 1; }).get());
}
BENCHMARK(BM_ThreadPoolSubmitRoundTrip)->Arg(1)->Arg(4);

void BM_GroupByQuery(benchmark::State& state) {
  const Engine& e = shared_engine();
  QueryOptions o;
  o.threads = static_cast<size_t>(state.range(0));
  for (auto _ : state) {
    auto r =
        e.execute("SELECT region, SUM(amount) FROM sales WHERE quantity >= 3 GROUP BY region", o);
    benchmark::DoNotOptimize(r.chunks.data());
  }
  state.SetItemsProcessed(state.iterations() * 200'000);
}
BENCHMARK(BM_GroupByQuery)->Arg(1)->Arg(2)->Arg(4)->Unit(benchmark::kMillisecond);

void BM_BatchSize(benchmark::State& state) {
  const Engine& e = shared_engine();
  QueryOptions o;
  o.batch_size = static_cast<size_t>(state.range(0));
  for (auto _ : state) {
    auto r = e.execute("SELECT COUNT(*) FROM sales WHERE amount > 500", o);
    benchmark::DoNotOptimize(r.chunks.data());
  }
  state.SetItemsProcessed(state.iterations() * 200'000);
}
BENCHMARK(BM_BatchSize)->Arg(64)->Arg(512)->Arg(2048)->Arg(16384)->Unit(benchmark::kMillisecond);

}  // namespace
