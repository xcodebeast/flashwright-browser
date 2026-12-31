#!/bin/bash
# stuck.sh SECONDS: once a remote server of a test is older than that, writes down what it and its browser are waiting for.
seen=" "
while sleep 2; do
  for pid in $(ps -eo pid,etimes,args | awk -v n="$1" '/run-server|remote-server-impl/ && !/awk/ && $2 > n {print $1}'); do
    [[ $seen == *" $pid "* ]] && continue; seen+="$pid "
    echo "######## $(date +%T) server $pid"
    ps -eo pid,ppid,pgid,stat,wchan:22,etimes,rss,args --forest | grep -E 'node|flashwright-browser|chrom' | cut -c1-190
    for p in $pid $(pgrep -x flashwright-bro) $(pgrep -f __cdp); do
      echo "== $p $(tr '\0' ' ' </proc/$p/cmdline | cut -c1-90)"
      sudo ls -l /proc/$p/fd | awk '{print $9, $10, $11}' | tr '\n' ';' | cut -c1-900; echo
      for t in /proc/$p/task/*; do echo "  $(basename $t) $(cat $t/comm) $(sudo cat $t/wchan) $(sudo cut -c1-70 $t/syscall)"; done
    done
    sudo ss -xp 2>/dev/null | grep -E 'flashwright|node' | head -60
    for p in $(pgrep -x flashwright-bro); do echo "== stack $p"; sudo timeout 60 gdb -p $p -batch -ex 'thread apply all bt 14' 2>/dev/null | grep -E '^Thread|^#' | cut -c1-220; done
  done
done
