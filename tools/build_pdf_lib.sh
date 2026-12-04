#!/usr/bin/env bash
set -euo pipefail

# Build only the pinned static libraries, never MuPDF's executables or GUI.
[[ $# == 3 ]] || { echo 'usage: build_pdf_lib.sh MUPDF_SOURCE OUTPUT_DIR switch|host' >&2; exit 2; }
src=$(realpath "$1")
out=$(realpath -m "$2")
[[ -f "$src/include/mupdf/fitz/version.h" ]]
grep -q 'FZ_VERSION "1.28.6"' "$src/include/mupdf/fitz/version.h"

xcflags='-DFZ_ENABLE_CBZ=0 -DFZ_ENABLE_IMG=0 -DFZ_ENABLE_ODT_OUTPUT=0 -DFZ_ENABLE_OCR_OUTPUT=0 -DFZ_ENABLE_HYPHEN=0'
case "$3" in
  switch)
    : "${DEVKITPRO:?Set DEVKITPRO to devkitPro}"
    dka=${DEVKITA64:-$DEVKITPRO/devkitA64}/bin/aarch64-none-elf
    port=${MEDIA_PORTLIBS:-$DEVKITPRO/portlibs/switch}
    args=(OS=Switch "CC=$dka-gcc" "CXX=$dka-g++" "LD=$dka-ld" "AR=$dka-ar" "RANLIB=$dka-ranlib")
    ft="-I$port/include/freetype2 -I$port/include"
    mkdir -p "$out"
    # newlib's historical quad macro conflicts with MuPDF's structure members.
    cp "$(dirname "$(realpath "$0")")/mupdf_switch_compat.h" "$out/switch-compat.h"
    xcflags="$xcflags -include $out/switch-compat.h -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE -D__SWITCH__ -I$port/include -I$DEVKITPRO/portlibs/switch/include -I$DEVKITPRO/libnx/include"
    ;;
  host)
    args=(OS=Linux)
    ft=$(pkg-config --cflags freetype2)
    ;;
  *) echo 'select switch or host' >&2; exit 2;;
esac

make -C "$src" -j"${JOBS:-8}" OUT="$out" "${args[@]}" build=release \
    mujs=no html=no xps=no svg=no extract=no tesseract=no barcode=no threading=no brotli=no \
    tofu_cjk_ext=yes HAVE_LIBCRYPTO=no HAVE_JPEGXR=no \
    USE_SYSTEM_FREETYPE=yes "SYS_FREETYPE_CFLAGS=$ft" USE_SYSTEM_ZLIB=yes \
    "XCFLAGS=$xcflags" libs
