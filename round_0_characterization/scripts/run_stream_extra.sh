#!/bin/bash
# run_stream_extra.sh - follow-up STREAM runs. Run on the board after run_stream.sh (~2-3 minutes):
#   bash round_0_characterization/scripts/run_stream_extra.sh
# 1) 40M elements: repeat with OFFSET=0 and with OFFSET=128 (1 KB gap between the arrays)
# 2) 60M elements, 2 threads: repeat
# 3) 6 threads: spread (2+4, unbalanced) against a balanced placement (3+3)
set -e
cd "$(dirname "$0")/../.."
source common/lib.sh
export RESULTS_DIR=round_0_characterization/results
OUT_DIR=$RESULTS_DIR/$(date +%F)
mkdir -p "$OUT_DIR"
uptime

gcc -O3 -march=rv64gcv -fopenmp -DSTREAM_ARRAY_SIZE=40000000 -DNTIMES=20 -DOFFSET=128 \
  round_0_characterization/src/stream.c -o bin/stream_40000000_off128

echo "== Array addresses, and their distance modulo the page size"
for program in stream_10000000 stream_40000000 stream_40000000_off128 stream_60000000; do
  echo "--- $program"
  nm "bin/$program" | awk '$3=="a"||$3=="b"||$3=="c"{print $3, $1}' | sort -k2 |
    while read -r array address; do
      echo "$array address=0x$address  address%4096=$((16#$address % 4096))"
    done
done | tee "$OUT_DIR/array_layout_$(date +%H%M%S).txt"

echo "== 1) 40M elements"
OMP_NUM_THREADS=1 run_exp stream_40M_1t_repeat ./bin/stream_40000000
OMP_NUM_THREADS=1 run_exp stream_40M_1t_off128 ./bin/stream_40000000_off128
OMP_NUM_THREADS=8 run_exp stream_40M_8t_repeat ./bin/stream_40000000
OMP_NUM_THREADS=8 run_exp stream_40M_8t_off128 ./bin/stream_40000000_off128

echo "== 2) 60M elements, 2 threads"
OMP_NUM_THREADS=2 run_exp stream_60M_2t_repeat ./bin/stream_60000000

echo "== 3) Placement of 6 threads, 10M elements"
OMP_NUM_THREADS=6 run_exp stream_10M_6t_spread_2plus4 ./bin/stream_10000000
OMP_NUM_THREADS=6 OMP_PLACES="{0},{1},{2},{4},{5},{6}" run_exp stream_10M_6t_balanced_3plus3 ./bin/stream_10000000
echo "== done: $OUT_DIR"
