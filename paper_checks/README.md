# Independent checks

| File | Purpose |
|---|---|
| `fp64_reference.py` | computes the state after a gate list with NumPy, independently of Qiskit and the C code |
| `prefetcher_toy_model.c` | searches for the parameters of a simple stream prefetcher that come closest to the board |

```bash
python3 paper_checks/fp64_reference.py round_b_circuit_sim/circuits/qft_n12.txt qft_n12.ref
gcc -O3 paper_checks/prefetcher_toy_model.c -o bin/prefetcher_toy_model -lm && bin/prefetcher_toy_model
```

The best toy model does not match all measured patterns, so the real prefetcher works differently.
