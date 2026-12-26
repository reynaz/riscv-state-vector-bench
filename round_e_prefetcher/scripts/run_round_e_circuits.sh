#!/bin/bash
# run_round_e_circuits.sh - sequential pre-read for slow qubits (circsim -T 7,8) on real circuits,
# plus fused gates and a control run without counters. Run on the board (~12-14 minutes):
#   bash round_e_prefetcher/scripts/run_round_e_circuits.sh
# Variants: base | T (pre-read on q7, q8) | R78 (remapping, slow = 7,8) | B13 | B13T | B13R78
# Environment: REPS (default 3)
set -e
cd "$(dirname "$0")/../.."
source common/lib.sh
CIRCUIT_DIR=round_b_circuit_sim/circuits
REPS=${REPS:-3}
TIME=$(date +%H%M%S)
OUT_DIR=round_e_prefetcher/results/$(date +%F)_circuits
SUMMARY=$OUT_DIR/summary_$TIME.csv
TIME_COLUMN=11 # time_ms in the output of circsim
mkdir -p bin "$OUT_DIR"
uptime
confirm_if_busy
{
  uname -a
  cat /proc/loadavg /sys/devices/system/cpu/cpu0/cpufreq/scaling_{governor,cur_freq}
} > "$OUT_DIR/sysinfo_$TIME.txt" 2>&1 || true

echo "== 1) Build"
gcc -O3 -march=rv64gcv -fopenmp round_b_circuit_sim/src/circsim.c -o bin/circsim_aos -lm
gcc -O2 -march=rv64gc -fno-tree-vectorize round_e_prefetcher/src/pf_probe.c -o bin/pf_probe
gcc -O3 -march=rv64gc round_e_prefetcher/src/gate_pf.c -o bin/gate_pf -lm

echo "== 2) Correctness"
failures=0
total=0
for circuit in qft grover random; do for n in 10 12; do
  for options in "-T 0,1,2,3,4,5,6,7,8,9,10,11" "-B 4 -T 0,1,2,3" "-B 6 -T 2,5" "-B 5 -R -T 1,3,4"; do
    for threads in 1 4; do
      # shellcheck disable=SC2086  # the options are meant to be split
      output=$(OMP_NUM_THREADS=$threads ./bin/circsim_aos "$CIRCUIT_DIR/${circuit}_n$n.txt" -r 1 \
        -c "$CIRCUIT_DIR/ref/${circuit}_n$n.ref" $options 2>&1 > /dev/null | grep ACCURACY || true)
      total=$((total + 1))
      if ! echo "$output" | grep -q 'OK$'; then
        failures=$((failures + 1))
        echo "FAILED: $circuit n=$n '$options' threads=$threads: $output"
      fi
    done
  done
done; done
echo "correctness: $total tests, $failures failed" | tee "$OUT_DIR/correctness_$TIME.txt"
[ $failures -eq 0 ] || exit 1

variant_options() {
  case $1 in
    base) ;;
    T) echo "-T 7,8" ;;
    R78) echo "-R -S 7,8" ;;
    B13) echo "-B 13" ;;
    B13T) echo "-B 13 -T 7,8" ;;
    B13R78) echo "-B 13 -R -S 7,8" ;;
  esac
}

echo "== 3) Circuits, n=20 (~9-10 min)"
echo "circuit,threads,variant,median_ms" > "$SUMMARY"
for threads in 1 4 8; do for circuit in qft random grover; do
  for variant in base T R78 B13 B13T B13R78; do
    out="$OUT_DIR/circuits_${circuit}_n20_${threads}t_${variant}_$TIME"
    # shellcheck disable=SC2046
    OMP_NUM_THREADS=$threads OMP_PLACES=cores OMP_PROC_BIND=spread \
      ./bin/circsim_aos "$CIRCUIT_DIR/${circuit}_n20.txt" -r "$REPS" $(variant_options $variant) \
      > "$out.csv" 2> "$out.log"
    echo "$circuit,$threads,$variant,$(csv_median "$out.csv" $TIME_COLUMN)" | tee -a "$SUMMARY"
  done
done; done

echo "== 4) Fused gates and the stride test without counters (~2-3 min)"
./bin/gate_pf k 22 -r 3 -c 0 -b 13 > "$OUT_DIR/gate_pf_k_n22_$TIME.csv"
PMU_OFF=1 ./bin/pf_probe stride -m 256 -r 3 -c 0 > "$OUT_DIR/pf_probe_stride_nopmu_$TIME.csv"

echo "== Summary"
column -t -s, "$SUMMARY" 2> /dev/null || cat "$SUMMARY"
echo "== done: $OUT_DIR"
