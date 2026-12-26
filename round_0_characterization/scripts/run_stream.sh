#!/bin/bash
# run_stream.sh - STREAM over array size, thread count and cluster placement. Run on the board:
#   bash round_0_characterization/scripts/run_stream.sh
# Takes ~4-5 minutes. The largest size (60M elements) needs ~1.34 GiB of memory.
set -e
cd "$(dirname "$0")/../.."
source common/lib.sh
export RESULTS_DIR=round_0_characterization/results
mkdir -p bin
echo "free memory: $(awk '/MemAvailable/{print int($2/1024)}' /proc/meminfo) MB (at least 2000 MB needed)"
uptime

SIZES="2000000 10000000 40000000 60000000" # 15, 76, 305 and 458 MiB per array (x3 arrays)
for size in $SIZES; do
  gcc -O3 -march=rv64gcv -fopenmp -DSTREAM_ARRAY_SIZE="$size" -DNTIMES=20 \
    round_0_characterization/src/stream.c -o "bin/stream_$size"
done

echo "== 1) Array size x threads (spread)"
for size in $SIZES; do
  for threads in 1 2 4 8; do
    OMP_NUM_THREADS=$threads run_exp "stream_${size}_${threads}t" "./bin/stream_$size"
  done
done

echo "== 2) 10M elements, remaining thread counts"
for threads in 3 5 6 7; do
  OMP_NUM_THREADS=$threads run_exp "stream_10000000_${threads}t" ./bin/stream_10000000
done

echo "== 3) Cluster placement, 10M elements"
OMP_NUM_THREADS=2 OMP_PLACES="{0},{1}" run_exp stream_10M_2t_same_cluster ./bin/stream_10000000
OMP_NUM_THREADS=2 OMP_PLACES="{0},{4}" run_exp stream_10M_2t_different_cluster ./bin/stream_10000000
OMP_NUM_THREADS=4 OMP_PLACES="{0},{1},{2},{3}" run_exp stream_10M_4t_same_cluster ./bin/stream_10000000
OMP_NUM_THREADS=4 OMP_PLACES="{0},{1},{4},{5}" run_exp stream_10M_4t_2plus2 ./bin/stream_10000000
echo "== done"
