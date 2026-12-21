/*
 * Solitaire: Klondike, dealt one card at a time, for the desktop (nugapp.h):
 * an app of its own, which on the Lisa lives in the ProFile's Games folder.
 *
 * Build the four foundations (top right) up by suit from Ace to King. In
 * the seven columns cards go down in rank, red on black and black on red;
 * an empty column takes a King. Drag a card (and those on it) to move it;
 * click the deck (top left) to turn a card over, and once it's used up,
 * to turn the pile over again. Double-click a card to send it to its
 * foundation. Command-Z undoes the last move, N (or Command-N) deals again,
 * Command-Q and -W close.
 *
 * Black and white: spades and clubs are drawn solid, hearts and diamonds
 * in outline. The suits are made from their shapes at the start, so they
 * look right on the Lisa's tall pixels as on the Plus's square ones.
 *
 * The table's made in a picture of its own (its ranks in the desktop's
 * own font, read from the ROM) and copied to the window as it changes,
 * so nothing blinks; cards that move -- dragged, sent home, turned from
 * the deck, dealt -- are the cards themselves, flown a frame each of the
 * screen's blanks.
 */
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include "nugapp.h"

/* ---- the cards ---- */

#define NCARDS	52
#define SUIT(c)	((c) / 13)		/* 0 spades, 1 hearts, 2 diamonds, 3 clubs */
#define RANK(c)	((c) % 13)		/* 0 Ace ... 12 King */
#define RED(c)	(SUIT(c) == 1 || SUIT(c) == 2)

/* piles: the deck, what's turned over, four foundations, seven columns */
#define STOCK	0
#define WASTE	1
#define FOUND	2			/* 2..5 */
#define TAB	6			/* 6..12 */
#define NPILES	13

struct game {
	unsigned char card[NPILES][NCARDS], n[NPILES];
	unsigned char up[NPILES];	/* a column's first card face up */
	int moves;
};
static struct game g, undo_g;
static int has_undo;

static void deal(void)
{
	unsigned char d[NCARDS];
	int i, j, k = 0;

	for (i = 0; i < NCARDS; i++)
		d[i] = i;
	for (i = NCARDS - 1; i > 0; i--) {
		unsigned char t;

		j = rand() % (i + 1);
		t = d[i], d[i] = d[j], d[j] = t;
	}
	memset(&g, 0, sizeof(g));
	for (i = 0; i < 7; i++) {
		for (j = 0; j <= i; j++)
			g.card[TAB + i][j] = d[k++];
		g.n[TAB + i] = i + 1;
		g.up[TAB + i] = i;
	}
	while (k < NCARDS)
		g.card[STOCK][g.n[STOCK]++] = d[k++];
	has_undo = 0;
}

static int top(int p) { return g.n[p] ? g.card[p][g.n[p] - 1] : -1; }

/* may card c (and what's on it) go onto pile p? */
static int fits(int c, int p, int count)
{
	int t = top(p);

	if (p >= FOUND && p < TAB)
		return count == 1 && (t < 0 ? RANK(c) == 0 : SUIT(t) == SUIT(c) && RANK(c) == RANK(t) + 1);
	if (p >= TAB)
		return t < 0 ? RANK(c) == 12 : RED(t) != RED(c) && RANK(c) + 1 == RANK(t);
	return 0;
}

/* a column's top card face down: turned up (turned: one was) */
static int turned;

static void turn_up(int p)
{
	if (p >= TAB && g.n[p] && g.up[p] >= g.n[p]) {
		g.up[p] = g.n[p] - 1;
		turned = 1;
	}
}

/* the cards from index k of pile s onto pile d */
static void move_cards(int s, int k, int d)
{
	int i;

	undo_g = g;
	has_undo = 1;
	for (i = k; i < g.n[s]; i++)
		g.card[d][g.n[d]++] = g.card[s][i];
	g.n[s] = k;
	if (s >= TAB && g.up[s] > k)
		g.up[s] = k;
	turn_up(s);
	g.moves++;
}

static int won(void)
{
	return g.n[FOUND] + g.n[FOUND + 1] + g.n[FOUND + 2] + g.n[FOUND + 3] == NCARDS;
}

/* ---- the sounds (plucked: each fades; queued, so nothing waits) ---- */

/* the table's pattern: white unless another's chosen (Settings: Table
 * Pattern), from the window's corner, so its parts meet */
static unsigned char felt[8];

/* (a dark one: the empty places outlined in white on it, else in gray) */
static int felt_dark(void)
{
	int i, n = 0;

	for (i = 0; i < 8; i++) {
		unsigned b = felt[i];

		for (; b; b &= b - 1)
			n++;
	}
	return n > 32;
}

/* (Settings: Sound, on or off, and the table's pattern -- kept as
 * NugPrefs:Solitaire on the apps disk, where the desktop keeps its own
 * (NugPrefs:Desktop): lines, "sound=1" and "pat=" its 8 rows in hex) */
#define M_SOUND		1
#define M_PATTERN	2
#define PREFS_TMP	"/tmp/.solitaire"
static int sound_on = 1;

static void prefs_load(void)
{
	char b[64];
	int fd, n = 0;

	unlink(PREFS_TMP);
	if (nug_disk("c\t@0:NugPrefs:Solitaire\t" PREFS_TMP, NULL, NULL) < 0)
		return;
	if ((fd = open(PREFS_TMP, O_RDONLY)) >= 0) {
		n = read(fd, b, sizeof(b) - 1);
		close(fd);
	}
	unlink(PREFS_TMP);
	if (n >= 7 && !strncmp(b, "sound=", 6))
		sound_on = b[6] != '0';
	b[n > 0 ? n : 0] = 0;
	{
		char *q = strstr(b, "pat=");
		unsigned char p[8];
		int i, k;

		for (i = 0; q && i < 16; i++) {
			char h = q[4 + i];

			k = h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : -1;
			if (k < 0)
				break;
			p[i / 2] = i & 1 ? (unsigned char)(p[i / 2] | k) : (unsigned char)(k << 4);
		}
		if (q && i == 16)
			memcpy(felt, p, 8);
	}
}

static void prefs_save(void)
{
	int fd = open(PREFS_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0600), ok, i;
	char b[32];
	static const char hex[] = "0123456789abcdef";

	if (fd < 0)
		return;
	memcpy(b, sound_on ? "sound=1\npat=" : "sound=0\npat=", 12);
	for (i = 0; i < 8; i++)
		b[12 + 2 * i] = hex[felt[i] >> 4], b[13 + 2 * i] = hex[felt[i] & 15];
	b[28] = '\n';
	ok = write(fd, b, 29) == 29;
	close(fd);
	if (ok) {
		/* (the folder, made if it isn't there; the old one out; the new in) */
		nug_disk("k\t@0:NugPrefs", NULL, NULL);
		nug_disk("x\t@0:NugPrefs:Solitaire", NULL, NULL);
		nug_disk("c\t" PREFS_TMP "\t@0:NugPrefs:Solitaire", NULL, NULL);
		nug_disk("f\t@0", NULL, NULL);		/* (written out) */
	}
	unlink(PREFS_TMP);
}

static void pluck(int hz, int ms, int vol)
{
	struct nug_note n = { hz, 0, ms, vol, NUG_FADE };

	if (sound_on)
		nug_notes(&n, 1);
}

/* a new deal: a quick riffle of quiet ticks */
static void deal_sound(void)
{
	static const struct nug_note r[] = {
		{ 1300, 0, 10, 90, NUG_FADE }, { 0, 0, 25, 0, 0 },
		{ 1150, 0, 10, 90, NUG_FADE }, { 0, 0, 25, 0, 0 },
		{ 1400, 0, 10, 90, NUG_FADE }, { 0, 0, 25, 0, 0 },
		{ 1200, 0, 10, 90, NUG_FADE }, { 0, 0, 25, 0, 0 },
		{ 1500, 0, 10, 90, NUG_FADE }, { 0, 0, 25, 0, 0 },
		{ 1300, 0, 10, 90, NUG_FADE }, { 0, 0, 40, 0, 0 },
		{ 784, 0, 60, 130, NUG_FADE }, { 1047, 0, 90, 130, NUG_FADE },
	};

	if (!sound_on)
		return;
	nug_sound_stop();
	nug_notes(r, sizeof(r) / sizeof(r[0]));
}

/* cards that may not go there: back where they were, two soft low notes */
static void no_sound(void)
{
	static const struct nug_note r[] = {
		{ 330, 0, 60, 120, NUG_FADE }, { 247, 0, 100, 120, NUG_FADE },
	};

	if (sound_on)
		nug_notes(r, 2);
}

/* ---- the layout ---- */

static int win, fh, cw = 44, chh = 60, dyd = 4, dyu = 14, ww, wh, tt, bar;
#define GAPX	8
#define TOPY	8
#define BAR_H	22
#define PX(col)	(GAPX + (col) * (cw + GAPX))

static int pile_col(int p)
{
	return p == STOCK ? 0 : p == WASTE ? 1 : p < TAB ? 3 + p - FOUND : p - TAB;
}

/* a column's step for its face-up cards: smaller when it's long, to fit */
static int col_dyu(int p)
{
	int downs = g.up[p] < g.n[p] ? g.up[p] : g.n[p], ups = g.n[p] - downs, room;

	if (ups < 2)
		return dyu;
	room = bar - 4 - tt - chh - downs * dyd;
	return room / (ups - 1) < dyu ? (room / (ups - 1) > 3 ? room / (ups - 1) : 3) : dyu;
}

/* where card k of pile p is drawn */
static int card_y(int p, int k)
{
	int y = p < TAB ? TOPY : tt, i, du;

	if (p < TAB)
		return y;
	du = col_dyu(p);
	for (i = 0; i < k; i++)
		y += i < g.up[p] ? dyd : du;
	return y;
}

/* ---- the suits, made from their shapes ---- */

/*
 * Each suit as a test of a point (x, y), both -1000 to 1000 across its box
 * (y down): in, or not. Integers only (floats would be a soft-float
 * library in the program).
 */
static int in_circle(long x, long y, long cx, long cy, long r)
{
	return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
}

static int in_suit(int s, long x, long y)
{
	long ax = x < 0 ? -x : x;

	switch (s) {
	case 2:				/* diamond */
		return ax * 1000 / 780 + (y < 0 ? -y : y) <= 1000;
	case 1:				/* heart: two lobes (a dip between), a point below */
		if (in_circle(x, y, -480, -420, 500) || in_circle(x, y, 480, -420, 500))
			return 1;
		return y >= -420 && ax * 1420 <= (1000 - y) * 980;
	case 0:				/* spade: a heart upside down (in the top
					 * three quarters), a stem */
		if (y <= 500 && in_suit(1, x, -(y + 250) * 4 / 3))
			return 1;
		if (ax < 130 && y > 200)
			return 1;
		return y > 550 && ax * 1000 <= (y - 550) * 1100;
	default:			/* club: three balls, a stem */
		if (in_circle(x, y, 0, -480, 400) || in_circle(x, y, -470, 170, 400) ||
		    in_circle(x, y, 470, 170, 400))
			return 1;
		if (ax < 150 && y > -200 && y < 600)
			return 1;
		return y > 450 && ax * 1000 <= (y - 450) * 1000;
	}
}

#define SMALL	0
#define BIG	1
static unsigned short suit_bits[4][2][16];	/* [suit][size][row] */
static int sw[2], sh[2];

static void make_suit(int s, int z)
{
	unsigned short fill[16];
	int r, c, w = sw[z], h = sh[z];

	for (r = 0; r < h; r++) {
		fill[r] = 0;
		for (c = 0; c < w; c++) {
			long x = (2000L * c + 1000) / w - 1000, y = (2000L * r + 1000) / h - 1000;

			if (in_suit(s, x, y))
				fill[r] |= 0x8000 >> c;
		}
	}
	for (r = 0; r < h; r++) {
		unsigned short in = fill[r];

		if (s == 1 || s == 2) {		/* red: its outline only */
			unsigned short up = r ? fill[r - 1] : 0, dn = r + 1 < h ? fill[r + 1] : 0;

			in = fill[r] & ~(fill[r] & up & dn & (fill[r] << 1) & (fill[r] >> 1));
		}
		suit_bits[s][z][r] = in;
	}
}

#include "romfont.h"	/* (the system font, for the cards drawn in the picture) */

/* ---- the picture ---- */

/*
 * The table (all but the bar at the bottom) is made in a picture of its
 * own and copied to the window, a part at a time as it changes: nothing
 * blinks. Its x 0 the window's O (0 to -15: on the screen's words, the
 * window's x on the screen plus O a multiple of 16, so a copy of it goes
 * a row at a time, nothing shifted). Cards in motion -- dragged, sent
 * home, dealt -- are a sprite: drawn over a second copy of the table
 * (tbl, all but them), what they leave put back from it.
 */
#define PW	26			/* its row: 26 words (the window's 372, and O) */
#define PHM	300
static unsigned short *pic, *tbl, stk[3 * PHM];	/* (pic, tbl: allocated -- in
					 * the program's data they took its block past 32 KB,
					 * to 64, seldom free after another game had run) */
static int O = 1, ph;			/* (O 1: not yet; ph: its rows, the bar's top) */

/* (rowblit.S) */
void db_rows(unsigned short *d, long dstride, const unsigned short *s, long sstride, long words, long rows);

/* where c_fill and the rest draw: the picture, the table's copy, or the
 * sprite's (cv, cvw words a row, cvh rows; its 0, 0 the window's cvo, cvt) */
static unsigned short *cv;
static int cvw = PW, cvo, cvt, cvh;

static int tbl_ok;			/* (tbl as pic is, cards and all: kept so
					 * while idle, a card lifted needs only
					 * its pile's part copied, not the table) */

static void on(unsigned short *p)
{
	if (p == pic)
		tbl_ok = 0;		/* (to be drawn in: not so after) */
	cv = p, cvw = PW, cvo = O, cvt = 0, cvh = ph;
}

/* x0, y0 to x1, y1 (the window's; past): white, black, gray, inverted, or
 * pat (8 rows, its corner at x0, y0) */
enum { C_WHITE, C_BLACK, C_GRAY, C_INVERT, C_PAT, C_FELT };


static void c_fill(int x0, int y0, int x1, int y1, int how, const unsigned char *pat)
{
	int ax = x0, ay = y0, rot, w, w0, w1, y;
	unsigned short pw[8];

	if (how == C_FELT)
		how = C_PAT, pat = felt, ax = ay = 0;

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
	rot = (cvo - ax) & 7;
	x0 -= cvo, x1 -= cvo;
	w0 = x0 >> 4, w1 = (x1 - 1) >> 4;
	if (how == C_PAT) {		/* (its 8 rows as words, turned, once -- not in each
					 * word of each row: the felt as quick to draw as white) */
		int i;

		for (i = 0; i < 8; i++) {
			unsigned b = pat[i];

			b = (b << rot | b >> (8 - rot)) & 0xff;
			pw[i] = (unsigned short)(b << 8 | b);
		}
	}
	for (w = w0; w <= w1; w++) {
		unsigned short m = 0xffff, *d = cv + (y0 - cvt) * cvw + w;

		if (w == w0)
			m &= 0xffffu >> (x0 & 15);
		if (w == w1)
			m &= ~(0xffffu >> (((x1 - 1) & 15) + 1));
		switch (how) {		/* (which, once a column: each loop its own) */
		case C_WHITE:
			for (y = y0; y < y1; y++, d += cvw)
				*d &= ~m;
			break;
		case C_BLACK:
			for (y = y0; y < y1; y++, d += cvw)
				*d |= m;
			break;
		case C_GRAY:		/* (black where the window's x + y is odd) */
			for (y = y0; y < y1; y++, d += cvw)
				*d = (*d & ~m) | (((cvo + y) & 1 ? 0xaaaa : 0x5555) & m);
			break;
		case C_INVERT:
			for (y = y0; y < y1; y++, d += cvw)
				*d ^= m;
			break;
		default:
			if (m == 0xffff)	/* (a whole word: just the row's) */
				for (y = y0; y < y1; y++, d += cvw)
					*d = pw[(y - ay) & 7];
			else
				for (y = y0; y < y1; y++, d += cvw)
					*d = (*d & ~m) | (pw[(y - ay) & 7] & m);
		}
	}
}

static void c_frame(int x0, int y0, int x1, int y1)
{
	c_fill(x0, y0, x1, y0 + 1, C_BLACK, NULL);
	c_fill(x0, y1 - 1, x1, y1, C_BLACK, NULL);
	c_fill(x0, y0, x0 + 1, y1, C_BLACK, NULL);
	c_fill(x1 - 1, y0, x1, y1, C_BLACK, NULL);
}

/* 16-pixel rows (the leftmost the top bit), h of them, at x, y: their
 * black set, or (white) cleared */
static void c_bits(int x, int y, int h, const unsigned short *bits, int white)
{
	int px = x - cvo, sh = px & 15, r;

	if (px < 0 || px >= cvw * 16 - 16)
		return;
	for (r = 0; r < h; r++) {
		unsigned short *d;
		unsigned short a = bits[r] >> sh, b = sh ? bits[r] << (16 - sh) : 0;

		if (y + r < cvt || y + r >= cvt + cvh)
			continue;
		d = cv + (y + r - cvt) * cvw + (px >> 4);
		if (white)
			d[0] &= ~a, d[1] &= ~b;
		else
			d[0] |= a, d[1] |= b;
	}
}

static void c_text(int x, int y, const char *s, int white)
{
	for (; *s; s++) {
		int c = (unsigned char)*s - CH_FIRST;

		if (c < 0 || c >= CH_COUNT)
			c = '?' - CH_FIRST;
		c_bits(x, y, fh, fbits[c], white);
		x += fwid[c];
	}
}

static int c_text_w(const char *s)
{
	int w = 0;

	for (; *s; s++) {
		int c = (unsigned char)*s - CH_FIRST;

		w += fwid[c >= 0 && c < CH_COUNT ? c : '?' - CH_FIRST];
	}
	return w;
}

/* the window's x0, y0 to x1, y1 of the picture copied there, in its words
 * (on the screen's: the middle a row at a time); a word past either side
 * of the window on its own, cut to it */
static void show(int x0, int y0, int x1, int y1)
{
	int xs, xe;

	if (y0 < 0)
		y0 = 0;
	if (y1 > ph)
		y1 = ph;
	if (x0 < 0)
		x0 = 0;
	if (x1 > ww)
		x1 = ww;
	if (x0 >= x1 || y0 >= y1)
		return;
	xs = O + ((x0 - O) & ~15), xe = O + ((x1 - O + 15) & ~15);
	if (xs < 0) {
		nug_bits_stride(win, xs, y0, 16, y1 - y0, pic + y0 * PW, PW, NUG_COPY);
		xs += 16;
	}
	if (xe > ww && xe - 16 >= xs) {
		nug_bits_stride(win, xe - 16, y0, 16, y1 - y0, pic + y0 * PW + ((xe - 16 - O) >> 4), PW, NUG_COPY);
		xe -= 16;
	}
	if (xe > xs)
		nug_bits_stride(win, xs, y0, xe - xs, y1 - y0, pic + y0 * PW + ((xs - O) >> 4), PW, NUG_COPY);
}

/* ---- drawing, in the picture ---- */

static const char *const ranks[13] = { "A", "2", "3", "4", "5", "6", "7", "8", "9", "10",
					"J", "Q", "K" };

/* (a card's corners rounded: the corner pixels what's under them -- its
 * top's a card's (white) if it's on one, the felt if not; its foot's the
 * felt, or the next card over them) */
static void corners(int x, int y, int on_card)
{
	int t = on_card ? C_WHITE : C_FELT;

	c_fill(x, y, x + 1, y + 1, t, NULL);
	c_fill(x + cw - 1, y, x + cw, y + 1, t, NULL);
	c_fill(x, y + chh - 1, x + 1, y + chh, C_FELT, NULL);
	c_fill(x + cw - 1, y + chh - 1, x + cw, y + chh, C_FELT, NULL);
}

static void draw_card(int x, int y, int c, int face, int on_card)
{
	static const unsigned char back[8] = { 0x88, 0x55, 0x22, 0x55, 0x88, 0x55, 0x22, 0x55 };

	c_fill(x, y, x + cw, y + chh, C_WHITE, NULL);
	c_frame(x, y, x + cw, y + chh);
	if (!face) {
		c_fill(x + 3, y + 3, x + cw - 3, y + chh - 3, C_PAT, back);
		corners(x, y, on_card);
		return;
	}
	{
		const char *r = ranks[RANK(c)];
		int tw = c_text_w(r);

		c_text(x + 3, y + 2, r, 0);
		c_bits(x + 4 + tw, y + 2 + (fh - sh[SMALL]) / 2, sh[SMALL], suit_bits[SUIT(c)][SMALL], 0);
		c_bits(x + (cw - sw[BIG]) / 2, y + fh + 2 + (chh - fh - 2 - sh[BIG]) / 2, sh[BIG],
		       suit_bits[SUIT(c)][BIG], 0);
	}
	corners(x, y, on_card);
}

/* an empty place: an outline, white on a dark table, gray on a light one */
static void empty_place(int x, int y)
{
	int t = felt_dark() ? C_WHITE : C_GRAY;

	c_fill(x, y, x + cw, y + 1, t, NULL);
	c_fill(x, y + chh - 1, x + cw, y + chh, t, NULL);
	c_fill(x, y, x + 1, y + chh, t, NULL);
	c_fill(x + cw - 1, y, x + cw, y + chh, t, NULL);
}

/* pile p's place in the window */
static void pile_box(int p, int *x0, int *y0, int *x1, int *y1)
{
	*x0 = PX(pile_col(p));
	*x1 = *x0 + cw + 1;
	*y0 = p < TAB ? TOPY : tt;
	*y1 = p < TAB ? TOPY + chh : ph;
}

/* pile p, made again in the picture */
static void pic_pile(int p)
{
	int x = PX(pile_col(p)), k;

	if (p < TAB) {
		c_fill(x, TOPY, x + cw, TOPY + chh, C_FELT, NULL);
		if (!g.n[p]) {
			empty_place(x, TOPY);
			if (p == STOCK && g.n[WASTE]) {	/* (a ring: click to turn it over) */
				int rx0 = x + cw / 2 - 6, ry0 = TOPY + chh / 2 - 4, rx1 = rx0 + 12, ry1 = ry0 + 8;
				int t = felt_dark() ? C_WHITE : C_BLACK;

				c_fill(rx0, ry0, rx1, ry0 + 1, t, NULL);
				c_fill(rx0, ry1 - 1, rx1, ry1, t, NULL);
				c_fill(rx0, ry0, rx0 + 1, ry1, t, NULL);
				c_fill(rx1 - 1, ry0, rx1, ry1, t, NULL);
			}
			return;
		}
		draw_card(x, TOPY, top(p), p != STOCK, 0);
		return;
	}
	c_fill(x, tt, x + cw + 1, ph, C_FELT, NULL);
	if (!g.n[p]) {
		empty_place(x, tt);
		return;
	}
	for (k = 0; k < g.n[p]; k++)
		draw_card(x, card_y(p, k), g.card[p][k], k >= g.up[p], k > 0);
}

static void pic_all(void)
{
	int p;

	c_fill(0, 0, ww, ph, C_FELT, NULL);
	for (p = 0; p < NPILES; p++)
		pic_pile(p);
}

/* the window moved on the screen's words since the picture was made (its
 * O another): pic_place will make it again */
static int pic_moved(void)
{
	int o = O == 1 ? 0 : O;

	if (nug_direct(win))
		o = -(nug_screen_x(win) & 15);
	return o != O;
}

/* (before drawing: the window moved, a new O, the picture made again --
 * the same pixels in the window, so nothing's sent for that) */
static void pic_place(void)
{
	int o = O == 1 ? 0 : O;

	if (nug_direct(win))
		o = -(nug_screen_x(win) & 15);
	if (o != O) {
		O = o;
		on(pic);
		pic_all();
	}
	on(pic);
}

/* a part of the window to send, gathered (x0 9999: none); and a second,
 * sent after it -- where a fast-dragged card was, apart from where it is */
static int ux0 = 9999, uy0, ux1, uy1;
static int ex0 = 9999, ey0, ex1, ey1;

static void dirty(int x0, int y0, int x1, int y1)
{
	if (ux0 == 9999)
		ux0 = x0, uy0 = y0, ux1 = x1, uy1 = y1;
	else {
		ux0 = x0 < ux0 ? x0 : ux0, uy0 = y0 < uy0 ? y0 : uy0;
		ux1 = x1 > ux1 ? x1 : ux1, uy1 = y1 > uy1 ? y1 : uy1;
	}
}

static void dirty_pile(int p)
{
	int x0, y0, x1, y1;

	pile_box(p, &x0, &y0, &x1, &y1);
	dirty(x0, y0, x1, y1);
}

static void send_dirty(void)
{
	if (ux0 != 9999)
		show(ux0, uy0, ux1, uy1);
	ux0 = 9999;
	if (ex0 != 9999)		/* (after: the card shown where it's gone first) */
		show(ex0, ey0, ex1, ey1);
	ex0 = 9999;
}

static void draw_pile(int p)
{
	pic_place();
	pic_pile(p);
	dirty_pile(p);
	send_dirty();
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

static void text(int x, int y, const char *s, int color)
{
	nug_text(win, x, y, NUG_SYSTEM, color, s, strlen(s));
}

/*
 * The bar (the desktop's text): the line's old words put out in white
 * (their glyphs' pixels only) and the new in black, both through the
 * desktop in turn, so it never shows blank -- a white fill went at once
 * and the text a moment later: it blinked.
 */
#define BTNW	80
static int held;
static char shown[48];

static void draw_button(void)
{
	int bx = ww - GAPX - BTNW;

	nug_fill(win, bx + 1, bar + 4, bx + BTNW - 1, wh - 3, NUG_INVERT);
}

static void draw_bar(int all)
{
	char s[48];
	int bx = ww - GAPX - BTNW, y = bar + (BAR_H - fh) / 2;

	if (won())
		strcpy(s, "You won! N deals again.");
	else
		num(strcpy(s, "Moves: ") + 7, g.moves);
	if (all) {
		nug_fill(win, 0, bar, ww, wh, NUG_WHITE);
		nug_fill(win, 0, bar, ww, bar + 1, NUG_BLACK);
		nug_frame(win, bx, bar + 3, bx + BTNW, wh - 2);
		text(bx + (BTNW - nug_text_w(NUG_SYSTEM, "New Game", 8)) / 2, y, "New Game", NUG_TEXT_BLACK);
		if (held)
			draw_button();
	} else if (!strcmp(s, shown))
		return;
	else
		text(GAPX, y, shown, NUG_TEXT_WHITE);
	text(GAPX, y, s, NUG_TEXT_BLACK);
	strcpy(shown, s);
}

static void draw_all(void)
{
	pic_place();
	pic_all();
	show(0, 0, ww, ph);
	draw_bar(1);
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

/* events while cards fly: kept for after (a key or a click: they land at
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
	if (e->type == NUG_KEY || e->type == NUG_DOWN)
		hurry = 1;
	if (nkept < 8)
		kept[nkept++] = *e;
}

static int next_event(struct nug_event *e, int ms)
{
	if (nkept) {
		*e = kept[0];
		memmove(kept, kept + 1, --nkept * sizeof(kept[0]));
		return 1;
	}
	return nug_event(e, ms);
}

/* till the next frame: on the screen itself, its next blank; through the
 * desktop, once it's drawn what was sent */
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
	if (vblp)
		nug_blank();	/* (asleep: the desktop gets the processor meanwhile) */
	else if (nug_event(&e, 20) > 0)
		take(&e);
}

/* ---- the sprite: cards in motion ---- */

static int sp_on, sp_x, sp_y, sp_h;

/* the table as it is, kept: what a sprite leaves is put back from it */
static void keep_table(void)
{
	db_rows(tbl, PW * 2, pic, PW * 2, PW, ph);
	tbl_ok = 1;
}

/* the sprite made: cards k to the top of pile p (as they lie), or one
 * card c (k -1), face up or down */
/* (the sprite shifted, each of the 16 ways once it's wanted: 4 words a row,
 * sp_h rows each -- shifted anew each frame, a column of cards was most of
 * a frame on the Plus, the drag behind the hand. Not had (no memory for
 * it): shifted as it's drawn) */
static unsigned short *shc;
static int shc_rows;
static unsigned short shc_ok;		/* (bit n: shift n made) */

static void sprite_make(int p, int k, int c, int face)
{
	int i;

	shc_ok = 0;
	memset(stk, 0, sizeof(stk));
	cv = stk, cvw = 3, cvt = 0, cvh = PHM;
	cvo = 0;
	if (k < 0) {
		sp_h = chh;
		draw_card(0, 0, c, face, 0);
	} else {
		int y0 = card_y(p, k);

		sp_h = card_y(p, g.n[p] - 1) - y0 + chh;
		for (i = k; i < g.n[p]; i++)
			draw_card(0, card_y(p, i) - y0, g.card[p][i], p < TAB || i >= g.up[p], i > k);
	}
	on(pic);
}

/* the sprite drawn in the picture at sp_x, sp_y (a card's 44 pixels: 3
 * words, shifted into 4) */
static void sprite_draw(void)
{
	int px = sp_x - O, sh = px & 15, w0 = px >> 4, r, k, k0, k1;
	unsigned short M[3], m[4], C[3], mc[4], *sv = NULL;

	for (k = 0; k < 3; k++) {	/* (the card's pixels, in 48) */
		int b = cw - 16 * k;

		M[k] = b >= 16 ? 0xffff : b <= 0 ? 0 : (unsigned short)~(0xffffu >> b);
		C[k] = M[k];		/* (its top and foot rows: the corners not -- the felt there) */
		if (k == 0)
			C[k] &= 0x7fff;
		if (cw - 1 >= 16 * k && cw - 1 < 16 * k + 16)
			C[k] &= ~(0x8000 >> (cw - 1 - 16 * k));
	}
	for (k = 0; k < 4; k++) {
		m[k] = (unsigned short)(((k ? (unsigned)M[k - 1] : 0) << (16 - sh)) | ((k < 3 ? (unsigned)M[k] : 0) >> sh));
		mc[k] = (unsigned short)(((k ? (unsigned)C[k - 1] : 0) << (16 - sh)) | ((k < 3 ? (unsigned)C[k] : 0) >> sh));
	}
	if (sp_h > shc_rows) {		/* (room for this sprite's rows, 16 ways) */
		free(shc);
		shc_rows = 0;
		shc_ok = 0;
		if ((shc = malloc(16 * 4 * sizeof(*shc) * (size_t)sp_h)) != NULL)
			shc_rows = sp_h;
	}
	if (shc) {
		sv = shc + sh * 4 * shc_rows;
		if (!(shc_ok & (1 << sh))) {
			for (r = 0; r < sp_h; r++) {
				const unsigned short *s = stk + r * 3;

				for (k = 0; k < 4; k++)
					sv[r * 4 + k] = (unsigned short)(((k ? (unsigned)s[k - 1] : 0) << (16 - sh)) |
									 ((k < 3 ? (unsigned)s[k] : 0) >> sh));
			}
			shc_ok |= 1 << sh;
		}
	}
	k0 = w0 < 0 ? -w0 : 0;		/* (the words on the picture) */
	k1 = w0 + 4 > PW ? PW - w0 : 4;
	for (r = 0; r < sp_h; r++) {
		int y = sp_y + r;
		const unsigned short *mm = r == 0 || r == sp_h - 1 ? mc : m;
		unsigned short *d;

		if (y < 0 || y >= ph)
			continue;
		d = pic + y * PW + w0;
		if (sv) {
			const unsigned short *v = sv + r * 4;

			for (k = k0; k < k1; k++)
				d[k] = (d[k] & ~mm[k]) | (v[k] & mm[k]);
		} else {
			const unsigned short *s = stk + r * 3;

			for (k = k0; k < k1; k++) {
				unsigned short v = (unsigned short)(((k ? (unsigned)s[k - 1] : 0) << (16 - sh)) |
								    ((k < 3 ? (unsigned)s[k] : 0) >> sh));

				d[k] = (d[k] & ~mm[k]) | (v & mm[k]);
			}
		}
	}
}

/* x0, y0 to x1, y1 of the picture: the table put back, the sprite on it */
static void table_back(int x0, int y0, int x1, int y1)
{
	int w0, w1;

	if (y0 < 0)
		y0 = 0;
	if (y1 > ph)
		y1 = ph;
	w0 = (x0 - O) >> 4, w1 = (x1 - O + 15) >> 4;
	if (w0 < 0)
		w0 = 0;
	if (w1 > PW)
		w1 = PW;
	if (w0 < w1 && y0 < y1)
		db_rows(pic + y0 * PW + w0, PW * 2, tbl + y0 * PW + w0, PW * 2, w1 - w0, y1 - y0);
}

/* the sprite to x, y: where it was and where it is, sent */
static void sprite_to(int x, int y)
{
	int x0 = sp_x < x ? sp_x : x, y0 = sp_y < y ? sp_y : y;
	int x1 = (sp_x > x ? sp_x : x) + cw, y1 = (sp_y > y ? sp_y : y) + sp_h;

	if ((long)(x1 - x0) * (y1 - y0) > 2L * cw * sp_h) {
		/* (far from where it was -- a fast drag: the two places on their
		 * own, not all between them too; the box round both was what the
		 * frame copied, twice, and a long column's grew past a blank) */
		int ox = sp_x, oy = sp_y;

		table_back(ox, oy, ox + cw, oy + sp_h);
		sp_x = x, sp_y = y;
		sprite_draw();
		dirty(x, y, x + cw, y + sp_h);
		if (ex0 == 9999)
			ex0 = ox, ey0 = oy, ex1 = ox + cw, ey1 = oy + sp_h;
		else {
			ex0 = ox < ex0 ? ox : ex0, ey0 = oy < ey0 ? oy : ey0;
			ex1 = ox + cw > ex1 ? ox + cw : ex1, ey1 = oy + sp_h > ey1 ? oy + sp_h : ey1;
		}
		return;
	}
	table_back(x0, y0, x1, y1);
	sp_x = x, sp_y = y;
	sprite_draw();
	dirty(x0, y0, x1, y1);
}

/* the sprite gone, the table under it back (not yet sent) */
static void sprite_off(void)
{
	table_back(sp_x, sp_y, sp_x + cw, sp_y + sp_h);
	dirty(sp_x, sp_y, sp_x + cw, sp_y + sp_h);
	sp_on = 0;
}

/* the sprite flown to x, y in ms, slowing as it comes, a frame a blank */
static void fly(int x, int y, int ms)
{
	int fx = sp_x, fy = sp_y, first;
	long t0 = now_ms(), t, f;

	for (first = 1;; first = 0) {
		t = now_ms() - t0;
		if (t > ms || hurry)
			t = ms;
		f = 256 - 256L * (ms - t) * (ms - t) / ((long)ms * ms);
		sprite_to(fx + (int)((x - fx) * f / 256), fy + (int)((y - fy) * f / 256));
		if (!first)		/* (made; then sent at the blank) */
			next_frame();
		send_dirty();
		if (t >= ms)
			break;
	}
}

/* ---- the mouse ---- */

/* the pile and card at x, y (a column's card on top of those it covers) */
static int hit(int x, int y, int *kp)
{
	int col = (x - GAPX) / (cw + GAPX), k, p;

	if (x < GAPX || (x - GAPX) % (cw + GAPX) >= cw || col > 6)
		return -1;
	if (y >= TOPY && y < TOPY + chh) {
		p = col == 0 ? STOCK : col == 1 ? WASTE : col >= 3 ? FOUND + col - 3 : -1;
		if (p >= 0)
			*kp = g.n[p] - 1;
		return p;
	}
	p = TAB + col;
	for (k = g.n[p] - 1; k >= 0; k--) {
		int cy = card_y(p, k);

		if (y >= cy && y < cy + chh) {
			*kp = k;
			return p;
		}
	}
	*kp = -1;
	return y >= tt && y < tt + chh ? p : -1;
}

/* the drag: the cards themselves, a sprite (drag_x, drag_y: where they're
 * to be drawn next, at the screen's blank) */
static int drag_p = -1, drag_k, drag_dx, drag_dy, drag_due, drag_x, drag_y, dragged;
static int press_x, press_y;		/* (where it was pressed: moved from, a drag) */

/* the pile what's dragged is over, and would go to: -1 none (x, y where
 * the pointer is) */
static int drop_at(int x, int y)
{
	int cx = x - drag_dx + cw / 2, col = (cx - GAPX / 2) / (cw + GAPX);	/* (its middle) */

	if (cx < GAPX / 2 || col < 0 || col > 6)
		return -1;
	if (y - drag_dy + chh / 2 < tt - 4)
		return col >= 3 ? FOUND + col - 3 : -1;
	return TAB + col;
}

/* that pile's top card (or place) lit, inverted, if the cards may go
 * there: in the table (kept), the sprite over it */
static int lit_p = -1;

static void lit_toggle(int d)
{
	int x = PX(pile_col(d)), y = card_y(d, g.n[d] ? g.n[d] - 1 : 0);

	on(tbl);
	c_fill(x + 1, y + 1, x + cw - 1, y + chh - 1, C_INVERT, NULL);
	on(pic);
	table_back(x, y, x + cw, y + chh);
	if (sp_on)
		sprite_draw();
	dirty(x, y, x + cw, y + chh);
}

static void lit_off(void)
{
	if (lit_p >= 0)
		lit_toggle(lit_p);
	lit_p = -1;
}

/* the piles a move changed, made again and sent with what's dirty */
static void moved(int s, int d)
{
	if (won()) {			/* (the last card home: a rising jingle) */
		if (sound_on) {
			nug_sound_stop();
			nug_play("T160 V6 C5/16 E5/16 G5/16 C6/8 R/16 G5/16 C6/4");
		}
	} else {
		if (d >= FOUND && d < TAB)	/* (home: brighter as the rank goes up) */
			pluck(600 + RANK(top(d)) * 55, 90, 160);
		else
			pluck(650, 20, 130);
		if (turned)		/* (a card turned up: a tiny tick after) */
			pluck(1600, 8, 90);
	}
	turned = 0;
	pic_place();
	pic_pile(s);
	pic_pile(d);
	dirty_pile(s);
	dirty_pile(d);
	if (s == WASTE || d == WASTE || s == STOCK) {
		pic_pile(STOCK);
		dirty_pile(STOCK);
	}
	send_dirty();
	draw_bar(0);
}

/* the table kept without cards k up of pile p (the sprite to be): only
 * what they covered made again -- a column's card under them, now its
 * top, whole -- not the pile (a long column took a while: the drag
 * started late) */
static void lift(int p, int k)
{
	int n = g.n[p], x = PX(pile_col(p)), ok = tbl_ok && !pic_moved() && O != 1;

	pic_place();
	if (p >= TAB) {
		c_fill(x, card_y(p, k), x + cw + 1, ph, C_FELT, NULL);
		if (k > 0)
			draw_card(x, card_y(p, k - 1), g.card[p][k - 1], k - 1 >= g.up[p], k - 1 > 0);
		else
			empty_place(x, tt);
	} else {
		g.n[p] = k;
		pic_pile(p);
		g.n[p] = n;
	}
	if (ok) {		/* (the table kept already, while idle: only this
				 * pile's part -- not the whole, 15 KB, between the
				 * press and the card moving) */
		int x0, y0, x1, y1, w0, w1;

		pile_box(p, &x0, &y0, &x1, &y1);
		w0 = (x0 - O) >> 4, w1 = (x1 - O + 15) >> 4;
		if (w0 < 0)
			w0 = 0;
		if (w1 > PW)
			w1 = PW;
		if (y0 < 0)
			y0 = 0;
		if (y1 > ph)
			y1 = ph;
		if (w0 < w1 && y0 < y1)
			db_rows(tbl + y0 * PW + w0, PW * 2, pic + y0 * PW + w0, PW * 2, w1 - w0, y1 - y0);
	} else
		keep_table();
	sprite_make(p, k, 0, 1);
	sp_x = PX(pile_col(p)), sp_y = card_y(p, k), sp_on = 1;
	sprite_draw();			/* (the picture as it was: nothing to send) */
}

/* card k of pile p to its foundation, if it can go (a double-click): it
 * flies there */
static int to_foundation(int p, int k)
{
	int f;

	if (k < 0 || k != g.n[p] - 1 || p == STOCK || (p >= FOUND && p < TAB))
		return 0;
	for (f = FOUND; f < TAB; f++)
		if (fits(g.card[p][k], f, 1)) {
			lift(p, k);
			hurry = 0;
			fly(PX(pile_col(f)), TOPY, 180);
			sprite_off();
			move_cards(p, k, f);
			moved(p, f);
			return 1;
		}
	return 0;
}

static void down(int x, int y, int clicks)
{
	int k, p = hit(x, y, &k);

	if (p < 0)
		return;
	if (p == STOCK) {		/* a card turned over (it flies), or the pile again */
		undo_g = g;
		has_undo = 1;
		if (g.n[STOCK]) {
			int c = g.card[STOCK][--g.n[STOCK]];

			pluck(1200, 12, 110);
			pic_place();
			pic_pile(STOCK);
			keep_table();
			sprite_make(0, -1, c, 1);
			sp_x = PX(0), sp_y = TOPY, sp_on = 1;
			hurry = 0;
			fly(PX(1), TOPY, 90);
			sprite_off();
			g.card[WASTE][g.n[WASTE]++] = c;
			pic_pile(WASTE);
			pic_pile(STOCK);	/* (its ring, if that was the last) */
			dirty_pile(WASTE);
			dirty_pile(STOCK);
			send_dirty();
			return;
		} else if (g.n[WASTE]) {	/* (the pile over: a soft swish down) */
			struct nug_note n = { 900, 500, 70, 100, NUG_FADE };

			if (sound_on)
				nug_notes(&n, 1);
			while (g.n[WASTE])
				g.card[STOCK][g.n[STOCK]++] = g.card[WASTE][--g.n[WASTE]];
		}
		draw_pile(STOCK);
		draw_pile(WASTE);
		return;
	}
	if (k < 0 || (p >= TAB && k < g.up[p]))
		return;
	if (clicks == 2 && to_foundation(p, k))
		return;
	drag_p = p;
	drag_k = k;
	drag_dx = x - PX(pile_col(p));
	drag_dy = y - card_y(p, k);
	press_x = x, press_y = y;
	dragged = 0;
	lift(p, k);		/* (now, not at the first move: nothing seen changes) */
}

static void drag(int x, int y)
{
	int d;

	if (drag_p < 0)
		return;
	if (!sp_on)			/* (lifted at the press; again if an expose put them back) */
		lift(drag_p, drag_k);
	if (!dragged)			/* (moving: the mouse read here till it's let go, each
					 * blank's move drawn, the card the pointer meanwhile --
					 * through the desktop, a move each 2 blanks at best.
					 * Not at the press: a click's capture and its giving
					 * back lost a double-click's second press) */
		nug_capture(win, 1);
	dragged = 1;
	d = drop_at(x, y);
	if (d == drag_p || (d >= 0 && !fits(g.card[drag_p][drag_k], d, g.n[drag_p] - drag_k)))
		d = -1;
	if (d != lit_p) {		/* (over the pile it may go to: lit) */
		lit_off();
		if (d >= 0)
			lit_toggle(d);
		lit_p = d;
	}
	drag_x = x - drag_dx, drag_y = y - drag_dy;
	drag_due = 1;			/* (drawn when the events are all taken) */
}

/* the dragged cards drawn where they've got to, at the screen's blank */
static void drag_draw(void)
{
	drag_due = 0;
	if (!sp_on)
		return;
	sprite_to(drag_x, drag_y);
	if (nug_direct(win) && vblp)
		nug_blank();	/* (asleep: looked for in a loop, the processor was
				 * ours -- the desktop, woken, waited a slice, 100 ms) */
	send_dirty();
}

static void up(int x, int y)
{
	int s = drag_p, d;

	nug_capture(win, 0);		/* (the pointer back, where the card's let go) */
	drag_p = -1;
	if (s < 0)
		return;
	if (!sp_on)
		return;
	if (!dragged) {			/* (a click, not a drag: the cards where they lay,
					 * the picture as the table is) */
		sp_on = 0;
		return;
	}
	if (drag_due) {
		drag_due = 0;
		sprite_to(drag_x, drag_y);
	}
	lit_off();
	d = drop_at(x, y);
	if (d < 0 || d == s || !fits(g.card[s][drag_k], d, g.n[s] - drag_k)) {
		if (d != s)		/* (may not go there: two low notes) */
			no_sound();
		hurry = 0;		/* (back where they were) */
		send_dirty();
		fly(PX(pile_col(s)), card_y(s, drag_k), 150);
		sprite_off();
		pic_pile(s);
		dirty_pile(s);
		send_dirty();
		return;
	}
	sprite_off();
	move_cards(s, drag_k, d);
	moved(s, d);
}

/* a new deal: the table empty but the deck; then the cards fly out to
 * the columns, a round at a time, as they're dealt */
static void deal_show(void)
{
	int n[7], i, j;

	for (i = 0; i < 7; i++)
		n[i] = g.n[TAB + i], g.n[TAB + i] = 0;
	pic_place();
	pic_all();
	show(0, 0, ww, ph);
	draw_bar(1);
	for (i = 0; i < 7; i++)
		g.n[TAB + i] = n[i];
	keep_table();
	hurry = 0;
	for (j = 0; j < 7; j++)
		for (i = j; i < 7; i++) {
			int c = g.card[TAB + i][j], x = PX(i), y = card_y(TAB + i, j);

			if (!hurry) {	/* (face down, turned as it lands) */
				sprite_make(0, -1, c, 0);
				sp_x = PX(0), sp_y = TOPY, sp_on = 1;
				fly(x, y, 70);
				sp_on = 0;
			}
			draw_card(x, y, c, j == i, j > 0);	/* (landed: in the table too) */
			db_rows(tbl + y * PW, PW * 2, pic + y * PW, PW * 2, PW, y + chh > ph ? ph - y : chh);
			dirty(x, y, x + cw, y + chh);
		}
	pic_all();
	show(0, 0, ww, ph);
	hurry = 0;
}

/* ---- the app ---- */

/* ---- Settings: Table Pattern -- the desktop's patterns (Wallpaper's) to
 * pick the table's from: a click, and the table has it (and keeps it) ---- */

/* (the desktop's palette, as wallpaper.c has it) */
static const unsigned char tpats[][8] = {
	{ 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55 },
	{ 0x88, 0x22, 0x88, 0x22, 0x88, 0x22, 0x88, 0x22 },
	{ 0x77, 0xDD, 0x77, 0xDD, 0x77, 0xDD, 0x77, 0xDD },
	{ 0x80, 0x00, 0x08, 0x00, 0x80, 0x00, 0x08, 0x00 },
	{ 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
	{ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF },
	{ 0xFF, 0x00, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00 },
	{ 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88 },
	{ 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80 },
	{ 0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01 },
	{ 0x03, 0x06, 0x0C, 0x18, 0x30, 0x60, 0xC0, 0x81 },
	{ 0x81, 0x42, 0x24, 0x18, 0x18, 0x24, 0x42, 0x81 },
	{ 0xFF, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80 },
	{ 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
	{ 0xF0, 0xF0, 0xF0, 0xF0, 0x0F, 0x0F, 0x0F, 0x0F },
	{ 0xCC, 0xCC, 0x33, 0x33, 0xCC, 0xCC, 0x33, 0x33 },
	{ 0xFF, 0x80, 0x80, 0x80, 0xFF, 0x08, 0x08, 0x08 },
	{ 0x10, 0x28, 0x44, 0x82, 0x44, 0x28, 0x10, 0x00 },
	{ 0x3C, 0x42, 0x81, 0x81, 0x81, 0x81, 0x42, 0x3C },
	{ 0x00, 0x00, 0x18, 0x3C, 0x3C, 0x18, 0x00, 0x00 },
	{ 0x00, 0x81, 0x42, 0x24, 0x18, 0x00, 0x00, 0x00 },
	{ 0x00, 0x30, 0x48, 0x84, 0x03, 0x00, 0x00, 0x00 },
	{ 0xFF, 0xFF, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00 },
	{ 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC },
	{ 0xFE, 0xFE, 0xFE, 0xFE, 0xFE, 0xFE, 0xFE, 0x00 },
	{ 0x22, 0x00, 0x88, 0x00, 0x22, 0x00, 0x88, 0x00 },
	{ 0x66, 0xFF, 0xFF, 0x7E, 0x3C, 0x18, 0x00, 0x00 },
	{ 0x10, 0x10, 0xFE, 0x38, 0x6C, 0x00, 0x00, 0x00 },
	{ 0x00, 0x1C, 0x3E, 0x7F, 0x3E, 0x1C, 0x00, 0x00 },
	{ 0x18, 0x18, 0xFF, 0x18, 0x18, 0x18, 0x00, 0x00 },
	{ 0xF0, 0x88, 0x88, 0xF0, 0x0F, 0x11, 0x11, 0x0F },
	{ 0xAA, 0x00, 0xAA, 0x00, 0xAA, 0x00, 0xAA, 0x00 },
};
#define NTPAT	(int)(sizeof(tpats) / sizeof(tpats[0]))
#define TP_W	400
#define TP_H	124
#define TSW	20			/* (a swatch; apart by TSG; TSN a row) */
#define TSG	3
#define TSN	16
#define TSX	((TP_W - TSN * (TSW + TSG) + TSG) / 2)
#define TSY	30
#define TBW	80			/* (Done) */
#define TBH	20
#define TBX	(TP_W - 16 - TBW)
#define TBY	(TP_H - 30)
static int dlg, dlg_held;		/* (its window, 0 none; Done held down) */

static int tp_now(void)			/* (the table's, in the palette: -1 not) */
{
	int i;

	for (i = 0; i < NTPAT; i++)
		if (!memcmp(tpats[i], felt, 8))
			return i;
	return -1;
}

static void tp_swatch(int i)
{
	int x = TSX + (i % TSN) * (TSW + TSG), y = TSY + (i / TSN) * (TSW + TSG);
	int t = i == tp_now() ? NUG_BLACK : NUG_WHITE;	/* (the table's: outlined thick) */

	nug_fill(dlg, x - 2, y - 2, x + TSW + 2, y, t);
	nug_fill(dlg, x - 2, y + TSW, x + TSW + 2, y + TSW + 2, t);
	nug_fill(dlg, x - 2, y, x, y + TSW, t);
	nug_fill(dlg, x + TSW, y, x + TSW + 2, y + TSW, t);
	nug_fill_pat(dlg, x + 1, y + 1, x + TSW - 1, y + TSW - 1, tpats[i]);
	nug_frame(dlg, x, y, x + TSW, y + TSW);
}

static void tp_button(void)
{
	static const char *lab = "Done";
	int n = strlen(lab);

	nug_fill(dlg, TBX, TBY, TBX + TBW, TBY + TBH, dlg_held ? NUG_BLACK : NUG_WHITE);
	nug_frame(dlg, TBX, TBY, TBX + TBW, TBY + TBH);
	nug_frame(dlg, TBX - 2, TBY - 2, TBX + TBW + 2, TBY + TBH + 2);	/* (Return's) */
	nug_text(dlg, TBX + (TBW - nug_text_w(NUG_SYSTEM, lab, n)) / 2,
		 TBY + (TBH - nug_font_h(NUG_SYSTEM)) / 2, NUG_SYSTEM,
		 dlg_held ? NUG_TEXT_WHITE : NUG_TEXT_BLACK, lab, n);
}

static void tp_draw(void)
{
	static const char *say = "Select a pattern:";
	int i;

	nug_fill(dlg, 0, 0, TP_W, TP_H, NUG_WHITE);
	nug_text(dlg, TSX - 2, 8, NUG_SYSTEM, NUG_TEXT_BLACK, say, strlen(say));
	for (i = 0; i < NTPAT; i++)
		tp_swatch(i);
	tp_button();
}

static void tp_open(void)
{
	if (dlg)
		return;
	dlg = nug_window(TP_W, TP_H, NUG_REDRAWS, "Table Pattern");
	if (dlg < 0) {
		dlg = 0;
		return;
	}
	dlg_held = 0;			/* (drawn at its first expose, which comes as it
					 * opens: drawn here too, it was drawn twice, seen) */
}

static void tp_close(void)
{
	nug_close(dlg);
	dlg = 0;
}

static void tp_choose(int i)
{
	int was = tp_now();

	if (i == was)
		return;
	memcpy(felt, tpats[i], 8);
	if (was >= 0)
		tp_swatch(was);
	tp_swatch(i);
	pic_place();			/* (the table, in it now) */
	pic_all();
	show(0, 0, ww, ph);
	prefs_save();
}

static int tp_hit(int x, int y)		/* (the swatch at x, y; -1 none) */
{
	int c = (x - TSX) / (TSW + TSG), r = (y - TSY) / (TSW + TSG), i = r * TSN + c;

	if (x < TSX || y < TSY || (x - TSX) % (TSW + TSG) >= TSW || (y - TSY) % (TSW + TSG) >= TSW)
		return -1;
	return c < TSN && i < NTPAT ? i : -1;
}

static int in_done(int x, int y)
{
	return x >= TBX && x < TBX + TBW && y >= TBY && y < TBY + TBH;
}

static void tp_event(const struct nug_event *e)
{
	int i;

	switch (e->type) {
	case NUG_EXPOSE:
		nug_clip(dlg, e->x, e->y, e->x1, e->y1);
		tp_draw();
		nug_clip_off();
		break;
	case NUG_DOWN:
		if (in_done(e->x, e->y)) {
			dlg_held = 1;
			tp_button();
		} else if ((i = tp_hit(e->x, e->y)) >= 0)
			tp_choose(i);
		break;
	case NUG_UP:
		if (dlg_held) {
			dlg_held = 0;
			if (in_done(e->x, e->y))
				tp_close();
			else
				tp_button();
		}
		break;
	case NUG_KEY:
		for (i = 0; i < e->n; i++)
			if (e->key[i] == '\r' || e->key[i] == '\n' || e->key[i] == 033 ||
			    e->key[i] == 'W' - '@') {
				tp_close();
				return;
			}
		break;
	case NUG_CLOSED:
		tp_close();
		break;
	}
}

int main(void)
{
	int waits = 0;		/* (the looks for the lease, so far) */
	struct nug_event e;
	int i, s, z;

	if (nug_init() < 0)
		return 1;
	/* (the application menu's About) */
	nug_about("Solitaire\n"
		  "Klondike, dealt one card at a time.\n"
		  "Part of Nugget Linux.");
	fh = nug_font_h(NUG_SYSTEM);
	if (nug_screen_h < nug_screen_w / 2 + 40) {	/* (the Lisa: tall pixels) */
		chh = 42;
		dyd = 3;
		dyu = 10;
	}
	sw[SMALL] = 7, sh[SMALL] = chh > 50 ? 7 : 6;
	sw[BIG] = 14, sh[BIG] = chh > 50 ? 14 : 10;
	for (s = 0; s < 4; s++)
		for (z = 0; z < 2; z++)
			make_suit(s, z);
	ww = PX(7);
	tt = TOPY + chh + 10;
	wh = chh > 50 ? 300 : 266;
	if (wh > nug_screen_h - 52)	/* (the menu bar and its title: the Plus's) */
		wh = nug_screen_h - 52;
	bar = wh - BAR_H;
	ph = bar;
	pic = calloc(PW * PHM, 2);
	tbl = calloc(PW * PHM, 2);
	if (!pic || !tbl)
		return 1;
	if ((shc = malloc(16 * 4 * sizeof(*shc) * (size_t)chh)) != NULL)
		shc_rows = chh;		/* (a card's, now: made at the first press,
					 * the allocation was most of a frame) */
	cv = pic;
	font_load();
	clock_open();
	srand(time(NULL) ^ getpid());
	deal();
	/* (the menu bar's File: New Game, its N key) */
	nug_item_keys(NUG_FILE, "New Game", 'N', "N");
	nug_item(NUG_FILE, "-", 0, 0);
	/* (Settings: Sound, checked while on) */
	prefs_load();
	{
		int m = nug_menu("Settings");

		nug_item(m, "Sound", M_SOUND, 0);
		nug_item(m, "Table Pattern...", M_PATTERN, 0);
	}
	nug_item_check(M_SOUND, sound_on);
	/* (the Help menu: a quick guide, in a window the SDK keeps) */
	nug_help("Solitaire",
		 "Solitaire\n"
		 "Build the four foundations (top right) up by suit, from Ace\n"
		 "to King. In the seven columns, cards go down in rank, red on\n"
		 "black and black on red. An empty column takes a King.\n"
		 "\n"
		 "Drag a card (and those on it) to move it. Click the deck (top\n"
		 "left) to turn a card over; once it's used up, click it again\n"
		 "to turn the pile back over. Double-click a card to send it to\n"
		 "its foundation.\n"
		 "\n"
		 "Spades and clubs are solid; hearts and diamonds are outlined.\n"
		 "Command-Z undoes the last move. N deals again. Settings:\n"
		 "Sound turns the sounds on or off.");
	if ((win = nug_window(ww, wh, NUG_REDRAWS | NUG_DIRECT, "Solitaire")) < 0)
		return 1;
	for (;;) {
		/* (till the window's on the screen itself -- the desktop's lease,
		 * a moment after it opens -- a look each 100 ms, a few seconds:
		 * the picture made for where it is then, idle; made at the first
		 * click instead, the deck's first card waited for the whole
		 * table) */
		int px, py;
		/* (a card pressed, not yet moved: the pointer watched each blank,
		 * the kernel's -- the drag begun as it moves, not when the
		 * desktop's word of it comes, a move each few blanks and a
		 * moment late, the card lifted and still meanwhile) */
		int watch = drag_p >= 0 && !dragged && sp_on && vblp && nug_pointer(win, &px, &py);
		int r;

		if (!tbl_ok && !sp_on && !drag_due && O != 1 && drag_p < 0)
			keep_table();	/* (idle: the table kept, for the next card lifted) */
		r = next_event(&e, drag_due || watch ? 0 : !nug_direct(win) && waits < 40 ? 100 : -1);

		if (r < 0)
			break;
		if (r > 0 && dlg && e.win == dlg) {	/* (Table Pattern's) */
			tp_event(&e);
			continue;
		}
		if (r == 0) {		/* (the events all taken: the drag drawn) */
			if (drag_due)
				drag_draw();
			else if (watch) {
				if (nug_pointer(win, &px, &py) && (px != press_x || py != press_y))
					drag(px, py);
				else
					nug_blank();
			}
			else if (!sp_on) {
				waits++;
				if (pic_moved())
					pic_place();
			}
			continue;
		}
		switch (e.type) {
		case NUG_DOWN:
			if (e.y >= bar && e.x >= ww - GAPX - BTNW) {
				held = 1;
				draw_button();
			} else
				down(e.x, e.y, e.clicks);
			break;
		case NUG_DRAG:
			drag(e.x, e.y);
			break;
		case NUG_UP:
			if (held) {
				held = 0;
				draw_button();
				if (e.y >= bar && e.x >= ww - GAPX - BTNW) {
					deal();
					deal_sound();
					deal_show();
				}
			} else
				up(e.x, e.y);
			break;
		case NUG_KEY:
			for (i = 0; i < e.n; i++) {
				char c = e.key[i];

				if (c == 033 && i + 2 < e.n && e.key[i + 1] == '[')
					i += 2;
				else if (c == 'n' || c == 'N' || c == 'N' - '@') {
					deal();
					deal_sound();
					deal_show();
				} else if (c == 'Z' - '@' && has_undo) {
					g = undo_g;
					has_undo = 0;
					pic_place();
					pic_all();
					show(0, 0, ww, ph);
					draw_bar(0);
				} else if (c == 'Q' - '@' || c == 'W' - '@')
					return 0;
			}
			break;
		case NUG_EXPOSE:
			if (sp_on && !pic_moved()) {
				/* (a drag on -- the pointer hidden or put back as the
				 * mouse goes to us and back: the picture as it is, the
				 * cards where they've got to, in that part. Made again
				 * from the piles, the dragged ones went back in it, and
				 * outside the part, on the screen, stayed where they were) */
				nug_clip(win, e.x, e.y, e.x1, e.y1);
				show(e.x, e.y, e.x1, e.y1);
				draw_bar(1);
				nug_clip_off();
				break;
			}
			if (sp_on) {		/* (the window moved: the drag given up, all drawn) */
				sp_on = 0, drag_p = -1, drag_due = 0, nug_capture(win, 0);
				lit_p = -1;
				draw_all();
				break;
			}
			if (O != 1 && !pic_moved()) {
				/* (another window moved off part of ours: the picture's
				 * as the table is -- that part sent from it, not all of
				 * it made again first, the felt and every card, at each
				 * step of a window dragged across: the machine all ours
				 * meanwhile, the pointer stuck) */
				nug_clip(win, e.x, e.y, e.x1, e.y1);
				show(e.x, e.y, e.x1, e.y1);
				if (e.y1 > bar)
					draw_bar(1);
				nug_clip_off();
				break;
			}
			lit_p = -1;
			nug_clip(win, e.x, e.y, e.x1, e.y1);
			draw_all();
			nug_clip_off();
			break;
		case NUG_MENU:
			if (e.x == M_PATTERN)
				tp_open();
			if (e.x == M_SOUND) {
				sound_on = !sound_on;
				if (!sound_on)
					nug_sound_stop();
				nug_item_check(M_SOUND, sound_on);
				prefs_save();
			}
			break;
		case NUG_CLOSED:
			return 0;
		}
	}
	return 0;
}
