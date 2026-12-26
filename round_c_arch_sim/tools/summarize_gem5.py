#!/usr/bin/env python3
"""Summarise gem5 runs: one table row per prefetcher configuration and target qubit.

The stats.txt of a run covers the whole program (initialisation + gate). The values of a SINGLE GATE
are found by subtracting the q=-1 (initialisation only) run of the same configuration.

Usage: python3 round_c_arch_sim/tools/summarize_gem5.py <m5out directory> <output.csv> [--n 20]
"""
import argparse
import csv
import re
from pathlib import Path

L1D, L2 = "system.cpu.dcache", "system.l2cache"
DRAM = "system.mem_ctrl.dram"
FIRST_ROUND = {("none", "none"), ("stride", "none"), ("none", "stride"), ("tagged", "stride")}
PREFETCHER_ORDER = ["none", "stride", "tagged", "bop", "spp", "ampm", "dcpt"]
DECIMALS = {"gate_ms": 3, "ns_per_pair": 2, "dram_read_MB": 2, "dram_write_MB": 2,
            "slowdown_vs_q0_pct": 1, "l1d_avg_miss_latency_ns": 1, "l2_avg_miss_latency_ns": 1}
COLUMNS = [
    "round", "l1_prefetcher", "l2_prefetcher", "q", "stride_bytes", "gate_ms", "ns_per_pair",
    "slowdown_vs_q0_pct", "l1d_demand_miss", "l1d_miss_waits_inflight", "l1d_miss_sent_to_l2",
    "served_by_l2_hit", "served_by_l2_inflight", "served_by_dram", "l1d_avg_miss_latency_ns",
    "l2_avg_miss_latency_ns", "l2_miss_all_requestors", "lines_in_vector", "l1_pf_issued",
    "l1_pf_useful", "l1_pf_late", "l2_pf_issued", "l2_pf_useful", "l2_pf_late", "dram_read_MB",
    "dram_write_MB", "sim_cycles", "instructions"]


def read_stats(run_dir):
    """Return {name: value} of the first statistics block, or None if the run is missing."""
    path = run_dir / "stats.txt"
    if not path.exists():
        return None
    text = path.read_text().split("---------- End Simulation Statistics")[0]
    pattern = re.compile(r"^(\S+)\s+([-\d.eE+]+|nan|inf)\s", re.MULTILINE)
    return {name: float(value) for name, value in pattern.findall(text)}


def gate_row(l1, l2, q, n, with_gate, init_only):
    def difference(name):
        return with_gate.get(name, 0.0) - init_only.get(name, 0.0)

    def gate_average_ns(average, count):
        """Average over the gate alone: subtract the count-weighted sums (1 tick = 1 ps)."""
        if difference(count) <= 0:
            return float("nan")
        total = (with_gate.get(average, 0.0) * with_gate.get(count, 0.0)
                 - init_only.get(average, 0.0) * init_only.get(count, 0.0))
        return total / difference(count) / 1000

    gate_ms = difference("simSeconds") * 1e3
    l2_inflight = difference(f"{L2}.demandMshrHits::cpu.data")
    return {
        "round": 1 if (l1, l2) in FIRST_ROUND else 2,
        "l1_prefetcher": l1,
        "l2_prefetcher": l2,
        "q": q,
        "stride_bytes": (1 << q) * 8,
        "gate_ms": gate_ms,
        "ns_per_pair": gate_ms * 1e6 / 2 ** (n - 1),
        "l1d_demand_miss": difference(f"{L1D}.demandMisses::total"),
        "l1d_miss_waits_inflight": difference(f"{L1D}.demandMshrHits::total"),
        "l1d_miss_sent_to_l2": difference(f"{L1D}.demandMshrMisses::total"),
        "served_by_l2_hit": difference(f"{L2}.demandHits::cpu.data"),
        "served_by_l2_inflight": l2_inflight,
        "served_by_dram": difference(f"{L2}.demandMisses::cpu.data") - l2_inflight,
        "l1d_avg_miss_latency_ns": gate_average_ns(f"{L1D}.demandAvgMissLatency::total",
                                                   f"{L1D}.demandMisses::total"),
        "l2_avg_miss_latency_ns": gate_average_ns(f"{L2}.demandAvgMissLatency::cpu.data",
                                                  f"{L2}.demandMisses::cpu.data"),
        "l2_miss_all_requestors": difference(f"{L2}.demandMisses::total"),
        "lines_in_vector": 2**n * 8 // 64,
        "l1_pf_issued": difference(f"{L1D}.prefetcher.pfIssued"),
        "l1_pf_useful": difference(f"{L1D}.prefetcher.pfUseful"),
        "l1_pf_late": difference(f"{L1D}.prefetcher.pfLate"),
        "l2_pf_issued": difference(f"{L2}.prefetcher.pfIssued"),
        "l2_pf_useful": difference(f"{L2}.prefetcher.pfUseful"),
        "l2_pf_late": difference(f"{L2}.prefetcher.pfLate"),
        "dram_read_MB": difference(f"{DRAM}.bytesRead::total") / 1e6,
        "dram_write_MB": difference(f"{DRAM}.bytesWritten::total") / 1e6,
        "sim_cycles": difference("system.cpu.numCycles"),
        "instructions": difference("simInsts"),
    }


def format_value(column, value):
    if isinstance(value, str):
        return value
    if value != value:  # NaN
        return ""
    return f"{value:.{DECIMALS.get(column, 0)}f}"


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("m5out", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--n", type=int, default=20)
    args = parser.parse_args()

    rows = []
    for run_dir in args.m5out.iterdir():
        match = re.fullmatch(rf"n{args.n}_([a-z]+)_([a-z]+)_q(\d+)", run_dir.name)
        if not match:
            continue
        l1, l2, q = match[1], match[2], int(match[3])
        with_gate = read_stats(run_dir)
        init_only = read_stats(args.m5out / f"n{args.n}_{l1}_{l2}_q-1")
        if with_gate and init_only:
            rows.append(gate_row(l1, l2, q, args.n, with_gate, init_only))
        else:
            print(f"MISSING statistics: {run_dir}")

    reference = {(r["l1_prefetcher"], r["l2_prefetcher"]): r["ns_per_pair"]
                 for r in rows if r["q"] == 0}
    for row in rows:
        ns_at_q0 = reference.get((row["l1_prefetcher"], row["l2_prefetcher"]), float("nan"))
        row["slowdown_vs_q0_pct"] = (row["ns_per_pair"] / ns_at_q0 - 1) * 100
    rows.sort(key=lambda r: (r["round"], PREFETCHER_ORDER.index(r["l1_prefetcher"]),
                             PREFETCHER_ORDER.index(r["l2_prefetcher"]), r["q"]))

    with args.output.open("w", newline="") as file:
        writer = csv.writer(file, lineterminator="\n")
        writer.writerow(COLUMNS)
        writer.writerows([format_value(c, row[c]) for c in COLUMNS] for row in rows)
    print(f"{len(rows)} rows -> {args.output}")


if __name__ == "__main__":
    main()
