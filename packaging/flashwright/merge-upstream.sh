#!/usr/bin/env bash
# Merges Blood Browser's main and keeps out the parts this fork removed (removed.txt).
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
test -z "$(git status --porcelain --untracked-files=no)" || { echo 'Commit your changes first.' >&2; exit 1; }
git fetch --no-tags https://github.com/context-dot-dev/blood-browser.git main
if git merge-base --is-ancestor FETCH_HEAD HEAD; then echo 'Already up to date.'; exit; fi
git merge --no-commit --no-ff FETCH_HEAD || true
while read -r path; do
    git rm -rqf --ignore-unmatch -- "$path"
    if git cat-file -e "HEAD:$path" 2>/dev/null; then git checkout HEAD -- "$path"; fi
done <packaging/flashwright/removed.txt
git checkout HEAD -- README.md
conflicts=$(git diff --name-only --diff-filter=U)
if test -n "$conflicts"; then
    printf 'Resolve these, then run git commit:\n%s\n' "$conflicts" >&2
    exit 1
fi
git commit -m "chore(upstream): merge Blood Browser $(git rev-parse --short FETCH_HEAD)"
