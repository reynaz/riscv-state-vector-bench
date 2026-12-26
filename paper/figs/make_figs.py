#!/usr/bin/env python3
"""Create the figures of the paper from the result files in this repository.

Usage: python3 paper/figs/make_figs.py [output directory]     (default: directory of this script)
"""
import csv
import sys
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

REPO = Path(__file__).resolve().parent.parent.parent
SWEEP_FILE = REPO / "benchmark/results/2026-12-23/stage1_summary.csv"
STRIDE_FILE = REPO / "round_e_prefetcher/results/2026-12-16/pf_probe_pfon_201840.csv"
GATE_FILE = REPO / "round_e_prefetcher/results/2026-12-16/gate_pf_q_n22_pfon_201840.csv"
CIRCUIT_FILE = REPO / "round_b_circuit_sim/results/2026-12-09/summary_round_b.csv"
GEM5_FILE = REPO / "round_c_arch_sim/results/board_vs_gem5.csv"

INK, MUTED, GRID = "#0b0b0b", "#52514e", "#e4e3df"
BLUE, AQUA, ORANGE, GREY = "#257de0", "#00b894", "#f47230", "#8a8983"
TEXT_WIDTH = 4.8  # LNCS text width in inches
LINES_PER_PAIR = 0.25  # a pair of amplitudes has 16 bytes, a cache line 64 bytes
PAGE_OFFSET = 4096  # second start offset of the array; the time of q=9 depends on it
DRAM_LATENCY_NS, L2_LATENCY_NS = 172, 19  # measured with lat_chase


def read_csv(path):
    with path.open(newline="") as file:
        return list(csv.DictReader(file))


def save(figure, output_dir, name):
    figure.savefig(output_dir / f"{name}.pdf")
    plt.close(figure)


def small_legend(axis, **options):
    axis.legend(frameon=False, fontsize=6.5, **options)


def gate_rows(mode, gates_per_chunk):
    """Rows of the single-gate experiment (n=22), by target qubit."""
    return {int(row["targets"]): row for row in read_csv(GATE_FILE)
            if row["mode"] == mode and int(row["G"]) == gates_per_chunk}


def plot_sweep(output_dir):
    """Qubit sweep with one thread, n=24. Hollow markers and 9': array shifted by 4 KiB."""
    sweep = {(row["kernel"], int(row["offset_bytes"]), int(row["qubit"])): row
             for row in read_csv(SWEEP_FILE) if row["n"] == "24" and row["threads"] == "1"}
    figure, (left, right) = plt.subplots(1, 2, figsize=(TEXT_WIDTH, 1.95),
                                         gridspec_kw={"width_ratios": [1.15, 1], "wspace": 0.32})
    # The RVV kernel uses the same instructions for all qubits from q=3 on only
    for kernel, first_qubit, color, marker, label in [("scalar", 0, BLUE, "o", "scalar"),
                                                      ("rvv", 3, ORANGE, "s", "vector (RVV)")]:
        qubits = range(first_qubit, 16)
        left.plot(qubits, [float(sweep[kernel, 0, q]["ns_median"]) for q in qubits],
                  marker=marker, ms=3.5, lw=1.4, color=color, label=label)
        left.plot([9], [float(sweep[kernel, PAGE_OFFSET, 9]["ns_median"])], marker=marker, ms=4.5,
                  ls="none", mfc="white", mec=color, mew=1.2, zorder=5)
    left.set_ylabel("ns per pair")
    left.set_title("(a) gate time", fontsize=8)
    left.set_ylim(0, 72)
    left.set_xticks(range(0, 16, 3))
    small_legend(left, loc="upper left")

    bars = [(0, 5, "5"), (0, 6, "6"), (0, 7, "7"), (0, 8, "8"), (0, 9, "9"), (PAGE_OFFSET, 9, "9$'$"),
            (0, 10, "10")]
    for shift, event, color, label in [(-0.2, "l1d_prefetch_refill", GREY, "L1 prefetch refills"),
                                       (0.2, "l2_load_miss", BLUE, "L2 load misses")]:
        per_line = [float(sweep["scalar", offset, q][event]) / LINES_PER_PAIR for offset, q, _ in bars]
        right.bar([x + shift for x in range(len(bars))], per_line, 0.36, color=color, label=label)
    right.set_xticks(range(len(bars)), [name for _, _, name in bars])
    right.set_ylabel("events per cache line")
    right.set_title("(b) counters, scalar", fontsize=8)
    right.set_ylim(0, 1.9)
    right.set_yticks([0, 0.5, 1, 1.5])
    small_legend(right, loc="upper right")
    for axis in (left, right):
        axis.set_xlabel("target qubit $q$")
        axis.grid(axis="y")
    save(figure, output_dir, "fig_sweep")


def plot_stride(output_dir):
    rows = [row for row in read_csv(STRIDE_FILE) if row["test"] == "stride" and int(row["p1"]) >= 64]
    strides = [int(row["p1"]) for row in rows]
    labels = [f"{s / 1024:g}K" if s >= 1024 else str(s) for s in strides]
    figure, axis = plt.subplots(figsize=(TEXT_WIDTH, 1.25))
    axis.bar(range(len(rows)), [float(row["ns_per_line"]) for row in rows], 0.7, color=BLUE)
    for latency, text in [(DRAM_LATENCY_NS, "DRAM latency"), (L2_LATENCY_NS, "L2 latency")]:
        axis.axhline(latency, ls="--", lw=0.8, color=INK)
        axis.text(-0.5, latency + 5, text, fontsize=6.5, color=INK)
    axis.set_xticks(range(len(rows)), labels, fontsize=6.5)
    axis.set_xlabel("stride (bytes)")
    axis.set_ylabel("ns per cache line")
    axis.grid(axis="y")
    save(figure, output_dir, "fig_stride")


def plot_mitigation(output_dir):
    """Slowdown per qubit with four gates per chunk, n=22."""
    qubits = [5, 6, 7, 8, 9]
    modes = [("base", "full pass", GREY), ("swpf", "software prefetch", ORANGE),
             ("blk", "blocking", BLUE), ("blk_touch", "blocking + pre-touch", AQUA)]
    figure, axis = plt.subplots(figsize=(TEXT_WIDTH * 0.8, 1.7))
    for i, (mode, label, color) in enumerate(modes):
        rows = gate_rows(mode, 4)
        slowdown = [float(rows[q]["slow_vs_q0_pct"]) for q in qubits]
        positions = [x + (i - 1.5) * 0.21 for x in range(len(qubits))]
        axis.bar(positions, slowdown, 0.18, color=color, label=label)
        for position, q, value in zip(positions, qubits, slowdown):
            if q in (7, 8):
                axis.text(position, value + 2, f"{value:.0f}", ha="center", fontsize=6, color=INK)
    axis.set_xticks(range(len(qubits)), [f"$q={q}$" for q in qubits])
    axis.set_ylabel("slowdown vs. $q=0$ (%)")
    axis.grid(axis="y")
    small_legend(axis, loc="upper left", bbox_to_anchor=(-0.01, 1.05))
    save(figure, output_dir, "fig_mitigation")


def plot_scaling(output_dir):
    """Thread scaling of the circuits, n=20, spread placement."""
    threads = [1, 2, 4, 8]
    median_ms = {(row["circuit"], row["variant"], int(row["threads"])): float(row["median_ms"])
                 for row in read_csv(CIRCUIT_FILE)
                 if row["n"] == "20" and row["binding"] == "spread" and row["layout"] == "aos"}
    figure, axes = plt.subplots(1, 3, figsize=(TEXT_WIDTH, 1.75), sharey=True)
    for axis, circuit in zip(axes, ["qft", "random", "grover"]):
        axis.plot(threads, threads, ls=":", lw=1, color=MUTED, label="ideal")
        for variant, label, marker, color in [("base", "baseline", "o", GREY),
                                              ("B13", "blocking", "s", BLUE)]:
            speedup = [median_ms[circuit, variant, 1] / median_ms[circuit, variant, t] for t in threads]
            axis.plot(threads, speedup, marker=marker, ms=3.5, lw=1.4, color=color, label=label)
            axis.text(8.3, speedup[-1], f"{speedup[-1]:.1f}", fontsize=6.5, va="center", color=INK)
        axis.set_title("QFT" if circuit == "qft" else circuit.capitalize(), fontsize=8)
        axis.set_xticks(threads)
        axis.set_xlim(0.6, 9.6)
        axis.set_xlabel("threads")
        axis.grid(axis="y")
    axes[0].set_ylabel("speedup vs. own 1 thread")
    small_legend(axes[0], loc="upper left")
    save(figure, output_dir, "fig_scaling")


def plot_gem5(output_dir):
    """Board (n=24) against four gem5 prefetcher configurations (n=20)."""
    qubits = [4, 5, 6, 7, 8]
    series = [("board_slowdown_pct", "board (X60)", INK),
              ("gem5_r1_none+none_slowdown_pct", "gem5: no prefetcher", GREY),
              ("gem5_r1_none+stride_slowdown_pct", "gem5: L2 stride", BLUE),
              ("gem5_r1_stride+none_slowdown_pct", "gem5: L1 stride", ORANGE),
              ("gem5_r2_ampm+none_slowdown_pct", "gem5: L1 AMPM", AQUA)]
    rows = {int(row["q"]): row for row in read_csv(GEM5_FILE)}
    figure, axis = plt.subplots(figsize=(TEXT_WIDTH * 0.8, 1.9))
    for i, (column, label, color) in enumerate(series):
        axis.bar([x + (i - 2) * 0.16 for x in range(len(qubits))],
                 [float(rows[q][column]) for q in qubits], 0.15, color=color, label=label)
    axis.set_xticks(range(len(qubits)), [f"$q={q}$" for q in qubits])
    axis.set_ylabel("slowdown vs. $q=0$ (%)")
    axis.grid(axis="y")
    small_legend(axis, loc="upper left", bbox_to_anchor=(0.18, 1.05))
    save(figure, output_dir, "fig_gem5")


def main():
    if len(sys.argv) > 2:
        sys.exit(__doc__)
    output_dir = Path(sys.argv[1]) if len(sys.argv) == 2 else Path(__file__).resolve().parent
    output_dir.mkdir(parents=True, exist_ok=True)
    plt.rcParams.update({
        "font.size": 8, "axes.spines.top": False, "axes.spines.right": False,
        "axes.edgecolor": MUTED, "axes.labelcolor": INK, "xtick.color": MUTED, "ytick.color": MUTED,
        "axes.linewidth": 0.6, "grid.color": GRID, "grid.linewidth": 0.5, "axes.axisbelow": True,
        "savefig.bbox": "tight", "savefig.pad_inches": 0.02, "pdf.fonttype": 42})
    for plot in (plot_sweep, plot_stride, plot_mitigation, plot_scaling, plot_gem5):
        plot(output_dir)


if __name__ == "__main__":
    main()
