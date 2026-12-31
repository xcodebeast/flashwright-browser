#!/usr/bin/env bash
# limited.sh MINUTES COMMAND…: runs a command of the compiler, and stops it with exit code 124 after so many minutes.
# On Linux it gets a part of a runner's 16 GB, and swap for the rest. Without a limit it takes everything, and GitHub loses the
# machine together with its log. Every 5 minutes this says how far it is, on stderr.
set -euo pipefail
minutes=$1; shift
if test "$(uname -s)" != Linux; then exec "$@"; fi
group=/sys/fs/cgroup/compile
sudo mkdir -p $group
# Compressed swap needs 3 to 5 GB itself.
# COMPILER_MEMORY sets another part, for a compile that needs more swap than others.
if grep -q zram /proc/swaps; then memory=${COMPILER_MEMORY:-10G}; else memory=13G; fi
echo $memory | sudo tee $group/memory.max >/dev/null
echo $$ | sudo tee $group/cgroup.procs >/dev/null
state() { echo "$1 after $((SECONDS / 60)) minutes: $(ps -eo pcpu,rss,args --sort=-pcpu --no-headers | head -1 | cut -c1-120)"; free -m; cat /proc/swaps; cat /sys/block/zram*/mm_stat 2>/dev/null || true; } >&2
(while sleep 5m; do state "Still busy"; done) &
trap 'kill $! 2>/dev/null || true' EXIT
code=0
timeout --kill-after=60 "${minutes}m" "$@" || code=$?
if test $code = 137 && ((SECONDS >= minutes * 60)); then code=124; fi
if test $code = 124; then state "Stopped"; fi
exit $code
