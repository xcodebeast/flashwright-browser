#!/usr/bin/env bash
# Temporary. run.sh WHAT: what the phases of a compile take, and how much of it the next compile can reuse.
set -uo pipefail
command -v /usr/bin/time >/dev/null || sudo apt-get install -qy time >/dev/null
export BLOOD_QUERY_PROFILE=1
grep -m1 'model name' /proc/cpuinfo; nproc
size() { du -sh .blood "$HOME"/.blood/* 2>/dev/null | tr '\n' ';'; echo; }
step() { # step NAME COMMAND...
  local name=$1 a b; shift; echo "== $name"; a=$(date +%s)
  /usr/bin/time -f 'TIME wall %e s, user %U s, sys %S s, peak %M KB, major faults %F' packaging/ci/limited.sh 60 "$@" >out.txt 2>err.txt; echo "ended with $?, took $(($(date +%s) - a)) s"
  grep -hE '^TIME|^Least' err.txt; grep -v '^Still busy' err.txt | grep -A45 '^stage  ' | cut -c1-150; tail -3 out.txt | cut -c1-200; size; }
export ORDER_CLANG="$BLOOD_CC"
linux() { env BLOOD_CC="$PWD/tools/order/clang" BLOOD_DIRECT_LD=0 blood build app.main -o program --self-profile; }
export -f linux
build=(bash -c linux)
edit() { sed -i "s/$2/$3/" "$1"; git diff --stat | tail -1; }
case $1 in
  linux-cold) BLOOD_QUERY_V2_COLD=1 step cold "${build[@]}"; sha256sum program ;;
  linux-again)
    step first "${build[@]}"; sha256sum program
    step "nothing changed" "${build[@]}"; sha256sum program
    edit pkg/engine/web/canvas_apart.blood 'APART_FROM: u32 = 64' 'APART_FROM: u32 = 65'; step "a constant of the web engine" "${build[@]}"
    edit pkg/raster/apart.blood 'BATCH_WORK: u32 = 64' 'BATCH_WORK: u32 = 65'; step "a constant of a small package" "${build[@]}"
    git checkout -q pkg; step "back to the first" "${build[@]}"; sha256sum program
    tar -cf - .blood | zstd -3 -T0 | wc -c
    step "check after it" blood check ;;
  web-1-again)
    packaging/ci/unit_tests.py plan reports >/dev/null 2>&1
    python3 - <<'P' >args
import json, sys
sys.path.insert(0, "packaging/ci")
import unit_tests
groups = unit_tests.plan(json.load(open("reports/tests.json")))
for name in ("web-1", "web-2"):
    open(name, "w").write("\0".join(x for row in groups[name] for x in ("-k", row["name"])))
P
    for g in web-1 web-2; do mapfile -d '' -t names <$g; step $g blood test --all-reaching --exact "${names[@]}" --self-profile; done
    mapfile -d '' -t names <web-1; step "web-1 again" blood test --all-reaching --exact "${names[@]}" --self-profile ;;
  windows) step windows env BLOOD_CPU=generic blood build app.main --emit-ir --target x86_64-pc-windows-msvc -o ir --all-errors --self-profile ;;
esac
exit 0
