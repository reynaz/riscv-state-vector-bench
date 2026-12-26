#!/bin/bash
# run_round_b.sh - compares simulator variants on real circuits (QFT, Grover, random).
# Run on the board:
#   bash round_b_circuit_sim/scripts/run_round_b.sh <stage>
# Stages (estimated time on an idle board):
#   test : build + correctness (n=4..12, all variants, AoS and SoA)        ~1 min
#   n20  : n=20, 1/2/4/8 threads spread + 2/4 close, 5 variants            ~8 min
#   n22  : n=22, 1/4 threads spread + 4 close, 5 variants                  ~20 min
#   n24  : n=24, 4 threads spread, 5 variants + 1 thread base/B13          ~40 min
#   soa  : n=22, 4 threads spread, AoS against SoA (base, B13)             ~4 min
#   all  : everything in this order
# Variants: base | B13 (chunk 2^13 = 64 KB) | B14 (128 KB) | R (remapping) | B13R
# Environment: REPS (measured repetitions, default 2), CIRCUITS
# Output: round_b_circuit_sim/results/<date>/
#         round_b_<circuit>_n<n>_<threads>t_<binding>_<variant>_<layout>_<time>.{csv,meta,log}
set -e
cd "$(dirname "$0")/../.."
source common/lib.sh
export RESULTS_DIR=round_b_circuit_sim/results
CIRCUIT_DIR=round_b_circuit_sim/circuits
REPS=${REPS:-2}
CIRCUITS=${CIRCUITS:-"qft grover random"}
ALL_VARIANTS="base B13 B14 R B13R"
mkdir -p bin

build() {
  gcc -O3 -march=rv64gcv -fopenmp round_b_circuit_sim/src/circsim.c -o bin/circsim_aos -lm
  gcc -O3 -march=rv64gcv -fopenmp -DSOA round_b_circuit_sim/src/circsim.c -o bin/circsim_soa -lm
}

variant_options() {
  case $1 in
    base) ;;
    B13) echo "-B 13" ;;
    B14) echo "-B 14" ;;
    R) echo "-R" ;;
    B13R) echo "-B 13 -R" ;;
  esac
}

# measure <n> <threads> <binding: spread|close> <layout: aos|soa> <variants...>
measure() {
  local n=$1 threads=$2 binding=$3 layout=$4 circuit variant
  shift 4
  for circuit in $CIRCUITS; do
    [ -f "$CIRCUIT_DIR/${circuit}_n$n.txt" ] || {
      echo "MISSING: $CIRCUIT_DIR/${circuit}_n$n.txt (generate it with tools/gen_circuits.py)"
      exit 1
    }
    for variant in "$@"; do
      # shellcheck disable=SC2046  # the options are meant to be split
      OMP_NUM_THREADS=$threads OMP_PLACES=cores OMP_PROC_BIND=$binding \
        run_exp "round_b_${circuit}_n${n}_${threads}t_${binding}_${variant}_${layout}" \
        "./bin/circsim_$layout" "$CIRCUIT_DIR/${circuit}_n$n.txt" -r "$REPS" $(variant_options "$variant")
    done
  done
}

stage_test() {
  local failures=0 total=0 layout circuit n options threads output
  build
  for layout in aos soa; do for circuit in qft grover random; do for n in 4 6 8 10 12; do
    for options in "" "-B 3" "-B 5" "-R" "-B 4 -R"; do for threads in 1 4; do
      # shellcheck disable=SC2086
      output=$(OMP_NUM_THREADS=$threads "./bin/circsim_$layout" "$CIRCUIT_DIR/${circuit}_n$n.txt" -r 1 \
        -c "$CIRCUIT_DIR/ref/${circuit}_n$n.ref" $options 2>&1 > /dev/null | grep ACCURACY || true)
      total=$((total + 1))
      if ! echo "$output" | grep -q 'OK$'; then
        failures=$((failures + 1))
        echo "FAILED: $layout $circuit n=$n '$options' threads=$threads: $output"
      fi
    done; done
  done; done; done
  echo "correctness: $total tests, $failures failed"
  [ $failures -eq 0 ] || exit 1
}

# shellcheck disable=SC2086
stage_n20() {
  for threads in 1 2 4 8; do measure 20 $threads spread aos $ALL_VARIANTS; done
  for threads in 2 4; do measure 20 $threads close aos $ALL_VARIANTS; done
}
# shellcheck disable=SC2086
stage_n22() {
  for threads in 1 4; do measure 22 $threads spread aos $ALL_VARIANTS; done
  measure 22 4 close aos $ALL_VARIANTS
}
# shellcheck disable=SC2086
stage_n24() {
  measure 24 4 spread aos $ALL_VARIANTS
  measure 24 1 spread aos base B13
}
stage_soa() {
  measure 22 4 spread soa base B13
  measure 22 4 spread aos base B13
}

uptime
case ${1:-} in
  test) stage_test ;;
  n20 | n22 | n24 | soa)
    build
    "stage_$1"
    ;;
  all)
    stage_test
    stage_n20
    stage_n22
    stage_n24
    stage_soa
    ;;
  *)
    sed -n 2,16p "$0"
    exit 1
    ;;
esac
echo "== done: $RESULTS_DIR/$(date +%F)"
