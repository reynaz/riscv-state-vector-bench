#!/bin/bash
# qemu_cache_sweep.sh - runs gs_sim for every q under QEMU user mode with the cache plugin and
# reports the L1 and L2 misses of an X60-like cache model WITHOUT a prefetcher.
#
# Model: L1D 32 KB 4-way, L1I 32 KB 4-way, L2 512 KB 16-way, 64 B lines, LRU.
# Needs: QEMU >= 8 built with --enable-plugins, libcache.so, a riscv64 cross compiler.
#
# Usage:  QEMU=/path/qemu-riscv64 PLUGIN=/path/libcache.so \
#           bash round_c_arch_sim/qemu_cache_sweep.sh [n] [parallel runs]
# Output: round_c_arch_sim/results/qemu_cache_n<n>.csv
#         Counts are those of ONE gate: the initialisation-only run (q=-1) is subtracted.
set -e
n=${1:-24}
parallel_runs=${2:-2}
QEMU=${QEMU:-qemu-riscv64}
PLUGIN=${PLUGIN:-libcache.so}
CC=${CC:-riscv64-linux-gnu-gcc-14}
PLUGIN_ARGS="dcachesize=32768,dassoc=4,dblksize=64,icachesize=32768,iassoc=4,iblksize=64"
PLUGIN_ARGS+=",l2=on,l2cachesize=524288,l2assoc=16,l2blksize=64,evict=lru,limit=3"

cd "$(dirname "$0")"
mkdir -p results bin logs
$CC -O3 -march=rv64gcv -static gs_sim.c -o bin/gs_sim

run_qubit() { # run_qubit <q>
  "$QEMU" -cpu rv64,v=true,vlen=256 -plugin "$PLUGIN,$PLUGIN_ARGS" -d plugin \
    -D "logs/n${n}_q$1.log" bin/gs_sim "$n" "$1" > /dev/null
}
export -f run_qubit
export QEMU PLUGIN PLUGIN_ARGS n
seq -1 $((n - 1)) | xargs -P "$parallel_runs" -I{} bash -c 'run_qubit {}'

python3 tools/summarize_qemu_cache.py logs "$n" | tee "results/qemu_cache_n$n.csv"
echo "saved: $(pwd)/results/qemu_cache_n$n.csv"
