/*
 * GB Emu: Game Boy cartridges (the original's, DMG) on Nugget Linux,
 * from the hard disk's Games:ROMs folder (or a ROMs folder at its top, as was). The machine is gbcore.c's; this is its
 * front: a window (the picture 1x or 2x: its 4 grays dithered), or the
 * full screen (each pixel 2 x 2 -- 320 x 288 in the middle); the menus
 * (File's Open..., Machine's Pause, Reset and Keys..., View's), the keys,
 * the cartridge read a 16 KB bank at a time as it's wanted (straight off
 * the disk; a cache of them, the least lately used out), and its save
 * RAM, NAME.sav beside it. The settings: "GB Emu Settings" in that folder.
 *
 *   W A S D (or arrows): the pad      X: A      Z: B
 *   Return: Start      Tab: Select    (Keys...: others)
 *   Command-O Open, -P Pause, -R Reset, -1 -2 the window, -F full screen
 *   (Option-~ or Escape: back to the window)
 *
 * Copyright (C) 2026 the Nugget Linux port. GPL-2.0-or-later.
 */
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <linux/input.h>
#include <linux/fb.h>
#include "nugapp.h"
#include "gbcore.h"
#include "font6x13.h"	/* (the desktop's terminal font) */

#define MACPLUSFB_PAGE	_IOW('F', 0x90, int)
#define MACPLUSFB_VBLS	_IOR('F', 0x91, unsigned long)
#define MACPLUSFB_ALT	_IOR('F', 0x92, unsigned long)
#define MACPLUSFB_WAITVBL _IOW('F', 0x93, unsigned long)
#define MACPLUSFB_VBLADDR _IOR('F', 0x95, unsigned long)
#define MACPLUSFB_GAME	_IOW('F', 0x94, int)

#define X0	12		/* (the picture's left: in bytes, 96 pixels) */
#define Y0	27		/* (its top: 288 rows of the 342) */
#define NSLOT	64		/* (pages kept: 4 KB each -- 256 KB) */
#define PART	"/tmp/gbpart"
#define SAVE	"/tmp/gbsave"

static int win = -1, fbfd = -1, kfd = -1, grabbed;
static unsigned char *scr;			/* (the alternate page: ours, shown) */
static int full;				/* (the screen ours now) */
static int gmode;				/* (game mode on: game_mode_set) */
static volatile unsigned long *vblp;
static unsigned char held[KEY_MAX / 8 + 1];
#define HELD(k)	(held[(k) >> 3] & (1 << ((k) & 7)))
static int test;				/* (/tmp/gbtest: MAME's -- see main) */

static void *zalloc(long n)
{
	void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	return p == MAP_FAILED ? NULL : p;
}

static unsigned long vbl_count(void)
{
	unsigned long v;

	if (vblp)
		return *vblp & 0x7fffffff;
	ioctl(fbfd, MACPLUSFB_VBLS, &v);
	return v & 0x7fffffff;
}

/* (stdio's printf: 7 KB of the program -- these instead) */
static char *num(char *s, long v)
{
	char d[12];
	int k = 0;

	if (v < 0) {
		*s++ = '-';
		v = -v;
	}
	do
		d[k++] = '0' + v % 10;
	while ((v /= 10) && k < 11);
	while (k)
		*s++ = d[--k];
	*s = 0;
	return s;
}

static char *cat(char *d, const char *s)
{
	while (*s)
		*d++ = *s++;
	*d = 0;
	return d;
}

static void say(const char *s)		/* (a test's: out the modem port) */
{
	int fd = open("/dev/ttyS0", O_WRONLY | O_NOCTTY | O_NONBLOCK);

	if (fd >= 0) {
		write(fd, s, strlen(s));
		close(fd);
	}
}


/* (a test ROM's serial port: its lines out the modem port) */
static void serial_say(int c)
{
	static char line[81];
	static int n;

	if (c != '\n' && n < 79)
		line[n++] = c;
	if (c == '\n' || n >= 79) {
		line[n++] = '\n';
		line[n] = 0;
		say(line);
		n = 0;
	}
}

int gb_jit_init(gb_t *g);
void gb_jit_check(gb_t *g, void (*report)(const char *));
void gb_jit_stats(gb_t *g, long *made, long *flushes, long *used);
void gb_jit_map(gb_t *g, void (*out)(const char *));


/* ---- the screen ---- */

static void ptext(int x, int y, const char *s)	/* (white, on black) */
{
	for (; *s && x + 6 <= 512; s++, x += 6) {
		const unsigned char *gl = font6x13 + 13 * (*s < 32 || *s > 126 ? 0 : *s - 32);
		unsigned char *q = scr + y * 64 + (x >> 3);
		int r;

		for (r = 0; r < 13; r++, q += 64) {
			unsigned v = (unsigned)(gl[r] & 0xfc) << 8 >> (x & 7);

			q[0] &= ~(v >> 8);
			if ((x >> 3) + 1 < 64)
				q[1] &= ~v;
		}
	}
}

static void ptext_mid(int y, const char *s)
{
	ptext((512 - (int)strlen(s) * 6) / 2, y, s);
}

static int set_full(void)
{
	struct fb_fix_screeninfo fix;
	unsigned long alt = 0, a = 0;

	if (full)
		return 1;
	if (fbfd < 0)
		fbfd = open("/dev/fb0", O_RDWR);
	if (fbfd < 0 || ioctl(fbfd, FBIOGET_FSCREENINFO, &fix) || ioctl(fbfd, MACPLUSFB_ALT, &alt) || !alt)
		return 0;
	if (!nug_fullscreen(1))
		return 0;
	full = 1;
	/* (the alternate page, ours; a test's, the main one: MAME's screenshots
	 * are of that) */
	scr = test ? (unsigned char *)fix.smem_start : (unsigned char *)alt;
	memset(scr, 0xff, 64 * 342);
	if (ioctl(fbfd, MACPLUSFB_VBLADDR, &a) == 0 && a)
		vblp = (volatile unsigned long *)a;
	if (!test)
		ioctl(fbfd, MACPLUSFB_PAGE, 1);
	return 1;
}

/* the screen given back to the desktop (its picture back at once) */
static void leave_full(void)
{
	if (!full)
		return;
	if (!test)
		ioctl(fbfd, MACPLUSFB_PAGE, 0);
	nug_fullscreen(0);		/* (game mode off with it: ours to turn on again) */
	full = 0;
	gmode = 0;
}

/* (a byte of the picture -- 4 pixels, 2 bits each -- as 8 of ours: its top
 * row, its bottom) */
static unsigned char row0[256], row1[256];

static void tables(void)
{
	/* each gray's 2 x 2: top bits, bottom bits (1 black) */
	static const uint8_t top[4] = { 0, 2, 3, 3 }, bot[4] = { 0, 0, 1, 3 };
	int b, k;

	for (b = 0; b < 256; b++) {
		int t = 0, u = 0;

		for (k = 0; k < 4; k++) {
			int s = (b >> (6 - 2 * k)) & 3;

			t |= top[s] << (6 - 2 * k);
			u |= bot[s] << (6 - 2 * k);
		}
		row0[b] = t;
		row1[b] = u;
	}
}

/* ---- the disk: the ROMs folder, a cartridge's banks, its save ---- */

static char rom_loc[96];		/* "@0:Games:ROMs:NAME" */
static const char *rom_dir = "@0:Games:ROMs";	/* (the folder: in Games -- or, none
						 * there, at the disk's top, where it was) */
static int disk_ok;
static long disk_n;

static void disk_k(const char *line, void *ctx)
{
	(void)ctx;
	if (line[1] == '\t' && !strncmp(line + 2, "ok", 2)) {
		disk_ok = 1;
		disk_n = line[4] == '\t' ? atol(line + 5) : 0;
	}
}

static int disk(const char *req)
{
	disk_ok = 0;
	return nug_disk(req, disk_k, NULL) == 0 && disk_ok;
}

static long read_file(const char *path, unsigned char *buf, long max)
{
	int fd = open(path, O_RDONLY);
	long got = 0, n;

	if (fd < 0)
		return -1;
	while (got < max && (n = read(fd, buf + got, max - got)) > 0)
		got += n;
	close(fd);
	unlink(path);
	return got;
}

/* where the cartridge is on the disk (hfsd's "p": its runs of 512-byte
 * blocks), the disk open: its banks read there straight -- through the
 * desktop and hfsd ("g"), each was most of a second */
#define NRUN	64
static unsigned long run_at[NRUN], run_n[NRUN];
static int nrun, devfd = -1;

static void where_k(const char *line, void *ctx)
{
	char *q;

	(void)ctx;
	if (line[0] == 'e' && line[1] == '\t' && nrun < NRUN) {
		run_at[nrun] = strtoul(line + 2, &q, 10);
		run_n[nrun] = *q ? strtoul(q + 1, NULL, 10) : 0;
		nrun++;
	} else if (!strncmp(line, "p\tok\t", 5)) {
		char dev[40];
		int i;

		for (i = 0; line[5 + i] && line[5 + i] != '\t' && i < 39; i++)
			dev[i] = line[5 + i];
		dev[i] = 0;
		devfd = open(dev, O_RDONLY);
	}
}

static int home_mounted(void)
{
	struct stat sr, sh;

	return stat("/", &sr) == 0 && stat("/root", &sh) == 0 &&
	       sr.st_dev != sh.st_dev && access("/root", W_OK) == 0;
}

static void where_open(void)
{
	char req[120];

	if (devfd >= 0)
		close(devfd);
	devfd = -1;
	nrun = 0;
	if (rom_loc[0] == '/') {
		devfd = open(rom_loc, O_RDONLY);
		return;
	}
	cat(cat(req, "p\t"), rom_loc);
	nug_disk(req, where_k, NULL);
	if (devfd >= 0 && !nrun) {
		close(devfd);
		devfd = -1;
	}
}

static int read_dev(long off, long len, unsigned char *dst)
{
	unsigned long blk = off / 512, base = 0;
	int i;

	for (i = 0; i < nrun && len > 0; base += run_n[i], i++) {
		unsigned long in, n;
		long got;

		if (blk >= base + run_n[i])
			continue;
		in = blk - base;
		n = run_n[i] - in;
		if ((long)n * 512 > len)
			n = (len + 511) / 512;
		got = pread(devfd, dst, n * 512 > (unsigned long)len ? len : n * 512,
			    (off_t)(run_at[i] + in) * 512);
		if (got <= 0)
			return 0;
		dst += got, len -= got, off += got;
		blk = off / 512;
	}
	return len <= 0;
}

/* len bytes of the cartridge from off */
static int read_part(long off, long len, unsigned char *dst)
{
	char req[200], *p = req;

	if (rom_loc[0] == '/')
		return devfd >= 0 && pread(devfd, dst, len, off) == len;
	if (devfd >= 0 && read_dev(off, len, dst))
		return 1;

	p = cat(p, "g\t");
	p = cat(p, rom_loc);
	p = cat(p, "\t");
	p = num(p, off);
	p = cat(p, "\t");
	p = num(p, len);
	cat(p, "\t" PART);
	if (!disk(req))
		return 0;
	return read_file(PART, dst, len) == len;
}

/*
 * The cartridge, kept: bank 0 whole; the other banks a 4 KB page at a time,
 * as the game first touches each (gbcore's gb_set_pages) -- a game switches
 * banks often, for a few bytes or a routine, and a bank's other pages may
 * never be wanted; the least lately used let go when there's no room.
 */
static unsigned char *slot[NSLOT], *bank0;	/* (4 KB pages) */
static short slot_key[NSLOT];			/* (bank * 4 + page; -1, none) */
static unsigned long slot_used[NSLOT], use_clock;
static int nslot, bank_misses;
static unsigned long bank_vbls;		/* (a test's: blanks spent reading banks) */
static const uint8_t *pagetab[512 * 4];	/* (each bank's pages kept, or NULL: gbcore reads
					 * it at each switch) */
static gb_t *page_g;			/* (the machine: told of a page let go) */

static void slot_reset(void)
{
	int i;

	memset(pagetab, 0, sizeof(pagetab));
	for (i = 0; i < nslot; i++)
		slot_key[i] = -1, slot_used[i] = 0;
}

/* (bank 0 -- and, as gb_init maps bank 1 before the pages are set, that
 * too for a moment: never read) */
static const uint8_t *bank_get(void *ctx, int n)
{
	(void)ctx;
	(void)n;
	return bank0;
}

/* a page first touched: read in, in place of the one read longest ago (not
 * one the game has mapped now) */
static const uint8_t *page_get(void *ctx, int bank, int page, int load)
{
	int key = (bank & 511) << 2 | page, i, k = -1;

	(void)ctx;
	if (pagetab[key] || !load)
		return pagetab[key];
	for (i = 0; i < nslot; i++) {
		int o = slot_key[i];

		if (o >= 0 && page_g && (o >> 2) == page_g->jbank)
			continue;		/* (mapped now) */
		if (k < 0 || slot_used[i] < slot_used[k])
			k = i;
	}
	bank_misses++;
	if (slot_key[k] >= 0) {
		pagetab[slot_key[k]] = NULL;
		gb_page_gone(page_g, slot_key[k] >> 2, slot_key[k] & 3);
	}
	{
		unsigned long v0 = vbl_count();

		if (!read_part((long)bank * 0x4000 + page * 0x1000, 0x1000, slot[k]))
			memset(slot[k], 0xff, 0x1000);
		bank_vbls += vbl_count() - v0;
	}
	slot_key[k] = key;
	slot_used[k] = ++use_clock;
	pagetab[key] = slot[k];
	return slot[k];
}

/* (the translator's code full: a chunk of pages -- the last 16 KB, its 4
 * let go -- for it, while 64 KB are left; NULL, none to spare) */
static int page_floor = 16;		/* (pages always kept: 64 KB; a test's /tmp/gbfloor) */

static void *more_room(void)
{
	unsigned char *c;
	int i;

	if (nslot - 4 < page_floor)
		return NULL;
	nslot -= 4;
	c = slot[nslot];
	for (i = nslot; i < nslot + 4; i++) {
		if (slot_key[i] >= 0) {
			pagetab[slot_key[i]] = NULL;
			gb_page_gone(page_g, slot_key[i] >> 2, slot_key[i] & 3);
		}
		slot_key[i] = -1;
		slot[i] = NULL;		/* (the translator's now: freed by it) */
	}
	return c;
}

static void save_name(char *d)
{
	cat(cat(d, rom_loc), ".sav");
}

static void save_load(gb_t *g)
{
	char req[220], s[110];

	if (!g->ram_size)
		return;
	save_name(s);
	if (s[0] == '/') {
		read_file(s, g->sram, g->ram_size);
		g->sram_dirty = 0;
		return;
	}
	cat(cat(cat(cat(req, "c\t"), s), "\t"), SAVE);
	if (disk(req))
		read_file(SAVE, g->sram, g->ram_size);
	g->sram_dirty = 0;
}

static void save_write(gb_t *g)
{
	char req[220], s[110];
	int fd;

	if (!g->ram_size || !g->sram_dirty)
		return;
	save_name(s);
	if (s[0] == '/') {
		fd = open(s, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd < 0)
			return;
		write(fd, g->sram, g->ram_size);
		close(fd);
		g->sram_dirty = 0;
		return;
	}
	fd = open(SAVE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return;
	write(fd, g->sram, g->ram_size);
	close(fd);
	cat(cat(req, "x\t"), s);
	disk(req);			/* (the old one out: "b" makes a new one) */
	cat(cat(cat(cat(req, "b\t"), SAVE), "\t"), s);
	disk(req);
	disk("f\t@0");
	unlink(SAVE);
	g->sram_dirty = 0;
}


/* ---- keys ---- */

/* the Game Boy's buttons, by gb_t's keys' bits, and the keys for them
 * (Keys...: the player's own, kept with the settings); the arrows are
 * the pad's too, always */
static const char *const bname[8] = { "Right", "Left", "Up", "Down", "A", "B", "Select", "Start" };
static const unsigned short kdef[8] = { KEY_D, KEY_A, KEY_W, KEY_S, KEY_X, KEY_Z, KEY_TAB, KEY_ENTER };
static unsigned short kmap[8] = { KEY_D, KEY_A, KEY_W, KEY_S, KEY_X, KEY_Z, KEY_TAB, KEY_ENTER };

static int dwin = -1, dkind;			/* (a dialog's window: Open, Keys) */
static int kwait = -1;				/* (Keys: the button waiting for its key) */

/* (the keyboard ours while the screen is, or the window's in front --
 * or Keys waits for one: all its keys here alone; let go when not, the
 * keys there for the others) */
static void grab_check(void)
{
	int want = full || (win >= 0 && nug_direct(win)) || (dwin >= 0 && kwait >= 0);

	if (kfd >= 0 && want != grabbed) {
		grabbed = want;
		ioctl(kfd, EVIOCGRAB, want);
		memset(held, 0, sizeof(held));
	}
}

/* a button pressed stays pressed till the game's asked for the buttons in
 * two of its frames, however soon the key's let go: a tap between two of
 * a slow game's looks isn't lost */
static uint8_t latch[8];
static const unsigned short karrow[4] = { KEY_RIGHT, KEY_LEFT, KEY_UP, KEY_DOWN };

static void latch_key(int k)
{
	int i;

	for (i = 0; i < 8; i++)
		if (k == kmap[i] || (i < 4 && k == karrow[i]) || (i == 7 && kmap[7] == KEY_ENTER && k == KEY_KPENTER))
			latch[i] = 2;
}

/* the keys' events since: held[] kept; the first new one pressed back
 * (0 none) */
static int keys_read(void)
{
	struct input_event ev[8];
	int n, i, first = 0;

	grab_check();
	while (kfd >= 0 && (n = read(kfd, ev, sizeof(ev))) > 0)
		for (i = 0; i < n / (int)sizeof(ev[0]); i++) {
			int k = ev[i].code;

			if (ev[i].type != EV_KEY || k > KEY_MAX)
				continue;
			if (ev[i].value)
				held[k >> 3] |= 1 << (k & 7);
			else
				held[k >> 3] &= ~(1 << (k & 7));
			if (ev[i].value == 1)
				latch_key(k);
			if (ev[i].value == 1 && !first)
				first = k;
		}
	return first;
}

#define CMD_HELD	(HELD(KEY_LEFTCTRL) || HELD(KEY_RIGHTCTRL))	/* (Command: Control) */
#define OPT_HELD	(HELD(KEY_LEFTALT) || HELD(KEY_RIGHTALT))	/* (Option: Alt) */

static uint8_t pad(void)
{
	uint8_t k = 0;
	int i;

	if (CMD_HELD)			/* (a Command-key's: not the game's) */
		return 0;
	for (i = 0; i < 8; i++)
		if (HELD(kmap[i]))
			k |= 1 << i;
	if (HELD(KEY_RIGHT))
		k |= GB_RIGHT;
	if (HELD(KEY_LEFT))
		k |= GB_LEFT;
	if (HELD(KEY_UP))
		k |= GB_UP;
	if (HELD(KEY_DOWN))
		k |= GB_DOWN;
	if (kmap[7] == KEY_ENTER && HELD(KEY_KPENTER))
		k |= GB_START;
	for (i = 0; i < 8; i++)
		if (latch[i])
			k |= 1 << i;
	return k;
}

/* a key's name, as the keyboard has it on its cap */
static const char *key_name(int k)
{
	static char b[12];
	static const char row1[] = "qwertyuiop", row2[] = "asdfghjkl", row3[] = "zxcvbnm";
	static const struct { short k; const char *n; } named[] = {
		{ KEY_ENTER, "Return" }, { KEY_KPENTER, "Enter" }, { KEY_TAB, "Tab" },
		{ KEY_SPACE, "Space" }, { KEY_BACKSPACE, "Backspace" }, { KEY_LEFTSHIFT, "Shift" },
		{ KEY_RIGHTSHIFT, "Shift" }, { KEY_LEFTALT, "Option" }, { KEY_RIGHTALT, "Option" },
		{ KEY_CAPSLOCK, "Caps Lock" }, { KEY_UP, "Up" }, { KEY_DOWN, "Down" },
		{ KEY_LEFT, "Left" }, { KEY_RIGHT, "Right" }, { KEY_MINUS, "-" }, { KEY_EQUAL, "=" },
		{ KEY_LEFTBRACE, "[" }, { KEY_RIGHTBRACE, "]" }, { KEY_SEMICOLON, ";" },
		{ KEY_APOSTROPHE, "'" }, { KEY_GRAVE, "`" }, { KEY_BACKSLASH, "\\" },
		{ KEY_COMMA, "," }, { KEY_DOT, "." }, { KEY_SLASH, "/" },
	};
	unsigned i;

	b[1] = 0;
	if (k >= KEY_Q && k <= KEY_P)
		return b[0] = row1[k - KEY_Q] - 32, b;
	if (k >= KEY_A && k <= KEY_L)
		return b[0] = row2[k - KEY_A] - 32, b;
	if (k >= KEY_Z && k <= KEY_M)
		return b[0] = row3[k - KEY_Z] - 32, b;
	if (k >= KEY_1 && k <= KEY_9)
		return b[0] = '1' + k - KEY_1, b;
	if (k == KEY_0)
		return "0";
	for (i = 0; i < sizeof(named) / sizeof(named[0]); i++)
		if (named[i].k == k)
			return named[i].n;
	if (k >= KEY_KP7 && k <= KEY_KPDOT)
		return "Keypad";
	cat(num(cat(b, "Key "), k), "");
	return b;
}


/* ---- the cartridges ---- */

#define NROM	40
static char roms[NROM][32];
static int nrom;

static void listed(const char *line, void *ctx)
{
	const char *p = line, *nm;
	int f, l;

	(void)ctx;
	if (line[0] != 'e' || nrom == NROM)
		return;
	for (f = 0; f < 5 && p; f++)			/* (the name: the 6th field) */
		if ((p = strchr(p, '\t')))
			p++;
	if (!p)
		return;
	nm = p;
	l = strlen(nm);
	if (l > 31 || (l < 4 || (strcasecmp(nm + l - 3, ".gb") && (l < 5 || strcasecmp(nm + l - 4, ".gbc")))))
		return;
	strcpy(roms[nrom++], nm);
}

static void add_rom(const char *nm)
{
	int l = strlen(nm);

	if (nrom == NROM || nm[0] == '.' || l > 31)
		return;
	if (l < 4 || (strcasecmp(nm + l - 3, ".gb") && (l < 5 || strcasecmp(nm + l - 4, ".gbc"))))
		return;
	strcpy(roms[nrom++], nm);
}

static void list_roms(void)
{
	char c[48];

	nrom = 0;
	if (home_mounted()) {
		static char b[512];
		int fd = open("/root/emu/roms/gb", O_RDONLY | O_DIRECTORY), n, i;

		if (fd >= 0) {
			while ((n = syscall(SYS_getdents64, fd, b, sizeof(b))) > 0)
				for (i = 0; i < n; ) {
					unsigned short rl = *(unsigned short *)(b + i + 16);

					add_rom(b + i + 19);
					i += rl;
				}
			close(fd);
			if (nrom) {
				rom_dir = "/root/emu/roms/gb";
				return;
			}
		}
	}
	rom_dir = "@0:Games:ROMs";
	cat(cat(c, "l\t"), rom_dir);
	nug_disk(c, listed, NULL);
	if (!nrom) {
		cat(cat(c, "l\t"), "@0:ROMs");
		nug_disk(c, listed, NULL);
		if (nrom)
			rom_dir = "@0:ROMs";
	}
}

/* a cartridge's name, as shown: without its .gb */
static void shown_name(char *t, const char *rom)
{
	int l = strlen(rom);

	memcpy(t, rom, l + 1);
	if (l > 3 && t[l - 3] == '.')
		t[l - 3] = 0;
	else if (l > 4 && t[l - 4] == '.')
		t[l - 4] = 0;
}


/* ---- the settings: how it's shown, the keys -- kept on the disk ---- */

enum { V_X1, V_X2, V_FULL };
static int vmode = V_X1;			/* (View: the window's 1x, 2x, full screen) */
static int skipn = 3;				/* (behind the real thing: 1 frame drawn in this many) */
static int rate = 2;				/* (or, not 0: drawn this many times a second, by the
					 * clock -- however far behind) */
static int settle = 1;				/* (or: drawn when the picture's come to rest -- the
					 * start's) */
static int musskip = 1;				/* (Machine's: the music's code not run -- gbcore.h's
					 * tim_skip) */
static int settings_changed;
#define SETTINGS	"GB Emu Settings"	/* (in rom_dir) */
#define SETTMP		"/tmp/gbset"

static void settings_load(void)
{
	char req[120], b[200], *p;
	long n;
	int i;

	list_roms();			/* (which folder: the settings are in it) */
	if (rom_dir[0] == '/') {
		cat(cat(cat(req, rom_dir), "/"), SETTINGS);
		if ((n = read_file(req, (unsigned char *)b, sizeof(b) - 1)) <= 0)
			return;
	} else {
		cat(cat(cat(cat(cat(cat(req, "c\t"), rom_dir), ":"), SETTINGS), "\t"), SETTMP);
		if (!disk(req) || (n = read_file(SETTMP, (unsigned char *)b, sizeof(b) - 1)) <= 0)
			return;
	}
	b[n] = 0;
	if ((p = strstr(b, "view ")) && atoi(p + 5) >= V_X1 && atoi(p + 5) <= V_FULL)
		vmode = atoi(p + 5);
	if ((p = strstr(b, "skip ")) && (atoi(p + 5) == 2 || atoi(p + 5) == 3 || atoi(p + 5) == 6 ||
					  atoi(p + 5) == 12))
		skipn = atoi(p + 5);
	if ((p = strstr(b, "rate ")) && (atoi(p + 5) == 0 || atoi(p + 5) == 1 || atoi(p + 5) == 2 || atoi(p + 5) == 5))
		rate = atoi(p + 5);
	if ((p = strstr(b, "settle ")))
		settle = atoi(p + 7) != 0;
	if ((p = strstr(b, "music ")))
		musskip = atoi(p + 6) != 0;
	if ((p = strstr(b, "keys "))) {
		p += 5;
		for (i = 0; i < 8 && *p; i++) {
			int k = strtol(p, &p, 10);

			if (k > 0 && k < KEY_MAX)
				kmap[i] = k;
		}
	}
}

static void settings_save(void)
{
	char req[120], b[200], *p = b;
	int fd, i;

	if (!settings_changed)
		return;
	p = num(cat(p, "view "), vmode);
	p = num(cat(p, "\nskip "), skipn);
	p = num(cat(p, "\nrate "), rate);
	p = num(cat(p, "\nsettle "), settle);
	p = num(cat(p, "\nmusic "), musskip);
	p = cat(p, "\nkeys");
	for (i = 0; i < 8; i++)
		p = num(cat(p, " "), kmap[i]);
	p = cat(p, "\n");
	if (rom_dir[0] == '/') {
		cat(cat(cat(req, rom_dir), "/"), SETTINGS);
		fd = open(req, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd < 0)
			return;
		write(fd, b, p - b);
		close(fd);
		settings_changed = 0;
		return;
	}
	fd = open(SETTMP, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return;
	write(fd, b, p - b);
	close(fd);
	cat(cat(cat(cat(req, "x\t"), rom_dir), ":"), SETTINGS);
	disk(req);
	cat(cat(cat(cat(cat(cat(req, "c\t"), SETTMP), "\t"), rom_dir), ":"), SETTINGS);
	disk(req);
	disk("f\t@0");
	unlink(SETTMP);
	settings_changed = 0;
}


/* ---- the menus ---- */

enum { M_OPEN = 1, M_PAUSE, M_RESET, M_KEYS, M_X1, M_X2, M_FULL, M_SKIP2, M_SKIP3, M_SKIP6, M_SKIP12, M_RATE5, M_RATE2, M_RATE1, M_SETTLE, M_MUSIC };

static void menus(void)
{
	int m;

	nug_item(NUG_FILE, "Open...", M_OPEN, 'O');
	m = nug_menu("Machine");
	nug_item(m, "Pause", M_PAUSE, 'P');
	nug_item(m, "Reset", M_RESET, 'R');
	nug_item(m, "-", 0, 0);
	nug_item(m, "Skip Music Code", M_MUSIC, 0);
	nug_item(m, "Keys...", M_KEYS, 0);
	m = nug_menu("View");
	nug_item(m, "Window 1x", M_X1, '1');
	nug_item(m, "Window 2x", M_X2, '2');
	nug_item(m, "Full Screen", M_FULL, 'F');
	nug_item(m, "-", 0, 0);
	nug_item(m, "Draw When It Settles", M_SETTLE, 0);
	nug_item(m, "Draw 1 Frame in 2", M_SKIP2, 0);
	nug_item(m, "Draw 1 Frame in 3", M_SKIP3, 0);
	nug_item(m, "Draw 1 Frame in 6", M_SKIP6, 0);
	nug_item(m, "Draw 1 Frame in 12", M_SKIP12, 0);
	nug_item(m, "-", 0, 0);
	nug_item(m, "Draw 5 Times a Second", M_RATE5, 0);
	nug_item(m, "Draw 2 Times a Second", M_RATE2, 0);
	nug_item(m, "Draw 1 Time a Second", M_RATE1, 0);
}

static int loaded, paused;			/* (a game in; Machine's Pause) */

static void menu_marks(void)
{
	nug_item_check(M_X1, vmode == V_X1);
	nug_item_check(M_X2, vmode == V_X2);
	nug_item_check(M_FULL, vmode == V_FULL);
	nug_item_check(M_SETTLE, settle);
	nug_item_check(M_SKIP2, !settle && !rate && skipn == 2);
	nug_item_check(M_SKIP3, !settle && !rate && skipn == 3);
	nug_item_check(M_SKIP6, !settle && !rate && skipn == 6);
	nug_item_check(M_SKIP12, !settle && !rate && skipn == 12);
	nug_item_check(M_RATE5, !settle && rate == 5);
	nug_item_check(M_RATE2, !settle && rate == 2);
	nug_item_check(M_RATE1, !settle && rate == 1);
	nug_item_check(M_MUSIC, musskip);
	nug_item_check(M_PAUSE, paused);
	nug_item_enable(M_PAUSE, loaded);
	nug_item_enable(M_RESET, loaded);
}


/* ---- the window, the screen ---- */

static gb_t *g;
static int cur = -1;				/* (the game in: roms[]'s) */
static int vw, vh;				/* (the window's size now) */
static unsigned char vbuf[GB_W / 4 * GB_H * 2] __attribute__((aligned(4)));	/* (its picture) */
static char ln[3][32] = { "No game yet.", "Choose one with", "File > Open..." };	/* (no game: what the window says) */

/* the window's picture onto the screen: there at once, if the window's in
 * front -- all of it, or (all 0) only the lines drawn since; else through
 * the desktop */
static void show(int all)
{
	int stride, y, n = vw / 8, i, sh = vmode == V_X2;	/* (a row's line: y >> sh) */
	unsigned char *s = nug_screen_at(win, 0, 0, vw, vh, &stride);

	if (!s) {
		nug_bits(win, 0, 0, vw, vh, (const unsigned short *)vbuf, NUG_COPY);
		nug_show();
		memset(g->scr_line, 0, sizeof(g->scr_line));
		return;
	}
	for (y = 0; y < vh; y++, s += stride) {
		const unsigned char *b = vbuf + y * n;

		if (!all && !g->scr_line[y >> sh])	/* (not drawn: as it is) */
			continue;
		if (!((long)s & 1) && !(stride & 1)) {	/* (longs, as both are even) */
			const uint32_t *bl = (const uint32_t *)b;
			uint32_t *d = (uint32_t *)s;

			for (i = 0; i < n / 4; i++)
				d[i] = bl[i];
		} else
			for (i = 0; i < n; i++)
				s[i] = b[i];
	}
	memset(g->scr_line, 0, sizeof(g->scr_line));
}

/* (no game in it: white, and what to do -- lines short enough for the
 * 1x window's 160) */
static void show_empty(void)
{
	int fh = nug_font_h(NUG_SYSTEM), y = vh / 2 - (3 * (fh + 2)) / 2, i;

	nug_fill(win, 0, 0, vw, vh, NUG_WHITE);
	for (i = 0; i < 3; i++) {
		char t[32];
		int n = strlen(ln[i]), w;

		memcpy(t, ln[i], n + 1);
		while (n > 4 && nug_text_w(NUG_SYSTEM, t, n) > vw - 8) {	/* (too long: cut, "...") */
			n--;
			t[n - 3] = t[n - 2] = t[n - 1] = '.';
			t[n] = 0;
		}
		w = nug_text_w(NUG_SYSTEM, t, n);
		nug_text(win, (vw - w) / 2, y + i * (fh + 2), NUG_SYSTEM, NUG_TEXT_BLACK, t, n);
	}
	nug_show();
}

static void redraw(void)
{
	if (full)
		return;
	if (loaded)
		show(1);
	else
		show_empty();
}

/* (full screen, paused: said under the picture -- or taken away) */
static void full_paused(void)
{
	if (!full)
		return;
	memset(scr + 318 * 64, 0xff, 13 * 64);
	if (paused)
		ptext_mid(318, "Paused  (Command-P: go on)");
}

static void title(void)
{
	char t[48];

	if (!loaded) {
		nug_title(win, "GB Emu");
		return;
	}
	shown_name(t, roms[cur]);
	if (paused)
		cat(t, " (Paused)");
	nug_title(win, t);
}

/* g drawn where the view says (its screen's place, its scale) */
static void attach(void)
{
	if (!g)
		return;
	if (full)
		gb_scr_set(g, scr + Y0 * 64 + X0, 64, 2);
	else
		gb_scr_set(g, vbuf, vw / 8, vw / GB_W);
	g->fb_valid = 0;		/* (the next frame drawn, all of it) */
}

/* the view: the window at 1x or 2x, or the screen (with a game in) */
static void set_view(int m)
{
	if (m != vmode)
		settings_changed = 1;
	vmode = m;
	menu_marks();
	if (m == V_FULL && loaded && dwin < 0) {
		if (set_full()) {
			memset(scr, 0xff, 64 * 342);
			attach();
			full_paused();
			return;
		}
		vmode = m = V_X1;	/* (not had) */
		menu_marks();
	}
	leave_full();
	{
		int w = m == V_X2 ? 2 * GB_W : GB_W, h = m == V_X2 ? 2 * GB_H : GB_H;

		if (w != vw || win < 0) {	/* (a window of the new size: then the old one shut) */
			int old = win;

			win = nug_window(w, h, NUG_REDRAWS | NUG_DIRECT | NUG_NOPOINTER, "GB Emu");
			if (old >= 0)
				nug_close(old);
			vw = w, vh = h;
			title();
		}
	}
	memset(vbuf, 0, sizeof(vbuf));
	attach();
	redraw();
}


/* ---- a game ---- */

static const char *keyscript;		/* (a test's, /tmp/gbkeys: "FRAME:HEX,...") */
static uint8_t *sram;
static int ram_have;
static long frames, drawn_at;
static unsigned long t0, shown_at;
static int behind, resync = 1;

/* (the window says why there's no game -- and to choose another -- or
 * what it's doing: "Loading" and the game's name) */
static void say_in_window(const char *s, const char *name)
{
	if (name) {
		strcpy(ln[0], "Loading");
		strncpy(ln[1], name, 31);
		ln[2][0] = 0;
	} else {
		strncpy(ln[0], s, 31);
		strcpy(ln[1], "Choose another with");
		strcpy(ln[2], "File > Open...");
	}
	if (test) {
		say("gb: ");
		say(s);
		say(name ? name : "");
		say("\n");
	}
	if (!full)
		show_empty();
}

/* g as a cartridge's machine, its save RAM in (a new game, or Reset) */
static int machine(int jit)
{
	int ram = gb_ram_size(bank0);

	if (gb_init(g, bank_get, NULL) < 0)
		return 0;
	g->mus_off = !musskip;
	page_g = g;
	gb_set_pages(g, page_get, pagetab);	/* (the other banks a page at a time) */
	if (jit) {			/* (gb_init cleared it: its place again) */
		gb_jit_init(g);
		if (access("/tmp/gbjitcheck", F_OK) == 0)	/* (a test's: each new block checked) */
			gb_jit_check(g, say);
	}
	if (test)
		g->serial_out = serial_say;
	g->ram_size = ram;
	g->sram = ram ? sram : NULL;
	tables();
	memcpy(g->dth[0], row0, 256);
	memcpy(g->dth[1], row1, 256);
	attach();
	frames = 0, drawn_at = -2, shown_at = 0, resync = 1;
	return 1;
}

static void game_close(void)
{
	if (!loaded)
		return;
	save_write(g);
	loaded = 0;
	paused = 0;
	leave_full();
	title();
	menu_marks();
}

static void game_open(int which)
{
	char nm[32];
	int ram, jit;

	game_close();
	if (which < 0 || which >= nrom)
		return;
	if (vmode == V_FULL)
		set_view(V_FULL);	/* (shown as the window till it's in) */
	shown_name(nm, roms[which]);
	cat(cat(cat(rom_loc, rom_dir), rom_dir[0] == '/' ? "/" : ":"), roms[which]);
	/* (memory, by need: the machine, bank 0 and its save first; then the
	 * translator; then as many banks kept as there's room for) */
	if (!g && !(g = zalloc(sizeof(*g)))) {
		say_in_window("Not enough memory.", NULL);
		return;
	}
	if (!bank0 && !(bank0 = zalloc(0x4000))) {
		say_in_window("Not enough memory.", NULL);
		return;
	}
	say_in_window("Loading ", nm);
	where_open();
	if (!read_part(0, 0x4000, bank0)) {
		say_in_window("Couldn't read it.", NULL);
		return;
	}
	ram = gb_ram_size(bank0);
	if (ram > ram_have) {
		if (sram)
			munmap(sram, ram_have);
		ram_have = 0;
		if (!(sram = zalloc(ram))) {
			say_in_window("No memory for its save.", NULL);
			return;
		}
		ram_have = ram;
	}
	jit = access("/tmp/gbnojit", F_OK) != 0 && gb_jit_init(g) == 0;
	if (jit && access("/tmp/gbjitcheck", F_OK) == 0)	/* (a test's: its room taken
								 * now, before the pages') */
		gb_jit_check(g, say);
	{
		extern void *(*gb_jit_more)(void);

		gb_jit_more = more_room;
	}
	{
		extern int gb_jit_opt_nosp;	/* (a test's: the stack frame's shortcut off) */

		gb_jit_opt_nosp = access("/tmp/gbnosp", F_OK) == 0;
	}	/* (a test's: the interpreter alone) */
	{
		/* (room left for the desktop: its copy of the screen, while a
		 * game has it -- 22 KB -- and the rest it needs; not all of it
		 * banks) */
		void *hole = access("/tmp/gbnohole", F_OK) ? zalloc(24576) : NULL;	/* (a test's: none) */

		/* (16 KB at a time, each four pages: what's left between is the
		 * desktop's and the system's -- taken 4 KB at a time, it all went,
		 * and the desktop stopped) */
		for (nslot = 0; nslot + 4 <= NSLOT; nslot += 4) {
			unsigned char *c = slot[nslot];
			int k;

			if (!c && !(c = zalloc(0x4000)))
				break;
			for (k = 0; k < 4; k++)
				slot[nslot + k] = c + k * 0x1000;
		}
		if (hole)
			munmap(hole, 24576);
		if (test) {		/* (a test's: /tmp/gbpages, fewer pages kept) */
			int fd = open("/tmp/gbpages", O_RDONLY);
			char k[8] = "";

			if (fd >= 0) {
				read(fd, k, 7);
				close(fd);
				if (atoi(k) >= 8 && atoi(k) < nslot)
					nslot = atoi(k) & ~3;
			}
			fd = open("/tmp/gbfloor", O_RDONLY);
			if (fd >= 0) {
				k[0] = 0;
				read(fd, k, 7);
				close(fd);
				if (atoi(k) >= 8)
					page_floor = atoi(k) & ~3;
			}
		}
	}
	if (nslot < 8) {
		say_in_window("Not enough memory.", NULL);
		return;
	}
	slot_reset();
	if (ram)
		memset(sram, 0, ram);
	cur = which;
	if (!machine(jit)) {
		say_in_window("Can't play its kind yet.", NULL);
		return;
	}
	save_load(g);
	loaded = 1;
	paused = 0;
	title();
	menu_marks();
	set_view(vmode);
	if (test)
		say("gb: running\n");
}

static void game_reset(void)
{
	if (!loaded)
		return;
	machine(g->jit != NULL);	/* (its save RAM as it is: a cartridge's own) */
	if (full)
		memset(scr, 0xff, 64 * 342);
	else {
		memset(vbuf, 0, sizeof(vbuf));
		memset(g->scr_line, 1, sizeof(g->scr_line));	/* (all of it, next shown) */
	}
	paused = 0;
	title();
	menu_marks();
	full_paused();
}

static void set_paused(int p)
{
	paused = p;
	resync = 1;
	title();
	menu_marks();
	full_paused();
}

/* one frame of the game, drawn if it's time, and on time */
static void game_frame(void)
{
	static unsigned long fps_at;
	static long fps_frames, shown_n;
	unsigned long now = vbl_count();

	if (resync) {			/* (from a pause, a dialog: from now) */
		t0 = fps_at = now - frames * 1007 / 1000;
		resync = 0;
	}
	g->keys = pad();
	if (keyscript) {		/* (a test's: read once, then each frame a look) */
		static long kfr[32];
		static uint8_t kval[32], kcur;
		static int nk = -1, ki;

		if (nk < 0) {
			const char *p = keyscript, *c;

			for (nk = 0; p && *p && nk < 32; nk++) {
				kfr[nk] = atol(p);
				kval[nk] = (c = strchr(p, ':')) ? strtol(c + 1, NULL, 16) : 0;
				if ((p = strchr(p, ',')))
					p++;
			}
		}
		if (frames == 0)
			ki = 0, kcur = 0;
		while (ki < nk && frames >= kfr[ki])
			kcur = kval[ki++];
		g->keys = kcur;
	}
	/* (drawn: if it's been 4 of our blanks -- 15 a second at most; and
	 * behind the real thing, only one frame in skipn -- View's; or, by
	 * the clock, rate times a second) */
	if (settle) {
		/* (when the picture's come to rest: the frame before changed
		 * nothing of what's waiting to be shown -- a menu's mark moved,
		 * a letter written; scrolling, when the map's on a tile's edge
		 * -- it steps tile by tile, never caught between two; else, as
		 * it goes on changing, twice a second) */
		static uint8_t sx, sy;
		unsigned long since = now - shown_at;
		uint8_t x = g->io[0x43], y = g->io[0x42];

		if (!g->fb_valid)	/* (the view's changed: all of it) */
			g->draw = 1;
		else if (!g->vdirty)
			g->draw = 0;
		else if (x != sx || y != sy)
			g->draw = (!((x | y) & 7) && since >= 6) || since >= 90;
		else if (g->vdirty == 2)
			g->draw = since >= 4;
		else
			g->draw = since >= 30;
		if (g->draw)
			sx = x, sy = y;
		if (g->vdirty)		/* (2: from before this frame -- the machine's
					 * writes make it 1) */
			g->vdirty = 2;
	} else if (rate)
		g->draw = now - shown_at >= (unsigned long)(60 / rate);
	else
		g->draw = now - shown_at >= 4 && (!behind || frames - drawn_at >= skipn - 1);
	{
		uint8_t polls = g->p1_polls;
		/* (the screen ours: the blanks only counted while the frame's
		 * run -- the kernel's ints.c, "NQT1" then its flag, after the
		 * mouse's totals; none of its work each blank, 2 ms of 16) */
		static int noq = -1;	/* (a test's: /tmp/gbnoquiet, not) */
		int i, quiet;

		if (noq < 0)
			noq = test && access("/tmp/gbnoquiet", F_OK) == 0;
		quiet = full && !noq && vblp && vblp[7] == 0x4E515431;

		if (quiet)
			vblp[8] = 1;
		gb_frame(g);
		if (quiet)
			vblp[8] = 0;
		if (polls != g->p1_polls)	/* (it looked: the latched ones a frame nearer let go) */
			for (i = 0; i < 8; i++)
				if (latch[i])
					latch[i]--;
	}
	frames++;
	fps_frames++;
	if (test && g->jit) {		/* (a test's: /tmp/gbretrans, all made again each frame
					 * -- to see the making's own cost) */
		static int rt = -1;

		if (rt < 0)
			rt = access("/tmp/gbretrans", F_OK) == 0;
		if (rt)
			gb_jit_init(g);
	}
	if (g->draw) {
		shown_at = now;
		drawn_at = frames;
		shown_n++;
		if (!full && g->scr_dirty)	/* (lines drawn: the window's picture shown) */
			show(0);
		g->scr_dirty = 0;
	}
	/* (behind the real thing's time: from here on, not caught up -- a
	 * slow moment, then the game raced; ahead of it: wait) */
	behind = (long)(vbl_count() - t0) > frames * 1007 / 1000 + 2;
	if (behind)
		t0 = vbl_count() - frames * 1007 / 1000;
	while ((long)(frames * 1007 / 1000) > (long)(vbl_count() - t0))
		if (vblp && full)
			;
		else		/* (in the window: the desktop's time meanwhile) */
			ioctl(fbfd, MACPLUSFB_WAITVBL, vbl_count());
	if (test) {			/* (a test's benchmark: frames 600 to 2400, the same each
					 * run -- the keys by frame -- timed in blanks) */
		static unsigned long b0, bv0, bt0;
		static long bm0, bb0, bf0;
		long made, fl, used;
		extern volatile unsigned long *gb_jit_clock;
		extern unsigned long gb_jit_tvbls;

		gb_jit_clock = vblp;
		gb_jit_stats(g, &made, &fl, &used);
		if (frames == 600) {
			b0 = vbl_count(), bv0 = bank_vbls, bm0 = bank_misses, bb0 = made, bf0 = fl;
			bt0 = gb_jit_tvbls;
		}
		if (frames == 2400) {
			char m[160], *p = m;

			p = num(cat(p, "gbbench 1800 frames "), (long)(vbl_count() - b0));
			p = num(cat(p, " blanks; banks read "), bank_misses - bm0);
			p = num(cat(p, " in "), (long)(bank_vbls - bv0));
			p = num(cat(p, " blanks; blocks made "), made - bb0);
			p = num(cat(p, ", code thrown away "), fl - bf0);
			p = num(cat(p, " times; translating "), (long)(gb_jit_tvbls - bt0));
			p = num(cat(p, " blanks; timer skipped "), g->tim_skip);
			cat(p, "\n");
			say(m);
		}
	}
	if (test && vbl_count() - fps_at >= 120) {	/* (every 2 s: the frames a second) */
		char b[200], *p = b;		/* (room: the line has grown) */
		long f10 = fps_frames * 6015 / ((long)(vbl_count() - fps_at) * 10), made, fl, used;
		extern long gb_lines;

		{			/* (a test's: /tmp/gbhot N, the times a block's come
					 * to before it's made) */
			static int hot_read;
			extern int gb_jit_hot;

			if (!hot_read) {
				int fd = open("/tmp/gbhot", O_RDONLY);
				char t[8];
				int k;

				hot_read = 1;
				if (fd >= 0) {
					if ((k = read(fd, t, 7)) > 0)
						t[k] = 0, gb_jit_hot = atoi(t);
					close(fd);
				}
			}
		}
		p = cat(p, "gbfps ");	/* (frames a second, to a tenth) */
		p = num(p, f10 / 10);
		p = cat(p, ".");
		p = num(p, f10 % 10);
		p = num(cat(p, " shown "), shown_n);
		p = num(cat(p, " misses "), bank_misses);
		gb_jit_stats(g, &made, &fl, &used);
		p = num(cat(p, " blocks "), made);
		p = num(cat(p, " flushes "), fl);
		p = num(cat(p, " used "), used);
		p = num(cat(p, " lines "), gb_lines);
		p = num(cat(p, " slots "), nslot / 4);	/* (as banks: 4 pages each) */
		{
			extern long gb_jit_deopts;
			extern long gb_jit_exits[4];

			p = num(cat(p, " deopts "), gb_jit_deopts);
			p = num(cat(p, " ex "), gb_jit_exits[0]);
			p = num(cat(p, " "), gb_jit_exits[1]);
			p = num(cat(p, " "), gb_jit_exits[2]);
			gb_jit_exits[0] = gb_jit_exits[1] = gb_jit_exits[2] = 0;
		}
		{
			extern long gb_jit_cold;

			p = num(cat(p, " cold "), gb_jit_cold);
		}
		cat(p, "\n");
		say(b);
		{			/* (a test's: the code's map, once, when the system's been
					 * up /tmp/gbmapat's seconds) */
			static int at = -1;
			char u[24] = "";
			int fd;

			if (at < 0) {
				at = 0;
				if ((fd = open("/tmp/gbmapat", O_RDONLY)) >= 0) {
					read(fd, u, sizeof(u) - 1);
					close(fd);
					at = atoi(u);
				}
			}
			if (at > 0 && (fd = open("/proc/uptime", O_RDONLY)) >= 0) {
				read(fd, u, sizeof(u) - 1);
				close(fd);
				if (atoi(u) >= at) {
					at = 0;
					gb_jit_map(g, say);
					say("jmap end\n");
				}
			}
		}
		fps_at = vbl_count();
		fps_frames = 0;
	}
}


/* ---- dialogs: Open, Keys ---- */

enum { D_OPEN, D_KEYS };
#define DW	260
#define NL	9		/* (Open's rows) */
#define LY	12
#define LH	14
static int dsel, dtop;

/* (the dialog's height: its list, a line of help under it, the buttons) */
static int dh(void) { return (dkind == D_OPEN ? LY + NL * LH : LY + 8 * 16) + 8 + nug_font_h(NUG_SYSTEM) + 12 + 32; }
static int bx(int i) { return i == 0 ? DW - 16 - 80 : DW - 16 - 80 - 12 - 80; }	/* (OK, the other) */
static int by(void) { return dh() - 32; }

static void dbutton(int i, const char *t, int def)
{
	int x = bx(i), w = 80, fh = nug_font_h(NUG_SYSTEM), y = by();

	nug_fill(dwin, x, y, x + w, y + 20, NUG_WHITE);
	nug_frame(dwin, x, y, x + w, y + 20);
	if (def) {
		nug_frame(dwin, x - 2, y - 2, x + w + 2, y + 22);
		nug_frame(dwin, x - 3, y - 3, x + w + 3, y + 23);
	}
	nug_text(dwin, x + (w - nug_text_w(NUG_SYSTEM, t, strlen(t))) / 2, y + (20 - fh) / 2,
		 NUG_SYSTEM, NUG_TEXT_BLACK, t, strlen(t));
}

static void dtext(int x, int y, const char *s, int white)
{
	nug_text(dwin, x, y, NUG_SYSTEM, white ? NUG_TEXT_WHITE : NUG_TEXT_BLACK, s, strlen(s));
}

/* Open's row i (on: chosen) */
static void drow(int i)
{
	int y = LY + 1 + (i - dtop) * LH, fh = nug_font_h(NUG_SYSTEM);
	char t[32];

	if (i < dtop || i >= dtop + NL)
		return;
	nug_fill(dwin, 17, y, DW - 17, y + LH, i == dsel ? NUG_BLACK : NUG_WHITE);
	if (i < nrom) {
		shown_name(t, roms[i]);
		dtext(24, y + (LH - fh) / 2, t, i == dsel);
	}
}

/* Keys' row i */
static void krow(int i)
{
	int y = LY + 1 + i * 16, fh = nug_font_h(NUG_SYSTEM);
	const char *k = kwait == i ? "(press a key)" : key_name(kmap[i]);

	nug_fill(dwin, 17, y, DW - 17, y + 16, kwait == i ? NUG_BLACK : NUG_WHITE);
	dtext(24, y + (16 - fh) / 2, bname[i], kwait == i);
	dtext(120, y + (16 - fh) / 2, k, kwait == i);
}

static void ddraw(void)
{
	int i, fh = nug_font_h(NUG_SYSTEM);

	nug_fill(dwin, 0, 0, DW, dh(), NUG_WHITE);
	if (dkind == D_OPEN) {
		nug_frame(dwin, 16, LY, DW - 16, LY + NL * LH + 2);
		for (i = dtop; i < dtop + NL; i++)
			drow(i);
		if (!nrom) {
			dtext(24, LY + 4, "No games: put Game Boy ROMs", 0);
			if (home_mounted()) {
				dtext(24, LY + 4 + fh + 2, "(.gb) in /root/emu/roms/gb", 0);
				dtext(24, LY + 4 + 2 * (fh + 2), "or Games:ROMs on the HD.", 0);
			} else {
				dtext(24, LY + 4 + fh + 2, "(.gb) in Games, folder ROMs", 0);
				dtext(24, LY + 4 + 2 * (fh + 2), "on the hard disk.", 0);
			}
		}
		if (nrom > NL)
			dtext(16, LY + NL * LH + 6, "Up, Down: more", 0);
		dbutton(0, "Open", 1);
		dbutton(1, "Cancel", 0);
	} else {
		nug_frame(dwin, 16, LY, DW - 16, LY + 8 * 16 + 2);
		for (i = 0; i < 8; i++)
			krow(i);
		dtext(16, LY + 8 * 16 + 6, "Click one, then press its key.", 0);
		dbutton(0, "OK", 1);
		dbutton(1, "Defaults", 0);
	}
	nug_show();
}

static void dialog(int kind)
{
	if (dwin >= 0)
		return;
	if (full)			/* (dialogs are the desktop's: the window first) */
		set_view(V_X1);
	dkind = kind;
	kwait = -1;
	if (kind == D_OPEN) {
		list_roms();
		dsel = cur >= 0 && cur < nrom ? cur : nrom ? 0 : -1;
		dtop = dsel > NL - 1 ? dsel - NL + 1 : 0;
	}
	dwin = nug_window(DW, dh(), NUG_REDRAWS | NUG_DIRECT, kind == D_OPEN ? "Open" : "Keys");
	if (dwin >= 0)
		ddraw();
}

static void dclose(void)
{
	if (dwin >= 0)
		nug_close(dwin);
	dwin = -1;
	kwait = -1;
	resync = 1;
}

static void dmove(int to)
{
	int old = dsel;

	if (to < 0 || to >= nrom)
		return;
	dsel = to;
	if (dsel < dtop || dsel >= dtop + NL) {
		dtop = dsel < dtop ? dsel : dsel - NL + 1;
		ddraw();
		return;
	}
	drow(old);
	drow(dsel);
	nug_show();
}

static void dok(void)
{
	int which = dsel;

	if (dkind == D_KEYS) {
		dclose();
		return;
	}
	dclose();
	if (which >= 0 && nrom)
		game_open(which);
}

static void dclick(int x, int y, int clicks)
{
	int i;

	if (y >= by() && y < by() + 20) {
		if (x >= bx(0) && x < bx(0) + 80)
			dok();
		else if (x >= bx(1) && x < bx(1) + 80) {
			if (dkind == D_OPEN)
				dclose();
			else {
				memcpy(kmap, kdef, sizeof(kmap));
				settings_changed = 1;
				kwait = -1;
				ddraw();
			}
		}
		return;
	}
	if (dkind == D_OPEN) {
		i = dtop + (y - LY - 1) / LH;
		if (y > LY && i < dtop + NL && i < nrom) {
			dmove(i);
			if (clicks >= 2)
				dok();
		}
		return;
	}
	i = (y - LY - 1) / 16;
	if (y > LY && i < 8) {
		int old = kwait;

		kwait = old == i ? -1 : i;
		if (old >= 0)
			krow(old);
		krow(i);
		nug_show();
	}
}

/* (Keys: the key pressed for the button waiting) */
static void dkey_raw(int k)
{
	int i, b = kwait;

	if (b < 0)
		return;
	kwait = -1;
	if (k != KEY_ESC && k != KEY_LEFTCTRL && k != KEY_RIGHTCTRL) {
		for (i = 0; i < 8; i++)		/* (another's key already: theirs swapped) */
			if (i != b && kmap[i] == k)
				kmap[i] = kmap[b];
		kmap[b] = k;
		settings_changed = 1;
	}
	ddraw();
}

/* (a key typed in a dialog: the desktop's) */
static void dkey(const struct nug_event *e)
{
	if (e->key[0] == 033 && e->n >= 3 && e->key[1] == '[') {
		if (dkind == D_OPEN && e->key[2] == 'A')
			dmove(dsel - 1);
		if (dkind == D_OPEN && e->key[2] == 'B')
			dmove(dsel + 1);
		return;
	}
	if (dkind == D_OPEN && (e->key[0] == 'w' || e->key[0] == 'W'))
		dmove(dsel - 1);
	else if (dkind == D_OPEN && (e->key[0] == 's' || e->key[0] == 'S'))
		dmove(dsel + 1);
	else if (e->key[0] == '\r')
		dok();
	else if (e->key[0] == 033)
		dclose();
}


/* ---- the app ---- */

static int quit;

static void command(int id)
{
	switch (id) {
	case M_OPEN:
		dialog(D_OPEN);
		break;
	case M_PAUSE:
		if (loaded)
			set_paused(!paused);
		break;
	case M_RESET:
		game_reset();
		break;
	case M_MUSIC:
		musskip = !musskip;
		g->mus_off = !musskip;
		if (!musskip)
			g->tim_skip = 0;
		settings_changed = 1;
		menu_marks();
		break;
	case M_KEYS:
		dialog(D_KEYS);
		break;
	case M_X1: case M_X2: case M_FULL:
		set_view(id == M_X1 ? V_X1 : id == M_X2 ? V_X2 : V_FULL);
		break;
	case M_SKIP2: case M_SKIP3: case M_SKIP6: case M_SKIP12:
		skipn = id == M_SKIP2 ? 2 : id == M_SKIP3 ? 3 : id == M_SKIP6 ? 6 : 12;
		rate = 0;
		settle = 0;
		settings_changed = 1;
		menu_marks();
		break;
	case M_SETTLE:
		settle = 1;
		settings_changed = 1;
		menu_marks();
		break;
	case M_RATE5: case M_RATE2: case M_RATE1:
		rate = id == M_RATE5 ? 5 : id == M_RATE2 ? 2 : 1;
		settle = 0;
		settings_changed = 1;
		menu_marks();
		break;
	}
}

static void events(void)
{
	struct nug_event e;
	int n;

	while ((n = nug_event(&e, 0)) > 0)
		switch (e.type) {
		case NUG_MENU:
			command(e.x);
			break;
		case NUG_CLOSED:
			if (dwin >= 0 && e.win == dwin) {
				dwin = -1;
				kwait = -1;
				resync = 1;
			} else if (e.win == win)
				quit = 1;
			break;
		case NUG_EXPOSE:
			if (dwin >= 0 && e.win == dwin)
				ddraw();
			else if (e.win == win)
				redraw();
			break;
		case NUG_DOWN:
			if (dwin >= 0 && e.win == dwin)
				dclick(e.x, e.y, e.clicks);
			break;
		case NUG_KEY:
			if (dwin >= 0 && e.win == dwin && e.n)
				dkey(&e);
			break;
		}
	if (n < 0)
		quit = 1;
}

/* the keyboard's own (ours: the window in front, or full screen) */
static void keys(void)
{
	int k = keys_read();

	if (!k)
		return;
	if (dwin >= 0) {		/* (Keys, waiting for one) */
		dkey_raw(k);
		return;
	}
	if (CMD_HELD) {			/* (the menus' Command-keys: the desktop doesn't see them) */
		switch (k) {
		case KEY_Q: case KEY_W: quit = 1; break;
		case KEY_O: command(M_OPEN); break;
		case KEY_P: command(M_PAUSE); break;
		case KEY_R: command(M_RESET); break;
		case KEY_1: command(M_X1); break;
		case KEY_2: command(M_X2); break;
		case KEY_F: command(M_FULL); break;
		}
		return;
	}
	if (full && (k == KEY_ESC || (k == KEY_GRAVE && OPT_HELD)))	/* (Option-~, Escape: the window) */
		set_view(V_X1);
}

/*
 * Game mode while a game runs in the window too, as full screen has it
 * (the SDK's, then): the system's tick half as often -- some 5% more of
 * the machine. It also sends the mouse's moves on a fourth as often; GB
 * Emu doesn't use them (a mouse game in a window would want it off). Off
 * while paused, a dialog's up, the window's behind.
 */
static void game_mode_set(int on)
{
	if (on != gmode && fbfd >= 0) {
		ioctl(fbfd, MACPLUSFB_GAME, on);
		gmode = on;
	}
}

/* nothing to run: wait a while for the desktop, or a key */
static void idle(void)
{
	fd_set rd;
	struct timeval tv = { 0, 100000 };
	int top = nug_fd();

	FD_ZERO(&rd);
	FD_SET(top, &rd);
	if (kfd >= 0 && grabbed) {
		FD_SET(kfd, &rd);
		if (kfd > top)
			top = kfd;
	}
	select(top + 1, &rd, NULL, NULL, &tv);
	resync = 1;
}

int main(void)
{
	int fd;
	unsigned long a = 0;

	test = access("/tmp/gbtest", F_OK) == 0;
	if (test)
		say("gb: start\n");
	if (nug_init() < 0)
		return 1;
	nug_help("GB Emu",
		 "Game Boy games, from the ROMs folder in the hard disk's Games.\n\n"
		 "File > Open... (Command-O): choose a game.\n"
		 "W, A, S, D (or the arrows): the pad.  X: A.  Z: B.\n"
		 "Return: Start.  Tab: Select.  (Machine > Keys...: others.)\n"
		 "Command-P: pause.  Command-R: reset.\n"
		 "View: a window, 1x or 2x (Command-1, Command-2), or the\n"
		 "full screen (Command-F; Option-~ or Escape: back).\n"
		 "Draw 1 Frame in 2, 3, 6 or 12: when the game can't\n"
		 "keep up, fewer frames drawn -- choppier, but the game\n"
		 "runs faster.  Draw 5, 2 or 1 Times a Second (2 to\n"
		 "start): by the clock instead -- as smooth as you\n"
		 "choose, however slow the game.\n\n"
		 "A game's save is kept beside it: NAME.sav, written when\n"
		 "you leave the game.");
	menus();
	fbfd = open("/dev/fb0", O_RDWR);
	if (fbfd >= 0 && ioctl(fbfd, MACPLUSFB_VBLADDR, &a) == 0 && a)
		vblp = (volatile unsigned long *)a;
	kfd = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
	if (!test)
		settings_load();
	/* a test's (MAME's, no keyboard): /tmp/gbtest the cartridge's number
	 * (1 the first), /tmp/gbkeys its keys by frame, /tmp/gbfull or
	 * /tmp/gbx2 the view */
	if ((fd = open("/tmp/gbtest", O_RDONLY)) >= 0) {
		char b[8] = "";

		read(fd, b, sizeof(b) - 1);
		close(fd);
		test = atoi(b) > 0 ? atoi(b) : 1;
		if (access("/tmp/gbjitcheck", F_OK) == 0) {	/* (its room, first) */
			extern void gb_jit_check_room(void);

			gb_jit_check_room();
		}
		vmode = access("/tmp/gbfull", F_OK) == 0 ? V_FULL : access("/tmp/gbx2", F_OK) == 0 ? V_X2 : V_X1;
		if ((fd = open("/tmp/gbskip", O_RDONLY)) >= 0) {	/* (1 frame drawn in this many) */
			char k[4] = "";

			read(fd, k, 3);
			close(fd);
			skipn = atoi(k) > 1 ? atoi(k) : 3;
			settle = 0;
		}
		if ((fd = open("/tmp/gbrate", O_RDONLY)) >= 0) {	/* (drawn this many a second) */
			char k[8] = "";

			read(fd, k, 7);
			close(fd);
			rate = atoi(k) > 0 && atoi(k) <= 15 ? atoi(k) : 0;
			settle = 0;
		}
		if (access("/tmp/gbnomus", F_OK) == 0)	/* (the music's code run) */
			musskip = 0;
		if ((fd = open("/tmp/gbkeys", O_RDONLY)) >= 0) {
			static char ks[200];

			read(fd, ks, sizeof(ks) - 1);
			close(fd);
			keyscript = ks;
		}
	}
	{
		int m = vmode;

		vmode = m == V_X2 ? V_X2 : V_X1;
		set_view(vmode);	/* (the window first: full screen once a game's in) */
		vmode = m;
		menu_marks();
	}
	if (win < 0) {
		if (test)
			say("gb: no window\n");
		return 1;
	}
	if (test) {
		list_roms();
		game_open(test - 1 < nrom ? test - 1 : 0);
		if (access("/tmp/gbkdlg", F_OK) == 0)	/* (a test's: the Keys dialog, to see) */
			dialog(D_KEYS);
	} else
		dialog(D_OPEN);
	while (!quit) {
		events();
		keys();
		if (quit)
			break;
		if (loaded && !paused && dwin < 0 && (full || nug_direct(win))) {
			game_mode_set(1);
			game_frame();
		} else {
			game_mode_set(0);
			idle();
		}
	}
	game_mode_set(0);
	game_close();
	settings_save();
	leave_full();
	return 0;
}
