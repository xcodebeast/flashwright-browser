#!/usr/bin/env bash
# package.sh PROGRAM SYSTEM OUT_DIR: the archive that Flashwright downloads, with the notices the licences ask for.
set -euo pipefail
program=$1 system=$2 target=$3
root=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
dir=$work/flashwright-browser
mkdir -p "$dir" "$target"
out=$(cd "$target" && pwd)/flashwright-browser-$system.zip
cp "$program" "$dir/flashwright-browser"
chmod 755 "$dir/flashwright-browser"
cp "$root/LICENSE" "$dir/LICENSE"
{
    cat "$root/THIRD-PARTY.md"
    for file in UNICODE-LICENSE.txt pkg/fonts/OFL.txt pkg/avif/NOTICE pkg/webcrypto/LICENSE packaging/blood-notices.md packaging/media-notices.md; do
        printf '\n\n======== %s ========\n\n' "$file"
        cat "$root/$file"
    done
} >"$dir/NOTICES.txt"
rm -f "$out"
(cd "$work" && zip -q -9 -r "$out" flashwright-browser)
ls -l "$out"
