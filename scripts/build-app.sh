#!/bin/bash
# Runs inside the macplus-build container.
# Uniform compiler for any NugDesk SDK app (src/apps/<app>/).
#
# Usage:
#   ARCH=68000|68020 [FPU=1] [STACK=4096] [CFLAGS="..."] \
#     build-app.sh OUT_BIN SRC1.c [SRC2.c ...]
#
# Automatically includes:
#   -I/repo/src/sdk/include
#   -I/repo/build/sdk/include
# Links against /repo/build/sdk/<tag>/libnug.a (nugapp, nugfield, nugmodem, str68000, rowblit).
set -euo pipefail

OUT="$1"; shift
REPO="${REPO:-/repo}"
ARCH="${ARCH:-68000}"
if [ -n "${RADIUS:-}" ]; then ARCH="68020"; fi
FPU="${FPU:-}"
STACK="${STACK:-4096}"
EXTRA_CFLAGS="${CFLAGS:-}"
CROSS="${CROSS:-m68k-macplus-uclinux-uclibc-}"
W=/home/build/work
FLTHDR=$(ls /home/build/x-tools/*/bin/*flthdr | head -1)

if [ "$ARCH" = "68020" ]; then
  SYSROOT="$W/sysroot-bb-radius"
  OPT_CFLAGS="-O2"
  if [ -n "$FPU" ]; then
    CPU_CFLAGS="-m68020 -m68881"
    SDK_TAG="68020-fpu"
  else
    CPU_CFLAGS="-m68020 -msoft-float"
    SDK_TAG="68020"
  fi
else
  SYSROOT="$W/sysroot-bb"
  OPT_CFLAGS="-Os"
  CPU_CFLAGS="-m68000"
  SDK_TAG="68000"
fi

SDK_LIB="$REPO/build/sdk/$SDK_TAG/libnug.a"
SDK_INC="$REPO/src/sdk/include"
GEN_INC="$REPO/build/sdk/include"

if [ ! -f "$SDK_LIB" ] || [ ! -f "$GEN_INC/font6x13.h" ]; then
  "$REPO/scripts/build-sdk.sh" "$ARCH"
fi

mkdir -p "$(dirname "$OUT")"

# Link str68000.o ahead of uClibc so hand-tuned memcpy/memmove/memset win,
# then libnug.a for nugapp/nugfield/nugmodem/rowblit.
${CROSS}gcc --sysroot="$SYSROOT" \
  -I"$SDK_INC" -I"$GEN_INC" -I"$REPO/src/sdk/lib" $EXTRA_CFLAGS \
  $OPT_CFLAGS $CPU_CFLAGS -msep-data -fno-common \
  -ffunction-sections -fdata-sections -Wl,--gc-sections -Wl,-elf2flt -Wl,-move-rodata \
  -Wl,-u,__mulsi3,-u,__divsi3,-u,__udivsi3,-u,__modsi3,-u,__umodsi3 \
  -o "$OUT" "$@" "$REPO/build/sdk/$SDK_TAG/str68000.o" "$SDK_LIB"

# Safety check: reject GCC bug that accesses half of a 4-byte GOT slot via a5@(n)
if ${CROSS}objdump -d "$OUT.gdb" |
   awk '/^[0-9a-f]+ </ { s = $2 ~ /^<\.L/ } !s' |
   grep -E '\s[a-z]+[wb]\s+%a5@\([0-9]*[02468]\)' |
   grep -vE '%a5@\([0-9]*\)@' |
   awk '{ if (match($0, /%a5@\([0-9]+\)/)) { n = substr($0, RSTART + 5, RLENGTH - 6) + 0; if (n % 4 == 0) { print; f = 1 } } } END { exit !f }'; then
  echo "build-app.sh: $OUT: gcc used part of a GOT slot (above): rework the C" >&2
  rm -f "$OUT" "$OUT.gdb"
  exit 1
fi

SYMS_DIR="$REPO/build/syms/$ARCH"
mkdir -p "$SYMS_DIR"
mv -f "$OUT.gdb" "$SYMS_DIR/$(basename "$OUT").gdb"

$FLTHDR -s "$STACK" "$OUT" >/dev/null
per=$($FLTHDR "$OUT" | awk '/Data Start/{ds=strtonum($3)} /BSS End/{be=strtonum($3)} /Stack Size/{st=strtonum($3)} END{print be-ds+st}')
printf 'NUGAPP1\n' >> "$OUT"
printf '  [%s] %-22s %6d B  (RAM: %d B)\n' "$ARCH" "$(basename "$OUT")" "$(stat -c %s "$OUT")" "$per"
