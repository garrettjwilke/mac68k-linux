#!/bin/bash
# Create a fresh read/write FAT32 BlueSCSI Home directory image (HD10_home_directory.hda)
# on macOS with a default /root/profile ready to go.
#
# Usage:
#   ./scripts/mkhome-hda.sh [--force] [OUT_IMG] [SIZE_MB]
#
# Defaults:
#   OUT_IMG = build/images/HD10_home_directory.hda
#   SIZE_MB = 100
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
FORCE=0

while [ $# -gt 0 ]; do
  case "$1" in
    -f|--force) FORCE=1; shift ;;
    -h|--help)
      sed -n '2,10p' "$0"
      exit 0
      ;;
    --) shift; break ;;
    -*)
      echo "Unknown option: $1" >&2
      exit 1
      ;;
    *) break ;;
  esac
done

OUT_IMG="${1:-$REPO/build/images/HD10_home_directory.hda}"
SIZE_MB="${2:-${HOME_SIZE_MB:-100}}"
VOLNAME="NUGHOME"

if [ -e "$OUT_IMG" ] && [ "$FORCE" -ne 1 ]; then
  echo "Error: $OUT_IMG already exists." >&2
  echo "Pass --force to overwrite it, or specify a different output path." >&2
  exit 1
fi

export COPYFILE_DISABLE=1

DEV=""
MNT=""
TMP="${OUT_IMG}.new.$$"
cleanup() {
  if [ -n "${DEV:-}" ]; then
    sync || true
    hdiutil detach "$DEV" >/dev/null 2>&1 || hdiutil detach -force "$DEV" >/dev/null 2>&1 || true
  fi
  rm -f "$TMP"
}
trap cleanup EXIT INT TERM

rm -f "$TMP"
mkdir -p "$(dirname "$OUT_IMG")"

echo "Creating $OUT_IMG (${SIZE_MB} MiB FAT32, volume=$VOLNAME) ..."
dd if=/dev/zero of="$TMP" bs=1048576 count="$SIZE_MB" status=none
DEV="$(hdiutil attach -nomount -imagekey diskimage-class=CRawDiskImage "$TMP" | awk 'NR==1 {print $1}')"
if ! diskutil eraseDisk FAT32 "$VOLNAME" MBRFormat "$DEV" >/dev/null 2>&1; then
  echo "Error: diskutil eraseDisk FAT32 failed for $DEV" >&2
  exit 1
fi
hdiutil detach "$DEV" >/dev/null
DEV=""

OUT="$(hdiutil attach -imagekey diskimage-class=CRawDiskImage "$TMP")"
DEV="$(echo "$OUT" | awk 'NR==1 {print $1}')"
MNT="$(echo "$OUT" | awk '/\/Volumes\// {sub(/^.*\/Volumes\//, "/Volumes/"); print; exit}')"
if [ -z "$MNT" ] || [ ! -d "$MNT" ]; then
  echo "Error: failed to mount $TMP" >&2
  echo "$OUT" >&2
  exit 1
fi

cat > "$MNT/profile" <<'EOF'
# Nugget Linux user profile (sourced on login in TTY and NugTerm)
# Both /root/profile and /root/.profile are supported.

# Shell prompt (\W = current directory name, \w = full path)
export PS1='mac68k-linux [ \W ]: '

# Examples:
# alias ll='ls -la'
# export PATH="/root/bin:$PATH"
EOF

find "$MNT" -name '._*' -delete 2>/dev/null || true
rm -rf "$MNT/.Spotlight-V100" "$MNT/.fseventsd" "$MNT/.Trashes" 2>/dev/null || true
sync
hdiutil detach "$DEV" >/dev/null
DEV=""
MNT=""

mv "$TMP" "$OUT_IMG"
echo "wrote $OUT_IMG ($(ls -lh "$OUT_IMG" | awk '{print $5}'))"
