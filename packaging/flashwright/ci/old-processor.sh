#!/usr/bin/env bash
# old-processor.sh PROGRAM: the smoke test on an emulated processor without AVX2, which the program for Linux x64 has to run on.
# Needs qemu-user. The browser starts itself again for its pages, so the kernel has to know which programs start in the emulator:
# a copy says so in two bytes of its header that nobody reads.
set -euo pipefail
dir=$(mktemp -d); trap 'rm -r "$dir"' EXIT
cp "$1" "$dir/flashwright-browser"
printf FW | dd of="$dir/flashwright-browser" bs=1 seek=10 conv=notrunc status=none
printf '#!/bin/sh\nexec %s -cpu Westmere "$@"\n' "$(command -v qemu-x86_64)" >"$dir/start"; chmod +x "$dir/start"
[[ -e /proc/sys/fs/binfmt_misc/register ]] || sudo mount -t binfmt_misc none /proc/sys/fs/binfmt_misc
printf '%s' ":old-processor:M:0:\x7fELF\x02\x01\x01\x00\x00\x00FW::$dir/start:" | sudo tee /proc/sys/fs/binfmt_misc/register >/dev/null
trap 'echo -1 | sudo tee /proc/sys/fs/binfmt_misc/old-processor >/dev/null; rm -r "$dir"' EXIT
smoke() { node "$(dirname "$0")/../../../tests/smoke/smoke.mjs" "$dir/flashwright-browser" --js; }
# Everything takes ten times as long here, so a style that a page loads late may miss the picture: such a check gets a second try.
smoke || smoke
