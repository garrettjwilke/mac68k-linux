#!/bin/bash
# Host-side builder for tools under src/tools/*/ (driven by build.config.json).
#
# Usage:
#   ./scripts/build-tools.sh [ARCH=all|68000|68020] [TOOL_NAME]
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
ARCH_TARGET="${1:-all}"
ONLY_TOOL="${2:-}"
REBUILD_TOOLS="${REBUILD_TOOLS:-}"

python3 "$REPO/scripts/config.py" validate

is_newer_in() {
  local ref="$1"; shift
  [ -f "$ref" ] || return 0
  [ -n "$(find "$@" -type f -newer "$ref" -print -quit 2>/dev/null)" ]
}

build_nugcc() {
  local force="${1:-}"
  local nugcc_dir="$REPO/src/tools/nugcc"
  if [ ! -d "$nugcc_dir/third_party/vbcc/vbcc" ]; then
    echo "Error: src/tools/nugcc submodule is not fully initialized." >&2
    echo "Run: git submodule update --init --recursive src/tools/nugcc" >&2
    exit 1
  fi

  local arches=()
  case "$ARCH_TARGET" in
    68000) arches=(68000) ;;
    68020) arches=(68020) ;;
    all)   arches=(68000 68020) ;;
    *)
      echo "Error: unknown ARCH '$ARCH_TARGET' (expected all, 68000, or 68020)" >&2
      exit 1
      ;;
  esac

  local need_arches=()
  for arch in "${arches[@]}"; do
    local bin="$REPO/build/tools/nugcc/$arch/bin/nugcc"
    if [ -n "$force" ] || [ -n "$REBUILD_TOOLS" ] || [ ! -f "$bin" ] ||
       is_newer_in "$bin" "$nugcc_dir/src" "$nugcc_dir/scripts" "$REPO/src/sdk/lib" "$REPO/src/sdk/include"; then
      need_arches+=("$arch")
    else
      echo "=== Tool nugcc ($arch): up to date (run 'make tool TOOL=nugcc' to force rebuild) ==="
    fi
  done

  if [ "${#need_arches[@]}" -eq 0 ]; then
    return 0
  fi

  # Stage a temporary SDK shim matching nugcc/scripts/build.sh's expected
  # userland/nugapp layout using mac68k-linux/src/sdk + generated SDK headers.
  local shim="$REPO/build/tools/.nugcc-sdk-shim"
  rm -rf "$shim"
  mkdir -p "$shim/userland/nugapp/asm"
  cp -f "$REPO/src/sdk/lib/nugapp.c" "$REPO/src/sdk/lib/nugfield.c" "$shim/userland/nugapp/"
  cp -f "$REPO/src/sdk/include/"*.h "$shim/userland/nugapp/"
  if [ -d "$REPO/build/sdk/include" ]; then
    cp -f "$REPO/build/sdk/include/"*.h "$shim/userland/nugapp/"
  fi
  if [ -f "$REPO/src/mackerel-linux/arch/m68k/include/asm/macplus_cursor.h" ]; then
    cp -f "$REPO/src/mackerel-linux/arch/m68k/include/asm/macplus_cursor.h" "$shim/userland/nugapp/asm/"
  fi
  cp -f "$REPO/src/sdk/lib/str68000.S" "$shim/userland/"
  trap 'rm -rf "$REPO/build/tools/.nugcc-sdk-shim"' EXIT

  for arch in "${need_arches[@]}"; do
    echo "=== Building tool: nugcc ($arch) ==="
    CPU="$arch" "$nugcc_dir/scripts/build.sh" --nugget-linux "$shim"
    local dst="$REPO/build/tools/nugcc/$arch"
    rm -rf "$dst"
    mkdir -p "$(dirname "$dst")"
    cp -a "$nugcc_dir/dist/nugcc" "$dst"
  done
}

build_tool() {
  local name="$1"
  local force="${2:-}"
  case "$name" in
    nugcc)
      build_nugcc "$force"
      ;;
    *)
      if [ -x "$REPO/src/tools/$name/scripts/build.sh" ]; then
        ARCH="$ARCH_TARGET" MAC68K_DIR="$REPO" "$REPO/src/tools/$name/scripts/build.sh"
      elif [ -f "$REPO/src/tools/$name/Makefile" ]; then
        make -C "$REPO/src/tools/$name" MAC68K_DIR="$REPO" ARCH="$ARCH_TARGET"
      else
        echo "Error: don't know how to build tool 'src/tools/$name'" >&2
        exit 1
      fi
      ;;
  esac
}

if [ -n "$ONLY_TOOL" ]; then
  if [ ! -d "$REPO/src/tools/$ONLY_TOOL" ]; then
    echo "Error: tool directory not found: src/tools/$ONLY_TOOL" >&2
    exit 1
  fi
  build_tool "$ONLY_TOOL" "1"
else
  while IFS= read -r tool_name; do
    [ -n "$tool_name" ] || continue
    build_tool "$tool_name" ""
  done < <(python3 "$REPO/scripts/config.py" list tools --enabled)
fi
