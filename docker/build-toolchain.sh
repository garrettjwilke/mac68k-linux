#!/bin/bash
# Runs inside the macplus-build container.
set -e
mkdir -p ~/work/toolchain ~/src && cd ~/work/toolchain
rm -rf .build .config
ct-ng m68k-unknown-uclinux-uclibc
cat >> .config <<'CFG'
CT_ARCH_CPU="68000"
CT_TARGET_VENDOR="macplus"
# CT_ARCH_USE_MMU is not set
# CT_ARCH_BINFMT_ELF is not set
CT_ARCH_BINFMT_FLAT=y
CT_ARCH_FLOAT_SW=y
# CT_ARCH_FLOAT_HW is not set
CT_ARCH_FLOAT="soft"
CT_TARGET_CFLAGS="-msep-data"
CT_LOCAL_TARBALLS_DIR="${HOME}/src"
CT_SAVE_TARBALLS=y
CT_LOG_PROGRESS_BAR=n
CT_PATCH_BUNDLED_LOCAL=y
CT_LOCAL_PATCH_DIR="/scripts/patches"
CFG
ct-ng olddefconfig
grep -E '^CT_(ARCH_FLOAT|ARCH_CPU|ARCH_BINFMT|ARCH_USE_MMU|TARGET_VENDOR|GCC_VERSION|UCLIBC_NG_VERSION|TARGET=)|^# CT_ARCH_USE_MMU' .config
grep -q '^CT_ARCH_BINFMT_FLAT=y' .config || { echo "FLAT not selected"; exit 1; }
grep -q '^CT_ARCH_USE_MMU=y' .config && { echo "MMU still on"; exit 1; }
grep -q '^CT_ARCH_FLOAT_SW=y' .config || { echo "not soft float"; exit 1; }
ct-ng build.$(nproc)
