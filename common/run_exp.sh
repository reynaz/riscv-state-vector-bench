#!/bin/bash
# run_exp.sh - runs one measurement and records the state of the (shared) board next to it.
#
# Usage:   run_exp.sh <name> <command...>
# Example: RESULTS_DIR=round_b_circuit_sim/results OMP_NUM_THREADS=2 \
#            bash common/run_exp.sh sweep_2t ./bin/gate_sweep 24 10
#
# Output: $RESULTS_DIR/<date>/<name>_<time>.{csv,meta,log}   (RESULTS_DIR defaults to ./results)
#   .csv   stdout of the program (the measurements)
#   .meta  state of the system: load, users, frequency, temperature, ...
#   .log   stderr, including the output of OMP_DISPLAY_AFFINITY
set -e
if [ $# -lt 2 ]; then
  echo "usage: $0 <name> <command...>" >&2
  exit 1
fi

name=$1
shift
dir=${RESULTS_DIR:-results}/$(date +%F)
mkdir -p "$dir"
out="$dir/${name}_$(date +%H%M%S)"

# Thread placement is always explicit and logged
export OMP_PLACES=${OMP_PLACES:-cores}
export OMP_PROC_BIND=${OMP_PROC_BIND:-spread}
export OMP_DISPLAY_AFFINITY=TRUE

load=$(cut -d' ' -f1 /proc/loadavg)
if awk "BEGIN{exit !($load > 0.5)}"; then
  echo "WARNING: system load is $load, the result may be noisy" >&2
fi

{
  echo "date: $(date -Is)"
  echo "cmd: $*"
  echo "omp: NUM_THREADS=$OMP_NUM_THREADS PLACES=$OMP_PLACES PROC_BIND=$OMP_PROC_BIND"
  echo "load_before: $(cat /proc/loadavg)"
  echo "users: $(who | awk '{print $1}' | sort -u | wc -l)"
  echo "governor: $(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor 2> /dev/null)"
  echo "freq_khz: $(cat /sys/devices/system/cpu/cpu*/cpufreq/scaling_cur_freq 2> /dev/null | tr '\n' ' ')"
  echo "temp_mC: $(cat /sys/class/thermal/thermal_zone*/temp 2> /dev/null | tr '\n' ' ')"
  echo "mem_avail_MB: $(awk '/MemAvailable/{print int($2/1024)}' /proc/meminfo)"
  echo "thp: $(cat /sys/kernel/mm/transparent_hugepage/enabled 2> /dev/null)"
  echo "gcc: $(gcc --version | head -1)"
  echo "top_cpu:"
  ps -eo pcpu,comm --sort=-pcpu | head -6
} > "$out.meta"

"$@" > "$out.csv" 2> "$out.log"

echo "load_after: $(cat /proc/loadavg)" >> "$out.meta"
echo "saved: $out.{csv,meta,log}"
