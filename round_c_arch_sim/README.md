# Round C: architecture simulation

`gs_sim.c` contains the gate loop of `common/gate_sweep.c` for one qubit and one thread. With `q = -1`
it only initialises the vector; subtracting that run leaves the counts of a single gate.

## QEMU cache plugin: a cache without a prefetcher

```bash
QEMU=/path/qemu-riscv64 PLUGIN=/path/libcache.so bash round_c_arch_sim/qemu_cache_sweep.sh 20
```

Needs QEMU built with `--target-list=riscv64-linux-user --enable-plugins` (9.2.0 was used).

Without a prefetcher the number of misses is the same for every `q`: one per cache line of the vector.
Dividing the misses of the board by this number gives the share of lines that the prefetcher misses.

## gem5: different prefetchers

```bash
bash round_c_arch_sim/gem5/install_gem5.sh     # once, ~1 hour
bash round_c_arch_sim/gem5/run_sweep.sh        # n = 20, eight prefetcher configurations
python3 round_c_arch_sim/tools/plot_gem5_vs_board.py out/
```

Model: in-order RiscvMinorCPU at 1.8 GHz, L1D 32 KiB 4-way, L2 512 KiB 16-way, DDR4_2400_8x8. It is
not calibrated against the board, so compare slowdowns relative to q = 0, not absolute times.

## Results

| File | Contents |
|---|---|
| `results/gem5_n20_summary.csv` | one row per prefetcher configuration and qubit |
| `results/board_vs_gem5.csv` | slowdown on the board (n = 24) and in every gem5 configuration (n = 20) |

The recorded runs used gem5 26.0.0.0, commit `9d36889`.

Columns of `gem5_n20_summary.csv`. All counts belong to a single gate; because they are differences of
two runs, small negative values are possible.

| Column | Meaning |
|---|---|
| `round` | 1: none, stride, next line; 2: BOP, SPP, AMPM |
| `l1_prefetcher`, `l2_prefetcher` | prefetcher of the L1D and the L2 (`tagged` = next line) |
| `gate_ms`, `ns_per_pair`, `slowdown_vs_q0_pct` | simulated time, per amplitude pair, relative to q = 0 |
| `l1d_demand_miss` | L1D misses of the program's own loads and stores |
| `l1d_miss_waits_inflight` | of these, the line was already on its way (late prefetch) |
| `l1d_miss_sent_to_l2` | of these, sent to the L2 as a new request |
| `served_by_l2_hit`, `served_by_l2_inflight`, `served_by_dram` | where the L2 found the line |
| `l1d_avg_miss_latency_ns`, `l2_avg_miss_latency_ns` | average duration of a miss |
| `l2_miss_all_requestors` | L2 misses including prefetch requests |
| `l1_pf_*`, `l2_pf_*` | prefetches issued, useful and late |
| `dram_read_MB`, `dram_write_MB` | DRAM traffic (the vector has 8.39 MB) |
| `sim_cycles`, `instructions` | cycles and instructions |
