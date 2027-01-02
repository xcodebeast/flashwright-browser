#!/usr/bin/env bash
# limited.sh MINUTES COMMAND…: runs a command of the compiler, and stops it with exit code 124 after so many minutes.
# On Linux it gets a part of a runner's 16 GB, and swap for the rest. Without a limit it takes everything, and GitHub loses the
# machine together with its log. Every 5 minutes this says how far it is, on stderr, and at the end how little memory was left.
set -euo pipefail
minutes=$1; shift
if test "$(uname -s)" != Linux; then exec "$@"; fi
group=/sys/fs/cgroup/compile
sudo mkdir -p $group
# The compiler needs up to 21 GB for a moment. What is over its part is swapped to compressed memory, which needs about 40% of that.
if grep -q zram /proc/swaps; then memory=8G; else memory=13G; fi
echo $memory | sudo tee $group/memory.max >/dev/null
echo $$ | sudo tee $group/cgroup.procs >/dev/null
# The compiler asks once, before it starts Clang, how much memory is free, and starts one Clang for every 3 GB. It is right then that
# its own 8 GB are full, so it got one for all 278 parts, and three cores waited for 11 minutes. One takes 0.3 GB.
export BLOOD_JOBSERVER_SLOTS=${BLOOD_JOBSERVER_SLOTS:-$(nproc)}
# The next job has another machine, so what the checker found out isn't written down: an eighth of the time and 0.8 GB less.
export BLOOD_QUERY_KEEP=${BLOOD_QUERY_KEEP:-0}
state() { echo "$1 after $((SECONDS / 60)) minutes: $(ps -eo pcpu,rss,args --sort=-pcpu --no-headers | head -1 | cut -c1-120)"; free -m; cat /proc/swaps; cat /sys/block/zram*/mm_stat 2>/dev/null || true; } >&2
# Without the command's stdout: what reads that in a pipe would wait for the sleep to end, minutes after the command.
(while sleep 5m; do state "Still busy"; done) >/dev/null &
busy=$!
least=$(mktemp)
(
  low=99999999
  while sleep 2; do
    now=$(awk '/^MemAvailable/ { print int($2 / 1024) }' /proc/meminfo)
    if ((now < low)); then low=$now; echo "$now $((SECONDS / 60))" >"$least"; fi
  done
) >/dev/null &
trap 'kill $busy $! 2>/dev/null || true; rm -f "$least"' EXIT
code=0
timeout --kill-after=60 "${minutes}m" "$@" || code=$?
# GitHub loses a machine that has too little. So what each job needs may only grow as long as this stays above 2 GB.
if read -r low at <"$least"; then
  echo "Least memory left: $low MB, after $at minutes" >&2
  if ((low < 2048)); then echo "::warning::Only $low MB of memory were left, after $at minutes. packaging/ci/limited.sh says what then happens." >&2; fi
fi
if test $code = 137 && ((SECONDS >= minutes * 60)); then code=124; fi
if test $code = 124; then state "Stopped"; fi
exit $code
