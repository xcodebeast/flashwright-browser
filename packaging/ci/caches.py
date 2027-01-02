#!/usr/bin/env python3
"""caches.py [delete]: says which of GitHub's caches nobody needs, and with `delete` deletes them.

GitHub keeps 10 GB for the repository. Beyond that it throws away what wasn't read for longest, which was often a compiler that the next
run then built again, for 12 to 35 minutes. A branch reads its own caches and main's, no others. So these can go:
- those of a branch that is gone;
- those of a branch that main has as well;
- all but the newest of a kind, as the older ones are for sources or compilers that the branch no longer has. Of main's compilers and
  media libraries two stay: branches that are behind use the one before;
- the plain compiler where there is a fast one for the same sources.
CI makes each of these again by itself. Caches of other kinds stay as they are.
"""
import json
import os
import re
import subprocess
import sys

KINDS = re.compile(r'((?:compiler(?:-fast)?|media|ir|program|objects)-(?:linux|macos|windows)-(?:x64|arm64))-[0-9a-f]{40,64}')


def unneeded(caches, branches):
    """`caches` are GitHub's: id, key, ref, created_at. Gives (cache, why)."""
    kept, count, out = set(), {}, []
    # Main first, so that a branch's copy goes only if main's stays; the newest first.
    for c in sorted(sorted(caches, key=lambda c: c['created_at'], reverse=True), key=lambda c: c['ref'] != 'refs/heads/main'):
        kind = KINDS.fullmatch(c['key'])
        if not kind or not c['ref'].startswith('refs/heads/'): continue
        branch = c['ref'].removeprefix('refs/heads/')
        place = (branch, kind[1])
        if branch not in branches: why = 'its branch is gone'
        elif ('main', c['key']) in kept: why = 'main has it'
        elif count.get(place, 0) >= (2 if branch == 'main' and kind[1].startswith(('compiler', 'media')) else 1): why = 'there is a newer one'
        else:
            kept.add((branch, c['key'])); count[place] = count.get(place, 0) + 1
            continue
        out.append((c, why))
    for c in caches:
        fast = c['key'].replace('compiler-', 'compiler-fast-', 1)
        branch = c['ref'].removeprefix('refs/heads/')
        if (branch, c['key']) in kept and fast != c['key'] and {(branch, fast), ('main', fast)} & kept: out.append((c, 'there is a fast one'))
    return out


def api(*args):
    return subprocess.run(['gh', 'api', *args], check=True, capture_output=True, text=True).stdout


def main():
    repository = os.environ.get('GITHUB_REPOSITORY', 'xcodebeast/flashwright-browser')
    # The branches come last: one that is made meanwhile counts.
    caches = [json.loads(l) for l in api(f'repos/{repository}/actions/caches?per_page=100', '--paginate', '-q', '.actions_caches[] | @json').splitlines()]
    branches = set(api(f'repos/{repository}/branches?per_page=100', '--paginate', '-q', '.[].name').splitlines())
    if 'main' not in branches: sys.exit('GitHub lists no branch main, so this list can\'t be right.')
    size = lambda of: f"{sum(c['size_in_bytes'] for c in of) / 1e9:.1f} GB"
    gone = unneeded(caches, branches)
    for c, why in gone: print(f"{c['size_in_bytes'] / 1e6:5.0f} MB  {c['ref'].removeprefix('refs/heads/')}: {c['key'][:60]}  {why}")
    print(f'{len(caches)} caches with {size(caches)}; {len(gone)} with {size([c for c, _ in gone])} are of no use')
    if sys.argv[1:] != ['delete']: return
    for c, _ in gone:
        # Another run may have been faster.
        try: api('-X', 'DELETE', f"repos/{repository}/actions/caches/{c['id']}")
        except subprocess.CalledProcessError as e:
            if '404' not in e.stderr: raise


if __name__ == '__main__': main()
