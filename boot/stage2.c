// SPDX-License-Identifier: GPL-2.0
/*
 * Mac Plus floppy loader, stage 2.
 *
 * Loaded by the boot blocks to STAGE2_ADDR. Reads the compressed image with
 * the ROM's .Sony driver (drawing a progress bar): the first part from the
 * boot disk and, if it didn't fit, the rest from a disk 2 (found in another
 * drive, or asked for after ejecting disk 1). Then it takes over the
 * machine: interrupts off, own stack, decompress to KERNEL_ADDR with the
 * kernel's own zlib, jump.
 *
 * The image is two gzip streams, the kernel then its ROMfs, followed by
 * their total size (4 bytes, big endian). A two-disk set has one disk 1
 * (stage 2 and the start of the kernel) and any of several disk 2s, each
 * with the rest of the kernel and a ROMfs of its own (networking, desktop):
 * which disk 2 you insert picks the system. Disk 2's header gives its length.
 */
#include "layout.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

/* ---- what lib/decompress_inflate.c needs in pre-boot mode ---- */
#define STATIC static
#define PREBOOT
#define INIT
#include <linux/types.h>
#include <linux/stddef.h>
static unsigned long free_mem_ptr;	/* (stage2_main's: MemTop less HEAP_BELOW) */
static unsigned long free_mem_end_ptr;
#include "../src/mackerel-linux/lib/decompress_inflate.c"

void *memcpy(void *d, const void *s, unsigned long n)
{
	u8 *dp = d;
	const u8 *sp = s;

	/* 68000: longs only need even addresses; 4x faster for big copies */
	if (!(((unsigned long)dp | (unsigned long)sp) & 1)) {
		u32 *dl = (u32 *)dp;
		const u32 *sl = (const u32 *)sp;

		for (; n >= 16; n -= 16) {
			*dl++ = *sl++; *dl++ = *sl++;
			*dl++ = *sl++; *dl++ = *sl++;
		}
		dp = (u8 *)dl;
		sp = (const u8 *)sl;
	}
	while (n--)
		*dp++ = *sp++;
	return d;
}

void *memset(void *d, int c, unsigned long n)
{
	u8 *dp = d;

	while (n--)
		*dp++ = c;
	return d;
}

/* ---- header: magic + info filled in by boot.S, then the entry point ---- */
struct s2_header {
	char magic[16];
	u32 payload_off;	/* boot.S */
	u32 payload_len;	/* boot.S: stage 2 + part 1 */
	u16 drive;		/* boot.S */
	s16 refnum;		/* boot.S: its driver (BtDskRfn) */
	u32 part2_off;		/* mkfloppy.py: disk 2 header offset */
	u32 part2_len;		/* mkfloppy.py: the longest disk 2 part, 0 for one disk */
	u32 build_id;		/* mkfloppy.py */
	u32 flags;		/* mkfloppy.py: S2_RAW */
	u32 root_off;		/* mkfloppy.py: the root on the disk, not loaded (0: none) */
	u32 k020_off;		/* mkfloppy.py: unified HD 68020 kernel payload offset (0: none) */
	u32 k020_len;		/* mkfloppy.py: unified HD 68020 kernel length */
	u32 root020_off;	/* mkfloppy.py: unified HD 68020 rootfs payload offset (0: share root_off) */
};

struct d2_header {
	char magic[16];
	u32 build_id;
	u32 len;		/* compressed bytes on this disk 2 */
	char kind[16];		/* "NETWORKING", "DESKTOP": for messages */
};

_Static_assert(__builtin_offsetof(struct s2_header, part2_off) == S2_PART2_OFF, "layout");
_Static_assert(__builtin_offsetof(struct s2_header, build_id) == S2_BUILD_ID, "layout");
_Static_assert(__builtin_offsetof(struct s2_header, flags) == S2_FLAGS, "layout");
_Static_assert(__builtin_offsetof(struct s2_header, root_off) == S2_ROOT_OFF, "layout");
_Static_assert(__builtin_offsetof(struct s2_header, k020_off) == S2_K020_OFF, "layout");
_Static_assert(__builtin_offsetof(struct s2_header, k020_len) == S2_K020_LEN, "layout");
_Static_assert(__builtin_offsetof(struct s2_header, root020_off) == S2_ROOT020_OFF, "layout");
_Static_assert(sizeof(struct s2_header) == S2_ENTRY, "layout");

__attribute__((section(".header"), used))
struct s2_header s2_header = { .magic = "MacPlusLinuxBoot" };

void stage2_main(void);

__asm__(".section .entry,\"ax\"\n"
	".globl s2_entry\n"
	"s2_entry:\n"
	"	jmp	stage2_main\n"
	".text\n");

/* ---- Mac OS ROM services (only before we take over) ---- */
struct ioparam {
	u32 qLink;
	u16 qType;
	u16 ioTrap;
	u32 ioCmdAddr;
	u32 ioCompletion;
	short ioResult;
	u32 ioNamePtr;
	short ioVRefNum;
	short ioRefNum;
	u8 ioVersNum;
	u8 ioPermssn;
	u32 ioMisc;
	u32 ioBuffer;
	u32 ioReqCount;
	u32 ioActCount;
	u16 ioPosMode;
	u32 ioPosOffset;
} __attribute__((packed, aligned(2)));

static short mac_read(struct ioparam *pb)
{
	register struct ioparam *a0 __asm__("a0") = pb;
	register short d0 __asm__("d0");

	__asm__ __volatile__(".short 0xA002"
			     : "=r"(d0), "+r"(a0)
			     :
			     : "d1", "d2", "a1", "memory", "cc");
	return d0;
}

static short mac_write(struct ioparam *pb)
{
	register struct ioparam *a0 __asm__("a0") = pb;
	register short d0 __asm__("d0");

	__asm__ __volatile__(".short 0xA003"
			     : "=r"(d0), "+r"(a0)
			     :
			     : "d1", "d2", "a1", "memory", "cc");
	return d0;
}

/* Control call: same block as _Read up to ioRefNum, then csCode. */
struct cntrlparam {
	u8 head[24];		/* qLink .. ioVRefNum, as in struct ioparam */
	short ioCRefNum;
	short csCode;
	short csParam[11];
} __attribute__((packed, aligned(2)));

static short mac_control(struct cntrlparam *pb)
{
	register struct cntrlparam *a0 __asm__("a0") = pb;
	register short d0 __asm__("d0");

	__asm__ __volatile__(".short 0xA004"
			     : "=r"(d0), "+r"(a0)
			     :
			     : "d1", "d2", "a1", "memory", "cc");
	return d0;
}

static void eject(short drive)
{
	struct cntrlparam pb;
	u8 *p;

	for (p = (u8 *)&pb; p < (u8 *)(&pb + 1); p++)
		*p = 0;
	*(short *)&pb.head[22] = drive;	/* ioVRefNum */
	pb.ioCRefNum = -5;		/* .Sony */
	pb.csCode = 7;			/* eject */
	mac_control(&pb);
}

#define TICKS	(*(volatile u32 *)0x16A)	/* 60 Hz, from the VBL interrupt */

/* ---- screen ---- */
/*
 * As the Lisa's loader has it (lisa/stage2.c), at the same places for the
 * Plus's screen: white, the penguin and the name, a bar and a line under
 * it. The kernel goes on with the bar and the line (macplus/early.c's
 * macplus_boot_status: the same places).
 */
#define SCREEN		((volatile u8 *)*(volatile u32 *)0x824)	/* ScrnBase */
#define ROWBYTES	64
#define BAR_Y		220
#define BAR_H		10
#define BAR_X0		11	/* in bytes: pixels 88..423 */
#define BAR_X1		53
#define MSG_Y		242
#define PENGUIN_Y	97
#define NAME_Y		141

static void hline_bytes(int y, int x0, int x1, u8 v)
{
	volatile u8 *p = SCREEN + y * ROWBYTES;
	int x;

	for (x = x0; x < x1; x++)
		p[x] = v;
}

static void clear_screen(void)
{
	int y;

	for (y = 0; y < 342; y++)
		hline_bytes(y, 0, ROWBYTES, 0);
}

static void bar_frame(void)
{
	int y;

	hline_bytes(BAR_Y - 2, BAR_X0 - 1, BAR_X1 + 1, 0xff);
	hline_bytes(BAR_Y + BAR_H + 1, BAR_X0 - 1, BAR_X1 + 1, 0xff);
	for (y = BAR_Y - 1; y <= BAR_Y + BAR_H; y++) {
		SCREEN[y * ROWBYTES + BAR_X0 - 1] = 0x01;
		SCREEN[y * ROWBYTES + BAR_X1] = 0x80;
	}
}

/* Fill the bar to num/den; pattern lets read and decompress look different. */
static void bar_fill(u32 num, u32 den, u8 pattern)
{
	int width = BAR_X1 - BAR_X0;
	int n = den ? (int)((num / 16) * width / (den / 16 ? den / 16 : 1)) : width;
	int y;

	if (n > width)
		n = width;
	for (y = BAR_Y; y < BAR_Y + BAR_H; y++)
		hline_bytes(y, BAR_X0, BAR_X0 + n, (y & 1) ? pattern : 0xff);
}

static void bar_empty(void)
{
	int y;

	for (y = BAR_Y; y < BAR_Y + BAR_H; y++)
		hline_bytes(y, BAR_X0, BAR_X1, 0);
}

/* The penguin (icon.h, as the Plus's Happy Mac's place had it), centered. */
#include "icon.h"

static void draw_penguin(void)
{
	int y, i;

	(void)icon_mask;
	for (y = 0; y < 32; y++) {
		volatile u8 *p = SCREEN + (PENGUIN_Y + y) * ROWBYTES + (ROWBYTES - 4) / 2;

		for (i = 0; i < 4; i++)
			p[i] = icon_data[y] >> (24 - 8 * i);
	}
}

/*
 * A line in the kernel's 6x11 font, each letter in 8 pixels (as the Lisa's
 * are 12 in 16), centered: the kernel's own lines go on after the same way.
 */
#include "../src/mackerel-linux/lib/fonts/font_6x11.c"

static void text_at(int y, const char *s)
{
	int len = 0, x, i, r;

	while (s[len])
		len++;
	for (r = y - 2; r < y + 13; r++)
		hline_bytes(r, 0, ROWBYTES, 0);
	x = (ROWBYTES - len) / 2;
	for (i = 0; i < len; i++, x++) {
		const u8 *g = (const u8 *)font_vga_6x11.data + 11 * (u8)s[i];

		for (r = 0; r < 11; r++)
			SCREEN[(y + r) * ROWBYTES + x] = g[r] >> 1;
	}
}

static u8 doom_start;		/* (the second system's, DOOM, loaded: so said) */
static u8 is_68020;		/* runtime CPU probe: 1 if MC68020+ (e.g. Radius 16) */

static u8 probe_68020(void)
{
	volatile u32 *vec4 = (volatile u32 *)0x10;	/* Vector 4: Illegal Instruction */
	u32 old_vec4;
	u16 old_sr;
	u32 found = 0;

	__asm__ __volatile__("move.w %%sr, %0\n\tmove.w #0x2700, %%sr"
			     : "=d"(old_sr) : : "memory");
	old_vec4 = *vec4;
	__asm__ __volatile__(
		"	move.l	%%sp, %%a1\n"
		"	lea	1f(%%pc), %%a0\n"
		"	move.l	%%a0, (%1)\n"
		"	.short	0x4e7a, 0x0002\n"	/* movec %cacr, %d0 (68020+ only) */
		"	moveq	#1, %0\n"
		"	bra.s	2f\n"
		"1:	move.l	%%a1, %%sp\n"
		"	moveq	#0, %0\n"
		"2:\n"
		: "=&d"(found)
		: "a"(vec4)
		: "d0", "a0", "a1", "memory", "cc");
	*vec4 = old_vec4;
	__asm__ __volatile__("move.w %0, %%sr" : : "d"(old_sr) : "memory");
	return (u8)found;
}

static u8 probe_radius_rom(void)
{
	volatile u32 *vec2 = (volatile u32 *)0x08;	/* Vector 2: Bus Error */
	u32 old_vec2;
	u16 old_sr;
	u32 magic = 0, id = 0, ok = 0;

	__asm__ __volatile__("move.w %%sr, %0\n\tmove.w #0x2700, %%sr"
			     : "=d"(old_sr) : : "memory");
	old_vec2 = *vec2;
	__asm__ __volatile__(
		"	move.l	%%sp, %%a1\n"
		"	lea	1f(%%pc), %%a0\n"
		"	move.l	%%a0, (%3)\n"
		"	move.l	0x00C80000, %0\n"
		"	move.l	0x00C80008, %1\n"
		"	moveq	#1, %2\n"
		"	bra.s	2f\n"
		"1:	move.l	%%a1, %%sp\n"
		"	moveq	#0, %2\n"
		"2:\n"
		: "=&d"(magic), "=&d"(id), "=&d"(ok)
		: "a"(vec2)
		: "a0", "a1", "memory", "cc");
	*vec2 = old_vec2;
	__asm__ __volatile__("move.w %0, %%sr" : : "d"(old_sr) : "memory");
	return (ok && magic == 0x55AAAA55UL && (id & 0xFFFF0000UL) == 0x52410000UL) ? 1 : 0;
}

static void message(const char *s)
{
	text_at(MSG_Y, s);
}

static void halt_with(u8 pattern)
{
	hline_bytes(0, 0, ROWBYTES, pattern);
	for (;;)
		;
}

/* Decompressor error: say what it was, in capitals (the message box font). */
static void unpack_error(const char *x)
{
	static char buf[40];
	int i;

	for (i = 0; x[i] && i < 39; i++)
		buf[i] = (x[i] >= 'a' && x[i] <= 'z') ? x[i] - 32 : x[i];
	buf[i] = 0;
	message(buf);
	halt_with(0x55);
}

/* ---- main ---- */
#define CHUNK		(9 * 1024)	/* 18 sectors: an inner track is 12, outer 8-12 */
#define RAW_CHUNK	(64 * 1024)	/* 128 sectors: hard disk / SCSI */

static void __attribute__((noreturn)) take_over(u8 *comp, u32 comp_len);

static struct ioparam pb;
static u32 raw_low;		/* S2_RAW: bytes read below the ROM's stack */
static u8 *raw_high;		/* ...and where the rest went */
static u32 split_low;		/* (compressed: bytes read below the ROM's stack,
				 * put just before the rest once it's done with) */
/* the places near the RAM's top, from MemTop (layout.h) */
static u32 heap_addr, rom_stack_lo, rom_stack_hi, stack_top;
#define HEAP_ADDR	heap_addr
#define ROM_STACK_LO	rom_stack_lo
#define ROM_STACK_HI	rom_stack_hi
static u32 done, total;

static short read_at(short drive, u8 *buf, u32 off, u32 len)
{
	pb.ioVRefNum = drive;
	pb.ioBuffer = (u32)buf;
	pb.ioReqCount = (len + 511) & ~511;	/* .Sony reads whole sectors */
	pb.ioPosOffset = off;
	return mac_read(&pb);
}

/* Read len bytes at off into buf, advancing the progress bar. */
static void read_part(short drive, u8 *buf, u32 off, u32 len)
{
	u32 chunk = (s2_header.flags & S2_RAW) ? RAW_CHUNK : CHUNK;
	u32 got = 0;

	while (got < len) {
		u32 n = len - got;

		if (n > chunk)
			n = chunk;
		if (read_at(drive, buf + got, off + got, n) != 0)
			halt_with(0xF0);
		got += n;
		done += n;
		bar_fill(done, total, 0x55);
	}
}

/*
 * A hard disk's second system (S2_ALT: DOOM): its flag block armed? Then
 * it's this boot's -- once: the block's written back disarmed, so the next
 * restart (DOOM's own Quit, or the switch) comes back to Linux's. Command,
 * Shift or Option held: not this time (disarmed all the same).
 */
static bool alt_armed(u8 *scratch)
{
	const char *m = ALT_MAGIC;
	const volatile u8 *keys = (const volatile u8 *)0x174;	/* KeyMap */
	u32 *armed = (u32 *)(scratch + ALT_ARMED_OFF);
	int i;

	if (read_at(s2_header.drive, scratch, s2_header.part2_off, ALT_HDR_SIZE) != 0)
		return false;
	for (i = 0; i < 16; i++)
		if (scratch[i] != (u8)m[i])
			return false;
	if (*armed != 1)
		return false;
	*armed = 0;
	pb.ioVRefNum = s2_header.drive;
	pb.ioBuffer = (u32)scratch;
	pb.ioReqCount = ALT_HDR_SIZE;
	pb.ioPosOffset = s2_header.part2_off;
	mac_write(&pb);
	/* (Command 0x37, Shift 0x38, Option 0x3A: key n is byte n / 8's bit n % 8) */
	return !(keys[6] & 0x80) && !(keys[7] & 0x05);
}

static u32 d2_len;		/* from the disk 2 found */

static bool is_disk2(short drive, u8 *scratch)
{
	const struct d2_header *h = (const void *)scratch;
	const char *m = D2_MAGIC;
	int i;

	if (read_at(drive, scratch, s2_header.part2_off, D2_HDR_SIZE) != 0)
		return false;
	for (i = 0; i < 16; i++)
		if (h->magic[i] != m[i])
			return false;
	if (h->build_id != s2_header.build_id || h->len > s2_header.part2_len)
		return false;
	d2_len = h->len;
	return true;
}

/*
 * Find disk 2: already in another drive (an external drive, or Mini vMac
 * with both images mounted), or else eject disk 1 and wait for it.
 */
static short find_disk2(u8 *scratch)
{
	short boot = s2_header.drive, d;
	bool asked = false;
	u32 t;

	for (;;) {
		for (d = 1; d <= 8; d++) {
			if (d == boot && !asked)
				continue;
			if (is_disk2(d, scratch))
				return d;
		}
		if (!asked) {
			eject(boot);
			message("INSERT NUGGET LINUX DISK 2");
			asked = true;
		} else if (read_at(boot, scratch, 0, 512) == 0) {
			/* Something readable but not disk 2 in the boot drive. */
			eject(boot);
			message("THAT ISN'T THIS SET'S DISK 2");
		}
		for (t = TICKS; TICKS - t < 30;)
			;
	}
}

void stage2_main(void)
{
	u32 len1 = (s2_header.root_off ? s2_header.root_off : s2_header.payload_len) - STAGE2_SIZE;
					/* (the root on the disk: only the kernel before it) */
	u32 len2 = 0;
	u8 *comp;
	u8 *p;

	/* Laid out from MemTop (the Mac OS global): MIN_MEMTOP at least */
	u32 mt = *(volatile u32 *)0x108;

	if (mt < MIN_MEMTOP) {
		message("NEEDS 4 MB OF RAM");
		halt_with(0xF0);
	}
	if (mt > 0x400000)
		mt = 0x400000;
	heap_addr = mt - HEAP_BELOW;
	free_mem_ptr = heap_addr;
	free_mem_end_ptr = mt - HEAP_END_BELOW;
	stack_top = mt - STACK_BELOW;
	rom_stack_lo = mt / 2 - ROM_STACK_HALF;
	rom_stack_hi = mt / 2 + ROM_STACK_HALF;

	/*
	 * Compressed data ends by HEAP_ADDR (with room for the longest disk 2;
	 * a shorter one leaves a gap), and the image decompresses up to it.
	 */
	total = len1 + (s2_header.flags & S2_ALT ? 0 : s2_header.part2_len);
	comp = (u8 *)((HEAP_ADDR - total) & ~511UL);
	if ((u32)comp < ROM_STACK_HI && !(s2_header.flags & S2_RAW) && s2_header.part2_len)
		halt_with(0x0F);	/* (a two-disk set would be over the ROM's stack) */

	clear_screen();
	draw_penguin();
	text_at(NAME_Y, "NUGGET LINUX");
	message("LOADING");
	bar_frame();
	for (p = (u8 *)&pb; p < (u8 *)(&pb + 1); p++)
		*p = 0;
	pb.ioRefNum = s2_header.refnum;	/* .Sony, or a SCSI disk's */
	pb.ioPosMode = 1;		/* fsFromStart */

	if (s2_header.flags & S2_RAW) {
		/*
		 * Unpacked (a hard disk), it's bigger than what fits above the
		 * ROM's stack (MemTop / 2, which it's still using): what doesn't
		 * goes below it, from COMP_FLOOR, and take_over puts the two
		 * together. (Whole sectors in the low part: .Sony reads them.)
		 */
		u32 high = HEAP_ADDR - ROM_STACK_HI, low = 0;
		u32 off = s2_header.payload_off + STAGE2_SIZE;

		if ((s2_header.flags & S2_ALT) && alt_armed((u8 *)HEAP_ADDR)) {
			off = s2_header.part2_off + ALT_HDR_SIZE;	/* (DOOM's) */
			total = len1 = s2_header.part2_len;
			message("LOADING DOOM");
			doom_start = 1;
		} else {
			is_68020 = probe_68020();
			if (is_68020 && s2_header.k020_off && s2_header.k020_len) {
				off = s2_header.payload_off + s2_header.k020_off;
				total = len1 = s2_header.k020_len;
				if (s2_header.root020_off)
					s2_header.root_off = s2_header.root020_off;
				message(probe_radius_rom() ? "LOADING RADIUS 16" : "LOADING 68020");
			} else {
				message(is_68020 ? (probe_radius_rom() ? "LOADING RADIUS 16" : "LOADING 68020")
						 : "LOADING 68000");
			}
		}
		if (len1 > high)
			low = (len1 - high + 511) & ~511UL;
		if (low > ROM_STACK_LO - COMP_FLOOR)
			halt_with(0x0F);
		raw_low = low;
		raw_high = (u8 *)((HEAP_ADDR - (len1 - low)) & ~511UL);
		read_part(s2_header.drive, (u8 *)COMP_FLOOR, off, low);
		read_part(s2_header.drive, raw_high, off + low, len1 - low);
		take_over(raw_high, len1);
	}
	if ((u32)comp < ROM_STACK_HI) {
		/*
		 * Compressed, but more than fits above the ROM's stack (MemTop / 2
		 * -- a 2 MB Mac's at 1 MB): what doesn't goes below it, from
		 * COMP_FLOOR, whole sectors; unpack_and_start puts it just before
		 * the rest once the ROM's done with (as the S2_RAW case does).
		 */
		u32 off = s2_header.payload_off + STAGE2_SIZE;
		u32 high = HEAP_ADDR - ROM_STACK_HI, low = (len1 - high + 511) & ~511UL;
		u8 *hi_buf;

		if (low > ROM_STACK_LO - COMP_FLOOR)
			halt_with(0x0F);
		hi_buf = (u8 *)((HEAP_ADDR - (len1 - low)) & ~511UL);
		read_part(s2_header.drive, (u8 *)COMP_FLOOR, off, low);
		read_part(s2_header.drive, hi_buf, off + low, len1 - low);
		split_low = low;
		take_over(hi_buf - low, len1);
	}
	read_part(s2_header.drive, comp, s2_header.payload_off + STAGE2_SIZE, len1);
	if (s2_header.part2_len) {
		/* Disk 1's last sector may spill into this area; that's fine. */
		short d = find_disk2((u8 *)HEAP_ADDR);

		len2 = d2_len;
		total = len1 + len2;
		message("LOADING");
		read_part(d, comp + len1, s2_header.part2_off + D2_HDR_SIZE, len2);
	}

	take_over(comp, total);
}

/*
 * Decompress the gzip streams at in (len bytes) to out, one after another.
 * The output grows up towards the input, which ends at most at HEAP_ADDR:
 * that's fine as long as it never passes what zlib has consumed, which is
 * checked before every 32 KB of output (also our chance to show progress).
 */
#define OUT_STEP	0x8000

static void gunzip_all(const u8 *in, u32 len, u8 *out, u32 out_total)
{
	const u8 *end = in + len;
	u8 *start = out;
	struct z_stream_s s;
	int r;

	s.workspace = malloc(zlib_inflate_workspacesize());
	if (!s.workspace)
		unpack_error("OUT OF MEMORY");
	while (in < end) {
		const u8 *p = in;
		u8 flg;

		if (end - p < 18 || p[0] != 0x1f || p[1] != 0x8b || p[2] != 8)
			unpack_error("NOT GZIP DATA");
		flg = p[3];
		p += 10;
		if (flg & 4)			/* FEXTRA */
			p += 2 + (p[0] | p[1] << 8);
		if (flg & 8)			/* FNAME */
			while (*p++)
				;
		if (flg & 16)			/* FCOMMENT */
			while (*p++)
				;
		if (flg & 2)			/* FHCRC */
			p += 2;
		if (zlib_inflateInit2(&s, -MAX_WBITS) != Z_OK)
			unpack_error("ZLIB INIT");
		s.next_in = p;
		s.avail_in = end - p;
		do {
			u32 room = (u32)s.next_in - (u32)out;

			if ((u32)s.next_in < (u32)out || room == 0)
				halt_with(0xCC);	/* would overrun its input */
			s.next_out = out;
			s.avail_out = room < OUT_STEP ? room : OUT_STEP;
			r = zlib_inflate(&s, Z_NO_FLUSH);
			out = s.next_out;
			bar_fill(out - start, out_total, 0xFF);
		} while (r == Z_OK);
		if (r != Z_STREAM_END)
			unpack_error("BAD COMPRESSED DATA");
		zlib_inflateEnd(&s);
		in = s.next_in + 8;		/* skip the CRC and size */
	}
}

static const u8 *unpack_in;
static u32 unpack_len;

static inline void radius_flush_icache(void)
{
	if (!is_68020)
		return;
	/* movec %cacr, %d0; ori.l #8, %d0; movec %d0, %cacr (68020 opcodes) */
	__asm__ __volatile__(
		".short 0x4e7a, 0x0002\n\t"
		"ori.l #8, %%d0\n\t"
		".short 0x4e7b, 0x0002\n\t"
		: : : "d0", "memory", "cc");
}

/* On our own stack (see take_over): unpack the image and start Linux. */
static void __attribute__((__noreturn__, __noinline__, __used__)) unpack_and_start(void)
{
	/* The streams end with their total size, big endian. */
	const u8 *e = unpack_in + unpack_len - 4;
	u32 size = (u32)e[0] << 24 | e[1] << 16 | e[2] << 8 | e[3];

	/*
	 * A hard disk image keeps it unpacked (reading twice as much beats a
	 * minute of unpacking): just moved down into place. Forwards, so the
	 * overlap is fine (it goes down).
	 */
	if (s2_header.flags & S2_RAW) {
		/* (the low part first: the high part is above where it goes) */
		memcpy((void *)KERNEL_ADDR, (void *)COMP_FLOOR, raw_low);
		memcpy((void *)(KERNEL_ADDR + raw_low), unpack_in, unpack_len - raw_low);
		message(doom_start ? "STARTING DOOM" : "STARTING LINUX");
		radius_flush_icache();
		__asm__ __volatile__("jmp (%0)" : : "a"(KERNEL_ADDR));
		__builtin_unreachable();
	}
	if (split_low) {	/* (the part below the ROM's stack: up, just before
				 * the rest -- backwards, as the two may overlap) */
		const u8 *s = (const u8 *)COMP_FLOOR + split_low;
		u8 *d = (u8 *)unpack_in + split_low;

		while (s > (const u8 *)COMP_FLOOR)
			*--d = *--s;
	}
	if (KERNEL_ADDR + size > (u32)unpack_in + unpack_len)
		halt_with(0xCC);	/* can't fit below its input */
	message("UNPACKING");
	bar_empty();
	gunzip_all(unpack_in, unpack_len - 4, (u8 *)KERNEL_ADDR, size);
	message("STARTING LINUX");
	radius_flush_icache();
	__asm__ __volatile__("jmp (%0)" : : "a"(KERNEL_ADDR));
	__builtin_unreachable();
}

static void __attribute__((noreturn)) take_over(u8 *comp, u32 comp_len)
{
	unpack_in = comp;
	unpack_len = comp_len;

	/* Stop the VIA and SCC from interrupting once Linux lowers the mask. */
	*(volatile u8 *)(0xEFE1FE + (14 << 9)) = 0x7f;	/* VIA IER: all off */
	*(volatile u8 *)(0xEFE1FE + (13 << 9)) = 0x7f;	/* VIA IFR: clear */

	/*
	 * No more Mac OS from here on: its low memory is about to be
	 * overwritten. Switch to our own stack in one go with the call, so
	 * that nothing (such as gunzip_all's locals) lives on the old one.
	 */
	__asm__ __volatile__("move.w #0x2700,%%sr\n\t"
			     "move.l %0,%%sp\n\t"
			     "jmp unpack_and_start" : : "d"(stack_top) : "memory");
	__builtin_unreachable();
}
