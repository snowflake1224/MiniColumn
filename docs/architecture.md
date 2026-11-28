# Architecture

```
SQL text
  -> Lexer -> Parser (recursive descent) -> AST            src/parser
  -> Binder (names, types, aggregate rules)  -> BoundQuery  src/planner
  -> Logical plan (linear chain)                           src/planner
  -> Optimiser (3 rules)                                   src/optimizer
  -> Physical plan (fragments + post pipeline)             src/execution
  -> Executor (ThreadPool, row-group tasks, merge)         src/execution, src/concurrency
  -> QueryResult -> table / csv / json                     src/execution
                    ^
MCOL reader <-------+   CSV importer / generator -> MCOL writer
```

## Modules

| directory | responsibility |
|---|---|
| `common` | `DataType`, `Value`, `ValidityBitmap`, `ColumnVector`, `DataChunk` (2048-row batches), `Schema`, errors |
| `ingestion` | RFC-4180-style CSV reader, schema inference, import to MCOL |
| `storage` | MCOL writer/reader, chunk codec, byte I/O with bounds checks |
| `parser` | lexer, AST, recursive-descent parser with positioned errors |
| `planner` | binder and the logical plan |
| `optimizer` | predicate pushdown, projection pushdown, row-group pruning |
| `execution` | expression evaluator, hash aggregation, operators, physical plan, executor |
| `concurrency` | `ThreadPool` |
| `profiling` | stopwatch and per-operator/query profiles for EXPLAIN ANALYZE |
| `benchmark` | deterministic dataset generator and the benchmark harness |
| `engine` | `Engine::{prepare, execute, explain}` facade used by the CLI and tests |

## Key design decisions

* **The AST is a tagged node, not a class hierarchy.** One `Expr` struct with a kind tag keeps clone/equals/print
  in one place and makes optimiser rewrites easy to test.
* **The logical plan is a linear chain** (Scan, Filter, Aggregate, Projection, Sort, Limit). That matches the supported
  SQL (single table, no joins/subqueries) and avoids a general tree rewriter. See limitations.
* **Parallelism is per row group.** Each fragment task scans one row group, filters, and builds a *local* partial
  aggregate; partials are merged in row-group order on the calling thread. There are no shared mutable structures
  during the scan, so there is no locking on the hot path, and results are identical for every thread count.
* **Correctness before speed**: a row-at-a-time baseline executor exists purely as a second implementation to test
  against and to benchmark against.
