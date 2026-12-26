#!/bin/bash
# install_gem5.sh - one-time setup of gem5 and a RISC-V cross compiler on Ubuntu 22.04 / 24.04
# (x86 cloud instance or arm64 virtual machine).
#
# Recommended: 8-16 cores, 32 GB RAM or more, 50 GB disk. Every parallel gem5 compile job needs
# 1-2 GB RAM; if the build stops with "Killed", lower JOBS.
#
# Usage: bash install_gem5.sh      (~5 min packages, ~45-90 min build on 8 cores; use tmux)
# Environment: JOBS (default: all cores)
#              GEM5_COMMIT  build this commit; the default is the current stable branch. The commit
#                           is written to ~/gem5_version.txt, so a second machine can use the same.
set -e
JOBS=${JOBS:-$(nproc)}

memory_gb=$(awk '/MemTotal/{print int($2/1024/1024)}' /proc/meminfo)
if [ "$memory_gb" -lt 16 ] && ! swapon --show | grep -q /swapfile; then
  echo "== ${memory_gb} GB RAM: adding 8 GB of swap"
  # Container-based machines may not allow swap; continue without it
  { sudo fallocate -l 8G /swapfile && sudo chmod 600 /swapfile &&
    sudo mkswap /swapfile && sudo swapon /swapfile; } ||
    echo "WARNING: could not add swap. If the build is killed, lower JOBS (for example JOBS=3)."
fi
free -h

echo "== 1) Packages"
sudo apt-get update
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y \
  build-essential git m4 scons zlib1g zlib1g-dev libprotobuf-dev protobuf-compiler \
  libprotoc-dev libgoogle-perftools-dev python3-dev python3-pip libboost-all-dev \
  pkg-config libhdf5-serial-dev libpng-dev libelf-dev tmux gcc-riscv64-linux-gnu
# gcc 14 is the major version used on the board
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y gcc-14-riscv64-linux-gnu ||
  echo "gcc-14-riscv64-linux-gnu is not available, riscv64-linux-gnu-gcc will be used"

echo "== 2) gem5 source"
cd ~
if [ ! -d gem5 ]; then
  if [ -n "$GEM5_COMMIT" ]; then
    git init -q gem5
    git -C gem5 remote add origin https://github.com/gem5/gem5.git
    git -C gem5 fetch --depth 1 origin "$GEM5_COMMIT"
    git -C gem5 checkout -q FETCH_HEAD
  else
    git clone --depth 1 --branch stable https://github.com/gem5/gem5.git
  fi
fi
cd gem5
git log -1 --format='gem5 commit: %H %cd' | tee ~/gem5_version.txt

echo "== 3) Build (RISCV, gem5.opt) with JOBS=$JOBS"
# On its first run the build asks to press Enter before it installs git hooks
echo | scons build/RISCV/gem5.opt -j"$JOBS"
ls -la build/RISCV/gem5.opt
echo "== done. Next: bash round_c_arch_sim/gem5/run_sweep.sh"
