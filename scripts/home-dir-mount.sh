#!/bin/bash
# Attach a FAT32 home directory disk image (HD10_home_directory.hda) on macOS,
# wait until you press Enter (or Ctrl-C), then clean macOS ._* files and safely eject it.
#
# Usage:
#   ./scripts/home-dir-mount.sh [PATH_TO_IMG]
#
# Defaults to build/images/HD10_home_directory.hda, or ../HD10_home_directory.hda
# if present (override with HOME_IMG env var or first argument).
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
IMG="${1:-${HOME_IMG:-}}"

if [ -z "$IMG" ]; then
  if [ -f "$REPO/build/images/HD10_home_directory.hda" ]; then
    IMG="$REPO/build/images/HD10_home_directory.hda"
  elif [ -f "$REPO/../HD10_home_directory.hda" ]; then
    IMG="$REPO/../HD10_home_directory.hda"
  else
    echo "Error: no home directory image found." >&2
    echo "Pass a path: $0 /path/to/HD10_home_directory.hda" >&2
    echo "Or create a new one: ./scripts/mkhome-hda.sh" >&2
    exit 1
  fi
fi

if [ ! -f "$IMG" ]; then
  echo "Error: disk image not found: $IMG" >&2
  exit 1
fi

export COPYFILE_DISABLE=1

DEV=""
MNT=""
cleanup() {
  if [ -n "${MNT:-}" ] && [ -d "$MNT" ]; then
    find "$MNT" -name '._*' -delete 2>/dev/null || true
    rm -rf "$MNT/.Spotlight-V100" "$MNT/.fseventsd" "$MNT/.Trashes" 2>/dev/null || true
  fi
  if [ -n "${DEV:-}" ]; then
    echo ""
    echo "Syncing and ejecting $DEV ..."
    sync || true
    if ! hdiutil detach "$DEV" >/dev/null 2>&1; then
      echo "Volume busy; forcing detach of $DEV ..." >&2
      hdiutil detach -force "$DEV" >/dev/null 2>&1 || true
    fi
    DEV=""
    echo "Safely ejected $IMG."
  fi
}
trap cleanup EXIT INT TERM

echo "Attaching $IMG ..."
OUT="$(hdiutil attach -imagekey diskimage-class=CRawDiskImage "$IMG")"
DEV="$(echo "$OUT" | awk 'NR==1 {print $1}')"
MNT="$(echo "$OUT" | awk '/\/Volumes\// {sub(/^.*\/Volumes\//, "/Volumes/"); print; exit}')"

if [ -z "$MNT" ] || [ ! -d "$MNT" ]; then
  echo "Error: failed to mount $IMG" >&2
  echo "$OUT" >&2
  exit 1
fi

echo "Mounted at: $MNT ($DEV)"
echo "Edit files under $MNT (e.g. $MNT/profile)."
printf "Press Enter when finished to safely eject... "
read -r _ || true
