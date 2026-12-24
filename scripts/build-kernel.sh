#!/bin/bash
# Runs inside the macplus-build container.
# Builds the Linux kernel from /repo/src/mackerel-linux for HDROOT (68000 or 68020).
# Outputs: /repo/build/boot/kernel-<arch>.bin
set -euo pipefail

REPO="${REPO:-/repo}"
ARCH="${1:-68000}"
DEBUG="${DEBUG:-}"
PROF="${PROF:-}"
FLOPPY="${FLOPPY:-}"
CONSOLE="${CONSOLE:-}"
[ -n "$DEBUG" ] && CONSOLE=1
FORCE_KERNEL="${FORCE_KERNEL:-}"
CROSS="${CROSS:-m68k-macplus-uclinux-uclibc-}"

KSRC="$REPO/src/mackerel-linux"
cd "$KSRC"

# Refresh boot logo header only if content changed (avoids forcing early.o + vmlinux relink)
python3 -I "$REPO/boot/mklogo.py" "$REPO/boot/asciilogo.txt" > /tmp/nugget_logo.h.new
if [ ! -f arch/m68k/68000/macplus/nugget_logo.h ] ||
   ! cmp -s /tmp/nugget_logo.h.new arch/m68k/68000/macplus/nugget_logo.h; then
  mv /tmp/nugget_logo.h.new arch/m68k/68000/macplus/nugget_logo.h
else
  rm -f /tmp/nugget_logo.h.new
fi

if [ "$ARCH" = "68020" ]; then
  V="-nethd-radius"
  CONFIGS="macplus_defconfig macplus_net.config macplus_hdroot.config macplus_radius.config"
else
  V="-nethd"
  CONFIGS="macplus_defconfig macplus_net.config macplus_hdroot.config"
fi

O="/home/build/work/kbuild$V"
mkdir -p "$O"

regen=
[ -f "$O/.config" ] || regen=1
for c in $CONFIGS; do
  [ "arch/m68k/configs/$c" -nt "$O/.config" ] && regen=1
done
if [ -n "$regen" ]; then
  make O="$O" ARCH=m68k CROSS_COMPILE="$CROSS" $CONFIGS >/dev/null
fi

if ! grep -q "^CONFIG_KERNELBASE=0x1000$" "$O/.config"; then
  scripts/config --file "$O/.config" --set-val KERNELBASE 0x1000
  make O="$O" ARCH=m68k CROSS_COMPILE="$CROSS" olddefconfig >/dev/null
fi

# Lean default (strip PRINTK + SCC serial to save ~130 KB RAM); DEBUG=1 re-enables both.
# CONSOLE=1 re-enables framebuffer text console (fbcon + font, ~35 KB); default is nugdesk-only.
# FLOPPY=1 re-enables IWM 800K floppy driver (~12-15 KB); default uses lean SCSI hdroot.
want=$([ -n "$DEBUG" ] && echo y || echo n)
want_con=$([ -n "$CONSOLE" ] && echo y || echo n)
want_flp=$([ -n "$FLOPPY" ] && echo y || echo n)
have_p=$(grep -q "^CONFIG_PRINTK=y" "$O/.config" && echo y || echo n)
have_s=$(grep -q "^CONFIG_SERIAL_MACPLUS_SCC=y" "$O/.config" && echo y || echo n)
have_con=$(grep -q "^CONFIG_FRAMEBUFFER_CONSOLE=y" "$O/.config" && echo y || echo n)
have_flp=$(grep -q "^CONFIG_MACPLUS_FLOPPY=y" "$O/.config" && echo y || echo n)

if [ "$want" = y ]; then
  want_cmd="console=ttyS0 console=tty0 root=mtd0 rootfstype=romfs fbcon=margin:1 slub_max_order=0"
elif [ "$want_con" = y ]; then
  want_cmd="console=tty0 root=mtd0 rootfstype=romfs fbcon=margin:1 slub_max_order=0"
else
  want_cmd="root=mtd0 rootfstype=romfs slub_max_order=0"
fi

have_8x16=$(grep -q "^CONFIG_FONT_8x16=y" "$O/.config" && echo y || echo n)
have_fbnotify=$(grep -q "^CONFIG_FB_NOTIFY=y" "$O/.config" && echo y || echo n)
have_busy=$(grep -q "^CONFIG_NET_RX_BUSY_POLL=y" "$O/.config" && echo y || echo n)
have_vthw=$(grep -q "^CONFIG_VT_HW_CONSOLE_BINDING=y" "$O/.config" && echo y || echo n)
want_fbnotify=$want_con

if [ "$have_p" != "$want" ] || [ "$have_s" != "$want" ] || [ "$have_con" != "$want_con" ] || \
   [ "$have_flp" != "$want_flp" ] || \
   [ "$have_8x16" != n ] || [ "$have_fbnotify" != "$want_fbnotify" ] || \
   [ "$have_busy" != n ] || [ "$have_vthw" != n ] || \
   ! grep -q "^CONFIG_FONT_6x11=y" "$O/.config" || \
   ! grep -qF "CONFIG_BOOTPARAM_STRING=\"$want_cmd\"" "$O/.config"; then
  flag=$([ "$want" = y ] && echo --enable || echo --disable)
  cflag=$([ "$want_con" = y ] && echo --enable || echo --disable)
  fflag=$([ "$want_flp" = y ] && echo --enable || echo --disable)
  scripts/config --file "$O/.config" $flag PRINTK $flag MACPLUS_BOOTLOG \
    $flag SERIAL_CORE $flag SERIAL_CORE_CONSOLE \
    $flag SERIAL_MACPLUS_SCC $flag SERIAL_MACPLUS_SCC_CONSOLE \
    $cflag FRAMEBUFFER_CONSOLE $cflag FRAMEBUFFER_CONSOLE_DEFERRED_TAKEOVER \
    $cflag FRAMEBUFFER_CONSOLE_LEGACY_ACCELERATION \
    $cflag VT_CONSOLE $cflag FB_NOTIFY \
    --enable FONT_SUPPORT --enable FONTS --enable FONT_6x11 \
    --disable FONT_8x8 --disable FONT_8x16 \
    --disable NET_RX_BUSY_POLL --disable VT_HW_CONSOLE_BINDING \
    --disable IO_URING_BPF \
    $fflag MACPLUS_FLOPPY
  if [ "$want" = y ]; then
    scripts/config --file "$O/.config" --set-val LOG_BUF_SHIFT 12
  fi
  scripts/config --file "$O/.config" --set-str BOOTPARAM_STRING "$want_cmd"
  make O="$O" ARCH=m68k CROSS_COMPILE="$CROSS" olddefconfig >/dev/null
fi

want_prof=$([ -n "$PROF" ] && echo y || echo n)
if ! grep -q "^CONFIG_MACPLUS_PROF=$want_prof" "$O/.config" && { [ "$want_prof" = y ] || grep -q "^CONFIG_MACPLUS_PROF=y" "$O/.config"; }; then
  scripts/config --file "$O/.config" $([ "$want_prof" = y ] && echo --enable || echo --disable) MACPLUS_PROF
  make O="$O" ARCH=m68k CROSS_COMPILE="$CROSS" olddefconfig >/dev/null
fi

KOUT="$REPO/build/boot/kernel-$ARCH.bin"
if [ -z "$FORCE_KERNEL" ] && [ -z "$regen" ] && [ -f "$KOUT" ] && [ -f "$O/vmlinux" ] &&
   [ ! "$O/.config" -nt "$KOUT" ] &&
   [ -z "$(find "$KSRC" -path "$KSRC/.git" -prune -o -type f -newer "$KOUT" -print -quit 2>/dev/null)" ]; then
  printf 'kernel [%s]: up to date (%d bytes)\n' "$ARCH" "$(stat -c %s "$KOUT")"
  exit 0
fi

make O="$O" ARCH=m68k CROSS_COMPILE="$CROSS" -j"$(nproc)" vmlinux

mkdir -p "$REPO/build/boot"
bss=0x$(${CROSS}nm "$O/vmlinux" | awk '/ __bss_start$/{print $1}')
${CROSS}objcopy -O binary --pad-to="$bss" "$O/vmlinux" "$KOUT"
printf 'kernel [%s]: %d bytes\n' "$ARCH" "$(stat -c %s "$KOUT")"
