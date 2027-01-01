#!/usr/bin/env bash
# Temporary. run.sh WHAT: what the phases of a compile take.
set -uo pipefail
command -v /usr/bin/time >/dev/null || sudo apt-get install -qy time >/dev/null
export BLOOD_QUERY_PROFILE=1
grep -m1 'model name' /proc/cpuinfo; nproc
here=$PWD/packaging/ci/trial
size() { du -sh .blood 2>/dev/null | tr '\n' ';'; echo; }
step() { # step NAME COMMAND...
  local name=$1 a; shift; echo "== $name"; a=$(date +%s); : >"$CLANG_LOG"
  if test -n "${WATCH:-}"; then python3 "$here/watch.py" 15 >watch.txt & watch=$!; fi
  /usr/bin/time -f 'TIME wall %e s, user %U s, sys %S s, peak %M KB, major faults %F' packaging/ci/limited.sh 60 "$@" >out.txt 2>err.txt; echo "ended with $?, took $(($(date +%s) - a)) s"
  if test -n "${WATCH:-}"; then kill $watch; cat watch.txt; fi
  grep -hE '^TIME|^Least' err.txt; grep -v '^Still busy' err.txt | grep -A30 '^stage  ' | cut -c1-150; tail -2 out.txt | cut -c1-200
  awk '{n[$1]++; w[$1]+=$2; u[$1]+=$3; s[$1]+=$4; if ($5>m[$1]) m[$1]=$5; if ($2>l[$1]) l[$1]=$2} END {for (k in n) print "CLANG", k, n[k], "wall", w[k], "user", u[k], "sys", s[k], "longest", l[k], "peak MB", m[k]/1024}' "$CLANG_LOG"; size; }
export CLANG_LOG=$PWD/clang.log
export ORDER_CLANG="$BLOOD_CC"
linux() { env BLOOD_CC="$PWD/tools/order/clang" BLOOD_DIRECT_LD=0 blood build app.main -o program --self-profile; }
export -f linux
build=(bash -c linux)
touch clean-start; installed=$(dirname "$(readlink -f "$(command -v blood)")"); case $installed in */bin) installed=$(echo "$HOME"/.blood/toolchains/v*);; esac
use() { # use VARIANT: puts that compiler in place of ours
  test -d "$installed.ours" || cp -R "$installed" "$installed.ours"
  rm -rf "$installed/std-store"; local from=$installed.ours; test "$1" = ours || from=$PWD/made/$1
  cp -R "$from/std-store" "$installed/std-store"; cp "$from/blood" "$installed/blood.new"; mv "$installed/blood.new" "$installed/blood"; chmod +x "$installed/blood"; blood --version; }
fresh() { rm -rf .blood "$HOME/.cache/blood/objs"; if test -d clean; then cp -R clean .blood; fi; }
blood pkg fetch >/dev/null 2>&1; if test -d .blood; then cp -R .blood clean; fi
tests() {
  packaging/ci/unit_tests.py plan reports >/dev/null 2>&1
  python3 - <<'P'
import json, sys
sys.path.insert(0, "packaging/ci")
import unit_tests
groups = unit_tests.plan(json.load(open("reports/tests.json")))
open("web-1", "w").write("\0".join(x for row in groups["web-1"] for x in ("-k", row["name"])))
P
  mapfile -d '' -t names <web-1; }
one() { fresh; export BLOOD_JOBSERVER_SLOTS=$1; if test -z "$1"; then unset BLOOD_JOBSERVER_SLOTS; fi; step "slots: ${1:-by itself}" "${build[@]}"; sha256sum program; }
at() { git rm -rqf --cached pkg; rm -rf pkg.old; mv pkg pkg.old; git restore --source "$1" --staged --worktree pkg; cp -R pkg.old/media/vendor pkg/media/ 2>/dev/null; git log --oneline -1 "$1" | cat; ls "$HOME/.cache/blood/objs" 2>/dev/null | sort >before.txt; rm -rf .blood; cp -R clean .blood 2>/dev/null; step "$1" "${build[@]}"; sha256sum program; ls "$HOME/.cache/blood/objs" | sort >after.txt; echo "OBJECTS $(wc -l <after.txt) new $(comm -13 before.txt after.txt | wc -l)"; comm -13 before.txt after.txt | sed "s|^|$HOME/.cache/blood/objs/|" | tar -cf - -T - | zstd -3 -T0 | wc -c; }
case $1 in
  keep-linux|keep-linux2)
    for k in $(test $1 = keep-linux && echo 1 0 1 || echo 0 1 0); do fresh; BLOOD_QUERY_KEEP=$k WATCH=1 step "keep $k" "${build[@]}"; sha256sum program; done ;;
  diff) mkdir kept
    for k in 1 0; do fresh; export LINK_MAP=$PWD/kept/map$k; BLOOD_QUERY_KEEP=$k step "keep $k" "${build[@]}"; sha256sum program; cp program kept/program$k; ls "$HOME/.cache/blood/objs" | sort >kept/objs$k.txt
      mkdir kept/o$k; find .blood -name 'o*.o' -size +0 -exec cp -n {} kept/o$k/ \; ; done ;;
  pair) at "$2~1"; at "$2" ;;
  keep-web-1) tests
    for k in 1 0 1 0; do fresh; BLOOD_QUERY_KEEP=$k WATCH=1 step "keep $k" blood test --all-reaching --exact "${names[@]}" --self-profile; done ;;
  keep-windows)
    for k in 1 0 1; do fresh; rm -rf ir; BLOOD_QUERY_KEEP=$k step "keep $k" env BLOOD_CPU=generic blood build app.main --emit-ir --target x86_64-pc-windows-msvc -o ir --all-errors --self-profile; find ir -type f | sort | xargs cat | sha256sum; done ;;
  slots-a) WATCH=1 one 4; one "" ;;
  slots-b) one ""; WATCH=1 one 4; WATCH=1 one 6 ;;
  slots-tests) tests
    for n in "" 4 "" 4; do fresh; export BLOOD_JOBSERVER_SLOTS=$n; test -n "$n" || unset BLOOD_JOBSERVER_SLOTS; WATCH=1 step "tests, slots: $n" blood test --all-reaching --exact "${names[@]}" --self-profile; done ;;
  objects) export BLOOD_JOBSERVER_SLOTS=4; at 9424bacb; at fa03af82; at 4df50af8 ;;
  compare) export BLOOD_JOBSERVER_SLOTS=4
    tar -C made --zstd -xf made/made.tar.zst
    case $2 in
      linux) order=(ours pgo lto) ;; linux2) order=(pgo ours v3) ;; *) order=(ours pgo lto) ;;
    esac
    if test "$2" = web-1; then
      packaging/ci/unit_tests.py plan reports >/dev/null 2>&1
      python3 - <<'P'
import json, sys
sys.path.insert(0, "packaging/ci")
import unit_tests
groups = unit_tests.plan(json.load(open("reports/tests.json")))
open("web-1", "w").write("\0".join(x for row in groups["web-1"] for x in ("-k", row["name"])))
P
      mapfile -d '' -t names <web-1
    fi
    for v in "${order[@]}"; do
      use $v; fresh
      case $2 in
        linux*) step "$v" "${build[@]}"; sha256sum program ;;
        web-1) step "$v" blood test --all-reaching --exact "${names[@]}" --self-profile ;;
        windows) rm -rf ir; step "$v" env BLOOD_CPU=generic blood build app.main --emit-ir --target x86_64-pc-windows-msvc -o ir --all-errors --self-profile; find ir -type f | sort | xargs cat | sha256sum ;;
      esac
    done ;;
  watch)
    export WATCH=1 GLIBC_CLANG=$here/clang PATH=$here/bin:$PATH
    step now "${build[@]}"; sha256sum program
    sudo apt-get install -qy libjemalloc2 >/dev/null; export CLANG_PRELOAD=$(ls /usr/lib/x86_64-linux-gnu/libjemalloc.so.2)
    fresh; step jemalloc "${build[@]}"; sha256sum program ;;
  cold)
    export WATCH=1 GLIBC_CLANG=$here/clang PATH=$here/bin:$PATH
    BLOOD_QUERY_V2_COLD=1 step cold "${build[@]}"; sha256sum program
    fresh; step now "${build[@]}"; sha256sum program ;;
esac
exit 0
