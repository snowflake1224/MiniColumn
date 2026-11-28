# MCOL file format (version 1)

MCOL is a small **educational** columnar format designed for this project. It is **not Parquet** and is not
compatible with Parquet or any other format. It borrows the same ideas: row groups, per-column chunks,
validity bitmaps, and footer statistics.

All integers are **little-endian**. Doubles are IEEE-754 binary64, little-endian.

## File layout

```
+-------------------------------+
| fixed header (32 bytes)       |
| schema (variable)             |
+-------------------------------+
| row group 0: chunk col0 .. colN-1 |
| row group 1: ...                  |
+-------------------------------+
| footer (variable)             |
| trailer magic "MEND" (4)      |
+-------------------------------+
```

### Header

| field | bytes | notes |
|---|---|---|
| magic | 4 | `MCOL` |
| version | 4 | `1` |
| column_count | 4 | 1..65535 |
| row_group_count | 4 | patched when the file is finished |
| footer_offset | 8 | absolute offset of the footer; **0 means the file is incomplete** |
| footer_length | 8 | footer bytes, excluding the trailer magic |

Immediately after the 32 bytes, for each column: `name_len u32`, `name bytes` (max 4096), `type u8`.
Type tags: 1 INT64, 2 FLOAT64, 3 BOOLEAN, 4 STRING.

### Column chunk

One chunk per (row group, column). Chunks are written column by column within a row group.

| field | bytes |
|---|---|
| type tag | 1 |
| row_count | 8 |
| validity_length | 8 (must equal ceil(rows/8)) |
| validity bitmap | validity_length; bit *i* of byte *k* is row 8k+i, **1 = valid, 0 = NULL** |
| values | by type, below |

* INT64 / FLOAT64: `rows * 8` bytes. NULL slots are written as zero so output is deterministic.
* BOOLEAN: `rows` bytes, each 0 or 1 (NULL slots 0).
* STRING: `data_length u64`, then `(rows+1)` `u32` offsets (offset[0] = 0; NULL rows are zero length), then the
  concatenated UTF-8 bytes. A single chunk's string data must be below 4 GiB.

There is no compression and no dictionary encoding.

### Footer

`"MFTR"` then, for each row group: `row_count u64`, and for each column:
`type u8, offset u64, length u64, null_count u64, has_stats u8`, and if `has_stats == 1` the min then the max
encoded as: INT64 `i64`, FLOAT64 `f64`, BOOLEAN `u8`, STRING `len u32 + bytes`.

`has_stats` is 0 when the chunk is all NULL, a float chunk contains NaN, or a string min/max is longer than
1024 bytes. **Readers must assume nothing about such chunks, so pruning never skips them.**

## Integrity and failure behaviour

* The writer writes to `<path>.tmp` and `rename`s on success, so a reader sees either the old file or a complete new one.
  The file is removed on error.
* The reader validates magic, version, `footer_offset != 0`, trailer magic, that every chunk lies inside the file,
  type tags against the schema, row counts against the footer, and the validity length. Violations raise `FormatError`;
  the reader does not crash or read out of bounds on a corrupt file (covered by corruption tests).
* Only the footer and the chunks of requested columns are read; a query never reads other columns' chunks.
* Whole-file checksums are **not** implemented.

## Versioning

`version` is checked exactly; any other value is rejected. There is no forward/backward compatibility story yet.
