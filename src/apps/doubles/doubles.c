/*
 * Doubles: the sliding-tile game (desktop/nxdoubles.c's, once the desktop's
 * own), as an app of its own (nugapp.h): in the apps disk's Games folder,
 * the Plus's and the Lisa's, costing no RAM until it's opened.
 *
 * Slide the tiles with the arrow keys, or a drag across the board: two
 * that meet with the same number become one, doubled. N or New Game starts
 * again; Command-Q and -W close.
 *
 * The board's made in a picture of its own (its numbers too, in digits of
 * its own) and copied to the window whole, so nothing blinks: tiles slide
 * to their places, a join pops, a new tile grows in -- a frame each of the
 * screen's blanks (the Plus; on the Lisa, the clock's), on the screen
 * itself when the desktop lets it (NUG_DIRECT), else through the desktop,
 * a frame each time it's drawn. A key while they move: they're there at
 * once, and the key goes on.
 */
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include "nugapp.h"

#define N	4
#define CELL	52
#define GAP	4
#define TOP	28
#define W	(N * CELL + (N + 1) * GAP)
#define BTNW	72
#define BTNX	(W - BTNW - GAP)

static int win, board[N][N], over, held, down, dx0, dy0;
static int joined, reached;	/* (a move's biggest join; 1024 made this game) */
static long score, best;
static int fh;

/* ---- a move, and where each tile goes in it ---- */

static struct { signed char fi, fj, ti, tj; int v; } mv[N * N];
static int nmv, popped[N][N], new_i = -1, new_j;

static void add_tile(void)
{
	int free_[N * N], n = 0, i, j;

	new_i = -1;
	for (i = 0; i < N; i++)
		for (j = 0; j < N; j++)
			if (!board[i][j])
				free_[n++] = i * N + j;
	if (!n)
		return;
	i = free_[rand() % n];
	board[i / N][i % N] = (rand() % 10) ? 1 : 2;
	new_i = i / N, new_j = i % N;
}

/* a line's tiles slid to its start, two the same joined: to[] where each
 * goes (-1: none there), pop[] the places joined into */
static int slide(int *line[N], int to[N], int pop[N])
{
	int v[N], at[N], out[N] = { 0 }, n = 0, k = 0, i, changed = 0;

	for (i = 0; i < N; i++) {
		to[i] = -1, pop[i] = 0;
		if (*line[i])
			v[n] = *line[i], at[n++] = i;
	}
	for (i = 0; i < n; i++, k++) {
		to[at[i]] = k;
		if (i + 1 < n && v[i] == v[i + 1]) {
			out[k] = v[i] * 2;
			score += v[i] * 2;
			if (v[i] * 2 > joined)
				joined = v[i] * 2;
			to[at[i + 1]] = k;
			pop[k] = 1;
			i++;
		} else
			out[k] = v[i];
	}
	for (i = 0; i < N; i++) {
		if (*line[i] != out[i])
			changed = 1;
		*line[i] = out[i];
	}
	return changed;
}

/* line i's place j, going dir, on the board */
static void at(int dir, int i, int j, int *r, int *c)
{
	switch (dir) {
	case 0: *r = i, *c = j; break;
	case 1: *r = i, *c = N - 1 - j; break;
	case 2: *r = j, *c = i; break;
	default: *r = N - 1 - j, *c = i; break;
	}
}

/* dir: 0 left, 1 right, 2 up, 3 down; mv[] and popped[] say how */
static int move(int dir)
{
	int i, j, changed = 0;

	nmv = 0;
	memset(popped, 0, sizeof(popped));
	for (i = 0; i < N; i++) {
		int *line[N], to[N], pop[N], r, c;

		for (j = 0; j < N; j++) {
			at(dir, i, j, &r, &c);
			line[j] = &board[r][c];
		}
		for (j = 0; j < N; j++)
			if (*line[j]) {
				at(dir, i, j, &r, &c);
				mv[nmv].fi = r, mv[nmv].fj = c, mv[nmv].v = *line[j];
				nmv++;
			}
		changed |= slide(line, to, pop);
		for (j = 0, r = nmv; j < N; j++)	/* (back over this line's) */
			if (to[j] >= 0)
				r--;
		for (j = 0; j < N; j++)
			if (to[j] >= 0) {
				int tr, tc;

				at(dir, i, to[j], &tr, &tc);
				mv[r].ti = tr, mv[r].tj = tc;
				r++;
			}
		for (j = 0; j < N; j++)
			if (pop[j]) {
				at(dir, i, j, &r, &c);
				popped[r][c] = 1;
			}
	}
	return changed;
}

static int can_move(void)
{
	int i, j;

	for (i = 0; i < N; i++)
		for (j = 0; j < N; j++) {
			if (!board[i][j])
				return 1;
			if (j + 1 < N && board[i][j] == board[i][j + 1])
				return 1;
			if (i + 1 < N && board[i][j] == board[i + 1][j])
				return 1;
		}
	return 0;
}

static void new_game(void)
{
	memset(board, 0, sizeof(board));
	score = 0;
	over = 0;
	reached = 0;
	add_tile();
	add_tile();
}

/* (a number, as text, at the end of s) */
static char *put_num(char *s, long v)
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

static void text(int x, int y, const char *s, int color)
{
	nug_text(win, x, y, NUG_SYSTEM, color, s, strlen(s));
}

static void draw_button(void)
{
	nug_fill(win, BTNX + 1, 5, BTNX + BTNW - 1, TOP - 5, NUG_INVERT);
}

/*
 * The line at the top: what's shown, put out in white (its glyphs'
 * pixels only) and the new one in black -- both through the desktop, in
 * turn, so it never shows blank (a white fill went at once, the text a
 * moment later: it blinked).
 */
static char shown[48];

static void draw_top(int all)
{
	char s[48];

	if (over)
		put_num(strcpy(s, "No moves left: ") + 15, score);
	else
		put_num(strcpy(put_num(strcpy(s, "Score ") + 6, score), "   Best ") + 8, best);
	if (all) {
		nug_fill(win, 0, 0, W, TOP, NUG_WHITE);
		nug_frame(win, BTNX, 4, BTNX + BTNW, TOP - 4);
		text(BTNX + (BTNW - nug_text_w(NUG_SYSTEM, "New Game", 8)) / 2, (TOP - fh) / 2,
		     "New Game", NUG_TEXT_BLACK);
		if (held)
			draw_button();
	} else if (!strcmp(s, shown))
		return;
	else
		text(GAP + 2, (TOP - fh) / 2, shown, NUG_TEXT_WHITE);
	text(GAP + 2, (TOP - fh) / 2, s, NUG_TEXT_BLACK);
	strcpy(shown, s);
}

/*
 * ---- the board's picture ----
 *
 * Its rows the board's (the window's TOP on), its x 0 the window's O: on
 * the screen's words (the window's x on the screen plus O, a multiple of
 * 16), so a copy of it goes a row at a time, a word at a time, nothing
 * shifted. O is 0 to -15: the board starts at the window's left edge. Beside it the
 * board empty (bgp), to put back where a tile was.
 */
#define BWW	16
static unsigned short pic[BWW * W], *bgp;	/* (bgp: allocated -- see tcache) */
static int O = 1;			/* (1: not yet) */

/* where pic_fill and the rest draw: the picture, or a tile's own (cv,
 * cvw words a row, cvh rows; its pixel 0, 0 the window's cvo, cvt) */
static unsigned short *cv = pic;
static int cvw = BWW, cvo, cvt = TOP, cvh = W;

static void to_pic(void)
{
	cv = pic, cvw = BWW, cvo = O, cvt = TOP, cvh = W;
}

/* x0, y0 to x1, y1 (the window's; past): 0 white, 1 black, 2 gray */
static void pic_fill(int x0, int y0, int x1, int y1, int how)
{
	int w, w0, w1, y;

	if (x0 < cvo)
		x0 = cvo;
	if (x1 > cvo + cvw * 16)
		x1 = cvo + cvw * 16;
	if (y0 < cvt)
		y0 = cvt;
	if (y1 > cvt + cvh)
		y1 = cvt + cvh;
	if (x0 >= x1 || y0 >= y1)
		return;
	x0 -= cvo, x1 -= cvo;
	w0 = x0 >> 4, w1 = (x1 - 1) >> 4;
	for (w = w0; w <= w1; w++) {
		unsigned short m = 0xffff, *d = cv + (y0 - cvt) * cvw + w;

		if (w == w0)
			m &= 0xffffu >> (x0 & 15);
		if (w == w1)
			m &= ~(0xffffu >> (((x1 - 1) & 15) + 1));
		for (y = y0; y < y1; y++, d += cvw)
			if (how == 0)
				*d &= ~m;
			else if (how == 1)
				*d |= m;
			else		/* (black where the window's x + y is odd) */
				*d = (*d & ~m) | (((cvo + y) & 1 ? 0xaaaa : 0x5555) & m);
	}
}

static void pic_frame(int x0, int y0, int x1, int y1)
{
	pic_fill(x0, y0, x1, y0 + 1, 1);
	pic_fill(x0, y1 - 1, x1, y1, 1);
	pic_fill(x0, y0, x0 + 1, y1, 1);
	pic_fill(x1 - 1, y0, x1, y1, 1);
}

/* the tiles' digits, 8 by 12, bold */
static const unsigned char dig[10][12] = {
	{ 0x7e, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0x7e },
	{ 0x18, 0x38, 0x78, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x7e },
	{ 0x7e, 0xc3, 0x03, 0x03, 0x06, 0x0c, 0x18, 0x30, 0x60, 0xc0, 0xc0, 0xff },
	{ 0x7e, 0xc3, 0x03, 0x03, 0x03, 0x3e, 0x03, 0x03, 0x03, 0x03, 0xc3, 0x7e },
	{ 0x06, 0x0e, 0x1e, 0x36, 0x66, 0xc6, 0xc6, 0xff, 0x06, 0x06, 0x06, 0x06 },
	{ 0xff, 0xc0, 0xc0, 0xc0, 0xfe, 0x03, 0x03, 0x03, 0x03, 0x03, 0xc3, 0x7e },
	{ 0x3e, 0x60, 0xc0, 0xc0, 0xfe, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0x7e },
	{ 0xff, 0x03, 0x03, 0x06, 0x06, 0x0c, 0x0c, 0x18, 0x18, 0x18, 0x18, 0x18 },
	{ 0x7e, 0xc3, 0xc3, 0xc3, 0xc3, 0x7e, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0x7e },
	{ 0x7e, 0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0x7f, 0x03, 0x03, 0x03, 0x06, 0x7c },
};
#define DH	12

/* s's width in them, and the space between two */
static int num_w(const char *s, int *sp)
{
	int n = strlen(s);

	*sp = n <= 4 ? 2 : n == 5 ? 1 : 0;
	return n * 8 + (n - 1) * *sp;
}

/* s at x, y (its top left): black, or white */
static void pic_num(int x, int y, const char *s, int sp, int white)
{
	int r;

	for (; *s; s++, x += 8 + sp) {
		int px = x - cvo, sh = px & 15;
		unsigned short *d = cv + (y - cvt) * cvw + (px >> 4);

		for (r = 0; r < DH; r++, d += cvw) {
			unsigned long v = (unsigned long)dig[*s - '0'][r] << (24 - sh);

			if (white)
				d[0] &= ~(unsigned short)(v >> 16), d[1] &= ~(unsigned short)v;
			else
				d[0] |= v >> 16, d[1] |= (unsigned short)v;
		}
	}
}

/* tile v in x0, y0 to x1, y1 (smaller as it grows in, bigger as it
 * pops); 0, an empty place */
static void pic_tile(int x0, int y0, int x1, int y1, int v)
{
	char s[12];
	int sp, tw, tx, ty, show;

	pic_fill(x0, y0, x1, y1, v >= 128 ? 1 : v >= 16 ? 2 : 0);
	if (v < 128)
		pic_frame(x0, y0, x1, y1);
	if (!v)
		return;
	if (x1 - x0 > 4 && v < 128)
		pic_frame(x0 + 1, y0 + 1, x1 - 1, y1 - 1);
	put_num(s, v);
	tw = num_w(s, &sp);
	show = x1 - x0 >= tw + (v >= 16 && v < 128 ? 14 : 6) && y1 - y0 >= DH + 10;
	if (!show)
		return;
	tx = (x0 + x1 - tw) / 2, ty = (y0 + y1 - DH) / 2;
	if (v >= 16 && v < 128)		/* (gray: the number in a white box) */
		pic_fill(tx - 4, ty - 3, tx + tw + 4, ty + DH + 3, 0);
	pic_num(tx, ty, s, sp, v >= 128);
}

static int cell_x(int j) { return GAP + j * (CELL + GAP); }
static int cell_y(int i) { return TOP + GAP + i * (CELL + GAP); }

/*
 * Each number's tile, drawn once and kept, as the picture's words would
 * hold it: the cells are 56 apart, so at one of two places in a word (8
 * apart) -- two of each, 5 words a row. Drawn in the picture a word at a
 * time, nothing shifted. A tile sliding across goes 8 pixels at a time --
 * at 30 or so a frame, not to be seen.
 */
#define TW	5
static unsigned short *tcache[18][2], tnm[2][TW];	/* (tnm: where it isn't) */
static unsigned char tc_ok[18][2];	/* (tcache: each allocated as it's first wanted
					 * -- in the program's data, the cache took its
					 * block past 32 KB, to 64, seldom free after
					 * another game had run) */
static int tph;				/* (column 0's place in its word) */

/* (rowblit.S) */
void db_rows(unsigned short *d, long dstride, const unsigned short *s, long sstride, long words, long rows);
void db_tile(unsigned short *d, long dstride, const unsigned short *s, const unsigned short *nm, long rows);

static const unsigned short *tile_img(int v, int var)
{
	int k = 0;

	while (v >> (k + 1))
		k++;
	if (k > 17)
		k = 17;
	if (!tc_ok[k][var]) {
		if (!tcache[k][var] && !(tcache[k][var] = malloc(CELL * TW * 2)))
			return NULL;		/* (no room: drawn each time, as it is) */
		memset(tcache[k][var], 0, CELL * TW * 2);
		cv = tcache[k][var], cvw = TW, cvt = cell_y(0), cvh = CELL;
		cvo = cell_x(0) - ((tph + 8 * var) & 15);
		pic_tile(cell_x(0), cell_y(0), cell_x(0) + CELL, cell_y(0) + CELL, v);
		to_pic();
		tc_ok[k][var] = 1;
	}
	return tcache[k][var];
}

/* tile v with its corner at the window's x (a cell's place in a byte), y */
static void blit_tile(int x, int y, int v)
{
	int px = x - O, var = ((px ^ tph) >> 3) & 1, r = 0, n = CELL;
	const unsigned short *s = tile_img(v, var);

	if (!s) {
		pic_tile(x, y, x + CELL, y + CELL, v);
		return;
	}
	if (y < TOP)
		r = TOP - y;
	if (y + n > TOP + W)
		n = TOP + W - y;
	if (r < n)
		db_tile(pic + (y - TOP + r) * BWW + (px >> 4), BWW * 2, s + r * TW, tnm[var], n - r);
}

/* the board empty put back in the window's x0, y0 to x1, y1 */
static void bg_copy(int x0, int y0, int x1, int y1)
{
	int w0, w1, y;
	unsigned short m0, m1;

	if (y0 < TOP)
		y0 = TOP;
	if (y1 > TOP + W)
		y1 = TOP + W;
	x0 -= O, x1 -= O;
	if (x0 < 0)
		x0 = 0;
	if (x1 > BWW * 16)
		x1 = BWW * 16;
	if (x0 >= x1)
		return;
	w0 = x0 >> 4, w1 = (x1 - 1) >> 4;
	m0 = 0xffffu >> (x0 & 15), m1 = ~(0xffffu >> (((x1 - 1) & 15) + 1));
	if (w0 == w1)
		m0 &= m1;
	if (w1 - w0 > 1)
		db_rows(pic + (y0 - TOP) * BWW + w0 + 1, BWW * 2, bgp + (y0 - TOP) * BWW + w0 + 1, BWW * 2,
			w1 - w0 - 1, y1 - y0);
	for (y = y0; y < y1; y++) {
		unsigned short *d = pic + (y - TOP) * BWW, *s = bgp + (y - TOP) * BWW;

		d[w0] = (d[w0] & ~m0) | (s[w0] & m0);
		if (w1 > w0)
			d[w1] = (d[w1] & ~m1) | (s[w1] & m1);
	}
}

static void pic_cell(int i, int j)
{
	int x = cell_x(j), y = cell_y(i);

	bg_copy(x, y, x + CELL, y + CELL);
	if (board[i][j])
		blit_tile(x, y, board[i][j]);
}

static void pic_all(void)
{
	int i, j;

	pic_fill(0, TOP, W, TOP + W, 2);	/* (gray between the squares) */
	for (i = 0; i < N; i++)
		for (j = 0; j < N; j++)
			pic_tile(cell_x(j), cell_y(i), cell_x(j) + CELL, cell_y(i) + CELL, 0);
	memcpy(bgp, pic, sizeof(pic));	/* (bgp: as big) */
	for (i = 0; i < N; i++)
		for (j = 0; j < N; j++)
			if (board[i][j])
				blit_tile(cell_x(j), cell_y(i), board[i][j]);
}

/* (before drawing in it: the window moved, a new O, the picture and the
 * tiles made again -- the same pixels in the window, so nothing's sent) */
static void pic_place(void)
{
	int o = O == 1 ? 0 : O, k, var;

	if (nug_direct(win))
		o = -(nug_screen_x(win) & 15);
	if (o != O) {
		O = o;
		to_pic();
		tph = (cell_x(0) - O) & 15;
		for (var = 0; var < 2; var++) {	/* (a tile's pixels: a to a + CELL) */
			int a = (tph + 8 * var) & 15;

			for (k = 0; k < TW; k++) {
				int lo = a - 16 * k, hi = a + CELL - 16 * k;

				if (lo < 0)
					lo = 0;
				if (hi > 16)
					hi = 16;
				tnm[var][k] = ~(lo >= hi ? 0 : (0xffffu >> lo) & ~(0xffffu >> hi));
			}
		}
		memset(tc_ok, 0, sizeof(tc_ok));
		pic_all();
	}
}

/* the window's x, y, w (16s) by h from the picture's words there (as
 * they are: its rows BWW words apart) */
static void send(int x, int y, int w, int h)
{
	nug_bits_stride(win, x, y, w, h, pic + (y - TOP) * BWW + ((x - O) >> 4), BWW, NUG_COPY);
}

/* the window's x0, y0 to x1, y1, copied there from the picture, in its
 * words (on the screen's: the middle a row at a time); a word past either
 * side of the window (O's, and the window's 228) on its own, cut to it */
static void push(int x0, int y0, int x1, int y1)
{
	int xs, xe;

	if (y0 < TOP)
		y0 = TOP;
	if (y1 > TOP + W)
		y1 = TOP + W;
	if (x0 < 0)
		x0 = 0;
	if (x1 > W)
		x1 = W;
	if (x0 >= x1 || y0 >= y1)
		return;
	xs = O + ((x0 - O) & ~15), xe = O + ((x1 - O + 15) & ~15);
	if (xs < 0) {
		send(xs, y0, 16, y1 - y0);
		xs += 16;
	}
	if (xe > W && xe - 16 >= xs) {
		send(xe - 16, y0, 16, y1 - y0);
		xe -= 16;
	}
	if (xe > xs)
		send(xs, y0, xe - xs, y1 - y0);
}

static void draw_board(void)
{
	pic_place();
	pic_all();
	push(0, TOP, W, TOP + W);
}

static void draw_all(void)
{
	draw_top(1);
	draw_board();
}

/* ---- the pace ---- */

/*
 * The time: the screen's blanks counted (60.15 a second; the kernel's
 * count, read where it's kept), not the clock, which moves only at the
 * tick (40 ms). On the Lisa, the clock.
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

/* events while they move: kept for after (a key, a click: they finish at
 * once); nug_sync's answer taken */
static struct nug_event kept[8];
static int nkept, in_flight, hurry;

static void take(struct nug_event *e)
{
	if (e->type == NUG_DONE && e->x == 2) {
		in_flight = 0;
		return;
	}
	if (e->type == NUG_DRAG || e->type == NUG_MOVE || e->type == NUG_NONE)
		return;
	if (e->type != NUG_EXPOSE)
		hurry = 1;
	if (nkept < 8)
		kept[nkept++] = *e;
}

/* the next event: one kept first */
static int next_event(struct nug_event *e, int ms)
{
	if (nkept) {
		*e = kept[0];
		memmove(kept, kept + 1, --nkept * sizeof(kept[0]));
		return 1;
	}
	return nug_event(e, ms);
}

/* a frame shown; then till the next: on the screen itself, its next
 * blank; through the desktop, once it's drawn */
static void next_frame(void)
{
	struct nug_event e;

	nug_show();
	if (!nug_direct(win)) {
		nug_sync();
		in_flight = 1;
		while (in_flight && nug_event(&e, 500) > 0)
			take(&e);
		in_flight = 0;
		return;
	}
	while (nug_event(&e, 0) > 0)
		take(&e);
	if (vblp) {
		unsigned long v = *vblp;

		while (*vblp == v)
			;
	} else if (nug_event(&e, 20) > 0)
		take(&e);
}

/* ---- the moves, shown ---- */

#define SLIDE_MS	100
#define POP_MS		120

/* the board as it was, its tiles slid from where they were (f of 256 of
 * the way) -- only the lines that move */
/* a frame's parts: made in the picture, then (at the screen's blank) sent
 * together -- sent as they were made, the copy fell behind the screen's
 * beam and a tile showed half moved */
static short rx0[N * N + N], ry0[N * N + N], rx1[N * N + N], ry1[N * N + N];
static int nr;

static void part(int x0, int y0, int x1, int y1)
{
	rx0[nr] = x0, ry0[nr] = y0, rx1[nr] = x1, ry1[nr] = y1;
	nr++;
}

static void send_parts(int first)
{
	int k;

	if (!first)
		next_frame();
	for (k = 0; k < nr; k++)
		push(rx0[k], ry0[k], rx1[k], ry1[k]);
	nr = 0;
}

/* the board as it was, its tiles slid from where they were (f of 256 of
 * the way) -- only the cells the moving ones cross */
static void show_slide(int dir)
{
	int moving[N], lo[N], hi[N], k, i, f, first;
	long t0 = now_ms(), t;

	memset(moving, 0, sizeof(moving));
	for (k = 0; k < nmv; k++)
		if (mv[k].fi != mv[k].ti || mv[k].fj != mv[k].tj) {
			int l = dir < 2 ? mv[k].fi : mv[k].fj, a = dir < 2 ? mv[k].fj : mv[k].fi;
			int b = dir < 2 ? mv[k].tj : mv[k].ti;

			if (a > b)
				i = a, a = b, b = i;
			if (!moving[l] || a < lo[l])
				lo[l] = a;
			if (!moving[l] || b > hi[l])
				hi[l] = b;
			moving[l] = 1;
		}
	for (first = 1;; first = 0) {
		t = now_ms() - t0;
		if (t > SLIDE_MS || hurry)
			t = SLIDE_MS;
		f = 256 - 256L * (SLIDE_MS - t) * (SLIDE_MS - t) / ((long)SLIDE_MS * SLIDE_MS);
		pic_place();
		for (i = 0; i < N; i++) {
			int x0, y0, x1, y1, pass;

			if (!moving[i])
				continue;
			if (dir < 2)
				x0 = cell_x(lo[i]), x1 = cell_x(hi[i]) + CELL, y0 = cell_y(i), y1 = y0 + CELL;
			else
				x0 = cell_x(i), x1 = x0 + CELL, y0 = cell_y(lo[i]), y1 = cell_y(hi[i]) + CELL;
			bg_copy(x0, y0, x1, y1);
			for (pass = 0; pass < 2; pass++)	/* (those still, then those moving) */
				for (k = 0; k < nmv; k++) {
					int still = mv[k].fi == mv[k].ti && mv[k].fj == mv[k].tj, dx, x, y;
					int at = dir < 2 ? mv[k].fj : mv[k].fi;

					if (still != !pass || (dir < 2 ? mv[k].fi : mv[k].fj) != i ||
					    (still && (at < lo[i] || at > hi[i])))
						continue;
					dx = (cell_x(mv[k].tj) - cell_x(mv[k].fj)) * f / 256;
					dx = dx >= 0 ? (dx + 4) & ~7 : -((-dx + 4) & ~7);	/* (8s) */
					x = cell_x(mv[k].fj) + dx;
					y = cell_y(mv[k].fi) + (cell_y(mv[k].ti) - cell_y(mv[k].fi)) * f / 256;
					blit_tile(x, y, mv[k].v);
				}
			part(x0, y0, x1, y1);
		}
		send_parts(first);
		if (t >= SLIDE_MS)
			break;
	}
}

/* then the joined pop (a little bigger, back), the new one grows in */
static void show_pop(void)
{
	long t0 = now_ms(), t;
	int i, j, first = 0;

	for (;;) {
		t = now_ms() - t0;
		if (t > POP_MS || hurry)
			t = POP_MS;
		pic_place();
		for (i = 0; i < N; i++)
			for (j = 0; j < N; j++) {
				int x = cell_x(j), y = cell_y(i), g;

				if (popped[i][j])	/* (out 3 pixels and back) */
					g = (int)(t < POP_MS / 2 ? 3 * t * 2 / POP_MS : 3 * (POP_MS - t) * 2 / POP_MS);
				else if (i == new_i && j == new_j)	/* (from a dot, slowing) */
					g = -(int)((CELL / 2) * (POP_MS - t) * (POP_MS - t) / ((long)POP_MS * POP_MS));
				else
					continue;
				bg_copy(x - 3, y - 3, x + CELL + 3, y + CELL + 3);
				if (!g)
					blit_tile(x, y, board[i][j]);
				else if (g > -CELL / 2)
					pic_tile(x - g, y - g, x + CELL + g, y + CELL + g, board[i][j]);
				part(x - 3, y - 3, x + CELL + 3, y + CELL + 3);
			}
		send_parts(first);
		if (t >= POP_MS)
			break;
	}
}

/* a pluck (it fades; queued, so nothing waits) */
static void pluck(int hz, int ms, int vol)
{
	struct nug_note n = { hz, 0, ms, vol, NUG_FADE };

	nug_notes(&n, 1);
}

/* a new game: two quick ticks, the two tiles */
static void new_sound(void)
{
	static const struct nug_note r[] = {
		{ 880, 0, 30, 120, NUG_FADE }, { 1175, 0, 50, 120, NUG_FADE },
	};

	nug_sound_stop();
	nug_notes(r, 2);
}

/* the sound of a move: a soft tick; a join, two bright notes (higher as
 * the number grows); 1024 made, a jingle; no move left, two soft low ones */
static void move_sound(void)
{
	int lg = 0, v;

	if (joined >= 1024 && !reached) {
		reached = 1;
		nug_sound_stop();
		nug_play("T160 V6 C5/16 E5/16 G5/16 C6/8 R/16 G5/16 C6/4");
		return;
	}
	if (joined) {
		for (v = joined; v > 1; v >>= 1)
			lg++;
		{
			struct nug_note r[2] = {
				{ 520 + lg * 50, 0, 40, 150, NUG_FADE },
				{ (520 + lg * 50) * 3 / 2, 0, 80, 150, NUG_FADE },
			};

			nug_notes(r, 2);
		}
	} else
		pluck(900, 12, 100);
	if (over) {
		static const struct nug_note r[] = {
			{ 0, 0, 60, 0, 0 },
			{ 330, 0, 80, 120, NUG_FADE }, { 247, 0, 140, 120, NUG_FADE },
		};

		nug_notes(r, 3);
	}
}

static void play(int dir)
{
	if (over)
		return;
	joined = 0;
	if (!move(dir)) {		/* (nothing can go that way: a soft low note) */
		static int last;
		int now = time(NULL);

		if (now != last)	/* (once a second at most, if keys repeat) */
			pluck(220, 60, 100);
		last = now;
		return;
	}
	add_tile();
	if (score > best)
		best = score;
	if (!can_move())
		over = 1;
	move_sound();
	hurry = 0;
	show_slide(dir);
	show_pop();
	hurry = 0;
	draw_top(0);
}

static int on_button(int x, int y)
{
	return y >= 4 && y < TOP - 4 && x >= BTNX && x < BTNX + BTNW;
}

int main(void)
{
	struct nug_event e;
	int i;

	if (nug_init() < 0)
		return 1;
	/* (the application menu's About) */
	nug_about("Doubles\n"
		  "Slide the tiles; two the same join, doubled.\n"
		  "Part of Nugget Linux.");
	fh = nug_font_h(NUG_SYSTEM);
	if (!(bgp = malloc(sizeof(pic))))
		return 1;
	clock_open();
	srand(time(NULL) ^ getpid());
	new_game();
	/* (the menu bar's File: New Game, its N key) */
	nug_item_keys(NUG_FILE, "New Game", 'N', "N");
	nug_item(NUG_FILE, "-", 0, 0);
	/* (the Help menu: a quick guide, in a window the SDK keeps) */
	nug_help("Doubles",
		 "Doubles\n"
		 "Slide the tiles with the arrow keys, or drag across the board.\n"
		 "Every tile moves as far as it can that way. Two that meet\n"
		 "with the same number become one, doubled, and add to your\n"
		 "score. A new tile appears after each move.\n"
		 "\n"
		 "The game ends when no move is left. How high can you go?\n"
		 "\n"
		 "N starts a new game.");
	if ((win = nug_window(W, TOP + W, NUG_REDRAWS | NUG_DIRECT, "Doubles")) < 0)
		return 1;
	while (next_event(&e, -1) >= 0) {
		switch (e.type) {
		case NUG_DOWN:
			if (on_button(e.x, e.y)) {
				held = 1;
				draw_button();
			} else if (e.y >= TOP) {
				down = 1;
				dx0 = e.x;
				dy0 = e.y;
			}
			break;
		case NUG_UP:
			if (held) {
				held = 0;
				draw_button();
				if (on_button(e.x, e.y)) {
					new_game();
					new_sound();
					draw_board();
					draw_top(0);
				}
			} else if (down) {
				int dx = e.x - dx0, dy = e.y - dy0;

				down = 0;
				if (dx < 12 && dx > -12 && dy < 12 && dy > -12)
					break;
				if ((dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy))
					play(dx < 0 ? 0 : 1);
				else
					play(dy < 0 ? 2 : 3);
			}
			break;
		case NUG_KEY:
			for (i = 0; i < e.n; i++) {
				char c = e.key[i];

				if (c == 033 && i + 2 < e.n && e.key[i + 1] == '[') {
					c = e.key[i + 2];
					i += 2;
					if (c >= 'A' && c <= 'D')
						play(c == 'D' ? 0 : c == 'C' ? 1 : c == 'A' ? 2 : 3);
				} else if (c == 'n' || c == 'N') {
					new_game();
					new_sound();
					draw_board();
					draw_top(0);
				} else if (c == 'Q' - '@' || c == 'W' - '@')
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
	}
	return 0;
}
