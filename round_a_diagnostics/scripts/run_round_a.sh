#!/bin/bash
# run_round_a.sh - diagnostics: PMU events, cache and DRAM latency, software prefetch.
# Run on the board (~6-8 minutes):
#   bash round_a_diagnostics/scripts/run_round_a.sh
set -e
cd "$(dirname "$0")/../.."
source common/lib.sh
export RESULTS_DIR=round_a_diagnostics/results
OUT_DIR=$RESULTS_DIR/$(date +%F)
mkdir -p bin "$OUT_DIR"
uptime
confirm_if_busy

echo "== 0) Build"
gcc -O2 -pthread round_a_diagnostics/src/lat_chase.c -o bin/lat_chase
gcc -O2 round_a_diagnostics/src/pmu_scan.c -o bin/pmu_scan
gcc -O2 round_a_diagnostics/src/zicbop_test.c -o bin/zicbop_test
build_and_check_gate_sweep

# Which PMUs exist, how the device tree maps events, cache geometry, ISA string
discover_pmu() {
  echo "### uname"
  uname -a
  echo "### cpuinfo (first core)"
  awk '/^$/{exit} {print}' /proc/cpuinfo
  echo "### perf_event_paranoid"
  cat /proc/sys/kernel/perf_event_paranoid
  echo "### /sys/bus/event_source/devices"
  for device in /sys/bus/event_source/devices/*; do
    echo "--- $(basename "$device") (type=$(cat "$device/type"), cpumask=$(cat "$device/cpumask"))"
    for file in "$device"/format/* "$device"/events/*; do
      [ -f "$file" ] && echo "  ${file#"$device"/}: $(cat "$file")"
    done
  done
  echo "### platform devices (ddr/dmc/pmu/mem/ciu)"
  ls /sys/bus/platform/devices | grep -i -E 'ddr|dmc|pmu|mem|ciu|ccu' || echo "(none)"
  echo "### device tree: pmu nodes"
  find /proc/device-tree/ -maxdepth 3 -iname '*pmu*' | while read -r node; do
    echo "--- $node"
    for property in "$node"/*; do
      [ -f "$property" ] || continue
      echo "  $(basename "$property"):"
      od -An -tx4 --endian=big "$property" | head -40 | sed 's/^/    /'
    done
  done
  echo "### device tree: riscv,isa-extensions (cpu0)"
  tr '\0' ' ' < /proc/device-tree/cpus/cpu@0/riscv,isa-extensions
  echo
  echo "### caches"
  for cpu in 0 4; do
    for index in /sys/devices/system/cpu/cpu$cpu/cache/index*; do
      echo "cpu$cpu L$(cat "$index/level") $(cat "$index/type") $(cat "$index/size")" \
        "ways=$(cat "$index/ways_of_associativity") line=$(cat "$index/coherency_line_size")" \
        "sets=$(cat "$index/number_of_sets") shared=$(cat "$index/shared_cpu_list")"
    done
  done
  echo "### dmesg pmu"
  dmesg | grep -i -E 'pmu|perf' | head -20
}

PMU_FILE=$OUT_DIR/pmu_discovery_$(date +%H%M%S).txt
echo "== 1) PMU discovery -> $PMU_FILE"
set +e # some of these files may not exist
discover_pmu > "$PMU_FILE" 2>&1
set -e
grep -A3 'event_source' "$PMU_FILE" | head -20

echo "== 2) Scan of the raw PMU events (~1-2 min)"
run_exp pmu_scan ./bin/pmu_scan 0x00 0xff

echo "== 3) Latency: page mode (4 KB .. 256 MB) and full mode (4 KB .. 64 MB)"
run_exp lat_page_c0 ./bin/lat_chase -m page -s 4 -S 262144 -c 0
run_exp lat_full_c0 ./bin/lat_chase -m full -s 4 -S 65536 -c 0
run_exp lat_page_c4 ./bin/lat_chase -m page -s 128 -S 2048 -c 4

echo "== 4) Shared L2: two threads at the same time, each with its own buffer (128 KB .. 1 MB)"
run_exp lat2_same_cluster_0_1 ./bin/lat_chase -m page -s 128 -S 1024 -c 0,1
run_exp lat2_different_cluster_0_4 ./bin/lat_chase -m page -s 128 -S 1024 -c 0,4

echo "== 5) Software prefetch (Zicbop)"
run_exp zicbop ./bin/zicbop_test

echo "== 6) gate_sweep with hardware counters: n=15 (fits in L2) and n=20 (size used in QEMU and gem5)"
GS_HWCNT=1 OMP_NUM_THREADS=1 OMP_PLACES="{0}" run_exp v4_n15_hw_1t ./bin/gate_sweep 15 50
GS_HWCNT=1 OMP_NUM_THREADS=1 OMP_PLACES="{0}" run_exp v4_n20_hw_1t ./bin/gate_sweep 20 20

echo "== 7) gate_sweep without binding: 1, 2, 4 threads (n=24)"
for threads in 1 2 4; do
  OMP_NUM_THREADS=$threads OMP_PROC_BIND=false run_exp "v4_unbound_${threads}t" ./bin/gate_sweep 24 5
done

echo "== 8) gate_sweep with 6 threads, balanced 3+3 (n=24)"
OMP_NUM_THREADS=6 OMP_PLACES="{0},{1},{2},{4},{5},{6}" OMP_PROC_BIND=true \
  run_exp v4_6t_balanced_3plus3 ./bin/gate_sweep 24 5
echo "== done: $OUT_DIR"
