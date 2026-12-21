/*
 * Facets: a match-three game for the desktop (nugapp.h): an app of its
 * own, which on the Lisa lives in the ProFile's Games folder.
 *
 * Swap two gems side by side (click one, then the other; or drag one onto
 * its neighbor) to make a row or column of three or more of a kind: they
 * go, those above fall, and new ones drop in -- and what falls may make
 * more (each chain worth more). A swap that makes none is undone. H (or
 * Hint) shows a move; when there's none, the gems are shuffled. N (or New
 * Game) starts again, A has it play itself (again: you play); Command-Q
 * and -W close.
 *
 * Black and white: seven gems, told apart by their shape and their fill
 * (solid, gray, outline), made from their shapes at the start for the
 * screen's pixels (the Lisa's are tall). The board's made in a picture of
 * its own and copied to the window whole (nothing blinks), on the screen
 * itself when the desktop lets it (NUG_DIRECT), else through it. Gems
 * slide, shrink and fall a pixel at a time, timed by the screen's blanks
 * (the Plus) or the clock (the Lisa), a frame each blank; through the
 * desktop, a frame each time it's drawn (nug_sync).
 */
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include "nugapp.h"

#define N	8			/* the board, N by N */
#define KINDS	7
#define EMPTY	-1

static signed char board[N][N];
static int win, fh, cw = 30, ch = 30, gw = 24, gh = 24, bx = 8, by = 8, px, pw = 110, ww, wh;
static int sel_r = -1, sel_c = -1, down_r = -1, down_c = -1, down_x, down_y, dragged;
static long score, best;
static int chain, quit_now, redraw, demo;
#define SIZES	4			/* full, 3/4, 1/2, 1/4 */
static unsigned short gem_bits[SIZES][KINDS][24][2];	/* [size][kind][row][2 words] */
static unsigned short gem_mask[SIZES][KINDS][24][2];

#define BTN_H	20
#define NEW_Y	8
#define HINT_Y	(NEW_Y + BTN_H + 8)
#define STAT_Y	(HINT_Y + BTN_H + 14)

/* ---- the gems, made from their shapes ---- */

/* in the shape of kind k? x, y from -1000 to 1000 across its box */
static int in_shape(int k, long x, long y)
{
	long ax = x < 0 ? -x : x, ay = y < 0 ? -y : y, r2 = x * x + y * y;

	switch (k) {
	case 0: return r2 <= 900L * 900;				/* a disc */
	case 1: return ax + ay <= 950;				/* a diamond */
	case 2: return ax <= 780 && ay <= 780;			/* a square */
	case 3: return y >= -900 && y <= 750 && ax * 2 <= (y + 900) * 1150 / 1000;	/* a triangle */
	case 4: return ax <= 900 && ay <= 900 && ax + ay <= 1250;	/* an octagon */
	case 5: return (ax <= 300 && ay <= 900) || (ay <= 300 && ax <= 900);	/* a cross */
	default: return r2 <= 920L * 920 && r2 >= 520L * 520;	/* a ring */
	}
}

/* each kind's fill: 0 solid, 1 gray inside a black edge, 2 an outline */
static const unsigned char fills[KINDS] = { 0, 1, 2, 0, 1, 0, 0 };	/* (the cross: too thin to outline) */

/* each at full size and smaller (a matched one shrinks away), centered in
 * the full one's box; and its mask, its shape filled (drawn over another,
 * as they slide past, it hides what's under it) */
static void make_gems(void)
{
	static unsigned char in[24 + 4][24 + 4];	/* (two pixels round it: outside) */
	int s, k, r, c;

	for (s = 0; s < SIZES; s++) {
		int sw = gw * (SIZES - s) / SIZES, sh = gh * (SIZES - s) / SIZES;
		int ox = (gw - sw) / 2, oy = (gh - sh) / 2;

		for (k = 0; k < KINDS; k++) {
			memset(in, 0, sizeof(in));
			for (r = 0; r < sh; r++)
				for (c = 0; c < sw; c++) {
					long x = (2000L * c + 1000) / sw - 1000, y = (2000L * r + 1000) / sh - 1000;

					in[r + 2][c + 2] = in_shape(k, x, y);
				}
			for (r = 0; r < sh; r++)
				for (c = 0; c < sw; c++) {
					int y = r + 2, x = c + 2, on = in[y][x], gx = c + ox;
					int edge = !in[y - 1][x] || !in[y + 1][x] || !in[y][x - 1] || !in[y][x + 1];

					if (!on)
						continue;
					gem_mask[s][k][r + oy][gx >> 4] |= 0x8000 >> (gx & 15);
					if (fills[k] == 1)	/* (gray: every other pixel, the edge black) */
						on = edge || ((r + c) & 1);
					else if (fills[k] == 2)	/* (an outline, two pixels across) */
						on = edge || !in[y - 2][x] || !in[y + 2][x] || !in[y][x - 2] || !in[y][x + 2];
					if (on)
						gem_bits[s][k][r + oy][gx >> 4] |= 0x8000 >> (gx & 15);
				}
		}
	}
}

/* ---- the rules ---- */

static int matched[N][N];

/* the runs of three or more marked: how many gems */
static int find_matches(void)
{
	int r, c, k, n = 0;

	memset(matched, 0, sizeof(matched));
	for (r = 0; r < N; r++)
		for (c = 0; c < N; c++) {
			int v = board[r][c];

			if (v == EMPTY)
				continue;
			if (c <= N - 3 && board[r][c + 1] == v && board[r][c + 2] == v)
				for (k = c; k < N && board[r][k] == v; k++)
					matched[r][k] = 1;
			if (r <= N - 3 && board[r + 1][c] == v && board[r + 2][c] == v)
				for (k = r; k < N && board[k][c] == v; k++)
					matched[k][c] = 1;
		}
	for (r = 0; r < N; r++)
		for (c = 0; c < N; c++)
			n += matched[r][c];
	return n;
}

static void swap(int r0, int c0, int r1, int c1)
{
	signed char t = board[r0][c0];

	board[r0][c0] = board[r1][c1];
	board[r1][c1] = t;
}

/* a swap that would make a match: 1, and where (hr, hc, hr2, hc2) */
static int find_move(int *hr, int *hc, int *hr2, int *hc2)
{
	int r, c, d;

	for (r = 0; r < N; r++)
		for (c = 0; c < N; c++)
			for (d = 0; d < 2; d++) {
				int r1 = r + d, c1 = c + !d, ok;

				if (r1 >= N || c1 >= N)
					continue;
				swap(r, c, r1, c1);
				ok = find_matches() > 0;
				swap(r, c, r1, c1);
				if (ok) {
					*hr = r, *hc = c, *hr2 = r1, *hc2 = c1;
					return 1;
				}
			}
	return 0;
}

/* a new board: no match on it, and a move to make */
static void deal(void)
{
	int r, c, a, b, d, e;

	do {
		for (r = 0; r < N; r++)
			for (c = 0; c < N; c++) {
				do
					board[r][c] = rand() % KINDS;
				while ((c >= 2 && board[r][c - 1] == board[r][c] && board[r][c - 2] == board[r][c]) ||
				       (r >= 2 && board[r - 1][c] == board[r][c] && board[r - 2][c] == board[r][c]));
			}
	} while (!find_move(&a, &b, &d, &e));
	find_matches();		/* (matched cleared) */
}

/* ---- drawing ---- */

static void text(int x, int y, const char *s, int color)
{
	nug_text(win, x, y, NUG_SYSTEM, color, s, strlen(s));
}

/*
 * The board's picture, made here and copied to the window whole: a cell
 * drawn on the screen as a white fill and then its gem blinked, and a gem
 * moved a pixel at a time would too. Its rows are the board's; its left
 * edge, X0 in the window, where the screen's bytes start (the window's x
 * plus X0 a multiple of 8), so a copy of it goes a row at a time, not a
 * word at a time shifted.
 */
#define BWW	16			/* its row: 16 words (256 pixels) */
static unsigned short *pic;		/* (BWW * N * 30, allocated: see cg) */
#define PICSZ	(BWW * N * 30 * 2)
static int X0 = -1;

/* x0, y0 to x1, y1 (past) of the picture: 0 white, 1 black, 2 inverted */
static void pic_fill(int x0, int y0, int x1, int y1, int how)
{
	int w, w0, w1, y;

	if (x0 < 0)
		x0 = 0;
	if (x1 > BWW * 16)
		x1 = BWW * 16;
	if (y0 < 0)
		y0 = 0;
	if (y1 > N * ch)
		y1 = N * ch;
	if (x0 >= x1 || y0 >= y1)
		return;
	w0 = x0 >> 4, w1 = (x1 - 1) >> 4;
	for (w = w0; w <= w1; w++) {
		unsigned short m = 0xffff, *d = pic + (long)y0 * BWW + w;

		if (w == w0)
			m &= 0xffffu >> (x0 & 15);
		if (w == w1)
			m &= ~(0xffffu >> (((x1 - 1) & 15) + 1));
		for (y = y0; y < y1; y++, d += BWW)
			if (how == 0)
				*d &= ~m;
			else if (how == 1)
				*d |= m;
			else
				*d ^= m;
	}
}

static void pic_frame(int x0, int y0, int x1, int y1)
{
	pic_fill(x0, y0, x1, y0 + 1, 1);
	pic_fill(x0, y1 - 1, x1, y1, 1);
	pic_fill(x0, y0, x0 + 1, y1, 1);
	pic_fill(x1 - 1, y0, x1, y1, 1);
}

/* gem k at size s, its box's corner at gx, gy of the picture, only its
 * rows from y0 to y1 (past): what's under its shape hidden */
static void put_gem(int s, int k, int gx, int gy, int y0, int y1)
{
	const unsigned short (*b)[2] = gem_bits[s][k], (*m)[2] = gem_mask[s][k];
	int w = gx >> 4, sh = gx & 15, r;
	unsigned short *d = pic + (long)gy * BWW + w;

	if (y1 > N * ch)
		y1 = N * ch;
	for (r = 0; r < gh; r++, d += BWW) {
		unsigned long v, mm;

		if (gy + r < y0 || gy + r >= y1 || !m[r][0] && !m[r][1])
			continue;
		v = (unsigned long)b[r][0] << 16 | b[r][1];
		mm = (unsigned long)m[r][0] << 16 | m[r][1];
		d[0] = (d[0] & ~(unsigned short)(mm >> (16 + sh))) | (unsigned short)(v >> (16 + sh));
		d[1] = (d[1] & ~(unsigned short)(mm >> sh)) | (unsigned short)(v >> sh);
		if (sh)
			d[2] = (d[2] & ~(unsigned short)(mm << (16 - sh))) | (unsigned short)(v << (16 - sh));
	}
}

/*
 * The gems as they're drawn in each column (full size): shifted there
 * once, three words a row, not each time (a fall draws dozens a frame).
 * Made again when X0 changes.
 */
static unsigned short (*cg)[KINDS][24][3], (*cm)[KINDS][24][3];	/* (allocated: in the
					 * program's data they took its block past 32 KB) */

static void make_cols(void)
{
	int c, k, r;

	for (c = 0; c < N; c++) {
		int sh = (bx + c * cw - X0 + (cw - gw) / 2) & 15;

		for (k = 0; k < KINDS; k++)
			for (r = 0; r < gh; r++) {
				unsigned long v = (unsigned long)gem_bits[0][k][r][0] << 16 | gem_bits[0][k][r][1];
				unsigned long m = (unsigned long)gem_mask[0][k][r][0] << 16 | gem_mask[0][k][r][1];

				cg[c][k][r][0] = v >> (16 + sh), cm[c][k][r][0] = m >> (16 + sh);
				cg[c][k][r][1] = v >> sh, cm[c][k][r][1] = m >> sh;
				cg[c][k][r][2] = sh ? v << (16 - sh) : 0, cm[c][k][r][2] = sh ? m << (16 - sh) : 0;
			}
	}
}

/* gem k in column c, its box's top at gy, only its rows from y0 to y1 */
static void col_gem(int c, int k, int gy, int y0, int y1)
{
	const unsigned short (*b)[3] = cg[c][k], (*m)[3] = cm[c][k];
	unsigned short *d = pic + (long)gy * BWW + ((bx + c * cw - X0 + (cw - gw) / 2) >> 4);
	int r = 0, n = gh;

	if (y1 > N * ch)
		y1 = N * ch;
	if (gy < y0)
		r = y0 - gy;
	if (gy + n > y1)
		n = y1 - gy;
	for (d += r * BWW; r < n; r++, d += BWW) {
		d[0] = (d[0] & ~m[r][0]) | b[r][0];
		d[1] = (d[1] & ~m[r][1]) | b[r][1];
		d[2] = (d[2] & ~m[r][2]) | b[r][2];
	}
}

/* cell r, c of the picture as it stands */
static void pic_cell(int r, int c)
{
	int x = bx + c * cw - X0, y = r * ch, v = board[r][c];

	pic_fill(x, y, x + cw, y + ch, 0);
	if (v != EMPTY)
		col_gem(c, v, y + (ch - gh) / 2, y, y + ch);
	if (r == sel_r && c == sel_c) {		/* (the one picked: a thick frame) */
		pic_frame(x + 1, y + 1, x + cw - 1, y + ch - 1);
		pic_frame(x + 2, y + 2, x + cw - 2, y + ch - 2);
	}
}

/* the whole picture: the cells, and the board's frame at their sides */
static void pic_all(void)
{
	int r, c;

	memset(pic, 0, PICSZ);
	pic_fill(bx - 2 - X0, 0, bx - 1 - X0, N * ch, 1);
	pic_fill(bx + N * cw + 1 - X0, 0, bx + N * cw + 2 - X0, N * ch, 1);
	for (r = 0; r < N; r++)
		for (c = 0; c < N; c++)
			pic_cell(r, c);
}

/* (before drawing in it: the window moved, a new X0, the picture made
 * again -- the same pixels in the window, so nothing's sent for that) */
static void pic_place(void)
{
	int x = X0 < 0 ? 0 : X0;

	if (nug_direct(win))
		x = (8 - (nug_screen_x(win) & 7)) & 7;
	if (x != X0) {
		X0 = x;
		make_cols();
		pic_all();
	}
}

/* the window's x0 to x1, the picture's rows y0 to y1 (past), copied there
 * (in whole words of it) */
static void push(int x0, int y0, int x1, int y1)
{
	const unsigned short *src;
	int w0, w1, n;

	x0 -= X0, x1 -= X0;
	if (x0 < 0)
		x0 = 0;
	w0 = x0 >> 4, w1 = (x1 + 15) >> 4;
	if (w1 > BWW)
		w1 = BWW;
	if (y0 < 0)
		y0 = 0;
	if (y1 > N * ch)
		y1 = N * ch;
	n = w1 - w0;
	if (n <= 0 || y0 >= y1)
		return;
	src = pic + (long)y0 * BWW + w0;	/* (its rows as they are: BWW words apart) */
	nug_bits_stride(win, X0 + w0 * 16, by + y0, n * 16, y1 - y0, src, BWW, NUG_COPY);
}

static void push_cell(int r, int c)
{
	push(bx + c * cw, r * ch, bx + c * cw + cw, r * ch + ch);
}

static void draw_cell(int r, int c)
{
	pic_place();
	pic_cell(r, c);
	push_cell(r, c);
}

static void invert_cell(int r, int c)
{
	int x = bx + c * cw, y = r * ch;

	pic_place();
	pic_fill(x + 1 - X0, y + 1, x + cw - 1 - X0, y + ch - 1, 2);
	push_cell(r, c);
}

/* the board drawn again, all at once */
static void draw_board(void)
{
	pic_place();
	pic_all();
	push(X0, 0, X0 + BWW * 16, N * ch);
}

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

static int held;

static void button(int y, const char *t, int on)
{
	nug_fill(win, px, y, px + pw, y + BTN_H, on ? NUG_BLACK : NUG_WHITE);
	nug_frame(win, px, y, px + pw, y + BTN_H);
	text(px + (pw - nug_text_w(NUG_SYSTEM, t, strlen(t))) / 2, y + (BTN_H - fh) / 2, t,
	     on ? NUG_TEXT_WHITE : NUG_TEXT_BLACK);
}

static const char *note = "";

static void draw_buttons(void)
{
	button(NEW_Y, "New Game", held == 1);
	button(HINT_Y, "Hint", held == 2);
}

/*
 * The score and the rest: a line drawn only when it changes (while the
 * window draws on the screen itself, its text still goes through the
 * desktop, a moment later: the whole panel wiped each time flickered).
 */
static char shown[4][40];

static void draw_stats(int all)
{
	char s[4][40];
	int i;

	num(strcpy(s[0], "Score ") + 6, score);
	num(strcpy(s[1], "Best ") + 5, best);
	if (chain > 1)
		num(strcpy(s[2], "Chain x") + 7, chain);
	else
		s[2][0] = 0;
	strcpy(s[3], note);
	for (i = 0; i < 4; i++) {
		int y = STAT_Y + (i < 3 ? i : 4) * (fh + 3);

		if (!all && !strcmp(s[i], shown[i]))
			continue;
		nug_fill(win, px, y, ww, y + fh + 1, NUG_WHITE);
		if (s[i][0])
			text(px, y, s[i], NUG_TEXT_BLACK);
		strcpy(shown[i], s[i]);
	}
}

/* (round the board white, but not under its frame or the picture: that,
 * white first, blinked) */
static void draw_all(void)
{
	int L = bx - 2, R = bx + N * cw + 2, T = by - 2, B = by + N * ch + 2;

	nug_fill(win, 0, 0, L, wh, NUG_WHITE);
	nug_fill(win, R, 0, px, wh, NUG_WHITE);
	nug_fill(win, L, 0, R, T, NUG_WHITE);
	nug_fill(win, L, B, R, wh, NUG_WHITE);
	nug_fill(win, L + 1, T + 1, R - 1, by, NUG_WHITE);
	nug_fill(win, L + 1, B - 2, R - 1, B - 1, NUG_WHITE);
	nug_frame(win, L, T, R, B);
	draw_board();
	nug_fill(win, px, 0, ww, wh, NUG_WHITE);
	draw_buttons();
	draw_stats(1);
}

/* ---- the pace: a step of an animation on the screen, then a pause ---- */

static int in_flight;

/* events while animating: an expose drawn after, a close kept, the rest
 * (clicks) let go */
static void take(struct nug_event *e)
{
	if (e->type == NUG_EXPOSE)
		redraw = 1;
	else if (e->type == NUG_CLOSED)
		quit_now = 1;
	else if (e->type == NUG_DONE && e->x == 2)
		in_flight = 0;
}

/* what's drawn shown, and ms gone by (through the desktop: once it's on
 * the screen, nug_sync) */
static void step(int ms)
{
	struct nug_event e;
	long waited = 0;

	if (!nug_direct(win)) {
		nug_sync();
		in_flight = 1;
		while (in_flight && !quit_now && nug_event(&e, 500) > 0)
			take(&e);
		in_flight = 0;
	}
	nug_show();
	while (waited < ms && !quit_now) {	/* (whole ticks: 40 ms each) */
		if (nug_event(&e, ms - waited) > 0)
			take(&e);
		waited += 40;
	}
}

/*
 * The time: the screen's blanks counted (60.15 a second; the kernel's
 * count, read where it's kept), not the clock, which moves only at the
 * tick (40 ms: a falling gem 10 pixels at a time). On the Lisa, the clock.
 */
#define MACPLUSFB_VBLADDR	_IOR('F', 0x95, unsigned long)
static volatile unsigned long *vblp;
static unsigned long vbl0;

static void clock_open(void)
{
	unsigned long a = 0;
	int fd = open("/dev/fb0", O_RDWR);

	if (fd >= 0 && ioctl(fd, MACPLUSFB_VBLADDR, &a) == 0 && a) {
		vblp = (volatile unsigned long *)a;
		vbl0 = *vblp & 0x7fffffff;
	}
	if (fd >= 0)
		close(fd);
}

static long now_ms(void)
{
	struct timespec t;

	if (vblp)
		return (long)((*vblp & 0x7fffffff) - vbl0) * 133 >> 3;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

/* a frame of an animation shown; then till the next: on the screen
 * itself, the screen's next blank; through the desktop, once it's drawn */
static void next_frame(void)
{
	struct nug_event e;

	if (!nug_direct(win)) {
		step(0);
		return;
	}
	nug_show();
	while (!quit_now && nug_event(&e, 0) > 0)
		take(&e);
	if (vblp) {
		unsigned long v = *vblp;

		while (*vblp == v)
			;
	} else if (nug_event(&e, 20) > 0)
		take(&e);
}

/* the part to send: the window's x0 to x1, the picture's rows y0 to y1 */
static int ax0, ay0, ax1, ay1;

static void area(int x0, int y0, int x1, int y1)
{
	if (y0 < ay0)
		ay0 = y0;
	if (x0 < ax0)
		ax0 = x0;
	if (x1 > ax1)
		ax1 = x1;
	if (y1 > ay1)
		ay1 = y1;
}

/* gems r0, c0 and r1, c1 (side by side, just swapped) slid into their
 * places from each other's, slowing as they come */
#define SLIDE_MS	150

static void slide(int r0, int c0, int r1, int c1)
{
	int x0 = bx + (c0 < c1 ? c0 : c1) * cw, x1 = bx + ((c0 > c1 ? c0 : c1) + 1) * cw;
	int y0 = (r0 < r1 ? r0 : r1) * ch, y1 = ((r0 > r1 ? r0 : r1) + 1) * ch;
	int dx = (c1 - c0) * cw, dy = (r1 - r0) * ch;
	long t0 = now_ms(), t, f;

	for (;;) {
		int gx, gy;

		t = now_ms() - t0;
		if (t > SLIDE_MS)
			t = SLIDE_MS;
		f = 256 - 256L * (SLIDE_MS - t) * (SLIDE_MS - t) / ((long)SLIDE_MS * SLIDE_MS);	/* (0 to 256) */
		pic_place();
		gx = bx + c0 * cw - X0 + (cw - gw) / 2, gy = r0 * ch + (ch - gh) / 2;
		pic_fill(x0 - X0, y0, x1 - X0, y1, 0);
		put_gem(0, board[r0][c0], gx + dx * (256 - f) / 256, gy + dy * (256 - f) / 256, y0, y1);
		put_gem(0, board[r1][c1], gx + dx * f / 256, gy + dy * f / 256, y0, y1);
		push(x0, y0, x1, y1);
		if (t >= SLIDE_MS || quit_now)
			break;
		next_frame();
	}
}

/* the matched gems: a flash, then they shrink away (the board's cells
 * empty after) */
#define FLASH_MS	70
#define GO_MS		200

static void vanish(void)
{
	int r, c, st, was = -1;
	long t0 = now_ms(), t;

	ax0 = ay0 = 9999, ax1 = ay1 = 0;
	for (r = 0; r < N; r++)
		for (c = 0; c < N; c++)
			if (matched[r][c])
				area(bx + c * cw, r * ch, bx + c * cw + cw, r * ch + ch);
	for (;;) {
		t = now_ms() - t0;
		st = t < FLASH_MS ? 0 : t >= GO_MS ? SIZES : 1 + (t - FLASH_MS) * (SIZES - 1) / (GO_MS - FLASH_MS);
		if (st != was) {
			pic_place();
			for (r = 0; r < N; r++)
				for (c = 0; c < N; c++) {
					int x = bx + c * cw - X0, y = r * ch;

					if (!matched[r][c])
						continue;
					pic_fill(x, y, x + cw, y + ch, 0);
					if (st < SIZES)
						put_gem(st, board[r][c], x + (cw - gw) / 2, y + (ch - gh) / 2, y, y + ch);
					if (st == 0)
						pic_fill(x + 1, y + 1, x + cw - 1, y + ch - 1, 2);
				}
			push(ax0, ay0, ax1, ay1);
			was = st;
		}
		if (st == SIZES || quit_now)
			break;
		next_frame();
	}
	for (r = 0; r < N; r++)
		for (c = 0; c < N; c++)
			if (matched[r][c])
				board[r][c] = EMPTY;
}

/*
 * The gems over the empty cells fall into them, new ones from above the
 * board into the rest -- all at once, faster as they go (as things fall),
 * each stopping at its place. The board's what it'll be from the start;
 * each column's gems, where they were and where they go.
 */
static void fall(void)
{
	static signed char gk[N][2 * N], gto[N][2 * N];
	static short gfrom[N][2 * N];
	int cnt[N], low[N], done[N], c, r, w, i, left = 0;
	long far[N], last[N], t0, t, d;

	for (c = 0; c < N; c++) {
		cnt[c] = 0, low[c] = -1, done[c] = 0, far[c] = 0, last[c] = -1;
		for (w = r = N - 1; r >= 0; r--)
			if (board[r][c] != EMPTY) {
				if (w != r) {
					i = cnt[c]++;
					gk[c][i] = board[r][c], gto[c][i] = w, gfrom[c][i] = r * ch;
					board[w][c] = board[r][c];
					board[r][c] = EMPTY;
					if (low[c] < 0)
						low[c] = w;
				}
				w--;
			}
		for (r = 0; w >= 0; w--, r++) {		/* (new ones: stacked over the top) */
			i = cnt[c]++;
			board[w][c] = rand() % KINDS;
			gk[c][i] = board[w][c], gto[c][i] = w, gfrom[c][i] = -(r + 1) * ch;
			if (low[c] < 0)
				low[c] = w;
		}
		for (i = 0; i < cnt[c]; i++)
			if (gto[c][i] * ch - gfrom[c][i] > far[c])
				far[c] = gto[c][i] * ch - gfrom[c][i];
		if (low[c] >= 0)
			left++;
	}
	t0 = now_ms();
	while (left) {
		t = now_ms() - t0;
		d = t * t * ch / 10000;			/* (a row of 30: 100 ms) */
		pic_place();
		for (c = 0; c < N; c++) {
			int x = bx + c * cw - X0, yb = 0;

			if (low[c] < 0 || done[c])
				continue;
			/* (down to the lowest that moved since the last frame:
			 * below, they've landed) */
			for (i = 0; i < cnt[c]; i++)
				if (gfrom[c][i] + last[c] < gto[c][i] * ch && (gto[c][i] + 1) * ch > yb) {
					long y = gfrom[c][i] + d;

					if (y > gto[c][i] * ch)
						y = gto[c][i] * ch;
					if (y + ch > yb)
						yb = y + ch;
				}
			pic_fill(x, 0, x + cw, yb, 0);
			for (i = 0; i < cnt[c]; i++) {
				long y = gfrom[c][i] + d;

				if (y > gto[c][i] * ch)
					y = gto[c][i] * ch;
				if (y < yb && y + ch > 0)
					col_gem(c, gk[c][i], (int)y + (ch - gh) / 2, 0, yb);
			}
			push(x + X0, 0, x + X0 + cw, yb);
			last[c] = d;
			if (d >= far[c])
				done[c] = 1, left--;
		}
		if (!left || quit_now)
			break;
		next_frame();
	}
}

/* ---- sounds (on events only; queued, nothing waits) ---- */

static void pluck(int hz, int ms, int vol)
{
	struct nug_note n;

	n.hz = hz, n.hz2 = 0, n.ms = ms;
	n.vol = vol, n.flags = NUG_FADE;
	nug_notes(&n, 1);
}

/* C major from C5: each link of a chain a step up */
static const unsigned short scale[] = { 523, 587, 659, 698, 784, 880, 988, 1047, 1175, 1319 };

/* ---- playing ---- */

static void clear_and_fall(void)
{
	int k, i;

	chain = 0;
	while (!quit_now && (k = find_matches()) > 0) {
		chain++;
		/* (a pluck, up the scale each link; four or more: a fifth above too) */
		i = chain - 1 < 9 ? chain - 1 : 9;
		pluck(scale[i], 70, 160);
		if (k >= 4)
			pluck(scale[i] * 3 / 2, 90, 140);
		vanish();			/* they flash, then go */
		score += (long)k * 10 * chain;
		if (score > best)
			best = score;
		fall();				/* those above fall; new ones in */
		draw_stats(0);			/* (after: its text, through the
						 * desktop, would stall the fall) */
	}
	if (chain >= 3)				/* (a long chain: a little flourish) */
		nug_play("T200 V5 G5/16 C6/16 E6/8");
	draw_stats(0);
}

static void after_moves(void)
{
	int a, b, d, e;

	if (find_move(&a, &b, &d, &e)) {
		note = "";
		return;
	}
	note = "No moves: shuffled";
	nug_play("T180 V5 G5/16 E5/16 C5/16 R/16 C5/16 G5/8");	/* (down, and a new deal) */
	deal();
	draw_board();
	step(40);
}

/* the gems at r0, c0 and r1, c1 swapped, if side by side: kept if it
 * makes a match, else back */
static void try_swap(int r0, int c0, int r1, int c1)
{
	int sr = sel_r, sc = sel_c;

	if (abs(r0 - r1) + abs(c0 - c1) != 1)	/* (side by side only) */
		return;
	sel_r = sel_c = -1;
	if (sr >= 0)
		draw_cell(sr, sc);
	swap(r0, c0, r1, c1);
	nug_sound_stop();
	pluck(880, 20, 110);			/* (the swap: a tick) */
	slide(r0, c0, r1, c1);
	if (!find_matches()) {			/* (no match: back, two low notes) */
		pluck(392, 70, 130);
		pluck(311, 110, 130);
		step(80);
		swap(r0, c0, r1, c1);
		slide(r0, c0, r1, c1);
		return;
	}
	clear_and_fall();
	after_moves();
	draw_stats(0);
}

static void hint(void)
{
	int a, b, d, e, i;

	if (!find_move(&a, &b, &d, &e))
		return;
	for (i = 0; i < 4 && !quit_now; i++) {
		invert_cell(a, b);
		invert_cell(d, e);
		step(160);
	}
}

static int cell_at(int x, int y, int *r, int *c)
{
	if (x < bx || y < by || x >= bx + N * cw || y >= by + N * ch)
		return 0;
	*r = (y - by) / ch;
	*c = (x - bx) / cw;
	return 1;
}

static int button_at(int x, int y)
{
	if (x < px || x >= px + pw)
		return 0;
	return y >= NEW_Y && y < NEW_Y + BTN_H ? 1 : y >= HINT_Y && y < HINT_Y + BTN_H ? 2 : 0;
}

static void new_game(void)
{
	score = 0;
	chain = 0;
	sel_r = sel_c = -1;
	note = "";
	deal();
	draw_board();
	draw_stats(0);
	nug_sound_stop();
	nug_play("T200 V5 C5/16 E5/16 G5/8");
}

static void click(int r, int c)
{
	int sr = sel_r, sc = sel_c;

	if (sr == r && sc == c) {		/* (again: let go) */
		sel_r = sel_c = -1;
		draw_cell(r, c);
		return;
	}
	if (sr >= 0 && ((sr == r && (sc - c == 1 || c - sc == 1)) || (sc == c && (sr - r == 1 || r - sr == 1)))) {
		try_swap(sr, sc, r, c);
		return;
	}
	sel_r = r, sel_c = c;
	if (sr >= 0)
		draw_cell(sr, sc);
	draw_cell(r, c);
}

int main(void)
{
	struct nug_event e;
	int i, r, c;

	if (nug_init() < 0)
		return 1;
	/* (the application menu's About) */
	nug_about("Facets\n"
		  "Swap gems to line up three of a kind.\n"
		  "Part of Nugget Linux.");
	fh = nug_font_h(NUG_SYSTEM);
	if (nug_screen_h < nug_screen_w / 2 + 40) {	/* (the Lisa: tall pixels) */
		ch = 20;
		gh = 16;
	}
	px = bx + N * cw + 14;
	ww = px + pw + 8;
	wh = by + N * ch + 10;
	if (wh < STAT_Y + 6 * (fh + 3))
		wh = STAT_Y + 6 * (fh + 3);
	make_gems();
	cg = malloc(N * sizeof(*cg));
	cm = malloc(N * sizeof(*cm));
	pic = malloc(PICSZ);
	if (!cg || !cm || !pic)
		return 1;
	clock_open();
	srand(time(NULL) ^ getpid());
	deal();
	/* (the menu bar's File: New Game, its N key) */
	nug_item_keys(NUG_FILE, "New Game", 'N', "N");
	nug_item(NUG_FILE, "-", 0, 0);
	/* (the Help menu: a quick guide, in a window the SDK keeps) */
	nug_help("Facets",
		 "Facets\n"
		 "Swap two gems side by side to line up three or more of a kind\n"
		 "in a row or a column: click a gem, then its neighbor, or drag\n"
		 "one onto its neighbor. The line goes, the gems above fall,\n"
		 "and new ones drop in. A fall that makes another line is a\n"
		 "chain, worth more. A swap that makes no line is undone.\n"
		 "When no move is left, the gems are shuffled.\n"
		 "\n"
		 "H shows a hint. N starts a new game.\n"
		 "A lets it play by itself (A again: you play).");
	if ((win = nug_window(ww, wh, NUG_REDRAWS | NUG_DIRECT, "Facets")) < 0)
		return 1;
	while (!quit_now && (i = nug_event(&e, demo ? 800 : -1)) >= 0) {
		if (i == 0 && demo) {		/* (it plays itself: the hint's move) */
			int a, b, d, f;

			if (find_move(&a, &b, &d, &f)) {
				sel_r = a, sel_c = b;
				draw_cell(a, b);
				step(200);
				try_swap(a, b, d, f);
			}
			continue;
		}
		switch (e.type) {
		case NUG_DOWN:
			if ((held = button_at(e.x, e.y)))
				draw_buttons();
			else if (cell_at(e.x, e.y, &r, &c)) {
				down_r = r, down_c = c, down_x = e.x, down_y = e.y, dragged = 0;
				click(r, c);
			}
			break;
		case NUG_DRAG:			/* (dragged half a gem: onto its neighbor) */
			if (down_r >= 0 && !dragged) {
				int dx = e.x - down_x, dy = e.y - down_y;

				if (dx > cw / 2 || dx < -cw / 2 || dy > ch / 2 || dy < -ch / 2) {
					int r1 = down_r, c1 = down_c;

					if ((dx < 0 ? -dx : dx) * ch > (dy < 0 ? -dy : dy) * cw)
						c1 += dx > 0 ? 1 : -1;
					else
						r1 += dy > 0 ? 1 : -1;
					dragged = 1;
					if (r1 >= 0 && r1 < N && c1 >= 0 && c1 < N) {
						sel_r = down_r, sel_c = down_c;
						try_swap(down_r, down_c, r1, c1);
					}
				}
			}
			break;
		case NUG_UP:
			down_r = -1;
			if (held) {
				int h = held;

				held = 0;
				draw_buttons();
				if (button_at(e.x, e.y) == h) {
					if (h == 1)
						new_game();
					else
						hint();
				}
			}
			break;
		case NUG_KEY:
			for (i = 0; i < e.n; i++) {
				char k = e.key[i];

				if (k == 033 && i + 2 < e.n && e.key[i + 1] == '[')
					i += 2;
				else if (k == 'n' || k == 'N')
					new_game();
				else if (k == 'h' || k == 'H')
					hint();
				else if (k == 'a' || k == 'A') {
					demo = !demo;
					nug_sound_stop();
					pluck(demo ? 523 : 784, 40, 120);	/* (up: it plays; down: you) */
					pluck(demo ? 784 : 523, 60, 120);
				}
				else if (k == 'Q' - '@' || k == 'W' - '@')
					return 0;
			}
			break;
		case NUG_EXPOSE:
			nug_clip(win, e.x, e.y, e.x1, e.y1);
			draw_all();
			nug_clip_off();
			break;
		case NUG_CLOSED:
			return 0;
		}
		if (redraw) {
			redraw = 0;
			draw_all();
		}
	}
	return 0;
}
