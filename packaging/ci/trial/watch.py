#!/usr/bin/env python3
"""Temporary. watch.py SECONDS: what the cores, the memory and the processes do, a line for every so many seconds."""
import glob, sys, time
every = float(sys.argv[1])
def cpu(): return [int(x) for x in open('/proc/stat').readline().split()[1:8]]
def pairs(path): return {l.split()[0].rstrip(':'): int(l.split()[1]) for l in open(path) if l.split()[1:2] and l.split()[1].isdigit()}
def pressure(kind):
    try: return [int(l.rsplit('=', 1)[1]) for l in open(f'/proc/pressure/{kind}')]
    except OSError: return [0, 0]
def states():
    n = {}
    for p in glob.glob('/proc/[0-9]*/task/*/stat'):
        try: head, rest = open(p).read().rsplit(')', 1)
        except OSError: continue
        state = rest.split()[0]
        if state in 'RD':
            name = head.split('(', 1)[1]; who = 'clang' if name.startswith('clang') else 'py' if name.startswith('python') else 'kswapd' if name.startswith('kswapd') else 'blood'
            n[who + state] = n.get(who + state, 0) + 1
    return n
KEYS = ['workingset_refault_anon', 'workingset_refault_file', 'pswpin', 'pswpout', 'pgmajfault']
print('sec user sys iow idle | psi-mem some full io some full | refault anon file MB, swapin swapout MB | anon file swap zram avail MB | R/D')
start = time.time(); seen = {}; rounds = 0
before = (cpu(), pressure('memory'), pressure('io'), pairs('/proc/vmstat')); mark = start
while True:
    time.sleep(0.5); rounds += 1
    for k, v in states().items(): seen[k] = seen.get(k, 0) + v
    if time.time() - mark < every: continue
    now = (cpu(), pressure('memory'), pressure('io'), pairs('/proc/vmstat')); took = time.time() - mark; mark = time.time()
    d = [b - a for a, b in zip(before[0], now[0])]; total = max(1, sum(d)) / 4
    psi = [(b - a) / took / 1e4 for k in (1, 2) for a, b in zip(before[k], now[k])]
    vm = [(now[3].get(k, 0) - before[3].get(k, 0)) / 256 for k in KEYS]
    try: group = pairs('/sys/fs/cgroup/compile/memory.stat')
    except OSError: group = {}
    mem = pairs('/proc/meminfo'); z = sum(int(open(p).read().split()[2]) for p in glob.glob('/sys/block/zram*/mm_stat'))
    print(f"{mark - start:5.0f} {(d[0] + d[1]) / total:.1f} {d[2] / total:.1f} {d[4] / total:.1f} {d[3] / total:.1f} | " + ' '.join(f'{x:3.0f}' for x in psi)
          + ' | ' + ' '.join(f'{x:6.0f}' for x in vm[:4]) + f" | {group.get('anon', 0) >> 20} {group.get('file', 0) >> 20} {(mem['SwapTotal'] - mem['SwapFree']) >> 10} {z >> 20} {mem['MemAvailable'] >> 10} | "
          + ' '.join(f'{k}{v / rounds:.1f}' for k, v in sorted(seen.items())), flush=True)
    before = now; seen = {}; rounds = 0
