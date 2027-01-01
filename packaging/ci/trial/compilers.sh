#!/usr/bin/env bash
# Temporary. compilers.sh OUT: our compiler as it is, for AVX2, with ThinLTO, and with ThinLTO and a profile.
set -euo pipefail
out=$1; mkdir -p "$out"; root=$PWD; work=$(mktemp -d)
commit=$(sed -n 's/^commit=\([0-9a-f]*\).*/\1/p' packaging/flashwright/compiler.sh)
blood=$(command -v blood); grep -m1 'model name' /proc/cpuinfo; clang --version | head -1
major=$(clang --version | sed -n 's/.*version \([0-9]*\).*/\1/p' | head -1)
sudo apt-get install -qy "llvm-$major" time >/dev/null; prof=$(command -v "llvm-profdata-$major")
git -C "$work" init -q src; git -C "$work/src" fetch -q --depth 1 https://github.com/anomalyco/blood "$commit"; git -C "$work/src" checkout -q FETCH_HEAD
git -C "$work/src" apply "$root"/packaging/flashwright/compiler*.patch; cp -R "$root"/packaging/flashwright/std/. "$work/src/std/"
(cd "$work/src" && sh tools/stage-bootstrap-ws.sh "$work/ws")
unset BLOOD_CPU
make() { # make NAME ENV...
  local name=$1; shift; mkdir -p "$out/$name"; echo "== $name"
  (cd "$work/ws" && env BLOOD_STD_STORE=0 "$@" /usr/bin/time -f 'TIME %e s, user %U, peak %M KB' "$blood" --db "$work/db-$name" build blood.drive.main -o "$work/$name" 2>&1 | tail -4)
  rm -rf "$work/db-$name"; ls -l "$work/$name" | awk '{print $5}'; }
finish() { strip "$work/$1" -o "$out/$1/blood"; (cd "$work/ws" && BLOOD_STD_STORE=0 BLOOD_CPU=generic "$out/$1/blood" build --std-store "$out/$1/std-store" 2>&1 | tail -1); du -sh "$out/$1"; }
make v3; finish v3
make lto BLOOD_LTO=thin; finish lto
mkdir "$work/raw"
make gen BLOOD_LTO=thin BLOOD_PGO_GENERATE="$work/raw"; rm -rf "$out/gen"
echo "== train"; export LLVM_PROFILE_FILE="$work/raw/blood-%p-%m.profraw"
(cd "$work/ws" && BLOOD_CPU=generic BLOOD_STD_STORE=0 BLOOD_CALLS=off /usr/bin/time -f 'TIME %e s, user %U, peak %M KB' "$work/gen" --db "$work/train" build blood.drive.main -o "$work/trained" 2>&1 | tail -4)
unset LLVM_PROFILE_FILE; ls -l "$work/raw" | tail -3; rm -rf "$work/train" "$work/trained"
"$prof" merge -o "$work/profile" "$work"/raw/*.profraw; "$prof" show "$work/profile" | head -8; ls -l "$work/profile"
make pgo BLOOD_LTO=thin BLOOD_PGO_USE="$work/profile"; finish pgo
tar -C "$out" -cf - . | zstd -q -T0 >"$work/made.tar.zst"; rm -rf "${out:?}"/*; mv "$work/made.tar.zst" "$out"
