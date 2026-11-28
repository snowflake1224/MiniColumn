#!/usr/bin/env python3
"""Generate a deterministic synthetic sales CSV (standard library only).

Same schema and distributions as `minicol generate`, but written as CSV so it can be fed to
both `minicol import` and DuckDB. The data is NOT byte-identical to the C++ generator (different
PRNG); it only has the same shape.

    python3 scripts/generate_dataset.py --rows 1000000 --output sales.csv --seed 42
"""
import argparse
import csv
import random

REGIONS = ["north", "south", "east", "west", "central", "overseas"]
REGION_W = [0.25, 0.22, 0.22, 0.20, 0.08, 0.03]
CATEGORIES = ["electronics", "grocery", "clothing", "home", "toys", "books", "sports", "beauty"]
CATEGORY_W = [0.18, 0.22, 0.18, 0.14, 0.10, 0.08, 0.06, 0.04]


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--rows", type=int, default=1_000_000)
    ap.add_argument("--output", default="sales.csv")
    ap.add_argument("--seed", type=int, default=42)
    args = ap.parse_args()

    rng = random.Random(args.seed)
    customers = max(1, args.rows // 20)
    with open(args.output, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["order_id", "customer_id", "region", "category", "amount", "quantity", "cancelled"])
        for i in range(1, args.rows + 1):
            region = rng.choices(REGIONS, REGION_W)[0]
            category = rng.choices(CATEGORIES, CATEGORY_W)[0]
            u = rng.random()
            amount = "" if rng.random() < 0.02 else f"{5 + 1995 * u ** 3:.2f}"
            quantity = "" if rng.random() < 0.01 else rng.randint(1, 10)
            c = rng.random()
            cancelled = "" if c < 0.005 else ("true" if c < 0.085 else "false")
            w.writerow([i, rng.randint(1, customers), region, category, amount, quantity, cancelled])
    print(f"wrote {args.rows} rows to {args.output}")


if __name__ == "__main__":
    main()
