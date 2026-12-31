#!/usr/bin/env bash
# Swap for the compiler that stays in memory, compressed to about a quarter. With only a swap file one job of the unit tests
# took 15 minutes instead of 13. What does not fit goes to the file that provision-compiler-memory.sh made.
set -euo pipefail
add() {
  sudo modprobe zram || return
  # A new device: the system may be using the first one already.
  local id; id=$(sudo cat /sys/class/zram-control/hot_add) || return
  local settings=/sys/block/zram$id
  echo zstd | sudo tee "$settings/comp_algorithm" >/dev/null || return
  echo 40G | sudo tee "$settings/disksize" >/dev/null || return
  echo 5G | sudo tee "$settings/mem_limit" >/dev/null || return
  sudo mkswap "/dev/zram$id" >/dev/null || return
  sudo swapon -p 100 "/dev/zram$id" || return
  # Read single pages: there is no disk whose neighbouring blocks come for free.
  echo 0 | sudo tee /proc/sys/vm/page-cluster >/dev/null
}
add || echo '::warning::no compressed swap, only the file'
swapon --show
