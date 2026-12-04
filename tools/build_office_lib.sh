#!/usr/bin/env bash
set -euo pipefail

# Build libarchive only, with zlib, and without command-line tools, I/O helpers
# for optional formats, or extra parser/crypto dependencies.
[[ $# == 3 ]] || { echo 'usage: build_office_lib.sh LIBARCHIVE_SOURCE OUTPUT_DIR switch|host' >&2; exit 2; }
src=$(realpath "$1")
out=$(realpath -m "$2")
root=$(cd "$(dirname "$0")/.." && pwd)
grep -qx '3008011' "$src/build/version"

case "$3" in
  switch)
    : "${DEVKITPRO:?Set DEVKITPRO to devkitPro}"
    port="$DEVKITPRO/portlibs/switch"
    args=("-DCMAKE_TOOLCHAIN_FILE=$root/borealis/switch-toolchain.cmake"
          "-DCMAKE_C_FLAGS=-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE -ffunction-sections -fdata-sections -D__SWITCH__ -I$DEVKITPRO/libnx/include"
          "-DZLIB_LIBRARY=$port/lib/libz.a" "-DZLIB_INCLUDE_DIR=$port/include"
          -DHAVE_OPENAT=OFF -DHAVE_FSTATVFS=OFF -DHAVE_FORK=OFF -DHAVE_VFORK=OFF -DHAVE_POSIX_SPAWN=OFF
          -DHAVE__FSEEKI64=OFF -DHAVE_TIMEGM=OFF)
    ;;
  host) args=() ;;
  *) echo 'select switch or host' >&2; exit 2;;
esac

cmake -S "$src" -B "$out" "${args[@]}" -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
    "-DCMAKE_PROJECT_libarchive_INCLUDE=$root/tools/archive_readonly.cmake" \
    -DENABLE_TAR=OFF -DENABLE_CPIO=OFF -DENABLE_CAT=OFF -DENABLE_UNZIP=OFF -DENABLE_TEST=OFF \
    -DENABLE_OPENSSL=OFF -DENABLE_MBEDTLS=OFF -DENABLE_NETTLE=OFF -DENABLE_MD=OFF -DENABLE_LIBB2=OFF \
    -DENABLE_LZ4=OFF -DENABLE_LZMA=OFF -DENABLE_ZSTD=OFF -DENABLE_BZip2=OFF -DENABLE_ZLIB=ON \
    -DENABLE_LIBXML2=OFF -DENABLE_EXPAT=OFF -DENABLE_BSDXML=OFF -DENABLE_ICONV=OFF \
    -DENABLE_PCREPOSIX=OFF -DENABLE_PCRE2POSIX=OFF -DENABLE_XATTR=OFF -DENABLE_ACL=OFF
cmake --build "$out" --target archive_static -j "${JOBS:-8}"
