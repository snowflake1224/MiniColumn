# Benchmarking

All numbers are in `benchmarks/results/summary.md` and `results.csv`, produced by `minicol benchmark`, and charted by `scripts/plot_benchmarks.py`.
Nothing here is copied from another system; if you rerun, expect different numbers on your machine.

## Method

* Dataset: `minicol generate` (SplitMix64, seed 42, 1,000,000 rows, 7 columns, 65,536-row groups, `order_id` ascending so row groups cluster by it).
* Each measurement: 1 warm-up, then 5 repetitions; the **median** is reported (min/max also recorded).
* Wall-clock via `std::chrono::steady_clock`; timing covers execution (parse/plan/execute), not process start.
* Five comparisons: `row_vs_columnar`, `threads` (1/2/4), `optimizer` (none / projection only / predicate only / all), `projection`, `pruning` (queries P1, P2).
* Workload: `benchmarks/workloads/queries.sql`.
* Google Benchmark micro-benchmarks (`build/release/minicol_microbench`) cover bitmap ops, one-batch filter evaluation, thread-pool round trip, batch size and group-by thread counts.

## Results on the recorded run (`benchmarks/results/`, 1M rows, Release, GCC 13.3, 2-hardware-thread machine)

| comparison | observation |
|---|---|
| row baseline vs columnar | optimised columnar is 2.27-2.89x (2.3-2.9x) faster than the row baseline on Q1-Q3/Q5, and 12.21x (~12x) on Q4 (a one-column count). Unoptimised columnar is 1.29-1.69x (1.3-1.7x) faster. |
| projection pushdown | reading 2-4 of 7 columns instead of all 7 gives 1.36-1.80x (1.4-1.8x) on group-by queries (Q1-Q3/Q5) and 7.18x (~7x) on Q4 (8.1 MB vs 53.6 MB read). |
| predicate pushdown | no consistent standalone gain (0.97-1.17x across Q1-Q5); the filter does the same work inside the scan rather than in a separate operator. Its main benefit here is enabling pruning. |
| row-group pruning | P1: 13/16 groups skipped, 5.04x (1.2 vs 8.1 MB read); P2: 14/16 skipped, 5.03x (3.3 vs 25.2 MB read). **This ~5x gain depends on monotonically clustered `order_id` values and is not representative of arbitrary unclustered columns.** |
| threads | 1 -> 2 threads: 1.32-1.88x (1.3-1.9x). At 4 threads (which oversubscribed the 2-core machine), 4 threads still beat 2 threads on Q1 (36.31 vs 50.66 ms, 1.40x; 1.84x vs 1T) and Q2 (33.67 vs 44.58 ms, 1.32x; 1.78x vs 1T)—largely because the 2-thread runs on Q1/Q2 had high variance (max 56.39 / 61.01 ms)—while slightly regressing vs 2 threads on Q3-Q5 (0.97-0.99x; 1.64-1.85x vs 1T). |

## Fresh reproduction (1M rows, Release, GCC 13.3, WSL2 Ubuntu 24.04.4 on Intel Core i5-12500H, 16 logical CPUs)

Running `minicol benchmark --rows 1000000 --threads 4 --reps 5` in a fresh output directory (without core oversubscription at 4 threads) produced:

| comparison | observation |
|---|---|
| row baseline vs columnar | optimised columnar is 1.95-3.40x faster on Q1-Q3/Q5 and 12.30x on Q4 (`41.34 ms` vs `508.34 ms`). |
| projection pushdown | 1.55-2.18x on Q1-Q3/Q5 and 5.27x on Q4 (`bytes_read` identically reduced from `53.6 MB` to `8.1-26.3 MB`). |
| row-group pruning | P1: 13/16 skipped, 5.73x (`3.13 ms` vs `17.95 ms`); P2: 14/16 skipped, 5.52x (`12.78 ms` vs `70.59 ms`). Again, **clustered `order_id` only**. |
| threads | **4 threads beat 2 threads on all 5 queries** when not oversubscribed: 2T gave 1.13-1.72x vs 1T; 4T gave **1.94-2.14x vs 1T** (1.15-1.89x faster than 2T). Scaling remains sub-linear (~2x at 4T) due to uncompressed memory-bandwidth saturation, 16 coarse row groups, per-query pool creation, and sequential partial-aggregate merging. |

## Caveats - read before quoting any number

* **Hardware & oversubscription:** The checked-in `benchmarks/results/` files come from a **2-hardware-thread** machine where 4-thread runs oversubscribed the CPUs; the 16-logical-CPU WSL2 reproduction removes oversubscription at 4 threads, though laptop CPU boost/throttling and VM scheduling add variance across single-thread baselines (`141-190 ms` on Q1 1T across groups).
* **Warm page cache:** Data is read from the OS page cache after the warm-up repetition; these timings do not measure cold-disk I/O.
* **Custom baseline:** The row-at-a-time baseline (`execute_row_baseline`) is a simple boxing `DataChunk::row(i)` implementation written in this repo; speedups reflect what MiniColumn's vectorised path gains over *that* baseline, not a general claim against row engines.
* **Clustered pruning assumption:** The ~5x pruning speedups (P1, P2) occur solely because `order_id` increases monotonically across row groups; arbitrary unclustered columns (e.g. `region`, `amount`) typically skip 0 row groups.
* **Small sample size:** 5 repetitions per configuration is a small sample with visible min/max spread (e.g. Q1 2T: 37.17-56.39 ms in saved CSV; Q3 1T: 162.73-379.67 ms in WSL2) and no confidence intervals.
* **DuckDB reference:** `scripts/compare_duckdb.py` is a **correctness** check only. MiniColumn is not benchmarked against, and makes no speed claim relative to, DuckDB or any production engine.

## Reproducing

```
cmake --preset release && cmake --build --preset release
build/release/minicol benchmark --rows 1000000 --threads 4 --reps 5 --out-dir benchmarks/results
python3 scripts/plot_benchmarks.py
```
