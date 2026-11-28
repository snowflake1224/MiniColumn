# Execution engine

## Vectorised, pull-based operators

Operators implement `next(DataChunk&) -> bool` and exchange batches of up to **2048 rows** (`kBatchSize`, adjustable with `--batch-size`).
A non-virtual `next()` wrapper (NVI) times each operator for EXPLAIN ANALYZE and calls the virtual `do_next()`.

| operator | notes |
|---|---|
| `TableScan` | reads the requested column chunks of one row group, slices them into batches; applies the pushed filter |
| `Filter` | evaluates the predicate to a tri-state vector (0 false, 1 true, 2 unknown) and keeps TRUE rows |
| `Projection` | selects/reorders columns (and aggregate outputs) into the result layout |
| `HashAggregate` | builds an `AggregateTable` (keys -> mergeable accumulators) |
| `Sort`, `Limit` | materialising sort (stable; NULLs last); limit with early stop |
| `ChunkSource` | feeds already-computed chunks into the post pipeline |

Expression evaluation is column-at-a-time over a batch with typed fast loops and a validity check only when a column has NULLs. There is no SIMD
code and no JIT; any speed comes from avoiding per-row dispatch and from reading fewer bytes.

## Hash aggregation

`AggregateTable` maps a key (vector of `Value`) to accumulators: COUNT, SUM (int64 with overflow check, or double), MIN, MAX and AVG stored as `(sum, count)`.
Accumulators are **mergeable**, which is what makes per-row-group partial aggregation possible. AVG merges sums and counts, never averages of averages.

## Execution flow

1. Prune row groups with statistics (if enabled).
2. For each surviving row group, run one *fragment*: scan -> filter -> (partial aggregate or collect rows).
3. Merge fragment outputs **in row-group order**, then run the post pipeline (final aggregate merge, projection, sort, limit).

Because merging is in row-group order and each fragment is independent, results are the same for 1..N threads. Floating-point sums are added in the
same order, so they are bit-identical, not just close (tested by the thread/optimiser/batch-size equivalence matrix).

`SELECT ... LIMIT n` without aggregate or ORDER BY runs sequentially and stops as soon as n rows exist, so it does not scan the whole file.

## Row-at-a-time baseline

`--row-baseline` runs a deliberately simple executor that reads whole rows and evaluates the AST per row using `Value`. It exists as an independent second
implementation for differential tests and as the benchmark baseline. It is not a strawman built to be slow, but it is also not an optimised row engine
(see benchmarking.md).

## EXPLAIN / EXPLAIN ANALYZE

`EXPLAIN` prints the logical plan, the optimisations applied and why, the optimised plan and the physical plan. `EXPLAIN ANALYZE` executes the query and adds
rows out and self time per operator plus a summary: row groups considered/skipped, columns and bytes read, rows read/filtered/emitted.
With several threads the per-operator times for scan/filter/partial aggregate are **summed CPU time**, so they can exceed wall time; the output says so.
