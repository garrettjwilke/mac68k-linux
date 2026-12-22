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
  DEFAULT_OUT="$REPO/disk_images/HD20_apps.hda"
else
  DEFAULT_OUT="$REPO/disk_images/HD20_apps_${APP_ARCH}.hda"
fi
OUT_IMG="${2:-$DEFAULT_OUT}"
SIZE_MB="${3:-${APPS_SIZE_MB:-64}}"
VOLNAME="NUGAPPS"
BUILTINS="${NUGDESK_BUILTINS:-}"

APPS_68K="$REPO/build/apps/68000"
APPS_020="$REPO/build/apps/68020"
NUGCC_68K="$REPO/build/tools/nugcc/68000"
NUGCC_020="$REPO/build/tools/nugcc/68020"

python3 "$REPO/scripts/config.py" validate
ENABLED_APPS="$(python3 "$REPO/scripts/config.py" enabled-app-outputs)"
is_app_enabled() {
  printf '%s\n' "$ENABLED_APPS" | grep -Fxq "$1"
}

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
      is_app_enabled "$sub/$name" || continue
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
    for f in "$SRC_DIR/Applications"/*; do
      [ -f "$f" ] || continue
      local_name="$(basename "$f")"
      is_app_enabled "Applications/$local_name" || continue
      cp -f "$f" "$MNT/$local_name"
    done
  fi
  if [ -d "$SRC_DIR/Games" ]; then
    mkdir -p "$MNT/Games"
    for f in "$SRC_DIR/Games"/*; do
      [ -f "$f" ] || continue
      local_name="$(basename "$f")"
      is_app_enabled "Games/$local_name" || continue
      cp -f "$f" "$MNT/Games/$local_name"
    done
  fi
fi

# Pack nugcc toolchain into hidden /.nugcc/ when enabled in build.config.json
if python3 "$REPO/scripts/config.py" is-enabled tools nugcc; then
  pack_nugcc() {
    local dst="$MNT/.nugcc"
    if [ "$APP_ARCH" = "unified" ]; then
      local base=""
      [ -d "$NUGCC_020/bin" ] && base="$NUGCC_020"
      [ -z "$base" ] && [ -d "$NUGCC_68K/bin" ] && base="$NUGCC_68K"
      if [ -z "$base" ]; then
        echo "Warning: tools.nugcc is enabled but build/tools/nugcc/{68000,68020} not found; skipping .nugcc/" >&2
        return 0
      fi
      echo "Packing nugcc into /.nugcc/ (unified) ..."
      mkdir -p "$dst/bin"
      for sub in include include-full lib; do
        [ -d "$base/$sub" ] && cp -R -X "$base/$sub" "$dst/$sub"
      done
      for tool in vbccm68k vasmm68k_mot vlink mkbflt nugcc; do
        local t68k="$NUGCC_68K/bin/$tool"
        local t020="$NUGCC_020/bin/$tool"
        [ -f "$t68k" ] || t68k=""
        [ -f "$t020" ] || t020=""
        [ -n "$t68k" ] || [ -n "$t020" ] || continue
        python3 "$SCRIPT_DIR/mkfat.py" "$dst/bin/$tool" "$t68k" "$t020"
      done
      [ -f "$dst/bin/nugcc" ] && cp -X "$dst/bin/nugcc" "$dst/bin/cc"
    else
      local src="$REPO/build/tools/nugcc/$APP_ARCH"
      if [ ! -d "$src/bin" ]; then
        echo "Warning: tools.nugcc is enabled but $src not found; skipping .nugcc/" >&2
        return 0
      fi
      echo "Packing nugcc into /.nugcc/ ($APP_ARCH) ..."
      cp -R -X "$src" "$dst"
      # FAT32 does not support POSIX symlinks; copy cc as a regular file
      rm -f "$dst/bin/cc"
      [ -f "$dst/bin/nugcc" ] && cp -X "$dst/bin/nugcc" "$dst/bin/cc"
    fi
  }
  pack_nugcc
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

# Pre-computed CRC32 manifest for instant differential Network Update diffs
python3 - "$MNT" <<'PY'
import os, sys, zlib

root = sys.argv[1]
entries = []
for dirpath, dirnames, filenames in os.walk(root):
    dirnames[:] = sorted(d for d in dirnames if d not in (".Trashes", ".Spotlight-V100", ".fseventsd"))
    for fn in sorted(filenames):
        if fn in (".apps.idx", ".nugupdate.manifest") or fn.startswith("._") or fn == ".DS_Store":
            continue
        full = os.path.join(dirpath, fn)
        if not os.path.isfile(full):
            continue
        rel = os.path.relpath(full, root).replace(os.sep, "/")
        crc = 0
        sz = 0
        with open(full, "rb") as fp:
            while True:
                buf = fp.read(65536)
                if not buf:
                    break
                crc = zlib.crc32(buf, crc)
                sz += len(buf)
        entries.append((f"{crc & 0xffffffff:08x}", sz, rel))

with open(os.path.join(root, ".nugupdate.manifest"), "w", encoding="utf-8", newline="\n") as out:
    for crc_hex, sz, rel in entries:
        out.write(f"{crc_hex} {sz} {rel}\n")
PY

sync
hdiutil detach "$DEV" >/dev/null
DEV=""
MNT=""

mv "$TMP" "$OUT_IMG"
echo "wrote $OUT_IMG ($(ls -lh "$OUT_IMG" | awk '{print $5}'))"
