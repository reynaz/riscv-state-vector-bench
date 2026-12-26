#!/bin/bash
# run_round_d.sh - real DRAM -> CPU bandwidth (SpacemiT ddraxi_mon, /dev/ddr_bw), instead of the
# "effective" bandwidth that gate_sweep derives from the time. Run on the board (~5-8 minutes):
#   bash round_d_dram_bw/scripts/run_round_d.sh
# Needs read access to /dev/ddr_bw. Never run it next to another program that uses the device:
# the kernel driver can crash the board.
set -e
cd "$(dirname "$0")/../.."
source common/lib.sh
export RESULTS_DIR=round_d_dram_bw/results
OUT_DIR=$RESULTS_DIR/$(date +%F)
mkdir -p bin "$OUT_DIR"
uptime
confirm_if_busy

echo "== 0) Check /dev/ddr_bw"
set +e # some of these files may not exist
{
  echo "### kernel"
  uname -a
  echo "### driver"
  ls -l /dev/ddr_bw /sys/bus/platform/devices/c0058500.ddraxi_mon/driver
  echo "### dmesg"
  dmesg | grep -i -E 'ddrbw|ddraxi|ddr_bw' | head
  echo "### devfreq"
  cat /sys/class/devfreq/*/cur_freq
} > "$OUT_DIR/ddr_device_$(date +%H%M%S).txt" 2>&1
set -e
if [ ! -e /dev/ddr_bw ]; then
  echo "STOP: /dev/ddr_bw does not exist on this kernel."
  exit 1
fi
if [ ! -r /dev/ddr_bw ]; then
  echo "/dev/ddr_bw is readable by root only. Granting read access until the next reboot:"
  sudo chmod a+r /dev/ddr_bw || {
    echo "STOP: ask an administrator to run: sudo chmod a+r /dev/ddr_bw"
    exit 1
  }
fi

echo "== 1) Build"
gcc -O2 -Ibenchmark/src round_d_dram_bw/src/ddrbw_mon.c -o bin/ddrbw_mon
gcc -O3 -march=rv64gcv -fopenmp -Ibenchmark/src round_d_dram_bw/src/gate_sweep_ddr.c -o bin/gate_sweep_ddr
gcc -O3 -march=rv64gcv -fopenmp -DSTREAM_ARRAY_SIZE=10000000 -DNTIMES=20 \
  round_0_characterization/src/stream.c -o bin/stream_10000000

latest() { find "$OUT_DIR" -name "$1_*.csv" | sort | tail -1; }

echo "== 2) Port table and background traffic (row 4 must be named CPU)"
run_exp probe ./bin/ddrbw_mon probe
run_exp idle ./bin/ddrbw_mon idle 3
cat "$(latest probe)"

echo "== 3) Calibration with known traffic (cpu_read_mb must be close to expected_read_mb, ~1074)"
OMP_NUM_THREADS=1 OMP_PLACES="{0}" run_exp calib ./bin/ddrbw_mon calib 256
grep -v '^#' "$(latest calib)" | cut -d, -f1-5,11,12

echo "== 4) gate_sweep_ddr, n=24 (128 MB)"
for threads in 1 2 4 8; do
  OMP_NUM_THREADS=$threads run_exp "gsddr_n24_${threads}t" ./bin/gate_sweep_ddr 24 3
done

echo "== 5) gate_sweep_ddr, n=20 (8 MB)"
for threads in 1 2 4 8; do
  OMP_NUM_THREADS=$threads run_exp "gsddr_n20_${threads}t" ./bin/gate_sweep_ddr 20 20
done

echo "== 6) Cross-check: STREAM under ddrbw_mon"
for threads in 1 4; do
  OMP_NUM_THREADS=$threads run_exp "stream_ddr_${threads}t" ./bin/ddrbw_mon run ./bin/stream_10000000
done

echo "== Summary, n=24"
for f in "$OUT_DIR"/gsddr_n24_*t_*.csv; do
  awk -F, 'NR>1 && ($3==0||$3==5||$3==7||$3==8||$3==9) {
    printf "  %st q=%-2s %8s ms  model %6s GB/s  read %6s  write %6s  read ratio %s\n", $2,$3,$6,$8,$9,$10,$15 }' "$f"
done
echo "== done: $OUT_DIR"
