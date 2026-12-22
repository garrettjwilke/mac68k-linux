/*
 * Scribble: a paint program for the desktop (nugapp.h), as MacPaint and
 * MS Paint were: 1 bit, black on white.
 *
 * Tools (the palette at the left): select (a rectangle: drag it to move
 * it; Cut, Copy, Paste, Clear), pencil, brush, eraser, spray, text (the
 * fixed font: click, then type), line, rectangle, filled rectangle, oval,
 * filled oval, paint bucket. Under them, three sizes (the brush's, the
 * eraser's, a line's). Along the bottom, the patterns the brush, the
 * spray, the bucket and the filled shapes paint with. Shift with a shape:
 * a square, a circle, a line on 45 degrees.
 *
 * File: New, Open..., Save, Save As..., Close -- MacPaint documents
 * (FrogSurf's saved pictures; the desktop's wallpapers: one saved in the
 * hard disk's Wallpapers folder is one) or PBM (P4) files, a name ending
 * .pbm, which any modern tool reads; on the RAM disk or the apps disk (the
 * Lisa's ProFile, the Mac's hard disk: a "Please Wait" window while it's
 * busy). Edit: Undo (one level: again,
 * it's redone), Cut, Copy, Paste, Clear, Select All, Canvas Size... (320 x
 * 176 up to 640 x 320, if there's room: a bigger canvas and its undo copy
 * are each a run of memory, and beside the desktop a 2 MB Lisa may have none
 * that long -- the desktop's kept copies of apps let go first; a picture
 * opened makes it its own, up to the screen's, if there's room). The window can be resized: scroll bars when
 * the canvas isn't all shown. The clipboard is the desktop's: a picture
 * (/tmp/.scribble-clip, a PBM) or text (/tmp/.clipboard, NugEdit's),
 * whichever was put there last; text is typed in at the text tool's caret,
 * or else pasted as a picture of it. Command keys as on the Mac. Its close
 * box asks before unsaved changes go. A picture given as its argument (a
 * path, or ProFile:Folder:name) is opened: the desktop gives it a .pbm,
 * a .pntg or a Mac disk's MacPaint document double-clicked.
 *
 * The picture and its undo copy are the app's (the canvas: 400 x 224 on
 * the Lisa at first, 11 KB each; 25 KB each at 640 x 320); memory from
 * mmap, not malloc (malloc brings sysconf, which brings stdio: 6 KB of a
 * program that's all RAM). The
 * window keeps no picture in the desktop (NUG_REDRAWS): an expose sends
 * that part of the canvas. While a line or
 * shape is dragged it's shown inverted on the screen only, and drawn into
 * the canvas when the button's let go.
 */
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include "nugapp.h"
#include "font6x13.h"		/* (the desktop's fixed font: the text tool's) */

#define FW	6
#define FH	13
#define PIC_CLIP	"/tmp/.scribble-clip"	/* the clipboard: a picture */
#define TEXT_CLIP	"/tmp/.clipboard"	/* ...or text (the desktop's) */

/* ---- the layout ---- */

#define STRIP	0		/* (its menus are the menu bar's now: no strip) */
#define TB	24		/* a tool's box */
#define TX0	4		/* the palette */
#define TY0	(STRIP + 4)
#define CX	56		/* the canvas, in the window (on a byte) */
#define CY	(STRIP + 4)
#define PATW	20		/* a pattern's box */
#define PATH	14

static int cw, ch, cstride;	/* the canvas: its size; bytes a row */
static int ww, wh;		/* the window */
static int sizes_y, pats_y;
/* the view: the part of the canvas shown (vx a multiple of 16), and the
 * scroll bars when it's not all of it */
#define SB	12
static int vx, vy, vw, vh, hsb, vsb;
static int sb_drag, sb_grab;	/* (a thumb dragged: 1 across, 2 down) */

enum { T_SELECT, T_PENCIL, T_BRUSH, T_ERASER, T_SPRAY, T_TEXT, T_LINE, T_RECT, T_FRECT,
       T_OVAL, T_FOVAL, T_FILL, NT };

/* the tools' pictures: 16 x 16 (those with slants drawn ~11 high: the
 * Lisa's pixels are tall) */
static const unsigned short ticons[NT][16] = {
	{ 0x0000, 0x7776, 0x4002, 0x0000, 0x4002, 0x4002, 0x0000, 0x4002,	/* select */
	  0x4002, 0x0000, 0x4002, 0x4002, 0x0000, 0x4002, 0x6eee, 0x0000 },
	{ 0x0000, 0x0018, 0x0024, 0x0044, 0x0088, 0x0110, 0x0220, 0x0440,	/* pencil */
	  0x0880, 0x1100, 0x2200, 0x3400, 0x3800, 0x6000, 0x4000, 0x0000 },
	{ 0x0000, 0x0006, 0x000e, 0x001c, 0x0038, 0x0070, 0x00e0, 0x0140,	/* brush */
	  0x0280, 0x0e00, 0x1f00, 0x3f00, 0x3e00, 0x7c00, 0x7000, 0x0000 },
	{ 0x0000, 0x0000, 0x0000, 0x07fe, 0x0806, 0x100a, 0x3ff2, 0x2014,	/* eraser: a block */
	  0x2014, 0x2018, 0x3ff0, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000 },
	{ 0x0000, 0x0120, 0x0404, 0x1010, 0x0240, 0x0003, 0x1e07, 0x1e0e,	/* spray */
	  0x0c1c, 0x1e38, 0x1e70, 0x1e00, 0x1e00, 0x1e00, 0x1e00, 0x0000 },
	{ 0x0000, 0x0000, 0x0000, 0x0380, 0x0380, 0x06c0, 0x06c0, 0x0c60,	/* text: an A */
	  0x0c60, 0x1ff0, 0x1830, 0x3018, 0x3018, 0x783c, 0x0000, 0x0000 },
	{ 0x0000, 0x4000, 0x2000, 0x1000, 0x0800, 0x0400, 0x0200, 0x0100,	/* line */
	  0x0080, 0x0040, 0x0020, 0x0010, 0x0008, 0x0004, 0x0002, 0x0000 },
	{ 0x0000, 0x0000, 0x7ffe, 0x4002, 0x4002, 0x4002, 0x4002, 0x4002,	/* rectangle */
	  0x4002, 0x4002, 0x4002, 0x4002, 0x4002, 0x7ffe, 0x0000, 0x0000 },
	{ 0x0000, 0x0000, 0x7ffe, 0x7ffe, 0x7ffe, 0x7ffe, 0x7ffe, 0x7ffe,	/* filled */
	  0x7ffe, 0x7ffe, 0x7ffe, 0x7ffe, 0x7ffe, 0x7ffe, 0x0000, 0x0000 },
	{ 0x0000, 0x0000, 0x07e0, 0x1818, 0x2004, 0x4002, 0x4002, 0x4002,	/* oval */
	  0x4002, 0x4002, 0x2004, 0x1818, 0x07e0, 0x0000, 0x0000, 0x0000 },
	{ 0x0000, 0x0000, 0x07e0, 0x1ff8, 0x3ffc, 0x7ffe, 0x7ffe, 0x7ffe,	/* filled oval */
	  0x7ffe, 0x7ffe, 0x3ffc, 0x1ff8, 0x07e0, 0x0000, 0x0000, 0x0000 },
	{ 0x0000, 0x0000, 0x0780, 0x0840, 0x1720, 0x2890, 0x4848, 0x842c,	/* bucket: tipped, */
	  0x424e, 0x218e, 0x110e, 0x0a04, 0x0404, 0x0000, 0x0000, 0x0000 },	/* pouring */
};

static const unsigned char pats[16][8] = {
	{ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF },
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
	{ 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55 },
	{ 0x88, 0x22, 0x88, 0x22, 0x88, 0x22, 0x88, 0x22 },
	{ 0x77, 0xDD, 0x77, 0xDD, 0x77, 0xDD, 0x77, 0xDD },
	{ 0x80, 0x00, 0x08, 0x00, 0x80, 0x00, 0x08, 0x00 },
	{ 0xFF, 0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF, 0x00 },
	{ 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA },
	{ 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80 },
	{ 0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01 },
	{ 0xFF, 0x80, 0x80, 0x80, 0xFF, 0x08, 0x08, 0x08 },
	{ 0x81, 0x42, 0x24, 0x18, 0x18, 0x24, 0x42, 0x81 },
	{ 0xF0, 0xF0, 0xF0, 0xF0, 0x0F, 0x0F, 0x0F, 0x0F },
	{ 0xCC, 0xCC, 0x33, 0x33, 0xCC, 0xCC, 0x33, 0x33 },
	{ 0x22, 0x00, 0x88, 0x00, 0x22, 0x00, 0x88, 0x00 },
	{ 0x10, 0x28, 0x44, 0x82, 0x44, 0x28, 0x10, 0x00 },
};

static const int brush_px[3] = { 2, 5, 9 }, eraser_px[3] = { 6, 10, 16 }, line_px[3] = { 1, 2, 4 };

/* ---- the state ---- */

static int win, dwin = -1;		/* the window, the dialog's */
static unsigned char *cv, *un;		/* the canvas, its undo copy */
static int tool = T_PENCIL, size = 1, pat;
static int dirty, has_undo;
static char doc_name[40] = "", doc_where;	/* 'h' Home (/root), 'r' RAM disk, 'p' ProFile */
static char doc_dir[80];		/* (folder: "" or "A:B:" on Mac, "A/B/" on Home) */
static char pf_name[32];			/* the ProFile's, or "" */

/* the button held: where it went down, where it is, last */
static int down, ax, ay, lx, ly, shift_held, pencil_ink;
/* a shape's outline shown inverted on the screen (screen only) */
static int pv_on, pv_kind, pv_x0, pv_y0, pv_x1, pv_y1;
/* the selection (the canvas's coordinates, x1, y1 past) and its move */
static int sel_on, sx0, sy0, sx1, sy1, moving, ox0, oy0, ox1, oy1, mvx, mvy;
static unsigned char *flt;		/* (what's moved: its rows of fbytes) */
static int fw, fhh, fbytes;
/* the text being typed */
static int txt_on, tx, ty, tcol;
/* what changed in the canvas, to send (x1, y1 past) */
static int dx0, dy0, dx1, dy1, dch;
static int menu_t = -1;		/* (mi_en's: which menu it's asked about) */

static int shift_state(void)
{
	static int fd = -2;
	char c = 6;

	if (fd == -2)
		fd = open("/dev/tty0", O_RDONLY);
	return fd >= 0 && ioctl(fd, TIOCLINUX, &c) == 0 ? c : 0;
}

/* ---- memory: mmap's (see above) ---- */

static void *zalloc(int n)
{
	void *p = mmap(0, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	return p == MAP_FAILED ? NULL : p;
}

static int flt_size;

static void flt_free(void)
{
	if (flt)
		munmap(flt, flt_size);
	flt = NULL;
}

static unsigned char *flt_alloc(int n)
{
	flt_free();
	flt_size = n;
	return flt = zalloc(n);
}

/* ---- the canvas ---- */

static int px(int x, int y)
{
	return cv[y * cstride + (x >> 3)] >> (7 - (x & 7)) & 1;
}

static void pset(int x, int y, int v)
{
	unsigned char *p, m;

	if (x < 0 || y < 0 || x >= cw || y >= ch)
		return;
	p = &cv[y * cstride + (x >> 3)];
	m = 0x80 >> (x & 7);
	*p = v ? *p | m : *p & ~m;
}

static int patpx(int x, int y) { return pats[pat][y & 7] >> (7 - (x & 7)) & 1; }

static void changed(int x0, int y0, int x1, int y1)
{
	if (x0 < 0)
		x0 = 0;
	if (y0 < 0)
		y0 = 0;
	if (x1 > cw)
		x1 = cw;
	if (y1 > ch)
		y1 = ch;
	if (x0 >= x1 || y0 >= y1)
		return;
	if (!dch) {
		dx0 = x0, dy0 = y0, dx1 = x1, dy1 = y1, dch = 1;
		return;
	}
	if (x0 < dx0) dx0 = x0;
	if (y0 < dy0) dy0 = y0;
	if (x1 > dx1) dx1 = x1;
	if (y1 > dy1) dy1 = y1;
}

/* part of the canvas to the window (whole u16s: a bitmap's rows) */
static void send(int x0, int y0, int x1, int y1)
{
	static unsigned short tmp[768];
	int words, rows, y;

	if (x0 < vx)
		x0 = vx;
	if (x1 > vx + vw)
		x1 = vx + vw;
	if (y0 < vy)
		y0 = vy;
	if (y1 > vy + vh)
		y1 = vy + vh;
	x0 &= ~15;
	x1 = (x1 + 15) & ~15;		/* (vx, vw and cw: multiples of 16) */
	if (x0 >= x1 || y0 >= y1)
		return;
	words = (x1 - x0) / 16;
	rows = (int)(sizeof(tmp) / 2) / words;
	for (y = y0; y < y1; y += rows) {
		int n = y1 - y < rows ? y1 - y : rows, r;

		for (r = 0; r < n; r++)
			memcpy(tmp + r * words, cv + (y + r) * cstride + x0 / 8, words * 2);
		nug_bits(win, CX + x0 - vx, CY + y - vy, x1 - x0, n, tmp, NUG_COPY);
	}
}

static void xor_preview(void);
static void xor_marquee(void);

/* what changed, sent (the inverted outline taken off first, put back
 * after: it's on the screen, not in the canvas) */
static void flush(void)
{
	int m = sel_on && !moving;

	if (!dch)
		return;
	if (m)
		xor_marquee();
	send(dx0, dy0, dx1, dy1);
	if (m)
		xor_marquee();
	dch = 0;
}

static void snapshot(void)
{
	memcpy(un, cv, cstride * ch);
	has_undo = 1;
}

/* a row's x0 to x1 (past) inked: 1 black, 0 white, -1 the pattern -- a
 * byte at a time, masked at its ends (a pixel at a time, a stroke of the
 * big brush was behind the pointer) */
static void span(int y, int x0, int x1, int ink)
{
	unsigned char *r, pb;
	int b, b1;

	if (y < 0 || y >= ch)
		return;
	if (x0 < 0)
		x0 = 0;
	if (x1 > cw)
		x1 = cw;
	if (x0 >= x1)
		return;
	r = cv + y * cstride;
	pb = ink < 0 ? pats[pat][y & 7] : ink ? 0xff : 0;
	b1 = (x1 - 1) >> 3;
	for (b = x0 >> 3; b <= b1; b++) {
		unsigned char m = 0xff;

		if (b == x0 >> 3)
			m &= 0xff >> (x0 & 7);
		if (b == b1)
			m &= 0xff << (7 - ((x1 - 1) & 7));
		r[b] = (r[b] & ~m) | (pb & m);
	}
}

static void brush(int x, int y, int n, int ink)	/* a square, n across, around x, y */
{
	int j, h = n / 2;

	for (j = 0; j < n; j++)
		span(y - h + j, x - h, x - h + n, ink);
	changed(x - h, y - h, x - h + n, y - h + n);
}

/* along a line, a dab at each point (Bresenham's) */
static void along(int x0, int y0, int x1, int y1, void (*dab)(int, int))
{
	int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0;
	int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;

	for (;;) {
		int e2 = 2 * e;		/* (once, before either step) */

		dab(x0, y0);
		if (x0 == x1 && y0 == y1)
			break;
		if (e2 >= dy) {
			e += dy;
			x0 += sx;
		}
		if (e2 <= dx) {
			e += dx;
			y0 += sy;
		}
	}
}

static int line_w;
static void dab_pencil(int x, int y) { pset(x, y, pencil_ink); changed(x, y, x + 1, y + 1); }
static void dab_brush(int x, int y) { brush(x, y, brush_px[size], -1); }
static void dab_eraser(int x, int y) { brush(x, y, eraser_px[size], 0); }
static void dab_line(int x, int y) { if (line_w == 1) dab_pencil(x, y); else brush(x, y, line_w, 1); }

static void spray(int x, int y)
{
	static unsigned seed = 12345;
	int i, r = 3 + 3 * size;

	for (i = 0; i < 10 + 6 * size; i++) {
		int a, b;

		do {
			seed = seed * 1103515245 + 12345;
			a = (int)(seed >> 16) % (2 * r + 1) - r;
			seed = seed * 1103515245 + 12345;
			b = (int)(seed >> 16) % (2 * r + 1) - r;
		} while (a * a + b * b > r * r);
		pset(x + a, y + b, patpx(x + a, y + b) | (pat == 1 ? 0 : 1));
	}
	changed(x - r, y - r, x + r + 1, y + r + 1);
}

static void hline(int x0, int x1, int y, int filled)	/* x1 past */
{
	span(y, x0, x1, filled ? -1 : 1);
}

static void norm(int *x0, int *y0, int *x1, int *y1)
{
	int t;

	if (*x1 < *x0)
		t = *x0, *x0 = *x1, *x1 = t;
	if (*y1 < *y0)
		t = *y0, *y0 = *y1, *y1 = t;
}

static void rect_into(int x0, int y0, int x1, int y1, int filled)
{
	int y, t = line_px[size];

	norm(&x0, &y0, &x1, &y1);
	x1++, y1++;
	for (y = y0; y < y1; y++)
		if (filled || y < y0 + t || y >= y1 - t)
			hline(x0, x1, y, filled);
		else {
			hline(x0, x0 + t, y, 0);
			hline(x1 - t, x1, y, 0);
		}
	changed(x0, y0, x1, y1);
}

/*
 * An oval in x0..x1, y0..y1 (both in, in order): each row's half-width,
 * into ow[] (oval_rows), once a row -- each row asked three times, with a
 * square root and divides each, made a drag laggy -- and in 32 bits that
 * hold: (2 half-width)^2 = A^2 (B^2 - dy^2) / B^2, as (A q / B) A / B, where
 * A q / B <= A B (a product of the whole A^2 dy^2, at 640 by 364, didn't fit).
 */
#define MAXOH	(364 + 1)	/* (MAXCH's, below, + 1) */
static short ow[MAXOH];
static int ow_y0, ow_y1;

static void oval_rows(int x0, int y0, int x1, int y1)
{
	long A = x1 - x0, B = y1 - y0, B2 = B * B;
	int y;

	ow_y0 = y0;
	ow_y1 = y1 - y0 < MAXOH ? y1 : y0 + MAXOH - 1;
	for (y = ow_y0; y <= ow_y1; y++) {
		long dy = 2 * y - y0 - y1, q = B2 - dy * dy, v, r = 0, bit = 1L << 30;

		if (!B2) {
			ow[y - y0] = -1;
			continue;
		}
		v = q <= 0 ? 0 : A * q / B * A / B;
		while (bit > v)
			bit >>= 2;
		while (bit) {			/* (its square root) */
			if (v >= r + bit) {
				v -= r + bit;
				r = (r >> 1) + bit;
			} else
				r >>= 1;
			bit >>= 2;
		}
		ow[y - y0] = (short)(r / 2);
	}
}

static int half_w(int y)		/* (oval_rows's), -1 outside it */
{
	return y < ow_y0 || y > ow_y1 ? -1 : ow[y - ow_y0];
}

static void oval_into(int x0, int y0, int x1, int y1, int filled)
{
	int y, cx2, t = line_px[size];

	norm(&x0, &y0, &x1, &y1);
	oval_rows(x0, y0, x1, y1);
	cx2 = x0 + x1;
	for (y = y0; y <= y1; y++) {
		int h = half_w(y), in;

		if (h < 0)
			continue;
		if (filled) {
			hline((cx2 + 1) / 2 - h, cx2 / 2 + h + 1, y, 1);
			continue;
		}
		if (h == 0) {			/* (the top and bottom rows: the middle) */
			hline((cx2 + 1) / 2, cx2 / 2 + 1, y, 0);
			continue;
		}
		/* the outline: as far in as the rows t above and below reach */
		in = h;
		{
			int k, hh;

			for (k = -t; k <= t; k++)
				if ((hh = half_w(y + k)) < in)
					in = hh < 0 ? -1 : hh;
		}
		in = in < 0 ? 0 : in - t + 1;
		if (in < 0)
			in = 0;
		if (in >= h)
			in = h - 1 < 0 ? 0 : h - 1;
		/* (none inside: one span -- two, an even width's middle pixel was
		 * left out, and a fill got out through it) */
		if (in == 0)
			hline((cx2 + 1) / 2 - h, cx2 / 2 + h + 1, y, 0);
		else {
			hline((cx2 + 1) / 2 - h, (cx2 + 1) / 2 - in, y, 0);
			hline(cx2 / 2 + in + 1, cx2 / 2 + h + 1, y, 0);
		}
	}
	changed(x0, y0, x1 + 1, y1 + 1);
}

/*
 * The bucket: the region of the clicked pixel's color, painted with the
 * pattern. First it's made the other color (a scanline fill, which marks
 * where it's been); the pixels that changed from the undo copy are the
 * region, and get the pattern.
 *
 * On the canvas's bytes, a row's address once a row, and 8 pixels at a time
 * where a byte is all one color: a pixel at a time (each a call, and a
 * multiply for its row), filling a canvas took the 68000 a minute, with
 * nothing else done meanwhile -- not even quitting.
 */
#define FPX(r, x)	((r)[(x) >> 3] >> (7 - ((x) & 7)) & 1)

static void bucket(int x, int y)
{
	static short stack[2 * 512];
	int sp = 0, target = px(x, y), i, ymin = y, ymax = y, lost = 0;
	unsigned char all = target ? 0xff : 0x00;	/* (a byte all the target) */

	snapshot();
	stack[sp++] = x;
	stack[sp++] = y;
again:
	while (sp) {
		int yy = stack[--sp], xx = stack[--sp], l, r, up;
		unsigned char *row = cv + yy * cstride;

		if (FPX(row, xx) != target)
			continue;
		l = xx;
		while (l > 0) {
			if (!(l & 7) && l >= 8 && row[(l >> 3) - 1] == all)
				l -= 8;
			else if (FPX(row, l - 1) == target)
				l--;
			else
				break;
		}
		r = xx;
		while (r < cw - 1) {
			if ((r & 7) == 7 && r + 8 < cw && row[(r >> 3) + 1] == all)
				r += 8;
			else if (FPX(row, r + 1) == target)
				r++;
			else
				break;
		}
		/* l..r the other color: the ends' bytes by masks, between whole */
		{
			int bl = l >> 3, br = r >> 3;
			unsigned char ml = 0xff >> (l & 7), mr = 0xff << (7 - (r & 7));

			if (bl == br)
				row[bl] ^= ml & mr;
			else {
				row[bl] ^= ml;
				for (i = bl + 1; i < br; i++)
					row[i] = ~all;
				row[br] ^= mr;
			}
		}
		if (yy < ymin) ymin = yy;
		if (yy > ymax) ymax = yy;
		for (up = -1; up <= 1; up += 2) {
			int y2 = yy + up, in = 0;
			unsigned char *r2;

			if (y2 < 0 || y2 >= ch)
				continue;
			r2 = cv + y2 * cstride;
			for (i = l; i <= r; ) {
				int d;

				if (!(i & 7) && i + 7 <= r && (r2[i >> 3] == all || r2[i >> 3] == (unsigned char)~all)) {
					d = r2[i >> 3] == all;	/* (8 the same) */
					if (d && !in) {
						if (sp < (int)(sizeof(stack) / sizeof(stack[0])) - 2) {
							stack[sp++] = i;
							stack[sp++] = y2;
						} else
							lost = 1;
					}
					in = d;
					i += 8;
					continue;
				}
				d = FPX(r2, i) == target;
				if (d && !in) {
					if (sp < (int)(sizeof(stack) / sizeof(stack[0])) - 2) {
						stack[sp++] = i;
						stack[sp++] = y2;
					} else
						lost = 1;
				}
				in = d;
				i++;
			}
		}
	}
	/*
	 * A seed that found the stack full: whatever of the region it led to,
	 * found again -- each pixel of the color beside one that's changed
	 * (from the undo copy) a seed -- till none's left (a busy region; it
	 * was left half filled)
	 */
	if (lost) {
		int y0 = ymin > 0 ? ymin - 1 : 0, y1 = ymax < ch - 1 ? ymax + 1 : ch - 1, xx;

		lost = 0;
		for (y = y0; y <= y1 && !lost; y++) {
			unsigned char *row = cv + y * cstride;

			for (xx = 0; xx < cw; xx++) {
				int k = y * cstride + (xx >> 3);
				unsigned char m = 0x80 >> (xx & 7);

				if (FPX(row, xx) != target)
					continue;
				if (!((xx > 0 && ((cv[y * cstride + ((xx - 1) >> 3)] ^ un[y * cstride + ((xx - 1) >> 3)]) & (0x80 >> ((xx - 1) & 7)))) ||
				      (xx < cw - 1 && ((cv[y * cstride + ((xx + 1) >> 3)] ^ un[y * cstride + ((xx + 1) >> 3)]) & (0x80 >> ((xx + 1) & 7)))) ||
				      (y > 0 && ((cv[k - cstride] ^ un[k - cstride]) & m)) ||
				      (y < ch - 1 && ((cv[k + cstride] ^ un[k + cstride]) & m))))
					continue;
				if (sp < (int)(sizeof(stack) / sizeof(stack[0])) - 2) {
					stack[sp++] = xx;
					stack[sp++] = y;
				} else
					lost = 1;
			}
		}
		if (sp)
			goto again;
	}
	/* the region (where it differs from the undo copy): the pattern */
	for (y = ymin; y <= ymax; y++) {
		unsigned char *c = cv + y * cstride, *u = un + y * cstride, p = pats[pat][y & 7];

		for (i = 0; i < cstride; i++) {
			unsigned char d = c[i] ^ u[i];

			if (d)
				c[i] = (u[i] & ~d) | (p & d);
		}
	}
	changed(0, ymin, cw, ymax + 1);
	dirty = 1;
}

/* a character of the fixed font into the canvas, its top left at x, y */
static void glyph(int x, int y, int c)
{
	int r, b;

	if (c < 32 || c > 126)
		c = '?';
	for (r = 0; r < FH; r++) {
		unsigned char bits = font6x13[FH * (c - 32) + r];

		for (b = 0; b < FW; b++)
			if (bits & (0x80 >> b))
				pset(x + b, y + r, 1);
	}
	changed(x, y, x + FW, y + FH);
}

/* ---- the selection: what's in it, moved ---- */

static void sel_norm(void)
{
	norm(&sx0, &sy0, &sx1, &sy1);
	if (sx0 < 0) sx0 = 0;
	if (sy0 < 0) sy0 = 0;
	if (sx1 > cw) sx1 = cw;
	if (sy1 > ch) sy1 = ch;
}

/* (a byte at a time, with shifts: a pixel at a time, a big selection
 * moved was seconds a step on a 68000) */
static unsigned char bits_at(const unsigned char *row, int x)	/* 8 from x */
{
	int b = x >> 3, o = x & 7;
	unsigned char v = row[b] << o;

	if (o && b + 1 < cstride)
		v |= row[b + 1] >> (8 - o);
	return v;
}

/* row bits [x0, x1) of the canvas from src (the undo copy) or 0 */
static void row_set(int y, int x0, int x1, const unsigned char *src)
{
	unsigned char *d = cv + y * cstride;
	const unsigned char *s = src ? src + y * cstride : NULL;
	int b0 = x0 >> 3, b1 = (x1 - 1) >> 3, b;

	for (b = b0; b <= b1; b++) {
		unsigned char m = 0xff;

		if (b == b0)
			m &= 0xff >> (x0 & 7);
		if (b == b1)
			m &= 0xff << (7 - ((x1 - 1) & 7));
		d[b] = (d[b] & ~m) | ((s ? s[b] : 0) & m);
	}
}

static void rect_set(int x0, int y0, int x1, int y1, const unsigned char *src)
{
	int y;

	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > cw) x1 = cw;
	if (y1 > ch) y1 = ch;
	if (x0 >= x1)
		return;
	for (y = y0; y < y1; y++)
		row_set(y, x0, x1, src);
	changed(x0, y0, x1, y1);
}

static int lift(int x0, int y0, int x1, int y1)	/* into flt */
{
	int y, j;

	fw = x1 - x0;
	fhh = y1 - y0;
	fbytes = (fw + 7) / 8;
	if (fw <= 0 || fhh <= 0 || !flt_alloc(fbytes * fhh))
		return -1;
	for (y = 0; y < fhh; y++) {
		const unsigned char *row = cv + (y0 + y) * cstride;

		for (j = 0; j < fbytes; j++)
			flt[y * fbytes + j] = bits_at(row, x0 + 8 * j);
		if (fw & 7)		/* (past its width: nothing) */
			flt[y * fbytes + fbytes - 1] &= 0xff << (8 - (fw & 7));
	}
	return 0;
}

static void drop(int x0, int y0)	/* flt into the canvas at x0, y0 */
{
	int x, y, j;

	if (x0 < 0 || x0 + fw > cw) {	/* (off the edge: a pixel at a time) */
		for (y = 0; y < fhh; y++)
			for (x = 0; x < fw; x++)
				pset(x0 + x, y0 + y, flt[y * fbytes + x / 8] >> (7 - (x & 7)) & 1);
		changed(x0, y0, x0 + fw, y0 + fhh);
		return;
	}
	for (y = 0; y < fhh; y++) {
		unsigned char *d;
		int o = x0 & 7;

		if (y0 + y < 0 || y0 + y >= ch)
			continue;
		d = cv + (y0 + y) * cstride + (x0 >> 3);
		for (j = 0; j < fbytes; j++) {
			unsigned char v = flt[y * fbytes + j], m = 0xff;

			if (j == fbytes - 1 && (fw & 7))
				m = 0xff << (8 - (fw & 7));
			d[j] = (d[j] & ~(m >> o)) | ((v & m) >> o);
			if (o)
				d[j + 1] = (d[j + 1] & ~(unsigned char)(m << (8 - o))) |
					   (unsigned char)((v & m) << (8 - o));
		}
	}
	changed(x0, y0, x0 + fw, y0 + fhh);
}

/* (the move: where the moved part was, as it was before -- the undo
 * copy's, but white where the selection was lifted from) */
static void unplace(int x0, int y0, int x1, int y1)
{
	int a0 = x0 > ox0 ? x0 : ox0, b0 = y0 > oy0 ? y0 : oy0;
	int a1 = x1 < ox1 ? x1 : ox1, b1 = y1 < oy1 ? y1 : oy1;

	rect_set(x0, y0, x1, y1, un);
	if (a0 < a1 && b0 < b1)
		rect_set(a0, b0, a1, b1, NULL);
}

/* ---- on the screen only: shapes and the marquee, inverted ---- */

static void inv(int x0, int y0, int x1, int y1)	/* the canvas's coordinates */
{
	if (x0 < vx) x0 = vx;
	if (y0 < vy) y0 = vy;
	if (x1 > vx + vw) x1 = vx + vw;
	if (y1 > vy + vh) y1 = vy + vh;
	if (x0 < x1 && y0 < y1)
		nug_fill(win, CX + x0 - vx, CY + y0 - vy, CX + x1 - vx, CY + y1 - vy, NUG_INVERT);
}

static void inv_rect(int x0, int y0, int x1, int y1)	/* an outline, inclusive */
{
	norm(&x0, &y0, &x1, &y1);
	inv(x0, y0, x1 + 1, y0 + 1);
	if (y1 > y0)
		inv(x0, y1, x1 + 1, y1 + 1);
	if (y1 > y0 + 1) {
		inv(x0, y0 + 1, x0 + 1, y1);
		if (x1 > x0)
			inv(x1, y0 + 1, x1 + 1, y1);
	}
}

/* a line: a run a row (or a column, steep), none overlapping */
static void inv_line(int x0, int y0, int x1, int y1)
{
	int dx = x1 - x0, dy = y1 - y0, adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy, i;

	if (adx >= ady) {
		int sy = dy < 0 ? -1 : 1, rows = ady + 1;

		for (i = 0; i < rows; i++) {
			int a = x0 + (rows > 1 ? (int)((long)dx * (2 * i - 1) / (2 * (rows - 1))) : 0);
			int b = x0 + (rows > 1 ? (int)((long)dx * (2 * i + 1) / (2 * (rows - 1))) : dx);

			if (i == 0)
				a = x0;
			if (i == rows - 1)
				b = x1;
			if (a > b)
				dx = a, a = b, b = dx, dx = x1 - x0;
			inv(a, y0 + sy * i, b + 1, y0 + sy * i + 1);
		}
	} else {
		int sx = dx < 0 ? -1 : 1, cols = adx + 1;

		for (i = 0; i < cols; i++) {
			int a = y0 + (cols > 1 ? (int)((long)dy * (2 * i - 1) / (2 * (cols - 1))) : 0);
			int b = y0 + (cols > 1 ? (int)((long)dy * (2 * i + 1) / (2 * (cols - 1))) : dy);

			if (i == 0)
				a = y0;
			if (i == cols - 1)
				b = y1;
			if (a > b)
				dy = a, a = b, b = dy, dy = y1 - y0;
			inv(x0 + sx * i, a, x0 + sx * i + 1, b + 1);
		}
	}
}

/* a run of rows with the same span, inverted as one (each fill is a message
 * to the desktop: an oval's steep sides are a column of one-pixel spans) */
struct ospan { int a, b, y0, y1; };

static void ospan_add(struct ospan *o, int a, int b, int y)
{
	if (o->y1 == y && o->a == a && o->b == b) {
		o->y1 = y + 1;
		return;
	}
	if (o->y1 > o->y0)
		inv(o->a, o->y0, o->b, o->y1);
	o->a = a, o->b = b, o->y0 = y, o->y1 = y + 1;
}

static void inv_oval(int x0, int y0, int x1, int y1)
{
	struct ospan l = { 0, 0, 0, 0 }, r = { 0, 0, 0, 0 };
	int y, cx2;

	norm(&x0, &y0, &x1, &y1);
	oval_rows(x0, y0, x1, y1);
	cx2 = x0 + x1;
	for (y = y0; y <= y1; y++) {
		int h = half_w(y), a = half_w(y - 1), b = half_w(y + 1), in = a < b ? a : b;

		if (h < 0)
			continue;
		in = in < 0 ? 0 : in;
		if (in >= h)
			in = h ? h - 1 : 0;
		if (h == 0) {
			ospan_add(&l, (cx2 + 1) / 2, cx2 / 2 + 1, y);
			continue;
		}
		if (in == 0) {			/* (one span: the middle too) */
			ospan_add(&l, (cx2 + 1) / 2 - h, cx2 / 2 + h + 1, y);
			continue;
		}
		ospan_add(&l, (cx2 + 1) / 2 - h, (cx2 + 1) / 2 - in, y);
		ospan_add(&r, cx2 / 2 + in + 1, cx2 / 2 + h + 1, y);
	}
	ospan_add(&l, 0, 0, -1);		/* (the last ones out) */
	ospan_add(&r, 0, 0, -1);
}

static void xor_preview(void)
{
	if (!pv_on)
		return;
	if (pv_kind == T_LINE)
		inv_line(pv_x0, pv_y0, pv_x1, pv_y1);
	else if (pv_kind == T_OVAL || pv_kind == T_FOVAL)
		inv_oval(pv_x0, pv_y0, pv_x1, pv_y1);
	else
		inv_rect(pv_x0, pv_y0, pv_x1, pv_y1);
}

static void xor_marquee(void)
{
	if (sel_on && sx1 > sx0 && sy1 > sy0)
		inv_rect(sx0, sy0, sx1 - 1, sy1 - 1);
}

static void marquee_off(void)
{
	if (sel_on)
		xor_marquee();
	sel_on = 0;
}

/* the point being dragged to, from ax, ay: Shift makes it square, or a
 * line on 45 degrees */
static void constrain(int *x, int *y)
{
	int dx = *x - ax, dy = *y - ay, adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;

	if (!shift_held)
		return;
	if (tool == T_LINE) {
		if (adx > 2 * ady)
			*y = ay;
		else if (ady > 2 * adx)
			*x = ax;
		else {
			int m = adx < ady ? adx : ady;

			*x = ax + (dx < 0 ? -m : m);
			*y = ay + (dy < 0 ? -m : m);
		}
		return;
	}
	{
		int m = adx > ady ? adx : ady;

		*x = ax + (dx < 0 ? -m : m);
		*y = ay + (dy < 0 ? -m : m);
	}
}

/* ---- the window: palette, patterns, strip, menus ---- */

static const char *const file_items[] = { "New", "Open...", "", "Save", "Save As...", "", "Close" };
static const char file_keys[] = { 'N', 'O', 0, 'S', 0, 0, 'W' };
static const char *const edit_items[] = { "Undo", "", "Cut", "Copy", "Paste", "Clear", "",
					  "Select All", "", "Canvas Size..." };
static const char edit_keys[] = { 'Z', 0, 'X', 'C', 'V', 0, 0, 'A', 0, 0 };
#define NFILE	7
#define NEDIT	10
#define MI_H	14


static void text(int x, int y, const char *s, int c)
{
	nug_text(win, x, y, NUG_SYSTEM, c, s, strlen(s));
}


static void draw_tool(int i)
{
	int x = TX0 + (i % 2) * TB, y = TY0 + (i / 2) * TB;

	nug_fill(win, x, y, x + TB - 1, y + TB - 1, NUG_WHITE);
	nug_frame(win, x, y, x + TB - 1, y + TB - 1);
	nug_bits(win, x + 3, y + 3, 16, 16, ticons[i], NUG_OR);
	if (i == tool)
		nug_fill(win, x + 1, y + 1, x + TB - 2, y + TB - 2, NUG_INVERT);
}

static void draw_sizes(void)
{
	int i;

	for (i = 0; i < 3; i++) {
		int y = sizes_y + i * 14, t = line_px[i] + i;

		nug_fill(win, TX0, y, TX0 + 2 * TB - 1, y + 13, NUG_WHITE);
		nug_frame(win, TX0, y, TX0 + 2 * TB - 1, y + 13);
		nug_fill(win, TX0 + 8, y + 7 - t / 2, TX0 + 2 * TB - 9, y + 7 - t / 2 + t, NUG_BLACK);
		if (i == size)
			nug_fill(win, TX0 + 1, y + 1, TX0 + 2 * TB - 2, y + 12, NUG_INVERT);
	}
}

static void draw_pats(void)
{
	int i;

	nug_fill(win, TX0, pats_y, TX0 + 2 * TB - 1, pats_y + PATH, NUG_WHITE);
	nug_fill_pat(win, TX0 + 2, pats_y + 2, TX0 + 2 * TB - 3, pats_y + PATH - 2, pats[pat]);
	nug_frame(win, TX0, pats_y, TX0 + 2 * TB - 1, pats_y + PATH);
	for (i = 0; i < 16; i++) {
		int x = CX + i * (PATW + 4);

		nug_fill(win, x - 2, pats_y - 2, x + PATW + 2, pats_y + PATH + 2, NUG_WHITE);
		nug_fill_pat(win, x + 1, pats_y + 1, x + PATW - 1, pats_y + PATH - 1, pats[i]);
		nug_frame(win, x, pats_y, x + PATW, pats_y + PATH);
		if (i == pat)
			nug_frame(win, x - 2, pats_y - 2, x + PATW + 2, pats_y + PATH + 2);
	}
}

/* the view and its scroll bars, for the window's size */
static void layout(void)
{
	int aw = ww - CX - 4, ah = wh - CY - (5 + PATH + 4), k;

	hsb = vsb = 0;
	for (k = 0; k < 2; k++) {	/* (one bar may bring the other) */
		vsb = ch > ah - (hsb ? SB + 1 : 0);
		hsb = cw > aw - (vsb ? SB + 1 : 0);
	}
	vw = (aw - (vsb ? SB + 1 : 0)) & ~15;
	vh = ah - (hsb ? SB + 1 : 0);
	if (vw > cw)
		vw = cw;
	if (vh > ch)
		vh = ch;
	if (vw < 16)
		vw = 16;
	if (vh < 16)
		vh = 16;
	if (vx > cw - vw)
		vx = cw - vw;
	if (vy > ch - vh)
		vy = ch - vh;
	vx = vx < 0 ? 0 : vx & ~15;
	if (vy < 0)
		vy = 0;
	pats_y = CY + vh + (hsb ? SB + 1 : 0) + 5;
	if (pats_y < sizes_y + 3 * 14 + 6)
		pats_y = sizes_y + 3 * 14 + 6;
}

/* a scroll bar: its track (gray) and thumb (white, framed); n across or
 * down at x, y, for view v of total t from at */
static void bar_thumb(int n, int t, int v, int at, int *t0, int *t1)
{
	int th = n * v / t;

	if (th < 8)
		th = 8;
	*t0 = t > v ? (n - th) * at / (t - v) : 0;
	*t1 = *t0 + th;
}

static void draw_bars(void)
{
	int t0, t1;

	if (hsb) {
		int y = CY + vh + 1, x = CX;

		nug_fill(win, x - 1, y, x + vw + 1, y + SB, NUG_GRAY);
		nug_frame(win, x - 1, y - 1, x + vw + 1, y + SB);
		bar_thumb(vw, cw, vw, vx, &t0, &t1);
		nug_fill(win, x + t0, y, x + t1, y + SB - 1, NUG_WHITE);
		nug_frame(win, x + t0 - 1, y - 1, x + t1 + 1, y + SB);
	}
	if (vsb) {
		int x = CX + vw + 1, y = CY;

		nug_fill(win, x, y - 1, x + SB, y + vh + 1, NUG_GRAY);
		nug_frame(win, x - 1, y - 1, x + SB, y + vh + 1);
		bar_thumb(vh, ch, vh, vy, &t0, &t1);
		nug_fill(win, x, y + t0, x + SB - 1, y + t1, NUG_WHITE);
		nug_frame(win, x - 1, y + t0 - 1, x + SB, y + t1 + 1);
	}
}

static void draw_all(void)
{
	int i, rx = CX + vw + (vsb ? SB + 1 : 0), by = CY + vh + (hsb ? SB + 1 : 0);

	nug_fill(win, 0, STRIP, CX - 2, wh, NUG_WHITE);
	nug_fill(win, CX - 2, STRIP, ww, CY, NUG_WHITE);
	nug_fill(win, rx + 1, CY, ww, by + 1, NUG_WHITE);
	nug_fill(win, CX - 2, by + 1, ww, wh, NUG_WHITE);
	nug_frame(win, CX - 1, CY - 1, CX + vw + 1, CY + vh + 1);
	draw_bars();
	for (i = 0; i < NT; i++)
		draw_tool(i);
	draw_sizes();
	draw_pats();
	send(vx, vy, vx + vw, vy + vh);
	xor_marquee();
	xor_preview();
}

/* the view moved to x, y (the canvas's): shown there (the whole view sent
 * covers the marquee where it was: drawn again where it is now) */
static void scroll_to(int x, int y)
{
	int ox = vx, oy = vy;

	vx = x;
	vy = y;
	layout();
	if (vx == ox && vy == oy)
		return;
	send(vx, vy, vx + vw, vy + vh);
	if (sel_on && !moving)
		xor_marquee();
	draw_bars();
}

/* a click in a scroll bar: a page that way, or its thumb taken */
static int bar_click(int x, int y)
{
	int t0, t1;

	if (hsb && y > CY + vh && y <= CY + vh + SB && x >= CX && x < CX + vw) {
		bar_thumb(vw, cw, vw, vx, &t0, &t1);
		if (x - CX < t0)
			scroll_to(vx - (vw - 16), vy);
		else if (x - CX >= t1)
			scroll_to(vx + (vw - 16), vy);
		else
			sb_drag = 1, sb_grab = x - CX - t0;
		return 1;
	}
	if (vsb && x > CX + vw && x <= CX + vw + SB && y >= CY && y < CY + vh) {
		bar_thumb(vh, ch, vh, vy, &t0, &t1);
		if (y - CY < t0)
			scroll_to(vx, vy - (vh - 16));
		else if (y - CY >= t1)
			scroll_to(vx, vy + (vh - 16));
		else
			sb_drag = 2, sb_grab = y - CY - t0;
		return 1;
	}
	return 0;
}

/* a thumb dragged to x, y */
static void bar_drag(int x, int y)
{
	int t0, t1;

	if (sb_drag == 1) {
		bar_thumb(vw, cw, vw, vx, &t0, &t1);
		if (vw - (t1 - t0) > 0)
			scroll_to((x - CX - sb_grab) * (cw - vw) / (vw - (t1 - t0)), vy);
	} else {
		bar_thumb(vh, ch, vh, vy, &t0, &t1);
		if (vh - (t1 - t0) > 0)
			scroll_to(vx, (y - CY - sb_grab) * (ch - vh) / (vh - (t1 - t0)));
	}
}

/* a menu, dropped from its title over the canvas */
static int mi_n(void) { return menu_t ? NEDIT : NFILE; }
static const char *mi_label(int i) { return menu_t ? edit_items[i] : file_items[i]; }
static int mi_key(int i) { return menu_t ? edit_keys[i] : file_keys[i]; }
static int mi_en(int i)
{
	if (!mi_label(i)[0])
		return 0;
	if (menu_t == 1) {
		if (i == 0)
			return has_undo;
		if (i >= 2 && i <= 3)
			return sel_on;
		if (i == 5)
			return sel_on;
		if (i == 4)
			return !access(PIC_CLIP, F_OK) || !access(TEXT_CLIP, F_OK);
	}
	return 1;
}

static void command(int menu, int item);
static int mi_en_check(int t, int i);

/*
 * The menu bar's (the SDK's): File's and Edit's items, ids 0x100 + the
 * menu's number << 6 + the item's (Close and Quit the desktop's own; Undo,
 * Cut, Copy, Paste and Clear the standard ones), on or off as now.
 */
#define MID(t, i)	(0x100 + ((t) << 6) + (i))

static void menus_make(void)
{
	nug_item(NUG_FILE, "New", MID(0, 0), 'N');
	nug_item(NUG_FILE, "Open...", MID(0, 1), 'O');
	nug_item(NUG_FILE, "-", 0, 0);
	nug_item(NUG_FILE, "Save", MID(0, 3), 'S');
	nug_item(NUG_FILE, "Save As...", MID(0, 4), 0);
	nug_item(NUG_FILE, "-", 0, 0);
	nug_item(NUG_EDIT, "-", 0, 0);
	nug_item(NUG_EDIT, "Select All", MID(1, 7), 'A');
	nug_item(NUG_EDIT, "-", 0, 0);
	nug_item(NUG_EDIT, "Canvas Size...", MID(1, 9), 0);
}

static void menus_now(void)	/* (before each wait: only changes are sent) */
{
	nug_item_enable(NUG_MUNDO, mi_en_check(1, 0));
	nug_item_enable(NUG_MCUT, mi_en_check(1, 2));
	nug_item_enable(NUG_MCOPY, mi_en_check(1, 3));
	nug_item_enable(NUG_MPASTE, mi_en_check(1, 4));
	nug_item_enable(NUG_MCLEAR, mi_en_check(1, 5));
}

static void menu_chosen(int id)
{
	int t = -1, i = 0;

	if (id >= MID(0, 0) && id < MID(2, 0)) {
		t = (id - MID(0, 0)) >> 6;
		i = (id - MID(0, 0)) & 63;
	} else if (id >= NUG_MUNDO && id <= NUG_MCLEAR) {
		static const char edit_of[] = { 0, 2, 3, 4, 5 };	/* (UNDO..CLEAR) */

		t = 1;
		i = edit_of[id - NUG_MUNDO];
	}
	if (t >= 0 && mi_en_check(t, i))
		command(t, i);
}

/* ---- the canvas's size ---- */

static void stop_text(void);
static void draw_all(void);

#define MAXCW	720		/* (a picture opened: the canvas and its undo */
#define MAXCH	364		/* copy 32 KB each at most, if there's room) */

/* the canvas made w by h (w a multiple of 16): what's there kept, at the
 * top left; no undo. -1 (as it was) if there's no memory for it */
static int set_canvas(int w, int h)
{
	unsigned char *ncv, *nun;
	int y, ns = w / 8;

	if (w == cw && h == ch)
		return 0;
	/* (a little at a time, the most held at once least: the new canvas,
	 * the old undo copy gone, the new one, then the old canvas gone) */
	if (!(ncv = zalloc(ns * h)))
		return -1;
	munmap(un, cstride * ch);
	if (!(nun = zalloc(ns * h))) {
		munmap(ncv, ns * h);
		un = zalloc(cstride * ch);	/* (as it was: just let go of) */
		return -1;
	}
	stop_text();
	marquee_off();
	for (y = 0; y < h && y < ch; y++)
		memcpy(ncv + y * ns, cv + y * cstride, ns < cstride ? ns : cstride);
	munmap(cv, cstride * ch);
	cv = ncv;
	un = nun;
	cw = w;
	ch = h;
	cstride = ns;
	has_undo = 0;
	dch = 0;
	layout();
	if (win > 0)
		draw_all();
	return 0;
}

static char *num(char *p, int v)	/* v's digits at p: past them */
{
	char n[12];
	int k = 0;

	do
		n[k++] = '0' + v % 10;
	while (v /= 10);
	while (k)
		*p++ = n[--k];
	*p = 0;
	return p;
}

/* Edit > Canvas Size...: a window of buttons, a size each */
static const short csizes[][2] = { { 320, 176 }, { 400, 224 }, { 480, 272 }, { 560, 304 }, { 640, 320 } };
#define NCS	5
#define SDW	220
#define SDH	(40 + (NCS + 1) * 26 + 8)
static int swin = -1, s_held = -1, s_nomem;

static void sdraw(void)
{
	int fh = nug_font_h(NUG_SYSTEM), i;
	char t[40], *p;

	nug_fill(swin, 0, 0, SDW, SDH, NUG_WHITE);
	p = t + strlen(strcpy(t, "Now "));
	p = num(p, cw);
	strcpy(p, " x ");
	num(p + 3, ch);
	strcat(t, s_nomem ? ": no memory for that" : ". Make it:");
	nug_text(swin, 16, 12, NUG_SYSTEM, NUG_TEXT_BLACK, t, strlen(t));
	for (i = 0; i <= NCS; i++) {
		int y = 36 + i * 26, x = 40, w = SDW - 80;

		if (i < NCS) {
			p = num(t, csizes[i][0]);
			strcpy(p, " x ");
			num(p + 3, csizes[i][1]);
		} else
			strcpy(t, "Cancel");
		nug_fill(swin, x, y, x + w, y + 20, s_held == i ? NUG_BLACK : NUG_WHITE);
		nug_frame(swin, x, y, x + w, y + 20);
		if (i < NCS && csizes[i][0] == cw && csizes[i][1] == ch)
			nug_frame(swin, x - 3, y - 3, x + w + 3, y + 23);
		nug_text(swin, x + (w - nug_text_w(NUG_SYSTEM, t, strlen(t))) / 2, y + (20 - fh) / 2,
			 NUG_SYSTEM, s_held == i ? NUG_TEXT_WHITE : NUG_TEXT_BLACK, t, strlen(t));
	}
}

static void size_dialog(void)
{
	if (swin >= 0)
		return;
	s_held = -1;
	s_nomem = 0;
	swin = nug_window(SDW, SDH, NUG_REDRAWS, "Canvas Size");
}

static void sclose(void)
{
	if (swin >= 0)
		nug_close(swin);
	swin = -1;
}

static int s_at(int x, int y)
{
	int i;

	for (i = 0; i <= NCS; i++)
		if (x >= 40 && x < SDW - 40 && y >= 36 + i * 26 && y < 56 + i * 26)
			return i;
	return -1;
}

static void s_up(int x, int y)
{
	int i = s_held;

	s_held = -1;
	if (i < 0 || s_at(x, y) != i) {
		sdraw();
		return;
	}
	if (i == NCS) {
		sclose();
		return;
	}
	if (set_canvas(csizes[i][0], csizes[i][1]) < 0) {
		nug_room();		/* (the desktop's spare copies let go: again) */
		if (set_canvas(csizes[i][0], csizes[i][1]) < 0) {
			s_nomem = 1;
			sdraw();
			return;
		}
	}
	dirty = 1;
	sclose();
}

/* a slow job (the ProFile's): a window that says so, on the screen before
 * it starts (the desktop does the job, and draws nothing meanwhile) */
static int bwin = -1, b_redraw;

static void busy(const char *what, const char *name)
{
	struct nug_event e;
	char t[80];

	strcpy(t, what);
	strncat(t, name, 40);
	strcat(t, "...");
	bwin = nug_window(nug_text_w(NUG_SYSTEM, t, strlen(t)) + 48, 44, 0, "Please Wait");
	if (bwin < 0)
		return;
	nug_fill(bwin, 0, 0, 600, 44, NUG_WHITE);
	nug_text(bwin, 24, (44 - nug_font_h(NUG_SYSTEM)) / 2, NUG_SYSTEM, NUG_TEXT_BLACK, t, strlen(t));
	nug_sync();
	while (nug_event(&e, 3000) > 0 && !(e.type == NUG_DONE && e.x == 2))
		if (e.type == NUG_EXPOSE && e.win == win)
			b_redraw = 1;	/* (anything else meanwhile: let go) */
}

static void busy_end(void)
{
	if (bwin >= 0)
		nug_close(bwin);
	bwin = -1;
	if (b_redraw)
		draw_all();
	b_redraw = 0;
}

/* ---- files: PBM, on the RAM disk or the ProFile ---- */

static int save_pbm(const char *path)
{
	char h[48], *p = h;
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644), y, ok = fd >= 0;

	if (!ok)
		return -1;
	p += strlen(strcpy(p, "P4\n# Scribble\n"));
	{
		char n[12];
		int v, k;

		for (v = cw, k = 0; v; v /= 10)
			n[k++] = '0' + v % 10;
		while (k)
			*p++ = n[--k];
		*p++ = ' ';
		for (v = ch, k = 0; v; v /= 10)
			n[k++] = '0' + v % 10;
		while (k)
			*p++ = n[--k];
		*p++ = '\n';
	}
	ok = write(fd, h, p - h) == p - h;
	/* (the rows as they are: cw whole bytes, no gap -- one write) */
	for (y = 0; ok && y < cstride * ch; y += 4096) {
		int n = cstride * ch - y < 4096 ? cstride * ch - y : 4096;

		ok = write(fd, cv + y, n) == n;
	}
	if (close(fd) < 0)
		ok = 0;
	return ok ? 0 : -1;
}

/* a PBM (P4) into the canvas: its top left, the rest white; -1 if it isn't one */
static int load_pbm(const char *path)
{
	int fd = open(path, O_RDONLY), n, i = 2, w = 0, h = 0, y, rb;
	static char hd[64];

	if (fd < 0)
		return -1;
	n = read(fd, hd, sizeof(hd));
	if (n < 8 || hd[0] != 'P' || hd[1] != '4') {
		close(fd);
		return -1;
	}
	for (y = 0; y < 2 && i < n; y++) {	/* the width, the height (comments skipped) */
		int v = 0;

		for (;;) {
			while (i < n && (hd[i] == ' ' || hd[i] == '\t' || hd[i] == '\n' || hd[i] == '\r'))
				i++;
			if (i < n && hd[i] == '#') {
				while (i < n && hd[i] != '\n')
					i++;
				continue;
			}
			break;
		}
		while (i < n && hd[i] >= '0' && hd[i] <= '9')
			v = v * 10 + hd[i++] - '0';
		if (y)
			h = v;
		else
			w = v;
	}
	i++;			/* (the one white space after the height) */
	if (w <= 0 || h <= 0 || i > n) {
		close(fd);
		return -1;
	}
	lseek(fd, i, SEEK_SET);
	/* (the canvas made its size, as far as it can be) */
	{
		int nw = ((w > MAXCW ? MAXCW : w < 16 ? 16 : w) + 15) & ~15;
		int nh = h > MAXCH ? MAXCH : h < 16 ? 16 : h;

		if (set_canvas(nw, nh) < 0 && win > 0) {
			nug_room();
			set_canvas(nw, nh);	/* (or not: what fits of it, cropped) */
		}
	}
	memset(cv, 0, cstride * ch);
	rb = (w + 7) / 8;
	for (y = 0; y < h && y < ch; y++) {
		unsigned char row[128];
		int k = rb < (int)sizeof(row) ? rb : (int)sizeof(row);

		if (read(fd, row, k) != k)
			break;
		if (rb > k)
			lseek(fd, rb - k, SEEK_CUR);
		memcpy(cv + y * cstride, row, k < cstride ? k : cstride);
		if (w < cw && (w & 7))		/* (the last byte's bits past w: white) */
			cv[y * cstride + w / 8] &= 0xff << (8 - (w & 7));
	}
	close(fd);
	return 0;
}

/* ---- MacPaint documents (FrogSurf's pictures; the desktop's wallpapers) ----
 * 512 bytes of header, then 720 rows of 72 bytes (576 across), each
 * PackBits'd on its own -- the picture at the top left. After them, as
 * floppy/mkwallpapers.py writes them: the top left 512 x 342 as it is,
 * "NUGR", then "NUGT" and a third-size preview (114 rows of 22 bytes) --
 * what the desktop reads to show it as its picture at once, nothing to
 * unpack. (MacPaint reads its 720 rows and no further.) */
#define MP_W	72
#define MP_H	720
#define WP_W	64		/* (the screen's: 512 x 342) */
#define WP_H	342

static unsigned char io[512];	/* (reading or writing: a buffer of it) */
static int io_fd, io_n, io_at;

static int io_byte(void)
{
	if (io_at == io_n) {
		io_n = read(io_fd, io, sizeof(io));
		io_at = 0;
		if (io_n <= 0) {
			io_n = 0;
			return -1;
		}
	}
	return io[io_at++];
}

static int mp_row(unsigned char *row)	/* the next row unpacked: 0, or -1 */
{
	int i = 0;

	while (i < MP_W) {
		int c = io_byte(), v, n;

		if (c < 0)
			return -1;
		if (c < 128) {
			if (i + c + 1 > MP_W)
				return -1;
			for (n = c + 1; n--; ) {
				if ((v = io_byte()) < 0)
					return -1;
				row[i++] = v;
			}
		} else if (c > 128) {
			n = 257 - c;
			if (i + n > MP_W || (v = io_byte()) < 0)
				return -1;
			memset(row + i, v, n);
			i += n;
		}
	}
	return 0;
}

/* a MacPaint document into the canvas, made the size of what's drawn in
 * it (a GIF FrogSurf saved: its own size); -1 if it isn't one */
static int load_macpaint(const char *path)
{
	unsigned char row[MP_W];
	int y, k, w = 0, h = 0;

	int pass;

	for (pass = 0; pass < 2; pass++) {	/* (twice: its size, then its rows) */
		if ((io_fd = open(path, O_RDONLY)) < 0)
			return -1;
		if (lseek(io_fd, 512, SEEK_SET) != 512) {
			close(io_fd);
			return -1;
		}
		io_n = io_at = 0;
		if (pass) {
			int nw = ((w > MAXCW ? MAXCW : w < 16 ? 16 : w) + 15) & ~15;
			int nh = h > MAXCH ? MAXCH : h < 16 ? 16 : h;

			if (!w || !h)		/* (all white: as it is now) */
				nw = cw, nh = ch;
			if (set_canvas(nw, nh) < 0 && win > 0) {
				nug_room();
				set_canvas(nw, nh);	/* (or not: what fits of it) */
			}
			memset(cv, 0, cstride * ch);
		}
		for (y = 0; y < MP_H; y++) {
			if (mp_row(row) < 0) {
				close(io_fd);
				return -1;
			}
			if (pass) {
				if (y < ch)
					memcpy(cv + y * cstride, row, cstride < MP_W ? cstride : MP_W);
				continue;
			}
			for (k = MP_W; k > 0 && !row[k - 1]; k--)
				;
			if (k) {
				h = y + 1;
				if (8 * k > w)
					w = 8 * k;
			}
		}
		close(io_fd);
	}
	return 0;
}

static int io_put(const void *p, int n)
{
	const unsigned char *b = p;

	while (n > 0) {
		int k = (int)sizeof(io) - io_n < n ? (int)sizeof(io) - io_n : n;

		memcpy(io + io_n, b, k);
		io_n += k, b += k, n -= k;
		if (io_n == (int)sizeof(io)) {
			if (write(io_fd, io, io_n) != io_n)
				return -1;
			io_n = 0;
		}
	}
	return 0;
}

static void canvas_row(int y, unsigned char *row, int n)	/* n bytes, white past it */
{
	memset(row, 0, n);
	if (y < ch)
		memcpy(row, cv + y * cstride, cstride < n ? cstride : n);
}

/* row as PackBits (mkwallpapers.py's): its bytes in out, how many */
static int packbits(const unsigned char *row, int n, unsigned char *out)
{
	int i = 0, j, o = 0;

	while (i < n) {
		for (j = i; j + 1 < n && row[j + 1] == row[i] && j - i < 127; j++)
			;
		if (j > i) {		/* (a run) */
			out[o++] = 257 - (j - i + 1);
			out[o++] = row[i];
			i = j + 1;
			continue;
		}
		for (j = i; j < n && j - i < 128 && !(j + 2 < n && row[j] == row[j + 1] && row[j] == row[j + 2]); j++)
			;
		out[o++] = j - i - 1;
		memcpy(out + o, row + i, j - i);
		o += j - i;
		i = j;
	}
	return o;
}

static int save_macpaint(const char *path)
{
	/* (the preview's ordered dither: the desktop's, nugdesk.c's wp_thumb) */
	static const unsigned char bayer[16] = { 1, 9, 3, 11, 13, 5, 15, 7, 4, 12, 2, 10, 16, 8, 14, 6 };
	unsigned char row[MP_W], pk[MP_W + MP_W / 64 + 2];
	int y, ok, i;

	if ((io_fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0)
		return -1;
	io_n = 0;
	memset(row, 0, sizeof(row));
	ok = 1;
	for (i = 0; ok && i < 512; i += MP_W)	/* (the header: version 0, nothing) */
		ok = io_put(row, 512 - i < MP_W ? 512 - i : MP_W) == 0;
	for (y = 0; ok && y < MP_H; y++) {
		canvas_row(y, row, MP_W);
		ok = io_put(pk, packbits(row, MP_W, pk)) == 0;
	}
	for (y = 0; ok && y < WP_H; y++) {	/* its bits as they are */
		canvas_row(y, row, WP_W);
		ok = io_put(row, WP_W) == 0;
	}
	ok = ok && io_put("NUGRNUGT", 8) == 0;
	for (y = 0; ok && y < WP_H / 3; y++) {	/* the preview: each 3 x 3's black, 0-9 */
		unsigned char r3[3][WP_W], t[22];
		unsigned char c[WP_W * 8];
		int x;

		for (i = 0; i < 3; i++)
			canvas_row(3 * y + i, r3[i], WP_W);
		for (x = 0; x < WP_W * 8; x++) {
			int b = x >> 3, m = 0x80 >> (x & 7);

			c[x] = !!(r3[0][b] & m) + !!(r3[1][b] & m) + !!(r3[2][b] & m);
		}
		memset(t, 0, sizeof(t));
		for (x = 0; x < 170; x++) {
			int k = c[3 * x] + c[3 * x + 1] + c[3 * x + 2];

			if (32 * k > 18 * bayer[4 * (y & 3) + (x & 3)] - 9)
				t[x >> 3] |= 0x80 >> (x & 7);
		}
		ok = io_put(t, sizeof(t)) == 0;
	}
	if (ok && io_n)
		ok = write(io_fd, io, io_n) == io_n;
	if (close(io_fd) < 0)
		ok = 0;
	return ok ? 0 : -1;
}

/* a picture: PBM or MacPaint, whichever it is */
static int load_pic(const char *path)
{
	return load_pbm(path) == 0 || load_macpaint(path) == 0 ? 0 : -1;
}

static int ends_with(const char *n, const char *e)
{
	int l = strlen(n), k = strlen(e), i;

	if (l <= k)
		return 0;
	for (i = 0; i < k; i++)
		if ((n[l - k + i] | 0x20) != e[i])
			return 0;
	return 1;
}

/* saved as: a .pbm a PBM, anything else MacPaint */
static int save_pic(const char *path, const char *name)
{
	return ends_with(name, ".pbm") ? save_pbm(path) : save_macpaint(path);
}

static char disk_ans[260];

static void got(const char *line, void *ctx) { strncpy(disk_ans, line, sizeof(disk_ans) - 1); }
static int disk_ok(void) { return !strncmp(disk_ans + 1, "\tok", 3); }

/* the ProFile's name ("" if there's none): "m" to the desktop's helper --
 * on the Mac, the apps disk's (the hard disk's), "n" */
static void find_profile(void)
{
	int i, k;

	if (nug_disk(access("/dev/profile", F_OK) ? "n\t@0" : "m\t0", got, NULL) < 0 || !disk_ok())
		return;
	for (i = 0, k = 0; disk_ans[i] && k < 2; i++)	/* (its third field) */
		k += disk_ans[i] == '\t';
	for (k = 0; disk_ans[i] && disk_ans[i] != '\t' && k < 31; i++)
		pf_name[k++] = disk_ans[i];
	pf_name[k] = 0;
}

/* the ProFile's name: asked of the desktop's disk helper when first needed
 * (asked before the window opened, it was a round trip through the helper
 * before Scribble showed: slower to open than the others) */
static const char *pfn(void)
{
	static int asked;

	if (!asked) {
		asked = 1;
		find_profile();
	}
	return pf_name;
}

static void title(void)
{
	char t[60] = "Scribble: ";

	strcat(t, doc_name[0] ? doc_name : "Untitled");
	nug_title(win, t);
}

static int home_mounted(void)
{
	struct stat sr, sh;

	return stat("/", &sr) == 0 && stat("/root", &sh) == 0 &&
	       sr.st_dev != sh.st_dev && access("/root", W_OK) == 0;
}

static void home_path(char *out, const char *dir, const char *name)
{
	strcpy(out, "/root/");
	strcat(out, dir);
	strcat(out, name);
}

/* the picture to where (h: /root/DIR/NAME, r: /tmp/NAME, p: ProFile:NAME) */
static int save_to(char where, const char *name)
{
	char tmp[] = "/tmp/.scribble-save.pntg", req[220];	/* (.pntg: on a Mac disk, typed PNTG) */
	int r;

	if (where == 'h' || where == 'r') {
		char p[160];

		if (where == 'h')
			home_path(p, doc_dir, name);
		else {
			strcpy(p, "/tmp/");
			strcat(p, name);
		}
		r = save_pic(p, name);
	} else {
		busy("Saving ", name);
		if (ends_with(name, ".pbm"))
			tmp[19] = 0;
		if (save_pic(tmp, name) < 0) {
			unlink(tmp);
			busy_end();
			return -1;
		}
		strcpy(req, "x\t@0");
		strcat(strcat(strcat(strcat(req, pfn()), ":"), doc_dir), name);
		nug_disk(req, NULL, NULL);	/* (the one there out: then the new) */
		strcpy(req, "c\t");
		strcat(strcat(strcat(strcat(strcat(strcat(req, tmp), "\t@0"), pfn()), ":"), doc_dir), name);
		r = nug_disk(req, got, NULL) < 0 || !disk_ok() ? -1 : 0;
		nug_disk("f\t@0", NULL, NULL);	/* (written out: the desktop reads
						 * a wallpaper off the disk itself) */
		unlink(tmp);
		busy_end();
	}
	if (!r) {
		strncpy(doc_name, name, sizeof(doc_name) - 1);
		doc_where = where;
		dirty = 0;
		title();
	}
	return r;
}

static int open_from(char where, const char *name)
{
	char tmp[] = "/tmp/.scribble-open", req[220], p[160];
	int r;

	snapshot();
	if (where == 'h' || where == 'r') {
		if (where == 'h')
			home_path(p, doc_dir, name);
		else {
			strcpy(p, "/tmp/");
			strcat(p, name);
		}
		r = load_pic(p);
	} else {
		strcpy(req, "c\t@0");
		strcat(strcat(strcat(strcat(strcat(strcat(req, pfn()), ":"), doc_dir), name), "\t"), tmp);
		if (win > 0)
			busy("Opening ", name);
		r = nug_disk(req, got, NULL) < 0 || !disk_ok() ? -1 : load_pic(tmp);
		unlink(tmp);
		busy_end();
	}
	if (r < 0) {
		memcpy(cv, un, cstride * ch);	/* (as it was) */
		return -1;
	}
	marquee_off();
	strncpy(doc_name, name, sizeof(doc_name) - 1);
	doc_where = where;
	dirty = 0;
	title();
	changed(0, 0, cw, ch);
	return 0;
}

/* ---- the dialog: Open, Save As, "Save changes?" (a window of its own) ---- */

enum { D_OPEN, D_SAVE, D_ASK };
enum { AFTER_NONE, AFTER_CLOSE, AFTER_NEW, AFTER_OPEN };
#define DW	300
#define DH	206
#define NL	8		/* the list's rows */
#define LY	34
#define LH	14
static int dmode, dafter, dvol, dsel, dtop, dheld = -1;
static char names[40][32];
static char kinds[40];		/* 0 a picture, 1 a folder, 2 "up a folder" */
static int nnames;
static char ddir[80];		/* the ProFile's folder shown: "" or "A:B:" */
static char field[32];
static char dmsg[64];

static int is_pic_name(const char *n) { return ends_with(n, ".pbm") || ends_with(n, ".pntg"); }

/* (in order: "up" first, then the folders, then the pictures, by name;
 * kind -1: a picture whatever its name, a Mac disk's typed PNTG) */
static void add_name(const char *n, int kind)
{
	int i, j;

	if (kind < 0)
		kind = 0;
	else if (!kind && !is_pic_name(n))
		return;
	if (nnames == 40 || strlen(n) > 31)
		return;
	for (i = 0; i < nnames && (kinds[i] > kind ||
				   (kinds[i] == kind && strcmp(names[i], n) < 0)); i++)
		;
	for (j = nnames; j > i; j--) {
		strcpy(names[j], names[j - 1]);
		kinds[j] = kinds[j - 1];
	}
	strcpy(names[i], n);
	kinds[i] = kind;
	nnames++;
}

static void listed(const char *line, void *ctx)
{
	int i, k;

	if (line[0] != 'e')
		return;
	for (i = 0, k = 0; line[i] && k < 5; i++)	/* (its sixth field: the name) */
		k += line[i] == '\t';
	if (line[1] == '\t')
		add_name(line + i, line[2] == 'd' ? 1 : !strncmp(line + 4, "PNTG\t", 5) ? -1 : 0);
}

static void list_vol(void)
{
	nnames = 0;
	dsel = -1;
	dtop = 0;
	if (dvol == 'h' || dvol == 'r') {	/* (getdents64: opendir is malloc's) */
		static char b[512];
		char dirp[120];
		int fd, n, i;

		if (dvol == 'h') {
			strcpy(dirp, "/root");
			if (ddir[0]) {
				strcat(dirp, "/");
				strcat(dirp, ddir);
				dirp[strlen(dirp) - 1] = 0;	/* strip trailing '/' */
				add_name("..", 2);
			}
		} else {
			strcpy(dirp, "/tmp");
		}
		fd = open(dirp, O_RDONLY | O_DIRECTORY);
		while (fd >= 0 && (n = syscall(SYS_getdents64, fd, b, sizeof(b))) > 0)
			for (i = 0; i < n; ) {
				unsigned short rl = *(unsigned short *)(b + i + 16);
				unsigned char dt = (unsigned char)b[i + 18];
				const char *nm = b + i + 19;

				if (nm[0] != '.') {
					int isdir = (dt == 4);

					if (dvol == 'h' && dt == 0) {
						char full[160];
						struct stat st;

						home_path(full, ddir, nm);
						isdir = stat(full, &st) == 0 && S_ISDIR(st.st_mode);
					}
					add_name(nm, dvol == 'h' && isdir ? 1 : 0);
				}
				i += rl;
			}
		if (fd >= 0)
			close(fd);
	} else {
		char req[140] = "l\t@0";

		strcat(strcat(strcat(req, pfn()), ":"), ddir);
		if (ddir[0])
			add_name("..", 2);
		nug_disk(req, listed, NULL);
	}
}

/* the first picture listed (else the first row; -1: none) */
static int first_pic(void)
{
	int i;

	for (i = 0; i < nnames; i++)
		if (!kinds[i])
			return i;
	return nnames ? 0 : -1;
}

/* into the folder at i (or up out of this one) */
static void enter(int i)
{
	int l = strlen(ddir);
	char sep = dvol == 'p' ? ':' : '/';
	char ss[2] = { sep, 0 };

	if (kinds[i] == 2) {
		ddir[--l] = 0;			/* (its separator) */
		while (l && ddir[l - 1] != sep)
			ddir[--l] = 0;
	} else if (l + strlen(names[i]) + 2 <= sizeof(ddir)) {
		strcat(strcat(ddir, names[i]), ss);
	}
	list_vol();
	if (dmode == D_OPEN)
		dsel = first_pic();
}

static int bx(int i) { return i == 0 ? DW - 16 - 80 : DW - 16 - 80 - 12 - 80; }	/* OK, Cancel */
#define BY	(DH - 30)

static void dbutton(int i, const char *t, int def)
{
	int x = i == 2 ? 16 : bx(i), w = 80, fh = nug_font_h(NUG_SYSTEM);

	nug_fill(dwin, x, BY, x + w, BY + 20, dheld == i ? NUG_BLACK : NUG_WHITE);
	nug_frame(dwin, x, BY, x + w, BY + 20);
	if (def) {
		nug_frame(dwin, x - 2, BY - 2, x + w + 2, BY + 22);
		nug_frame(dwin, x - 3, BY - 3, x + w + 3, BY + 23);
	}
	nug_text(dwin, x + (w - nug_text_w(NUG_SYSTEM, t, strlen(t))) / 2, BY + (20 - fh) / 2,
		 NUG_SYSTEM, dheld == i ? NUG_TEXT_WHITE : NUG_TEXT_BLACK, t, strlen(t));
}

static void dtext(int x, int y, const char *s)
{
	nug_text(dwin, x, y, NUG_SYSTEM, NUG_TEXT_BLACK, s, strlen(s));
}

static void ddraw(void)
{
	int i, fh = nug_font_h(NUG_SYSTEM);

	nug_fill(dwin, 0, 0, DW, DH, NUG_WHITE);
	if (dmode == D_ASK) {
		char m[80] = "Save changes to \"";

		strcat(strcat(m, doc_name[0] ? doc_name : "Untitled"), "\"?");
		dtext(16, 20, m);
		dbutton(0, "Save", 1);
		dbutton(1, "Cancel", 0);
		dbutton(2, "Don't Save", 0);
		return;
	}
	/* the disk: a button to change it */
	nug_frame(dwin, 16, 8, 160, 26);
	{
		char where[120] = "", *w = where;

		if (dvol == 'p') {	/* (ProFile:Folder: -- its end, if it's long) */
			strcat(strcat(strcat(where, pfn()), ":"), ddir);
			while (nug_text_w(NUG_SYSTEM, w, strlen(w)) > 132 && w[1])
				w++;
		} else if (dvol == 'h') {
			strcpy(where, "Home");
			if (ddir[0]) {
				strcat(where, "/");
				strcat(where, ddir);
				while (nug_text_w(NUG_SYSTEM, w, strlen(w)) > 132 && w[1])
					w++;
			}
		} else
			strcpy(where, "RAM Disk");
		dtext(22, 8 + (18 - fh) / 2, w);
	}
	if (home_mounted() || pfn()[0])
		dtext(166, 8 + (18 - fh) / 2, "(click to change)");
	nug_frame(dwin, 16, LY, DW - 16, LY + NL * LH + 2);
	for (i = 0; i < NL && dtop + i < nnames; i++) {
		int y = LY + 1 + i * LH;

		int k = kinds[dtop + i], on = dtop + i == dsel;
		const char *t = k == 2 ? "(up a folder)" : names[dtop + i];

		if (on)
			nug_fill(dwin, 17, y, DW - 17, y + LH, NUG_BLACK);
		if (k) {		/* a folder's mark: a tab and a box */
			int fx = 22, fy = y + (LH - 8) / 2;

			nug_fill(dwin, fx, fy, fx + 4, fy + 1, on ? NUG_WHITE : NUG_BLACK);
			nug_fill(dwin, fx, fy + 1, fx + 11, fy + 8, on ? NUG_WHITE : NUG_BLACK);
			nug_fill(dwin, fx + 1, fy + 2, fx + 10, fy + 7, on ? NUG_BLACK : NUG_WHITE);
		}
		nug_text(dwin, 38, y + (LH - fh) / 2, NUG_SYSTEM,
			 on ? NUG_TEXT_WHITE : NUG_TEXT_BLACK, t, strlen(t));
	}
	if (!nnames || (nnames == 1 && kinds[0] == 2))
		dtext(38, LY + 4 + (nnames ? LH : 0), "(no pictures here)");
	if (nnames > NL)
		dtext(DW - 120, LY + NL * LH + 4, "Up, Down: more");
	if (dmode == D_SAVE) {
		int fy = LY + NL * LH + 20;

		dtext(16, fy - fh - 1, "Save as:");
		nug_frame(dwin, 70, fy - fh - 4, DW - 16, fy - 1);
		dtext(74, fy - fh - 2, field);
		nug_fill(dwin, 74 + nug_text_w(NUG_SYSTEM, field, strlen(field)), fy - fh - 2,
			 75 + nug_text_w(NUG_SYSTEM, field, strlen(field)), fy - 2, NUG_BLACK);
	}
	if (dmsg[0])
		dtext(16, BY - fh - 6, dmsg);
	dbutton(0, dmode == D_SAVE ? "Save" : "Open", 1);
	dbutton(1, "Cancel", 0);
}

static void dialog(int mode, int after)
{
	dmode = mode;
	dafter = after;
	dheld = -1;
	dmsg[0] = 0;
	if (dwin >= 0)
		return;
	if (mode != D_ASK) {
		dvol = doc_where ? doc_where : (home_mounted() ? 'h' : 'r');
		if (dvol == 'p' && !pfn()[0])
			dvol = home_mounted() ? 'h' : 'r';
		if (dvol == 'h' && !home_mounted())
			dvol = 'r';
		strcpy(ddir, dvol == doc_where ? doc_dir : "");
		list_vol();
		if (mode == D_OPEN)
			dsel = first_pic();	/* (Return opens it) */
		strcpy(field, doc_name[0] ? doc_name : dvol == 'p' ? "Untitled" : "untitled.pntg");
	}
	dwin = nug_window(DW, mode == D_ASK ? 80 : DH, NUG_REDRAWS,
			  mode == D_OPEN ? "Open" : mode == D_SAVE ? "Save As" : "Scribble");
	if (dmode == D_ASK)
		;			/* (its buttons: BY from its own height) */
}

static void dclose(void)
{
	if (dwin >= 0)
		nug_close(dwin);
	dwin = -1;
}

static void new_picture(void)
{
	snapshot();
	memset(cv, 0, cstride * ch);
	marquee_off();
	doc_name[0] = 0;
	dirty = 0;
	title();
	changed(0, 0, cw, ch);
}

static int quit_now;

static void after_ask(void)
{
	int a = dafter;

	dclose();
	if (a == AFTER_CLOSE)
		quit_now = 1;
	else if (a == AFTER_NEW)
		new_picture();
	else if (a == AFTER_OPEN)
		dialog(D_OPEN, AFTER_NONE);
}

/* unsaved changes: may they go? (then the after) */
static void may_lose(int after)
{
	dafter = after;
	if (!dirty) {
		after_ask();
		return;
	}
	dialog(D_ASK, after);
}

static void dok(void)
{
	char was[sizeof(doc_dir)];

	if (dmode == D_ASK) {		/* Save first */
		if (doc_name[0] && save_to(doc_where, doc_name) == 0)
			after_ask();
		else {
			int a = dafter;

			dclose();
			dialog(D_SAVE, a);
		}
		return;
	}
	if (dsel >= 0 && dsel < nnames && kinds[dsel]) {	/* a folder: into it */
		enter(dsel);
		return;
	}
	if (dmode == D_SAVE) {
		int l = strlen(field);

		if (!l || strchr(field, '/') || strchr(field, ':')) {
			strcpy(dmsg, "A name, with no / or : in it.");
			return;
		}
		if (dvol != 'p' && !is_pic_name(field) && l < 26)	/* (a Mac disk's: typed, no need) */
			strcat(field, ".pntg");
		strcpy(was, doc_dir);
		strcpy(doc_dir, dvol == 'r' ? "" : ddir);	/* (the dialog's folder) */
		if (save_to(dvol, field) < 0) {
			strcpy(doc_dir, was);
			strcpy(dmsg, dvol == 'r' ? "It couldn't be saved: the RAM disk is full?" :
			       "It couldn't be saved on the disk.");
			return;
		}
		after_ask();
		return;
	}
	if (dsel < 0 || dsel >= nnames)
		return;
	strcpy(was, doc_dir);
	strcpy(doc_dir, dvol == 'r' ? "" : ddir);
	if (open_from(dvol, names[dsel]) < 0) {
		strcpy(doc_dir, was);
		strcpy(dmsg, "That isn't a picture Scribble can open.");
		return;
	}
	dclose();
}

static void dclick(int x, int y, int clicks)
{
	int i;

	if (dmode != D_ASK && y >= 8 && y < 26 && x < DW - 16 && (home_mounted() || pfn()[0])) {
		if (dvol == 'h')
			dvol = 'r';
		else if (dvol == 'r')
			dvol = pfn()[0] ? 'p' : (home_mounted() ? 'h' : 'r');
		else
			dvol = home_mounted() ? 'h' : 'r';
		ddir[0] = 0;
		list_vol();
		if (dmode == D_OPEN)
			dsel = first_pic();
		return;
	}
	if (dmode != D_ASK && y > LY && y < LY + NL * LH && x > 16 && x < DW - 16) {
		i = dtop + (y - LY - 1) / LH;
		if (i < nnames) {
			dsel = i;
			if (dmode == D_SAVE && !kinds[i])
				strcpy(field, names[i]);
			if (clicks == 2)
				dok();
		}
		return;
	}
	for (i = 0; i < 3; i++) {
		int x0 = i == 2 ? 16 : bx(i), by = dmode == D_ASK ? 80 - 30 : BY;

		if ((i < 2 || dmode == D_ASK) && x >= x0 && x < x0 + 80 && y >= by && y < by + 20)
			dheld = i;
	}
}

static void dup_(int x, int y)
{
	int h = dheld, x0 = h == 2 ? 16 : bx(h), by = dmode == D_ASK ? 80 - 30 : BY;

	dheld = -1;
	if (h < 0 || x < x0 || x >= x0 + 80 || y < by || y >= by + 20)
		return;
	if (h == 0)
		dok();
	else if (h == 1)
		dclose();		/* (Cancel: nothing more) */
	else
		after_ask();		/* Don't Save */
}

static void dkey(int c)
{
	int l = strlen(field);

	if (c == '\r' || c == '\n')
		dok();
	else if (c == 033 || c == 'W' - '@')
		dclose();
	else if (c == 1001 && dsel > 0) {
		dsel--;
		if (dsel < dtop)
			dtop = dsel;
	} else if (c == 1002 && dsel < nnames - 1) {
		dsel++;
		if (dsel >= dtop + NL)
			dtop = dsel - NL + 1;
	} else if (dmode == D_SAVE && (c == 8 || c == 127) && l) {
		field[l - 1] = 0;
		if (dsel >= 0 && kinds[dsel])
			dsel = -1;	/* (typing: Return saves, not a folder opened) */
	} else if (dmode == D_SAVE && c >= 32 && c < 127 && l < 30) {
		field[l] = c;
		field[l + 1] = 0;
		if (dsel >= 0 && kinds[dsel])
			dsel = -1;
	} else if (dmode == D_ASK && c == 'D' - '@')
		after_ask();
}

/* (the D_ASK window's buttons are at its own bottom: drawn there) */
static void ddraw_ask(void)
{
	int fh = nug_font_h(NUG_SYSTEM), i;
	static const char *const t[3] = { "Save", "Cancel", "Don't Save" };
	char m[80] = "Save changes to \"";

	nug_fill(dwin, 0, 0, DW, 80, NUG_WHITE);
	strcat(strcat(m, doc_name[0] ? doc_name : "Untitled"), "\" first?");
	dtext(16, 16, m);
	for (i = 0; i < 3; i++) {
		int x = i == 2 ? 16 : bx(i), by = 80 - 30;

		nug_fill(dwin, x, by, x + 80, by + 20, dheld == i ? NUG_BLACK : NUG_WHITE);
		nug_frame(dwin, x, by, x + 80, by + 20);
		if (!i) {
			nug_frame(dwin, x - 2, by - 2, x + 82, by + 22);
			nug_frame(dwin, x - 3, by - 3, x + 83, by + 23);
		}
		nug_text(dwin, x + (80 - nug_text_w(NUG_SYSTEM, t[i], strlen(t[i]))) / 2,
			 by + (20 - fh) / 2, NUG_SYSTEM, dheld == i ? NUG_TEXT_WHITE : NUG_TEXT_BLACK,
			 t[i], strlen(t[i]));
	}
}

static void dredraw(void)
{
	if (dwin < 0)
		return;
	if (dmode == D_ASK)
		ddraw_ask();
	else
		ddraw();
}

/* ---- commands ---- */

static void undo(void)
{
	unsigned char *t;

	if (!has_undo)
		return;
	marquee_off();
	t = cv;			/* (swapped: Undo again redoes) */
	cv = un;
	un = t;
	dirty = 1;
	changed(0, 0, cw, ch);
}

/*
 * One clipboard, as the Mac's: a picture (PIC_CLIP, a PBM: Scribble's) or
 * text (TEXT_CLIP: the desktop's and NugEdit's). A copy here takes the
 * text's place (deleted: NugEdit's Paste is then off, not old text);
 * Paste takes whichever was put there last. (PIC_CLIP, TEXT_CLIP: above.)
 */

static void copy_sel(void)
{
	unsigned char *save = cv;
	int x0 = sx0, y0 = sy0, w = sx1 - sx0, h = sy1 - sy0, fd, y;
	char hd[40], *p = hd;

	if (!sel_on || lift(x0, y0, sx1, sy1) < 0)
		return;
	(void)save;
	fd = open(PIC_CLIP, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return;
	unlink(TEXT_CLIP);
	strcpy(p, "P4\n");
	p += 3;
	{
		char n[12];
		int v, k;

		for (v = w, k = 0; v; v /= 10)
			n[k++] = '0' + v % 10;
		while (k)
			*p++ = n[--k];
		*p++ = ' ';
		for (v = h, k = 0; v; v /= 10)
			n[k++] = '0' + v % 10;
		while (k)
			*p++ = n[--k];
		*p++ = '\n';
	}
	write(fd, hd, p - hd);
	for (y = 0; y < fhh; y++)
		write(fd, flt + y * fbytes, fbytes);
	close(fd);
}

static void clear_sel(void)
{
	int y, x;

	if (!sel_on)
		return;
	snapshot();
	rect_set(sx0, sy0, sx1, sy1, NULL);
	(void)x;
	(void)y;
	dirty = 1;
}

/* the clipboard's picture, at the selection's corner (or the top left),
 * selected: to be dragged where it's wanted */
static void paste_place(void);
static void text_key(int c);
static void stop_text(void);

/* the text clipboard is the one put there last? */
static int text_is_newer(void)
{
	struct stat t, p;

	if (stat(TEXT_CLIP, &t) < 0)
		return 0;
	return stat(PIC_CLIP, &p) < 0 || t.st_mtime >= p.st_mtime;
}

/*
 * The text clipboard pasted: typed in, if the text tool's caret is out;
 * else a picture of it (the fixed font, a row a line), selected, as a
 * picture is. Read twice, in pieces (no buffer the size of it).
 */
static void paste_text(void)
{
	char b[128];
	int fd, n, i, col = 0, cols = 0, lines = 1, y, r;

	if (txt_on) {
		if ((fd = open(TEXT_CLIP, O_RDONLY)) < 0)
			return;
		while ((n = read(fd, b, sizeof(b))) > 0)
			for (i = 0; i < n; i++)
				text_key(b[i] == '\t' ? ' ' : b[i]);
		close(fd);
		return;
	}
	if ((fd = open(TEXT_CLIP, O_RDONLY)) < 0)
		return;
	while ((n = read(fd, b, sizeof(b))) > 0)	/* its size: columns, lines */
		for (i = 0; i < n; i++)
			if (b[i] == '\n') {
				lines++;
				col = 0;
			} else if (++col > cols)
				cols = col;
	if (!col && lines > 1)
		lines--;			/* (the last line's newline) */
	if (cols > cw / FW)
		cols = cw / FW;
	if (lines > ch / FH)
		lines = ch / FH;
	if (!cols) {
		close(fd);
		return;
	}
	fw = cols * FW;
	fhh = lines * FH;
	fbytes = (fw + 7) / 8;
	if (!flt_alloc(fbytes * fhh)) {
		close(fd);
		return;
	}
	memset(flt, 0, fbytes * fhh);
	lseek(fd, 0, SEEK_SET);
	col = 0;
	y = 0;
	while (y < lines && (n = read(fd, b, sizeof(b))) > 0)
		for (i = 0; i < n && y < lines; i++) {
			int c = (unsigned char)b[i], x0;

			if (c == '\n') {
				y++;
				col = 0;
				continue;
			}
			if (col >= cols)
				continue;
			if (c == '\t')
				c = ' ';
			if (c < 32 || c > 126)
				c = '?';
			x0 = col++ * FW;
			for (r = 0; r < FH; r++) {
				unsigned char bits = font6x13[FH * (c - 32) + r];
				int k;

				for (k = 0; k < FW; k++)
					if (bits & (0x80 >> k))
						flt[(y * FH + r) * fbytes + ((x0 + k) >> 3)] |=
							0x80 >> ((x0 + k) & 7);
			}
		}
	close(fd);
	paste_place();
}

static void paste(void)
{
	int fd, n, i = 2, w = 0, h = 0, y, k;
	char hd[32];

	if (text_is_newer()) {
		paste_text();
		return;
	}
	if ((fd = open(PIC_CLIP, O_RDONLY)) < 0)
		return;
	n = read(fd, hd, sizeof(hd));
	if (n < 6 || hd[0] != 'P' || hd[1] != '4') {
		close(fd);
		return;
	}
	for (k = 0; k < 2; k++) {
		int v = 0;

		while (i < n && (hd[i] < '0' || hd[i] > '9'))
			i++;
		while (i < n && hd[i] >= '0' && hd[i] <= '9')
			v = v * 10 + hd[i++] - '0';
		if (k)
			h = v;
		else
			w = v;
	}
	i++;
	fw = w;
	fhh = h;
	fbytes = (w + 7) / 8;
	if (w <= 0 || h <= 0 || !flt_alloc(fbytes * h)) {
		close(fd);
		return;
	}
	lseek(fd, i, SEEK_SET);
	for (y = 0; y < h; y++)
		if (read(fd, flt + y * fbytes, fbytes) != fbytes)
			memset(flt + y * fbytes, 0, fbytes);
	close(fd);
	paste_place();
}

/* flt (fw x fhh), dropped at the selection's corner (or the top left),
 * selected: to be dragged where it's wanted */
static void paste_place(void)
{
	int x0 = sel_on ? sx0 : 0, y0 = sel_on ? sy0 : 0;

	snapshot();
	stop_text();
	marquee_off();
	drop(x0, y0);
	sx0 = x0, sy0 = y0, sx1 = x0 + fw, sy1 = y0 + fhh;
	sel_norm();
	sel_on = 1;
	tool = T_SELECT;
	dirty = 1;
}

static void command(int menu, int item)
{
	if (menu == 0) {
		switch (item) {
		case 0: may_lose(AFTER_NEW); break;
		case 1: may_lose(AFTER_OPEN); break;
		case 3:
			if (doc_name[0] && save_to(doc_where, doc_name) == 0)
				break;
			/* fall through: no name yet, or it didn't work */
		case 4: dialog(D_SAVE, AFTER_NONE); break;
		case 6: may_lose(AFTER_CLOSE); break;
		}
		return;
	}
	switch (item) {
	case 0: undo(); break;
	case 2: copy_sel(); clear_sel(); break;
	case 3: copy_sel(); break;
	case 4: paste(); break;
	case 5: clear_sel(); break;
	case 7:
		marquee_off();
		sx0 = 0, sy0 = 0, sx1 = cw, sy1 = ch;
		sel_on = 1;
		tool = T_SELECT;
		xor_marquee();
		break;
	case 9: size_dialog(); break;
	}
}

static int mi_en_check(int t, int i)
{
	int old = menu_t, r;

	menu_t = t;
	r = mi_en(i);
	menu_t = old;
	return r;
}

/* ---- the mouse in the window ---- */

static void stop_text(void) { txt_on = 0; }

static void tool_down(int x, int y)	/* x, y: the canvas's */
{
	ax = lx = x;
	ay = ly = y;
	shift_held = shift_state() & 1;
	if (tool != T_TEXT)
		stop_text();
	if (tool != T_SELECT)
		marquee_off();
	switch (tool) {
	case T_SELECT:
		if (sel_on && x >= sx0 && x < sx1 && y >= sy0 && y < sy1) {
			/* inside: it moves (lifted, its place white) */
			xor_marquee();
			snapshot();
			if (lift(sx0, sy0, sx1, sy1) < 0)
				return;
			ox0 = sx0, oy0 = sy0, ox1 = sx1, oy1 = sy1;
			rect_set(ox0, oy0, ox1, oy1, NULL);
			drop(sx0, sy0);		/* (on top of its hole, till it moves) */
			mvx = x - sx0;
			mvy = y - sy0;
			moving = 1;
			dirty = 1;
			return;
		}
		marquee_off();
		pv_on = 1, pv_kind = T_RECT, pv_x0 = pv_x1 = x, pv_y0 = pv_y1 = y;
		xor_preview();
		return;
	case T_PENCIL:
		snapshot();
		pencil_ink = !px(x, y);	/* (on black: white, as MacPaint's) */
		dab_pencil(x, y);
		break;
	case T_BRUSH: snapshot(); dab_brush(x, y); break;
	case T_ERASER: snapshot(); dab_eraser(x, y); break;
	case T_SPRAY: snapshot(); spray(x, y); break;
	case T_FILL: bucket(x, y); break;
	case T_TEXT:
		snapshot();
		txt_on = 1, tx = x, ty = y - FH / 2, tcol = 0;
		return;
	default:		/* the shapes: shown while dragged */
		pv_on = 1, pv_kind = tool, pv_x0 = pv_x1 = x, pv_y0 = pv_y1 = y;
		xor_preview();
		return;
	}
	dirty = 1;
}

static void tool_drag(int x, int y)
{
	switch (tool) {
	case T_PENCIL: along(lx, ly, x, y, dab_pencil); break;
	case T_BRUSH: along(lx, ly, x, y, dab_brush); break;
	case T_ERASER: along(lx, ly, x, y, dab_eraser); break;
	case T_SPRAY: spray(x, y); break;
	case T_SELECT:
		if (moving) {
			int nx = x - mvx, ny = y - mvy;

			unplace(sx0, sy0, sx1, sy1);	/* where it was: back */
			sx0 = nx, sy0 = ny, sx1 = nx + fw, sy1 = ny + fhh;
			drop(nx, ny);
			break;
		}
		/* fall through: the marquee's rectangle, as a shape's */
	default:
		if (pv_on) {
			xor_preview();
			constrain(&x, &y);
			pv_x1 = x, pv_y1 = y;
			xor_preview();
		}
		break;
	}
	lx = x;
	ly = y;
}

static void tool_up(int x, int y)
{
	/* (where it was let go, if no drag got there: a quick flick) */
	if ((x != lx || y != ly) && !(tool == T_SELECT && !moving && !pv_on))
		tool_drag(x, y);
	if (tool == T_SELECT) {
		if (moving) {
			moving = 0;
			sel_on = 1;
			flush();
			xor_marquee();
			return;
		}
		if (pv_on) {
			xor_preview();
			pv_on = 0;
			sx0 = pv_x0, sy0 = pv_y0, sx1 = pv_x1 + 1, sy1 = pv_y1 + 1;
			norm(&sx0, &sy0, &sx1, &sy1);
			sel_norm();
			if (sx1 - sx0 > 1 && sy1 - sy0 > 1) {
				sel_on = 1;
				xor_marquee();
			}
		}
		return;
	}
	if (!pv_on)
		return;
	xor_preview();		/* (off the screen: into the canvas) */
	pv_on = 0;
	snapshot();
	line_w = line_px[size];
	switch (tool) {
	case T_LINE: along(pv_x0, pv_y0, pv_x1, pv_y1, dab_line); break;
	case T_RECT: rect_into(pv_x0, pv_y0, pv_x1, pv_y1, 0); break;
	case T_FRECT: rect_into(pv_x0, pv_y0, pv_x1, pv_y1, 1); break;
	case T_OVAL: oval_into(pv_x0, pv_y0, pv_x1, pv_y1, 0); break;
	case T_FOVAL: oval_into(pv_x0, pv_y0, pv_x1, pv_y1, 1); break;
	}
	dirty = 1;
}

static void click(int x, int y, int clicks)
{
	int i;

	if (x >= CX && x < CX + vw && y >= CY && y < CY + vh) {
		down = 1;
		tool_down(x - CX + vx, y - CY + vy);
		return;
	}
	if (bar_click(x, y))
		return;
	for (i = 0; i < NT; i++) {	/* a tool */
		int tx0 = TX0 + (i % 2) * TB, ty0 = TY0 + (i / 2) * TB;

		if (x >= tx0 && x < tx0 + TB && y >= ty0 && y < ty0 + TB) {
			int old = tool;

			stop_text();
			if (i != T_SELECT)
				marquee_off();
			tool = i;
			draw_tool(old);
			draw_tool(i);
			return;
		}
	}
	for (i = 0; i < 3; i++)		/* a size */
		if (x >= TX0 && x < TX0 + 2 * TB && y >= sizes_y + i * 14 && y < sizes_y + i * 14 + 14) {
			size = i;
			draw_sizes();
			return;
		}
	for (i = 0; i < 16; i++) {	/* a pattern */
		int px0 = CX + i * (PATW + 4);

		if (x >= px0 && x < px0 + PATW && y >= pats_y && y < pats_y + PATH) {
			pat = i;
			draw_pats();
			return;
		}
	}
}

/* ---- keys ---- */

static void key(int c)
{
	if (c > 0 && c < 32 && c != '\r' && c != '\n' && c != 8) {	/* Command-letters */
		int k = c + '@', i;

		for (i = 0; i < NFILE; i++)
			if (file_keys[i] == k) {
				command(0, i);
				return;
			}
		for (i = 0; i < NEDIT; i++)
			if (edit_keys[i] == k && mi_en_check(1, i)) {
				command(1, i);
				return;
			}
		if (k == 'Q')
			may_lose(AFTER_CLOSE);
		return;
	}
	if (txt_on) {
		text_key(c);
		return;
	}
	if ((c == 8 || c == 127) && sel_on)
		clear_sel();
}

/* a key for the text being typed */
static void text_key(int c)
{
	{
		if (c == '\r' || c == '\n') {
			ty += FH;
			tcol = 0;
		} else if ((c == 8 || c == 127) && tcol > 0) {
			int x, y, x0 = tx + --tcol * FW;

			for (y = ty; y < ty + FH; y++)	/* (back as it was) */
				for (x = x0; x < x0 + FW; x++)
					if (x >= 0 && y >= 0 && x < cw && y < ch)
						pset(x, y, un[y * cstride + (x >> 3)] >> (7 - (x & 7)) & 1);
			changed(x0, ty, x0 + FW, ty + FH);
		} else if (c >= 32 && c < 127) {
			glyph(tx + tcol++ * FW, ty, c);
			dirty = 1;
		}
	}
}

/* ---- the app ---- */

int main(int argc, char **argv)
{
	struct nug_event e;
	int r, i;

	if (nug_init() < 0)
		return 1;
	/* (the application menu's About) */
	nug_about("Scribble\n"
		  "A paint program. Part of mac68k Linux.\n"
		  ":)");
	/* the canvas: on whole u16s (Edit > Canvas Size, or a picture's own) */
	cw = nug_screen_w >= 700 ? 400 : 352;
	ch = nug_screen_h >= 360 ? 224 : 200;
	cstride = cw / 8;
	sizes_y = TY0 + ((NT + 1) / 2) * TB + 4;
	cv = zalloc(cstride * ch);
	un = zalloc(cstride * ch);
	if (!cv || !un)
		return 1;
	if (argc > 1) {			/* a picture to open: a path, or ProFile:name */
		const char *s = strrchr(argv[1], ':'), *b = strrchr(argv[1], '/');

		if (s && argv[1][0] != '/') {	/* (Volume:Folder:name) */
			const char *f = strchr(argv[1], ':') + 1;

			if (s - f < (int)sizeof(doc_dir)) {
				memcpy(doc_dir, f, s + 1 - f);
				doc_dir[s + 1 - f] = 0;
			}
			open_from('p', s + 1);
		}
		else if (b && !strncmp(argv[1], "/root/", 6)) {
			const char *f = argv[1] + 6;

			if (b >= f && b - f < (int)sizeof(doc_dir)) {
				memcpy(doc_dir, f, b + 1 - f);
				doc_dir[b + 1 - f] = 0;
			}
			open_from('h', b + 1);
		} else if (b && !strncmp(argv[1], "/tmp/", 5) && !strchr(argv[1] + 5, '/'))
			open_from('r', b + 1);
		else if (load_pic(argv[1]) == 0) {
			strncpy(doc_name, b ? b + 1 : argv[1], sizeof(doc_name) - 1);
			doc_where = 'r';
		}
		has_undo = 0;
		dch = 0;
	}
	/* the window: the canvas whole, if the screen has room (the size box
	 * makes it smaller or bigger: scroll bars when it's not all shown) */
	ww = CX + cw + 4;
	wh = CY + ch + 5 + PATH + 4;
	if (ww > nug_screen_w - 8)
		ww = nug_screen_w - 8;
	if (wh > nug_screen_h - 60)
		wh = nug_screen_h - 60;
	layout();
	menus_make();
	if ((win = nug_window(ww, wh, NUG_REDRAWS | NUG_ASK_CLOSE | NUG_GROW | NUG_DIRECT, "Scribble")) < 0)
		return 1;
	title();
	for (;;) {
		/* (a stroke, on the screen itself: the pointer, the kernel's,
		 * followed each blank -- a point each, at once, not the desktop's
		 * word of each move, late and fewer: a quick curve was a few
		 * straight lines, behind the hand. The button's let go seen at
		 * once too. The desktop's moves meanwhile passed over: drawn to,
		 * a moment old, they'd cut back across the stroke) */
		static int spx, spy, followed;	/* (this stroke followed so: the
						 * desktop's moves passed over till
						 * it's let go, those after too) */
		int px, py, follow = down && !sb_drag && tool != T_SPRAY && dwin < 0 && swin < 0 &&
				     nug_button() == 1 && nug_pointer(win, &px, &py);

		if (!down)		/* (the menu bar's items on or off, as now --
					 * not each blank of a stroke: Paste's
					 * two looks for the clipboards) */
			menus_now();
		if (quit_now || (r = nug_event(&e, follow ? 0 : down && tool == T_SPRAY ? 100 : -1)) < 0)
			break;
		if (r == 0 && follow) {
			followed = 1;
			if (px != spx || py != spy) {
				spx = px, spy = py;
				tool_drag(px - CX + vx, py - CY + vy);
				flush();
			}
			nug_blank();
			continue;
		}
		if (r > 0 && e.type == NUG_DOWN)
			spx = e.x, spy = e.y, followed = 0;
		if (r == 0) {			/* (the spray, held still) */
			if (down)
				spray(lx, ly);
			flush();
			continue;
		}
		if (e.win == dwin && dwin >= 0) {	/* the dialog */
			switch (e.type) {
			case NUG_DOWN: dclick(e.x, e.y, e.clicks); dredraw(); break;
			case NUG_UP: dup_(e.x, e.y); dredraw(); break;
			case NUG_KEY:
				for (i = 0; i < e.n; i++) {
					int c = (unsigned char)e.key[i];

					if (c == 033 && i + 2 < e.n && e.key[i + 1] == '[') {
						c = e.key[i + 2] == 'A' ? 1001 : e.key[i + 2] == 'B' ? 1002 : 0;
						i += 2;
					}
					if (c)
						dkey(c);
					if (dwin < 0)
						break;
				}
				dredraw();
				break;
			case NUG_EXPOSE:
				nug_clip(dwin, e.x, e.y, e.x1, e.y1);
				dredraw();
				nug_clip_off();
				break;
			case NUG_CLOSED:
				dwin = -1;
				break;
			}
			flush();
			continue;
		}
		if (e.win == swin && swin >= 0) {	/* Canvas Size */
			switch (e.type) {
			case NUG_DOWN: s_held = s_at(e.x, e.y); sdraw(); break;
			case NUG_UP: s_up(e.x, e.y); break;
			case NUG_KEY:		/* (1-5: a size; Escape: Cancel) */
				if (e.key[0] >= '1' && e.key[0] < '1' + NCS) {
					s_held = e.key[0] - '1';
					s_up(40, 36 + s_held * 26);
				} else if (e.key[0] == 033 || e.key[0] == '.' - '@' || e.key[0] == 'W' - '@')
					sclose();
				break;
			case NUG_EXPOSE:
				nug_clip(swin, e.x, e.y, e.x1, e.y1);
				sdraw();
				nug_clip_off();
				break;
			case NUG_CLOSED: swin = -1; break;
			}
			flush();
			continue;
		}
		if (e.win != win)
			continue;
		if ((dwin >= 0 || swin >= 0) &&
		    (e.type == NUG_DOWN || e.type == NUG_KEY || e.type == NUG_MENU)) {
			nug_beep();		/* (the dialog first) */
			continue;
		}
		switch (e.type) {
		case NUG_MENU:
			menu_chosen(e.x);
			break;
		case NUG_DOWN:
			click(e.x, e.y, e.clicks);
			break;
		case NUG_DRAG:
			if (sb_drag)
				bar_drag(e.x, e.y);
			else if (follow || followed)
				;		/* (followed already, each blank) */
			else if (down) {
				/* (a shape's outline: only where the pointer's got
				 * to, if it's moved on again already) */
				if (pv_on && nug_queued())
					break;
				tool_drag(e.x - CX + vx, e.y - CY + vy);
			}
			break;
		case NUG_UP:
			sb_drag = 0;
			if (down) {
				down = 0;
				tool_up(e.x - CX + vx, e.y - CY + vy);
			}
			break;
		case NUG_KEY:
			for (i = 0; i < e.n; i++) {
				int c = (unsigned char)e.key[i];

				if (c == 033 && i + 2 < e.n && e.key[i + 1] == '[') {
					i += 2;		/* (an arrow: nothing here) */
					continue;
				}
				key(c);
			}
			break;
		case NUG_EXPOSE:
			nug_clip(win, e.x, e.y, e.x1, e.y1);
			draw_all();
			nug_clip_off();
			break;
		case NUG_SIZE:			/* (resized: its picture white) */
			ww = e.x;
			wh = e.y;
			layout();
			draw_all();
			break;
		case NUG_CLOSED:
			if (e.x == 1)		/* asked: unsaved changes? */
				may_lose(AFTER_CLOSE);
			else
				return 0;
			break;
		}
		flush();
	}
	return 0;
}
