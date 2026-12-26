#!/bin/bash
# run_gate_sweep_diag.sh - diagnostic runs of gate_sweep. Run on the board (~8 minutes):
#   bash round_0_characterization/scripts/run_gate_sweep_diag.sh
set -e
cd "$(dirname "$0")/../.."
source common/lib.sh
export RESULTS_DIR=round_0_characterization/results
OUT_DIR=$RESULTS_DIR/$(date +%F)
mkdir -p bin "$OUT_DIR"

echo "== 1) Build, speed check and inspection of the compiled code"
build_and_check_gate_sweep
objdump -d bin/gate_sweep > "$OUT_DIR/gate_sweep.asm"
{
  gcc --version | head -1
  echo "nproc: $(nproc)"
  echo "perf_event_paranoid: $(cat /proc/sys/kernel/perf_event_paranoid)"
  echo "lines with prefetch: $(grep -ci prefetch "$OUT_DIR/gate_sweep.asm" || true)"
  echo "lines with vsetvli: $(grep -c vsetvli "$OUT_DIR/gate_sweep.asm" || true)"
  echo "OpenMP functions:"
  grep '_omp_fn' "$OUT_DIR/gate_sweep.asm" | grep '>:' || true
} | tee "$OUT_DIR/build_$(date +%H%M%S).txt"

echo "== 2) Hardware counters, 1 thread, core 0"
GS_HWCNT=1 OMP_NUM_THREADS=1 OMP_PLACES="{0}" run_exp v4_hw_1t ./bin/gate_sweep 24 5

echo "== 3) Other order: all qubits in every repetition"
OMP_NUM_THREADS=1 OMP_PLACES="{0}" run_exp v4_rorder_1t ./bin/gate_sweep 24 5 r

echo "== 4) Thread sweep 1..8 (spread)"
for threads in 1 2 3 4 5 6 7 8; do
  OMP_NUM_THREADS=$threads run_exp "v4_spread_${threads}t" ./bin/gate_sweep 24 5
done

echo "== 5) 8 threads without binding (the OS may move them)"
OMP_NUM_THREADS=8 OMP_PROC_BIND=false run_exp v4_unbound_8t ./bin/gate_sweep 24 5

echo "== 6) Array size: n = 20, 22, 26 with 4 and 8 threads (n = 24 is in step 4)"
for n in 20 22 26; do
  for threads in 4 8; do
    OMP_NUM_THREADS=$threads run_exp "v4_n${n}_${threads}t" ./bin/gate_sweep "$n" 5
  done
done

echo "== 7) Data in cache: 1 thread, core 0"
# n=11: 16 KB fits in L1 (32 KB); n=15: 256 KB fits in L2 (512 KB). Compare the time per pair with
# n=24 (128 MiB, DRAM) from step 4.
for n in 11 15; do
  OMP_NUM_THREADS=1 OMP_PLACES="{0}" run_exp "v4_n${n}_1t" ./bin/gate_sweep "$n" 50
done
echo "== done: $OUT_DIR"
