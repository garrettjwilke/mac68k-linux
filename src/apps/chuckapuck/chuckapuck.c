/*
 * Chuck-a Puck: air hockey against the computer, for the desktop
 * (nugapp.h): an app of its own, which on the Lisa lives in the ProFile's
 * Games folder.
 *
 * The table is seen from your end, in perspective: your paddle in the near
 * half, the opponent's in the far half (the same paddle, but yours inverts
 * what's under it, its black the table's lines in white), a goal in the
 * middle of each end. Your paddle follows the mouse, and how fast it's
 * moving when it meets the puck is how hard the puck goes. First to 7.
 * P (or Escape) pauses, N starts again, F shows the frames a second, A
 * has the computer play your paddle too, Command-Q and -W close.
 *
 * The game is a flat table, TW by TL units, in 1/256 units for the
 * physics; drawing goes through tables made once (each depth's screen row
 * and scale), so placing a thing is a few short multiplies. Each frame
 * only the boxes the things moved through are drawn again, straight on
 * the screen: the table's lines back, then each thing's picture made as
 * the game opens (thing_direct, group_direct; a bitmap made and sent,
 * render, when the screen's not had). The frame loop -- the clock, the
 * screen drawn on directly, the mouse read here in play -- is Bricks's
 * (bricks.c).
 */
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <sched.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <linux/fb.h>
#include "nugapp.h"

#define FRAME	40			/* ms a frame (the Lisa's tick) */
#define STEP	16			/* ms a physics step (a power of 2: shifts) --
					 * a frame's, at 60 a second: 8, two a frame,
					 * were a quarter of the real Plus's time */
#define STEP_SH	4
#define WIN_AT	7			/* the points that win */

/* the table, in units: x -TW/2..TW/2 across, y 0 (your end) to TL */
#define TW	400
#define TL	720
#define GOAL	70			/* a goal's half-width */
#define PUCK_R	16
#define PAD_R	32			/* (a sixth of the table across) */

static int win, fh;
static int ww, wh, fy;			/* the window, the status line's foot */
static int cx, yn, yf, hn, hf;		/* the table's middle, near and far rows, half-widths */

/* each depth (0..TL): its screen row, and x's scale (1/256 pixel a unit) */
static short row_z[TL + 1], xm_z[TL + 1];
/* each screen row: its depth (for the mouse), and the table's edges */
#define MAXH	400
static short z_row[MAXH], edge_l[MAXH], edge_r[MAXH];
static int yc;				/* the middle line's row */

/* 16 * 256 / (ry + 1): row dy's place in circ, by a multiply (a 68000's
 * divide is a library call, a few hundred cycles, and this was one a row) */
#define MAXRY	64
static unsigned short inv_ry[MAXRY];

/* ---- the game's state ---- */

struct thing {
	long x, y;			/* 1/256 unit */
	long vx, vy;			/* 1/256 unit a ms */
	int r;				/* radius, units */
	int kind;			/* 0 the puck, 1 yours, 2 theirs */
	int bx0, by0, bx1, by1;		/* (the box drawn; bx0 < 0: none) */
	int sx, sy, rx, ry;		/* (this frame: its middle, its half-sizes) */
	int h, krx, kry, kh;		/* (and its heights: the puck's side or a paddle's
					 * base; a paddle's knob's half-sizes and height) */
	int nx0, ny0, nx1, ny1;		/* (this frame's box) */
	long px, py;			/* (where it was when those were worked out:
					 * still there, they stand) */
	int placed;
};
static struct thing puck, you, them;
static long you_tx, you_ty;		/* where the mouse puts your paddle */
static int you_score, them_score;
static int running, paused, over, started;
static long point_t;			/* (a goal: the next serve then) */
static int point_to;			/* (who served next: 1 you, 2 them) */
static const char *said;		/* (the status line's message) */

/* the opponent: their speed (1/256 unit a ms), reaction (ms), aim error (units) */
static const char *them_name = "Gus";
static int them_speed = 150, them_react = 150, them_err = 24;
static long them_tx, them_ty, them_t;

static int show_fps, fps, frames;
/* (F's numbers too, a second's: frames something was drawn in, the mouse's
 * moves, the ms each such frame's drawing took) */
static int f_drawn, f_moves, f_ms, n_drawn, n_moves, n_rend;
static long t_draw;
/* (F, what each second went to, ms: drawing, the wait for the blank, the
 * physics, the events -- the mouse; f_ the last second's) */
static long t_spin, t_phys, t_ev;
static int f_draw, f_spin, f_phys, f_ev;
static int n_expose, f_expose, f_irq, f_irq2;	/* (exposures; the SCC's interrupts: the
					 * mouse's fast, the rest -- the kernel's, after
					 * the blanks' count) */
static int beam_sys(void);
static volatile unsigned long *vblp;

/* (for those: the time, in the VIA timer's ticks (783,360 a second) -- its
 * counter's high byte, 256 ticks, no system call (the kernel's beam, at
 * some 8 rows each, cost the game 5 ms a frame on the Plus, F on). It
 * runs down and reloads from its latch (the tick's period); between two
 * looks, as many reloads as the blanks gone by say. F on only) */
#define VIA_T1H		(*(volatile unsigned char *)(0xEFE1FE + (5 << 9)))
#define VIA_T1LL	(*(volatile unsigned char *)(0xEFE1FE + (6 << 9)))
#define VIA_T1LH	(*(volatile unsigned char *)(0xEFE1FE + (7 << 9)))
static long tm(void)
{
	static unsigned long v0;
	static unsigned int t0;
	static long acc;
	static unsigned int lat;
	unsigned long v;
	unsigned int now;
	long d;

	if (!show_fps || !vblp)
		return 0;
	v = *vblp;
	now = VIA_T1H << 8;
	if (v != v0 || !lat)			/* (a VIA read's slow: the latch once a blank) */
		lat = (VIA_T1LH << 8 | VIA_T1LL) + 2;
	d = now <= t0 ? (long)(t0 - now) : (long)(t0 + lat - now);
	if (v - v0 > 1) {			/* (reloads missed: the blanks' 13024 ticks
						 * each say how many) */
		long e = (long)(v - v0) * 13024;

		while (e > d + (long)(lat >> 1))
			d += lat;
	}
	if (v0)
		acc += d;
	v0 = v, t0 = now;
	return acc;
}

/* (ticks to ms) */
static int rows_ms(long r)
{
	return (int)(r / 783);
}
static int in_flight;			/* (through the desktop: a frame not yet drawn) */
static long flight_t;	/* (F: the time in each, a second) */
static int demo;			/* (A: it plays your paddle too) */
static long demo_t;
static long fps_t;

/* 16 by 16 bits, by the 68000's own instructions (gcc -Os calls a
 * library's 32-bit multiply for an int's, ~200 cycles, even when both are
 * small) */
static inline unsigned long mulu16(unsigned short a, unsigned short b)
{
	unsigned long r = a;

	__asm__("mulu.w %1,%0" : "+d" (r) : "dm" (b));
	return r;
}

static inline long muls16(short a, short b)
{
	long r = a;

	__asm__("muls.w %1,%0" : "+d" (r) : "dm" (b));
	return r;
}

/*
 * The time. On the Plus, from the screen's blanks (macplusfb's count, read
 * where the kernel keeps it: 16.6 ms each): the system's clock moves only
 * a tick at a time, 40 ms -- a frame between ticks saw no time pass, the
 * paddle not moved though the mouse had, then 40 ms at once: everything in
 * jumps, 25 a second, whatever the frames. Elsewhere (the Lisa), the
 * clock.
 */
#define MACPLUSFB_VBLADDR	_IOR('F', 0x95, unsigned long)
static volatile unsigned long *vblp;
static unsigned long vbl0;

static int fbfd = -1;
static unsigned long fb_base;		/* (the screen's first byte) */

static void clock_open(void)
{
	unsigned long a = 0;
	struct fb_fix_screeninfo fix;

	fbfd = open("/dev/fb0", O_RDWR);
	if (fbfd >= 0 && ioctl(fbfd, MACPLUSFB_VBLADDR, &a) == 0 && a) {
		vblp = (volatile unsigned long *)a;
		vbl0 = *vblp & 0x7fffffff;
	}
	if (fbfd >= 0 && ioctl(fbfd, FBIOGET_FSCREENINFO, &fix) == 0)
		fb_base = fix.smem_start;
}

/*
 * The beam: the Plus shows the screen top to bottom, 60 times a second,
 * as it's being drawn on -- a thing drawn while the beam goes over it is
 * seen half where it was, half where it is (torn), for a frame. So what's
 * drawn on the screen itself is drawn where the beam isn't: before it
 * gets there, or behind it (macplusfb's MACPLUSFB_BEAM says where it is,
 * to some 7 rows). Not had (the Lisa; the single disk's kernel): drawn
 * at once, as before.
 */
#define MACPLUSFB_BEAM		_IOR('F', 0x96, int)
static int beam_ok = 1;
static int row_cost = 256;		/* (beam rows a row of ours takes to draw, 8.8:
					 * measured as it's drawn) */

static int beam_sys(void)
{
	int r;

	if (fbfd < 0 || !beam_ok || !fb_base || ioctl(fbfd, MACPLUSFB_BEAM, &r) != 0) {
		beam_ok = 0;
		return -1000;
	}
	return r;
}

/*
 * The beam without asking the kernel (a system call: some 8 rows of the
 * beam's own time, three a tile drawn -- a quarter of a frame): from the
 * VIA's timer, as the kernel works it out, but from the blank this frame
 * was drawn after (bl_mark: the main loop saw the blank's count change
 * and noted the timer then) -- its counter's high byte read (the low
 * byte's read clears its interrupt), 256 ticks, some 7 rows. Where the
 * beam was at that moment, worked out against the kernel's each 32nd
 * frame (bl_off). In that frame only (the blanks' count moved on: the
 * kernel's).
 */
#define VIA_REG(n)	(*(volatile unsigned char *)(0xEFE1FE + ((n) << 9)))
static unsigned long bl_v;		/* (the blank the mark's from) */
static unsigned int bl_t1;		/* (the timer then, high byte) */
static int bl_off = -1000, bl_n;	/* (the beam's row at the mark) */

static unsigned int bl_since(void)	/* (rows since the mark) */
{
	unsigned int now = VIA_REG(5) << 8, lat = VIA_REG(7) << 8 | VIA_REG(6), e;

	e = now <= bl_t1 ? bl_t1 - now : bl_t1 + lat + 2 - now;	/* (the counter reloaded) */
	return mulu16(e, 1862) >> 16;	/* (35.2 ticks a row) */
}

static void bl_mark(unsigned long v)
{
	bl_v = v;
	bl_t1 = VIA_REG(5) << 8;
	if (bl_off == -1000 || !(++bl_n & 31)) {
		int b = beam_sys();

		if (b == -1000)
			return;
		b -= bl_since();
		bl_off = bl_off == -1000 ? b : (bl_off * 3 + b) >> 2;
	}
}

static int beam(void)
{
	if (bl_off != -1000 && vblp) {	/* (past the frame: the next one's, as the
					 * kernel's -- a frame that ran over asked
					 * it each look, and ran further over) */
		int r = bl_off + bl_since();

		while (r >= 342)
			r -= 370;
		return r;
	}
	return beam_sys();
}

/* the screen's rows a to c - 1 about to be drawn: first, the beam out of
 * the way -- it's past them; or it won't get to them before they're done;
 * or (drawn no faster than it goes) it's already started down them, ahead */
static void beam_clear(int a, int c)
{
	int b, d, n;

	if (!beam_ok || a >= c)
		return;
	d = ((c - a) * row_cost >> 8) + 2;
	for (n = 0; n < 3000; n++) {	/* (a look's a few VIA reads now, not a system call) */
		if ((b = beam()) == -1000)
			return;
		if (b >= c + 8 || b + d + 8 <= a || (row_cost >= 256 && b >= a + 8 && b < 342))
			return;
	}
}

/* (rows drawn from beam b0 to now: how long a row takes, kept) */
static void beam_took(int b0, int rows)
{
	static unsigned char n;
	int b1;

	if (++n & 7)			/* (each 8th: a divide, a library call) */
		return;
	b1 = beam();
	if (b0 > -1000 && b1 > b0 && rows > 4) {
		int c = ((b1 - b0) << 8) / rows;

		row_cost = (row_cost * 3 + c) >> 2;
	}
}

static int classic;			/* (C: your paddle a square that inverts what's under it,
					 * as Shufflepuck's) */

/* (bits x0 to x1 - 1 of a row inverted) */
static void invert_bits(unsigned char *row, int x0, int x1)
{
	int b0, b1, i;
	unsigned char m0, m1;

	if (x1 <= x0)
		return;
	b0 = x0 >> 3, b1 = (x1 - 1) >> 3;
	m0 = 0xff >> (x0 & 7), m1 = 0xff << (7 - ((x1 - 1) & 7));
	if (b0 == b1) {
		row[b0] ^= m0 & m1;
		return;
	}
	row[b0] ^= m0;
	for (i = b0 + 1; i < b1; i++)
		row[i] ^= 0xff;
	row[b1] ^= m1;
}

static long now_ms(void)
{
	struct timespec t;

	if (vblp)
	{
		unsigned long b = (*vblp & 0x7fffffff) - vbl0;	/* (blanks, each 133/8 ms:
								 * shifts, not a multiply --
								 * a library call) */

		return (long)((b << 7) + (b << 2) + b) >> 3;
	}
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

/* ---- the table's picture ---- */

static void make_tables(void)
{
	/* s(z): the scale at depth z, 256 near, hf/hn far: 1 / (1 + a z / TL) */
	long a = (long)hn * 256 / hf - 256;	/* (a, 1/256) */
	long s_far = 256L * 256 / (256 + a);
	int z, y;

	for (z = 0; z <= TL; z++) {
		long s = 256L * 256 * TL / (256L * TL + a * z);

		row_z[z] = yn - (int)((long)(yn - yf) * (256 - s) / (256 - s_far));
		xm_z[z] = (int)(s * hn * 256 / ((TW / 2) * 256L));
	}
	for (y = 0; y < MAXH; y++)
		z_row[y] = -1, edge_l[y] = edge_r[y] = -1;
	for (z = TL; z >= 0; z--) {		/* (far to near: a row's nearest depth) */
		y = row_z[z];
		if (y >= 0 && y < MAXH) {
			int hw = (TW / 2) * xm_z[z] >> 8;

			z_row[y] = z;
			edge_l[y] = cx - hw - 2;
			edge_r[y] = cx + hw + 2;
		}
	}
	/* (rows a depth skipped: the one below's) */
	for (y = yn - 1; y >= yf; y--)
		if (z_row[y] < 0)
			z_row[y] = z_row[y + 1], edge_l[y] = edge_l[y + 1], edge_r[y] = edge_r[y + 1];
	yc = row_z[TL / 2];
	for (y = 0; y < MAXRY; y++)
		inv_ry[y] = 16 * 256 / (y + 1);
}

/*
 * Drawing: what changed is made in a bitmap -- white, the table's lines,
 * the things far to near -- and sent at once (nug_bits): no flicker, and
 * one copy where a row at a time took a few fills a row. A tile at a time,
 * TILE_W by TILE_H; lined up with the screen's bytes when drawn on directly
 * (a row a memcpy then).
 */
#define TILE_W	384
#define TILE_H	96
static unsigned short *tilebuf;	/* ([TILE_H * TILE_W / 16], allocated: see bg) */
static int t_x0, t_y0, t_w, t_h, t_stride;	/* (the tile: where, a row's bytes) */
static unsigned char *t_buf;		/* (tilebuf at the start: main) */
static unsigned char *cur_row;			/* (row cur_y's, in the tile) */
static int cur_y = -1;

/*
 * Each thing's rows as spans (from its middle: x0, x1, color, up to 4 a
 * row), worked out again only when its size changes -- a paddle moving
 * across at a depth keeps its spans, and a frame is only the spans put in
 * the tile (put records them, while rec_t is set).
 */
#define SPANS	4
#define SPR_H	64
struct spans {
	int key[7];			/* (the size they were made for) */
	int h;				/* (rows, from the thing's box's top: ny0 - sy) */
	signed char n[SPR_H];
	short x0[SPR_H][SPANS], x1[SPR_H][SPANS];
	unsigned char c[SPR_H][SPANS];
};
static struct spans *spn[3];		/* (each kind's, this frame: make_spans) */
static struct spans *rec_s;		/* (put: record, into this) */
static int rec_r, rec_sx;

/* bits a to b - 1 of row made pat's; a thing's spans in a row at once; a
 * row copied (puckspan.S: by hand) */
void span(unsigned char *row, long a, long b, long pat);
void row_spans(unsigned char *row, const short *x0, const short *x1, const unsigned char *c,
	       long n, long off, long w, long gray);
void row_copy(unsigned char *dst, const unsigned char *src, long n);
void sprite_put(unsigned char *dst, const unsigned char *im, const unsigned char *b, long n);
void spr_rows(unsigned char *dst, long dstride, const unsigned char *bg, long bgstride,
	      const unsigned char *im, const unsigned char *b, const unsigned char *b2,
	      long sstride, long nw, long rows);
void rows_copy(unsigned char *dst, long dstride, const unsigned char *src, long sstride,
	       long n, long rows);

/* row y, x0 to x1, in the tile: black, white or gray (a checkerboard) */
static void put(int y, int x0, int x1, int color)
{
	unsigned char *row;

	if (rec_s) {				/* (recording a thing's spans) */
		int k = rec_s->n[rec_r];

		if (k < SPANS && x0 < x1) {
			rec_s->x0[rec_r][k] = x0 - rec_sx;
			rec_s->x1[rec_r][k] = x1 - rec_sx;
			rec_s->c[rec_r][k] = color;
			rec_s->n[rec_r] = k + 1;
		}
		return;
	}
	if (y == cur_y)
		row = cur_row;
	else if (y < t_y0 || y >= t_y0 + t_h)
		return;
	else
		row = t_buf + mulu16(y - t_y0, t_stride);
	if (x0 < t_x0)
		x0 = t_x0;
	if (x1 > t_x0 + t_w)
		x1 = t_x0 + t_w;
	if (x0 >= x1)
		return;
	span(row, x0 - t_x0, x1 - t_x0,
	     color == NUG_BLACK ? 0xff : color == NUG_WHITE ? 0 : ((t_x0 + y) & 1 ? 0x55 : 0xaa));
}

/* the table's black in row y, from x0 to x1 (the edges, the ends, the middle line) */
static void table_row(int y, int x0, int x1)
{
	int l, r;

	if (y < yf || y > yn + 1)
		return;
	l = edge_l[y < yn ? y : yn], r = edge_r[y < yn ? y : yn];
	if (y <= yf + 1 || y >= yn) {		/* (an end: the goal a gap in it) */
		int z = y <= yf + 1 ? TL : 0;
		int g = GOAL * xm_z[z] >> 8;
		int a = l > x0 ? l : x0, b = cx - g < x1 ? cx - g : x1;

		if (a < b)
			put(y, a, b, NUG_BLACK);
		a = cx + g > x0 ? cx + g : x0, b = r < x1 ? r : x1;
		if (a < b)
			put(y, a, b, NUG_BLACK);
		return;
	}
	if (y == yc) {				/* (the middle line, dashed: 4 on, 4 off) */
		int a = l > x0 ? l : x0, b = r < x1 ? r : x1, x;

		for (x = a & ~7; x < b; x += 8) {
			int d0 = x > a ? x : a, d1 = x + 4 < b ? x + 4 : b;

			if (d0 < d1)
				put(y, d0, d1, NUG_BLACK);
		}
	}
	/* (the sides: 2 pixels each) */
	if (l + 2 > x0 && l < x1)
		put(y, l > x0 ? l : x0, l + 2 < x1 ? l + 2 : x1, NUG_BLACK);
	if (r > x0 && r - 2 < x1)
		put(y, r - 2 > x0 ? r - 2 : x0, r < x1 ? r : x1, NUG_BLACK);
}

/* ---- the things on it ---- */

/* sqrt(1 - (k/16)^2), 1/256: an ellipse's half-width at row k/16 of its half-height */
static const unsigned char circ[17] = {
	255, 255, 254, 252, 250, 246, 242, 237, 230, 223, 214, 203, 190, 174, 154, 125, 0
};

/*
 * Where it is on the screen: its middle, and its half-sizes. Its size in
 * steps (each ZQ units of depth one size): moved nearer or further, each
 * size anew was its shape worked out again (your paddle's, its pictures
 * too) -- a frame or more each, and the paddle jumped as the mouse moved
 * up and down. So few sizes, each made once and kept; where it is, still
 * to the pixel.
 */
#define ZQ	40
#if ZQ != 40 || TL > 720
#error "place's z / ZQ (1639 / 65536) is for ZQ 40, z to 720"
#endif

static void place(const struct thing *t, int *sx, int *sy, int *rx, int *ry)
{
	int z = t->y >> 8, x = t->x >> 8, a, b, zs;

	if (z < 0)
		z = 0;
	if (z > TL)
		z = TL;
	*sx = cx + (muls16(x, xm_z[z]) >> 8);
	*sy = row_z[z];
	zs = (mulu16(z, 1639) >> 16) * ZQ + ZQ / 2;	/* (the middle of its step: z / ZQ,
							 * exact to TL, without a divide) */
	if (zs > TL)
		zs = TL;
	*rx = mulu16(t->r, xm_z[zs]) >> 8;
	z = zs;
	a = z - t->r < 0 ? 0 : z - t->r;
	b = z + t->r > TL ? TL : z + t->r;
	*ry = (row_z[a] - row_z[b]) >> 1;
	if (*ry < 1)
		*ry = 1;
}

/* an ellipse's half-width in row dy of it */
static int half_w(int rx, int ry, int dy)
{
	int k;

	if (dy < 0)
		dy = -dy;
	if (ry >= MAXRY)
		ry = MAXRY - 1;
	k = mulu16(dy, inv_ry[ry]) >> 8;
	if (k > 16)
		k = 16;
	return mulu16(rx, circ[k]) >> 8;
}

/*
 * The things are short cylinders seen from above and in front: a top (an
 * ellipse) raised h rows over the base's, and the side between. The puck:
 * gray on top, black around. A paddle: a low black base and a knob standing
 * on it, white on top (yours the same, its black put in inverted: sprite_of).
 */
static void cyl_row(int y, int sx, int base, int rx, int ry, int h, int side, int top)
{
	int ct = base - h, w, dt;

	if (y < ct - ry || y > base + ry)
		return;
	if (y < ct)
		w = half_w(rx, ry, y - ct);
	else if (y <= base)
		w = rx;
	else
		w = half_w(rx, ry, y - base);
	put(y, sx - w, sx + w + 1, side);
	dt = y - ct;
	if (top != side && ry >= 2 && dt > -ry && dt < ry) {	/* (its top, inside a black rim) */
		w = half_w(rx, ry, dt) - 1;
		if (w > 0)
			put(y, sx - w, sx + w, top);
	}
}

/* a thing's heights: the puck's side, a paddle's base and knob */
static int puck_h(int rx) { return rx / 4 > 1 ? rx / 4 : 1; }
static int base_h(int rx) { int k = mulu16(rx, 10923) >> 16; return k > 1 ? k : 1; }	/* (rx / 6) */
static int knob_h(int rx) { return rx / 2 > 2 ? rx / 2 : 2; }
static int knob_r(int r) { int k = mulu16(r * 2, 13108) >> 16; return k > 1 ? k : 1; }	/* (r * 2 / 5) */

/* its heights, this frame's (once a frame: they're divides), and its top row */
static int thing_top(struct thing *t, int sy, int rx, int ry)
{
	int a, b;

	if (t->kind == 0) {
		t->h = puck_h(rx);
		return sy - t->h - ry;
	}
	t->h = base_h(rx);
	t->krx = knob_r(rx);
	t->kry = knob_r(ry);
	t->kh = knob_h(rx);
	a = sy - t->h - ry;
	b = sy - t->h - t->kh - t->kry;
	return a < b ? a : b;
}

/* one row of a thing, in the tile */
static void draw_row(const struct thing *t, int y)
{
	int sx = t->sx, sy = t->sy, rx = t->rx, ry = t->ry, hb = t->h;

	if (t->kind == 0) {
		cyl_row(y, sx, sy, rx, ry, hb, NUG_BLACK, NUG_GRAY);
		return;
	}
	cyl_row(y, sx, sy, rx, ry, hb, NUG_BLACK, NUG_BLACK);
	cyl_row(y, sx, sy - hb, t->krx, t->kry, t->kh, NUG_BLACK, NUG_WHITE);
}

static int overlap(const int *a, const int *b)
{
	return a[0] < b[2] && b[0] < a[2] && a[1] < b[3] && b[1] < a[3];
}

static struct thing *order[3];		/* (this frame's, far to near) */


/* (two sizes' keys the same: 7 ints, compared here -- the library's
 * memcmp a byte at a time, 4% of a frame's time) */
static int key_eq(const int *a, const int *b)
{
	return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3] &&
	       a[4] == b[4] && a[5] == b[5] && a[6] == b[6];
}

/*
 * A thing's spans at its size, kept: the last NSC sizes made (the puck and
 * theirs change size as they go nearer or further, some 18 steps -- each
 * made again every few frames, its rows' ellipses worked out, 4% of a
 * frame's time). Not had (no memory): one a kind, made again as before.
 */
#define NSC	12
static struct spans *sc_tab, sc_own[3];
static long sc_used[NSC], sc_clock;
static unsigned char sc_ok[NSC];

static struct spans *make_spans(struct thing *t)
{
	int key[7] = { t->kind, t->rx, t->ry, t->h, t->krx, t->kry, t->kh }, r, i, k = 0;
	struct spans *sp = spn[t->kind];

	if (sp && key_eq(key, sp->key))
		return sp;
	if (!sc_tab)
		sc_tab = calloc(NSC, sizeof(struct spans));
	if (sc_tab) {
		for (i = 0; i < NSC; i++)
			if (sc_ok[i] && key_eq(key, sc_tab[i].key)) {
				sc_used[i] = ++sc_clock;
				return spn[t->kind] = &sc_tab[i];
			}
		for (i = 1; i < NSC && sc_ok[k]; i++)	/* (a free one, else the oldest:
							 * not this frame's, the newest) */
			if (!sc_ok[i] || sc_used[i] < sc_used[k])
				k = i;
		sp = &sc_tab[k];
		sc_ok[k] = 1;
		sc_used[k] = ++sc_clock;
	} else
		sp = &sc_own[t->kind];
	spn[t->kind] = sp;
	memcpy(sp->key, key, sizeof(key));
	sp->h = t->ny1 - t->ny0 < SPR_H ? t->ny1 - t->ny0 : SPR_H;
	rec_s = sp;
	rec_sx = t->sx;
	for (r = 0; r < sp->h; r++) {
		rec_r = r;
		sp->n[r] = 0;
		draw_row(t, t->ny0 + r);
	}
	rec_s = NULL;
	return sp;
}

/*
 * Your paddle, as pictures (and the puck and theirs: drawn the same way,
 * thing_direct, their black put in as it is): at each size (as it comes
 * nearer or goes further) its rows drawn once from its spans into a mask
 * and its bits --
 * the mask only its white (and gray), what's under it put back; its black
 * not in the mask, so what's under it is kept and inverted (the bits, put
 * in with an exclusive or) --
 * twice, for the gray's two ways of lining up -- and kept (the last
 * NSPR sizes a kind); a frame puts it in a long at a time (spr_rows, its
 * rows shifted onto the screen's words: sprite_w), not a span at a time.
 */
#define NSPR	20			/* (the most a kind keeps: the puck's 19 sizes) */
struct sprite {
	int key[7];			/* (the spans' size it was made from) */
	int h, nb, left;		/* rows, bytes a row, its left from the middle */
	unsigned char *m, *b;		/* mask, then bits (gray one way, then the other) */
	unsigned char *sh[8];		/* (shifted right 0-7, made when first wanted: a
					 * row nb + 1 bytes; the mask inverted, then the
					 * two bits -- render's) */
	unsigned char *w[16];		/* (on words: shifted right 0-15 from one, a row
					 * nbw bytes, even; the mask inverted, the bits
					 * -- and the puck's the other gray's: the
					 * screen's own drawing's, a long at a time) */
	int nbw;
	long used;
};
static struct sprite sprs[3][NSPR];	/* (each kind's own: the puck's, yours, theirs) */
static const int nspr[3] = { NSPR, 10, 10 };
static struct sprite *t_spr[3];		/* (this frame's, each kind's) */
#define you_spr	t_spr[1]
static long spr_clock;

/* the picture of a size (as the spans' key), if it's been made */
static struct sprite *sprite_find(const int *key)
{
	struct sprite *q = sprs[key[0]];
	int i;

	for (i = 0; i < nspr[key[0]]; i++)
		if (q[i].m && key_eq(q[i].key, key)) {
			q[i].used = ++spr_clock;
			return &q[i];
		}
	return NULL;
}

static struct sprite *sprite_of(const struct spans *sp)
{
	struct sprite *s = sprite_find(sp->key), *q = sprs[sp->key[0]];
	int i, r, k, left = 32767, right = -32767, sz;

	if (s)
		return s;
	for (i = 0; i < nspr[sp->key[0]]; i++)	/* (a free one, else the oldest) */
		if (!s || !q[i].m || (s->m && q[i].used < s->used))
			s = &q[i];
	free(s->m);
	s->m = NULL;
	for (i = 0; i < 8; i++) {
		free(s->sh[i]);
		s->sh[i] = NULL;
	}
	for (i = 0; i < 16; i++) {
		free(s->w[i]);
		s->w[i] = NULL;
	}
	for (r = 0; r < sp->h; r++)
		for (k = 0; k < sp->n[r]; k++) {
			if (sp->x0[r][k] < left)
				left = sp->x0[r][k];
			if (sp->x1[r][k] > right)
				right = sp->x1[r][k];
		}
	if (left >= right)
		return NULL;
	s->h = sp->h;
	s->left = left;
	s->nb = (right - left + 7) >> 3;
	s->nbw = ((s->nb * 8 + 15 + 15) >> 4) << 1;
	sz = s->h * s->nb;
	if (!(s->m = calloc(3, sz)))
		return NULL;
	s->b = s->m + sz;
	for (r = 0; r < s->h; r++)
		for (k = 0; k < sp->n[r]; k++) {
			int a = sp->x0[r][k] - left, e = sp->x1[r][k] - left, c = sp->c[r][k], v;

			if (a >= e)
				continue;
			span(s->m + r * s->nb, a, e, c == NUG_BLACK && sp->key[0] == 1 ? 0 : 0xff);
			for (v = 0; v < 2; v++)
				span(s->b + v * sz + r * s->nb, a, e,
				     c == NUG_BLACK ? 0xff : c == NUG_WHITE ? 0 : v ? 0x55 : 0xaa);
		}
	memcpy(s->key, sp->key, sizeof(s->key));
	s->used = ++spr_clock;
	return s;
}

/* its rows shifted right k bits (each a byte longer), once, kept */
static unsigned char *sprite_shift(struct sprite *s, int k)
{
	int sz = s->h * s->nb, nb1 = s->nb + 1, r, j, pl;
	unsigned char *d;

	if (s->sh[k])
		return s->sh[k];
	if (!(d = malloc(3 * s->h * nb1)))
		return NULL;
	for (pl = 0; pl < 3; pl++) {
		const unsigned char *src = s->m + pl * sz;
		unsigned char *o = d + pl * s->h * nb1;

		for (r = 0; r < s->h; r++, src += s->nb, o += nb1) {
			unsigned int carry = 0;

			for (j = 0; j < nb1; j++) {
				unsigned int v = j < s->nb ? src[j] : 0;

				o[j] = (carry << (8 - k)) | (v >> k);
				carry = v;
			}
			if (!pl)		/* (the mask: inverted, its 1s what's kept) */
				for (j = 0; j < nb1; j++)
					o[j] = ~o[j];
		}
	}
	return s->sh[k] = d;
}

/* its rows on words, shifted right k bits (0-15), once, kept */
static unsigned char *sprite_w(struct sprite *s, int k)
{
	int nbw = s->nbw, planes = s->key[0] == 0 ? 3 : 2, sz = s->h * s->nb, kb = k >> 3, kr = k & 7;
	int pl = mulu16(s->h, nbw), q, r, j;
	unsigned char *d;

	if (s->w[k])
		return s->w[k];
	if (!(d = malloc(planes * pl)))
		return NULL;
	for (q = 0; q < planes; q++) {
		const unsigned char *src = s->m + q * sz;
		unsigned char *o = d + q * pl;

		for (r = 0; r < s->h; r++, src += s->nb, o += nbw)
			for (j = 0; j < nbw; j++) {
				int i0 = j - kb, i1 = i0 - 1;
				unsigned int v = (i0 >= 0 && i0 < s->nb ? src[i0] >> kr : 0) |
						 (kr && i1 >= 0 && i1 < s->nb ? (src[i1] << (8 - kr)) & 0xff : 0);

				o[j] = q ? v : ~v;	/* (the mask: inverted, its 1s what's kept) */
			}
	}
	return s->w[k] = d;
}

/*
 * The table's own picture, its lines on white, made once (again if the
 * window moves: it's lined up with the screen's bytes, as the tiles are):
 * a tile's rows start as copies of it, and only the things go on top.
 */
#define BG_H	200
#define BG_B	72
static unsigned char *bg, *bg_raw;	/* (BG_H * BG_B, allocated: in the program's data
					 * it took its block past 32 KB. bg: bg_raw, or a
					 * byte on -- its bytes even as the screen's are,
					 * for the long moves) */
static int bg_x0, bg_ox = -1, bg_stride;
static unsigned short zrow_w[BG_B / 2 + 1];	/* (rows off the table: white; words: even) */
static unsigned char *zr = (unsigned char *)zrow_w;	/* (lined up as bg) */

static void make_bg(int ox)
{
	unsigned char *sb = t_buf;
	int sx0 = t_x0, sy0 = t_y0, sw = t_w, sh = t_h, ss = t_stride, y;

	bg_ox = ox;
	bg_x0 = (8 - (ox & 7)) & 7;		/* (on a screen byte) */
	bg = bg_raw + (((ox + bg_x0) >> 3) & 1);	/* (its first byte as odd as the screen's) */
	zr = (unsigned char *)zrow_w + (((ox + bg_x0) >> 3) & 1);
	bg_stride = (((ww - bg_x0 + 7) >> 3) + 2 + 1) & ~1;	/* (even: each row lined up) */
	if (bg_stride > BG_B)
		bg_stride = BG_B;
	t_buf = bg, t_x0 = bg_x0, t_y0 = yf, t_w = (bg_stride - 2) * 8, t_stride = bg_stride;
	t_h = yn + 2 - yf < BG_H ? yn + 2 - yf : BG_H;
	memset(bg, 0, BG_H * BG_B);
	for (y = yf; y < yf + t_h; y++) {
		cur_y = y;
		cur_row = bg + mulu16(y - yf, bg_stride);
		table_row(y, t_x0, t_x0 + t_w);
	}
	cur_y = -1;
	t_buf = sb, t_x0 = sx0, t_y0 = sy0, t_w = sw, t_h = sh, t_stride = ss;
}

static int win_row0 = -1;		/* (the window's top on the screen, drawn on directly) */

/* (the screen's row of scr: a divide -- a library call -- once, not each
 * frame: the window's where it was, mostly) */
static int screen_row(const unsigned char *scr, int stride)
{
	static const unsigned char *last;
	static int row;

	if (scr != last) {
		last = scr;
		row = ((unsigned long)scr - fb_base) / stride;
	}
	return row;
}

/* x0, y0 to x1, y1 made and sent, a tile at a time */
static void render(int x0, int y0, int x1, int y1)
{
	n_rend++;
	int ox = nug_screen_x(win), x, y, i, n;
	struct { struct spans *sp; struct sprite *spr; int y0, y1, off;
		 const unsigned char *im, *b; int first, j0, n, pl; } in[3];

	if (ox != bg_ox)
		make_bg(ox);

	if (y0 < fy)
		y0 = fy;
	if (y1 > wh)
		y1 = wh;
	if (x0 < 0)
		x0 = 0;
	if (x1 > ww)
		x1 = ww;
	if (x0 >= x1 || y0 >= y1)
		return;
	x0 = ((x0 + ox) & ~7) - ox;		/* (on a screen byte, as the table's picture) */
	if (x0 < bg_x0)
		x0 = bg_x0;
	for (t_y0 = y0; t_y0 < y1; t_y0 += TILE_H)
		for (x = x0; x < x1; x += TILE_W) {
			t_x0 = x;
			t_w = x1 - x < TILE_W ? x1 - x : TILE_W;
			t_w = (t_w + 7) & ~7;
			if (t_x0 + t_w > ww)
				t_w = ww - t_x0;
			t_h = y1 - t_y0 < TILE_H ? y1 - t_y0 : TILE_H;
			t_stride = ((t_w + 15) >> 4) << 1;
			t_buf = (unsigned char *)tilebuf;
			/* (each thing in this tile: its rows, its spans, where they go --
			 * looked up once, not each row: the globals each a load through
			 * the data's table here, -msep-data) */
			for (i = n = 0; i < 3; i++) {
				struct thing *t = order[i];

				if (t->nx1 <= t_x0 || t->nx0 >= t_x0 + t_w || (classic && t == &you))
					continue;
				in[n].sp = make_spans(t);	/* (as they are now: made if not) */
				in[n].spr = t == &you ? you_spr : NULL;
				in[n].y0 = t->ny0;
				in[n].y1 = t->ny0 + in[n].sp->h;
				in[n].off = t->sx - t_x0;
				if (in[n].spr) {
					struct sprite *p = in[n].spr;
					int o = in[n].off + p->left, nb1 = p->nb + 1, j1;
					const unsigned char *d = sprite_shift(p, o & 7);

					in[n].y1 = t->ny0 + p->h;
					in[n].off = o;		/* (its picture's left, in the tile) */
					in[n].first = o >> 3;	/* (its first byte there: maybe < 0) */
					in[n].j0 = in[n].first < 0 ? -in[n].first : 0;
					j1 = t_stride - in[n].first < nb1 ? t_stride - in[n].first : nb1;
					in[n].n = j1 - in[n].j0;
					in[n].pl = p->h * nb1;
					in[n].im = d;
					in[n].b = d + in[n].pl;
					if (!d)
						in[n].spr = NULL, in[n].off = t->sx - t_x0;
				}
				n++;
			}
			for (y = t_y0; y < t_y0 + t_h; y++) {
				unsigned char *row = t_buf + mulu16(y - t_y0, t_stride);
				long gray = (t_x0 + y) & 1 ? 0x55 : 0xaa;

				/* (the table's row, then each thing's spans on it) */
				if (y >= yf && y < yf + BG_H && y <= yn + 1)
					row_copy(row, bg + mulu16(y - yf, bg_stride) + ((t_x0 - bg_x0) >> 3), t_stride);
				else
					memset(row, 0, t_stride);
				for (i = 0; i < n; i++)
					if (y >= in[i].y0 && y < in[i].y1) {
						struct spans *sp = in[i].sp;
						struct sprite *p = in[i].spr;
						int r = y - in[i].y0;

						if (p) {	/* (the gray as the screen's: (x + y) even, black) */
							int o = mulu16(r, p->nb + 1) + in[i].j0;

							if (in[i].n > 0)
								sprite_put(row + in[i].first + in[i].j0, in[i].im + o,
									   in[i].b + ((t_x0 + in[i].off + y) & 1 ? in[i].pl : 0) + o,
									   in[i].n);
						} else
							row_spans(row, sp->x0[r], sp->x1[r], sp->c[r], sp->n[r],
								  in[i].off, t_w, gray);
					}
				if (classic && y >= you.ny0 && y < you.ny1)	/* (your square: over all) */
					invert_bits(row, you.nx0 - t_x0 < 0 ? 0 : you.nx0 - t_x0,
						    you.nx1 - t_x0 > t_w ? t_w : you.nx1 - t_x0);
			}
			if (win_row0 >= 0 && nug_direct(win)) {
				int b0;

				beam_clear(win_row0 + t_y0, win_row0 + t_y0 + t_h);
				b0 = beam();
				nug_bits(win, t_x0, t_y0, t_w, t_h, tilebuf, NUG_COPY);
				beam_took(b0, t_h);
			} else
				nug_bits(win, t_x0, t_y0, t_w, t_h, tilebuf, NUG_COPY);
		}
}

/*
 * Each thing's pictures, every size it has where it goes (ZQ's steps:
 * a paddle's half, the puck's whole table) and every shift, made as the
 * game opens: made as it first came to each, mid-game, each was a pause
 * of a frame or more -- the paddle jumped.
 */
static void sprites_kind(const struct thing *src, int z0, int z1)
{
	struct thing t = *src;
	int z;

	for (z = z0; z <= z1 + ZQ; z += ZQ) {
		struct sprite *p;
		int k;

		t.y = (long)(z < z1 ? z : z1) << 8;
		place(&t, &t.sx, &t.sy, &t.rx, &t.ry);
		t.nx0 = t.sx - t.rx;
		t.ny0 = thing_top(&t, t.sy, t.rx, t.ry);
		t.nx1 = t.sx + t.rx + 1;
		t.ny1 = t.sy + t.ry + 1;
		if (!(p = sprite_of(make_spans(&t))))
			continue;
		for (k = 0; k < 16; k++)
			sprite_w(p, k);
	}
}

static void sprites_all(void)
{
	sprites_kind(&you, PAD_R, TL / 2 - PAD_R);
	sprites_kind(&puck, PUCK_R, TL - PUCK_R);
	sprites_kind(&them, TL / 2 + PAD_R, TL - PAD_R);
}


static const unsigned char *bg_row(int y)
{
	if (y >= yf && y < yf + BG_H && y <= yn + 1)
		return bg + mulu16(y - yf, bg_stride);
	return zr;
}

static int apart(const int *a, int x0, int y0, int x1, int y1)
{
	return a[2] <= x0 || a[0] >= x1 || a[3] <= y0 || a[1] >= y1;
}

/*
 * (classic) your square, as paddle_direct: where it was, the table again;
 * where it is, the table inverted -- each row once, straight onto the
 * screen
 */
static int paddle_classic(void)
{
	int ox = nug_screen_x(win), x0, y0, x1, y1, y, i, stride, wb, b0, b1, bt;
	unsigned char *scr;

	if (you.bx0 < 0)
		return 0;
	if (ox != bg_ox)
		make_bg(ox);
	if (bg_x0)
		return 0;			/* (the window not on a byte) */
	x0 = (you.nx0 < you.bx0 ? you.nx0 : you.bx0) - 8;
	x1 = (you.nx1 > you.bx1 ? you.nx1 : you.bx1) + 8;
	y0 = you.ny0 < you.by0 ? you.ny0 : you.by0;
	y1 = you.ny1 > you.by1 ? you.ny1 : you.by1;
	for (i = 0; i < 2; i++) {		/* (the puck's and theirs, old and new: apart) */
		struct thing *t = i ? &puck : &them;
		int a[4] = { t->nx0, t->ny0, t->nx1, t->ny1 }, b[4] = { t->bx0, t->by0, t->bx1, t->by1 };

		if (!apart(a, x0, y0, x1, y1) || (t->bx0 >= 0 && !apart(b, x0, y0, x1, y1)))
			return 0;
	}
	if (y0 < fy)
		y0 = fy;
	if (y1 > wh)
		y1 = wh;
	if (x0 < 0)
		x0 = 0;
	if (x1 > ww)
		x1 = ww;
	if (!(scr = nug_screen_at(win, x0, y0, x1, y1, &stride)))
		return 0;
	wb = (ww - bg_x0) >> 3;
	b0 = (x0 - bg_x0) >> 3;
	b1 = (x1 - bg_x0 + 7) >> 3;
	if (b1 > wb)
		b1 = wb;
	win_row0 = screen_row(scr, stride);
	beam_clear(win_row0 + y0, win_row0 + y1);
	bt = beam();
	for (y = y0; y < y1; y++) {
		unsigned char *row = scr + mulu16(y, stride);
		const unsigned char *g = bg_row(y);

		if (y >= you.ny0 && y < you.ny1) {
			/* (its rows: the table and it inverted, each byte written
			 * once -- the table first, then inverted, the beam saw some
			 * rows between: white lines through the square) */
			int ix0 = you.nx0 < 0 ? 0 : you.nx0, ix1 = you.nx1 > ww ? ww : you.nx1, i;

			for (i = b0; i < b1; i++) {
				int p0 = i * 8;
				unsigned char m = 0;

				if (ix1 > p0 && ix0 < p0 + 8) {
					int a = ix0 > p0 ? ix0 - p0 : 0, e = ix1 < p0 + 8 ? ix1 - p0 : 8;

					m = (unsigned char)((0xff >> a) & (0xff << (8 - e)));
				}
				row[i] = g[i] ^ m;
			}
		} else
			row_copy(row + b0, g + b0, b1 - b0);
	}
	beam_took(bt, y1 - y0);
	return 1;
}

/*
 * Where these draw: row y, byte j (the window's) at dst + (y - dy) * stride
 * + j - dx -- the screen itself (dy, dx 0), or a tile: a few rows of it,
 * from byte dx.
 */
#define AT(y, j)	(dst + mulu16((y) - dy, stride) + (j) - dx)

/* the table back, rows ya to yb, bytes b0 to b1 -- off the table, white */
static void table_rows(unsigned char *dst, int stride, int dy, int dx, int ya, int yb, int b0, int b1)
{
	int gy1 = yf + BG_H < yn + 2 ? yf + BG_H : yn + 2, m;

	if (ya >= yb || b0 >= b1)
		return;
	if (ya < yf) {
		m = yb < yf ? yb : yf;
		rows_copy(AT(ya, b0), stride, zr + b0, 0, b1 - b0, m - ya);
		ya = m;
	}
	if (ya < yb && ya < gy1) {
		m = yb < gy1 ? yb : gy1;
		rows_copy(AT(ya, b0), stride, bg + mulu16(ya - yf, bg_stride) + b0,
			  bg_stride, b1 - b0, m - ya);
		ya = m;
	}
	if (ya < yb)
		rows_copy(AT(ya, b0), stride, zr + b0, 0, b1 - b0, yb - ya);
}

/*
 * A thing's picture (d: at its shift, on words), its rows ya to yb, from
 * byte a of its rows (even), nw words: on the table (on), or on what's
 * there already (!on).
 */
static void pic_rows(unsigned char *dst, int stride, int dy, int dx, struct thing *t, struct sprite *p,
		     const unsigned char *d, int xb, int ya, int yb, int a, int nw, int on)
{
	int nbw = p->nbw, pl = mulu16(p->h, nbw), L = t->sx + p->left, gy1, m;
	const unsigned char *b1 = d + pl, *b2 = p->key[0] == 0 ? d + pl + pl : b1;

	gy1 = yf + BG_H < yn + 2 ? yf + BG_H : yn + 2;
	while (ya < yb) {
		const unsigned char *g;
		int gs, off = mulu16(ya - t->ny0, nbw) + a, odd = (L + ya) & 1;

		if (ya < yf)
			m = yb < yf ? yb : yf, g = zr, gs = 0;
		else if (ya < gy1)
			m = yb < gy1 ? yb : gy1, g = bg + mulu16(ya - yf, bg_stride), gs = bg_stride;
		else
			m = yb, g = zr, gs = 0;
		spr_rows(AT(ya, xb + a), stride, on ? g + xb + a : NULL, gs,
			 d + off, (odd ? b2 : b1) + off, (odd ? b1 : b2) + off, nbw, nw, m - ya);
		ya = m;
	}
}

/*
 * A thing on the screen itself, as an old game's sprite: where it is, the
 * table with its picture in; where it was, the table back -- each byte
 * written once, the beam out of the way first.
 * Its picture on words (16 shifts, its first word the screen's), a long
 * at a time. Only when the others are well away (they're drawn in turn,
 * far to near, by group_direct or render); 0: not done.
 */
static int thing_direct(struct thing *t, struct sprite *p)
{
	int ox = nug_screen_x(win), wo, L, al, xb, nbw, wbytes, ob0, ob1, x0, y0, x1, y1, i, stride, bt;
	const unsigned char *d;
	unsigned char *scr;

	if (!p || t->bx0 < 0)
		return 0;
	if (ox != bg_ox)
		make_bg(ox);
	if (bg_x0)
		return 0;			/* (the window not on a byte) */
	wo = ox >> 3;
	L = t->sx + p->left;
	al = ox + L;			/* (its left on the screen) */
	xb = ((al >> 4) << 1) - wo;	/* (its first word, in the window's bytes) */
	nbw = p->nbw;
	wbytes = ww >> 3;
	if (al < 0 || xb < 0 || xb + nbw > wbytes || t->ny0 < fy || t->ny0 + p->h > wh)
		return 0;
	ob0 = t->bx0 >> 3;
	ob1 = (t->bx1 + 7) >> 3;
	if (ob0 < 0)
		ob0 = 0;
	if (ob1 > wbytes)
		ob1 = wbytes;
	/* (all it touches, the old box and the new picture, and a byte more) */
	x0 = (xb * 8 < t->bx0 ? xb * 8 : t->bx0) - 8;
	x1 = ((xb + nbw) * 8 > t->bx1 ? (xb + nbw) * 8 : t->bx1) + 8;
	y0 = t->ny0 < t->by0 ? t->ny0 : t->by0;
	y1 = t->ny0 + p->h > t->by1 ? t->ny0 + p->h : t->by1;
	for (i = 0; i < 3; i++) {		/* (the others, old and new) */
		struct thing *o = i == 0 ? &them : i == 1 ? &puck : &you;
		int a[4] = { o->nx0, o->ny0, o->nx1, o->ny1 }, b[4] = { o->bx0, o->by0, o->bx1, o->by1 };

		if (o != t && (!apart(a, x0, y0, x1, y1) || (o->bx0 >= 0 && !apart(b, x0, y0, x1, y1))))
			return 0;
	}
	if (!(d = sprite_w(p, al & 15)))
		return 0;
	if (y0 < fy)
		y0 = fy;
	if (y1 > wh)
		y1 = wh;
	if (!(scr = nug_screen_at(win, x0 < 0 ? 0 : x0, y0, x1 > ww ? ww : x1, y1, &stride)))
		return 0;
	win_row0 = screen_row(scr, stride);
	beam_clear(win_row0 + y0, win_row0 + y1);
	bt = beam();
	/* (each byte once: where it is, its picture on the table; where it
	 * was and isn't, the table -- not the table first and then it, all
	 * of it seen gone had the screen been shown between: Snow shows it
	 * at the blank, the beam aside) */
	{
		int pa = t->ny0, pe = t->ny0 + p->h, oa = t->by0 < fy ? fy : t->by0;
		int oe = t->by1 > wh ? wh : t->by1, ra = oa > pa ? oa : pa, re = oe < pe ? oe : pe;

		pic_rows(scr, stride, 0, 0, t, p, d, xb, pa, pe, 0, nbw >> 1, 1);
		table_rows(scr, stride, 0, 0, oa, oe < pa ? oe : pa, ob0, ob1);
		table_rows(scr, stride, 0, 0, oa > pe ? oa : pe, oe, ob0, ob1);
		table_rows(scr, stride, 0, 0, ra, re, ob0, ob1 < xb ? ob1 : xb);
		table_rows(scr, stride, 0, 0, ra, re, ob0 > xb + nbw ? ob0 : xb + nbw, ob1);
	}
	beam_took(bt, y1 - y0);
	return 1;
}

static int paddle_direct(void)
{
	return classic ? paddle_classic() : thing_direct(&you, you_spr);
}

/*
 * Things near each other (the puck at a paddle), x0, y0 to x1, y1 (their
 * boxes, old and new, as one): on the screen itself too -- the table put
 * back over all of it, then each thing's picture on it, far to near, cut
 * to it; the beam out of the way first, so none of that's seen half done.
 * Not a tile of the table and the things made and then copied: that was
 * most of a frame's drawing. 0: not done (render's way then).
 */
static int group_direct(int x0, int y0, int x1, int y1)
{
	int ox = nug_screen_x(win), wo, b0, b1, wbytes, i, y, stride, bt;
	const unsigned char *d[3];
	unsigned char *scr;

	if (classic)
		return 0;
	if (ox != bg_ox)
		make_bg(ox);
	if (bg_x0)
		return 0;
	wo = ox >> 3;
	for (i = 0; i < 3; i++) {		/* (each one's picture, at its shift) */
		struct thing *t = order[i];
		struct sprite *p = t_spr[t->kind];

		if (!p || ox + t->sx + p->left < 0 || !(d[i] = sprite_w(p, (ox + t->sx + p->left) & 15)))
			return 0;
	}
	if (y0 < fy)
		y0 = fy;
	if (y1 > wh)
		y1 = wh;
	if (x0 < 0)
		x0 = 0;
	if (x1 > ww)
		x1 = ww;
	if (x0 >= x1 || y0 >= y1)
		return 1;
	wbytes = ww >> 3;
	b0 = x0 >> 3;
	b1 = (x1 + 7) >> 3;
	b0 -= (wo + b0) & 1;			/* (on the screen's words) */
	b1 += (wo + b1) & 1;
	if (b0 < 0 || b1 > wbytes || b1 - b0 > TILE_W / 8)
		return 0;
	if (!(scr = nug_screen_at(win, x0, y0, x1, y1, &stride)))
		return 0;
	win_row0 = screen_row(scr, stride);
	beam_clear(win_row0 + y0, win_row0 + y1);
	bt = beam();
	for (y = y0; y < y1; y += TILE_H) {	/* (made in the tile, then copied: each
						 * byte of the screen written once) */
		int ey = y + TILE_H < y1 ? y + TILE_H : y1;
		unsigned char *tile = (unsigned char *)tilebuf;

		table_rows(tile, b1 - b0, y, b0, y, ey, b0, b1);
		for (i = 0; i < 3; i++) {	/* (each thing, far to near, cut to it) */
			struct thing *t = order[i];
			struct sprite *p = t_spr[t->kind];
			int xb = (((ox + t->sx + p->left) >> 4) << 1) - wo;
			int a = xb < b0 ? b0 : xb, e = xb + p->nbw < b1 ? xb + p->nbw : b1;
			int ya = t->ny0 < y ? y : t->ny0, ye = t->ny0 + p->h < ey ? t->ny0 + p->h : ey;

			if (a < e && ya < ye)
				pic_rows(tile, b1 - b0, y, b0, t, p, d[i], xb, ya, ye, a - xb, (e - a) >> 1, 0);
		}
		rows_copy(scr + mulu16(y, stride) + b0, stride, tile, b1 - b0, b1 - b0, ey - y);
	}
	beam_took(bt, y1 - y0);
	return 1;
}

/*
 * A frame: each thing where it is now. Each that moved: its box where it
 * was and where it is, made again (with whatever else is in them); boxes
 * that overlap, as one.
 */
static void draw_things(int all)
{
	struct thing *th[3] = { &them, &puck, &you };
	int r[6][4], n = 0, i, j, k;

	/* far to near: theirs, the puck, yours -- the puck by where it is */
	order[0] = &them, order[1] = &puck, order[2] = &you;
	if (puck.y > them.y)
		order[0] = &puck, order[1] = &them;
	else if (puck.y < you.y)
		order[1] = &you, order[2] = &puck;
	for (i = 0; i < 3; i++) {
		struct thing *t = th[i];

		if (!all && t->placed && t->x == t->px && t->y == t->py && t_spr[t->kind])
			continue;	/* (not moved: as it was -- its place, size and
					 * picture worked out each frame were a few
					 * per cent of the Plus) */
		t->px = t->x, t->py = t->y, t->placed = 1;
		place(t, &t->sx, &t->sy, &t->rx, &t->ry);
		t->nx0 = t->sx - t->rx;
		t->ny0 = thing_top(t, t->sy, t->rx, t->ry);
		t->nx1 = t->sx + t->rx + 1;
		t->ny1 = t->sy + t->ry + 1;
		{
			int key[7] = { t->kind, t->rx, t->ry, t->h, t->krx, t->kry, t->kh };
			struct sprite **q = &t_spr[t->kind];

			if (!*q || !key_eq((*q)->key, key))	/* (the last frame's, mostly) */
				*q = sprite_find(key);
			if (!*q)		/* (its spans: render's, made there if it's
						 * wanted -- the puck's size changes each few
						 * frames, its spans made again each time) */
				*q = sprite_of(make_spans(t));
		}
	}
	if (!nug_direct(win))
		win_row0 = -1;
	else if (all || win_row0 < 0) {		/* (the window's top on the screen: for the
						 * beam -- once; moved, it's all drawn again,
						 * and thing_direct's own look sets it too) */
		int st;
		unsigned char *sp = nug_screen_at(win, 0, fy, 8, fy + 1, &st);

		win_row0 = sp && fb_base ? screen_row(sp, st) : -1;
	}
	if (all)
		render(0, fy, ww, wh);
	else {
		for (i = 0; i < 3; i++) {
			struct thing *t = th[i];
			int *q = r[n];

			if (t->bx0 == t->nx0 && t->by0 == t->ny0 && t->bx1 == t->nx1 && t->by1 == t->ny1)
				continue;
			/* (apart from the others: on the screen itself, as a
			 * sprite -- a tile of the table and all three things, made
			 * and copied, cost several times as much) */
			if (t == &you ? paddle_direct() : thing_direct(t, t_spr[t->kind])) {
				n_rend++;
				continue;
			}
			/* (where it was and where it is, apart: as one, a box across
			 * the whole way it went -- the slower a frame, the bigger,
			 * and the next slower still) */
			q[0] = t->nx0, q[1] = t->ny0, q[2] = t->nx1, q[3] = t->ny1;
			n++;
			if (t->bx0 >= 0) {
				q = r[n++];
				q[0] = t->bx0, q[1] = t->by0, q[2] = t->bx1, q[3] = t->by1;
			}
		}
		for (i = 0; i < n; i++)		/* (overlapping: one) */
			for (j = i + 1; j < n; j++)
				if (overlap(r[i], r[j])) {
					for (k = 0; k < 2; k++)
						if (r[j][k] < r[i][k])
							r[i][k] = r[j][k];
					for (k = 2; k < 4; k++)
						if (r[j][k] > r[i][k])
							r[i][k] = r[j][k];
					r[j][0] = r[n - 1][0], r[j][1] = r[n - 1][1];
					r[j][2] = r[n - 1][2], r[j][3] = r[n - 1][3];
					n--;
					j = i;		/* (looked at again) */
				}
		for (i = 0; i < n; i++)
			if (!group_direct(r[i][0], r[i][1], r[i][2], r[i][3]))
				render(r[i][0], r[i][1], r[i][2], r[i][3]);
			else
				n_rend++;
	}
	for (i = 0; i < 3; i++) {
		struct thing *t = th[i];

		t->bx0 = t->nx0, t->by0 = t->ny0, t->bx1 = t->nx1, t->by1 = t->ny1;
	}
}

/* ---- the status line ---- */

static char *num(char *s, long v)
{
	char t[12];
	int k = 0;

	if (!v)
		t[k++] = '0';
	for (; v; v /= 10)
		t[k++] = '0' + v % 10;
	while (k)
		*s++ = t[--k];
	*s = 0;
	return s;
}

static char shown_l[48], shown_r[160];

static void draw_status(void)
{
	char s[48], r[160], *p;
	int y = (fy - fh) / 2, rx = ww / 2;

	p = num(strcpy(s, "You ") + 4, you_score);
	strcpy(p, "   ");
	p = strcpy(p + 3, them_name) + strlen(them_name);
	*p++ = ' ';
	num(p, them_score);
	if (paused)
		strcpy(r, "Paused: P goes on");
	else if (show_fps) {		/* (F: what's slow, said) */
		/* (7f 6d 11m D72 B30 P50 E400: fps, frames drawn, the mouse's
		 * moves; ms of the second drawing, at the blank, in physics,
		 * in events) */
		p = strcpy(num(r, fps), "f ") + 2;
		p = strcpy(num(p, f_drawn), "d ") + 2;
		p = strcpy(num(p, f_moves), "m D") + 3;
		p = strcpy(num(p, f_draw), " B") + 2;
		p = strcpy(num(p, f_spin), " P") + 2;
		p = strcpy(num(p, f_phys), " E") + 2;
		p = strcpy(num(p, f_ev), " I") + 2;
		p = strcpy(num(p, f_irq), "/") + 1;
		p = strcpy(num(p, f_irq2), " X") + 2;
		p = num(p, f_expose);
		if (!nug_direct(win))
			strcpy(p, " DD");	/* (the desktop draws) */
		else if (running && !nug_captured(win))
			strcpy(p, " DM");	/* (the desktop's mouse) */
	} else if (said)
		strcpy(r, said);
	else
		r[0] = 0;
	if (strcmp(s, shown_l)) {
		nug_fill(win, 0, 0, rx, fy - 1, NUG_WHITE);
		nug_text(win, 8, y, NUG_SYSTEM, NUG_TEXT_BLACK, s, strlen(s));
		strcpy(shown_l, s);
	}
	if (strcmp(r, shown_r)) {
		nug_fill(win, 8 + nug_text_w(NUG_SYSTEM, s, strlen(s)) + 8, 0, ww, fy - 1, NUG_WHITE);
		if (r[0])
			nug_text(win, ww - 8 - nug_text_w(NUG_SYSTEM, r, strlen(r)), y, NUG_SYSTEM,
				 NUG_TEXT_BLACK, r, strlen(r));
		strcpy(shown_r, r);
	}
}

static void draw_all(void)
{
	nug_fill(win, 0, 0, ww, fy - 1, NUG_WHITE);	/* (the table's part: the tiles) */
	nug_fill(win, 0, fy - 1, ww, fy, NUG_BLACK);
	shown_l[0] = shown_r[0] = 1;
	draw_status();
	draw_things(1);
}

static void say(const char *s)
{
	said = s;
	draw_status();
}

/* ---- the game ---- */

/* ---- sound ---- */

/* (a bounce's blip wanted this frame: the most important one played, once
 * the frame's steps are done -- a puck pushed along a wall: not a buzz) */
static int snd_hz, snd_ms, snd_vol, snd_pri;
static long snd_t;

static void sfx(int pri, int hz, int ms, int vol)
{
	if (pri > snd_pri)
		snd_hz = hz, snd_ms = ms, snd_vol = vol, snd_pri = pri;
}

static void sfx_flush(long t)
{
	struct nug_note n;

	if (!snd_pri)
		return;
	if (t - snd_t >= 50 || t < snd_t) {	/* (at most one each 50 ms) */
		n.hz = snd_hz, n.hz2 = 0, n.ms = snd_ms;
		n.vol = snd_vol, n.flags = NUG_FADE;
		nug_notes(&n, 1);
		snd_t = t;
	}
	snd_pri = 0;
}

/* the puck at rest in a half (1: yours, 2: theirs) */
static void serve(int to)
{
	puck.x = 0;
	puck.y = (long)(to == 1 ? TL / 4 : TL * 3 / 4) << 8;
	puck.vx = puck.vy = 0;
	running = 1;
	say(NULL);
}

static void new_game(void)
{
	you_score = them_score = 0;
	over = paused = 0;
	you.x = 0, you.y = (long)(TL / 8) << 8;
	you.vx = you.vy = 0;
	you_tx = you.x, you_ty = you.y;
	them.x = 0, them.y = (long)(TL - TL / 8) << 8;
	them.vx = them.vy = 0;
	them_tx = them.x, them_ty = them.y;
	serve(1);
}

static void goal(int by)		/* 1: you scored */
{
	/* (scored on: a soft fall) */
	static const struct nug_note theirs = { 660, 330, 300, 140, NUG_FADE };

	if (by == 1)
		you_score++;
	else
		them_score++;
	running = 0;
	snd_pri = 0;
	nug_sound_stop();
	if (you_score >= WIN_AT || them_score >= WIN_AT) {
		over = 1;
		if (you_score > them_score)
			nug_play("T160 V6 C5/8 E5/8 G5/8 C6/4");
		else
			nug_play("T130 V5 E5/8 D5/8 C5/8 A4/4");
		say(you_score > them_score ? "You win! N to play again" : "You lose. N to play again");
		return;
	}
	if (by == 1)
		nug_play("T200 V6 G5/16 C6/16 E6/8");
	else
		nug_notes(&theirs, 1);
	say(by == 1 ? "Goal!" : "Their goal");
	point_t = now_ms() + 1200;
	point_to = by == 1 ? 2 : 1;	/* (the one scored on gets it) */
	puck.vx = puck.vy = 0;
}

static int isqrt(int n)
{
	int d = 0;

	while ((short)(d + 1) * (short)(d + 1) <= n)
		d++;
	return d;
}

/* the puck against a paddle (moving at ux, uy); 1: struck (not pushed) */
static int hit(struct thing *p)
{
	int dx = (puck.x - p->x) >> 8, dy = (puck.y - p->y) >> 8, rr = PUCK_R + PAD_R;
	int d2, d, nx, ny;
	long rvx, rvy, dot;

	if (dx >= rr || dx <= -rr || dy >= rr || dy <= -rr)	/* (nowhere near: most steps) */
		return 0;
	d2 = (short)dx * (short)dx + (short)dy * (short)dy;
	if (d2 >= rr * rr)
		return 0;
	d = isqrt(d2);
	if (!d)
		d = 1, dx = 0, dy = p->kind == 1 ? 1 : -1;
	nx = dx * 256 / d;
	ny = dy * 256 / d;
	/* (out of it, touching) */
	puck.x = p->x + (long)nx * rr;
	puck.y = p->y + (long)ny * rr;
	rvx = puck.vx - p->vx;
	rvy = puck.vy - p->vy;
	dot = (rvx * nx + rvy * ny) >> 8;
	if (dot < 0) {				/* (coming together: bounced, 0.9) */
		rvx -= dot * nx * 486 >> 16;
		rvy -= dot * ny * 486 >> 16;
		puck.vx = rvx + p->vx;
		puck.vy = rvy + p->vy;
	}
	return dot < -24;
}

/*
 * Your paddle where the mouse puts it, each frame: not after it at a top
 * speed (it lagged, and a fast move was a jump of a frame or two). Between
 * frames the physics' steps take it there in equal parts (glide, from
 * the main loop), each a few short moves at most G_MAX apart, the puck
 * looked at after each -- a fast swipe can't pass through it. Its speed
 * (how hard it strikes) is how far it went a step.
 */
#define G_MAX	(20L << 8)		/* (units, 1/256: under the puck's and
					 * paddle's radii together) */
static long g_dx, g_dy;			/* each step's share of the way */

/* (x, y) kept in your half, inside the sides -- and in front of your end,
 * but for the goal's mouth: a quarter of the paddle into it, where what
 * goes behind the end fits the mouth (less toward its sides) */
#define DEEP	(PAD_R / 2)			/* (a quarter of its width) */
#define DEEP_X	(GOAL - 28)			/* (its part behind the end, 28 a side
						 * that deep, inside the mouth) */
static void you_keep(long *x, long *y)
{
	long lo, hi = (long)(TL / 2 - PAD_R) << 8;
	long side = (long)(TW / 2 - PAD_R) << 8;
	int ax;

	if (*x < -side)
		*x = -side;
	if (*x > side)
		*x = side;
	ax = (*x < 0 ? -*x : *x) >> 8;
	if (ax <= DEEP_X)
		lo = PAD_R - DEEP;
	else if (ax < GOAL)
		lo = PAD_R - DEEP + (ax - DEEP_X) * DEEP / (GOAL - DEEP_X);
	else
		lo = PAD_R;
	lo <<= 8;
	if (*y < lo)
		*y = lo;
	if (*y > hi)
		*y = hi;
}

/* this frame's n steps: each one's share of the way to the mouse */
static void glide(int n)
{
	long tx = you_tx, ty = you_ty;

	you_keep(&tx, &ty);
	if (n < 1)
		n = 1;
	tx -= you.x, ty -= you.y;
	if (n == 1) {				/* (at 60 a second: a step a frame) */
		g_dx = tx;
		g_dy = ty;
	} else if (n == 2) {			/* (a frame missed: halves, not a
						 * divide -- a library call; as it rounds) */
		g_dx = (tx + (tx < 0)) >> 1;
		g_dy = (ty + (ty < 0)) >> 1;
	} else {
		g_dx = tx / n;
		g_dy = ty / n;
	}
}

static int hit(struct thing *p);

/* a step's share, in moves of at most G_MAX; 1: the puck struck */
static int you_step(void)
{
	long ax = g_dx < 0 ? -g_dx : g_dx, ay = g_dy < 0 ? -g_dy : g_dy, m = ax > ay ? ax : ay;
	int k = 1, i, struck = 0;

	while (m > (long)k * G_MAX)
		k++;
	you.vx = g_dx >> STEP_SH;
	you.vy = g_dy >> STEP_SH;
	for (i = 0; i < k; i++) {
		you.x += k == 1 ? g_dx : g_dx / k;	/* (one, mostly: no divide) */
		you.y += k == 1 ? g_dy : g_dy / k;
		struck |= hit(&you);
	}
	you_keep(&you.x, &you.y);
	return struck;
}

/* a paddle toward (tx, ty), at most v a ms, kept in its half */
static void steer(struct thing *p, long tx, long ty, long v, int ms)
{
	long dx = tx - p->x, dy = ty - p->y, m = ms == STEP ? v << STEP_SH : v * ms;

	long lo = (long)(p->kind == 1 ? PAD_R : TL / 2 + PAD_R) << 8;
	long hi = (long)(p->kind == 1 ? TL / 2 - PAD_R : TL - PAD_R) << 8;
	long ox = p->x, oy = p->y;

	if (dx > m)
		dx = m;
	if (dx < -m)
		dx = -m;
	if (dy > m)
		dy = m;
	if (dy < -m)
		dy = -m;
	p->x += dx;
	p->y += dy;
	if (p->x < (long)(-TW / 2 + PAD_R) << 8)
		p->x = (long)(-TW / 2 + PAD_R) << 8;
	if (p->x > (long)(TW / 2 - PAD_R) << 8)
		p->x = (long)(TW / 2 - PAD_R) << 8;
	if (p->y < lo)
		p->y = lo;
	if (p->y > hi)
		p->y = hi;
	if (ms == STEP) {			/* (the usual: no divide, a library call here) */
		p->vx = (p->x - ox) >> STEP_SH;
		p->vy = (p->y - oy) >> STEP_SH;
	} else {
		p->vx = (p->x - ox) / ms;
		p->vy = (p->y - oy) / ms;
	}
}

/*
 * A computer player's mind (the opponent's, and yours with A): where to go,
 * looked at again each reaction time. Its end: far (theirs) or near.
 */
static void think(struct thing *p, long *tx, long *ty, long *tt, long t, int react, int err_max, int far)
{
	long px = puck.x, py = far ? puck.y : ((long)TL << 8) - puck.y;	/* (seen from its end) */
	long me = far ? p->y : ((long)TL << 8) - p->y, vy = far ? puck.vy : -puck.vy;
	long home = (long)(TL - 70) << 8, ay;
	int err;

	if (t - *tt < react)
		return;
	*tt = t;
	err = err_max ? (rand() % (2 * err_max + 1)) - err_max : 0;
	if (py > (long)(TL - PAD_R - PUCK_R - 6) << 8) {
		/* (against its own end, where it can't get behind it: struck from
		 * the side toward the middle, then backed off -- pushed slowly, it
		 * was pinned in a corner for good) */
		long rr = (long)(PUCK_R + PAD_R) << 8, sx = px > 0 ? 1 : -1;
		long ddx = p->x - px, ddy = me - py;

		if (ddx < 0)
			ddx = -ddx;
		if (ddy < 0)
			ddy = -ddy;
		if (ddx < rr + (6L << 8) && ddy < rr + (6L << 8)) {
			*tx = px - sx * rr;		/* (touching: off, toward the middle) */
			ay = py - rr - (30L << 8);
		} else {
			*tx = px - sx * (rr * 2 / 3);
			ay = py - rr * 2 / 3;
		}
	} else if (py > (long)(TL / 2) << 8) {
		/* (in its half: from behind it, toward the other goal -- unless
		 * it's coming at its goal fast: in front of the goal, then) */
		if (vy > 60 && py > me - (40L << 8)) {
			*tx = px / 2 + ((long)err << 8);
			ay = home;
		} else {
			*tx = px + ((long)err << 8) + (px > 0 ? (6L << 8) : -(6L << 8));
			ay = py + ((long)(PUCK_R + PAD_R - 4) << 8);
		}
	} else {				/* (the other half: back home, shadowing it) */
		*tx = px / 2 + ((long)err << 8);
		ay = home;
	}
	*ty = far ? ay : ((long)TL << 8) - ay;
}

#define MAXV	420			/* the puck's top speed, 1/256 unit a ms */

/* STEP ms of everything */
static void step(long t)
{
	long minx = (long)(-TW / 2 + PUCK_R) << 8, maxx = (long)(TW / 2 - PUCK_R) << 8;
	int gx;

	if (demo) {
		think(&you, &you_tx, &you_ty, &demo_t, t, 120, 16, 0);
		steer(&you, you_tx, you_ty, 200, STEP);
	}
	think(&them, &them_tx, &them_ty, &them_t, t, them_react, them_err, 1);
	steer(&them, them_tx, them_ty, them_speed, STEP);

	puck.x += puck.vx << STEP_SH;
	puck.y += puck.vy << STEP_SH;
	puck.vx -= (puck.vx >> 8) + (puck.vx >> 10);	/* (the air's little drag: 5/1024 a
							 * 16 ms step, its speed half in some 2.2 s --
							 * 1/128 was 1.4: it stopped too soon) */
	puck.vy -= (puck.vy >> 8) + (puck.vy >> 10);
	/* (the paddles first: a hit pushes the puck out of one, maybe past a
	 * wall, which then puts it back) */
	/* (a strike: a blip, yours a little higher; a wall: a quiet tick, if
	 * it's moving) */
	if (demo ? hit(&you) : you_step())
		sfx(2, 740, 45, 160);
	if (hit(&them))
		sfx(2, 590, 45, 150);
	if (puck.x < minx) {
		if (puck.vx < -24)
			sfx(1, 1200, 15, 70);
		puck.x = minx, puck.vx = -puck.vx * 15 / 16;
	}
	if (puck.x > maxx) {
		if (puck.vx > 24)
			sfx(1, 1200, 15, 70);
		puck.x = maxx, puck.vx = -puck.vx * 15 / 16;
	}
	/* (the ends: through the goal's mouth, else bounced) */
	gx = (puck.x < 0 ? -puck.x : puck.x) >> 8;
	if (gx < GOAL - PUCK_R / 2) {
		if (puck.y < -((long)PUCK_R << 8)) {
			goal(2);
			return;
		}
		if (puck.y > (long)(TL + PUCK_R) << 8) {
			goal(1);
			return;
		}
	} else {
		if (puck.y < (long)PUCK_R << 8) {
			if (puck.vy < -24)
				sfx(1, 1200, 15, 70);
			puck.y = (long)PUCK_R << 8, puck.vy = -puck.vy * 15 / 16;
		}
		if (puck.y > (long)(TL - PUCK_R) << 8) {
			if (puck.vy > 24)
				sfx(1, 1200, 15, 70);
			puck.y = (long)(TL - PUCK_R) << 8, puck.vy = -puck.vy * 15 / 16;
		}
	}
	if (puck.vx > MAXV)
		puck.vx = MAXV;
	if (puck.vx < -MAXV)
		puck.vx = -MAXV;
	if (puck.vy > MAXV)
		puck.vy = MAXV;
	if (puck.vy < -MAXV)
		puck.vy = -MAXV;
}

/* the mouse at x, y: where your paddle's to go */
static void aim(int x, int y)
{
	int z;

	if (y > yn)
		y = yn;
	if (y < yf)
		y = yf;
	z = z_row[y];
	if (z < 0)
		z = 0;
	you_ty = (long)z << 8;
	/* (the x at that depth: back through its scale) */
	{
		static int lz = -1;
		static long inv;	/* (2^24 / its scale: the divide once a depth,
					 * not each move -- a library call) */

		if (z != lz)
			lz = z, inv = (1L << 24) / xm_z[z];
		you_tx = ((long)(x - cx) * inv) >> 8;
	}
}

/* ---- the app ---- */

int main(void)
{
	struct nug_event e;
	long last, next = 0, carry = 0, t, el, drawn_t = 0, cap_t = -1000, status_t = 0, ev0 = 0;
	int i, r, smooth, skip_poll = 0, ne, tall, was_direct = 0;

	if (nug_init() < 0 || !(bg = bg_raw = calloc(BG_H * BG_B + 2, 1)) || !(tilebuf = calloc(TILE_H * TILE_W / 16, 2)))
		return 1;
	t_buf = (unsigned char *)tilebuf;
	clock_open();
	nug_about("Chuck-a Puck\n"
		  "Air hockey against the computer.\n"
		  "Part of Nugget Linux.");
	fh = nug_font_h(NUG_SYSTEM);
	tall = nug_screen_h < nug_screen_w / 2 + 40;	/* (the Lisa's tall pixels) */
	fy = fh + 10;
	/* (seen from low down, close to your end: the far end under a third
	 * of the near one's width, and the table the lower part of the
	 * window, the opponent's room above it) */
	if (tall) {
		ww = 520, hn = 245, hf = 74;
		yf = fy + 92, yn = yf + 176;
	} else {
		ww = 470, hn = 220, hf = 66;
		yf = fy + 100, yn = yf + 170;
	}
	wh = yn + 14;
	/* (room for the menu bar and the window's title: the Plus's 342
	 * lines take a table a little shorter) */
	if (wh > nug_screen_h - 52) {
		yn -= wh - (nug_screen_h - 52);
		wh = nug_screen_h - 52;
	}
	cx = ww / 2;
	make_tables();
	puck.r = PUCK_R, puck.kind = 0;
	you.r = PAD_R, you.kind = 1;
	them.r = PAD_R, them.kind = 2;
	sprites_all();
	srand(time(NULL) ^ getpid());
	new_game();
	running = 0;
	said = "Click to start";
	nug_item_keys(NUG_FILE, "New Game", 'N', "N");
	nug_item(NUG_FILE, "-", 0, 0);
	nug_help("Chuck-a Puck",
		 "Chuck-a Puck\n"
		 "Air hockey against the computer. Get the puck into the\n"
		 "far goal, and keep it out of yours. First to 7 wins.\n"
		 "\n"
		 "Your paddle (the near one) follows the mouse, in your\n"
		 "half of the table. The faster it's moving when it meets\n"
		 "the puck, the harder the puck goes.\n"
		 "Click to start.\n"
		 "\n"
		 "P or Escape pauses (and gives the pointer back).\n"
		 "N starts a new game. F shows the frame rate.\n"
		 "C: your paddle a square that inverts what's under it.\n"
		 "A lets the computer play your paddle too (A again: you play).");
	if ((win = nug_window(ww, wh, NUG_REDRAWS | NUG_DIRECT | NUG_MOVES | NUG_NOPOINTER,
			      "Chuck-a Puck")) < 0)
		return 1;
	last = now_ms();
	t = last;
	for (;;) {
		long w = next - t;

		if (w < 0 || w > FRAME) {
			w = 0;
			if (!(running && !paused && nug_direct(win)))
				sched_yield();
		}
		/* (nothing moving: wait for an event) */
		if ((!running && !point_t) || paused || over)
			w = !paused && (you.x != you_tx || you.y != you_ty) ? FRAME : -1;	/* (your paddle on its way: drawn there) */
		/* (in play, or between points -- the paddle still yours: the mouse
		 * kept, not the desktop's a moment, the frames as in play: given
		 * back after each goal, its moves through the desktop cost a game
		 * second most of a second, 17 frames) */
		smooth = (running || (point_t && !over)) && !paused && nug_direct(win);
		if (smooth)
			w = 0;
		/* (in play, on the screen itself: the mouse read here) */
		if (smooth && !demo) {
			if (!nug_captured(win) && (t - cap_t >= 1000 || t < cap_t)) {
				cap_t = t;
				nug_capture(win, 1);
			}
		} else
			nug_capture(win, 0);
		nug_game(smooth && nug_captured(win));	/* (the tick half as often in play) */
		/* (the mouse read here: looked at each time round, and all that's
		 * waiting taken -- one event each third time round, the paddle
		 * went to where the mouse was a while before, in jumps) */
		ne = 0;
		ev0 = tm();
		if (smooth && !nug_captured(win) && ++skip_poll < 3) {
			r = 0;
			e.type = NUG_NONE;
		} else {
			skip_poll = 0;
	again:
			r = nug_event(&e, w);
		}
		if (r < 0)
			break;
		if (r > 0)
			switch (e.type) {
			case NUG_DOWN:
				if (!demo)
					aim(e.x, e.y);
				if (!started && !over) {
					started = 1;
					serve(1);
				}
				break;
			case NUG_DRAG:
			case NUG_MOVE:
				n_moves++;
				if (!demo)
					aim(e.x, e.y);
				break;
			case NUG_KEY:
				for (i = 0; i < e.n; i++) {
					char c = e.key[i];

					if (c == 'p' || c == 'P') {
						if (!over && started)
							paused = !paused;
						draw_status();
					} else if (c == 033) {
						if (running && !paused) {
							paused = 1;
							draw_status();
						}
						i = e.n;	/* (an arrow's ESC [ x: all of it) */
					} else if (c == 'n' || c == 'N') {
						nug_sound_stop();
						new_game();
						started = 1;
						draw_all();
					} else if (c == 'a' || c == 'A') {
						demo = !demo;
						if (!started && !over) {
							started = 1;
							serve(1);
						}
					} else if (c == 'c' || c == 'C') {
						classic = !classic;	/* (your paddle: the square, or the paddle) */
						draw_all();
					} else if (c == 'f' || c == 'F') {
						show_fps = !show_fps;
						draw_status();
					} else if (c == 'Q' - '@' || c == 'W' - '@')
						return 0;
				}
				break;
			case NUG_EXPOSE:
				n_expose++;
				nug_clip(win, e.x, e.y, e.x1, e.y1);
				draw_all();
				nug_clip_off();
				break;
			case NUG_MENU:
				if ((e.x == NUG_MHELP || e.x == NUG_MABOUT) && running && !paused) {
					paused = 1;
					draw_status();
				}
				break;
			case NUG_DONE:
				if (e.x == 2)	/* (the last frame's drawn) */
					in_flight = 0;
				break;
			case NUG_CLOSED:
				return 0;
			}
		if (r > 0 && smooth && ++ne < 8) {	/* (and the next, if one's there) */
			w = 0;
			goto again;
		}
		t = now_ms();
		t_ev += tm() - ev0;
		if (w < 0)
			last = t;
		if (t >= next)
			next = t + FRAME;
		el = t - last;
		last = t;
		if (point_t && t >= point_t && !paused) {	/* (after a goal: the next serve) */
			point_t = 0;
			serve(point_to);
		}
		if (running && !paused) {
			long n = el + carry, p0 = tm();

			if (n > 200)
				n = 200;
			glide(n / STEP);		/* (your paddle: to the mouse, over these steps) */
			for (; n >= STEP && running; n -= STEP)
				step(t);
			carry = n;
			sfx_flush(t);
			t_phys += tm() - p0;
		} else if (!paused) {			/* (between points: the paddles still move) */
			if (demo)
				steer(&you, you_tx, you_ty, 520, el > 0 ? (el > 200 ? 200 : el) : 1);
			else {
				long x = you_tx, y = you_ty;	/* (where the mouse is) */

				you_keep(&x, &y);
				you.x = x, you.y = y;
				you.vx = you.vy = 0;
			}
		}
		if (t - fps_t >= 1000) {
			fps = frames * 1000 / (t - fps_t);
			frames = 0;
			f_drawn = n_drawn;
			f_moves = n_moves;

			f_ms = n_drawn ? t_draw / n_drawn : 0;
			f_draw = rows_ms(t_draw), f_spin = rows_ms(t_spin), f_phys = rows_ms(t_phys), f_ev = rows_ms(t_ev);
			n_drawn = n_moves = 0;
			t_draw = t_spin = t_phys = t_ev = 0;
			f_expose = n_expose, n_expose = 0;
			if (vblp) {
				static unsigned long i0, i1;

				f_irq = vblp[1] - i0, f_irq2 = vblp[2] - i1;
				i0 = vblp[1], i1 = vblp[2];
			}
			fps_t = t;

			if (show_fps && running && t - status_t >= 1000)
				draw_status(), status_t = t;
		}
		if (!smooth && t - drawn_t < FRAME * 3 / 4)
			continue;
		/*
		 * Drawn on the screen itself: at once. Through the desktop: a
		 * frame, then nothing more till it says it's drawn it (NUG_DONE
		 * 2) -- unpaced, frames queued there, and drawn after the ones
		 * made on the screen itself once that was ours again: old
		 * pucks and paddles left about. Ours again: all of it, once.
		 */
		if (in_flight && t - flight_t > 500)
			in_flight = 0;		/* (given up on: lost) */
		if (in_flight)
			continue;
		if (smooth && vblp) {	/* (a frame a blank: the mouse's moves and the steps
					 * first, then the blank, then drawn -- the beam at the
					 * top, above all of it, nothing to wait for. The
					 * blank first, the steps after, the beam was down
					 * among the paddles by then: a wait for it to pass,
					 * a blank missed, the paddle behind the mouse) */
			static unsigned long seen;
			unsigned long v;

			long s0 = tm();

			while ((v = *vblp) == seen)
				;
			seen = v;
			t_spin += tm() - s0;
			if (beam_ok)
				bl_mark(v);
		}
		drawn_t = t;
		if (nug_direct(win) && !was_direct)
			draw_all();
		else {
			long d0 = tm();

			n_rend = 0;
			draw_things(0);
			t_draw += tm() - d0;
			if (n_rend)
				n_drawn++;
		}
		was_direct = nug_direct(win);
		if (!was_direct) {
			nug_sync();
			in_flight = 1;
			flight_t = t;
		}
		frames++;
	}
	return 0;
}
