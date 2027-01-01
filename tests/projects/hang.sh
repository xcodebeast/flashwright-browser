#!/bin/bash
# hang.sh SECONDS RUNNING OUT: after that time, where a suite that is still going hangs: its tests, and what the busiest processes are doing.
sleep "$1"
{
  echo "Still running after $1 s:"; cat "$2"
  ps -eo pid,ppid,etimes,times,pcpu,rss,stat,args --sort=-times | cut -c1-260 | grep -v ' ps ' | head -25
  command -v gdb >/dev/null || sudo apt-get install -y -q gdb >/dev/null 2>&1
  for pid in $(ps -eo pid,pcpu,args --sort=-pcpu | awk '/headless[-_]shell/ && !/awk/ && !/bash/ {print $1}' | head -4); do
    echo "== $pid $(tr '\0' ' ' </proc/$pid/cmdline | cut -c1-200)"
    sudo timeout 25 gdb -p "$pid" -batch -ex 'info proc mappings' -ex 'thread apply all bt 25' 2>/dev/null | grep -v '^\[\|^$' | head -120
  done
} >"$3" 2>&1
