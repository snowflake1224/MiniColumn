# Query processing

## Supported SQL

```
[EXPLAIN [ANALYZE]]
SELECT <* | expr [AS alias], ...>
FROM <table>
[WHERE <predicate>]
[GROUP BY col [, col ...]]
[ORDER BY <selected column or aggregate> [ASC|DESC]]
[LIMIT n]
```

* Expressions: literals (int, float with optional exponent, string, TRUE/FALSE, NULL; a leading `-` on numeric literals), column refs, comparisons
  (`= <> != < <= > >=`), `AND OR NOT`, `IS [NOT] NULL`, parentheses. **There is no arithmetic** (`+ - * /` between expressions) in this version.
* Aggregates: `COUNT(*)`, `COUNT(col)`, `SUM`, `AVG`, `MIN`, `MAX`.
* Not supported: joins, subqueries, `HAVING`, `DISTINCT`, window functions, `LIKE`, `IN`, `BETWEEN`, arithmetic, multiple ORDER BY keys,
  `OFFSET`, functions other than the aggregates. These raise a positioned `ParseError` or `BindError`.
* The table name after `FROM` is **not** validated against the file; a query runs against the one MCOL file given.
* `SELECT *` works only in non-aggregate queries.

## Pipeline

1. **Lexer/Parser** build an `Expr`/`SelectStmt` AST. Errors carry a byte position; the CLI prints a caret.
2. **Binder** resolves columns case-insensitively, type-checks (`types_comparable`), enforces that a non-aggregate select
   item in an aggregate query is a GROUP BY column, and validates ORDER BY (a selected column/alias or aggregate).
3. **Logical plan**: `Scan -> Filter -> Aggregate -> Projection -> Sort -> Limit` (absent nodes omitted).
4. **Optimiser** (each rule can be switched off through `OptimizerOptions`, which the benchmarks use):
   * *Predicate pushdown*: the Filter is evaluated inside the Scan, per batch.
   * *Projection pushdown*: the Scan reads only columns referenced anywhere above it; remaining expressions are remapped to the narrowed scan schema.
   * *Row-group pruning*: the WHERE predicate is checked against footer min/max/null statistics and row groups that cannot match are never read. This needs only the predicate, not pushdown.
5. **Physical plan**: `Fragment`s (the per-row-group part: scan, filter, partial aggregate) and a `PostPipeline` (final merge, projection, sort, limit).

## Pruning soundness

`can_skip_row_group` returns true only when it can *prove* no row matches:

* `col op literal` is compared against min/max (with exact int64-vs-double comparison); an all-NULL chunk is skipped for a comparison because NULL never satisfies it.
* `AND`: skip if **any** side can be skipped. `OR`: skip only if **all** sides can. `NOT` and anything else: not analysed, never skipped.
* Chunks with `has_stats == false` are never skipped.

A randomised test compares pruned and unpruned results over generated data and predicates.

## NULL semantics

SQL three-valued logic: comparisons with NULL are unknown; `AND`/`OR` follow the standard truth tables; WHERE keeps only rows
that are TRUE. Aggregates ignore NULLs (`COUNT(*)` counts rows); `SUM/AVG/MIN/MAX` of no non-NULL values is NULL; `COUNT` is 0.
A global aggregate over empty input returns one row; `GROUP BY` over empty input returns none. Integer `SUM` overflow raises an `ExecutionError`
rather than wrapping. ORDER BY puts NULLs last in both directions. A floating-point NaN sorts after every number in ASC order
and before them in DESC order, but always ahead of NULLs, so the comparator stays a strict weak ordering.

## Comparisons of mixed int/double

`compare_int_double` compares exactly (no lossy conversion of large int64 to double); there is a fast path when |int| <= 2^53.
