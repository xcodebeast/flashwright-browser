#!/usr/bin/env bash
# compiler.sh [CACHE_DIR [fast]]: puts our build of the Blood compiler in ~/.blood. It is the pinned release with compiler.patch.
#
# The released compiler refuses every closure over a value behind which it counts more than 4,096 types, and a page's state has
# reached that: https://github.com/anomalyco/blood/issues/12246. The patch also has two fixes for Intel Macs from after that release:
# e83dea25 (trap sites the assembler takes) and d4c1d378 (`stat` with the layout the library reads). Remove those three parts once
# the pinned release has them.
#
# It adds a function to the library, std.os.from_win32_socket, which gives a socket of C's a descriptor on Windows. And it lets
# function pointers go to another thread. They are addresses of code, and a script's heap is full of them, so
# with the patch a worker's heap can (pkg/engine/web/worker_desk.blood). Closures may not.
#
# The library gets what is in std/ as well, which only the library can make: memory that threads share (pkg/engine/js/shared.blood),
# and values in memory of their own, std.Kept. What a page keeps is large and goes from thread to thread and from frame to frame,
# so its parts are in those. compiler.kept.patch has the compiler look through one, so that nothing that uses such a part had to change.
#
# Four patches change nothing in the program that comes out:
# - compiler.memory.patch: with every function of a program the compiler kept all types that the function's types reach.
# - compiler.time.patch: for every function it looked through those types for borrowed values, again for each way to a type.
# - compiler.cycles.patch: types that hold each other have one answer to most questions, but each was asked by itself, and
#   walked through all of the others for it. The state of a page is such a cycle.
# - compiler.sooner.patch: it kept all it knew from checking while it wrote a program for another system, and for every type that a
#   function reaches it kept how it had found it, which nothing reads any more. That was about a third of its memory.
# - compiler.forget.patch: a compile on GitHub kept its answers for the next one, which another machine does. With BLOOD_QUERY_KEEP=0
#   it doesn't, and the program is always the same as well, but not the same as with them: about 30 functions are inlined differently.
#
# With `fast` the compiler itself is optimized across its parts and for what it does most, as its makers release it: it takes a tenth
# less for the program and a fifth less for the unit tests and Windows. But building it takes half an hour instead of six minutes,
# so on GitHub a workflow of its own does that once (compiler.yml), and until then the others use the plain one.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
version=$(sed -n 's/.*toolchain: "\([0-9.]*\)".*/\1/p' "$root/workspace.blood")
commit=37743b769c9addf5c6ed0357caede6d6e8979992 # The tag v0.0.21. Change it together with the toolchain.
cache=${1:-$HOME/.blood/patched}
kind=${2:-plain}
sum() { if command -v sha256sum >/dev/null; then sha256sum "$@"; else shasum -a 256 "$@"; fi | cut -c1-16; }
name=$cache/blood-$version-$(uname -s)-$(uname -m)-$(cat "$root"/packaging/flashwright/compiler*.patch "$root"/packaging/flashwright/std/*/* "$0" | sum)
(cd "$root" && ./install.sh toolchain)
installed=$HOME/.blood/toolchains/v$version
if ! test -x "$name/blood"; then
    work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
    git -C "$work" init -q src
    git -C "$work/src" fetch -q --depth 1 https://github.com/anomalyco/blood "$commit"
    git -C "$work/src" checkout -q FETCH_HEAD
    git -C "$work/src" apply "$root"/packaging/flashwright/compiler*.patch
    cp -R "$root"/packaging/flashwright/std/. "$work/src/std/"
    (cd "$work/src" && sh tools/stage-bootstrap-ws.sh "$work/ws")
    make() { # make PROGRAM [NAME=VALUE...]
        local to=$1; shift
        (cd "$work/ws" && env "$@" "$installed/blood" --db "$work/db" build blood.drive.main -o "$to"); rm -rf "$work/db"
    }
    if test "$kind" = fast; then
        major=$(clang --version | sed -n 's/.*version \([0-9]*\).*/\1/p' | head -1)
        profdata=$(command -v "llvm-profdata-$major" llvm-profdata | head -1)
        all=(-u BLOOD_CPU BLOOD_STD_STORE=0 BLOOD_LTO=thin); mkdir "$work/raw"
        make "$work/counting" "${all[@]}" BLOOD_PGO_GENERATE="$work/raw"
        # What it does most, it learns from compiling itself.
        (cd "$work/ws" && LLVM_PROFILE_FILE="$work/raw/%p-%m.profraw" BLOOD_STD_STORE=0 BLOOD_CALLS=off "$work/counting" --db "$work/db" build blood.drive.main -o "$work/learned")
        rm -rf "$work/db" "$work/counting" "$work/learned"
        "$profdata" merge -o "$work/profile" "$work"/raw/*.profraw; rm -rf "$work/raw"
        make "$work/blood" "${all[@]}" BLOOD_PGO_USE="$work/profile"
    else
        make "$work/blood"
    fi
    strip "$work/blood" 2>/dev/null || true
    test "$(uname -s)" != Darwin || codesign --force --sign - --timestamp=none "$work/blood"
    (cd "$work/ws" && BLOOD_STD_STORE=0 "$work/blood" test std/mem/kept_tests.blood std/sync/shared_block_tests.blood compiler/own/types_cycles_tests.blood)
    # The library that comes with the release can only be read by the release's own compiler.
    (cd "$work/ws" && BLOOD_STD_STORE=0 "$work/blood" build --std-store "$work/std-store")
    mkdir -p "$cache"; rm -rf "$name.new"; mkdir "$name.new"
    mv "$work/blood" "$work/std-store" "$name.new"; mv "$name.new" "$name"
fi
rm -rf "$installed/std-store"
cp -R "$name/std-store" "$installed/std-store"
cp "$name/blood" "$installed/blood.new" && mv "$installed/blood.new" "$installed/blood"
"$installed/blood" --version | grep -F "blood $version "
