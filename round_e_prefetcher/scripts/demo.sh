#!/bin/bash
# demo.sh - short live demo (~1 minute). Run on the board after run_round_e_circuits.sh, which
# builds the programs:
#   bash round_e_prefetcher/scripts/demo.sh
# Environment: REPS = repetitions inside each process (default 1),
#              N = fresh processes per variant (default 3, the fastest is kept)
set -e
cd "$(dirname "$0")/../.."
source common/lib.sh
CIRCUIT=round_b_circuit_sim/circuits/grover_n20.txt
REPS=${REPS:-1}
N=${N:-3}

echo
echo "=== Part 1: Which strides does the prefetcher hide?   (L2 ~ 19 ns, DRAM ~ 172 ns)"
echo
printf '  %-8s  %12s   %s\n' stride "ns per line" verdict
PMU_OFF=1 ./bin/pf_probe stride -m 256 -r 1 -c 0 2> /dev/null | awk -F, '
  $1=="stride" && ($2>=1024 || $2==64 || $2==128 || $2==256 || $2==512) {
    size = ($2>=1024) ? sprintf("%g KB", $2/1024) : sprintf("%d B", $2)
    verdict = ($8<35) ? "hidden by prefetcher" : ($8<100 ? "partly hidden" : "NOT prefetched -> full DRAM cost")
    printf "  %-8s  %12.1f   %s\n", size, $8, verdict }'

# A fresh process lands in one of two run modes (Grover base: 6.70 s or 7.22 s). Keeping the
# FASTEST of N processes compares all variants in the same mode.
best_ms() { # best_ms <circsim options...>
  for _ in $(seq "$N"); do
    OMP_NUM_THREADS=1 taskset -c 0 ./bin/circsim_aos "$CIRCUIT" -r "$REPS" "$@" 2> /dev/null |
      tail -n +2 | cut -d, -f11
  done | sort -n | head -1
}
print_row() { # print_row <label> <time_ms>
  awk -v label="$1" -v t="$2" -v base="$base" \
    'BEGIN{printf "  %-40s %7.2f s   %+.1f%%\n", label, t/1000, (t/base-1)*100}'
}

echo
echo "=== Part 2: Grover circuit, 20 qubits, 1 thread on core 0   (best of $N runs each, ~1 min)"
echo
base=$(best_ms)
touch_ms=$(best_ms -T 7,8)
blocking_ms=$(best_ms -B 13)
printf '  %-40s %9s   %s\n' variant time "vs base"
print_row "base" "$base"
print_row "pre-touch on q7,q8 (software read-ahead)" "$touch_ms"
print_row "blocking (chunks of 2^13 amplitudes)" "$blocking_ms"
echo
