# Mac Plus busybox fragment
CONFIG_EXTRA_CFLAGS="-msep-data -fno-common -m68000"
CONFIG_EXTRA_LDFLAGS="-Wl,-elf2flt -Wl,-move-rodata"
# Interactive use on the Plus screen
CONFIG_HUSH_JOB=y
CONFIG_FEATURE_EDITING=y
CONFIG_FEATURE_EDITING_MAX_LEN=256
CONFIG_FEATURE_EDITING_HISTORY=32
# CONFIG_FEATURE_EDITING_SAVEHISTORY is not set
# CONFIG_FEATURE_REVERSE_SEARCH is not set
CONFIG_FEATURE_TAB_COMPLETION=y
# CONFIG_FEATURE_USERNAME_COMPLETION is not set
CONFIG_FEATURE_EDITING_FANCY_PROMPT=y
CONFIG_FEATURE_EDITING_WINCH=y
# CONFIG_FEATURE_EDITING_ASK_TERMINAL is not set
CONFIG_VI=y
CONFIG_FEATURE_VI_MAX_LEN=256
CONFIG_FEATURE_VI_COLON=y
CONFIG_FEATURE_VI_YANKMARK=y
CONFIG_FEATURE_VI_SEARCH=y
CONFIG_FEATURE_VI_USE_SIGNALS=y
CONFIG_FEATURE_VI_WIN_RESIZE=y
CONFIG_MORE=y
# Not useful on a single-user 4 MB machine
# CONFIG_MD5SUM is not set
# CONFIG_SHA1SUM is not set
# CONFIG_SHA256SUM is not set
# CONFIG_SHA512SUM is not set
# CONFIG_SHA3SUM is not set
# CONFIG_IPCRM is not set
# CONFIG_IPCS is not set
# CONFIG_START_STOP_DAEMON is not set
# CONFIG_RUN_PARTS is not set
# CONFIG_PARTPROBE is not set
# CONFIG_RDEV is not set
# CONFIG_BB_SYSCTL is not set
# CONFIG_SWITCH_ROOT is not set
# CONFIG_PIVOT_ROOT is not set
# CONFIG_CHROOT is not set
# CONFIG_FLOCK is not set
# (init: nuginit, userland/nuginit.c)
# CONFIG_INIT is not set
# CONFIG_LINUXRC is not set
# CONFIG_TIMEOUT is not set
# CONFIG_MKFIFO is not set
# CONFIG_MKNOD is not set
# CONFIG_INSTALL is not set
# CONFIG_W is not set
# CONFIG_WHO is not set
# CONFIG_GROUPS is not set
# CONFIG_ID is not set
# CONFIG_LOGNAME is not set
# CONFIG_NOLOGIN is not set
# CONFIG_DNSDOMAINNAME is not set
# CONFIG_NICE is not set
# CONFIG_RENICE is not set
# CONFIG_NOHUP is not set
# CONFIG_KILLALL5 is not set
# CONFIG_CHGRP is not set
# CONFIG_CHOWN is not set
# CONFIG_GETOPT is not set
# CONFIG_OD is not set
# CONFIG_FIND is not set
# CONFIG_MDEV is not set
# CONFIG_STAT is not set
# CONFIG_TRUNCATE is not set
# CONFIG_FSYNC is not set
# CONFIG_MKTEMP is not set
# CONFIG_REALPATH is not set
# uClibc-ng without threads (docker/build-uclibc.sh): ~24 KB less per process
CONFIG_SYSROOT="/home/build/work/sysroot-bb"
# Copying floppies (fdcopy): eject; cmp (enabled by deleting its "not set" above)
CONFIG_EJECT=y
# CONFIG_FEATURE_EJECT_SCSI is not set
