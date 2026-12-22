#!/bin/bash
# Runs inside the macplus-build container.
# Builds boot.bin, scsidrvr.bin, stage2.bin, and compressed kernel stream(s)
# into /repo/build/boot/.
set -euo pipefail

REPO="${REPO:-/repo}"
ARCH="${1:-68000}"
P="${CROSS:-m68k-macplus-uclinux-uclibc-}"
K="$REPO/src/mackerel-linux"
B="$REPO/build/boot"

if [ "$ARCH" = "68020" ]; then
  KO="/home/build/work/kbuild-nethd-radius"
  S2_DEFS="-DRADIUS16"
else
  KO="/home/build/work/kbuild-nethd"
  S2_DEFS=""
fi

mkdir -p /tmp/fl "$B"
cd "$REPO/boot"

${P}gcc -m68000 -c -o /tmp/fl/boot.o boot.S
${P}ld -Ttext=0 --oformat binary -o "$B/boot.bin" /tmp/fl/boot.o
echo "boot.bin: $(stat -c %s "$B/boot.bin") bytes (max $((1024 - 0x8A)))"

${P}gcc -m68000 -c -o /tmp/fl/scsidrvr.o scsidrvr.S
${P}ld -Ttext=0 --oformat binary -o "$B/scsidrvr.bin" /tmp/fl/scsidrvr.o

${P}gcc -m68000 -mno-sep-data -std=gnu11 -Os -ffreestanding -fno-builtin -nostdlib -fno-pic \
  -mstrict-align -fno-store-merging -fno-asynchronous-unwind-tables $S2_DEFS \
  -D__KERNEL__ -I"$K/include" -I"$K/arch/m68k/include" -I"$KO/include" -I"$KO/arch/m68k/include/generated" \
  -I"$K/include/uapi" -I"$K/arch/m68k/include/uapi" -I"$KO/include/generated/uapi" \
  -include "$K/include/linux/compiler-version.h" -include "$K/include/linux/kconfig.h" \
  -c -o /tmp/fl/stage2.o stage2.c
${P}ld -T stage2.ld -o /tmp/fl/stage2.elf /tmp/fl/stage2.o $(${P}gcc -print-libgcc-file-name)
${P}objcopy -O binary /tmp/fl/stage2.elf "$B/stage2-$ARCH.bin"
s2=$(stat -c %s "$B/stage2-$ARCH.bin")
end=$(${P}nm /tmp/fl/stage2.elf | awk '/ _end$/{print $1}')
echo "stage2 [$ARCH]: $s2 bytes, ends at 0x$end (limit 0x3C4000)"
[ $((0x$end)) -le $((0x3C4000)) ] || { echo "stage 2 too big"; exit 1; }

# Compress kernel stream with zopfli + 4-byte big-endian uncompressed size trailer
be32() { printf "$(printf '\\%03o' $(($1 >> 24 & 255)) $(($1 >> 16 & 255)) $(($1 >> 8 & 255)) $(($1 & 255)))"; }
KIMG="$B/kernel-$ARCH.bin"
STREAM="$B/stream-$ARCH.bin"
if [ -n "${FORCE_BOOT:-}" ] || [ ! -f "$STREAM" ] || [ "$KIMG" -nt "$STREAM" ]; then
  zopfli --gzip -i${ZOPFLI_ITER:-15} -c "$KIMG" > /tmp/fl/k.gz
  { cat /tmp/fl/k.gz; be32 "$(stat -c %s "$KIMG")"; } > "$STREAM"
  echo "stream [$ARCH]: $(stat -c %s "$KIMG") -> $(stat -c %s "$STREAM") bytes"
else
  echo "stream [$ARCH]: up to date ($(stat -c %s "$STREAM") bytes)"
fi
