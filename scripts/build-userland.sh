#!/bin/bash
# Runs inside the macplus-build container.
# Builds BusyBox, base system utilities, nugdesk, and stages ROMfs into:
#   /repo/build/boot/romfs-<arch>.bin
set -euo pipefail

REPO="${REPO:-/repo}"
ARCH="${1:-68000}"
DEBUG="${DEBUG:-}"
CONSOLE="${CONSOLE:-}"
[ -n "$DEBUG" ] && CONSOLE=1
NUGDESK_CFLAGS="${NUGDESK_CFLAGS:-}"
BB_VER=1.36.1
CROSS="${CROSS:-m68k-macplus-uclinux-uclibc-}"
FLTHDR=$(ls /home/build/x-tools/*/bin/*flthdr | head -1)

U="$REPO/src/userland"
W=/home/build/work

if [ "$ARCH" = "68020" ]; then
  RADIUS=1
  SFX="-net-radius"
  SYSROOT="$W/sysroot-bb-radius"
  CPU_CFLAGS="-m68020 -msoft-float"
  OPT_CFLAGS="-O2"
  FRAGS="$U/busybox-nommu-base.config $U/macplus.frag $U/macplus-net.frag $U/macplus-radius.frag"
else
  RADIUS=
  SFX="-net"
  SYSROOT="$W/sysroot-bb"
  CPU_CFLAGS="-m68000"
  OPT_CFLAGS="-Os"
  FRAGS="$U/busybox-nommu-base.config $U/macplus.frag $U/macplus-net.frag"
fi

[ -d "$SYSROOT" ] || RADIUS="$RADIUS" "$REPO/docker/build-uclibc.sh" | tail -1

# Ensure shared SDK headers (fonts, wmicons, aboutlogo) are generated
"$REPO/scripts/build-sdk.sh" "$ARCH"

ROMFS="$REPO/build/boot/romfs-$ARCH.bin"
STAMP="$REPO/build/boot/.romfs-$ARCH.flags"
WANT_FLAGS="DEBUG=$DEBUG CONSOLE=$CONSOLE NUGDESK_CFLAGS=$NUGDESK_CFLAGS"
if [ -z "${FORCE_USERLAND:-}" ] && [ -f "$ROMFS" ] && [ -f "$STAMP" ] &&
   [ "$(cat "$STAMP")" = "$WANT_FLAGS" ] &&
   [ ! "$REPO/scripts/build-userland.sh" -nt "$ROMFS" ] &&
   [ ! "$REPO/boot/asciilogo.txt" -nt "$ROMFS" ] &&
   [ -z "$(find "$U" "$REPO/src/apps/nugdesk" "$REPO/src/apps/nugxfer" "$REPO/src/sdk" "$REPO/build/sdk/include" \
                "$REPO/build/wallpapers" -type f -newer "$ROMFS" -print -quit 2>/dev/null)" ]; then
  printf 'rootfs [%s]: up to date (romfs %d bytes)\n' "$ARCH" "$(stat -c %s "$ROMFS")"
  exit 0
fi

# 1. BusyBox (cached per arch if already built and config unchanged)
mkdir -p ~/src
[ -f ~/src/busybox-$BB_VER.tar.bz2 ] || wget -q -O ~/src/busybox-$BB_VER.tar.bz2 https://busybox.net/downloads/busybox-$BB_VER.tar.bz2
BB_DIR="$W/busybox$SFX/busybox-$BB_VER"
BB_REBUILD=
if [ ! -f "$BB_DIR/busybox_unstripped" ]; then
  BB_REBUILD=1
else
  for f in $FRAGS "$U/busybox-ls.patch" "$U/busybox-mount-nonfs.patch"; do
    [ "$f" -nt "$BB_DIR/busybox_unstripped" ] && BB_REBUILD=1
  done
fi
if [ -n "$BB_REBUILD" ]; then
  rm -rf "$W/busybox$SFX" && mkdir -p "$W/busybox$SFX" && cd "$W/busybox$SFX"
  tar xf ~/src/busybox-$BB_VER.tar.bz2 && cd "busybox-$BB_VER"
  patch -s -p1 < "$U/busybox-ls.patch"
  patch -s -p1 < "$U/busybox-mount-nonfs.patch"
  "$REPO/src/mackerel-linux/scripts/kconfig/merge_config.sh" -m -Q -O . $FRAGS >/dev/null
  if [ -n "$RADIUS" ]; then
    sed -i 's/^CONFIG_EXTRA_CFLAGS=.*/CONFIG_EXTRA_CFLAGS="-msep-data -fno-common -m68020 -msoft-float"/' .config
    sed -i 's/^CONFIG_EXTRA_LDFLAGS="\(.*\)"/CONFIG_EXTRA_LDFLAGS="\1 -Wl,-u,__mulsi3,-u,__divsi3,-u,__udivsi3,-u,__modsi3,-u,__umodsi3"/' .config
  fi
  (yes "" || true) | make ARCH=m68k CROSS_COMPILE="$CROSS" oldconfig >/dev/null
  make ARCH=m68k CROSS_COMPILE="$CROSS" -j"$(nproc)" busybox_unstripped busybox.links 2>&1 | grep -E "error|Error" || true
  file busybox_unstripped | grep -q BFLT || { file busybox_unstripped; echo "not bFLT"; exit 1; }
  $FLTHDR -s 10240 busybox_unstripped >/dev/null
fi
cd "$BB_DIR"
per=$($FLTHDR busybox_unstripped | awk '/Data Start/{ds=strtonum($3)} /BSS End/{be=strtonum($3)} /Stack Size/{st=strtonum($3)} END{print be-ds+st}')
echo "busybox [$ARCH] per-process RAM: $per bytes"

# 2. Rootfs skeleton + static /dev nodes
R="$W/rootfs-mac68k-$ARCH"
rm -rf "$R" && mkdir -p "$R"/{bin,sbin,etc,proc,dev,dev/input,root,tmp,mnt,apps}
for d in \
  null,c,1,3 zero,c,1,5 urandom,c,1,9 \
  tty,c,5,0 console,c,5,1 \
  tty0,c,4,0 tty1,c,4,1 tty2,c,4,2 \
  ttyS0,c,4,64 ttyS1,c,4,65 \
  ptyp0,c,2,0 ptyp1,c,2,1 ptyp2,c,2,2 ptyp3,c,2,3 \
  ttyp0,c,3,0 ttyp1,c,3,1 ttyp2,c,3,2 ttyp3,c,3,3 \
  fb0,c,29,0 \
  hd0,c,10,246 fd0,c,10,247 fd1,c,10,248 sound,c,10,249 kcursor,c,10,250; do
  : > "$R/dev/@$d"
done
: > "$R/dev/input/@mice,c,13,63"
: > "$R/dev/input/@event0,c,13,64"

cp busybox_unstripped "$R/bin/busybox"
while read -r p; do
  case "$p" in ""|/bin/busybox) continue;; esac
  mkdir -p "$R${p%/*}"; ln -sf /bin/busybox "$R$p"
done < busybox.links

# 3. Core system utilities
COMMON_CC="--sysroot=$SYSROOT -Os $CPU_CFLAGS -msep-data -fno-common -ffunction-sections -fdata-sections -Wl,--gc-sections -Wl,-elf2flt -Wl,-move-rodata -Wl,-u,__mulsi3,-u,__divsi3,-u,__udivsi3,-u,__modsi3,-u,__umodsi3"

rm -f "$R/sbin/init" "$R/linuxrc"
INIT_DEFS="-DNET_MOUNTS -DHD_MOUNTS"
[ -z "$CONSOLE" ] && INIT_DEFS="$INIT_DEFS -DNUGDESK_ONLY"
${CROSS}gcc $COMMON_CC $INIT_DEFS -o "$R/sbin/init" "$U/nuginit.c"
rm -f "$R/sbin/init.gdb" && $FLTHDR -s 2048 "$R/sbin/init" >/dev/null

${CROSS}gcc $COMMON_CC -o "$R/bin/fetch" "$U/fetch.c"
rm -f "$R/bin/fetch.gdb" && $FLTHDR -s 4096 "$R/bin/fetch" >/dev/null

${CROSS}gcc $COMMON_CC -o "$R/bin/sntp" "$U/sntp.c"
rm -f "$R/bin/sntp.gdb" && $FLTHDR -s 4096 "$R/bin/sntp" >/dev/null

${CROSS}gcc $COMMON_CC -I"$REPO/src/apps/nugxfer" -o "$R/bin/nugxfer" \
  "$U/nugxfer_cli.c" "$REPO/src/apps/nugxfer/xfer_proto.c"
rm -f "$R/bin/nugxfer.gdb" && $FLTHDR -s 4096 "$R/bin/nugxfer" >/dev/null

if [ -n "$RADIUS" ]; then
  ${CROSS}gcc --sysroot="$SYSROOT" -O2 -m68020 -m68881 -msep-data -fno-common \
    -ffunction-sections -fdata-sections -Wl,--gc-sections -Wl,-elf2flt -Wl,-move-rodata \
    -o "$R/bin/fputest" "$U/fputest.c"
  rm -f "$R/bin/fputest.gdb" && $FLTHDR -s 4096 "$R/bin/fputest" >/dev/null
fi

if [ -n "$DEBUG" ]; then
  ${CROSS}gcc $COMMON_CC -o "$R/bin/askfirst" "$U/askfirst.c"
  rm -f "$R/bin/askfirst.gdb" && $FLTHDR -s 1024 "$R/bin/askfirst" >/dev/null
fi

${CROSS}gcc -Os $CPU_CFLAGS -fno-pic -mno-sep-data -ffreestanding -fno-builtin -nostdlib \
  -Wl,-elf2flt -o "$R/bin/evtest" "$U/evtest.c" -lgcc
rm -f "$R/bin/evtest.gdb" && $FLTHDR -s 2048 "$R/bin/evtest" >/dev/null

# 4. Network scripts & web files
install -m 755 "$U/net-up" "$R/bin/net-up"
${CROSS}gcc $COMMON_CC -o "$R/bin/eth-up" "$U/eth-up.c"
rm -f "$R/bin/eth-up.gdb" && $FLTHDR -s 2048 "$R/bin/eth-up" >/dev/null
ln -sf /tmp/resolv.conf "$R/etc/resolv.conf"
printf '127.0.0.1\tlocalhost\n10.0.2.15\tmacplus\n' > "$R/etc/hosts"
mkdir -p "$R/www/cgi-bin"
install -m 644 "$U/www/index.html" "$R/www/index.html"
install -m 755 "$U/www/fetch.cgi" "$R/www/cgi-bin/fetch"

# 5. /etc/rc and /etc/profile
echo desktop > "$R/etc/disk2"
cat > "$R/etc/rc" <<'RC'
[ -f /root/.config/nugdesk/autoboot ] && exit 0
RC
if [ -n "$RADIUS" ]; then
  cat >> "$R/etc/rc" <<'RC'
printf '\033[H\033[2J'
sed -n 1,3p /proc/meminfo
RC
else
  { printf '\033[H\033[2J'; awk '{ sub(/[ \t]+$/, ""); print }' "$REPO/boot/asciilogo.txt"; echo; } > "$R/etc/banner"
  cat >> "$R/etc/rc" <<'RC'
cat /etc/banner
sed -n 1,3p /proc/meminfo
RC
fi
cat >> "$R/etc/rc" <<'RC'
echo 'Nugget Linux 68K. Command = Ctrl, Option = Alt, Command-` = Esc.'
echo 'nugdesk: the desktop (Option-N a terminal, Option-Q quits).'
[ -e /tmp/.home ] && echo 'FAT SCSI disk mounted on /root.'
[ -e /tmp/.apps ] && echo 'Apps SCSI disk mounted on /apps.'
RC

cat > "$R/etc/profile" <<'PRO'
export HOME=/root
[ -z "$PATH" ] && export PATH=/bin:/sbin:/usr/bin
export PS1='mac68k-linux [ \W ]: '
export HISTFILE=/root/.hush_history
if [ -z "$NUGCC_DIR" ] && [ -d /apps/.nugcc/bin ]; then
	export NUGCC_DIR=/apps/.nugcc
	export PATH="$NUGCC_DIR/bin:$PATH"
fi
[ "$PWD" = "/" ] && cd "$HOME"
[ -r /root/profile ] && . /root/profile
[ -r /root/.profile ] && . /root/.profile
[ -r /root/.nugterm_profile ] && . /root/.nugterm_profile
if [ ! -e /tmp/.autoboot ] && [ -x /bin/nugdesk ] &&
   [ -f /root/.config/nugdesk/autoboot ] &&
   [ /proc/self/fd/0 -ef /dev/tty1 ]; then
	: > /tmp/.autoboot
	exec /bin/nugdesk
fi
PRO

# 6. NugDesk (from src/apps/nugdesk/)
NUGDESK_MODE_DEFS=""
[ -z "$CONSOLE" ] && NUGDESK_MODE_DEFS="-DNUGDESK_ONLY"
${CROSS}gcc --sysroot="$SYSROOT" -DMACPLUS -DNO_HFS $NUGDESK_MODE_DEFS $NUGDESK_CFLAGS \
  -I"$REPO/src/sdk/include" -I"$REPO/build/sdk/include" -I"$REPO/src/sdk/lib" \
  -I"$REPO/src/mackerel-linux/arch/m68k/include" \
  -Os $CPU_CFLAGS -msep-data -fno-common \
  -ffunction-sections -fdata-sections -Wl,--gc-sections -Wl,-elf2flt -Wl,-move-rodata \
  -Wl,-u,__mulsi3,-u,__divsi3,-u,__udivsi3,-u,__modsi3,-u,__umodsi3 \
  -o "$R/bin/nugdesk" \
  "$REPO/src/apps/nugdesk/nugdesk.c" \
  "$REPO/src/sdk/lib/str68000.S" \
  "$REPO/src/sdk/lib/draw68000.S"

mkdir -p "$REPO/build/syms/$ARCH"
mv -f "$R/bin/nugdesk.gdb" "$REPO/build/syms/$ARCH/nugdesk.gdb"
$FLTHDR -s 7552 "$R/bin/nugdesk" >/dev/null
nd_per=$($FLTHDR "$R/bin/nugdesk" | awk '/Data Start/{ds=strtonum($3)} /BSS End/{be=strtonum($3)} /Stack Size/{st=strtonum($3)} END{print be-ds+st}')
echo "nugdesk [$ARCH] per-process RAM: $nd_per bytes"
[ "$nd_per" -le 31744 ] || echo "WARNING: nugdesk needs a 64 KB block ($nd_per bytes)" >&2

ln -sf nugdesk "$R/bin/desktop"

# 7. Wallpapers in /wallpapers (if pre-built)
if [ -d "$REPO/build/wallpapers" ]; then
  mkdir -p "$R/wallpapers"
  cp -f "$REPO/build/wallpapers/"* "$R/wallpapers/" 2>/dev/null || true
fi

# 8. Pack ROMfs
mkdir -p "$REPO/build/boot"
genromfs -f "$ROMFS" -d "$R" -V macplus
printf '%s\n' "$WANT_FLAGS" > "$STAMP"
printf 'rootfs [%s]: %d KB, romfs %d bytes\n' "$ARCH" "$(du -sk "$R" | cut -f1)" "$(stat -c %s "$ROMFS")"
