# Benchmark harness

The final measurements for the paper are made with this harness. The scalar and the RVV kernel live in the same
program ([`src/gate_kernels.h`](src/gate_kernels.h)), so both are measured under identical conditions.

```bash
bash run_benchmarks.sh test            # correctness; must print "CORRECTNESS OK"
bash run_benchmarks.sh stage1-pilot    # qubit sweep, one run per configuration
nohup bash run_benchmarks.sh stage1 > stage1.log 2>&1 &    # 10 runs per configuration
python3 tools/summarize_stage1.py results_stage1_<date> stage1_summary.csv
```

```bash
bash run_benchmarks.sh stage2-pilot    # prefetcher tests, one run per test
nohup bash run_benchmarks.sh stage2 > stage2.log 2>&1 &    # 10 runs per test
```

Never run two measurements at the same time.

DRAM traffic needs read access to `/dev/ddr_bw`. An administrator grants it once per boot with
`sudo chown <user> /dev/ddr_bw`.

```bash
bash run_benchmarks.sh dram-pilot      # must print "COUNTER OK"
nohup bash run_benchmarks.sh dram > dram.log 2>&1 &
```

> **Warning:** do not open `/dev/ddr_bw` by hand (for example with `cat`) and never run two DRAM
> measurements at once. The kernel driver can crash the board.

On a machine that is not RISC-V the script builds the scalar kernel only and simulates the DRAM
counter. This is enough to test the harness, not to measure anything.

## Files

| File | Purpose |
|---|---|
| `src/gate_kernels.h` | scalar and RVV gate kernels |
| `src/qubit_sweep.c` | Rx on every target qubit: time, PMU counters, DRAM traffic |
| `src/circuit_sim.c` | whole circuits, with optional cache blocking |
| `src/circuit.h` | gate list reader and a deliberately simple fp64 reference simulator |
| `src/test_kernels.c` | kernel tests against the fp64 reference |
| `src/prefetch_probe.c` | micro-benchmarks that isolate the rules of the hardware prefetcher |
| `tools/summarize_stage1.py` | medians and spread of the stage 1 runs |
| `results/2026-12-23/stage1_summary.csv` | summary of the stage 1 measurement on the board |
| `tools/check_patterns.py` | checks the probe's load addresses against an independent description |
| `src/dram_bench.c`, `src/ddr_monitor.h` | DRAM counter calibration and STREAM-like triad |
| `src/bench_utils.h` | allocation, timing, PMU counters, load of other processes |
| `circuits/` | gate lists (QFT, Grover, random) and Qiskit fp64 references |

## Method

- The instruction sequence does not depend on the target qubit (scalar: always; RVV: for q >= 3),
  so differences between qubits come from memory. Auto-vectorisation is off.
- Controlled gates visit only the indices they change.
- 4 KiB pages are requested explicitly, and the array starts at a fixed offset from a 2 MiB
  boundary. The time of q9 depends on this offset.
- Every configuration runs as separate processes in shuffled order. Runs disturbed by other
  processes are discarded and repeated.
- Times are reported in ns per amplitude pair.

## Prefetcher tests

`prefetch_probe` answers one question per test; the header of the source file lists them. To verify
the access patterns, build it with `-DTRACE` and check the recorded addresses:

```bash
gcc -O3 -fopenmp -DTRACE src/prefetch_probe.c -o bin/probe_trace -lm
bin/probe_trace -t streams -r 1 2> trace.txt > /dev/null
python3 tools/check_patterns.py trace.txt
```

The `swpf` test runs the gate kernel itself and has no trace.
