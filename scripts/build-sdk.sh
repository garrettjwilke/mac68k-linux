#!/bin/bash
# Runs inside the macplus-build container.
# Generates shared font + icon headers into /repo/build/sdk/include and
# builds libnug.a for the requested architecture (68000, 68020, or all).
# Incremental: skips up-to-date targets unless FORCE_SDK=1.
set -euo pipefail

REPO="${REPO:-/repo}"
ARCH_TARGET="${1:-all}"
CROSS="${CROSS:-m68k-macplus-uclinux-uclibc-}"
FORCE_SDK="${FORCE_SDK:-}"
W=/home/build/work
INC="$REPO/build/sdk/include"

mkdir -p "$INC"

is_newer_in() {
  local ref="$1"; shift
  [ -f "$ref" ] || return 0
  [ -n "$(find "$@" -type f -newer "$ref" -print -quit 2>/dev/null)" ]
}

# 1. Shared generated headers (fonts + desktop icons + about logo)
if [ -n "$FORCE_SDK" ] || is_newer_in "$INC/font6x13.h" "$REPO/src/sdk/fonts"; then
  REPO="$REPO" "$REPO/src/sdk/fonts/gen-fonts.sh" "$INC"
fi
if [ -n "$FORCE_SDK" ] || is_newer_in "$INC/wmicons.h" "$REPO/assets/icons"; then
  python3 -I "$REPO/assets/icons/mkwmicons.py" --out "$INC"
fi
if [ -d "$REPO/src/sdk/icons" ] && { [ -n "$FORCE_SDK" ] || is_newer_in "$INC/nug_ui_icons.h" "$REPO/src/sdk/icons" "$REPO/src/sdk/tools/nugicons.py"; }; then
  python3 -I "$REPO/src/sdk/tools/nugicons.py" "$REPO/src/sdk/icons" "$INC/nug_ui_icons.h" NUG_UI_ICONS_H
fi

build_lib() {
  local tag="$1"
  local sysroot="$2"
  local opt="$3"
  local cpu="$4"
  local outdir="$REPO/build/sdk/$tag"
  local lib="$outdir/libnug.a"
  mkdir -p "$outdir"

  if [ -z "$FORCE_SDK" ] && [ -f "$lib" ] && [ -f "$outdir/str68000.o" ] &&
     ! is_newer_in "$lib" "$REPO/src/sdk/lib" "$REPO/src/sdk/include" "$INC"; then
    return 0
  fi

  local common_flags="--sysroot=$sysroot -I$REPO/src/sdk/include -I$INC -I$REPO/src/sdk/lib -I$REPO/src/mackerel-linux/arch/m68k/include $opt $cpu -msep-data -fno-common -ffunction-sections -fdata-sections"

  ${CROSS}gcc $common_flags -c -o "$outdir/nugapp.o" "$REPO/src/sdk/lib/nugapp.c"
  ${CROSS}gcc $common_flags -c -o "$outdir/nugmodem.o" "$REPO/src/sdk/lib/nugmodem.c"
  ${CROSS}gcc $common_flags -c -o "$outdir/nugsidebar.o" "$REPO/src/sdk/lib/nugsidebar.c"
  ${CROSS}gcc $common_flags -c -o "$outdir/nugicon.o" "$REPO/src/sdk/lib/nugicon.c"
  ${CROSS}gcc $common_flags -c -o "$outdir/nugsettings.o" "$REPO/src/sdk/lib/nugsettings.c"
  ${CROSS}gcc $common_flags -c -o "$outdir/nugtabs.o" "$REPO/src/sdk/lib/nugtabs.c"
  ${CROSS}gcc $common_flags -c -o "$outdir/nugui.o" "$REPO/src/sdk/lib/nugui.c"
  ${CROSS}gcc $cpu -c -o "$outdir/str68000.o" "$REPO/src/sdk/lib/str68000.S"
  ${CROSS}gcc $cpu -c -o "$outdir/rowblit.o" "$REPO/src/sdk/lib/rowblit.S"
  ${CROSS}gcc $cpu -c -o "$outdir/draw68000.o" "$REPO/src/sdk/lib/draw68000.S"
  ${CROSS}gcc $cpu -c -o "$outdir/draw_direct68k.o" "$REPO/src/sdk/lib/draw_direct68k.S"

  rm -f "$lib"
  ${CROSS}ar rcs "$lib" \
    "$outdir/nugapp.o" "$outdir/nugmodem.o" "$outdir/nugsidebar.o" "$outdir/nugicon.o" \
    "$outdir/nugsettings.o" "$outdir/nugtabs.o" "$outdir/nugui.o" \
    "$outdir/str68000.o" "$outdir/rowblit.o" "$outdir/draw68000.o" "$outdir/draw_direct68k.o"
  echo "sdk: built $lib"
}

if [ "$ARCH_TARGET" = "68000" ] || [ "$ARCH_TARGET" = "all" ]; then
  [ -d "$W/sysroot-bb" ] || RADIUS= "$REPO/docker/build-uclibc.sh" | tail -1
  build_lib "68000" "$W/sysroot-bb" "-Os" "-m68000"
fi

if [ "$ARCH_TARGET" = "68020" ] || [ "$ARCH_TARGET" = "all" ]; then
  [ -d "$W/sysroot-bb-radius" ] || RADIUS=1 "$REPO/docker/build-uclibc.sh" | tail -1
  build_lib "68020"     "$W/sysroot-bb-radius" "-O2" "-m68020 -msoft-float"
  build_lib "68020-fpu" "$W/sysroot-bb-radius" "-O2" "-m68020 -m68881"
fi
