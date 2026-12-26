#!/usr/bin/env python3
"""Compute an fp64 reference state for a gate list without Qiskit.

An independent NumPy implementation of the gates, used to check the references written by
gen_circuits.py and to make references for larger circuits.

Usage: python3 paper_checks/fp64_reference.py <circuit.txt> <output.ref>
"""
import cmath
import math
import sys
from pathlib import Path

import numpy as np

HADAMARD = np.array([[1, 1], [1, -1]]) / math.sqrt(2)
PAULI_X = np.array([[0, 1], [1, 0]])


def rotation(gate, angle):
    c, s = math.cos(angle / 2), math.sin(angle / 2)
    if gate == "RX":
        return np.array([[c, -1j * s], [-1j * s, c]])
    return np.array([[c, -s], [s, c]])


def apply_matrix(state, target, matrix, control_mask=0):
    """Apply a 2x2 matrix to the target qubit where all control bits are 1."""
    index = np.arange(state.size)
    i = index[((index >> target) & 1 == 0) & (index & control_mask == control_mask)]
    j = i | (1 << target)
    a, b = state[i], state[j]
    state[i] = matrix[0, 0] * a + matrix[0, 1] * b
    state[j] = matrix[1, 0] * a + matrix[1, 1] * b


def apply_phase(state, qubits, angle):
    """Multiply the amplitudes in which all given qubits are 1 by exp(i * angle)."""
    mask = sum(1 << q for q in qubits)
    index = np.arange(state.size)
    state[index & mask == mask] *= cmath.exp(1j * angle)


def apply_swap(state, a, b):
    index = np.arange(state.size)
    i = index[((index >> a) & 1 == 1) & ((index >> b) & 1 == 0)]
    j = i ^ (1 << a) ^ (1 << b)
    state[i], state[j] = state[j], state[i]


def apply_gate(state, gate, operands):
    if gate == "H":
        apply_matrix(state, int(operands[0]), HADAMARD)
    elif gate == "X":
        apply_matrix(state, int(operands[0]), PAULI_X)
    elif gate in ("RX", "RY"):
        apply_matrix(state, int(operands[0]), rotation(gate, float(operands[1])))
    elif gate == "RZ":
        half_angle = float(operands[1]) / 2
        bit = (np.arange(state.size) >> int(operands[0])) & 1
        state *= np.where(bit, cmath.exp(1j * half_angle), cmath.exp(-1j * half_angle))
    elif gate == "CX":
        apply_matrix(state, int(operands[1]), PAULI_X, control_mask=1 << int(operands[0]))
    elif gate == "CZ":
        apply_phase(state, [int(q) for q in operands], math.pi)
    elif gate in ("P", "CP", "MCP"):
        apply_phase(state, [int(q) for q in operands[:-1]], float(operands[-1]))
    elif gate == "SWAP":
        apply_swap(state, int(operands[0]), int(operands[1]))
    else:
        raise ValueError(f"unsupported gate: {gate}")


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    lines = [line.split() for line in Path(sys.argv[1]).read_text().splitlines()
             if line.strip() and not line.startswith("#")]
    n = int(lines[0][1])
    state = np.zeros(2**n, dtype=np.complex128)
    state[0] = 1
    for gate, *operands in lines[1:]:
        apply_gate(state, gate, operands)
    state.tofile(sys.argv[2])


if __name__ == "__main__":
    main()
