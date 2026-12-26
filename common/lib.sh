# shellcheck shell=bash
# lib.sh - helpers shared by the measurement scripts. Source it after changing to the repository root.

# Every run goes through run_exp.sh, which records the state of the board next to the result.
# It is started with bash, so it also works when a copy lost its executable bit.
run_exp() { bash ./common/run_exp.sh "$@"; }

# Ask before measuring on a board that somebody else is using.
confirm_if_busy() {
  local load
  load=$(cut -d' ' -f1 /proc/loadavg)
  if awk "BEGIN{exit !($load > 0.5)}"; then
    echo "WARNING: load is $load, somebody else may be using the board. Enter to continue, Ctrl-C to stop."
    read -r
  fi
}

# Median of column $2 of CSV file $1 (header skipped).
csv_median() {
  tail -n +2 "$1" | cut -d, -f"$2" | sort -n | awk '{a[NR]=$1} END{print a[int((NR+1)/2)]}'
}

# Build gate_sweep and make sure that it runs at its usual speed (q=0 at n=24: ~157 ms).
build_and_check_gate_sweep() {
  local q0_ms
  gcc -O3 -march=rv64gcv -fopenmp common/gate_sweep.c -o bin/gate_sweep
  q0_ms=$(OMP_NUM_THREADS=1 OMP_PLACES="{0}" OMP_PROC_BIND=true ./bin/gate_sweep 24 1 2> /dev/null |
    awk -F, 'NR==2{print $4}')
  echo "gate_sweep, q=0: $q0_ms ms (expected ~157 ms)"
  if awk "BEGIN{exit !($q0_ms > 200)}"; then
    echo "STOP: gate_sweep is slower than expected, the measurements would not be comparable."
    exit 1
  fi
}
