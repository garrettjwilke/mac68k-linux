/*
 * Bubbles: a bubble shooter for the desktop (nugapp.h): an app of its own,
 * which on the Lisa lives in the ProFile's Games folder.
 *
 * Bubbles hang from the ceiling in rows, each row set half a bubble from
 * the next. Shoot one up from the bottom: it bounces off the sides and
 * sticks where it touches. Three or more of a kind joined together pop,
 * and any left hanging by nothing fall (worth more, the more that fall).
 * Every few shots a new row pushes in from the ceiling; a bubble below the
 * dotted line ends the game. Clear them all for the next level: more rows,
 * more kinds, the ceiling quicker.
 *
 *   the mouse aims (the pointer: where it goes); a click shoots there
 *   left, right arrows: aim            up arrow or Space: shoot
 *   G: the aim guide (its path, a bounce and all), on or off
 *   P: pause                           N: a new game
 * The menu bar's Game menu has them too.
 *
 * Six kinds of bubble, told apart by fill and mark (one bit a pixel: black,
 * white with a dot, gray, stripes across, a ring, stripes slanted): made
 * here at the start, ellipses on the Lisa's tall pixels (28 x 19: round on
 * its screen), circles on the Plus. The game is played in "round" units --
 * the screen's x, its y stretched by bw / bh -- so the bounces and the
 * touches are a circle's. The field is made in memory and copied to the
 * window at once when it changes (a shot landed, a row pushed in); the shot
 * in flight is drawn on the screen itself (NUG_DIRECT, in front), its mask
 * cleared and its picture set; the aim guide's dots are inverted, and
 * inverted again to take them off.
 */
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <sched.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include "nugapp.h"

#define NCOL	8			/* bubbles in a row (the rows between: 7) */
#define NROW	12			/* rows on the field; one put in row NROW: over */
#define NKIND	6
#define SPEED	230			/* a shot's speed: 1/256 px a ms */
#define STEP	3			/* ms a step of its flight */
#define MAXBH	22

static int win, fh, tall;
static int bw, bh;			/* a bubble on the screen */
static int fx, fy, fw, fht;		/* the field on the screen */
static int px, ww, wh;			/* the panel's left, the window */
static long D, RS, LXN, LYN, DEADN;	/* round units, 1/256 px: a bubble across, a row
					 * down, the launcher, the dotted line */

static unsigned short bpic[NKIND][MAXBH * 2], bmask[MAXBH * 2];

static unsigned char g[NROW + 1][NCOL];	/* 0 empty, else kind + 1 */
static int shift;			/* (rows pushed in: which rows sit half over) */
static int cur, nxt;			/* the bubble loaded, the next */
static int aim = 90;			/* degrees: 0 right, 90 up, 180 left */
static long sx, sy, svx, svy;		/* the shot, flying (round units) */
static int flying, drawn_x = -1, drawn_y;
static long last_t;
static long score;
static int level, kinds, shots, per_drop, over, paused, cleared, guide = 1;

static const short sin_t[91] = {
	0, 18, 36, 54, 71, 89, 107, 125, 143, 160, 178, 195, 213,
	230, 248, 265, 282, 299, 316, 333, 350, 367, 384, 400, 416, 433,
	449, 465, 481, 496, 512, 527, 543, 558, 573, 587, 602, 616, 630,
	644, 658, 672, 685, 698, 711, 724, 737, 749, 761, 773, 784, 796,
	807, 818, 828, 839, 849, 859, 868, 878, 887, 896, 904, 912, 920,
	928, 935, 943, 949, 956, 962, 968, 974, 979, 984, 989, 994, 998,
	1002, 1005, 1008, 1011, 1014, 1016, 1018, 1020, 1022, 1023, 1023, 1024, 1024,
};

static int sn(int a) { return a <= 90 ? sin_t[a] : sin_t[180 - a]; }
static int cs(int a) { return a <= 90 ? sin_t[90 - a] : -sin_t[a - 90]; }
static int rnd(int n) { return n > 0 ? rand() % n : 0; }

/*
 * The time: the screen's blanks counted (60.15 a second; the kernel's
 * count, read where it's kept -- no call), not the clock, which moves
 * only at the tick (40 ms: a shot's 36 pixels at a time). On the Lisa,
 * the clock.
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

/* a plucked note (or glide, hz2 not 0): queued, nothing waits */
static void pluck(int hz, int hz2, int ms, int vol)
{
	struct nug_note n;

	n.hz = hz, n.hz2 = hz2, n.ms = ms;
	n.vol = vol, n.flags = NUG_FADE;
	nug_notes(&n, 1);
}

/* ---- the bubbles' pictures ---- */

static void make_pics(void)
{
	long r2 = (long)bw * bw * bh * bh;
	int k, x, y;

	memset(bpic, 0, sizeof(bpic));
	memset(bmask, 0, sizeof(bmask));
	for (y = 0; y < bh; y++)
		for (x = 0; x < bw; x++) {
			/* (centered: X, Y in half pixels; inside if (X/bw)^2 + (Y/bh)^2 <= 1) */
			long X = 2 * x + 1 - bw, Y = 2 * y + 1 - bh;
			long d = X * X * bh * bh + Y * Y * bw * bw;
			unsigned short bit = 0x8000 >> (x & 15);
			int edge = 0, i;

			if (d > r2)
				continue;
			bmask[y * 2 + x / 16] |= bit;
			/* (the edge: a neighbor outside) */
			for (i = 0; i < 4 && !edge; i++) {
				long X2 = X + (i == 0 ? 2 : i == 1 ? -2 : 0);
				long Y2 = Y + (i == 2 ? 2 : i == 3 ? -2 : 0);

				edge = X2 * X2 * bh * bh + Y2 * Y2 * bw * bw > r2;
			}
			for (k = 0; k < NKIND; k++) {
				/* the highlight: a small spot up and to the left */
				long hx = X + bw / 2, hy = Y + bh / 2;
				int hl = hx * hx * bh * bh + hy * hy * bw * bw <= r2 / 14;
				long rr = d * 100 / r2;		/* (0 middle .. 100 edge) */
				int ink;

				switch (k) {
				case 0: ink = !hl; break;			/* black */
				case 1: ink = rr < 12; break;			/* white, a dot */
				case 2: ink = !hl && ((x + y) & 1); break;	/* gray */
				case 3: ink = (tall ? y / 2 : y / 3) & 1; break;	/* stripes */
				case 4: ink = rr >= 25 && rr < 55; break;	/* a ring */
				default: ink = ((x + (tall ? y * 3 / 2 : y)) / 3) & 1; break;	/* slanted */
				}
				if (ink || edge)
					bpic[k][y * 2 + x / 16] |= bit;
			}
		}
}

/* ---- the grid ---- */

static int odd(int r) { return (r + shift) & 1; }
static int ncols(int r) { return odd(r) ? NCOL - 1 : NCOL; }

static long cell_x(int r, int c) { return (long)(c * bw + bw / 2 + (odd(r) ? bw / 2 : 0)) << 8; }
static long cell_y(int r) { return D / 2 + r * RS; }

/* round units to the screen: a bubble's top left */
static int scr_x(long x) { return fx + (int)(x >> 8) - bw / 2; }
static int scr_y(long y) { return fy + (int)((y * bh / bw) >> 8) - bh / 2; }

static void bubble_at(int x, int y, int k)
{
	nug_bits(win, x, y, bw, bh, bmask, NUG_CLEAR);
	nug_bits(win, x, y, bw, bh, bpic[k], NUG_OR);
}

/* the neighbors of r, c: six at most, into nr, nc */
static int neighbors(int r, int c, int *nr, int *nc)
{
	int n = 0, d, cc, o = odd(r);

	for (d = -1; d <= 1; d += 2) {		/* (beside) */
		cc = c + d;
		if (cc >= 0 && cc < ncols(r))
			nr[n] = r, nc[n++] = cc;
	}
	for (d = -1; d <= 1; d += 2) {		/* (above, below: half a bubble over) */
		int rr = r + d, a = o ? c : c - 1;

		if (rr < 0 || rr > NROW)
			continue;
		for (cc = a; cc <= a + 1; cc++)
			if (cc >= 0 && cc < ncols(rr))
				nr[n] = rr, nc[n++] = cc;
	}
	return n;
}

static unsigned char mark[NROW + 1][NCOL];

/* those joined to r, c (of its kind, or any: kind 0), marked; how many */
static int flood(int r, int c, int kind)
{
	static signed char sr[(NROW + 1) * NCOL], sc[(NROW + 1) * NCOL];
	int n = 0, top = 0, nr[6], nc[6], i, k;

	sr[top] = r, sc[top++] = c;
	mark[r][c] = 1;
	while (top) {
		r = sr[--top], c = sc[top];
		n++;
		k = neighbors(r, c, nr, nc);
		for (i = 0; i < k; i++)
			if (!mark[nr[i]][nc[i]] && g[nr[i]][nc[i]] &&
			    (!kind || g[nr[i]][nc[i]] == kind)) {
				mark[nr[i]][nc[i]] = 1;
				sr[top] = nr[i], sc[top++] = nc[i];
			}
	}
	return n;
}

static int count(void)
{
	int r, c, n = 0;

	for (r = 0; r <= NROW; r++)
		for (c = 0; c < NCOL; c++)
			n += g[r][c] != 0;
	return n;
}

/* a kind for the launcher: one still on the field (else any of the level's) */
static int pick(void)
{
	int have[NKIND] = { 0 }, n = 0, r, c, k;

	for (r = 0; r <= NROW; r++)
		for (c = 0; c < NCOL; c++)
			if (g[r][c] && !have[g[r][c] - 1])
				have[g[r][c] - 1] = 1, n++;
	if (!n)
		return rnd(kinds);
	k = rnd(n);
	for (c = 0; c < NKIND; c++)
		if (have[c] && !k--)
			return c;
	return 0;
}

/* a row of the level's kinds, in clumps (one like its left neighbor, or the
 * one below: rows are filled from the bottom up) */
static void fill_row(int r)
{
	int c;

	for (c = 0; c < ncols(r); c++) {
		int k = rnd(kinds);

		if (c && rnd(10) < 4)
			k = g[r][c - 1] - 1;
		else if (r < NROW && g[r + 1][c] && rnd(10) < 3)
			k = g[r + 1][c] - 1;
		g[r][c] = k + 1;
	}
	if (odd(r))
		g[r][NCOL - 1] = 0;
}

/* ---- drawing ---- */

static void text(int x, int y, const char *s)
{
	nug_text(win, x, y, NUG_SYSTEM, NUG_TEXT_BLACK, s, strlen(s));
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

/* the aim guide's dots, as drawn (inverted: again to take them off) */
static short gdx[48], gdy[48];
static int ngd;

static void guide_off(void)
{
	int i;

	for (i = 0; i < ngd; i++)
		nug_fill(win, gdx[i], gdy[i], gdx[i] + 2, gdy[i] + 2, NUG_INVERT);
	ngd = 0;
}

/* a shot's path from the launcher: a dot every few steps, to where it would
 * stop (or a short way, the guide off) */
static int hits(long x, long y)
{
	long lim = D * 7 / 8;
	int r, c, r0;

	if (y <= D / 2)
		return 1;
	r0 = (int)((y - D / 2 + RS / 2) / RS);
	for (r = r0 - 1; r <= r0 + 1; r++) {
		if (r < 0 || r > NROW)
			continue;
		for (c = 0; c < ncols(r); c++) {
			long dx, dy;

			if (!g[r][c])
				continue;
			dx = x - cell_x(r, c);
			dy = y - cell_y(r);
			if (dx > -lim && dx < lim && dy > -lim && dy < lim &&
			    (dx >> 4) * (dx >> 4) + (dy >> 4) * (dy >> 4) < (lim >> 4) * (lim >> 4))
				return 1;
		}
	}
	return 0;
}

static void guide_on(void)
{
	long x = LXN, y = LYN, vx = (long)cs(aim) * D / 3 / 1024, vy = -(long)sn(aim) * D / 3 / 1024;
	int i, max = guide ? 48 : 4;

	ngd = 0;
	if (over || cleared || flying)
		return;
	for (i = 1; ngd < max && i < 400; i++) {
		x += vx;
		y += vy;
		if (x < D / 2)
			x = D - x, vx = -vx;
		if (x > ((long)fw << 8) - D / 2)
			x = (((long)fw << 8) - D / 2) * 2 - x, vx = -vx;
		if (hits(x, y))
			break;
		if (i % 2 == 0 && i > 2) {
			int sx_ = fx + (int)(x >> 8) - 1, sy_ = fy + (int)((y * bh / bw) >> 8) - 1;

			gdx[ngd] = sx_, gdy[ngd++] = sy_;
			nug_fill(win, sx_, sy_, sx_ + 2, sy_ + 2, NUG_INVERT);
		}
	}
}

/*
 * The panel: drawn whole with the window; then only what changed (each a
 * line of text for the desktop to draw: all of them, each shot, were a
 * moment's wait for the next bubble).
 */
static long shown_score = -1;
static int shown_level, shown_next = -1, shown_left = -1, shown_msg = -1;

static int panel_lh(void) { return fh + 4; }

static void panel_line(int y, const char *s)
{
	nug_fill(win, px, y, ww, y + fh + 1, NUG_WHITE);
	if (s)
		text(px, y, s);
}

static void panel_update(void)
{
	char s[40];
	int y = fy, lh = panel_lh(), i, n = per_drop - shots, m;

	if (score != shown_score) {
		num(s, score);
		panel_line(y + lh, s);
		shown_score = score;
	}
	if (level != shown_level) {
		num(strcpy(s, "Level ") + 6, level);
		panel_line(y + 2 * lh + 6, s);
		shown_level = level;
	}
	if (nxt != shown_next) {
		bubble_at(px + 40, y + 3 * lh + 12 + (fh - bh) / 2, nxt);
		shown_next = nxt;
	}
	if (n != shown_left) {			/* (the shots till it drops: boxes) */
		int by = y + 6 * lh + 6;

		nug_fill(win, px, by, ww, by + 10, NUG_WHITE);
		for (i = 0; i < per_drop; i++) {
			int bx = px + i * 10;

			nug_frame(win, bx, by, bx + 8, by + (tall ? 6 : 8));
			if (i < n)
				nug_fill(win, bx + 2, by + 2, bx + 6, by + (tall ? 4 : 6), NUG_BLACK);
		}
		shown_left = n;
	}
	m = over ? 1 : cleared ? 2 : paused ? 3 : 0;
	if (m != shown_msg) {
		y += 8 * lh;
		nug_fill(win, px, y, ww, y + 3 * lh, NUG_WHITE);
		if (m == 1) {
			text(px, y, "Game over.");
			text(px, y + lh, "Click, or N:");
			text(px, y + 2 * lh, "a new game.");
		} else if (m == 2) {
			text(px, y, "Cleared!");
			text(px, y + lh, "Click for");
			num(strcpy(s, "level ") + 6, level + 1);
			text(px, y + 2 * lh, s);
		} else if (m == 3) {
			text(px, y, "Paused.");
			text(px, y + lh, "P: play on.");
		}
		shown_msg = m;
	}
}

static void draw_panel(void)
{
	int y = fy, lh = panel_lh();

	nug_fill(win, px, fy, ww, fy + fht, NUG_WHITE);
	text(px, y, "Score");
	text(px, y + 3 * lh + 12, "Next");
	text(px, y + 5 * lh + 6, "Ceiling");
	shown_score = shown_next = shown_left = shown_msg = -1;
	shown_level = -1;
	panel_update();
}

/* the dotted line: below it, the game's over */
static int line_y(void) { return fy + (int)((DEADN * bh / bw) >> 8); }

/*
 * The field kept in memory as it is on the screen (but the guide and the
 * shot): a change is made there, and the rows it touched copied to the
 * window at once. The shot in flight: its rows, from the field, with it
 * put in, copied each step -- a strip of the screen, no flicker.
 */
#define FBW	16			/* (words a row, at most: 256 pixels) */
#define FBH	260
#define TBH	48			/* (the shot's strip: rows at most) */
static unsigned short fbuf[FBW * FBH], tbuf[FBW * TBH];

/* a bubble into buf (rows high), at the field's x and buf's y; erase: its
 * mask cleared, nothing set */
static void buf_bubble(unsigned short *buf, int rows, int x, int y, int k, int erase)
{
	int fwords = fw / 16, sh = x & 15, w0 = x >> 4, r;

	for (r = 0; r < bh; r++) {
		unsigned long m = (unsigned long)bmask[r * 2] << 16 | bmask[r * 2 + 1];
		unsigned long p = erase ? 0 : (unsigned long)bpic[k][r * 2] << 16 | bpic[k][r * 2 + 1];
		unsigned short mw[3], pw[3], *row;
		int i;

		if (y + r < 0 || y + r >= rows)
			continue;
		row = buf + (y + r) * fwords;
		mw[0] = (m >> sh) >> 16, mw[1] = m >> sh, mw[2] = sh ? m << (16 - sh) : 0;
		pw[0] = (p >> sh) >> 16, pw[1] = p >> sh, pw[2] = sh ? p << (16 - sh) : 0;
		for (i = 0; i < 3 && w0 + i < fwords; i++)
			row[w0 + i] = (row[w0 + i] & ~mw[i]) | pw[i];
	}
}

static int cx_of(int r, int c) { return scr_x(cell_x(r, c)) - fx; }
static int cy_of(int r) { return scr_y(cell_y(r)) - fy; }
static int lx_of(void) { return scr_x(LXN) - fx; }
static int ly_of(void) { return scr_y(LYN) - fy; }

/* the field's rows y0 to y1 (its own), to the window */
static void blit_rows(int y0, int y1)
{
	if (y0 < 0)
		y0 = 0;
	if (y1 > fht)
		y1 = fht;
	if (y0 < y1)
		nug_bits(win, fx, fy + y0, fw, y1 - y0, fbuf + y0 * (fw / 16), NUG_COPY);
}

/* the field made again, whole: the line, the bubbles, the launcher's */
static void field_render(void)
{
	int fwords = fw / 16, r, c, ly = line_y() - fy;

	memset(fbuf, 0, fwords * fht * 2);
	for (c = 0; c < fwords; c++)
		fbuf[ly * fwords + c] = 0xaaaa;
	for (r = 0; r <= NROW; r++)
		for (c = 0; c < ncols(r); c++)
			if (g[r][c])
				buf_bubble(fbuf, fht, cx_of(r, c), cy_of(r), g[r][c] - 1, 0);
	if (!over && !cleared && !flying)
		buf_bubble(fbuf, fht, lx_of(), ly_of(), cur, 0);
}

static void draw_field(void)
{
	ngd = 0;
	field_render();
	blit_rows(0, fht);
	if (over)
		nug_fill(win, fx, fy, fx + fw, line_y(), NUG_DIM);
	guide_on();
}

static void draw_all(void)
{
	nug_fill(win, 0, 0, ww, wh, NUG_WHITE);
	nug_frame(win, fx - 2, fy - 2, fx + fw + 2, fy + fht + 2);
	nug_fill(win, fx - 1, fy - 1, fx + fw + 1, fy, NUG_BLACK);	/* (the ceiling) */
	draw_field();
	draw_panel();
}

/* a moment shown (drawn on the screen itself: at once; else sent first) */
static void pause_ms(int ms)
{
	if (!nug_direct(win))
		nug_show();
	usleep(ms * 1000L);
}

/* ---- playing ---- */

static void new_level(void)
{
	int r, rows;

	memset(g, 0, sizeof(g));
	shift = 0;
	kinds = 4 + (level - 1) / 2;
	if (kinds > NKIND)
		kinds = NKIND;
	rows = 3 + level;
	if (rows > 8)
		rows = 8;
	for (r = rows - 1; r >= 0; r--)
		fill_row(r);
	per_drop = 8 - (level - 1) / 2;
	if (per_drop < 4)
		per_drop = 4;
	shots = 0;
	cleared = over = 0;
	cur = pick();
	nxt = pick();
}

static void new_game(void)
{
	score = 0;
	level = 1;
	paused = flying = 0;
	new_level();
}

/* the ceiling: a new row pushed in at the top */
static void push_row(void)
{
	int c;

	memmove(g[1], g[0], NROW * NCOL);
	memset(g[0], 0, NCOL);
	shift ^= 1;
	fill_row(0);
	for (c = 0; c < NCOL; c++)
		if (g[NROW][c])
			over = 1;
}

static int dirty0, dirty1;		/* (the field's rows changed, not yet shown) */

static void dirty(int y0, int y1)
{
	if (y0 < dirty0)
		dirty0 = y0;
	if (y1 > dirty1)
		dirty1 = y1;
}

static void dirty_show(void)
{
	blit_rows(dirty0, dirty1);
	dirty0 = fht;
	dirty1 = 0;
}

/* a cell gone: from the grid and the field's picture */
static void cell_off(int r, int c)
{
	g[r][c] = 0;
	buf_bubble(fbuf, fht, cx_of(r, c), cy_of(r), 0, 1);
	dirty(cy_of(r), cy_of(r) + bh);
}

/* where the shot stopped: the nearest empty cell; then what pops, and
 * what falls */
static void land(void)
{
	int r0 = (int)((sy - D / 2 + RS / 2) / RS), r, c, br = -1, bc = 0, n, i, j, pushed = 0;
	long best = 0x7fffffffL;

	for (r = r0 - 1; r <= r0 + 1; r++) {
		if (r < 0 || r > NROW)
			continue;
		for (c = 0; c < ncols(r); c++) {
			long dx = (sx - cell_x(r, c)) >> 4, dy = (sy - cell_y(r)) >> 4, d = dx * dx + dy * dy;

			if (!g[r][c] && d < best)
				best = d, br = r, bc = c;
		}
	}
	dirty0 = fht;
	dirty1 = 0;
	if (drawn_x >= 0)			/* (the shot, as last drawn: its rows) */
		dirty(drawn_y, drawn_y + bh);
	drawn_x = -1;
	flying = 0;
	if (br < 0) {				/* (nowhere: shouldn't be) */
		draw_field();
		return;
	}
	g[br][bc] = cur + 1;
	buf_bubble(fbuf, fht, cx_of(br, bc), cy_of(br), cur, 0);
	dirty(cy_of(br), cy_of(br) + bh);
	dirty_show();
	memset(mark, 0, sizeof(mark));
	n = flood(br, bc, cur + 1);
	if (n >= 3) {
		long falls = 0;

		for (i = 0; i <= NROW; i++)	/* pop: a flash, then gone */
			for (j = 0; j < NCOL; j++)
				if (mark[i][j])
					nug_bits(win, scr_x(cell_x(i, j)), scr_y(cell_y(i)), bw, bh,
						 bmask, NUG_XOR);
		/* (one blip for the lot: higher, the more that pop) */
		pluck(n > 10 ? 1500 : 700 + (n - 3) * 100, 0, 70, 160);
		pause_ms(70);
		for (i = 0; i <= NROW; i++)
			for (j = 0; j < NCOL; j++)
				if (mark[i][j])
					cell_off(i, j);
		score += 10 * n;
		/* what hangs from the ceiling stays; the rest falls */
		memset(mark, 0, sizeof(mark));
		for (j = 0; j < NCOL; j++)
			if (g[0][j] && !mark[0][j])
				flood(0, j, 0);
		for (i = 0; i <= NROW; i++)
			for (j = 0; j < NCOL; j++)
				if (g[i][j] && !mark[i][j]) {
					cell_off(i, j);
					falls++;
				}
		if (falls) {
			score += 10L << (falls > 10 ? 10 : falls);
			pluck(1000, 400, falls > 6 ? 240 : 120 + falls * 20, 140);	/* (down they go) */
		}
		dirty_show();
	}
	if (!count()) {				/* the level cleared */
		cleared = 1;
		score += 500L * level;
	} else {
		for (c = 0; c < NCOL; c++)
			if (g[NROW][c])
				over = 1;
		if (!over && ++shots >= per_drop) {
			shots = 0;
			push_row();
			pushed = 1;
		}
	}
	if (n < 3 && !over)			/* (stuck, nothing popped: a soft tick) */
		pluck(330, 0, 25, 110);
	if (cleared)
		nug_play("T180 V6 C5/16 E5/16 G5/16 C6/4");
	else if (over)
		nug_play("T150 V5 E5/8 C5/8 A4/8 E4/4");
	else if (pushed)			/* (the ceiling down: a low thump) */
		pluck(220, 160, 90, 150);
	if (!over && !cleared) {
		cur = nxt;
		nxt = pick();
	}
	if (over || cleared || pushed)
		draw_field();
	else {					/* (the next, loaded) */
		buf_bubble(fbuf, fht, lx_of(), ly_of(), cur, 0);
		blit_rows(ly_of(), ly_of() + bh);
		guide_on();
	}
	panel_update();
}

static void fire(void)
{
	if (flying || paused)
		return;
	if (over) {
		new_game();
		draw_all();
		return;
	}
	if (cleared) {
		level++;
		new_level();
		draw_all();
		return;
	}
	guide_off();
	nug_sound_stop();
	pluck(500, 900, 60, 130);		/* (away it goes) */
	sx = LXN;
	sy = LYN;
	svx = (long)cs(aim) * SPEED / 1024;
	svy = -(long)sn(aim) * SPEED / 1024;
	flying = 1;
	last_t = now_ms();
	/* (the launcher's off the field's picture: the shot's first strip
	 * takes it off the screen) */
	buf_bubble(fbuf, fht, lx_of(), ly_of(), 0, 1);
	drawn_x = lx_of();
	drawn_y = ly_of();
}

/* the shot moved on ms; 1 if it stopped */
static int fly(long ms)
{
	long right = ((long)fw << 8) - D / 2;

	while (ms > 0) {
		long d = ms < STEP ? ms : STEP;

		sx += svx * d;
		sy += svy * d;
		ms -= d;
		if (sx < D / 2)
			sx = D - sx, svx = -svx;
		if (sx > right)
			sx = 2 * right - sx, svx = -svx;
		if (hits(sx, sy))
			return 1;
	}
	return 0;
}

/* the shot where it is now: its strip of the field, with it, at once */
static void draw_shot(void)
{
	int x = scr_x(sx) - fx, y = scr_y(sy) - fy, y0 = y, y1 = y + bh, fwords = fw / 16;

	if (!nug_direct(win))		/* (through the desktop: only where it lands) */
		return;
	if (drawn_x >= 0) {
		if (drawn_y < y0)
			y0 = drawn_y;
		if (drawn_y + bh > y1)
			y1 = drawn_y + bh;
	}
	if (y1 - y0 > TBH) {		/* (too far apart: the old one's rows first) */
		blit_rows(drawn_y, drawn_y + bh);
		y0 = y, y1 = y + bh;
	}
	if (y0 < 0)
		y0 = 0;
	if (y1 > fht)
		y1 = fht;
	memcpy(tbuf, fbuf + y0 * fwords, (y1 - y0) * fwords * 2);
	buf_bubble(tbuf, y1 - y0, x, y - y0, cur, 0);
	nug_bits(win, fx, fy + y0, fw, y1 - y0, tbuf, NUG_COPY);
	drawn_x = x, drawn_y = y;
}

static void set_aim(int a)
{
	if (a < 8)
		a = 8;
	if (a > 172)
		a = 172;
	if (a == aim)
		return;
	guide_off();
	aim = a;
	guide_on();
}

/* aimed at x, y in the window: the angle nearest its direction */
static void aim_at(int x, int y)
{
	long dx = x - (fx + (LXN >> 8)), dy = (long)(fy + ((LYN * bh / bw) >> 8) - y) * bw / bh;
	long best = 0x7fffffffL, e;
	int a, ba = aim;

	if (dy < 4)
		dy = 4;
	if (dx > 4000)
		dx = 4000;
	if (dx < -4000)
		dx = -4000;
	if (dy > 4000)
		dy = 4000;
	/* (|dx sin - dy cos|: least along it -- each 8th angle, then the 15
	 * round the best: one least, the line's, in 8 to 172. Each of the 165
	 * looked at, two library multiplies each, was some 4 ms on the Plus:
	 * too much for each blank's move. 16 bits by 16, muls) */
	for (a = 8; a <= 172; a += 8) {
		e = (long)(short)dx * (short)sn(a) - (long)(short)dy * (short)cs(a);
		if (e < 0)
			e = -e;
		if (e < best)
			best = e, ba = a;
	}
	{
		int lo = ba - 7 < 8 ? 8 : ba - 7, hi = ba + 7 > 172 ? 172 : ba + 7;

		for (a = lo; a <= hi; a++) {
			e = (long)(short)dx * (short)sn(a) - (long)(short)dy * (short)cs(a);
			if (e < 0)
				e = -e;
			if (e < best)
				best = e, ba = a;
		}
	}
	set_aim(ba);
}

/* ---- the menus ---- */

enum { M_NEW = 1, M_PAUSE, M_GUIDE };

static void menus_make(void)
{
	int m;

	nug_item(NUG_FILE, "New Game", M_NEW, 'N');
	nug_item(NUG_FILE, "-", 0, 0);
	m = nug_menu("Game");
	nug_item(m, "Pause", M_PAUSE, 'P');
	nug_item(m, "Aim Guide", M_GUIDE, 'G');
	/* (the Help menu: a quick guide, in a window the SDK keeps) */
	nug_help("Bubbles",
		 "Bubbles\n"
		 "Clear the bubbles hanging from the ceiling. Shoot one up: it\n"
		 "bounces off the sides and sticks where it touches. Three or\n"
		 "more of a kind joined together pop, and any left hanging by\n"
		 "nothing fall, for a bonus.\n"
		 "\n"
		 "Every few shots a new row pushes in from the top (the boxes\n"
		 "under Ceiling count down). A bubble below the dotted line\n"
		 "ends the game. Clear them all for the next level.\n"
		 "\n"
		 "Aim with the mouse, or the left and right arrows.\n"
		 "Click, Space or the up arrow shoots.\n"
		 "G turns the aim guide on or off. P pauses. N starts again.");
}

static void menus_now(void)
{
	nug_item_check(M_PAUSE, paused);
	nug_item_enable(M_PAUSE, !over && !cleared);
	nug_item_check(M_GUIDE, guide);
}

static void toggle_pause(void)
{
	if (over || cleared)
		return;
	paused = !paused;
	if (!paused)
		last_t = now_ms();
	panel_update();
}

static void toggle_guide(void)
{
	guide_off();
	guide = !guide;
	guide_on();
}

static void command(int id)
{
	if (id == M_NEW) {
		new_game();
		draw_all();
	} else if (id == M_PAUSE)
		toggle_pause();
	else if (id == M_GUIDE)
		toggle_guide();
}

/* ---- the app ---- */

int main(void)
{
	struct nug_event e;
	int i, r;
	long sim16 = 0;

	if (nug_init() < 0)
		return 1;
	/* (the application menu's About) */
	nug_about("Bubbles\n"
		  "A bubble shooter: pop three of a kind,\n"
		  "and clear the ceiling. Part of Nugget Linux.");
	fh = nug_font_h(NUG_SYSTEM);
	tall = nug_screen_h < nug_screen_w / 2 + 40;	/* (the Lisa's tall pixels) */
	bw = tall ? 28 : 20;
	bh = tall ? 19 : 20;
	D = (long)bw << 8;
	RS = D * 222 / 256;			/* (a row down: sqrt(3)/2 of one across) */
	DEADN = D / 2 + (NROW - 1) * RS + D / 2;
	fx = 10;
	fy = 10;
	fw = NCOL * bw;
	LXN = (long)fw << 7;
	LYN = DEADN + D;
	fht = (int)(((LYN + D * 3 / 4) * bh / bw) >> 8);
	px = fx + fw + 16;
	ww = px + (tall ? 110 : 96);
	wh = fy + fht + 10;
	make_pics();
	clock_open();
	srand(time(NULL) ^ getpid());
	new_game();
	menus_make();
	if ((win = nug_window(ww, wh, NUG_REDRAWS | NUG_DIRECT | NUG_MOVES, "Bubbles")) < 0)
		return 1;
	for (;;) {
		/* (aiming, on the screen itself: the pointer, the kernel's, looked
		 * at each blank -- the aim moved with it, not at the desktop's
		 * word of each move, some 15 a second; those words passed over
		 * meanwhile, a moment late, the aim jumped back) */
		static int apx = -1, apy, still;
		int px, py, watch = !flying && !paused && !over && !cleared && still < 30 &&
				    nug_pointer(win, &px, &py);

		menus_now();
		r = nug_event(&e, (flying && !paused) || watch ? 0 : -1);
		if (r < 0)
			break;
		if (r == 0 && watch) {
			if (px != apx || py != apy) {
				apx = px, apy = py;
				aim_at(px, py);
				still = 0;
			} else
				still++;	/* (half a second still: the desktop's next
						 * move wakes it, not a look each blank) */
			nug_blank();
			continue;
		}
		if (r > 0 && (e.type == NUG_MOVE || e.type == NUG_DRAG || e.type == NUG_DOWN))
			still = 0;
		if (r > 0)
			switch (e.type) {
			case NUG_MOVE:
			case NUG_DRAG:
				if (!flying && !paused && !over && !cleared && !watch)
					aim_at(e.x, e.y);
				break;
			case NUG_DOWN:
				if (!flying && !paused && !over && !cleared)
					aim_at(e.x, e.y);
				fire();
				break;
			case NUG_KEY:
				for (i = 0; i < e.n; i++) {
					char k = e.key[i];

					if (k == 033 && i + 2 < e.n && e.key[i + 1] == '[') {
						k = e.key[i + 2];
						i += 2;
						if (k == 'D' && !flying && !paused)
							set_aim(aim + 3);
						else if (k == 'C' && !flying && !paused)
							set_aim(aim - 3);
						else if (k == 'A')
							fire();
						continue;
					}
					if (k == ' ')
						fire();
					else if (k == 'p' || k == 'P')
						toggle_pause();
					else if (k == 'g' || k == 'G')
						toggle_guide();
					else if (k == 'n' || k == 'N')
						command(M_NEW);
				}
				break;
			case NUG_MENU:
				command(e.x);
				break;
			case NUG_EXPOSE:
				nug_clip(win, e.x, e.y, e.x1, e.y1);
				draw_all();
				nug_clip_off();
				if (flying)
					drawn_x = -1;
				break;
			case NUG_CLOSED:
				return 0;
			}
		/*
		 * The shot: moved on the time gone by, drawn once a blank (the
		 * Plus: the blank waited for by looking; more would only be
		 * steps no one sees). No yield: it could cost a turn a whole
		 * slice, 100 ms here (the desktop's slice is shorter: it takes
		 * the processor when it wakes).
		 */
		if (flying && !paused) {
			long t;

			if (vblp) {
				static unsigned long seen;
				unsigned long v;

				while ((v = *vblp) == seen)
					;
				seen = v;
			}
			t = now_ms();

			if (!sim16 || t - last_t > 200)	/* (a shot's start, or a stall) */
				last_t = t;
			sim16 = 1;
			if (fly(t - last_t))
				land();
			else
				draw_shot();
			last_t = t;
			if (!flying)
				sim16 = 0;
		}
	}
	return 0;
}
