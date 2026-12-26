#!/usr/bin/env python3
"""Plot the diagnostics of round A.

Usage: python3 round_a_diagnostics/tools/plot_diagnostics.py <output directory>

Writes
  qubit_sweep_counters.csv / .png  slowdown, L1D misses and cost per extra miss for every qubit
  latency_ladder.png               cache and DRAM latency, one thread and two threads
  pmu_fingerprints.md              counts of selected raw PMU events for four known workloads
"""
import csv
import statistics
import sys
from collections import defaultdict
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt

REPO = Path(__file__).resolve().parent.parent.parent
ROUND_A = REPO / "round_a_diagnostics/results/2026-11-29"
SWEEP_FILES = {
    24: REPO / "round_0_characterization/results/2026-11-12/v4_hw_1t_081912.csv",
    20: ROUND_A / "v4_n20_hw_1t_205722.csv",
    15: ROUND_A / "v4_n15_hw_1t_205722.csv",
}
SWEEP_STYLES = {24: ("#257de0", "o", "n=24 (128 MiB, DRAM)"), 20: ("#f47230", "s", "n=20 (8 MiB, DRAM)"),
                15: ("#00b894", "^", "n=15 (256 KiB, in L2)")}
COUNTERS = ["time_ms", "cycles", "instr", "l1d_rd_miss", "dtlb_rd_miss"]
CYCLES_PER_MS = 1.8e6  # 1.8 GHz
MIN_EXTRA_MISS_RATIO = 0.03  # below this the cost per extra miss is only noise
L2_LATENCY_NS, DRAM_LATENCY_NS = 19, 172
SECONDARY, GRID = "#6b6b6b", "#e6e6e6"
PMU_EVENTS = [
    ("ref_l1d_rd_miss", "L1D read miss (Linux event)", "reference"),
    ("ref_dtlb_rd_miss", "dTLB read miss (Linux event)", "reference"),
    ("ref_cycles", "cycles", "reference"),
    ("0xa3", "raw 0xa3", "L2 demand miss? (inferred)"),
    ("0xb9", "raw 0xb9", "L2 miss or refill? (inferred)"),
    ("0xac", "raw 0xac", "L2 access? (inferred)"),
    ("0x67", "raw 0x67", "memory stall? (inferred)"),
    ("0x6b", "raw 0x6b", "memory stall? (inferred)"),
]


def read_csv(path):
    with path.open(newline="") as file:
        return list(csv.DictReader(file))


def median_counters(path):
    """Return {qubit: {counter: median over the repetitions}}."""
    rows = defaultdict(list)
    for row in read_csv(path):
        rows[int(row["qubit"])].append(row)
    return {q: {name: statistics.median(float(row[name]) for row in repetitions) for name in COUNTERS}
            for q, repetitions in rows.items()}


def analyse_sweep(n):
    """One table row per qubit. n=15 is too short for the wall clock, so cycles are used there."""
    counters = median_counters(SWEEP_FILES[n])
    lines, pairs = 2**n * 8 / 64, 2 ** (n - 1)

    def time_ms(values):
        return values["cycles"] / CYCLES_PER_MS if n == 15 else values["time_ms"]

    reference = counters[0]
    rows = []
    for q, values in sorted(counters.items()):
        extra_misses = values["l1d_rd_miss"] - reference["l1d_rd_miss"]
        extra_ns_per_miss = None
        if extra_misses / lines > MIN_EXTRA_MISS_RATIO:
            extra_ns_per_miss = round((time_ms(values) - time_ms(reference)) * 1e6 / extra_misses, 1)
        rows.append({
            "n": n, "q": q, "stride_bytes": 8 << q,
            "time_ms": round(values["time_ms"], 3),
            "slowdown_pct": round((time_ms(values) / time_ms(reference) - 1) * 100, 1),
            "l1d_misses": int(values["l1d_rd_miss"]),
            "l1d_miss_per_line_pct": round(values["l1d_rd_miss"] / lines * 100, 1),
            "extra_ns_per_miss": extra_ns_per_miss,
            "instructions_per_pair": round(values["instr"] / pairs, 2),
            "dtlb_misses": int(values["dtlb_rd_miss"]),
        })
    return rows


def plot_sweep(output_dir):
    sweeps = {n: analyse_sweep(n) for n in SWEEP_FILES}
    table = [row for rows in sweeps.values() for row in rows]
    with (output_dir / "qubit_sweep_counters.csv").open("w", newline="") as file:
        writer = csv.DictWriter(file, fieldnames=list(table[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(table)

    panels = [("slowdown_pct", "(a) Slowdown vs. q=0", "%"),
              ("l1d_miss_per_line_pct", "(b) L1D read misses per cache line", "%"),
              ("extra_ns_per_miss", "(c) Cost per extra miss", "ns per extra miss")]
    figure, axes = plt.subplots(1, 3, figsize=(13, 4.1))
    for axis, (column, title, unit) in zip(axes, panels):
        for n, (color, marker, label) in SWEEP_STYLES.items():
            points = [(row["q"], row[column]) for row in sweeps[n] if row[column] is not None]
            axis.plot(*zip(*points), color=color, marker=marker, ms=6, lw=2, mec="white", label=label)
        axis.set_title(title, loc="left")
        axis.set_ylabel(unit)
        axis.set_xlabel("target qubit q (stride = 8 x 2^q bytes)")
        axis.set_xticks(range(14))
        axis.set_xlim(-0.3, 13.7)
    for latency, text in [(L2_LATENCY_NS, "L2 latency"), (DRAM_LATENCY_NS, "DRAM latency")]:
        axes[2].axhline(latency, color=SECONDARY, ls="--", lw=1)
        axes[2].text(-0.1, latency + 5, f"{text}, {latency} ns", color=SECONDARY, fontsize=8.5)
    figure.legend(*axes[0].get_legend_handles_labels(), frameon=False, loc="lower center", ncol=3)
    figure.tight_layout(rect=(0, 0.07, 1, 1))
    figure.savefig(output_dir / "qubit_sweep_counters.png", dpi=200)
    plt.close(figure)


def latency_curve(name, cpu="0"):
    rows = [row for row in read_csv(ROUND_A / name) if row["cpu"] == cpu]
    return [float(row["size_kb"]) for row in rows], [float(row["ns_per_load"]) for row in rows]


def plot_latency(output_dir):
    blue, orange = SWEEP_STYLES[24][0], SWEEP_STYLES[20][0]
    figure, (left, right) = plt.subplots(1, 2, figsize=(12, 4.2), gridspec_kw={"width_ratios": [1.6, 1]})
    left.plot(*latency_curve("lat_page_c0_205613.csv"), color=blue, marker="o", ms=5, lw=2,
              label="page mode (random inside a page, no TLB misses)")
    left.plot(*latency_curve("lat_full_c0_205641.csv"), color=orange, marker="s", ms=5, lw=2,
              label="full mode (fully random, with TLB misses)")
    left.set_xscale("log", base=2)
    left.set_xticks([4, 32, 256, 512, 4096, 65536, 262144],
                    ["4K", "32K", "256K", "512K", "4M", "64M", "256M"])
    for size_kb, text in [(32, "L1D 32 KiB"), (512, "L2 512 KiB (per cluster)")]:
        left.axvline(size_kb, color=SECONDARY, ls=":", lw=1)
        left.text(size_kb * 1.08, 240, text, color=SECONDARY, fontsize=8.5)
    left.set_xlabel("working set")
    left.set_ylabel("ns per dependent load")
    left.set_ylim(0, 290)
    left.set_title("(a) Latency, one thread on core 0", loc="left")
    left.legend(frameon=False, fontsize=8.5, loc="lower right", bbox_to_anchor=(1, 0.12))

    right.plot(*latency_curve("lat2_same_cluster_0_1_205710.csv"), color=blue, marker="o", ms=5, lw=2,
               label="same cluster (cores 0+1)")
    right.plot(*latency_curve("lat2_different_cluster_0_4_205715.csv"), color=orange, marker="s", ms=5,
               lw=2, label="different clusters (cores 0+4)")
    right.set_xscale("log", base=2)
    right.set_xticks([128, 256, 512, 1024], ["128K", "256K", "512K", "1M"])
    right.set_xlabel("working set per thread")
    right.set_ylabel("ns per load (thread 0)")
    right.set_ylim(0, 200)
    right.set_title("(b) Shared L2, two threads", loc="left")
    right.legend(frameon=False, fontsize=8.5, loc="upper left")
    figure.tight_layout()
    figure.savefig(output_dir / "latency_ladder.png", dpi=200)
    plt.close(figure)


def write_pmu_table(output_dir):
    """The vendor does not document the raw events; their meaning is inferred from these counts."""
    counts = {row["code"]: row for row in read_csv(ROUND_A / "pmu_scan_205329.csv")}
    lines = ["| Event | 16 KiB chase (L1) | 256 KiB chase (L2) | 64 MiB chase (DRAM) | 64 MiB sequential "
             "| Meaning |", "|---|---:|---:|---:|---:|---|"]
    for code, name, meaning in PMU_EVENTS:
        values = [f"{int(counts[code][workload]):,}" for workload in ("L1", "L2", "RAM", "SEQ")]
        lines.append(f"| {name} | " + " | ".join(values) + f" | {meaning} |")
    (output_dir / "pmu_fingerprints.md").write_text("\n".join(lines) + "\n")


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    output_dir = Path(sys.argv[1])
    output_dir.mkdir(parents=True, exist_ok=True)
    plt.rcParams.update({"font.size": 10, "axes.edgecolor": SECONDARY, "axes.spines.top": False,
                         "axes.spines.right": False, "axes.grid": True, "grid.color": GRID})
    plot_sweep(output_dir)
    plot_latency(output_dir)
    write_pmu_table(output_dir)


if __name__ == "__main__":
    main()
