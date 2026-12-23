# Interview questions

Answers reflect what this repository actually does. Where a claim depends on a measurement, it refers to `benchmarks/results/summary.md`.

## Storage format (10)

**1. Why store data by column?**  
Analytical queries read few columns and aggregate many rows; contiguous same-type values mean less I/O, better cache use and simple tight loops. MCOL stores one chunk per column per row group. Projection pushdown shows 53.6 MB -> 17.1 MB read for Q1.

**2. What is a row group and why 65,536 rows?**  
A horizontal slice of rows with its own column chunks and statistics; the unit of pruning and of parallel work. 65,536 is the default (`kDefaultRowGroupSize`), a compromise: smaller groups prune more precisely, larger ones cost less metadata and give more work per task. It is configurable.

**3. How are NULLs stored?**  
A per-chunk validity bitmap, LSB-first within each byte, 1 = valid. NULL slots in value arrays are written as zero so output bytes are deterministic.

**4. How are strings stored?**  
`data_length u64`, then rows+1 u32 offsets, then concatenated bytes. NULL rows have zero length. A chunk's string data must stay below 4 GiB.

**5. Why is the footer at the end?**  
The writer does not know offsets/statistics until the chunks are written. It writes the footer last and patches the header's footer offset; offset 0 marks an incomplete file.

**6. How do you avoid a half-written file?**  
Write to `<path>.tmp` and `rename` when done (atomic on POSIX); delete the temp file on any error.

**7. What happens on a corrupt file?**  
The reader validates magic, version, offsets within the file, type tags, row counts and validity lengths and throws `FormatError`. Tests truncate at every length and corrupt single bytes. There are no checksums, so corruption inside value bytes is not detected.

**8. Why are integers explicitly little-endian?**  
A portable file shouldn't depend on host byte order; `ByteWriter/Reader` encode explicitly and a test checks the header bytes.

**9. Is MCOL Parquet-compatible?**  
No. It borrows ideas (row groups, chunks, footer statistics) but is a much simpler educational format with no encodings or compression.

**10. What would you add first to the format?**  
Dictionary encoding for low-cardinality strings plus checksums; then compression.

## SQL and planning (10)

**11. Why recursive descent?**  
The grammar is small; recursive descent is easy to read, gives good error positions, and precedence is encoded in call structure.

**12. How do you handle operator precedence?**  
Parse functions per level: OR, AND, NOT, comparison, primary. Each calls the next-tighter level.

**13. What does the binder do?**  
Resolves column names case-insensitively, checks types, enforces that non-aggregate select items in aggregate queries are GROUP BY columns, and validates ORDER BY. Failures are positioned errors.

**14. Why a tagged-node AST instead of virtual classes?**  
One struct makes clone/equals/print and optimiser rewrites uniform and easy to test; fewer allocations and no visitor boilerplate.

**15. Why is the plan a linear chain?**  
The SQL subset has no joins or subqueries, so every plan is Scan->Filter->Aggregate->Projection->Sort->Limit. A tree would be needed once joins exist.

**16. What is predicate pushdown here?**  
The Filter's predicate is moved into the Scan and evaluated per batch there. Alone it showed ~no speed-up in the benchmark; it is mainly needed so the same predicate can drive pruning and avoid a separate pass.

**17. What is projection pushdown?**  
Compute the set of columns referenced anywhere in the plan and read only those; expressions above the scan are remapped to the narrowed column indices.

**18. Does pruning require pushdown?**  
No, it only needs the WHERE predicate; the optimiser derives a `prune_predicate` independently.

**19. How do you test the optimiser is correct?**  
An equivalence matrix runs queries across all rule subsets x thread counts x batch sizes and requires identical results, plus a row-baseline cross-check and DuckDB differential tests.

**20. What SQL is unsupported?**  
Joins, subqueries, HAVING, DISTINCT, LIKE/IN/BETWEEN, arithmetic, OFFSET, multi-key ORDER BY. See limitations-and-roadmap.md.

## Execution engine (10)

**21. What does vectorised mean here?**  
Operators pass batches of up to 2048 rows and evaluators loop over columns. It reduces per-row virtual-call overhead; it is not SIMD.

**22. Why pull-based?**  
Simple control flow: the consumer calls `next()`; LIMIT can stop pulling early.

**23. How is three-valued logic implemented?**  
Predicates evaluate to a uint8 vector (0 false, 1 true, 2 unknown); AND/OR/NOT follow SQL truth tables and WHERE keeps only 1.

**24. How does a hash aggregation work?**  
A hash table from key to accumulators; rows update accumulators; per-row-group tables are merged. COUNT, SUM, MIN, MAX merge directly; AVG keeps (sum, count).

**25. How do you compare an int64 with a double correctly?**  
`compare_int_double` is exact; it avoids converting large int64 (>2^53) to double lossily, with a fast path below 2^53.

**26. What happens on SUM overflow?**  
It raises `ExecutionError` rather than wrapping or silently switching types.

**27. How does ORDER BY treat NULLs?**  
NULLs sort last in both ASC and DESC; the sort is stable. NaN is treated as larger than every number, which keeps the comparator a valid strict weak ordering.

**28. Why does LIMIT without ORDER BY run single-threaded?**  
To stop as soon as enough rows are produced without scanning the rest; with ORDER BY or aggregation all rows are needed anyway.

**29. Why have a row-at-a-time baseline?**  
As a second, independent implementation for differential testing and as an honest comparison point for the benchmark; its ~2-3x gap is specific to this implementation.

**30. What does EXPLAIN ANALYZE show?**  
Logical plan, applied optimisations, optimised plan, physical plan with rows out and self time per operator, and a summary (row groups skipped, bytes read, rows filtered). Multi-thread scan time is summed CPU time.

## Concurrency (10)

**31. How is parallelism organised?**  
One task per surviving row group on a ThreadPool; each builds a local partial result; the caller merges in row-group order.

**32. Why no locks around aggregation?**  
Each task owns its table; merging happens on one thread, so no shared mutable state during the scan.

**33. Why is the output deterministic across thread counts?**  
Merge order is fixed (row-group order), so even floating-point sums are added in the same order.

**34. How does the pool work?**  
Workers wait on a condition variable for a mutex-protected FIFO queue; `submit` returns a future via a `packaged_task` held in a `shared_ptr`.

**35. Why shared_ptr around packaged_task?**  
`std::function` requires copyable callables and `packaged_task` is move-only.

**36. How are exceptions handled?**  
They are stored in the future and rethrown by `get()`. The executor waits for all futures, then rethrows the first error, so no task outlives its data.

**37. What does shutdown do?**  
Stops accepting new tasks, runs queued tasks to completion, then joins; submit after shutdown throws.

**38. What did TSan show?**  
The test suite ran clean under ThreadSanitizer. That covers executed paths only; it is not a proof of race freedom.

**39. Why did 4 threads not beat 2 in the benchmark?**  
The benchmark machine has 2 hardware threads, so extra threads oversubscribe; the results say nothing about larger machines.

**40. What limits scaling?**  
Sequential merge/sort, memory bandwidth, row-group granularity (a one-group file cannot parallelise) and unbalanced groups.

## Benchmarking and testing (5)

**41. How did you benchmark?**  
Median of 5 repetitions after 1 warm-up on a 1M-row deterministic dataset, five comparisons, results saved as CSV/markdown. Caveats are documented (2 cores, page cache, small sample).

**42. What did pruning achieve?**  
On the clustered `order_id` column: 13/16 and 14/16 row groups skipped, ~5x faster on those queries.

**43. How do you know results are right?**  
Unit/integration tests (196 at the time of writing), a row-baseline cross-check, an equivalence matrix, randomised pruning tests and a DuckDB differential script (80/80 query/config matches on a 1M-row CSV).

**44. What does the DuckDB comparison prove?**  
Agreement on results for the tested queries; it is not a speed comparison and covers only the queries in the script.

**45. Which sanitizers were used?**  
ASan+UBSan and TSan builds were run locally over the full test suite. The GitHub Actions workflow runs the same configurations but has not been executed yet.
