#!/usr/bin/env python3
"""Temporary: memory_experiment.py FILE COMMAND...: runs COMMAND and notes the memory of its largest process every 3 seconds."""
from pathlib import Path
import subprocess, sys, time


def fields(path):
    try:
        return {k: int(v.split()[0]) for k, v in (l.split(":", 1) for l in Path(path).read_text().splitlines()) if v.strip()[:1].isdigit() and v.strip().endswith("kB")}
    except (OSError, ValueError, IndexError):
        return {}


start, rows = time.time(), []
child = subprocess.Popen(sys.argv[2:])
while child.poll() is None:
    each = [fields(p / "status") for p in Path("/proc").iterdir() if p.name.isdigit()]
    top = max(each, key=lambda f: f.get("VmRSS", 0) + f.get("VmSwap", 0))
    m = fields("/proc/meminfo")
    rows.append([int(time.time() - start)] + [x // 1024 for x in (top.get("VmRSS", 0), top.get("VmSwap", 0), m["MemAvailable"], m["MemFree"])])
    time.sleep(3)
Path(sys.argv[1]).write_text("\n".join(" ".join(map(str, r)) for r in rows) + "\n")
print("== memory of the largest process in MB: seconds resident swapped both available free")
for t, r, s, a, f in rows[::10]:
    print(t, r, s, r + s, a, f)
peak, least = max(rows, key=lambda r: r[1] + r[2]), min(rows, key=lambda r: r[3])
print(f"PEAK {peak[1] + peak[2]} MB at {peak[0]} s, least available {least[3]} MB at {least[0]} s, took {rows[-1][0]} s, ended with {child.returncode}")
sys.exit(child.returncode)
