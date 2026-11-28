#!/usr/bin/env python3
"""Plot benchmarks/results/results.csv (written by `minicol benchmark`) into PNG charts.

One chart per comparison: grouped bars of MEDIAN wall-clock milliseconds per query, one bar per
variant, every bar labelled with its value (so colour is never the only encoding).

    python3 scripts/plot_benchmarks.py --csv benchmarks/results/results.csv --out benchmarks/results
"""
import argparse
import csv
from collections import OrderedDict
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

PALETTE = ["#2a78d6", "#eb6834", "#1baf7a", "#eda100"]  # validated categorical slots 1-4
INK, MUTED, GRID, SURFACE = "#0b0b0b", "#52514e", "#e4e3df", "#fcfcfb"
TITLES = {
    "row_vs_columnar": "Row-at-a-time baseline vs vectorised columnar (1 thread)",
    "threads": "Parallel row-group scans: thread scaling",
    "optimizer": "Optimiser rules (1 thread)",
    "projection": "Projection pushdown: all columns vs required columns (1 thread)",
    "pruning": "Row-group pruning on a clustered column (1 thread)",
}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--csv", default="benchmarks/results/results.csv")
    ap.add_argument("--out", default="benchmarks/results")
    args = ap.parse_args()

    groups = OrderedDict()
    meta = {}
    with open(args.csv, newline="") as f:
        for r in csv.DictReader(f):
            g = groups.setdefault(r["comparison"], OrderedDict())
            g.setdefault(r["variant"], OrderedDict())[r["query_id"]] = float(r["median_ms"])
            meta = r
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)

    for name, variants in groups.items():
        queries = list(next(iter(variants.values())).keys())
        n = len(variants)
        width = 0.8 / n
        fig, ax = plt.subplots(figsize=(9, 4.6), facecolor=SURFACE)
        ax.set_facecolor(SURFACE)
        for i, (variant, vals) in enumerate(variants.items()):
            xs = [q + (i - (n - 1) / 2) * width for q in range(len(queries))]
            hs = [vals[q] for q in queries]
            bars = ax.bar(xs, hs, width * 0.92, label=variant.replace("_", " "), color=PALETTE[i % 4])
            for b, h in zip(bars, hs):
                ax.text(b.get_x() + b.get_width() / 2, h, f"{h:.0f}" if h >= 10 else f"{h:.1f}",
                        ha="center", va="bottom", fontsize=7.5, color=INK)
        ax.set_xticks(range(len(queries)))
        ax.set_xticklabels(queries, color=INK)
        ax.set_ylabel("median time (ms, lower is better)", color=MUTED)
        ax.set_title(TITLES.get(name, name), loc="left", fontsize=11, color=INK, pad=28)
        ax.yaxis.grid(True, color=GRID, linewidth=0.8)
        ax.set_axisbelow(True)
        for s in ("top", "right", "left"):
            ax.spines[s].set_visible(False)
        ax.spines["bottom"].set_color(GRID)
        ax.tick_params(colors=MUTED, length=0)
        ax.legend(frameon=False, fontsize=8, labelcolor=INK, loc="lower left", bbox_to_anchor=(0, 1.0), ncol=n)
        fig.text(0.01, 0.01, f"{int(meta['dataset_rows']):,} rows, median of {meta['repetitions']} runs",
                 fontsize=7.5, color=MUTED)
        fig.tight_layout(rect=(0, 0.03, 1, 1))
        fig.savefig(out / f"{name}.png", dpi=150)
        plt.close(fig)
        print("wrote", out / f"{name}.png")


if __name__ == "__main__":
    main()
