# Round A: diagnostics

| Program | Purpose |
|---|---|
| `src/lat_chase.c` | pointer chasing: L1, L2 and DRAM latency; two threads show the shared L2 |
| `src/pmu_scan.c` | counts every raw PMU event for four known workloads |
| `src/zicbop_test.c` | checks whether the core executes software prefetch instructions (Zicbop) |

```bash
bash round_a_diagnostics/scripts/run_round_a.sh                  # on the board, ~6-8 min
python3 round_a_diagnostics/tools/plot_diagnostics.py out/       # figures and tables
```

Measured latencies: L1D 1.1 ns, L2 about 19 ns, DRAM about 172 ns without TLB misses.

The vendor does not document the raw events. Their meaning in `pmu_fingerprints.md` is inferred from
how the counts change between the workloads.
