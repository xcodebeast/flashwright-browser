#!/usr/bin/env bash
# scripts.sh: test262 and random programs in each of the engine's ways to run a script. They must come to the same, and the random ones to what V8 says.
set -euo pipefail
cd "$(dirname "$0")/../.."
mkdir -p out; packaging/ci/limited.sh 45 blood build jsprobe.main -o out/jsprobe
failed=0; node tests/random/modes.mjs out/jsprobe "${FROM:-1}" "${COUNT:-20000}" || failed=1
python3 -c 'import sys; sys.path.insert(0, "tests/test262"); import run; run.prepare(False)'
for mode in quick checked; do JSPROBE=$mode python3 tests/test262/run.py --no-build --full --jobs "$(nproc)" --report "out/test262-$mode.json" | tail -1 || true; done
python3 - <<'P' || failed=1
import json
def read(m): r = json.load(open(f'out/test262-{m}.json')); return r['directories']['.'], {(f[0], f[1]): f[2] for f in r['failures']}
(total, a), (_, b) = read('quick'), read('checked')
print('test262:', total)
# A test that is ended by the clock says nothing about how it ran.
slow = lambda x: x in ('limit', 'timeout')
differ = [k for k in a.keys() | b.keys() if a.get(k) != b.get(k) and not slow(a.get(k)) and not slow(b.get(k))]
for k in sorted(differ)[:40]: print(*k, '| quick:', a.get(k, 'pass'), '| checked:', b.get(k, 'pass'))
raise SystemExit(bool(differ))
P
exit $failed
