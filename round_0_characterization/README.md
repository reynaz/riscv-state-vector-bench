# Round 0: characterisation

How fast is a single-qubit gate on each target qubit, and how much bandwidth does the board have?

| Script (run from the repository root) | Measures | Time |
|---|---|---|
| `scripts/run_gate_sweep_diag.sh` | `common/gate_sweep.c` with 1–8 threads, different placements and sizes, hardware counters | ~8 min |
| `scripts/run_stream.sh` | STREAM over array size, threads and cluster placement | ~5 min |
| `scripts/run_stream_extra.sh` | repeats, array offset, balanced placement of six threads | ~3 min |

Every run writes three files: `.csv` (result), `.meta` (load, frequency, temperature) and `.log`
(stderr with the thread placement).
