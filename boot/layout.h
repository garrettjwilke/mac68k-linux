/* Memory and payload layout shared by boot.S, stage2 and mkfloppy.py. */
#ifndef LAYOUT_H
#define LAYOUT_H

/*
 * During boot (MemTop the RAM's top: 4 MB, or 2, 2.5): Mac OS low memory
 * and the system heap sit at the bottom, the ROM puts the boot blocks and
 * its stack at MemTop / 2, the screen just below MemTop. Stage 2 reads the
 * compressed image so that it ends at the heap (around the ROM's stack if
 * it must, put together after), then decompresses it to KERNEL_ADDR,
 * growing up towards (and never past) the start of the compressed data.
 * The places near the top are MemTop less these (stage 2 works them out:
 * a 4 MB Mac's as they always were, 0x3A0000 and so on).
 */
#define KERNEL_ADDR	0x1000		/* CONFIG_KERNELBASE: above the Mac OS low-memory globals */
#define COMP_FLOOR	0x40000		/* compressed data never goes below this (Mac OS heap) */
#define ROM_STACK_HALF	0x10000		/* the ROM's stack: MemTop / 2 and this either side, kept clear */
#define HEAP_BELOW	0x60000		/* decompressor work area (MemTop less this); data ends there */
#define HEAP_END_BELOW	0x41000
#define STACK_BELOW	0x20000		/* stage 2 stack once interrupts are off */
#define STAGE2_ADDR	0x3C0000	/* stage 2, 16 KB */
#define MIN_MEMTOP	0x400000	/* 4 MB: boot.S says so, and stops, with less */
#define STAGE2_SIZE	0x4000		/* payload bytes [0, 16 KB) are stage 2 */

/* Header at the start of stage 2 (= start of the disk 1 payload). */
#define S2_MAGIC	0		/* "MacPlusLinuxBoot", 16 bytes */
#define S2_INFO_OFF	16		/* filled in by boot.S: payload byte offset on disk 1 */
#define S2_INFO_LEN	20		/* ...payload length on disk 1 */
#define S2_INFO_DRIVE	24		/* ...boot drive number */
#define S2_INFO_REFNUM	26		/* ...its driver's refnum (BtDskRfn) */
#define S2_PART2_OFF	28		/* filled in by mkfloppy.py: disk 2 header offset on disk 2 */
#define S2_PART2_LEN	32		/* ...compressed bytes on disk 2 (0: single disk) */
#define S2_BUILD_ID	36		/* ...must match the disk 2 header */
#define S2_FLAGS	40		/* ...S2_RAW: the image stored unpacked */
#define S2_RAW		1
#define S2_ALT		2		/* ...a hard disk's second system (DOOM): part2_off its
					 * flag block, the image after it; part2_len its length */

/* The second system's flag block: armed, it's booted (once: stage 2 disarms
 * it) -- the desktop's "Boot into DOOM" arms it, then restarts. */
#define ALT_MAGIC	"MacPlusLinuxDOOM"
#define ALT_HDR_SIZE	512
#define ALT_ARMED_OFF	16		/* (a long: 1 armed) */
#define S2_ROOT_OFF	44		/* ...the root's ROMfs, unpacked, at this payload
					 * byte (0: none -- it's in the image): the 2 MB
					 * system's, read from the disk by the kernel
					 * (floppy.c's hd0root); stage 2 loads only what's
					 * before it, the kernel */
#define S2_K020_OFF	48		/* ...unified HD: unpacked 68020/Radius kernel payload offset (0: none) */
#define S2_K020_LEN	52		/* ...unified HD: unpacked 68020/Radius kernel length */
#define S2_ROOT020_OFF	56		/* ...unified HD: 68020 ROMfs payload offset (0: share S2_ROOT_OFF) */
#define S2_ENTRY	60

/* Disk 2: a 512-byte header, then the rest of the compressed image. */
#define D2_MAGIC	"MacPlusLinuxDsk2"
#define D2_HDR_SIZE	512

#endif
