#!/usr/bin/env python3
"""Differential correctness test: MiniColumn vs DuckDB on the same CSV.

For every query in benchmarks/workloads/queries.sql (plus extras below) the script runs
  * `minicol query ... --format csv` for several thread counts and optimiser settings, and
  * DuckDB over the same CSV,
and checks that the result multisets agree (floats within a relative tolerance, NULLs equal).
Queries with ORDER BY are additionally checked for order on the sort key.
DuckDB is used ONLY as an independent reference for correctness, not as a speed target.

    python3 scripts/compare_duckdb.py --csv sales.csv --minicol build/release/minicol
"""
import argparse
import csv
import io
import math
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import duckdb

ROOT = Path(__file__).resolve().parent.parent

# (sql, key_columns). key_columns=None: compare the full result as a multiset.
# key_columns=[i,...]: the query has ORDER BY ... LIMIT, where ties may legitimately pick different
# rows, so only those output columns are compared, in order.
EXTRA_QUERIES = [
    ("SELECT COUNT(*) FROM sales WHERE amount IS NULL", None),
    ("SELECT region, SUM(amount) AS total, COUNT(*) AS orders FROM sales WHERE amount > 100 GROUP BY region ORDER BY total DESC LIMIT 10", None),
    ("SELECT category, AVG(amount) AS avg_amount FROM sales WHERE quantity >= 3 AND cancelled = false GROUP BY category", None),
    ("SELECT region, category, COUNT(*), MIN(quantity), MAX(quantity) FROM sales GROUP BY region, category", None),
    ("SELECT COUNT(*), COUNT(amount), COUNT(cancelled), SUM(quantity), AVG(quantity) FROM sales", None),
    ("SELECT cancelled, COUNT(*) FROM sales GROUP BY cancelled", None),
    ("SELECT region FROM sales WHERE (amount > 1500 OR quantity = 10) AND NOT cancelled AND region <> 'north' ORDER BY region LIMIT 50", [0]),
    ("SELECT COUNT(*) FROM sales WHERE cancelled", None),
    ("SELECT COUNT(*) FROM sales WHERE order_id > 900000 AND amount < 50.5", None),
    ("SELECT MIN(region), MAX(category), MIN(amount), MAX(amount) FROM sales WHERE order_id >= 100 AND order_id < 20000", None),
    ("SELECT customer_id, COUNT(*) AS n FROM sales GROUP BY customer_id ORDER BY n DESC LIMIT 5", [1]),
    ("SELECT order_id, amount FROM sales WHERE amount IS NOT NULL ORDER BY amount DESC LIMIT 20", [1]),
    ("SELECT category, SUM(quantity) AS q FROM sales GROUP BY category ORDER BY q", [1]),
]


def load_queries(path: Path):
    text = path.read_text()
    text = re.sub(r"--[^\n]*", "", text)
    return [q.strip() for q in text.split(";") if q.strip()]


def parse_cell(s: str):
    if s == "":
        return None
    if s in ("true", "false"):  # BOOLEAN columns are printed as text; DuckDB returns Python bools
        return s == "true"
    try:
        return int(s)
    except ValueError:
        pass
    try:
        return float(s)
    except ValueError:
        return s


def run_minicol(binary, mcol, sql, extra):
    p = subprocess.run([binary, "query", str(mcol), sql, "--format", "csv", *extra],
                       capture_output=True, text=True)
    if p.returncode != 0:
        raise RuntimeError(f"minicol failed ({p.returncode}): {p.stderr.strip()}\nSQL: {sql}")
    rows = list(csv.reader(io.StringIO(p.stdout)))
    return [[parse_cell(c) for c in r] for r in rows[1:]]


def norm(v):
    if isinstance(v, bool):
        return int(v)
    if isinstance(v, (int, float)) and v is not None:
        return float(v)
    return v


def key(row):
    return tuple((0, "") if v is None else (1, v) if isinstance(v, str) else (2, round(norm(v), 6)) for v in row)


def values_match(a, b, rel=1e-9):
    if a is None or b is None:
        return a is None and b is None
    if isinstance(a, str) or isinstance(b, str):
        return a == b
    a, b = norm(a), norm(b)
    return math.isclose(a, b, rel_tol=rel, abs_tol=1e-9)


def compare(mine, ref, key_cols):
    """None if equal. key_cols None: multiset compare of whole rows; else ordered compare of those columns."""
    if len(mine) != len(ref):
        return f"row count differs: minicol={len(mine)} duckdb={len(ref)}"
    if key_cols is None:
        mine, ref = sorted(mine, key=key), sorted(ref, key=key)
        key_cols = range(len(mine[0])) if mine else []
    for i, (a, b) in enumerate(zip(mine, ref)):
        for c in key_cols:
            if not values_match(a[c], b[c]):
                return f"row {i} col {c}: minicol={a[c]!r} duckdb={b[c]!r}"
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--csv", required=True)
    ap.add_argument("--minicol", default=str(ROOT / "build/release/minicol"))
    ap.add_argument("--queries", default=str(ROOT / "benchmarks/workloads/queries.sql"))
    args = ap.parse_args()

    queries = [(q, None) for q in load_queries(Path(args.queries))] + EXTRA_QUERIES
    con = duckdb.connect()
    con.execute("SET default_null_order='nulls_last'")
    con.execute(f"CREATE TABLE sales AS SELECT * FROM read_csv_auto('{args.csv}', header=true, "
                "types={'order_id':'BIGINT','customer_id':'BIGINT','region':'VARCHAR','category':'VARCHAR',"
                "'amount':'DOUBLE','quantity':'BIGINT','cancelled':'BOOLEAN'})")

    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        mcol = Path(tmp) / "sales.mcol"
        subprocess.run([args.minicol, "import", args.csv, "--output", str(mcol),
                        "--row-group-size", "16384"], check=True, capture_output=True)
        configs = [["--threads", "1"], ["--threads", "4"], ["--threads", "3", "--no-optimize"],
                   ["--threads", "1", "--row-baseline", "--no-optimize"]]
        for sql, key_cols in queries:
            ref = [list(r) for r in con.execute(sql).fetchall()]
            for extra in configs:
                try:
                    mine = run_minicol(args.minicol, mcol, sql, extra)
                except RuntimeError as e:
                    print(f"FAIL  {sql}\n      {e}")
                    failures += 1
                    continue
                err = compare(mine, ref, key_cols)
                if err:
                    failures += 1
                    print(f"FAIL  {sql}\n      config {' '.join(extra)}: {err}")
                else:
                    print(f"ok    [{' '.join(extra):40}] {sql[:90]}")
    total = len(queries) * len(configs)
    print(f"\n{total - failures}/{total} query/config combinations match DuckDB")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
