#!/usr/bin/env bash
# Build native Windows x64 Blood Browser from Blood's emitted MSVC-targeted IR.
# Usage: packaging/windows/build-x64.sh IR_DIR OUT_EXE
set -euo pipefail
ir=${1:?IR directory}; out=$(realpath -m "${2:?output .exe}")
[ -d "$ir" ] && [ -f "$ir/MANIFEST.txt" ] || { echo "missing IR manifest: $ir" >&2; exit 2; }
grep -qx 'target: x86_64-pc-windows-msvc' "$ir/MANIFEST.txt" || { echo "IR target is not x86_64-pc-windows-msvc" >&2; exit 2; }
root=$(cd "$(dirname "$0")/../.." && pwd)
: "${CC:=clang}"; : "${JOBS:=8}"
trip=x86_64-w64-mingw32
gcc_lib=$("$trip-gcc" -print-libgcc-file-name); gcc_dir=$(dirname "$gcc_lib")
syslib=/usr/x86_64-w64-mingw32/lib
cd "$ir"
obj=$(mktemp -d "${TMPDIR:-/tmp}/blood-win-obj.XXXXXX")
trap 'rm -rf "$obj"' EXIT
cflags=$(sed -n 's/^cflags: //p' MANIFEST.txt)
mapfile -t shards < <(sed -n 's/^\([0-9][0-9][0-9][0-9]-[^ ]*\.ll\) [0-9].*/\1/p' MANIFEST.txt)
# Flashwright: with the slowest loops for AVX2 too.
twice=$root/packaging/flashwright/avx2/twice.py
export CC cflags obj twice
printf '%s\0' "${shards[@]}" | xargs -0 -r -n1 -P "$JOBS" sh -c 'set -f; in=$1; if python3 "$twice" "$1" "$obj/$1"; then in=$obj/$1; else test $? = 3 || exit; fi; exec "$CC" -c $cflags "$in" -o "$obj/$1.o"' sh
# Compile the generated native sources using their manifest flags.
flags="-O3 -fms-runtime-lib=dll --target=x86_64-pc-windows-msvc"
while IFS= read -r line; do
  case "$line" in
    'native-cflags: '*) flags=${line#native-cflags: };;
    'native-src: '*) src=${line#native-src: }; src=${src%% *}
      if [[ $src == native/*/c/* ]]; then continue; fi # Flashwright: ours, below.
      "$CC" -c $flags "$src" -o "$obj/native-${src##*/}.o";;
  esac
done < MANIFEST.txt
# Flashwright: our own C needs the headers of mingw-w64, and media.sh's libraries.
for src in "$root"/pkg/app/c/windows.c "$root"/pkg/{loops,webgl,media}/c/*.c "$root"/pkg/window/c/none.c; do
  "$CC" --target=x86_64-w64-windows-gnu -std=gnu11 -O2 -D_GNU_SOURCE -DJUICE_STATIC -I"$root/pkg/media/vendor/include" -c "$src" -o "$obj/fw-$(basename "$(dirname "$(dirname "$src")")")-${src##*/}.o"
done
"$trip-gcc" -c "$root/packaging/windows/stack-probe.S" -o "$obj/stack-probe.o"
"$trip-gcc" -O2 -c "$root/packaging/windows/roots.c" -o "$obj/roots.o"
"$trip-gcc" -c "$root/packaging/windows/fltused.c" -o "$obj/fltused.o"
# blood0.res names the compiler and its version, but it also holds the manifest that turns on UTF-8 and long paths.
# Link both files. LLD keeps the first of two equal resources, so version.res must stay before blood0.res.
version=$(sed -n 's/^pub const VERSION: str = "\([0-9]*\.[0-9]*\.[0-9]*\)"$/\1/p' "$root/pkg/app/main.blood")
IFS=. read -r major minor patch <<<"$version"
"$trip-windres" -DMAJOR="${major:?no VERSION in pkg/app/main.blood}" -DMINOR="$minor" -DPATCH="$patch" \
  -O res "$root/packaging/windows/version.rc" "$obj/version.res"
"$CC" --target=x86_64-w64-windows-gnu -fuse-ld=lld -O3 -s -Wl,--stack,8388608 -Wl,-Xlink=-force:multipleres -static -o "$out" \
  "$obj"/*.o "$obj/version.res" blood0.res -L"$gcc_dir" -L"$syslib" \
  "$root/pkg/media/vendor/lib/libfwmedia.a" -lwinpthread -lwinmm -liphlpapi \
  -lmingw32 -lgcc -lmingwex -lsynchronization -lbcrypt -lws2_32 -lcrypt32 -lucrt -lmsvcrt -lkernel32
