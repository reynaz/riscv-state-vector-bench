#!/usr/bin/env python3
"""Generate the gate lists of the benchmark circuits and their reference states.

Runs on a workstation (needs Qiskit: pip install qiskit numpy). The circuits are written as plain
text, so the board needs neither Python nor Qiskit; src/circsim.c reads the text files.

Gate list format, one gate per line, '#' starts a comment:
    QUBITS 20                 <- first line: number of qubits
    H 3                       <- gate name, qubit(s), angle in radians if there is one
    RX 0 0.3
    CX 1 4                    <- control, target
    CP 2 5 0.785398           <- control, target, angle
    SWAP 0 19
    MCP 0 1 2 ... 19 3.141593 <- multi-controlled phase: all qubits, then the angle
Qubits are numbered as in Qiskit: qubit q is bit q of the state vector index.

Reference states (n <= --ref-max): Qiskit Statevector, complex fp64, raw little-endian binary of
2^n * 16 bytes. The C program compares its fp32 result with them.

Usage, from the repository root:
    python3 round_b_circuit_sim/tools/gen_circuits.py       # n = 20, 22, 24 and the test set
    python3 round_b_circuit_sim/tools/gen_circuits.py --n 20 --grover-iterations 5 --layers 10
"""
import argparse
from collections import Counter
from pathlib import Path

import numpy as np
from qiskit import QuantumCircuit, transpile
from qiskit.circuit.library import QFTGate
from qiskit.quantum_info import Statevector

DEFAULT_OUTPUT_DIR = Path(__file__).resolve().parent.parent / "circuits"

BASIS_GATES = ["h", "x", "rx", "ry", "rz", "p", "cx", "cp", "cz", "swap"]
GATE_NAMES = {"h": "H", "x": "X", "rx": "RX", "ry": "RY", "rz": "RZ", "p": "P",
              "cx": "CX", "cp": "CP", "cz": "CZ", "swap": "SWAP", "mcphase": "MCP"}
DIAGONAL_GATES = {"RZ", "P", "CP", "CZ", "MCP"}  # these do not combine pairs of amplitudes


def build_qft(n, seed):
    """QFT applied to a random product state (one RY per qubit).

    With |0...0> as input most CP gates would have no effect and the accuracy test would be weak.
    """
    rng = np.random.default_rng(seed)
    circuit = QuantumCircuit(n, name="qft")
    for q in range(n):
        circuit.ry(float(rng.uniform(0, np.pi)), q)
    circuit.append(QFTGate(n), range(n))
    return transpile(circuit, basis_gates=BASIS_GATES, optimization_level=0)


def build_grover(n, iterations, seed):
    """Grover search for a random marked state with a fixed number of iterations.

    The optimal count (~ pi/4 * sqrt(2^n)) would take too long, and every iteration has the same
    gates. Oracle and diffuser use a multi-controlled phase (MCP, pi), one diagonal pass each.
    """
    rng = np.random.default_rng(seed)
    marked = int(rng.integers(0, 2**n))
    zero_bits = [q for q in range(n) if not (marked >> q) & 1]
    circuit = QuantumCircuit(n, name="grover")
    circuit.h(range(n))
    for _ in range(iterations):
        # Oracle: |marked> -> -|marked>
        for q in zero_bits:
            circuit.x(q)
        circuit.mcp(np.pi, list(range(n - 1)), n - 1)
        for q in zero_bits:
            circuit.x(q)
        # Diffuser: 2|s><s| - I, up to a global phase of -1
        circuit.h(range(n))
        circuit.x(range(n))
        circuit.mcp(np.pi, list(range(n - 1)), n - 1)
        circuit.x(range(n))
        circuit.h(range(n))
    return circuit


def build_random(n, layers, seed):
    """Layers of random RX/RY/RZ on every qubit, then CX on randomly matched qubit pairs.

    The pairs need not be neighbours, so all qubits are used as targets.
    """
    rng = np.random.default_rng(seed)
    circuit = QuantumCircuit(n, name="random")
    for _ in range(layers):
        for q in range(n):
            gate = rng.integers(0, 3)
            angle = float(rng.uniform(0, 2 * np.pi))
            (circuit.rx, circuit.ry, circuit.rz)[gate](angle, q)
        order = rng.permutation(n)
        for a in range(0, n - 1, 2):
            circuit.cx(int(order[a]), int(order[a + 1]))
    return circuit


def to_gate_list(circuit):
    lines = [f"QUBITS {circuit.num_qubits}"]
    for instruction in circuit.data:
        name = instruction.operation.name
        if name == "barrier":
            continue
        if name not in GATE_NAMES:
            raise ValueError(f"unsupported gate: {name}")
        qubits = [str(circuit.find_bit(q).index) for q in instruction.qubits]
        angles = [f"{float(p):.17g}" for p in instruction.operation.params]
        lines.append(" ".join([GATE_NAMES[name], *qubits, *angles]))
    return lines


def count_gates(lines):
    """Return the number of gates per kind and per target qubit (non-diagonal gates only)."""
    kinds = Counter()
    targets = Counter()
    for line in lines[1:]:
        kind, *operands = line.split()
        kinds[kind] += 1
        if kind in DIAGONAL_GATES:
            continue
        if kind == "SWAP":
            targets[int(operands[0])] += 1
            targets[int(operands[1])] += 1
        elif kind == "CX":
            targets[int(operands[1])] += 1
        else:
            targets[int(operands[0])] += 1
    return kinds, targets


def write_reference(circuit, path):
    without_phase = circuit.copy()
    without_phase.global_phase = 0  # the gate list does not carry the global phase
    np.asarray(Statevector(without_phase).data, dtype=np.complex128).tofile(path)


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--n", type=int, nargs="+", default=[20, 22, 24])
    parser.add_argument("--test-n", type=int, nargs="+", default=[4, 6, 8, 10, 12],
                        help="small sizes for the accuracy test, written with references")
    parser.add_argument("--ref-max", type=int, default=12, help="largest n that gets a reference")
    parser.add_argument("--grover-iterations", type=int, default=5)
    parser.add_argument("--layers", type=int, default=10, help="layers of the random circuit")
    parser.add_argument("--seed", type=int, default=2026)
    parser.add_argument("--out", type=Path, default=DEFAULT_OUTPUT_DIR)
    return parser.parse_args()


def main():
    args = parse_args()
    (args.out / "ref").mkdir(parents=True, exist_ok=True)
    summary = ["circuit,n,gate_count,gate_kinds,target_histogram"]
    for n in sorted(set(args.n) | set(args.test_n)):
        seed = args.seed + n
        circuits = {
            "qft": build_qft(n, seed),
            "grover": build_grover(n, args.grover_iterations, seed),
            "random": build_random(n, args.layers, seed),
        }
        for name, circuit in circuits.items():
            lines = to_gate_list(circuit)
            path = args.out / f"{name}_n{n}.txt"
            path.write_text("\n".join(lines) + "\n")
            if n <= args.ref_max:
                write_reference(circuit, args.out / "ref" / f"{name}_n{n}.ref")
            kinds, targets = count_gates(lines)
            kind_text = ";".join(f"{kind}:{count}" for kind, count in sorted(kinds.items()))
            histogram = "|".join(str(targets[q]) for q in range(n))
            summary.append(f"{name},{n},{len(lines) - 1},{kind_text},{histogram}")
            print(f"{path}: {len(lines) - 1} gates  {dict(kinds)}")
    (args.out / "summary.csv").write_text("\n".join(summary) + "\n")


if __name__ == "__main__":
    main()
