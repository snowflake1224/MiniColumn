# Learning guide

Each subsystem is described the same way: **1** what it is, **2** why it exists, **3** where the code is, **4** the core data structure, **5** the key algorithm,
**6** a failure mode, **7** how it is tested, **8** a trade-off, **9** a thing to try, **10** what a production system does differently.
Read the *Level 1* line first; go deeper only as needed.

Levels: **L1** idea, **L2** how this repo does it, **L3** edge cases and trade-offs.

## 1. Columnar storage and MCOL
1. Values of one column are stored together, split into row groups. 2. Analytical queries touch few columns; reading only those saves I/O. 3. `storage/`, `docs/mcol-format.md`.
4. `ColumnChunkMeta` (offset, length, null count, min, max). 5. Write chunks, then a footer indexing them; patch the header last. 6. A crash leaves `.tmp`, never a half-written final file; `footer_offset == 0` marks incomplete files.
7. `tests/unit/test_mcol.cpp` (round trips, truncation, single-byte corruption). 8. Larger row groups amortise metadata but coarsen pruning. 9. `minicol info file.mcol` and look at per-group min/max. 10. Real formats add encodings, compression, checksums, pages.

## 2. Validity bitmaps and NULLs
1. One bit per row says whether the value exists. 2. Avoids sentinel values. 3. `common/validity_bitmap.hpp`. 4. 64-bit words, 1 = valid. 5. `null_count` via popcount.
6. Reading a NULL slot's placeholder as data; the writer zeroes those slots so files are deterministic. 7. `test_validity_bitmap.cpp`. 8. Checking validity per row is slower than skipping it when a column has no NULLs, so evaluators branch on `has_nulls()`. 9. Query `WHERE amount IS NULL`. 10. Production uses SIMD and Arrow-style layouts.

## 3. CSV import and inference
1. Turn text into typed columns. 2. Real data arrives as CSV. 3. `ingestion/`. 4. Per-column "could still be bool/int/float" flags. 5. Resolve in priority bool > int > float > string; an all-empty column becomes STRING.
6. Quoted newlines, embedded quotes, ragged rows (reported as `CsvError` with line numbers). 7. `test_csv.cpp`. 8. Inferring from the whole file costs a pass but avoids wrong guesses from a sample. 9. Import a CSV with `--schema` forcing a type. 10. Production imports handle dates, decimals, encodings, parallel parsing.

## 4. SQL front end
1. Text to a typed tree. 2. Errors should point at the problem. 3. `parser/`, `planner/binder.*`. 4. `Expr` tagged node. 5. Recursive descent with precedence levels OR < AND < NOT < comparison.
6. Unknown column, type mismatch, non-grouped select item: positioned `ParseError`/`BindError`. 7. `test_parser.cpp`, `test_binder.cpp`. 8. Hand-written parser is easy to read but grows by hand. 9. Try a malformed query and read the caret. 10. Production engines use generated or heavily tested grammars.

## 5. Logical plan and optimiser
1. A plan says *what* to compute; the optimiser rewrites it. 2. Less data read and processed. 3. `planner/logical_plan.*`, `optimizer/`. 4. A linear chain of nodes. 5. Push filter into scan, compute required columns, derive a prune predicate.
6. Remapping column indices after projection pushdown - a bug here silently returns wrong columns, which is why the equivalence matrix test runs every rule combination. 7. `test_binder.cpp`, `test_engine.cpp`. 8. Fixed rules versus a cost model. 9. `minicol explain` with and without `--no-optimize`. 10. Cost-based search, statistics, join reordering.

## 6. Row-group pruning
1. Skip data the footer proves irrelevant. 2. Cheapest I/O is none. 3. `optimizer/pruning.cpp`. 4. Min/max/null statistics. 5. Recursive "can this predicate be true here" with AND=any, OR=all.
6. NaN, all-NULL chunks, long strings: no stats, never skipped. 7. Boundary tests and a randomised pruned-vs-unpruned test. 8. Soundness (never skip a matching group) is more important than skipping many. 9. Query `order_id > 900000` and watch "skipped". 10. Production adds bloom filters, page indexes, zone maps.

## 7. Vectorised execution
1. Process a batch of values per call rather than one row. 2. Amortises call overhead; good cache use. 3. `execution/operators.*`, `expression_eval.*`. 4. `DataChunk` of up to 2048 rows. 5. Pull model: each `next()` asks its child for a chunk.
6. Three-valued logic bugs (NULL treated as false in NOT). 7. `test_eval_aggregate.cpp`, row-baseline agreement tests. 8. Batch size trades cache fit for per-batch overhead (see `BM_BatchSize`). 9. `--batch-size 64` vs `16384`. 10. Production uses SIMD, compiled expressions, selection vectors.

## 8. Hash aggregation
1. Group rows by key and accumulate. 2. GROUP BY. 3. `execution/aggregate_table.*`. 4. Hash map key -> accumulator vector. 5. Update per row, merge partial tables.
6. Integer overflow in SUM (raises). AVG must merge (sum, count). 7. aggregate tests plus DuckDB differential check. 8. A hash table per row group costs memory for high-cardinality keys. 9. Group by `customer_id`. 10. Production uses partitioned/radix aggregation and spilling.

## 9. Parallel execution
1. Run row groups on several threads. 2. Use more cores. 3. `concurrency/`, `execution/query_executor.cpp`. 4. Pool + futures. 5. One task per row group; merge in order.
6. A task throws: all futures are drained before rethrow. 7. `test_thread_pool.cpp`, TSan run, failure-propagation test. 8. Ordered merge gives determinism at the price of sequential merging. 9. `--threads 1/2/4`. 10. Production uses morsel-driven schedulers and NUMA awareness.

## 10. EXPLAIN / profiling
1. Show the plan and measured work. 2. You cannot optimise what you cannot see. 3. `profiling/`, `physical_plan.cpp`. 4. Per-operator rows out and self time. 5. NVI timing wrapper.
6. Misleading times with threads (summed CPU time). 7. profile accuracy test. 8. Timing overhead per call. 9. `minicol explain --analyze`. 10. Production engines add per-operator memory and I/O stats.
