# Limitations and roadmap

## Limitations (current behaviour)

* **Single table, single machine, read-only.** No joins, subqueries, HAVING, DISTINCT, LIKE/IN/BETWEEN, arithmetic expressions, OFFSET, or window functions. One ORDER BY key.
* **Four types only**: INT64, FLOAT64, BOOLEAN, STRING. No dates/timestamps/decimals. CSV values that don't parse as one of these types are inferred as STRING (or rejected when a schema is forced).
* **MCOL has no compression, encodings, checksums, or schema evolution**, and no compatibility with Parquet. Reads are whole column chunks, with no page-level skipping.
* **Statistics** exist only per row group per column (min/max/null count). No bloom filters, no histograms. Pruning only helps when data is clustered by the filtered column.
* **No cost-based optimisation**: three fixed rules. No join ordering because there are no joins.
* **Memory**: sort and aggregation are fully in memory; there is no spilling. A high-cardinality GROUP BY or a large ORDER BY uses memory proportional to the data. Merging partial aggregates is sequential.
* **Parallelism is per row group**: a file with one row group cannot be parallelised.
* **The FROM table name is not validated**; there is no catalog.
* **Integer SUM overflow is an error**, not a widening to a larger type.
* Not hardened against adversarial input beyond bounds checks and corruption tests; it is not a production system and has not been fuzzed beyond the single-byte corruption test.
* CI workflow (`.github/workflows/ci.yml`) was written but **has not been run on GitHub**; local equivalents (GCC Release/Debug+ASan/UBSan/TSan) were run.
* `clang-tidy` is configured (`.clang-tidy`) but a full clean run has not been verified.

## Roadmap (ideas, not implemented)

1. Arithmetic in expressions, IN/BETWEEN/LIKE, HAVING, DISTINCT.
2. Dictionary encoding for low-cardinality strings (e.g. `region`) and simple RLE.
3. Parallel merge of partial aggregates; a morsel-style scheduler smaller than a row group.
4. Late materialisation and selection vectors rather than copying survivors.
5. Hash join (single equi-join) with build/probe pipelines.
6. File checksums and a fuzzing harness for the reader and parser.
