#!/bin/bash
# run_round_e.sh - identifies the X60 prefetcher and tests blocking at q=7-8. Run on the board:
#   bash round_e_prefetcher/scripts/run_round_e.sh
# Takes ~5-8 minutes, twice as long if the prefetcher can be switched off (see firmware/README.md).
# Environment: CORE (default 0), N (qubits for gate_pf, default 22)
set -e
cd "$(dirname "$0")/../.."
source common/lib.sh
CORE=${CORE:-0}
N=${N:-22}
OUT_DIR=round_e_prefetcher/results/$(date +%F)
TIME=$(date +%H%M%S)
PF_SWITCH=/proc/x60_pf
SYSINFO=$OUT_DIR/sysinfo_$TIME.txt
mkdir -p bin "$OUT_DIR"
uptime
confirm_if_busy

echo "== 0) System information"
set +e # some of these files may not exist
{
  echo "### uname"
  uname -a
  echo "### loadavg"
  cat /proc/loadavg
  echo "### transparent huge pages"
  cat /sys/kernel/mm/transparent_hugepage/{enabled,defrag}
  echo "### governor and frequency of cpu$CORE"
  cat /sys/devices/system/cpu/cpu"$CORE"/cpufreq/scaling_{governor,cur_freq}
  echo "### perf_event_paranoid"
  cat /proc/sys/kernel/perf_event_paranoid
  echo "### cpuidle of cpu$CORE"
  grep -H . /sys/devices/system/cpu/cpu"$CORE"/cpuidle/state*/{name,disable,usage}
  echo "### $PF_SWITCH"
  cat $PF_SWITCH
  echo "### firmware"
  dmesg | grep -i -E "opensbi|sbi specification|sbi implementation|x60pf" | head
} > "$SYSINFO" 2>&1
set -e

echo "== 1) Build"
gcc -O2 -march=rv64gc -fno-tree-vectorize -Wall round_e_prefetcher/src/pf_probe.c -o bin/pf_probe
gcc -O3 -march=rv64gc -Wall round_e_prefetcher/src/gate_pf.c -o bin/gate_pf -lm

echo "== 2) Correctness: every mode must match base"
PMU_OFF=1 ./bin/gate_pf check 16 -b 12 | tee "$OUT_DIR/gate_pf_check_$TIME.txt" | tail -1
grep -q "check OK" "$OUT_DIR/gate_pf_check_$TIME.txt" || {
  echo "STOP: gate_pf gives wrong results"
  exit 1
}

probe_and_gates() { # probe_and_gates <label: pfon|pfoff>
  echo "== pf_probe all [$1] (~1-3 min)"
  ./bin/pf_probe all -m 256 -r 3 -c "$CORE" > "$OUT_DIR/pf_probe_$1_$TIME.csv"
  echo "== gate_pf q, n=$N [$1] (~1-2 min)"
  ./bin/gate_pf q "$N" -r 3 -c "$CORE" -b 13 > "$OUT_DIR/gate_pf_q_n${N}_$1_$TIME.csv"
}

echo "== 3) Prefetcher on (normal state)"
probe_and_gates pfon

echo "== 4) stride and chunks with huge pages: does the page boundary effect disappear?"
./bin/pf_probe stride -m 256 -r 3 -c "$CORE" -H > "$OUT_DIR/pf_probe_stride_thp_$TIME.csv"
./bin/pf_probe chunks -m 256 -r 3 -c "$CORE" -H > "$OUT_DIR/pf_probe_chunks_thp_$TIME.csv"
grep -i AnonHugePages /proc/meminfo >> "$SYSINFO"

echo "== 5) stride without counters: do the counters disturb the measurement?"
PMU_OFF=1 ./bin/pf_probe stride -m 256 -r 3 -c "$CORE" > "$OUT_DIR/pf_probe_stride_nopmu_$TIME.csv"

echo "== 6) Fused k-qubit gates, n=$N (~1-2 min)"
./bin/gate_pf k "$N" -r 3 -c "$CORE" -b 13 > "$OUT_DIR/gate_pf_k_n${N}_$TIME.csv"

echo "== 7) Prefetcher off"
if [ -w $PF_SWITCH ]; then
  trap 'echo 1 > $PF_SWITCH; cat $PF_SWITCH' EXIT # always switch it back on
  echo 0 > $PF_SWITCH
  tee -a "$SYSINFO" < $PF_SWITCH
  probe_and_gates pfoff
  tee "$OUT_DIR/x60pf_after_pfoff_$TIME.txt" < $PF_SWITCH # was it still off at the end?
else
  echo "   $PF_SWITCH is missing or not writable -> skipped (see firmware/README.md)"
fi
echo "== done: $OUT_DIR"
