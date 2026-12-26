#!/bin/bash
# run_sweep.sh - runs gs_sim in gem5 for every prefetcher configuration and target qubit.
#
# Usage, after install_gem5.sh:
#   bash round_c_arch_sim/gem5/run_sweep.sh
#   N=20 QUBITS="5 6 7 8" PREFETCHERS="none:none stride:none" bash round_c_arch_sim/gem5/run_sweep.sh
# One run at n=20 takes ~1-2 min (MinorCPU simulates ~0.5-1 M instructions/s).
# Finished runs are kept in m5out/ and skipped the next time.
# Output: round_c_arch_sim/results/gem5_n<N>_summary.csv
set -e
cd "$(dirname "$0")"
GEM5=${GEM5:-$HOME/gem5/build/RISCV/gem5.opt}
N=${N:-20}
QUBITS=${QUBITS:-"0 3 4 5 6 7 8 9 10 11"} # q=0 is the reference for the slowdown
PREFETCHERS=${PREFETCHERS:-"none:none stride:none none:stride tagged:stride stride:bop stride:spp stride:ampm ampm:none"} # L1:L2
JOBS=${JOBS:-$(nproc)}
CC=${CC:-$(command -v riscv64-linux-gnu-gcc-14 || command -v riscv64-linux-gnu-gcc)}
mkdir -p bin m5out ../results

if [ ! -f bin/gs_sim ]; then
  "$CC" -O3 -march=rv64gc -static ../gs_sim.c -o bin/gs_sim
fi
sha256sum bin/gs_sim | tee ../results/gs_sim_sha256.txt

run_one() { # run_one <l1:l2> <q>
  local l1=${1%%:*} l2=${1##*:} q=$2
  local out="m5out/n${N}_${l1}_${l2}_q$q"
  grep -q simSeconds "$out/stats.txt" 2> /dev/null && return 0
  if "$GEM5" -d "$out" x60_se.py --bin bin/gs_sim --args "$N $q" --l1pf "$l1" --l2pf "$l2" \
    > "$out.log" 2>&1; then
    echo "done: $1 q=$q"
  else
    echo "FAILED: $1 q=$q (see $out.log)"
  fi
}
export -f run_one
export GEM5 N

for prefetcher in $PREFETCHERS; do
  for q in -1 $QUBITS; do # q=-1: initialisation only
    echo "$prefetcher $q"
  done
done | xargs -P "$JOBS" -L1 bash -c 'run_one "$0" "$1"'

python3 ../tools/summarize_gem5.py m5out "../results/gem5_n${N}_summary.csv" --n "$N"
