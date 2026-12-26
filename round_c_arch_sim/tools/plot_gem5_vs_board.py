#!/usr/bin/env python3
"""Compare the slowdown per target qubit on the board with eight gem5 prefetcher configurations.

Usage: python3 round_c_arch_sim/tools/plot_gem5_vs_board.py <output directory>
Reads results/board_vs_gem5.csv and results/gem5_n20_summary.csv.
"""
import csv
import re
import sys
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

RESULTS_DIR = Path(__file__).resolve().parent.parent / "results"
MAX_QUBIT = 11
GREY = "#c8c8c8"
HIGHLIGHTED = {  # "L1+L2 prefetcher": (colour, label)
    "none+none": ("#8a8a8a", "gem5: no prefetcher"),
    "none+stride": ("#f47230", "gem5: L2 stride"),
    "stride+none": ("#257de0", "gem5: L1 stride"),
    "stride+spp": ("#00b894", "gem5: L1 stride + L2 SPP"),
}
NOTE = ("gem5 is not calibrated (L2 ~15 vs ~34 cycles, DRAM 66 vs ~172 ns, DDR4 vs LPDDR4X), so slowdowns "
        "relative to q=0 are compared, not absolute times. Board n=24, gem5 n=20.")


def read_csv(name):
    with (RESULTS_DIR / name).open(newline="") as file:
        return list(csv.DictReader(file))


def gem5_slowdowns(rows):
    """Return {configuration: {q: slowdown in %}}."""
    slowdowns = {}
    for column in rows[0]:
        match = re.fullmatch(r"gem5_r\d_(.+)_slowdown_pct", column)
        if match:
            slowdowns[match[1]] = {int(r["q"]): float(r[column]) for r in rows if r[column]}
    return slowdowns


def plot_slowdown(axis, board, gem5):
    others = [name for name in gem5 if name not in HIGHLIGHTED]
    for name in others:
        axis.plot(*zip(*gem5[name].items()), color=GREY, lw=1.2, marker="o", ms=3, zorder=1)
    axis.plot([], [], color=GREY, lw=1.2, label=f"gem5: {', '.join(others)}")
    for name, (color, label) in HIGHLIGHTED.items():
        axis.plot(*zip(*gem5[name].items()), color=color, lw=2, marker="o", ms=5, label=label, zorder=2)
    axis.plot(*zip(*board.items()), color="#111111", lw=3, marker="s", ms=6,
              label="Board (Orange Pi RV2, n=24)", zorder=3)
    for q in (7, 8):
        axis.annotate(f"+{board[q]:.0f}%", (q, board[q]), textcoords="offset points", xytext=(10, -4),
                      fontweight="bold")
    axis.axhline(0, color="#999", lw=0.8)
    axis.set_xticks(range(MAX_QUBIT + 1))
    axis.set_xlabel("Target qubit q (stride = 8 x 2^q bytes)")
    axis.set_ylabel("Slowdown vs. q=0 (%)")
    axis.set_title("(a) Slowdown: board vs. gem5", loc="left", fontsize=11)
    axis.grid(axis="y", color="#eee")
    axis.legend(fontsize=8, frameon=False, loc="upper right")
    axis.set_ylim(-8, 200)


def plot_miss_service(axis, rows):
    """Where the L1D misses are served, for the L2 stride prefetcher."""
    qubits = [int(r["q"]) for r in rows]
    dram_pct = [dram_share(r) for r in rows]
    l2_pct = [100 - share for share in dram_pct]
    axis.bar(qubits, l2_pct, color="#00b894", width=0.7, label="served by L2 (cheap)", edgecolor="white")
    axis.bar(qubits, dram_pct, bottom=l2_pct, color="#f47230", width=0.7,
             label="served by DRAM (expensive)", edgecolor="white")
    for q, row in zip(qubits, rows):
        axis.text(q, 102, f"{float(row['slowdown_vs_q0_pct']):+.0f}%", ha="center", fontsize=8)
    axis.text(-0.6, 109, "slowdown:", fontsize=8, color="#555")
    axis.set_ylim(0, 115)
    axis.set_xticks(qubits)
    axis.set_xlabel("Target qubit q")
    axis.set_ylabel("Share of L1D misses (%)")
    axis.set_title("(b) gem5, L2 stride: the number of misses is constant,\n"
                   "    the level that serves them changes", loc="left", fontsize=11)
    axis.legend(fontsize=8, loc="lower right")


def dram_share(row):
    return 100 * float(row["served_by_dram"]) / float(row["l1d_miss_sent_to_l2"])


def write_table(path, board, gem5):
    lines = ["| q | stride (B) | board | gem5 min | gem5 max (configuration) | gem5 none+stride |",
             "|---|---|---|---|---|---|"]
    for q, board_slowdown in board.items():
        values = {name: slowdowns[q] for name, slowdowns in gem5.items() if q in slowdowns}
        cells = ["-", "-", "-"]
        if values:
            worst = max(values, key=values.get)
            cells = [f"{min(values.values()):+.1f}%", f"{values[worst]:+.1f}% ({worst})",
                     f"{values['none+stride']:+.1f}%"]
        lines.append(f"| {q} | {8 << q} | {board_slowdown:+.1f}% | " + " | ".join(cells) + " |")
    path.write_text("\n".join(lines) + "\n")


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    output_dir = Path(sys.argv[1])
    output_dir.mkdir(parents=True, exist_ok=True)

    comparison = [r for r in read_csv("board_vs_gem5.csv") if int(r["q"]) <= MAX_QUBIT]
    board = {int(r["q"]): float(r["board_slowdown_pct"]) for r in comparison}
    gem5 = gem5_slowdowns(comparison)
    l2_stride = [r for r in read_csv("gem5_n20_summary.csv")
                 if r["l1_prefetcher"] == "none" and r["l2_prefetcher"] == "stride"]

    plt.rcParams.update({"font.size": 10, "axes.spines.top": False, "axes.spines.right": False})
    figure, axes = plt.subplots(1, 2, figsize=(12, 4.6), gridspec_kw={"width_ratios": [1.4, 1]})
    plot_slowdown(axes[0], board, gem5)
    plot_miss_service(axes[1], l2_stride)
    figure.text(0.01, 0.005, NOTE, fontsize=7.5, color="#555")
    figure.tight_layout(rect=(0, 0.03, 1, 1))
    for extension in ("png", "pdf"):
        figure.savefig(output_dir / f"gem5_vs_board_slowdown.{extension}", dpi=200)
    write_table(output_dir / "gem5_vs_board_table.md", board, gem5)


if __name__ == "__main__":
    main()
