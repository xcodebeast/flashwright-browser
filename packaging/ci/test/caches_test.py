"""python3 packaging/ci/test/caches_test.py"""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import caches

A, B, C = 'a' * 64, 'b' * 64, 'c' * 64
ROWS = [  # id, branch, key, made; what should happen to it
    (1, 'main', f'compiler-linux-x64-{A}', 1, None), (2, 'main', f'compiler-linux-x64-{B}', 2, None),
    (3, 'main', f'ir-windows-x64-{A}', 1, 'newer'), (4, 'main', f'ir-windows-x64-{B}', 2, None),
    (5, 'work', f'compiler-linux-x64-{A}', 3, 'main'), (6, 'work', f'ir-windows-x64-{A}', 3, None),  # Main's copy goes, so this stays.
    (7, 'work', f'compiler-linux-x64-{C}', 4, 'fast'), (8, 'work', f'compiler-fast-linux-x64-{C}', 5, None),
    (9, 'gone', f'objects-linux-x64-{"d" * 40}', 9, 'gone'), (10, 'gone', 'something-else', 9, None),
]
got = {c['id']: why for c, why in caches.unneeded(
    [dict(id=i, ref=f'refs/heads/{b}', key=k, created_at=f'2027-01-0{m}') for i, b, k, m, _ in ROWS], {'main', 'work'})}
for i, _, key, _, want in ROWS: assert (want is None) == (i not in got) and (want is None or want in got[i]), (i, key, got.get(i), want)
print('ok')
