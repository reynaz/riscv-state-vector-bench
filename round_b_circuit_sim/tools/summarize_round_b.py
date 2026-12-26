#!/usr/bin/env python3
"""Summarise the results of run_round_b.sh: median time and speedup of every variant.

Usage: python3 round_b_circuit_sim/tools/summarize_round_b.py <results/date directory> [n ...]
Writes summary_round_b.csv into the same directory.
"""
import argparse
import csv
import re
import statistics
from collections import defaultdict
from pathlib import Path

VARIANTS = ["base", "B13", "B14", "R", "B13R"]
FILE_PATTERN = re.compile(r"round_b_(\w+?)_n(\d+)_(\d+)t_(spread|close)_(\w+?)_(aos|soa)_\d+\.csv")
HEADER = ["circuit", "n", "threads", "binding", "layout", "variant", "median_ms", "ms_per_gate",
          "speedup_vs_base", "repeat_spread_pct", "full_passes"]


def load_results(directory, sizes):
    """Return {(circuit, n, threads, binding, layout): {variant: rows of the CSV file}}."""
    results = defaultdict(dict)
    for path in sorted(directory.glob("round_b_*.csv")):
        match = FILE_PATTERN.fullmatch(path.name)
        if not match:
            continue
        circuit, n, threads, binding, variant, layout = match.groups()
        if sizes and int(n) not in sizes:
            continue
        with path.open(newline="") as file:
            rows = list(csv.DictReader(file))
        if not rows:
            print(f"EMPTY: {path}")
            continue
        results[circuit, int(n), int(threads), binding, layout][variant] = rows
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("directory", type=Path)
    parser.add_argument("n", type=int, nargs="*", help="only these sizes (default: all)")
    args = parser.parse_args()

    output = args.directory / "summary_round_b.csv"
    results = load_results(args.directory, set(args.n))
    with output.open("w", newline="") as file:
        writer = csv.writer(file, lineterminator="\n")
        writer.writerow(HEADER)
        for key, variants in sorted(results.items()):
            times = {name: [float(row["time_ms"]) for row in rows] for name, rows in variants.items()}
            base_ms = statistics.median(times["base"]) if "base" in times else float("nan")
            cells = []
            for name in (v for v in VARIANTS if v in variants):
                median_ms = statistics.median(times[name])
                speedup = base_ms / median_ms
                spread_pct = (max(times[name]) / min(times[name]) - 1) * 100
                first_row = variants[name][0]
                writer.writerow([*key, name, f"{median_ms:.1f}",
                                 f"{median_ms / int(first_row['gates']):.3f}", f"{speedup:.3f}",
                                 f"{spread_pct:.1f}", first_row["full_passes"]])
                cells.append(f"{name}: {median_ms:.0f} ms {speedup:.2f}x")
            circuit, n, threads, binding, layout = key
            print(f"{circuit:7s} n={n} {threads}t {binding:6s} {layout} | " + " | ".join(cells))
    print(f"saved: {output}")


if __name__ == "__main__":
    main()
