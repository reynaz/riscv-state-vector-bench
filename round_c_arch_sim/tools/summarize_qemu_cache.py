#!/usr/bin/env python3
"""Turn the logs of qemu_cache_sweep.sh into a CSV table with the counts of a single gate.

Usage: python3 round_c_arch_sim/tools/summarize_qemu_cache.py <log directory> <n>
"""
import sys
from pathlib import Path

# Column index in the line of core 0 of the plugin output:
# core, data accesses, data misses, miss %, insn accesses, insn misses, miss %, L2 accesses, L2 misses
COLUMNS = {"l1d_accesses": 1, "l1d_misses": 2, "l2_accesses": 7, "l2_misses": 8, "instructions": 4}


def read_log(path):
    fields = path.read_text().splitlines()[1].split()
    return {name: int(fields[index]) for name, index in COLUMNS.items()}


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    log_dir, n = Path(sys.argv[1]), int(sys.argv[2])
    init_only = read_log(log_dir / f"n{n}_q-1.log")
    print("n,q,stride_bytes,pairs," + ",".join(COLUMNS))
    for q in range(n):
        counts = read_log(log_dir / f"n{n}_q{q}.log")
        gate_counts = [str(counts[name] - init_only[name]) for name in COLUMNS]
        print(f"{n},{q},{(1 << q) * 8},{1 << (n - 1)}," + ",".join(gate_counts))


if __name__ == "__main__":
    main()
