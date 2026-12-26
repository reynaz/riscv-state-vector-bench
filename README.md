# State-vector simulation on a RISC-V board

Measurements of how memory access patterns limit quantum state-vector simulation on the Orange Pi RV2
(SpacemiT K1: eight in-order X60 cores, RVV 1.0 with 256-bit vectors, two clusters with 512 KiB of L2
each, LPDDR4X).

A single-qubit gate on qubit `q` combines amplitudes that are `8 * 2^q` bytes apart. The arithmetic is
the same for every `q`, yet the time is not:

| Target qubit | Distance | Slowdown vs. q = 0 |
|---|---|---|
| 0–4 | 8–128 B | about 0 % |
| 5–6 | 256–512 B | 8–10 % |
| **7** | 1 KiB | **111 %** |
| **8** | 2 KiB | **76 %** |
| **9** | 4 KiB | **261 %** or 7 %, depending on where the array starts |
| 10 and above | 8 KiB and more | 4 % and less |

(scalar kernel, n = 24, 128 MiB, one thread, median of ten runs;
[`benchmark/results/2026-12-23/stage1_summary.csv`](benchmark/results/2026-12-23/stage1_summary.csv))

The repository looks for the cause and tests ways to avoid the slowdown.

## Results so far

- The slowdown is small when the vector fits into the L2 cache (9 % at q = 7 for n = 15). It comes
  from DRAM accesses that the hardware prefetcher does not cover, not from the gate arithmetic.
- A single stream is prefetched up to a stride of about 1.5 KiB. From 3 KiB on every line costs the
  full DRAM latency.
- Cache blocking (64 KiB chunks) speeds up QFT, Grover and random circuits with 20 qubits by
  1.07–1.29x on one to four threads and by 1.49–1.69x on eight.
- None of the eight gem5 prefetcher configurations tested reproduces the behaviour of the board.

Limits of these results:

- The time at q = 9 depends on where the array starts: it is slow at an offset of 0 from a 2 MiB
  boundary and fast at 4 KiB. `benchmark/` controls the start address; the earlier rounds did not.
- The vendor does not document the raw PMU events (`0xa3`, `0xb9`, `0xac`). Their meaning is inferred.
- How the prefetcher works inside is a hypothesis.

## Layout

| Folder | Contents |
|---|---|
| [`benchmark/`](benchmark) | **Start here.** Harness for the final measurements: scalar and RVV kernels in one program, kernel tests, DRAM counter, prefetcher tests |
| [`common/`](common) | `gate_sweep.c` (first qubit sweep) and the scripts that record every run together with the state of the board |
| [`round_0_characterization/`](round_0_characterization) | qubit sweep over threads and placements, STREAM bandwidth |
| [`round_a_diagnostics/`](round_a_diagnostics) | cache and DRAM latency, PMU event scan, software prefetch |
| [`round_b_circuit_sim/`](round_b_circuit_sim) | circuit simulator with cache blocking, qubit remapping and two data layouts |
| [`round_c_arch_sim/`](round_c_arch_sim) | QEMU cache model and gem5 models with different prefetchers |
| [`round_d_dram_bw/`](round_d_dram_bw) | DRAM traffic measured at the memory controller |
| [`round_e_prefetcher/`](round_e_prefetcher) | prefetcher probes, mitigations, kernel module that switches the prefetcher off |
| [`paper/figs/`](paper/figs) | creates the figures of the paper from the result files |
| [`paper_checks/`](paper_checks) | independent fp64 reference and a toy prefetcher model |

Every round has `src/`, `scripts/` (run on the board) and `results/<date>/`. Only the result files that
the tables and figures need are included.

## Quick start

On the board, or on any Linux machine to check correctness only:

```bash
cd benchmark
bash run_benchmarks.sh test      # must print "CORRECTNESS OK"
```

Scripts of the rounds run on the board, from the repository root:

```bash
bash round_b_circuit_sim/scripts/run_round_b.sh test
```

Figures (Python 3 with matplotlib):

```bash
python3 paper/figs/make_figs.py out/
```

> **Warning:** never run two programs that read `/dev/ddr_bw` at the same time. The kernel driver can
> crash the board.

## Author

Reyyan Naz Doğan

## Third-party code

`round_0_characterization/src/stream.c` is the STREAM benchmark by John D. McCalpin under its own
license, which is included in the file.
