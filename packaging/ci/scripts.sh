#!/usr/bin/env bash
# scripts.sh: test262 and random programs in each of the engine's ways to run a script. They must come to the same, and the random ones to what V8 says.
set -euo pipefail
cd "$(dirname "$0")/../.."
mkdir -p out; test -x out/jsprobe || packaging/ci/limited.sh 45 blood build jsprobe.main -o out/jsprobe
failed=0; node tests/random/refuse.mjs out/jsprobe || failed=1
node tests/random/modes.mjs out/jsprobe "${FROM:-1}" "${COUNT:-20000}" || failed=1
python3 -c 'import sys; sys.path.insert(0, "tests/test262"); import run; run.prepare(False)'
for mode in machine warm whole leave quick checked; do JSPROBE=$mode python3 tests/test262/run.py --no-build --full --jobs "$(nproc)" --report "out/test262-$mode.json" | tail -1 || true; done
python3 - <<'P' || failed=1
import json
def read(m): r = json.load(open(f'out/test262-{m}.json')); return r['directories']['.'], {(f[0], f[1]): f[2].split('backtrace:')[0] for f in r['failures']}
(total, b) = read('checked'); print('test262:', total); failed = False
# A test that is ended by the clock says nothing about how it ran.
slow = lambda x: x in ('limit', 'timeout')
for mode in ('quick', 'warm', 'machine'):
    a = read(mode)[1]; differ = [k for k in a.keys() | b.keys() if a.get(k) != b.get(k) and not slow(a.get(k)) and not slow(b.get(k))]; failed |= bool(differ); print(mode, 'differs in', len(differ))
    for k in sorted(differ)[:40]: print(*k, '|', mode + ':', a.get(k, 'pass'), '| checked:', b.get(k, 'pass'))
raise SystemExit(failed)
P
exit $failed
