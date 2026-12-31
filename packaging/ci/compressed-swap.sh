#!/usr/bin/env bash
# Swap for the compiler that stays in memory, compressed to about a quarter. With only a swap file one job of the unit tests
# took 15 minutes instead of 13. What does not fit goes to the file that provision-compiler-memory.sh made.
set -euo pipefail
if ! sudo modprobe zram || ! test -e /sys/block/zram0; then echo 'This system has no compressed swap.'; exit 0; fi
echo zstd | sudo tee /sys/block/zram0/comp_algorithm >/dev/null
echo 40G | sudo tee /sys/block/zram0/disksize >/dev/null
echo 5G | sudo tee /sys/block/zram0/mem_limit >/dev/null
sudo mkswap /dev/zram0 >/dev/null
sudo swapon -p 100 /dev/zram0
# Read single pages: there is no disk whose neighbouring blocks come for free.
echo 0 | sudo tee /proc/sys/vm/page-cluster >/dev/null
swapon --show
