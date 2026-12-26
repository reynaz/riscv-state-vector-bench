#!/usr/bin/env python3
"""Plot the round B summary: speedup of the variants, thread scaling, and a Markdown table.

Usage: python3 round_b_circuit_sim/tools/plot_round_b.py <summary_round_b.csv> <output directory>
"""
import csv
import sys
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

CIRCUITS = {"qft": "QFT", "random": "Random", "grover": "Grover"}
CONFIGS = [(1, "spread"), (2, "close"), (2, "spread"), (4, "close"), (4, "spread"), (8, "spread")]
THREADS = [1, 2, 4, 8]
VARIANTS = {  # variant: (label, colour)
    "B13": ("Blocking 64 KB (B13)", "#2a6fdb"),
    "B14": ("Blocking 128 KB (B14)", "#7fa8ec"),
    "R": ("Remapping (R)", "#e07b39"),
    "B13R": ("B13 + remapping", "#5a9e5a"),
}


def load_summary(path):
    with open(path, newline="") as file:
        return {(row["circuit"], int(row["threads"]), row["binding"], row["variant"]): row
                for row in csv.DictReader(file) if row["n"] == "20" and row["layout"] == "aos"}


def save(figure, output_dir, name):
    figure.tight_layout()
    for extension in ("png", "pdf"):
        figure.savefig(output_dir / f"{name}.{extension}", dpi=200)
    plt.close(figure)


def plot_speedup(summary, output_dir):
    figure, axes = plt.subplots(1, 3, figsize=(15, 4.6), sharey=True)
    width = 0.2
    for axis, (circuit, title) in zip(axes, CIRCUITS.items()):
        for i, (variant, (label, color)) in enumerate(VARIANTS.items()):
            speedups = [float(summary[circuit, threads, binding, variant]["speedup_vs_base"])
                        for threads, binding in CONFIGS]
            positions = [j + (i - 1.5) * width for j in range(len(CONFIGS))]
            axis.bar(positions, speedups, width, color=color, label=label)
            if variant == "B13":
                for x, y in zip(positions, speedups):
                    axis.text(x, y + 0.01, f"{y:.2f}", ha="center", va="bottom", fontsize=7)
        axis.axhline(1.0, color="k", lw=0.8, ls="--")
        axis.set_xticks(range(len(CONFIGS)), [f"{t}t\n{binding}" for t, binding in CONFIGS])
        axis.set_title(f"{title} (n=20, AoS)")
        axis.set_ylim(0.8, 1.8)
    axes[0].set_ylabel("Speedup over the baseline")
    axes[0].legend(loc="upper left", frameon=False, fontsize=8)
    figure.suptitle("Speedup of the variants (SpacemiT K1, median time)", fontsize=11)
    save(figure, output_dir, "round_b_speedup")


def plot_scaling(summary, output_dir):
    figure, axes = plt.subplots(1, 3, figsize=(15, 4.4), sharey=True)
    styles = [("base", "Baseline", "k", "-o"), ("B13", *VARIANTS["B13"], "-s"),
              ("B14", *VARIANTS["B14"], "-^")]
    for axis, (circuit, title) in zip(axes, CIRCUITS.items()):
        axis.plot(THREADS, THREADS, color="#999", ls=":", label="Ideal (linear)")
        for variant, label, color, style in styles:
            times = [float(summary[circuit, t, "spread", variant]["median_ms"]) for t in THREADS]
            scaling = [times[0] / time for time in times]
            axis.plot(THREADS, scaling, style, color=color, label=label)
            axis.annotate(f"{scaling[-1]:.1f}x", (8, scaling[-1]), textcoords="offset points",
                          xytext=(6, 0), va="center", fontsize=8)
        axis.set_xticks(THREADS)
        axis.set_xlabel("Threads (spread)")
        axis.set_title(f"{title} (n=20)")
    axes[0].set_ylabel("Speedup over 1 thread of the same variant")
    axes[0].legend(frameon=False, fontsize=8, loc="upper left")
    figure.suptitle("Thread scaling with and without cache blocking", fontsize=11)
    save(figure, output_dir, "round_b_thread_scaling")


def write_table(summary, output_dir):
    header = ["Circuit", "Threads", "Base (ms)", *VARIANTS]
    lines = ["| " + " | ".join(header) + " |", "|" + "---|" * len(header)]
    for circuit, title in CIRCUITS.items():
        for threads, binding in CONFIGS:
            base = summary[circuit, threads, binding, "base"]
            cells = [title, f"{threads} {binding}", f"{float(base['median_ms']):.0f}"]
            for variant in VARIANTS:
                row = summary[circuit, threads, binding, variant]
                cells.append(f"{float(row['median_ms']):.0f} ms ({float(row['speedup_vs_base']):.2f}x)")
            lines.append("| " + " | ".join(cells) + " |")
    (output_dir / "round_b_table_n20.md").write_text("\n".join(lines) + "\n")


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    summary = load_summary(sys.argv[1])
    output_dir = Path(sys.argv[2])
    output_dir.mkdir(parents=True, exist_ok=True)
    plt.rcParams.update({"font.size": 10, "axes.spines.top": False, "axes.spines.right": False})
    plot_speedup(summary, output_dir)
    plot_scaling(summary, output_dir)
    write_table(summary, output_dir)


if __name__ == "__main__":
    main()
