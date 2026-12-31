#!/bin/bash
# Checks the C renderer (pkg/webgl/c) on this machine: random programs, compiled against interpreted, and random scenes, whose pixels
# each have to be drawn once, by one thread as by four, and the short ways to read textures against the general one. Address, undefined behavior and thread checkers watch some of them.
set -euo pipefail
cd "$(dirname "$0")"; C=../../../pkg/webgl/c T=$(mktemp -d); trap 'rm -r "$T"' EXIT; cc=${CC:-clang} ok=0
S="$C/jit.c ../../../pkg/loops/c/code.c $C/math.c $C/sample.c -I$C -std=gnu11 -w -lm -pthread -DMOST_TURNS=65536u"; D="draw.c $C/run.c $C/tile.c $S"
$cc -O2 jit.c $S -o $T/jit & $cc -O2 $D -o $T/draw & $cc -O1 -g -fsanitize=address,undefined -fno-sanitize=function $D -o $T/address & $cc -O1 -g -fsanitize=thread $D -o $T/thread &
$cc -O1 -g -fsanitize=address,undefined sample.c $C/sample.c -I$C -std=gnu11 -w -lm -o $T/sample & wait
check() { "$@" >$T/$(basename $1).log 2>&1 || echo failed >$T/$(basename $1).bad; }
check $T/jit 20000 0 & check $T/draw 200 1 & check $T/address 24 & check $T/thread 12 & check $T/sample 3000 & wait
for k in jit draw address thread sample; do echo "== $k"; tail -6 $T/$k.log | cut -c1-300; if test -e $T/$k.bad; then ok=1; echo FAILED; fi; done; exit $ok
