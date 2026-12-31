#!/usr/bin/env bash
# media.sh [OUT_DIR]: builds the C libraries behind sound, video and calls into one static archive, pkg/media/vendor/lib/libfwmedia.a.
#
# Sources are pinned by SHA-256 and compiled here, never downloaded as binaries. Each library is built once and kept in
# MEDIA_WORK (default: .blood/media), so a second run only checks stamps. MEDIA_JOBS sets how many compilers run at once.
# Needs clang, make, cmake, ninja, python3, perl and, for x86-64, nasm. BLOOD_SYSROOT is used when it's set (glibc 2.28).
# MEDIA_SYSTEM=macos-x64 builds for Intel Macs on Apple silicon, windows-x64 for Windows on Linux with mingw-w64. MEDIA_CPU is the oldest x86-64 processor the plain C code runs on;
# the libraries choose their faster code when they run.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
out=${1:-$root/pkg/media/vendor/lib}
work=${MEDIA_WORK:-$root/.blood/media}
jobs=${MEDIA_JOBS:-2}
mkdir -p "$work" "$out"
work=$(cd "$work" && pwd) out=$(cd "$out" && pwd)
export LC_ALL=C

sources='
ca9648b3add91f598ae8fecdddc18d8e58adc210efff22fd14a3ed39664aa7da ffmpeg-9.0.3.tar.xz https://ffmpeg.org/releases/ffmpeg-9.0.3.tar.xz
bf6e056c1260cd0de03bacc41a49c738809750c7c3544ec2629070dc512562b7 dav1d-1.6.0.tar.xz https://downloads.videolan.org/pub/videolan/dav1d/1.6.0/dav1d-1.6.0.tar.xz
6ffcb593207be92584df15b32466ed64bbec99109f007c82205f0194572411a1 opus-1.6.1.tar.gz https://downloads.xiph.org/releases/opus/opus-1.6.1.tar.gz
1020f184046187baa2985dbde38e0691f49c44088bca7a1842b0236c6081dc0a libvpx-1.17.0.tar.gz https://github.com/webmproject/libvpx/archive/refs/tags/v1.17.0.tar.gz
5178775c8b440073e70920e97d195efff721c0e56d0a78cc82c919e95d54924d openh264-2.7.0.tar.gz https://github.com/cisco/openh264/archive/refs/tags/v2.7.0.tar.gz
bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b mbedtls-3.6.8.tar.bz2 https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.8/mbedtls-3.6.8.tar.bz2
eeff67ebd5c163e219d93dc1957ec0c60bf9d9e3df5fcf4e7560fdd71d4db062 libjuice-1.7.6.tar.gz https://github.com/paullouisageneau/libjuice/archive/refs/tags/v1.7.6.tar.gz
dd658603493bfca0c66acee174c9655083a267f56f69d92a9d931300eb21b059 libsrtp-2.8.3.tar.gz https://github.com/cisco/libsrtp/archive/refs/tags/v2.8.3.tar.gz
15e836695d74213d1db90137a2fdbdff1ff402e8abb7c31e1e147ef39fa4596c usrsctp-c8aebc95.tar.gz https://github.com/sctplab/usrsctp/archive/c8aebc95f877c7d506942d84b40e3ae6e5cfc9c7.tar.gz
5d9174368bcbd90902a8283311ac28f8d8a4aca7e0a01a8da4d547917add3cf2 meson-1.13.1.tar.gz https://github.com/mesonbuild/meson/releases/download/1.13.1/meson-1.13.1.tar.gz
'
cc=${MEDIA_CC:-}
if test -z "$cc"; then
    for c in clang clang-22 clang-21 clang-20 clang-19 clang-18 clang-17 clang-16; do
        if command -v "$c" >/dev/null; then cc=$(command -v "$c"); break; fi
    done
fi
os=$(uname -s) arch=$(uname -m)
flags="-O2 -fPIC -ffunction-sections -fdata-sections -fvisibility=hidden -fno-stack-protector"
x64="-march=${MEDIA_CPU:-x86-64-v3} -mtune=generic" cross=
case "${MEDIA_SYSTEM:-$os $arch}" in
    'Linux x86_64') flags="$flags $x64"; vpx=x86_64-linux-gcc ;;
    'Linux aarch64') flags="$flags -march=armv8.2-a+dotprod"; vpx=arm64-linux-gcc ;;
    'Darwin arm64') export MACOSX_DEPLOYMENT_TARGET=${MACOSX_DEPLOYMENT_TARGET:-15.0}; vpx=arm64-darwin24-gcc ;;
    macos-x64) export MACOSX_DEPLOYMENT_TARGET=${MACOSX_DEPLOYMENT_TARGET:-15.0}; flags="$flags $x64"; vpx=x86_64-darwin24-gcc
        arch=x86_64 cross="-arch x86_64" ;;
    windows-x64) flags="$flags $x64 -D_WIN32_WINNT=0x0A00"; vpx=x86_64-win64-gcc
        arch=x86_64 cross="--target=x86_64-w64-windows-gnu -fuse-ld=lld -Wno-unused-command-line-argument" os=Windows ;;
    *) echo "media.sh: no recipe for ${MEDIA_SYSTEM:-$os $arch}" >&2; exit 1 ;;
esac
system=$(tr A-Z a-z <<<"$os") host=$arch-pc-$system ffmpeg_os=$system threads=pthreads
if test "$os" = Windows; then host=x86_64-w64-mingw32 ffmpeg_os=mingw32 threads=w32threads; fi
if test -n "$cross"; then
    # A compiler of its own, so that the checks and links of every build system use the target too.
    printf '#!/bin/sh\nexec "%s" %s "$@"\n' "$cc" "$cross" >"$work/cc"
    chmod +x "$work/cc"; cc=$work/cc
fi
if test -n "${BLOOD_SYSROOT:-}"; then flags="$flags --sysroot=$BLOOD_SYSROOT"; fi
ar=ar
command -v llvm-ar >/dev/null && ar=llvm-ar
test "$os" != Windows || ar=$host-ar
sum() { if command -v sha256sum >/dev/null; then sha256sum; else shasum -a 256; fi | cut -d' ' -f1; }

tar() { # -xf FILE -C DIR --strip-components=1, where GNU tar would want a bzip2 program
    case $2 in
        *.bz2) python3 -I -c 'import bz2, sys; sys.stdout.buffer.write(bz2.open(sys.argv[1]).read())' "$2" | command tar -xf - "${@:3}" ;;
        *) command tar "$@" ;;
    esac
}
fetch() { # NAME: unpacks the pinned archive whose file name starts with NAME to $work/src/NAME
    local digest file url
    read -r digest file url < <(grep " $1-" <<<"$sources")
    mkdir -p "$work/archives"
    if ! test -f "$work/archives/$file" || test "$(sum <"$work/archives/$file")" != "$digest"; then
        curl -fsSL --proto '=https' --proto-redir '=https' --retry 3 --max-time 300 -o "$work/archives/$file.part" "$url"
        test "$(sum <"$work/archives/$file.part")" = "$digest" || { echo "$file doesn't match its SHA-256" >&2; exit 1; }
        mv "$work/archives/$file.part" "$work/archives/$file"
    fi
    rm -rf "$work/src/$1"
    mkdir -p "$work/src/$1"
    tar -xf "$work/archives/$file" -C "$work/src/$1" --strip-components=1
}
compile() { # LIBRARY FLAGS -- FILES: plain C sources of small libraries, without their build systems
    local lib=$1 extra=$2; shift 3
    mkdir -p "$work/build/$lib"
    printf '%s\n' "$@" | xargs -P "$jobs" -I{} sh -c 'o=$1/$(echo "$2" | tr / _).o; exec $3 $4 $5 -w -c "$2" -o "$o"' _ "$work/build/$lib" {} "$cc" "$flags" "$extra"
    rm -f "$work/prefix/lib/$lib.a"
    "$ar" rcs "$work/prefix/lib/$lib.a" "$work/build/$lib"/*.o
}

build_opus() {
    fetch opus; cd "$work/src/opus"
    ./configure -q CC="$cc" CFLAGS="$flags" --host="$host" --prefix="$work/prefix" --disable-shared --disable-doc --disable-extra-programs --disable-dred --disable-deep-plc --disable-osce
    make -s -j"$jobs" install
}
build_dav1d() {
    fetch meson; fetch dav1d; cd "$work/src/dav1d"
    if test -n "$cross"; then
        local list; list="'$(sed "s/ /', '/g" <<<"$flags")'"
        printf "[binaries]\nc = '%s'\nar = '%s'\nwindres = 'x86_64-w64-mingw32-windres'\n[built-in options]\nc_args = [%s]\n[host_machine]\nsystem = '%s'\ncpu_family = '%s'\ncpu = '%s'\nendian = 'little'\n" \
            "$cc" "$(command -v "$ar")" "$list" "$system" "$arch" "$arch" >cross.ini
    fi
    CC="$cc" CFLAGS="$flags" python3 "$work/src/meson/meson.py" setup build ${cross:+--cross-file cross.ini} --prefix="$work/prefix" --libdir=lib --buildtype=release --default-library=static \
        -Denable_tools=false -Denable_tests=false -Dlogging=false -Dxxhash_muxer=disabled >/dev/null
    ninja -C build -j"$jobs" install >/dev/null
}
build_vpx() { # only the encoders: FFmpeg decodes
    fetch libvpx; cd "$work/src/libvpx"
    sed -i.orig '/ratectrl_rtc/d' libs.mk # an interface in C++, which nothing here uses
    CC="$cc" LD="$cc" ./configure --target="$vpx" --prefix="$work/prefix" --extra-cflags="$flags" --enable-pic --disable-examples --disable-tools --disable-docs \
        --disable-unit-tests --disable-vp9-decoder --enable-vp9-encoder --disable-vp8-decoder --enable-vp8-encoder --enable-realtime-only --disable-postproc --disable-webm-io --disable-libyuv \
        --enable-runtime-cpu-detect --disable-debug >/dev/null
    make -s -j"$jobs" install >/dev/null
}
build_h264() { # only the encoder. Its C++ needs no library: pkg/media/c/h264.c has the few functions it asks for
    fetch openh264; cd "$work/src/openh264"
    local asm include="-Icodec/api/wels -Icodec/common/inc -Icodec/encoder/core/inc -Icodec/encoder/plus/inc -Icodec/processing/interface -Icodec/processing/src/common"
    files() { # NAME SUFFIX: what the lists called NAME in its own makefiles hold
        local part
        for part in common processing encoder; do sed -n "/^[A-Z]*_$1=/,/^\$/p" "codec/$part/targets.mk" | grep -oE "/[A-Za-z0-9_/]+\.$2" | sed "s#^#codec/$part#"; done
    }
    local define="-DNDEBUG -nostdinc++ -fno-exceptions -fno-rtti -fno-threadsafe-statics"
    if test "$arch" = x86_64; then
        case $os in Linux) asm='-f elf64 -DUNIX64' ;; Darwin) asm='-f macho64 -DUNIX64 -DPREFIX' ;; Windows) asm='-f win64 -DWIN64' ;; esac
        mkdir -p "$work/build/libfwh264"
        files ASM_SRCS asm | xargs -P "$jobs" -I{} sh -c 'exec nasm $2 -DHAVE_AVX2 -Icodec/common/x86/ -o "$1/$(echo "$3" | tr / _).o" "$3"' _ "$work/build/libfwh264" "$asm" {}
        compile libfwh264 "$define -DX86_ASM -DHAVE_AVX2 $include" -- $(files CPP_SRCS cpp)
    else
        compile libfwh264 "$define -DHAVE_NEON_AARCH64 -Icodec/common/arm64 $include" -- $(files CPP_SRCS cpp) $(files ASM_ARM64_SRCS S)
    fi
}
build_ffmpeg() { # LGPL: neither --enable-gpl nor --enable-nonfree
    fetch ffmpeg; cd "$work/src/ffmpeg"
    PKG_CONFIG_LIBDIR="$work/prefix/lib/pkgconfig" ./configure --cc="$cc" --ar="$ar" --prefix="$work/prefix" --extra-cflags="$flags" --pkg-config-flags=--static \
        ${cross:+--enable-cross-compile --arch="$arch" --target-os="$ffmpeg_os"} ${BLOOD_SYSROOT:+--extra-ldflags="--sysroot=$BLOOD_SYSROOT -fuse-ld=lld"} --disable-everything --disable-autodetect --disable-programs --disable-doc --disable-network --disable-debug --disable-avdevice \
        --disable-avfilter --disable-swscale --enable-static --disable-shared --enable-pic "--enable-$threads" --enable-libdav1d --disable-iconv \
        --enable-decoder=mp3float,aac,opus,vorbis,flac,alac,h264,vp8,vp9,libdav1d,pcm_s16le,pcm_s24le,pcm_s32le,pcm_u8,pcm_f32le,pcm_f64le,pcm_mulaw,pcm_alaw,pcm_s16be,pcm_s24be \
        --enable-demuxer=mov,matroska,ogg,mp3,aac,flac,wav --enable-parser=mpegaudio,aac,opus,vorbis,flac,h264,vp8,vp9,av1 \
        --enable-muxer=webm,matroska --enable-bsf=vp9_superframe_split,av1_frame_split,extract_extradata >/dev/null
    grep -q '^#define CONFIG_GPL 0' config.h && grep -q '^#define CONFIG_NONFREE 0' config.h
    make -s -j"$jobs" install >/dev/null
}
build_mbedtls() {
    fetch mbedtls; cd "$work/src/mbedtls"
    python3 scripts/config.py set MBEDTLS_SSL_DTLS_SRTP
    compile libfwtls "-Iinclude -Ilibrary" -- library/*.c
}
build_srtp() {
    fetch libsrtp; cd "$work/src/libsrtp"
    { if test "$os" = Windows; then echo '#define HAVE_WINSOCK2_H 1'; else printf '#define HAVE_%s_H 1\n' ARPA_INET NETINET_IN; fi; cat <<H; } >config.h
#define CPU_CISC 1
#define HAVE_INTTYPES_H 1
#define HAVE_STDINT_H 1
#define HAVE_STDLIB_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_UNISTD_H 1
#define HAVE_UINT8_T 1
#define HAVE_UINT16_T 1
#define HAVE_UINT32_T 1
#define HAVE_UINT64_T 1
#define SIZEOF_UNSIGNED_LONG $(test "$os" = Windows && echo 4 || echo 8)
#define SIZEOF_UNSIGNED_LONG_LONG 8
#define PACKAGE_STRING "libsrtp2 2.8.3"
#define PACKAGE_VERSION "2.8.3"
#define ERR_REPORTING_STDOUT 0
H
    compile libfwsrtp "-DHAVE_CONFIG_H -I. -Iinclude -Icrypto/include" -- srtp/*.c crypto/cipher/{cipher,cipher_test_cases,null_cipher,aes,aes_icm}.c \
        crypto/hash/{auth,auth_test_cases,null_auth,hmac,sha1}.c crypto/kernel/*.c crypto/math/datatypes.c crypto/replay/*.c
}
build_sctp() {
    fetch usrsctp; cd "$work/src/usrsctp"
    local define="-D__Userspace__ -DSCTP_SIMPLE_ALLOCATOR -DSCTP_PROCESS_LEVEL_LOCKS -DINET -DINET6"
    case $os in Linux) define="$define -D_GNU_SOURCE" ;; Darwin) define="$define -D__APPLE_USE_RFC_2292 -DHAVE_SA_LEN -DHAVE_SIN_LEN -DHAVE_SIN6_LEN -DHAVE_SCONN_LEN" ;; esac
    compile libfwsctp "$define -Iusrsctplib" -- usrsctplib/*.c usrsctplib/netinet/*.c usrsctplib/netinet6/*.c
}
build_juice() {
    fetch libjuice; cd "$work/src/libjuice"
    # iceTransportPolicy "relay": no pair that sends from the machine's own address. And with no other network, as in a
    # container without one, two pages can still call each other over loopback.
    perl -0pi -e 's/(\tvoid \*user_ptr;\n\n\} juice_config_t;)/\tbool relay_only;\n$1/; s/(JUICE_EXPORT void juice_destroy)/JUICE_EXPORT void *juice_get_user(juice_agent_t *agent);\n$1/' include/juice/juice.h
    perl -0pi -e 's/(\tagent->config.cb_recv = config->cb_recv;)/$1\n\tagent->config.relay_only = config->relay_only;/;
        s/(int agent_add_candidate_pair\(juice_agent_t \*agent.*?\{\n)/$1\tif (!local && agent->config.relay_only)\n\t\treturn 0;\n/s;' src/agent.c
    perl -0pi -e 's/(\tfreeifaddrs\(ifas\);\n)/$1\taddr_record_t loopback;\n\tif (!ret && count > 0 && udp_get_local_addr(sock, AF_INET, &loopback) == 0) {\n\t\tret = 1;\n\t\t*current = loopback;\n\t}\n/' src/udp.c
    grep -q 'addr_record_t loopback' src/udp.c
    printf '\nvoid *juice_get_user(juice_agent_t *agent) { return agent->config.user_ptr; }\n' >>src/agent.c
    test "$(grep -c 'relay_only' src/agent.c)" = 2 && grep -q relay_only include/juice/juice.h && grep -q juice_get_user include/juice/juice.h
    compile libfwjuice "-D_GNU_SOURCE -DJUICE_STATIC -DUSE_NETTLE=0 -Iinclude/juice -Iinclude" -- src/*.c
}

mkdir -p "$work/prefix/lib" "$work/prefix/include" "$work/stamps" "$work/logs"
stamp() { # NAME: what the result of this library depends on
    { declare -f "build_$1" compile fetch; grep -E "^[0-9a-f]{64} ($2)-" <<<"$sources"; echo "$flags $cc $("$cc" --version | head -1)"; } | sum
}
one() { # NAME PINS
    local want; want=$(stamp "$1" "$2")
    if test "$(cat "$work/stamps/$1" 2>/dev/null)" = "$want"; then return; fi
    echo "building $1"
    # Not in a condition: there `set -e` has no effect.
    set +e; (set -e; "build_$1") >"$work/logs/$1" 2>&1; local failed=$?; set -e
    if test "$failed" != 0; then echo "$1 failed:" >&2; tail -30 "$work/logs/$1" >&2; exit 1; fi
    echo "$want" >"$work/stamps/$1"
}
one opus opus; one dav1d 'dav1d|meson'; one vpx libvpx; one h264 openh264; one ffmpeg ffmpeg
one mbedtls mbedtls; one srtp libsrtp; one sctp usrsctp; one juice libjuice

# One archive, so that the program links one library. Object names repeat between libraries, which `ar` scripts keep apart.
all=$(cat "$work"/stamps/* | sum)
if test "$(cat "$out/.stamp" 2>/dev/null)" != "$all" || ! test -f "$out/libfwmedia.a"; then
    rm -f "$out/libfwmedia.a"
    libs=(libavformat libavcodec libswresample libavutil libdav1d libopus libvpx libfwh264 libfwtls libfwsrtp libfwsctp libfwjuice)
    if test "$os" = Darwin; then # its `ar` knows no scripts
        (cd "$work/prefix/lib" && libtool -static -no_warning_for_no_symbols -o "$out/libfwmedia.a" "${libs[@]/%/.a}")
    else
        { echo "create $out/libfwmedia.a"; for lib in "${libs[@]}"; do echo "addlib $work/prefix/lib/$lib.a"; done; echo save; echo end; } | "$ar" -M
    fi
    echo "$all" >"$out/.stamp"
fi
# The headers the C sources of pkg/media include.
rm -rf "$out/../include"; mkdir -p "$out/../include"
cp -R "$work/prefix/include/"{libavformat,libavcodec,libavutil,libswresample,opus,vpx} "$out/../include/"
cp -R "$work/src/mbedtls/include/"{mbedtls,psa} "$out/../include/"
cp "$work/src/openh264/codec/api/wels/"*.h "$out/../include/"
cp "$work/src/libsrtp/include/srtp.h" "$work/src/libsrtp/crypto/include/"*.h "$work/src/usrsctp/usrsctplib/usrsctp.h" "$work/src/libjuice/include/juice/juice.h" "$out/../include/"
ls -l "$out/libfwmedia.a"
