#!/bin/bash
# Checks the machine code of pkg/loops/c on this machine: random programs, compiled and interpreted, have to leave the same behind. Address and undefined behavior checkers watch the compiler for some of them.
set -euo pipefail
cd "$(dirname "$0")"; C=../../../pkg/loops/c T=$(mktemp -d); trap 'rm -r "$T"' EXIT; cc=${CC:-clang}
$cc -O2 -std=gnu11 -w loops.c $C/loops.c $C/code.c -I$C -lm -o $T/loops & $cc -O1 -g -fsanitize=address,undefined -fno-sanitize=function -std=gnu11 -w loops.c $C/loops.c $C/code.c -I$C -lm -o $T/checked & wait
$T/checked 3000 0 | tail -70; $T/loops ${1:-300000} 0 | tail -70
