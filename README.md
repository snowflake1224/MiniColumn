# MiniColumn

A small single-machine analytical query engine in C++20: CSV import, a custom columnar file format (MCOL), a SQL subset,
a three-rule optimiser, vectorised operators, hash aggregation and parallel row-group scans. Built as a learning project to
understand how columnar engines work end to end. It is **not** a production system and **not** Parquet-compatible.

## 1. What it does

```
$ minicol generate --rows 1000000 --output sales.mcol
$ minicol query sales.mcol "SELECT region, COUNT(*) AS n, AVG(amount) AS avg FROM sales WHERE cancelled = false GROUP BY region ORDER BY n DESC"
region   | n      | avg
---------+--------+---------
north    | 228725 | 503.0073
south    | 201191 | 505.1763
east     | 201169 | 502.0756
west     | 183140 | 506.0712
central  |  73186 | 502.0236
overseas |  27475 | 503.7198
(6 rows)
```

## 2. Build and run

Requires CMake >= 3.21, a C++20 compiler (GCC 13 used here), Ninja optional. Tests and benchmarks fetch GoogleTest v1.15.2 and Google Benchmark v1.9.1 with FetchContent (network needed on first configure).

```
cmake --preset release && cmake --build --preset release
ctest --preset release
build/release/minicol --help
```

Presets: `debug`, `release`, `asan` (ASan+UBSan), `tsan`, `ci` (warnings as errors).

## 3. CLI

```
minicol import <file.csv> --output <file.mcol> [--row-group-size N] [--schema "a:int64,b:string"]
minicol query   <file.mcol> "<SQL>" [--threads N] [--format table|csv|json] [--batch-size N] [--no-optimize] [--row-baseline]
minicol explain <file.mcol> "<SQL>" [--analyze] [--threads N] [--no-optimize]
minicol info    <file.mcol>
minicol generate --rows N --output <file.mcol> [--row-group-size N] [--seed N]
minicol benchmark [--rows N] [--threads N] [--reps N] [--out-dir DIR] [--work-dir DIR]
```

Exit codes: 0 success, 1 engine error (parse/bind/IO/format/execution), 2 usage, 70 internal error. Parse errors print a caret:

```
error: expected keyword SELECT but found 'SELEC' (at position 0)
  SELEC 1
  ^
```

## 4. Supported SQL

`SELECT` list or `*`, `FROM`, `WHERE` (comparisons, `AND/OR/NOT`, `IS [NOT] NULL`), `GROUP BY` (one or more columns), aggregates `COUNT SUM AVG MIN MAX`,
single-key `ORDER BY`, `LIMIT`, and `EXPLAIN [ANALYZE]`. No joins, subqueries, HAVING, DISTINCT, LIKE/IN/BETWEEN or arithmetic. Details: [docs/query-processing.md](docs/query-processing.md).

## 5. Architecture

SQL -> lexer/parser -> binder -> logical plan -> optimiser -> physical plan -> parallel executor -> result; MCOL reader/writer underneath. See [docs/architecture.md](docs/architecture.md).

## 6. MCOL format

Little-endian, row groups of column chunks, validity bitmaps, a footer with per-chunk min/max/null counts, atomic write via temp file + rename. See [docs/mcol-format.md](docs/mcol-format.md).

## 7. Optimiser and EXPLAIN

Real output (1M-row generated file, `--threads 2`; timings are from a single run):

```
$ minicol explain --analyze --threads 2 sales.mcol "SELECT region, SUM(amount) AS total FROM sales WHERE order_id >= 500000 AND order_id < 550000 GROUP BY region ORDER BY total DESC"
== Optimisations ==
  [x] predicate pushdown: `order_id >= 500000 AND order_id < 550000` is evaluated inside the scan, per batch
  [x] row-group pruning: min/max/null statistics are checked against `order_id >= 500000 AND order_id < 550000` before any data is read
  [x] projection pushdown: 7 -> 3 columns read (order_id, region, amount)
...
== Physical plan (EXPLAIN ANALYZE) ==
Sort total DESC (NULLs last)   [rows out: 6, self time: 0.009 ms]
  Projection [region, total]   [rows out: 6, self time: 0.002 ms]
    HashAggregate final: merge partial states, ...   [rows out: 6, self time: 0.014 ms]
      HashAggregate partial (one local hash table per row group)   [rows out: 12, self time: 1.838 ms]
        TableScan sales columns=[order_id, region, amount] (3 of 7) ... | row groups: 2 read, 14 skipped of 16   [rows out: 50000, self time: 719.747 ms]

== Execution summary ==
  total execution time : 361.880 ms
  row groups           : 16 considered, 14 skipped by min/max pruning
  bytes read           : 3303819 (of 53628667 file bytes)
```

(Scan "self time" is summed across worker tasks, so it can exceed wall time; this first run was also uncached, which is why it is slower than the benchmark figures below.)

## 8. Parallelism

A thread pool runs one task per row group; each builds a local partial aggregate and the caller merges them in row-group order, so results are identical for any thread count. See [docs/concurrency.md](docs/concurrency.md).

## 9. Benchmarks

1M rows, Release (GCC 13.3), median of 5 after 1 warm-up, page-cached data. Saved baseline tables (`benchmarks/results/summary.md`, `benchmarks/results/results.csv`, charts in `benchmarks/results/*.png`) are from a **2-hardware-thread machine**; fresh reproduction on a **12-core / 16-logical-CPU host (WSL2 Ubuntu 24.04.4, Intel Core i5-12500H)** is documented in [docs/benchmarking.md](docs/benchmarking.md).

| comparison | recorded (2-hw-thread host) | reproduced (16-logical-CPU WSL2) |
|---|---|---|
| optimised columnar vs row-at-a-time baseline | 2.27-2.89x faster on Q1-Q3/Q5, 12.21x on Q4 | 1.95-3.40x on Q1-Q3/Q5, 12.30x on Q4 |
| projection pushdown (`required` vs `all columns`) | 1.36-1.80x on Q1-Q3/Q5, 7.18x on Q4 (8.1 vs 53.6 MB) | 1.55-2.18x on Q1-Q3/Q5, 5.27x on Q4 |
| predicate pushdown alone | no consistent gain (0.97-1.17x) | 0.86-1.52x (run noise; enables pruning) |
| row-group pruning (clustered `order_id` only) | 5.03-5.04x (13-14 of 16 groups skipped) | 5.52-5.73x (13-14 of 16 groups skipped) |
| thread scaling (1 -> 2 -> 4 threads) | 2T: 1.32-1.88x; 4T (oversubscribed): beat 2T on Q1 (1.40x) and Q2 (1.32x), slightly behind 2T on Q3-Q5 (0.97-0.99x) | 2T: 1.13-1.72x; 4T: beat 2T on all 5 queries (1.94-2.14x vs 1T) |

![row vs columnar](benchmarks/results/row_vs_columnar.png)

Caveats: `benchmarks/results/` reflects a 2-core machine where 4 threads oversubscribed the CPUs and 2-thread runs on Q1/Q2 had high variance (e.g. Q1 2T spanned 37.17-56.39 ms); the ~5x pruning speedup specifically relies on monotonically clustered `order_id` data and is **not** representative of arbitrary unclustered columns; data is OS page-cached after warm-up; the baseline is MiniColumn's own simple row executor; and 5 repetitions is a small sample. See [docs/benchmarking.md](docs/benchmarking.md).

## 10. Correctness and testing

192 tests (GoogleTest via CTest) pass in Debug, Release, CI (`-Werror`), ASan+UBSan, and TSan (`setarch x86_64 -R` on Linux kernels with 32-bit ASLR entropy) builds across GCC 13.3, GCC 14.2, and Clang 17.0.6. They include corrupt-file handling, a thread-count x optimiser-rule x batch-size equivalence matrix,
randomised pruning-soundness checks and a row-baseline cross-check. `scripts/compare_duckdb.py` runs 20 queries under 4 engine configurations and compares with DuckDB: **80/80 matched** on a generated 1M-row CSV
(DuckDB is used only as a correctness reference, not a speed target).

```
python3 scripts/generate_dataset.py --rows 1000000 --output sales.csv
python3 scripts/compare_duckdb.py --csv sales.csv --minicol build/release/minicol   # needs: pip install duckdb
```

## 11. CI

`.github/workflows/ci.yml` defines GCC and Clang (Debug/Release, warnings as errors), ASan+UBSan, TSan, and `clang-format` jobs. **The workflow has not been run on GitHub Actions**; the equivalent local builds (GCC 13.3, GCC 14.2, Clang 17.0.6, ASan+UBSan, TSan under `setarch x86_64 -R`, and `clang-format`) were run and pass 192/192 tests.

## 12. Limitations

Single table, no joins, no arithmetic, four data types, no compression/encodings/checksums, whole-chunk reads, in-memory sort/aggregation without spilling, pruning only helps on clustered data. Full list: [docs/limitations-and-roadmap.md](docs/limitations-and-roadmap.md).

## 13. Learn more

[docs/learning-guide.md](docs/learning-guide.md), [docs/execution-engine.md](docs/execution-engine.md), [docs/query-processing.md](docs/query-processing.md).

## License

MIT (see LICENSE).
