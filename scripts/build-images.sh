#!/bin/bash
# Host-side image packer: creates HD00_nugget_linux*.hda and HD20_apps*.hda
# inside build/images/ from build/boot/ and build/apps/.
#
# Usage:
#   DEBUG=1 ./scripts/build-images.sh [unified|68000|68020]
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
TARGET="${1:-unified}"
DEBUG="${DEBUG:-}"
DBG_SFX="${DEBUG:+_debug}"

# Find Python with machfs (local .venv, sibling nugget-linux/.venv, or python3)
if [ -n "${PY:-}" ]; then
  :
elif [ -x "$REPO/.venv/bin/python" ]; then
  PY="$REPO/.venv/bin/python"
elif [ -x "$REPO/../nugget-linux/.venv/bin/python" ]; then
  PY="$REPO/../nugget-linux/.venv/bin/python"
else
  PY="python3"
fi

mkdir -p "$REPO/build/images"
B="$REPO/build/boot"
IMG="$REPO/build/images"
cd "$REPO/boot"

if [ "$TARGET" = "unified" ]; then
  "$PY" -I mkfloppy.py \
    --header bootblock-header.bin \
    --boot "$B/boot.bin" \
    --stage2 "$B/stage2-68020.bin" \
    --stream "hd,DESKTOP,$B/stream-68000.bin" \
    --root "$B/romfs-68000.bin" \
    --kernel020 "$B/stream-68020.bin" \
    --root020 "$B/romfs-68020.bin" \
    --size $((7 * 1024 * 1024)) \
    --volname "Nugget HD" \
    --out "$B/nugget-unified-hd.dsk"
  python3 -I mkhda.py "$B/nugget-unified-hd.dsk" "$B/scsidrvr.bin" "$IMG/HD00_nugget_linux${DBG_SFX}.hda"
  "$REPO/boot/mkapps-hda.sh" unified "$IMG/HD20_apps.hda"
  ls -lh "$IMG/HD00_nugget_linux${DBG_SFX}.hda" "$IMG/HD20_apps.hda"
elif [ "$TARGET" = "68000" ]; then
  "$PY" -I mkfloppy.py \
    --header bootblock-header.bin \
    --boot "$B/boot.bin" \
    --stage2 "$B/stage2-68000.bin" \
    --stream "hd,DESKTOP,$B/stream-68000.bin" \
    --root "$B/romfs-68000.bin" \
    --size $((4 * 1024 * 1024)) \
    --volname "Nugget HD" \
    --out "$B/nugget-68000-hd.dsk"
  python3 -I mkhda.py "$B/nugget-68000-hd.dsk" "$B/scsidrvr.bin" "$IMG/HD00_nugget_linux_68000${DBG_SFX}.hda"
  "$REPO/boot/mkapps-hda.sh" 68000 "$IMG/HD20_apps_68000.hda"
  ls -lh "$IMG/HD00_nugget_linux_68000${DBG_SFX}.hda" "$IMG/HD20_apps_68000.hda"
elif [ "$TARGET" = "68020" ]; then
  "$PY" -I mkfloppy.py \
    --header bootblock-header.bin \
    --boot "$B/boot.bin" \
    --stage2 "$B/stage2-68020.bin" \
    --stream "hd,DESKTOP,$B/stream-68020.bin" \
    --root "$B/romfs-68020.bin" \
    --size $((3 * 1024 * 1024)) \
    --volname "Nugget HD" \
    --out "$B/nugget-68020-hd.dsk"
  python3 -I mkhda.py "$B/nugget-68020-hd.dsk" "$B/scsidrvr.bin" "$IMG/HD00_nugget_linux_68020${DBG_SFX}.hda"
  "$REPO/boot/mkapps-hda.sh" 68020 "$IMG/HD20_apps_68020.hda"
  ls -lh "$IMG/HD00_nugget_linux_68020${DBG_SFX}.hda" "$IMG/HD20_apps_68020.hda"
else
  echo "Unknown target: $TARGET (expected unified, 68000, or 68020)" >&2
  exit 1
fi
