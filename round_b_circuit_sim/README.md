# Round B: circuit simulator

`src/circsim.c` runs whole circuits and compares ways to reduce DRAM traffic.

| Option | Meaning |
|---|---|
| `-B b` | cache blocking: consecutive gates on qubits below `b` run chunk by chunk (2^b amplitudes) |
| `-R` | remapping: moves often used qubits away from the slow positions (`-S` lists them) |
| `-T q,...` | reads the data sequentially before a gate on one of these qubits |
| `-r n` | measured repetitions |
| `-c file` | compares the result with an fp64 reference |

Compile with `-DSOA` for separate arrays of real and imaginary parts instead of interleaved ones.

```bash
bash round_b_circuit_sim/scripts/run_round_b.sh test             # correctness, ~1 min
bash round_b_circuit_sim/scripts/run_round_b.sh n20              # measurement, ~8 min
python3 round_b_circuit_sim/tools/summarize_round_b.py round_b_circuit_sim/results/<date>
python3 round_b_circuit_sim/tools/plot_round_b.py round_b_circuit_sim/results/<date>/summary_round_b.csv out/
```

`circuits/` holds the gate lists and the reference states. `tools/gen_circuits.py` creates them with
Qiskit and describes the format.
