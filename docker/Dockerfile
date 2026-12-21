FROM debian:trixie
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    build-essential git wget ca-certificates flex bison texinfo help2man gawk libtool-bin \
    libncurses-dev unzip rsync bc cpio python3 file xz-utils bzip2 autoconf automake \
    libelf-dev libssl-dev pkgconf genromfs u-boot-tools zlib1g-dev less vim-tiny && rm -rf /var/lib/apt/lists/*
RUN useradd -m -s /bin/bash build
USER build
WORKDIR /home/build
RUN git clone https://github.com/crosstool-ng/crosstool-ng.git ct-ng-src && cd ct-ng-src && \
    git checkout $(git describe --tags --abbrev=0) && ./bootstrap && \
    ./configure --prefix=/home/build/ct-ng && make -j$(nproc) && make install
# m68k in ct-ng 1.29 forces ARCH_USE_MMU, which hides the FLAT format. Let it be turned off.
RUN sed -i '/^config ARCH_M68K$/,/^config /s/    select ARCH_USE_MMU/    select ARCH_SUPPORTS_BOTH_MMU\n    select ARCH_DEFAULT_HAS_MMU\n    select ARCH_SUPPORTS_WITH_FLOAT/' \
    /home/build/ct-ng/share/crosstool-ng/config/gen/arch.in && \
    grep -A8 '^config ARCH_M68K$' /home/build/ct-ng/share/crosstool-ng/config/gen/arch.in
ENV PATH=/home/build/ct-ng/bin:/home/build/x-tools/m68k-macplus-uclinux-uclibc/bin:$PATH
USER root
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends gcc-m68k-linux-gnu binutils-m68k-linux-gnu && rm -rf /var/lib/apt/lists/*
USER build
# GCC's m68k port rejects --with-float; --with-cpu=68000 already means soft float.
RUN sed -i 's|            CT_ARCH_WITH_FLOAT="--with-float=soft"|            [ "${CT_ARCH}" = m68k ] \|\| CT_ARCH_WITH_FLOAT="--with-float=soft"|' \
    /home/build/ct-ng/share/crosstool-ng/scripts/functions && \
    grep -n 'with-float=soft' /home/build/ct-ng/share/crosstool-ng/scripts/functions
# Build uClibc as FLAT_SEP_DATA (-msep-data, data via a5) so programs can run in place
# from the ROMfs; DOPIC off, sep-data replaces it.
RUN sed -i 's|            y,,) CT_KconfigEnableOption "UCLIBC_FORMAT_FLAT" "${dst}";;|            y,,) CT_KconfigEnableOption "UCLIBC_FORMAT_FLAT_SEP_DATA" "${dst}"; CT_KconfigDisableOption "DOPIC" "${dst}";;|' \
    /home/build/ct-ng/share/crosstool-ng/scripts/build/libc/uClibc-ng.sh && \
    grep -n 'DOPIC' /home/build/ct-ng/share/crosstool-ng/scripts/build/libc/uClibc-ng.sh
USER root
RUN apt-get update && apt-get install -y --no-install-recommends zopfli && rm -rf /var/lib/apt/lists/*
USER build
