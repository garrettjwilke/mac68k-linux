#!/bin/bash
# Runs in the macplus-build container. Rebuilds the toolchain's uClibc-ng
# without thread support and with small stdio buffers, into a separate
# sysroot (~/work/sysroot-bb) that BusyBox links against. Thread support
# costs every process ~24 KB of RAM (pthread tables) that BusyBox never uses.
set -e
VER=1.0.54
CROSS=m68k-macplus-uclinux-uclibc-
SYS=$(${CROSS}gcc -print-sysroot)
W=/home/build/work
NEW=$W/sysroot-bb${RADIUS:+-radius}
mkdir -p ~/src
[ -f ~/src/uClibc-ng-$VER.tar.xz ] || wget -q -O ~/src/uClibc-ng-$VER.tar.xz https://downloads.uclibc-ng.org/releases/$VER/uClibc-ng-$VER.tar.xz
rm -rf $W/uclibc${RADIUS:+-radius} && mkdir -p $W/uclibc${RADIUS:+-radius} && cd $W/uclibc${RADIUS:+-radius}
tar xf ~/src/uClibc-ng-$VER.tar.xz && cd uClibc-ng-$VER

# Recreate the toolchain's .config from its installed uClibc_config.h.
sed -n -e 's/^#define __\([A-Za-z0-9_]*\)__ 1$/\1=y/p' \
       -e 's/^#define __\([A-Za-z0-9_]*\)__ \(.*\)$/\1=\2/p' \
       -e 's/^#undef __\([A-Za-z0-9_]*\)__$/# \1 is not set/p' \
       $SYS/usr/include/bits/uClibc_config.h > .config
cat >> .config <<CFG
# UCLIBC_HAS_THREADS is not set
# UCLIBC_HAS_LINUXTHREADS is not set
HAS_NO_THREADS=y
# UCLIBC_HAS_STDIO_BUFSIZ_4096 is not set
UCLIBC_HAS_STDIO_BUFSIZ_512=y
KERNEL_HEADERS="$SYS/usr/include"
CROSS_COMPILER_PREFIX="$CROSS"
RUNTIME_PREFIX="/"
DEVEL_PREFIX="/usr/"
CFG
if [ -n "$RADIUS" ]; then
  echo 'UCLIBC_EXTRA_CFLAGS="-m68020 -msoft-float -O2"' >> .config
fi
yes "" | make oldconfig >/dev/null
grep -E "^(HAS_NO_THREADS|UCLIBC_HAS_THREADS|UCLIBC_HAS_STDIO_BUFSIZ_[0-9]+|UCLIBC_FORMAT_FLAT_SEP_DATA|UCLIBC_EXTRA_CFLAGS)=" .config
make -j$(nproc) >build.log 2>&1 || { tail -30 build.log; exit 1; }
rm -rf $NEW && cp -a $SYS $NEW && chmod -R u+w $NEW
make PREFIX=$NEW install >/dev/null
rm -f $NEW/usr/lib/libpthread.a $NEW/usr/lib/libthread_db.a   # stale threaded copies
echo "uClibc-ng $VER without threads${RADIUS:+ (68020)} installed in $NEW"
