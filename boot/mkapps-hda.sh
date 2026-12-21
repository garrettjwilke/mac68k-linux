#!/bin/bash
# Build a read/write FAT32 BlueSCSI Apps image (HD20_apps*.hda) on macOS.
#
# Usage:
#   ./boot/mkapps-hda.sh [ARCH=unified|68000|68020] [OUT_IMG] [SIZE_MB]
#
# Reads compiled binaries from build/apps/{68000,68020}/{Applications,Games}/
# and populates:
#   /         <- Applications/*
#   /Games/   <- Games/*
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$SCRIPT_DIR/.." && pwd)"
APP_ARCH="${1:-unified}"
if [ "$APP_ARCH" = "unified" ]; then
  DEFAULT_OUT="$REPO/build/images/HD20_apps.hda"
else
  DEFAULT_OUT="$REPO/build/images/HD20_apps_${APP_ARCH}.hda"
fi
OUT_IMG="${2:-$DEFAULT_OUT}"
SIZE_MB="${3:-${APPS_SIZE_MB:-64}}"
VOLNAME="NUGAPPS"
BUILTINS="${NUGDESK_BUILTINS:-}"

APPS_68K="$REPO/build/apps/68000"
APPS_020="$REPO/build/apps/68020"

export COPYFILE_DISABLE=1

DEV=""
MNT=""
cleanup() {
  if [ -n "${DEV:-}" ]; then
    sync || true
    hdiutil detach "$DEV" >/dev/null 2>&1 || hdiutil detach -force "$DEV" >/dev/null 2>&1 || true
  fi
}
trap cleanup EXIT INT TERM

TMP="${OUT_IMG}.new.$$"
rm -f "$TMP"
mkdir -p "$(dirname "$OUT_IMG")"

echo "Creating $OUT_IMG (${SIZE_MB} MiB FAT32, arch=$APP_ARCH) ..."
dd if=/dev/zero of="$TMP" bs=1048576 count="$SIZE_MB" status=none
DEV=$(hdiutil attach -nomount -imagekey diskimage-class=CRawDiskImage "$TMP" | awk 'NR==1 {print $1}')
if ! diskutil eraseDisk FAT32 "$VOLNAME" MBRFormat "$DEV" >/dev/null 2>&1; then
  echo "Error: diskutil eraseDisk FAT32 failed for $DEV" >&2
  exit 1
fi
hdiutil detach "$DEV" >/dev/null
DEV=""

OUT=$(hdiutil attach -imagekey diskimage-class=CRawDiskImage "$TMP")
DEV=$(echo "$OUT" | awk 'NR==1 {print $1}')
MNT=$(echo "$OUT" | awk '/\/Volumes\// {sub(/^.*\/Volumes\//, "/Volumes/"); print; exit}')
if [ -z "$MNT" ] || [ ! -d "$MNT" ]; then
  echo "Error: failed to mount $TMP" >&2
  echo "$OUT" >&2
  exit 1
fi

if [ "$APP_ARCH" = "unified" ]; then
  UNI_DIR="$REPO/build/apps/unified"
  rm -rf "$UNI_DIR"
  merge_dir() {
    local sub="$1" dst="$2"
    mkdir -p "$dst" "$UNI_DIR/$sub"
    for f in "$APPS_68K/$sub"/* "$APPS_020/$sub"/*; do
      [ -f "$f" ] || continue
      local name="$(basename "$f")"
      [ -e "$dst/$name" ] && continue
      local b68k="$APPS_68K/$sub/$name"
      local b020="$APPS_020/$sub/$name"
      [ -f "$b68k" ] || b68k=""
      [ -f "$b020" ] || b020=""
      python3 "$SCRIPT_DIR/mkfat.py" "$UNI_DIR/$sub/$name" "$b68k" "$b020"
      cp -f "$UNI_DIR/$sub/$name" "$dst/$name"
    done
  }
  [ -d "$APPS_68K/Applications" ] || [ -d "$APPS_020/Applications" ] && merge_dir Applications "$MNT"
  [ -d "$APPS_68K/Games" ] || [ -d "$APPS_020/Games" ] && merge_dir Games "$MNT/Games"
else
  SRC_DIR="$REPO/build/apps/$APP_ARCH"
  if [ -d "$SRC_DIR/Applications" ]; then
    cp -f "$SRC_DIR/Applications"/* "$MNT"/ 2>/dev/null || true
  fi
  if [ -d "$SRC_DIR/Games" ]; then
    mkdir -p "$MNT/Games"
    cp -f "$SRC_DIR/Games"/* "$MNT/Games"/ 2>/dev/null || true
  fi
fi

# Built-in nugdesk applets as lightweight stubs (only for any not yet extracted)
for b in $BUILTINS; do
  [ -e "$MNT/$b" ] || printf 'NUGBUILTIN:%s\n' "$b" > "$MNT/$b"
done

# Pre-computed index file so nugdesk loads the Apps menu in a single sector read
(
  cd "$MNT"
  for f in *; do
    [ -f "$f" ] && printf '%s\n' "$f"
  done
  for d in */; do
    [ -d "$d" ] || continue
    d="${d%/}"
    for f in "$d"/*; do
      [ -f "$f" ] && printf '%s\n' "$f"
    done
  done
) | LC_ALL=C sort > "$MNT/.apps.idx"

find "$MNT" -name '._*' -delete 2>/dev/null || true
sync
hdiutil detach "$DEV" >/dev/null
DEV=""
MNT=""

mv "$TMP" "$OUT_IMG"
echo "wrote $OUT_IMG ($(ls -lh "$OUT_IMG" | awk '{print $5}'))"
