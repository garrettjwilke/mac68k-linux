#!/bin/bash
# Runs inside the macplus-build container.
# Builds one or all enabled SDK apps under /repo/src/apps/*/ for ARCH (68000, 68020, or all).
# Incremental + parallel across CPU cores (set FORCE_APPS=1 to rebuild all, JOBS=N to tune).
#
# Usage:
#   build-apps.sh [ARCH=all|68000|68020] [APP_DIR_NAME]
#
# Each app directory has an app.mk manifest (shell-compatible VAR=value or Make-style
# VAR := value):
#   APP_NAME     := Calculator
#   APP_CATEGORY := Applications   (or Games)
#   APP_SRCS     := calculator.c
#   APP_STACK    := 4096           (optional, default 4096)
#   APP_FPU      := 1              (optional, enables -m68881 on 68020)
#   APP_CFLAGS   := -O2 -DGB_JIT   (optional)
set -euo pipefail

REPO="${REPO:-/repo}"
ARCH_TARGET="${1:-all}"
ONLY_APP="${2:-}"
FORCE_APPS="${FORCE_APPS:-}"
JOBS="${JOBS:-$(nproc)}"

is_newer_in() {
  local ref="$1"; shift
  [ -f "$ref" ] || return 0
  [ -n "$(find "$@" -type f -newer "$ref" -print -quit 2>/dev/null)" ]
}

build_one_arch() {
  local app_dir="$1"
  local arch="$2"
  local force="$3"
  local mk="$app_dir/app.mk"
  [ -f "$mk" ] || return 0

  # Parse simple Make-style assignments from app.mk
  local APP_NAME="" APP_CATEGORY="Applications" APP_SRCS="" APP_STACK="4096" APP_FPU="" APP_CFLAGS=""
  while IFS= read -r line || [ -n "$line" ]; do
    line="${line%%#*}"
    case "$line" in
      *:=*)
        local key="${line%%:=*}"
        local val="${line#*:=}"
        key="$(echo "$key" | xargs)"
        val="$(echo "$val" | sed 's/^[[:space:]]*//;s/[[:space:]]*$//')"
        case "$key" in
          APP_NAME)     APP_NAME="$val" ;;
          APP_CATEGORY) APP_CATEGORY="$val" ;;
          APP_SRCS)     APP_SRCS="$val" ;;
          APP_STACK)    APP_STACK="$val" ;;
          APP_FPU)      APP_FPU="$val" ;;
          APP_CFLAGS)   APP_CFLAGS="$val" ;;
        esac
        ;;
    esac
  done < "$mk"

  [ -n "$APP_NAME" ] && [ -n "$APP_SRCS" ] || return 0

  local out="$REPO/build/apps/$arch/$APP_CATEGORY/$APP_NAME"
  local sdk_tag="$arch"
  if [ "$arch" = "68020" ] && [ -n "$APP_FPU" ]; then
    sdk_tag="68020-fpu"
  fi
  local sdk_lib="$REPO/build/sdk/$sdk_tag/libnug.a"

  if [ -z "$force" ] && [ -f "$out" ] &&
     ! is_newer_in "$out" "$app_dir" "$sdk_lib" "$REPO/src/sdk/include" "$REPO/build/sdk/include"; then
    return 0
  fi

  local src_paths=()
  for s in $APP_SRCS; do
    src_paths+=("$app_dir/$s")
  done

  # Auto-generate app_icons.h from <app>/icons/*.png if present
  local icon_inc=""
  if [ -d "$app_dir/icons" ] && ls "$app_dir/icons/"*.png >/dev/null 2>&1; then
    local app_slug="$(basename "$app_dir")"
    local gen_dir="$REPO/build/sdk/app_icons/$app_slug"
    local gen_hdr="$gen_dir/app_icons.h"
    if [ -n "$force" ] || is_newer_in "$gen_hdr" "$app_dir/icons" "$REPO/src/sdk/tools/nugicons.py"; then
      python3 -I "$REPO/src/sdk/tools/nugicons.py" "$app_dir/icons" "$gen_hdr" NUG_APP_ICONS_H
    fi
    icon_inc="-I$gen_dir"
  fi

  ARCH="$arch" FPU="$APP_FPU" STACK="$APP_STACK" CFLAGS="-I$app_dir $icon_inc $APP_CFLAGS" \
    "$REPO/scripts/build-app.sh" "$out" "${src_paths[@]}"
}

python3 "$REPO/scripts/config.py" validate

"$REPO/scripts/build-sdk.sh" "$ARCH_TARGET"

# Pre-create output directories so parallel jobs never race on mkdir
mkdir -p "$REPO/build/apps/68000/Applications" "$REPO/build/apps/68000/Games" \
         "$REPO/build/apps/68020/Applications" "$REPO/build/apps/68020/Games" \
         "$REPO/build/syms/68000" "$REPO/build/syms/68020"

if [ -n "$ONLY_APP" ]; then
  if [ ! -d "$REPO/src/apps/$ONLY_APP" ]; then
    echo "Error: app directory not found: src/apps/$ONLY_APP" >&2
    exit 1
  fi
  d="$REPO/src/apps/$ONLY_APP"
  if [ "$ARCH_TARGET" = "68000" ] || [ "$ARCH_TARGET" = "all" ]; then
    build_one_arch "$d" "68000" "1"
  fi
  if [ "$ARCH_TARGET" = "68020" ] || [ "$ARCH_TARGET" = "all" ]; then
    build_one_arch "$d" "68020" "1"
  fi
else
  arches=()
  if [ "$ARCH_TARGET" = "68000" ] || [ "$ARCH_TARGET" = "all" ]; then arches+=(68000); fi
  if [ "$ARCH_TARGET" = "68020" ] || [ "$ARCH_TARGET" = "all" ]; then arches+=(68020); fi

  pids=()
  failed=0
  reap_one() {
    if ! wait -n; then
      failed=1
    fi
  }

  running=0
  while IFS= read -r app_name; do
    [ -n "$app_name" ] || continue
    d="$REPO/src/apps/$app_name"
    [ -d "$d" ] && [ -f "$d/app.mk" ] || continue
    for arch in "${arches[@]}"; do
      build_one_arch "$d" "$arch" "$FORCE_APPS" &
      pids+=($!)
      running=$((running + 1))
      if [ "$running" -ge "$JOBS" ]; then
        reap_one
        running=$((running - 1))
      fi
    done
  done < <(python3 "$REPO/scripts/config.py" list apps --enabled)

  for pid in "${pids[@]}"; do
    if ! wait "$pid"; then
      failed=1
    fi
  done

  if [ "$failed" -ne 0 ]; then
    echo "Error: one or more apps failed to build" >&2
    exit 1
  fi
fi
