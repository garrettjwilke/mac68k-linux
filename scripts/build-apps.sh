#!/bin/bash
# Runs inside the macplus-build container.
# Builds one or all SDK apps under /repo/src/apps/*/ for ARCH (68000, 68020, or all).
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

build_one_arch() {
  local app_dir="$1"
  local arch="$2"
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
  local src_paths=()
  for s in $APP_SRCS; do
    src_paths+=("$app_dir/$s")
  done

  ARCH="$arch" FPU="$APP_FPU" STACK="$APP_STACK" CFLAGS="-I$app_dir $APP_CFLAGS" \
    "$REPO/scripts/build-app.sh" "$out" "${src_paths[@]}"
}

build_app_dir() {
  local d="$1"
  local name="$(basename "$d")"
  [ "$name" = "nugdesk" ] && return 0
  [ -f "$d/app.mk" ] || return 0

  if [ "$ARCH_TARGET" = "68000" ] || [ "$ARCH_TARGET" = "all" ]; then
    build_one_arch "$d" "68000"
  fi
  if [ "$ARCH_TARGET" = "68020" ] || [ "$ARCH_TARGET" = "all" ]; then
    build_one_arch "$d" "68020"
  fi
}

python3 "$REPO/scripts/config.py" validate

"$REPO/scripts/build-sdk.sh" "$ARCH_TARGET"

if [ -n "$ONLY_APP" ]; then
  if [ ! -d "$REPO/src/apps/$ONLY_APP" ]; then
    echo "Error: app directory not found: src/apps/$ONLY_APP" >&2
    exit 1
  fi
  build_app_dir "$REPO/src/apps/$ONLY_APP"
else
  while IFS= read -r app_name; do
    [ -n "$app_name" ] || continue
    d="$REPO/src/apps/$app_name"
    [ -d "$d" ] || continue
    build_app_dir "$d"
  done < <(python3 "$REPO/scripts/config.py" list apps --enabled)
fi
