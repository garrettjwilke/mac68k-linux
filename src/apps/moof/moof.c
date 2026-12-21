/*
 * Legend of Moof: an action dungeon for the desktop (nugapp.h), on the
 * Plus. Moof, the famous dog wizard, is held at the bottom of Dark Lord
 * Klank's dungeon, ten floors down, and the Minions of Eep -- Klank's cult,
 * every creature in it -- are all the way between. Each floor is made new:
 * rooms on a grid, a doorway to each room beside it.
 *
 * Played as the old adventure games were: the hero walks the room freely,
 * swings a sword at what comes (Space), shoots the bow once it's found
 * (X), drinks a potion (P). A room's doors shut while Minions are in it
 * and open when they're gone; a locked door takes a key; the stairs go
 * down. Hearts are health. Pots break, chests open, the things dropped
 * are taken by walking over them. Klank waits on the tenth floor; beat
 * him and Moof is free.
 *
 *   arrows or W A S D: walk (Shift: run)   Space or Z: the sword
 *   X: the bow                       P: a potion
 *   Esc: pause (and quit)            Command-Q: quit
 *
 * The art: the hero, the rat, the slime, the bat, the walls and the things
 * are a CC0 dungeon pack, the other Minions Small Strangers (its license:
 * in a game, no credit asked), Moof, the heart container and Klank drawn
 * for the game (moof_art.h, mkmoofart.py). Each picture is 4 shades at
 * the art's own size (a tile 16 x 16), scaled as the game starts: 2 x 2
 * (a tile 32 x 32), its gray shades dither patterns. (The code can draw
 * for the Lisa's tall pixels too -- a tile 32 x 22 -- but the game doesn't
 * fit the Lisa's memory with the desktop up.)
 *
 * Full screen (the desktop lends it, nug_fullscreen). The room's picture
 * without the creatures is kept (bg), the screen's as it's made (work); a
 * frame puts back the room where things were and are, draws them there,
 * and copies those rectangles to the screen: only what changed is drawn,
 * and never half drawn. The game's clock steps 50 times a second.
 */
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sched.h>
#include <linux/input.h>
#include <linux/fb.h>
#include "nugapp.h"
#include "moof_art.h"
#include "font6x13.h"	/* (the desktop's terminal font: the HUD's, the screens') */

#define RW	15		/* a room: tiles across, down (its walls in it) */
#define RH	9
#define FW	5		/* a floor: rooms across, down */
#define FH	5
#define NFLOOR	10
#define STEP	20		/* ms: the game's clock, 50 a second */
#define MAXE	40		/* things in a room at once */
#define SUB	16		/* positions: a sixteenth of the art's pixel */

static int sx = 2;		/* the art's pixel on the screen: 2 across */
static int syn = 32;		/* (and a tile's 16 rows: 32 on the Plus, 22 on the Lisa) */
#define SYP(v)	((v) * syn >> 4)
/* the pictures kept (bg, work): the play's part of the screen -- all of
 * the Plus's, the Lisa's middle (its memory is short) */
static int scr_w, scr_h, stride;
static unsigned char *org;	/* (their corner on the screen itself) */
static int rs_w, rs_h, rs_stride;
static int ox0, oy0;		/* the room's corner on the screen */
static int hud_h;
static unsigned char *scr, *bg, *work;
static int fbfd = -1, kfd = -1, grabbed;
static unsigned char held[KEY_MAX / 8 + 1];
#define HELD(k)	(held[(k) >> 3] & (1 << ((k) & 7)))

static long now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* moofblit.S */
void lq_rows(unsigned char *d, const unsigned char *v, const unsigned char *m, long wb, long rows, long stride);
void lq_copy(unsigned char *to, const unsigned char *from, long words, long rows, long tstride, long fstride);

/* ---- the pictures, scaled ---- */

/* a frame as the screen has it: its rows' bytes (wb a row), ink (1 black)
 * then mask (1 drawn); each flipped across, too, made when first wanted */
struct sf {
	short wb, h, ox, oy;	/* (ox, oy: on the screen, from its tile) */
	unsigned char *bits;
};
/* where each frame's made bytes are (in words from the pool's start, + 1;
 * 0 not made), and its copies shifted right 2, 4, 6 (a byte more a row,
 * in the shifted pool) -- kept small: the Lisa's memory */
static unsigned short (*sfo)[2][4];	/* ([QA_NFRAMES], allocated: in the program's data
					 * it took its block past 32 KB) */
/*
 * Their bytes: from one pool, taken once (a malloc each, on a machine
 * without an MMU, was a page each from the kernel -- they ran out, and
 * each frame tried again). Full: emptied, and made again as they're
 * wanted; emptied too on each new floor (the last one's monsters).
 */
#define POOL	(syn == 32 ? 72 * 1024L : 24 * 1024L)
#define SPOOL	(syn == 32 ? 72 * 1024L : 10 * 1024L)	/* (the shifted copies': apart) */
static unsigned char *pool, *spool;
static long spool_used;
static long pool_used;

static void sf_flush(void)
{
	memset(sfo, 0, QA_NFRAMES * sizeof(*sfo));
	pool_used = spool_used = 0;
}

/* frame n's size and place on the screen, made or not */
static void sf_geo(int n, int flip, struct sf *s)
{
	const struct qa_frame *f = &qa_frame[n];

	s->wb = (f->w * sx + 7) >> 3;
	s->h = SYP(f->h);
	s->ox = (flip ? 16 - f->ox - f->w : f->ox) * sx;
	s->oy = SYP(f->oy);
	s->bits = sfo[n][flip][0] ? pool + 2L * (sfo[n][flip][0] - 1) : NULL;
}

/* the shifted copies, all gone (made again from the frames: quickly) */
static void sf_unshift(void)
{
	int n;

	for (n = 0; n < QA_NFRAMES; n++)
		sfo[n][0][1] = sfo[n][0][2] = sfo[n][0][3] = sfo[n][1][1] = sfo[n][1][2] = sfo[n][1][3] = 0;
	spool_used = 0;
}

/* the shades as dithers: [shade][row of the pixel's block] -- its sx bits */
static unsigned char dith[4][2];

static void make_dith(void)
{
	if (sx == 2) {
		static const unsigned char d[4][2] = { { 0, 0 }, { 2, 0 }, { 2, 1 }, { 3, 3 } };

		memcpy(dith, d, sizeof(d));
	} else {
		static const unsigned char d[4][2] = { { 0, 0 }, { 2, 0 }, { 5, 2 }, { 7, 7 } };

		memcpy(dith, d, sizeof(d));
	}
}

static int px_shade(const struct qa_frame *f, int x, int y, int *on)
{
	const unsigned char *p = qa_pix + f->off;
	int bw = (f->w + 3) >> 2, mw = (f->w + 7) >> 3;

	*on = (p[f->h * bw + y * mw + (x >> 3)] >> (7 - (x & 7))) & 1;
	return (p[y * bw + (x >> 2)] >> (6 - 2 * (x & 3))) & 3;
}

static struct sf sf_now;		/* (sf_get's answer: till the next) */

static const struct sf *sf_get(int n, int flip)
{
	const struct qa_frame *f = &qa_frame[n];
	struct sf *s = &sf_now;
	const unsigned char *p = qa_pix + f->off;
	int x, y, i, bw = (f->w + 3) >> 2, mw = (f->w + 7) >> 3;
	long need;

	sf_geo(n, flip, s);
	if (s->bits)
		return s;
	need = (2L * s->wb * s->h + 1) & ~1L;
	if (pool_used + need > POOL)		/* (full: all made again, as wanted) */
		sf_flush();
	s->bits = pool + pool_used;
	sfo[n][flip][0] = pool_used / 2 + 1;
	pool_used += need;
	memset(s->bits, 0, need);
	if (sx == 2 && syn == 32 && (!flip || !(f->w & 3))) {
		/* (the Plus: twice the art each way -- a byte of its 4 shades
		 * makes a byte of each row, by a table: not a pixel at a time,
		 * the rooms' monsters a second or more each door) */
		static unsigned char ink2[2][256], msk2[16], rev2[256], rev4[16], made;
		int j;

		if (!made) {
			int b, k;

			for (b = 0; b < 256; b++) {
				for (j = 0; j < 2; j++) {
					unsigned char o = 0;

					for (k = 0; k < 4; k++)
						o |= (dith[(b >> (6 - 2 * k)) & 3][j] & 3) << (6 - 2 * k);
					ink2[j][b] = o;
				}
				rev2[b] = (b >> 6 & 3) | (b >> 2 & 0x0c) | (b << 2 & 0x30) | (b << 6 & 0xc0);
			}
			for (b = 0; b < 16; b++) {
				for (k = 0, msk2[b] = 0; k < 4; k++)
					if (b & 8 >> k)
						msk2[b] |= 0xc0 >> (2 * k);
				rev4[b] = (b >> 3 & 1) | (b >> 1 & 2) | (b << 1 & 4) | (b << 3 & 8);
			}
			made = 1;
		}
		for (y = 0; y < f->h; y++)
			for (j = 0; j < 2; j++) {
				unsigned char *v = s->bits + (2 * y + j) * s->wb, *m = v + s->wb * s->h;

				for (i = 0; i < bw; i++) {
					int si = flip ? bw - 1 - i : i, b = p[y * bw + si],
					    mn = (p[f->h * bw + y * mw + (si >> 1)] >> (si & 1 ? 0 : 4)) & 15;

					if (flip)
						b = rev2[b], mn = rev4[mn];
					m[i] = msk2[mn];
					v[i] = ink2[j][b] & m[i];
				}
			}
		return s;
	}
	{
		unsigned char sh[48], on[48];
		int ro, last = -1;

		for (ro = 0; ro < s->h; ro++) {		/* (each row of it: the art's row there) */
			unsigned char *v = s->bits + ro * s->wb, *m = v + s->wb * s->h;
			int X = 0, j = ro & 1;

			y = (ro << 4) / syn;
			if (y != last)
				for (x = 0, last = y; x < f->w; x++) {	/* (its shades, its mask) */
					int sxx = flip ? f->w - 1 - x : x;

					sh[x] = (p[y * bw + (sxx >> 2)] >> (6 - 2 * (sxx & 3))) & 3;
					on[x] = (p[f->h * bw + y * mw + (sxx >> 3)] >> (7 - (sxx & 7))) & 1;
				}
			for (x = 0; x < f->w; x++, X += sx) {
				unsigned int d;

				if (!on[x])
					continue;
				d = dith[sh[x]][j];
				for (i = 0; i < sx; i++) {
					int b = X + i;

					m[b >> 3] |= 0x80 >> (b & 7);
					if (d >> (sx - 1 - i) & 1)
						v[b >> 3] |= 0x80 >> (b & 7);
				}
			}
		}
	}
	return s;
}

/* frame n drawn in buf at screen pixel x, y (its tile's corner): how =
 * 0 as it is, 1 all black (a creature hit) */
/* frame f's rows shifted right k * 2 (k 1..3): ink then mask, wb + 1 a row */
static unsigned char *sf_shifted(int fr, int flip, const struct sf *s, int k)
{
	int r, i, n = s->wb + 1;
	long need = (2L * n * s->h + 1) & ~1L;
	unsigned char *p;

	if (sfo[fr][flip][k])
		return spool + 2L * (sfo[fr][flip][k] - 1);
	if (spool_used + need > SPOOL)
		sf_unshift();
	if (need > SPOOL)
		return NULL;
	p = spool + spool_used;
	sfo[fr][flip][k] = spool_used / 2 + 1;
	spool_used += need;
	for (r = 0; r < 2 * s->h; r++) {
		const unsigned char *a = s->bits + r * s->wb;
		unsigned char *d = p + r * n, c = 0;

		for (i = 0; i < s->wb; i++) {
			d[i] = c | a[i] >> (2 * k);
			c = a[i] << (8 - 2 * k);
		}
		d[i] = c;
	}
	return p;
}

/* frame n drawn in buf at screen pixel x (made even), y (its tile's
 * corner): how 1, all black (a creature hit). Bytes, not shifted here: a
 * copy of the frame shifted for each of the 4 even places in a byte */
static void blit(unsigned char *buf, int n, int flip, int x, int y, int how)
{
	struct sf sc, *s = &sc;
	const unsigned char *v, *m;
	unsigned char *row;
	int r, i, wb, k, bx;

	if (!sf_get(n, flip))
		return;
	sc = sf_now;
	x = (x + s->ox) & ~1;
	y += s->oy;
	k = (x & 7) >> 1;
	bx = x >> 3;
	wb = s->wb;
	v = s->bits;
	if (k && (v = sf_shifted(n, flip, s, k)) != NULL)
		wb++;
	else
		v = s->bits;
	m = v + wb * s->h;
	if (how)
		v = m;
	{	/* (its rows on the screen's: moofblit.S's, across them all) */
		int r0 = y < 0 ? -y : 0, r1 = y + s->h > scr_h ? scr_h - y : s->h;

		if (r0 >= r1)
			return;
		v += (long)r0 * wb, m += (long)r0 * wb;
		row = buf + (long)(y + r0) * stride + bx;
		if (bx >= 0 && bx + wb <= stride) {
			lq_rows(row, v, m, wb, r1 - r0, stride);
			return;
		}
		for (r = r0; r < r1; r++, row += stride, v += wb, m += wb)
			for (i = 0; i < wb; i++)
				if (bx + i >= 0 && bx + i < stride)
					row[i] = (row[i] & ~m[i]) | v[i];
	}
}

/* the rectangle frame n covers drawn at x, y: bytes x0..x1, rows y0..y1 */
struct rect {
	short x0, y0, x1, y1;
};

static void frame_rect(int n, int flip, int x, int y, struct rect *r)
{
	struct sf g, *s = &g;

	sf_geo(n, flip, s);
	x += s->ox;
	y += s->oy;
	x &= ~1;
	r->x0 = x >> 3;
	r->x1 = r->x0 + s->wb + 1;
	r->y0 = y;
	r->y1 = y + s->h;
	if (r->x0 < 0)
		r->x0 = 0;
	if (r->x1 > stride)
		r->x1 = stride;
	if (r->y0 < 0)
		r->y0 = 0;
	if (r->y1 > scr_h)
		r->y1 = scr_h;
}

/* ---- text: the 6 x 13 font, black, on white ---- */

static void ptext(unsigned char *p, int x, int y, const char *s)
{
	for (; *s && x + 6 <= scr_w; s++, x += 6) {
		const unsigned char *gl = font6x13 + 13 * (*s < 32 || *s > 126 ? 0 : *s - 32);
		unsigned char *q = p + y * stride + (x >> 3);
		int r;

		for (r = 0; r < 13; r++, q += stride) {
			unsigned v = (unsigned)(gl[r] & 0xfc) << 8 >> (x & 7);

			q[0] |= v >> 8;
			if ((x >> 3) + 1 < stride)
				q[1] |= v;
		}
	}
}

/* (big: each of the font's pixels k across, k2 down) */
static void ptext_big(unsigned char *p, int x, int y, const char *s, int k, int k2)
{
	int r, c, i, j;

	for (; *s; s++, x += 6 * k) {
		const unsigned char *gl = font6x13 + 13 * (*s < 32 || *s > 126 ? 0 : *s - 32);

		for (r = 0; r < 13; r++)
			for (c = 0; c < 6; c++)
				if (gl[r] & 0x80 >> c)
					for (j = 0; j < k2; j++)
						for (i = 0; i < k; i++) {
							int xx = x + c * k + i, yy = y + r * k2 + j;

							if (xx >= 0 && xx < scr_w && yy >= 0 && yy < scr_h)
								p[yy * stride + (xx >> 3)] |= 0x80 >> (xx & 7);
						}
	}
}

static void pclear(unsigned char *p, int y0, int y1)
{
	memset(p + y0 * stride, 0, (y1 - y0) * stride);
}

static void ptext_c(unsigned char *p, int y, const char *s)
{
	ptext(p, (scr_w - 6 * (int)strlen(s)) / 2, y, s);
}

/* ---- the dirty rectangles: the room put back there, the things drawn,
 * then to the screen ---- */

#define NDIRTY	96
static struct rect dirty[NDIRTY];
static int ndirty, all_dirty;

static void mark(const struct rect *r0)
{
	struct rect rr = *r0, *r = &rr;

	r->x0 &= ~1;			/* (on words: copied a word at a time) */
	r->x1 = (r->x1 + 1) & ~1;
	if (r->x1 > stride)
		r->x1 = stride;
	if (r->x1 <= r->x0 || r->y1 <= r->y0)
		return;
	if (ndirty == NDIRTY) {
		all_dirty = 1;
		return;
	}
	dirty[ndirty++] = *r;
}

/* (where a thing was and is: one rectangle if they meet, else two) */
static void mark2(const struct rect *a, int a_on, const struct rect *b)
{
	if (a_on && a->x0 < b->x1 && b->x0 < a->x1 && a->y0 < b->y1 && b->y0 < a->y1) {
		struct rect u;

		u.x0 = a->x0 < b->x0 ? a->x0 : b->x0;
		u.y0 = a->y0 < b->y0 ? a->y0 : b->y0;
		u.x1 = a->x1 > b->x1 ? a->x1 : b->x1;
		u.y1 = a->y1 > b->y1 ? a->y1 : b->y1;
		mark(&u);
		return;
	}
	if (a_on)
		mark(a);
	mark(b);
}

static void mark_px(int x0, int y0, int x1, int y1)	/* (pixels: x1, y1 past) */
{
	struct rect r;

	r.x0 = x0 < 0 ? 0 : x0 >> 3;
	r.x1 = x1 > scr_w ? stride : (x1 + 7) >> 3;
	r.y0 = y0 < 0 ? 0 : y0;
	r.y1 = y1 > scr_h ? scr_h : y1;
	mark(&r);
}

static void copy_rect(unsigned char *to, const unsigned char *from, const struct rect *r)
{
	long o = (long)r->y0 * stride + r->x0;	/* (on words: moofblit.S's, a word at a time) */

	lq_copy(to + o, from + o, (r->x1 - r->x0) >> 1, r->y1 - r->y0, stride, stride);
}

/* work's rectangle r onto the screen itself */
static void to_screen(const struct rect *r)
{
	lq_copy(org + (long)r->y0 * rs_stride + r->x0, work + (long)r->y0 * stride + r->x0,
		(r->x1 - r->x0) >> 1, r->y1 - r->y0, rs_stride, stride);
}

static int overlaps(const struct rect *a, const struct rect *b)
{
	return a->x0 < b->x1 && b->x0 < a->x1 && a->y0 < b->y1 && b->y0 < a->y1;
}

/* ---- the game's things ---- */

enum { K_NONE, K_MON, K_SHOT, K_ITEM, K_FX };	/* what a thing is */
enum {					/* items */
	I_HEART, I_HALF, I_GEM, I_COINS, I_KEY, I_POTION, I_ARROWS, I_BIGHEART, I_BOW, I_MOOF, I_CHEST
};
enum { D_DOWN, D_UP, D_LEFT, D_RIGHT };
static const signed char ddx[4] = { 0, 0, -1, 1 }, ddy[4] = { 1, -1, 0, 0 };

/* monsters: how each looks and acts */
enum { A_WANDER, A_CHASE, A_HOP, A_FLY, A_CHARGE, A_SHOOT, A_GHOST, A_BOSS };
enum { L_SS, L_RAT, L_SLIME, L_BAT };	/* (the art's layout: Small Strangers' 6, or rows A B) */
struct mkind {
	const char *name;
	short f0, layout, hp, speed, dmg, ai, shot;	/* (speed: SUBs a step) */
};
static const struct mkind mk[] = {
	{ "rat", F_RATIA0, L_RAT, 2, 18, 1, A_CHARGE, 0 },
	{ "slime", F_SLIMEIA0, L_SLIME, 2, 14, 1, A_HOP, 0 },
	{ "bat", F_BATIA0, L_BAT, 1, 20, 1, A_FLY, 0 },
	{ "miretoad", F_MIRETOAD0, L_SS, 3, 16, 1, A_HOP, 0 },
	{ "bristleback", F_BRISTLEBACK0, L_SS, 3, 18, 2, A_CHARGE, 0 },
	{ "sporecap", F_SPORECAP0, L_SS, 3, 8, 1, A_SHOOT, F_ORB0 },
	{ "shaleclaw", F_SHALECLAW0, L_SS, 4, 14, 2, A_CHASE, 0 },
	{ "cinderbat", F_CINDERBAT0, L_SS, 2, 24, 2, A_FLY, 0 },
	{ "coilroot", F_COILROOT0, L_SS, 4, 0, 2, A_SHOOT, F_BONE0 },
	{ "hollowhelm", F_HOLLOWHELM0, L_SS, 7, 10, 2, A_CHASE, 0 },
	{ "cowlwisp", F_COWLWISP0, L_SS, 3, 10, 2, A_GHOST, 0 },
	{ "kilnkin", F_KILNKIN0, L_SS, 4, 10, 2, A_SHOOT, F_FIRE0 },
	{ "wickwing", F_WICKWING0, L_SS, 3, 26, 2, A_FLY, 0 },
	{ "reedmaw", F_REEDMAW0, L_SS, 5, 12, 3, A_SHOOT, F_AXE0 },
	{ "mossbell", F_MOSSBELL0, L_SS, 5, 16, 2, A_HOP, 0 },
	{ "Klank", F_KLANK0, L_SS, 24, 12, 3, A_BOSS, F_FIRE0 },
};
#define M_KLANK	15
/* each floor's monsters (indexes in mk) */
static const signed char floor_mons[NFLOOR][4] = {
	{ 0, 1, -1 }, { 0, 1, 2, -1 }, { 2, 3, 4, -1 }, { 3, 5, 6, -1 }, { 6, 7, 8, -1 },
	{ 9, 10, 11, -1 }, { 11, 12, 4, -1 }, { 13, 9, 8, -1 }, { 14, 13, 10, 12 }, { 12, 14, 7, -1 },
};

struct ent {
	short kind, sub;	/* K_..., and which (a monster's mk, an item's I_...) */
	long x, y;		/* (SUBs: its tile's corner) */
	long ox, oy;		/* (and a step ago: drawn between) */
	short vx, vy;		/* (SUBs a step) */
	short dir, hp, t, state, hurt, kt;	/* (t: its clock; kt: knocked back) */
	short kx, ky;
	short frame, flip, how;	/* as drawn now */
	short px, py;		/* (and where: the screen's pixel) */
	struct rect was;	/* where it was drawn (the screen's) */
	short drawn;
};
static struct ent ent[MAXE];

/* the hero */
static long hx, hy, ohx, ohy;		/* (and a step ago) */
static int hdir = D_DOWN, hp, hpmax, hurt_t, kb_t, kbx, kby, atk_t, shoot_t, dead_t, walk_t;
static int keys, gems, arrows, potions, has_bow, floor_no, won;
static int tries;		/* (falls left before the game's over: three) */
static struct ent hero;		/* (as drawn: its frame, its rect) */
static struct ent sword;
static int hero_is_a_left = 0;	/* (the art's row A faces right) */

/* ---- the floor ---- */

enum { T_FLOOR, T_FLOORX, T_WALL, T_DOOR, T_STAIRS, T_POT, T_ROCK, T_BLOCK, T_CHEST, T_OPEN, T_TORCH };
struct room {
	unsigned char t[RH][RW];	/* T_... */
	unsigned char doors, locked, here, seen, cleared, type, reward, nmon;
	signed char mon[8];		/* the monsters it has, till they're gone */
};
enum { R_PLAIN, R_START, R_STAIRS, R_BOSS };
static struct room rooms[FH][FW];
static int rx, ry;			/* the room we're in */
static struct room *R;
static int shut;			/* its doors shut till its monsters are gone */
static int stairs_x, stairs_y;

static int vbl_ok = 1;		/* (FBIO_WAITFORVSYNC: the Plus has it) */
/* (the Plus's blanks' count, read where the kernel keeps it -- no MMU:
 * the next blank waited for by looking at it, no system call, no sleep --
 * a trip through the scheduler, tens of thousands of cycles) */
#define MACPLUSFB_VBLADDR	_IOR('F', 0x95, unsigned long)
static volatile unsigned long *vblp;
static int demo;		/* (a test's: /tmp/mooftest, the floor in /tmp/mooffloor) */

static int rnd(int n)
{
	return n > 0 ? rand() % n : 0;
}

/* the doorway's tile on each side: down, up, left, right */
static const signed char door_tx[4] = { RW / 2, RW / 2, 0, RW - 1 }, door_ty[4] = { RH - 1, 0, RH / 2, RH / 2 };

static int solid_t(int t)
{
	return t == T_WALL || t == T_POT || t == T_ROCK || t == T_BLOCK || t == T_CHEST || t == T_OPEN ||
	       t == T_TORCH;
}

static void room_layout(struct room *r, int depth)
{
	static const char *const pat[] = {	/* (the room inside its walls, 13 x 7) */
		".............",
		"..#.......#..",
		".............",
		"......#......",
		".............",
		"..#.......#..",
		".............",

		".............",
		"...pp...pp...",
		"...p.....p...",
		".............",
		"...p.....p...",
		"...pp...pp...",
		".............",

		".............",
		".r.........r.",
		"....#####....",
		"....#...#....",
		"....##.##....",	/* (a way in: the stairs, a chest, go in the middle) */
		".r.........r.",
		".............",

		"pp.........pp",
		"p...........p",
		".............",
		".............",
		".............",
		"p...........p",
		"pp.........pp",

		".............",
		"..##.....##..",
		"..##.....##..",
		".............",
		"..##.....##..",
		"..##.....##..",
		".............",

		".............",
		".............",
		"..r..p.p..r..",
		".............",
		"..r..p.p..r..",
		".............",
		".............",
	};
	int k = rnd(6), x, y;

	(void)depth;
	for (y = 0; y < RH; y++)
		for (x = 0; x < RW; x++) {
			int t = T_FLOOR;

			if (x == 0 || y == 0 || x == RW - 1 || y == RH - 1)
				t = T_WALL;
			else {
				char c = pat[k * 7 + y - 1][x - 1];

				t = c == '#' ? T_BLOCK : c == 'p' ? T_POT : c == 'r' ? T_ROCK : T_FLOOR;
				if (t == T_FLOOR && !rnd(14))
					t = T_FLOORX;
			}
			r->t[y][x] = t;
		}
	if (r->type == R_START || r->type == R_BOSS)	/* (the first room, Klank's: clear) */
		for (y = 1; y < RH - 1; y++)
			for (x = 1; x < RW - 1; x++)
				if (r->t[y][x] != T_FLOORX)
					r->t[y][x] = T_FLOOR;
	r->t[1][1] = r->t[1][RW - 2] = T_TORCH;		/* (braziers in the top corners) */
	for (k = 0; k < 4; k++)		/* the doorways, and the way in from them kept clear */
		if (r->doors & 1 << k) {
			int tx = door_tx[k], ty = door_ty[k];

			r->t[ty][tx] = T_DOOR;
			for (y = 1; y < RH - 1; y++)
				for (x = 1; x < RW - 1; x++)
					if ((k < 2 && x == tx && (k == 1 ? y < 3 : y > RH - 4)) ||
					    (k >= 2 && y == ty && (k == 2 ? x < 3 : x > RW - 4)))
						r->t[y][x] = T_FLOOR;
		}
}

static void make_floor(int fl)
{
	int x, y, n, k, want = 6 + fl / 2 + rnd(3), far = 0, fx = 2, fy = 4;
	static signed char dist[FH][FW];

	memset(rooms, 0, sizeof(rooms));
	memset(dist, -1, sizeof(dist));
	rooms[FH - 1][FW / 2].here = 1;
	dist[FH - 1][FW / 2] = 0;
	for (n = 1; n < want;) {		/* (grown from the first: a room beside one) */
		int dx, dy, d = rnd(4);

		x = rnd(FW), y = rnd(FH);
		if (!rooms[y][x].here)
			continue;
		dx = ddx[d], dy = ddy[d];
		if (x + dx < 0 || x + dx >= FW || y + dy < 0 || y + dy >= FH || rooms[y + dy][x + dx].here)
			continue;
		rooms[y + dy][x + dx].here = 1;
		rooms[y][x].doors |= 1 << d;
		rooms[y + dy][x + dx].doors |= 1 << (d ^ 1);
		dist[y + dy][x + dx] = dist[y][x] + 1;
		n++;
	}
	for (y = 0; y < FH; y++)		/* the farthest: the stairs (Klank's room, last) */
		for (x = 0; x < FW; x++)
			if (rooms[y][x].here && dist[y][x] > far)
				far = dist[y][x], fx = x, fy = y;
	rooms[FH - 1][FW / 2].type = R_START;
	rooms[fy][fx].type = fl == NFLOOR - 1 ? R_BOSS : R_STAIRS;
	/* (its way in locked, on floors past the first: a key in a chest
	 * elsewhere -- a room's, once it's cleared) */
	k = 0;
	if (fl > 0)
		for (n = 0; n < 4; n++)
			if (rooms[fy][fx].doors & 1 << n) {
				rooms[fy][fx].locked |= 1 << n;
				rooms[fy + ddy[n]][fx + ddx[n]].locked |= 1 << (n ^ 1);
				k = 1;
			}
	for (y = 0; y < FH; y++)
		for (x = 0; x < FW; x++) {
			struct room *r = &rooms[y][x];
			const signed char *fm = floor_mons[fl];
			int nk = 0, m;

			if (!r->here)
				continue;
			while (nk < 4 && fm[nk] >= 0)
				nk++;
			if (r->type == R_PLAIN || (demo && r->type == R_START)) {
				r->nmon = 2 + rnd(2) + fl / 3;
				if (r->nmon > 7)
					r->nmon = 7;
				for (m = 0; m < r->nmon; m++)
					r->mon[m] = fm[rnd(nk)];
			} else if (r->type == R_BOSS) {
				r->nmon = 1;
				r->mon[0] = M_KLANK;
			}
			room_layout(r, fl);
			if (r->type == R_STAIRS)
				r->t[RH / 2][RW / 2] = T_STAIRS;
		}
	/* rewards, in plain rooms' chests (each when its room's cleared): the
	 * key, the bow (the second floor), a heart container (every other),
	 * a potion */
	{
		int want_r[3], nr = 0, tries;

		if (k)
			want_r[nr++] = I_KEY;
		if (fl == 1)
			want_r[nr++] = I_BOW;
		if (fl & 1)
			want_r[nr++] = I_BIGHEART;
		else if (nr < 3)
			want_r[nr++] = I_POTION;
		for (n = 0; n < nr; n++)
			for (tries = 0; tries < 200; tries++) {
				x = rnd(FW), y = rnd(FH);
				if (rooms[y][x].here && rooms[y][x].type == R_PLAIN && !rooms[y][x].reward &&
				    rooms[y][x].nmon) {
					rooms[y][x].reward = want_r[n] + 1;
					break;
				}
			}
	}
	rx = FW / 2, ry = FH - 1;
}

/* ---- the room on the screen ---- */

static int tile_frame(int x, int y, int *flip)
{
	int t = R->t[y][x], v = (x * 7 + y * 13 + rx * 3 + ry * 5) % 3, k;

	*flip = 0;
	switch (t) {
	case T_FLOORX:
		return F_FLOORX0 + v;
	case T_STAIRS:
		return F_STAIRS;
	case T_POT:
		return v ? F_POT : F_JAR;
	case T_ROCK:
		return v == 2 ? F_BOULDER : v ? F_ROCK : F_ROCK2;
	case T_BLOCK:
		return F_CRATE;
	case T_CHEST:
		return F_CHEST0;
	case T_OPEN:
		return F_CHEST2;
	case T_DOOR:
		for (k = 0; k < 4; k++)
			if (x == door_tx[k] && y == door_ty[k])
				return k == D_DOWN ? F_WDB : k == D_UP ? F_WDT : k == D_LEFT ? F_WDL : F_WDR;
		/* fall through */
	case T_WALL:
		if (y == 0)
			return x == 0 ? F_WTL : x == RW - 1 ? F_WTR : F_WT;
		if (y == RH - 1)
			return x == 0 ? F_WBL : x == RW - 1 ? F_WBR : F_WB;
		return x == 0 ? F_WL : F_WR;
	}
	return F_FLOOR;
}

static int tx_px(int x)
{
	return ox0 + x * 16 * sx;
}

static int ty_px(int y)
{
	return oy0 + y * syn;
}

/*
 * Tiles drawn once, kept: a wall's, a floor's, a rock's... as it came out
 * (the floor under it, it), its bytes copied in after -- not a room's 135
 * tiles' two frames each drawn every door (a second of a door, it was).
 * Only a tile whose frames stay in its square; a torch, a door, drawn.
 */
#define NTC	48
static struct tcache {
	short n;			/* (the frame + 1; 0, none) */
	unsigned char flip, fl;		/* (flipped; the floor under it) */
	unsigned char b[4 * 32];
} *tc;					/* (NTC of them, allocated: in the program's data
					 * they took its block past 32 KB) */
static int ntc;

static int tc_fits(int n, int flip)	/* (a frame within its tile) */
{
	struct sf g;

	sf_geo(n, flip, &g);
	return g.ox >= 0 && g.oy >= 0 && g.ox + qa_frame[n].w * sx <= 16 * sx && g.oy + g.h <= syn;
}

/* tile x, y into bg: the floor under it, it, a door's bars, a torch's
 * fire (its frame now: f) */
static void draw_tile(int x, int y, int f)
{
	int flip, n = tile_frame(x, y, &flip), X = tx_px(x), Y = ty_px(y), r;
	int t = R->t[y][x], fl = t != T_WALL && t != T_DOOR, ci = -1;

	if (t != T_TORCH && t != T_DOOR && !(X & 7) && 2 * sx <= 4 && syn <= 32) {
		for (ci = 0; ci < ntc; ci++)
			if (tc[ci].n == n + 1 && tc[ci].flip == flip && tc[ci].fl == fl)
				break;
		if (ci < ntc) {
			lq_copy(bg + (long)Y * stride + (X >> 3), tc[ci].b, sx, syn, stride, 4);
			mark_px(X, Y, X + 16 * sx, Y + syn);
			return;
		}
		if (ntc == NTC || !tc_fits(n, flip) || (fl && !tc_fits(F_FLOOR, 0)))
			ci = -1;
	}
	for (r = 0; r < syn; r++)		/* (white first) */
		memset(bg + (Y + r) * stride + (X >> 3), 0, 2 * sx);
	if (t != T_WALL && t != T_DOOR)
		blit(bg, F_FLOOR, 0, X, Y, 0);
	if (t == T_TORCH)		/* (a brazier: its fire's frame now) */
		blit(bg, F_BRAZ0 + (f & 3), 0, X, Y, 0);
	else
		blit(bg, n, flip, X, Y, 0);
	if (t == T_DOOR) {
		int k;

		for (k = 0; k < 4; k++)
			if (x == door_tx[k] && y == door_ty[k] && (shut || (R->locked & 1 << k)))
				blit(bg, k < 2 ? F_BARH : F_BARV, 0, X, Y, 0);
	}
	if (ci >= 0 && ci == ntc) {		/* (kept, for the next of it) */
		tc[ci].n = n + 1, tc[ci].flip = flip, tc[ci].fl = fl;
		for (r = 0; r < syn; r++)
			memcpy(tc[ci].b + 4 * r, bg + (Y + r) * stride + (X >> 3), 2 * sx);
		ntc++;
	}
	mark_px(X, Y, X + 16 * sx, Y + syn);
}

static void hud_draw(void);

static void room_draw(void)
{
	int x, y;

	pclear(bg, oy0, oy0 + RH * syn);
	for (y = 0; y < RH; y++)
		for (x = 0; x < RW; x++)
			draw_tile(x, y, 0);
	hud_draw();
	all_dirty = 1;
}

/* ---- the HUD: hearts, keys, gems, arrows, potions, the floor, the map ---- */

static char msg[64];
static long msg_until;

/* the HUD's pictures: at the art's size (2 x 1 on the Lisa), black where
 * it's dark, made once (a pixel at a time each time was most of a frame) */
static unsigned long hud_bits[7][16];		/* (the 7th: a heart's outline, an empty one) */
static const short hud_frames[6] = { F_HEART0, F_HALF0, F_KEY0, F_GEM0, F_ARROWH, F_POTION0 };

static void make_hud_bits(void)
{
	int k, i, j, on;

	for (k = 0; k < 6; k++) {
		const struct qa_frame *f = &qa_frame[hud_frames[k]];

		for (j = 0; j < f->h && j < 16; j++)
			for (i = 0; i < f->w && i < 16; i++)
				if (px_shade(f, i, j, &on) >= 2 && on)
					hud_bits[k][j] |= (sx == 2 ? 1UL << (31 - i) : 3UL << (30 - 2 * i));
	}
	{	/* the empty heart: the full one's edge */
		const struct qa_frame *f = &qa_frame[F_HEART0];

		for (j = 0; j < f->h && j < 16; j++)
			for (i = 0; i < f->w && i < 16; i++) {
				int a, b, c, d;

				px_shade(f, i, j, &on);
				if (!on)
					continue;
				px_shade(f, i > 0 ? i - 1 : i, j, &a);
				px_shade(f, i < f->w - 1 ? i + 1 : i, j, &b);
				px_shade(f, i, j > 0 ? j - 1 : j, &c);
				px_shade(f, i, j < f->h - 1 ? j + 1 : j, &d);
				if (!a || !b || !c || !d || i == 0 || j == 0 || i == f->w - 1 || j == f->h - 1)
					hud_bits[6][j] |= (sx == 2 ? 1UL << (31 - i) : 3UL << (30 - 2 * i));
			}
	}
}

static void hud_icon(int n, int x, int y)	/* (x: a byte's) */
{
	int k, j;
	unsigned char *q = bg + y * stride + (x >> 3);

	for (k = 0; k < 6 && hud_frames[k] != n; k++)
		;
	if (n < 0)
		k = 6;			/* (-1: the empty heart) */
	else if (k == 6)
		return;
	for (j = 0; j < 16; j++, q += stride) {
		unsigned long v = hud_bits[k][j];

		q[0] |= v >> 24, q[1] |= v >> 16, q[2] |= v >> 8, q[3] |= v;
	}
}

static char *num(char *s, int v)
{
	char d[8];
	int k = 0;

	do
		d[k++] = '0' + v % 10;
	while ((v /= 10) && k < 7);
	while (k)
		*s++ = d[--k];
	*s = 0;
	return s;
}

static void hud_draw(void)
{
	char b[48];
	int i, x, y, cw = (sx - 1) * 16 + 2, mx, my, cy = hud_h > 60 ? 30 : 21;

	pclear(bg, 0, hud_h);
	for (i = 0; i < hpmax; i += 2) {	/* the hearts: full, half, an outline */
		x = 8 + (i / 2) * ((cw + 7) & ~7), y = 3;
		if (hp >= i + 2)
			hud_icon(F_HEART0, x, y);
		else if (hp == i + 1)
			hud_icon(F_HALF0, x, y);
		else
			hud_icon(-1, x, y);
	}
	{	/* keys, gems, arrows (once there's a bow), potions */
		int v[4] = { keys, gems, arrows, potions }, ic[4] = { F_KEY0, F_GEM0, F_ARROWH, F_POTION0 };

		for (i = 0, x = 8; i < 4; i++) {
			if (i == 2 && !has_bow)
				continue;
			hud_icon(ic[i], x, cy);
			b[0] = 'x';
			num(b + 1, v[i]);
			ptext(bg, x + cw, cy + 2, b);
			x = (x + cw + 6 * (int)strlen(b) + 14 + 7) & ~7;
		}
	}
	strcpy(b, "Floor ");
	num(b + 6, floor_no + 1);
	mx = scr_w - FW * 10 - 8, my = 3;
	ptext(bg, mx - 6 * (int)strlen(b) - 12, 3, b);
	if (msg[0] && now_ms() < msg_until)
		ptext_c(bg, hud_h - 14, msg);
	/* the map: the rooms seen, the one we're in black */
	for (y = 0; y < FH; y++)
		for (x = 0; x < FW; x++) {
			struct room *r = &rooms[y][x];
			int rh_ = (hud_h - 8) / FH, X = mx + x * 10, Y = my + y * rh_, hgt = rh_ - 2, j, i2;

			if (!r->here || !r->seen)
				continue;
			for (j = 0; j < hgt; j++)
				for (i2 = 0; i2 < 8; i2++)
					if ((x == rx && y == ry) || j == 0 || j == hgt - 1 || i2 == 0 || i2 == 7 ||
					    ((r->type == R_STAIRS || r->type == R_BOSS) && i2 > 2 && i2 < 5 && j > 1 && j < hgt - 2))
						bg[(Y + j) * stride + ((X + i2) >> 3)] |= 0x80 >> ((X + i2) & 7);
		}
	mark_px(0, 0, scr_w, hud_h);
}

static void say(const char *s)
{
	strncpy(msg, s, sizeof(msg) - 1);
	msg_until = now_ms() + 2500;
	hud_draw();
}

/* ---- sounds ---- */

static void sfx(int hz, int hz2, int ms)
{
	struct nug_note n = { hz, hz2, ms, 200, NUG_FADE };

	nug_notes(&n, 1);
}

/* ---- things in the room ---- */

static struct ent *spawn(int kind, int sub, long x, long y)
{
	int i;

	for (i = 0; i < MAXE; i++)
		if (ent[i].kind == K_NONE && !ent[i].drawn) {
			struct ent *e = &ent[i];

			memset(e, 0, sizeof(*e));
			e->kind = kind, e->sub = sub, e->x = e->ox = x, e->y = e->oy = y;
			return e;
		}
	return NULL;
}

/* is the box (SUBs) on something solid? (ghost: through what's inside) */
static int blocked(long x0, long y0, long x1, long y1, int ghost)
{
	int tx0 = x0 / (16 * SUB), tx1 = x1 / (16 * SUB), ty0 = y0 / (16 * SUB), ty1 = y1 / (16 * SUB), x, y;

	if (x0 < 0 || y0 < 0)
		return 1;
	for (y = ty0; y <= ty1; y++)
		for (x = tx0; x <= tx1; x++) {
			int t;

			if (x < 0 || y < 0 || x >= RW || y >= RH)
				return 1;
			t = R->t[y][x];
			if (t == T_DOOR) {
				int k;

				for (k = 0; k < 4; k++)
					if (x == door_tx[k] && y == door_ty[k] && (shut || (R->locked & 1 << k)))
						return 1;
				continue;
			}
			if (ghost ? (x == 0 || y == 0 || x == RW - 1 || y == RH - 1) : solid_t(t))
				return 1;
		}
	return 0;
}

/* a creature's feet: its box (SUBs) */
#define BX0(x)	((x) + 3 * SUB)
#define BX1(x)	((x) + 12 * SUB)
#define BY0(y)	((y) + 8 * SUB)
#define BY1(y)	((y) + 15 * SUB)

static int try_move(long *x, long *y, int dx, int dy, int ghost)
{
	int moved = 0;

	if (dx && !blocked(BX0(*x + dx), BY0(*y), BX1(*x + dx), BY1(*y), ghost))
		*x += dx, moved = 1;
	if (dy && !blocked(BX0(*x), BY0(*y + dy), BX1(*x), BY1(*y + dy), ghost))
		*y += dy, moved = 1;
	return moved;
}

static int boxes_hit(long ax, long ay, long aw, long ah, long bx, long by, long bw, long bh)
{
	return ax < bx + bw && bx < ax + aw && ay < by + bh && by < ay + ah;
}

/* a creature's body (SUBs): Klank's bigger, up from its tile */
static void mbox(const struct ent *e, long *x, long *y, long *w, long *h)
{
	if (e->kind == K_MON && e->sub == M_KLANK)
		*x = e->x - 6 * SUB, *y = e->y - 12 * SUB, *w = 28 * SUB, *h = 26 * SUB;
	else
		*x = e->x + 2 * SUB, *y = e->y + 3 * SUB, *w = 12 * SUB, *h = 12 * SUB;
}

static int hits_box(const struct ent *e, long ax, long ay, long aw, long ah)
{
	long x, y, w, h;

	mbox(e, &x, &y, &w, &h);
	return boxes_hit(ax, ay, aw, ah, x, y, w, h);
}

static void drop(long x, long y)
{
	int r = rnd(100);

	if (r < 30)
		spawn(K_ITEM, hp < hpmax && r < 18 ? I_HEART : I_HALF, x, y);
	else if (r < 50)
		spawn(K_ITEM, r < 44 ? I_GEM : I_COINS, x, y);
	else if (r < 60 && has_bow)
		spawn(K_ITEM, I_ARROWS, x, y);
}

static void monster_dies(struct ent *e)
{
	e->state = 1;		/* (dying) */
	e->t = 0;
	sfx(300, 80, 120);
	if (e->sub == M_KLANK) {
		spawn(K_ITEM, I_MOOF, (RW / 2) * 16 * SUB, (RH / 2) * 16 * SUB);
		say("Dark Lord Klank falls! Moof is free!");
	} else
		drop(e->x, e->y);
}

static void hit_monster(struct ent *e, int dmg, int dir)
{
	if (e->hurt || e->state)
		return;
	e->hp -= dmg;
	e->hurt = 14;
	if (e->sub != M_KLANK) {
		e->kt = 8;
		e->kx = ddx[dir] * 40, e->ky = ddy[dir] * 40;
	}
	sfx(500, 200, 50);
	if (e->hp <= 0)
		monster_dies(e);
}

static void hurt_hero(int dmg, long fx, long fy)
{
	long dx = hx - fx, dy = hy - fy;

	if (hurt_t || dead_t || won)
		return;
	hp -= dmg;
	hurt_t = 70;
	kb_t = 10;
	kbx = dx > 0 ? 36 : dx < 0 ? -36 : 0;
	kby = dy > 0 ? 36 : dy < 0 ? -36 : 0;
	if (labs(dx) > labs(dy) * 2)
		kby = 0;
	else if (labs(dy) > labs(dx) * 2)
		kbx = 0;
	sfx(220, 110, 140);
	if (hp <= 0) {
		hp = 0;
		dead_t = 1;
		nug_play("T120 V6 E4/8 C4/8 A3/4");
	}
	hud_draw();
}

static void shoot(int f, long x, long y, int vx, int vy, int from_hero)
{
	struct ent *s = spawn(K_SHOT, f, x, y);

	if (s) {
		s->vx = vx, s->vy = vy;
		s->state = from_hero;
		s->dir = vx < 0 ? D_LEFT : vx > 0 ? D_RIGHT : vy < 0 ? D_UP : D_DOWN;
	}
}

/* an effect (K_FX): frames f0 on, n of them, each rate steps, at x, y
 * (SUBs: the tile it's drawn round); gone after the last */
static void effect(int f0, int n, int rate, long x, long y, int flip)
{
	struct ent *e = spawn(K_FX, f0, x, y);

	if (e)
		e->hp = n, e->state = rate, e->dir = flip ? D_LEFT : D_RIGHT;
}

/* a weapon met what doesn't break, at x, y (SUBs: the point), going dir:
 * its spark there, the bits thrown back */
static void spark(long x, long y, int dir)
{
	effect(dir == D_UP ? F_HITU0 : dir == D_DOWN ? F_HITD0 : F_HITH0, 4, 3,
	       x - 8 * SUB, y - 8 * SUB, dir == D_LEFT);
}

/* a pot (or jar) broken: it bursts, and may leave something */
static void break_pot(int tx, int ty)
{
	R->t[ty][tx] = T_FLOOR;
	draw_tile(tx, ty, 0);
	effect(F_BURST0, 5, 4, tx * 16 * SUB, ty * 16 * SUB, 0);
	drop(tx * 16 * SUB, ty * 16 * SUB);
}

static void enter_room(int from);

/* ---- the step: the hero, then the rest ---- */

static void hero_step(void)
{
	int dx = 0, dy = 0, sp = 20, run = HELD(KEY_LEFTSHIFT) || HELD(KEY_RIGHTSHIFT);

	if (dead_t) {
		dead_t++;
		return;
	}
	if (hurt_t)
		hurt_t--;
	if (kb_t) {
		kb_t--;
		try_move(&hx, &hy, kbx, kby, 0);
	}
	if (atk_t) {			/* (the swing: 5 frames, 4 steps each) */
		atk_t++;
		if (atk_t >= 8 && atk_t < 16) {	/* (the blade out: what it meets) */
			long ax = hx + ddx[hdir] * 13 * SUB, ay = hy + ddy[hdir] * 13 * SUB;
			int i;
			/* (what it reaches: the swing's widest frame -- drawn 6 back
			 * toward the hero -- and a little more, 2 all round; and
			 * ahead, as far as the square in front ever did) */
			static const int base[4] = { F_SWD0, F_SWU0, F_SWL0, F_SWR0 };
			const struct qa_frame *q = &qa_frame[base[hdir] + 2];
			int x0 = q->ox - ddx[hdir] * 6 - 2, y0 = q->oy - ddy[hdir] * 6 - 2;
			int x1 = x0 + q->w + 4, y1 = y0 + q->h + 4;
			int fx = ddx[hdir] * 13 + 1, fy = ddy[hdir] * 13 + 2;

			if (fx < x0) x0 = fx;
			if (fy < y0) y0 = fy;
			if (fx + 14 > x1) x1 = fx + 14;
			if (fy + 14 > y1) y1 = fy + 14;
			for (i = 0; i < MAXE; i++) {
				struct ent *e = &ent[i];

				if (e->kind == K_MON && !e->state &&
				    hits_box(e, hx + x0 * SUB, hy + y0 * SUB, (x1 - x0) * SUB, (y1 - y0) * SUB))
					hit_monster(e, 1, hdir);
			}
			{	/* (the pots it meets: broken -- every one under its reach,
				 * as the creatures; once only the square ahead, and one
				 * the blade was seen to cross, beside it, stayed) */
				long px0 = hx / SUB + x0 + 2, py0 = hy / SUB + y0 + 2;	/* (its reach, less the 2 round it) */
				long px1 = hx / SUB + x1 - 2, py1 = hy / SUB + y1 - 2;
				int tx, ty, hit = 0;

				(void)ax, (void)ay;
				for (ty = py0 / 16; ty <= (py1 - 1) / 16; ty++)
					for (tx = px0 / 16; tx <= (px1 - 1) / 16; tx++)
						if (tx > 0 && ty > 0 && tx < RW - 1 && ty < RH - 1 && R->t[ty][tx] == T_POT) {
							break_pot(tx, ty);
							hit = 1;
						}
				if (hit)
					sfx(800, 300, 60);
				/* (as it comes out: the first thing ahead it can't
				 * break, if it reaches one -- a wall, a rock: a spark
				 * there, a clink) */
				if (atk_t == 8 && !hit) {
					long cx = hx / SUB + 8, cy = hy / SUB + 8;
					int d;

					for (d = 6; d <= 20; d += 2) {
						long px = cx + ddx[hdir] * d, py = cy + ddy[hdir] * d;
						int t = R->t[py / 16][px / 16];

						if (solid_t(t) && t != T_POT) {
							px -= ddx[hdir] * 2, py -= ddy[hdir] * 2;
							spark(px * SUB, py * SUB, hdir);
							sfx(1400, 900, 30);
							break;
						}
					}
				}
			}
		}
		if (atk_t >= 20)
			atk_t = 0;
		return;
	}
	if (shoot_t)
		shoot_t--;
	if (HELD(KEY_LEFT) || HELD(KEY_A))
		dx = -1;
	if (HELD(KEY_RIGHT) || HELD(KEY_D))
		dx = 1;
	if (HELD(KEY_UP) || HELD(KEY_W))
		dy = -1;
	if (HELD(KEY_DOWN) || HELD(KEY_S))
		dy = 1;
	if (run)			/* (Shift: running) */
		sp = 32;
	if (dx && dy)
		sp = sp * 7 / 10;
	if (dx || dy) {
		if (dx && !(dy && (hdir == D_UP || hdir == D_DOWN) && !dx))
			hdir = dx < 0 ? D_LEFT : D_RIGHT;
		if (dy && !dx)
			hdir = dy < 0 ? D_UP : D_DOWN;
		if (!try_move(&hx, &hy, dx * sp, dy * sp, 0)) {
			/* (round a corner: slid along it, as the old games did) */
			if (dx && !dy) {
				if (!blocked(BX0(hx + dx * sp), BY0(hy - 6 * SUB), BX1(hx + dx * sp), BY1(hy - 6 * SUB), 0))
					try_move(&hx, &hy, 0, -sp, 0);
				else if (!blocked(BX0(hx + dx * sp), BY0(hy + 6 * SUB), BX1(hx + dx * sp), BY1(hy + 6 * SUB), 0))
					try_move(&hx, &hy, 0, sp, 0);
			} else if (dy && !dx) {
				if (!blocked(BX0(hx - 6 * SUB), BY0(hy + dy * sp), BX1(hx - 6 * SUB), BY1(hy + dy * sp), 0))
					try_move(&hx, &hy, -sp, 0, 0);
				else if (!blocked(BX0(hx + 6 * SUB), BY0(hy + dy * sp), BX1(hx + 6 * SUB), BY1(hy + dy * sp), 0))
					try_move(&hx, &hy, sp, 0, 0);
			}
		}
		walk_t += run ? 2 : 1;
	} else
		walk_t = 0;
	/* through a doorway: the next room (a locked one: a key, if there's one) */
	{
		int k;

		for (k = 0; k < 4; k++)
			if (R->doors & 1 << k) {
				int tx = door_tx[k], ty = door_ty[k];
				long cx = hx + 8 * SUB, cy = hy + 12 * SUB;

				if ((R->locked & 1 << k) && !shut &&
				    boxes_hit(hx + 2 * SUB, hy + 6 * SUB, 12 * SUB, 12 * SUB,
					      tx * 16 * SUB - ddx[k] * 4 * SUB, ty * 16 * SUB - ddy[k] * 4 * SUB,
					      16 * SUB, 16 * SUB) &&
				    ((k == D_DOWN && dy > 0) || (k == D_UP && dy < 0) || (k == D_LEFT && dx < 0) ||
				     (k == D_RIGHT && dx > 0))) {
					if (keys) {
						keys--;
						R->locked &= ~(1 << k);
						rooms[ry + ddy[k]][rx + ddx[k]].locked &= ~(1 << (k ^ 1));
						draw_tile(tx, ty, 0);
						sfx(600, 1200, 120);
						say("Unlocked.");
					} else if (strcmp(msg, "Locked: it takes a key.") || now_ms() > msg_until)
						say("Locked: it takes a key.");
				}
				if ((k == D_DOWN && cy > (RH - 1) * 16 * SUB + 2 * SUB) ||
				    (k == D_UP && cy < 16 * SUB - 2 * SUB) ||
				    (k == D_LEFT && cx < 16 * SUB - 2 * SUB) ||
				    (k == D_RIGHT && cx > (RW - 1) * 16 * SUB + 2 * SUB)) {
					rx += ddx[k], ry += ddy[k];
					enter_room(k ^ 1);
					return;
				}
			}
	}
	/* the stairs: down */
	if (R->type == R_STAIRS) {
		long cx = hx + 8 * SUB, cy = hy + 12 * SUB;

		if (cx / (16 * SUB) == RW / 2 && cy / (16 * SUB) == RH / 2) {
			floor_no++;
			sf_flush();
			nug_play("T200 V6 G4/16 E4/16 C4/16 G3/8");
			make_floor(floor_no);
			enter_room(-1);
			say(floor_no == NFLOOR - 1 ? "The last floor. Klank is near." : "Down the stairs.");
		}
	}
}

static void key_pressed(int k)
{
	if (dead_t || won)
		return;
	if ((k == KEY_SPACE || k == KEY_Z) && !atk_t) {
		atk_t = 1;
		sfx(900, 300, 60);
		{	/* (a chest in front: opened) */
			long ax = hx + 8 * SUB + ddx[hdir] * 12 * SUB, ay = hy + 12 * SUB + ddy[hdir] * 12 * SUB;
			int tx = ax / (16 * SUB), ty = ay / (16 * SUB);

			if (tx >= 0 && ty >= 0 && tx < RW && ty < RH && R->t[ty][tx] == T_CHEST) {
				int it = R->reward - 1;

				R->t[ty][tx] = T_OPEN;
				R->reward = 0;
				draw_tile(tx, ty, 0);
				spawn(K_ITEM, it, hx, hy);	/* (taken at once) */
				sfx(700, 1400, 150);
				atk_t = 0;
			}
		}
	}
	if (k == KEY_X && has_bow && !atk_t && !shoot_t) {
		if (!arrows)
			say("No arrows.");
		else {
			arrows--;
			shoot_t = 18;
			shoot(F_ARROWH, hx + ddx[hdir] * 8 * SUB, hy + ddy[hdir] * 8 * SUB, ddx[hdir] * 80, ddy[hdir] * 80, 1);
			sfx(1200, 600, 40);
			hud_draw();
		}
	}
	if (k == KEY_P) {
		if (!potions)
			say("No potions.");
		else if (hp == hpmax)
			say("You're well already.");
		else {
			potions--;
			hp = hpmax;
			nug_play("T300 V6 C5/16 E5/16 G5/16");
			hud_draw();
		}
	}
}

static void take(struct ent *e)
{
	switch (e->sub) {
	case I_HEART:
		hp = hp + 2 > hpmax ? hpmax : hp + 2;
		break;
	case I_HALF:
		hp = hp + 1 > hpmax ? hpmax : hp + 1;
		break;
	case I_GEM:
		gems++;
		break;
	case I_COINS:
		gems += 5;
		break;
	case I_KEY:
		keys++;
		say("A key.");
		break;
	case I_POTION:
		potions++;
		say("A potion: P to drink it.");
		break;
	case I_ARROWS:
		arrows += 5;
		break;
	case I_BIGHEART:
		if (hpmax < 20)
			hpmax += 2;
		hp = hpmax;
		say("A heart container: more health.");
		break;
	case I_BOW:
		has_bow = 1;
		arrows += 10;
		say("The bow! X shoots it.");
		break;
	case I_MOOF:
		won = 1;
		nug_play("T180 V6 C5/16 E5/16 G5/16 C6/16 G5/16 C6/4");
		break;
	}
	if (e->sub != I_MOOF && e->sub != I_KEY && e->sub != I_BOW)
		sfx(1000, 1600, 60);
	e->kind = K_NONE;
	hud_draw();
}

static int toward(long from, long to)
{
	return to > from + 2 * SUB ? 1 : to < from - 2 * SUB ? -1 : 0;
}

static void monster_step(struct ent *e)
{
	const struct mkind *m = &mk[e->sub];
	int sp = m->speed, dx = 0, dy = 0, ghost = m->ai == A_GHOST;

	e->t++;
	if (e->hurt)
		e->hurt--;
	if (e->state) {			/* dying: its frames, then gone */
		if (e->t > 24)
			e->kind = K_NONE;
		return;
	}
	if (e->kt) {
		e->kt--;
		try_move(&e->x, &e->y, e->kx, e->ky, ghost);
		return;
	}
	switch (m->ai) {
	case A_WANDER:
	case A_CHASE:
	case A_GHOST:
		if (m->ai != A_WANDER && rnd(100) < 70) {
			dx = toward(e->x, hx), dy = toward(e->y, hy);
			if (dx && dy)
				(e->t / 30) & 1 ? (dx = 0) : (dy = 0);
		} else {
			if (e->t % 50 == 1)
				e->dir = rnd(4);
			dx = ddx[e->dir], dy = ddy[e->dir];
		}
		break;
	case A_HOP:		/* (still, then a hop at you) */
		if (e->t % 60 < 22) {
			if (e->t % 60 == 0)
				e->kx = toward(e->x, hx), e->ky = toward(e->y, hy);
			dx = e->kx, dy = e->ky;
			sp = sp * 2;
		}
		break;
	case A_FLY:		/* (this way and that, nearing you) */
		if (e->t % 24 == 1)
			e->kx = rnd(3) - 1 + toward(e->x, hx), e->ky = rnd(3) - 1 + toward(e->y, hy);
		dx = e->kx > 0 ? 1 : e->kx < 0 ? -1 : 0, dy = e->ky > 0 ? 1 : e->ky < 0 ? -1 : 0;
		break;
	case A_CHARGE:		/* (about; lined up with you: a run at you) */
		if (e->vx || e->vy) {
			if (!try_move(&e->x, &e->y, e->vx, e->vy, 0) || e->t > 60)
				e->vx = e->vy = 0, e->t = 0;
			goto look;
		}
		if (e->t > (e->sub == 0 ? 60 : 30) && (labs(e->x - hx) < 6 * SUB || labs(e->y - hy) < 6 * SUB)) {
			int run = e->sub == 0 ? 2 * sp : 3 * sp;	/* (a rat's: slower, and less often) */

			e->vx = labs(e->x - hx) < 6 * SUB ? 0 : toward(e->x, hx) * run;
			e->vy = labs(e->x - hx) < 6 * SUB ? toward(e->y, hy) * run : 0;
			e->t = 0;
			break;
		}
		if (e->t % 40 == 1)
			e->dir = rnd(4);
		dx = ddx[e->dir], dy = ddy[e->dir];
		sp = sp / 2;
		break;
	case A_SHOOT:		/* (about, slowly; now and then a shot at you) */
		if (e->t % 60 == 1)
			e->dir = rnd(4);
		dx = ddx[e->dir], dy = ddy[e->dir];
		if (e->t % (110 - floor_no * 5) == 50) {
			long ddx_ = hx - e->x, ddy_ = hy - e->y;
			int vx, vy;

			if (labs(ddx_) > labs(ddy_))
				vx = ddx_ > 0 ? 40 : -40, vy = 0;
			else
				vx = 0, vy = ddy_ > 0 ? 40 : -40;
			shoot(m->shot, e->x, e->y, vx, vy, 0);
		}
		break;
	case A_BOSS:		/* (across the top, and back; fire, three at a time) */
		if (!e->vx)
			e->vx = sp;
		if (!try_move(&e->x, &e->y, e->vx, 0, 0) || e->x < 2 * 16 * SUB || e->x > (RW - 4) * 16 * SUB)
			e->vx = -e->vx;
		if (e->t % (e->hp < 12 ? 50 : 80) == 0) {
			int d;

			for (d = -1; d <= 1; d++)
				shoot(F_FIRE0, e->x + 8 * SUB, e->y + 8 * SUB, d * 24, 44, 0);
			sfx(150, 60, 200);
		}
		if (e->t % 400 == 200) {	/* (and a bat, now and then) */
			struct ent *b = spawn(K_MON, 2, e->x, e->y + 16 * SUB);

			if (b)
				b->hp = mk[2].hp;
		}
		goto look;
	}
	if (dx || dy) {
		if (!try_move(&e->x, &e->y, dx * sp, dy * sp, ghost))
			e->dir = rnd(4);
		else if (dx)
			e->dir = dx < 0 ? D_LEFT : D_RIGHT;
		else
			e->dir = dy < 0 ? D_UP : D_DOWN;
	}
look:
	/* touching the hero: hurt */
	if (hits_box(e, hx + 3 * SUB, hy + 5 * SUB, 10 * SUB, 10 * SUB))
		hurt_hero(m->dmg, e->x, e->y);
}

static void shot_step(struct ent *e)
{
	long nx = e->x + e->vx, ny = e->y + e->vy;
	int i;

	e->t++;
	if (e->t > 200) {
		e->kind = K_NONE;
		return;
	}
	if (blocked(nx + 6 * SUB, ny + 6 * SUB, nx + 10 * SUB, ny + 10 * SUB, 0)) {
		/* (what it met: its point, ahead of its middle) */
		long px = nx / SUB + 8 + ddx[e->dir] * 2, py = ny / SUB + 8 + ddy[e->dir] * 2;
		int tx = px / 16, ty = py / 16;

		e->kind = K_NONE;
		if (px < 0 || py < 0)
			return;
		if (e->state && tx > 0 && ty > 0 && tx < RW - 1 && ty < RH - 1 && R->t[ty][tx] == T_POT) {
			break_pot(tx, ty);	/* (the hero's arrow: a pot breaks) */
			sfx(800, 300, 60);
		} else
			spark((e->x / SUB + 8 + ddx[e->dir] * 4) * SUB, (e->y / SUB + 8 + ddy[e->dir] * 4) * SUB, e->dir);
		return;
	}
	e->x = nx, e->y = ny;
	if (e->state) {			/* (the hero's arrow: what it meets) */
		for (i = 0; i < MAXE; i++) {
			struct ent *m = &ent[i];

			if (m->kind == K_MON && !m->state && hits_box(m, e->x + 4 * SUB, e->y + 4 * SUB, 8 * SUB, 8 * SUB)) {
				hit_monster(m, 1, e->dir);
				e->kind = K_NONE;
				return;
			}
		}
	} else if (boxes_hit(e->x + 4 * SUB, e->y + 4 * SUB, 8 * SUB, 8 * SUB, hx + 3 * SUB, hy + 5 * SUB, 10 * SUB, 10 * SUB)) {
		hurt_hero(1, e->x, e->y);
		e->kind = K_NONE;
	}
}

static void room_check(void)
{
	int i, left = 0;

	for (i = 0; i < MAXE; i++)
		if (ent[i].kind == K_MON && (!ent[i].state || ent[i].t < 24))
			left++;
	if (shut && !left) {		/* cleared: the doors open, its chest */
		int x, y;

		shut = 0;
		R->cleared = 1;
		R->nmon = 0;
		sfx(400, 800, 150);
		if (R->reward) {
			for (y = RH / 2; y < RH - 1 && R->t[y][RW / 2] != T_FLOOR; y++)
				;
			if (y < RH - 1)
				R->t[y][RW / 2] = T_CHEST;
		}
		for (y = 0; y < RH; y++)
			for (x = 0; x < RW; x++)
				if (R->t[y][x] == T_DOOR || R->t[y][x] == T_CHEST)
					draw_tile(x, y, 0);
	}
}

static void step(void)
{
	int i;

	hero_step();
	for (i = 0; i < MAXE; i++) {
		struct ent *e = &ent[i];

		e->t += e->kind == K_ITEM || e->kind == K_FX;
		if (e->kind == K_FX && e->t >= e->hp * e->state)
			e->kind = K_NONE;	/* (its last frame shown: gone) */
		else if (e->kind == K_MON)
			monster_step(e);
		else if (e->kind == K_SHOT)
			shot_step(e);
		else if (e->kind == K_ITEM && !dead_t &&
			 boxes_hit(hx + 3 * SUB, hy + 4 * SUB, 10 * SUB, 12 * SUB, e->x + 3 * SUB, e->y + 3 * SUB, 10 * SUB, 10 * SUB))
			take(e);
	}
	room_check();
}

/* ---- entering a room ---- */

/* (frames made before they're wanted: not in the middle of a fight) */
static void warm(int f0, int n, int flips)
{
	int i;

	for (i = 0; i < n; i++) {
		sf_get(f0 + i, 0);
		if (flips)
			sf_get(f0 + i, 1);
	}
}

static void warm_room(void)
{
	int k;

	if (!pool_used) {		/* (a new floor, the pool emptied: the hero's, the things') */
		warm(F_HWALKA0, F_HBACK - F_HWALKA0 + 1, 0);
		warm(F_HFRONT, 2, 1);
		warm(F_PUFF0, 3, 0);
		warm(F_BURST0, 5, 0);
		warm(F_HITH0, 4, 1);
		warm(F_HITU0, 8, 0);
		warm(F_SWL0, 20, 0);
		warm(F_KEY0, F_GEM3 - F_KEY0 + 1, 0);
		warm(F_FLOOR, 1, 0);
	}
	for (k = 0; k < R->nmon; k++) {
		const struct mkind *m = &mk[(int)R->mon[k]];

		if (m->layout == L_SS)
			warm(m->f0, R->mon[k] == M_KLANK ? 2 : 6, R->mon[k] != M_KLANK);
		else
			warm(m->f0, m->layout == L_BAT ? 18 : 18, 0);
		if (m->shot)
			warm(m->shot, 4, 0);
	}
}

static int entered;		/* (a room come into this frame: its time not the game's) */

static void enter_room(int from)
{
	int i, k, x, y;

	entered = 1;

	for (i = 0; i < MAXE; i++)		/* (what was here: gone, and its picture) */
		ent[i].kind = K_NONE, ent[i].drawn = 0;
	hero.drawn = sword.drawn = 0;
	R = &rooms[ry][rx];
	R->seen = 1;
	if (from >= 0) {		/* (in at the doorway on that side) */
		x = door_tx[from] + ddx[from ^ 1] * 1;
		y = door_ty[from] + ddy[from ^ 1] * 1;
		hx = x * 16 * SUB, hy = y * 16 * SUB - (from >= 2 ? 4 * SUB : 0);
	} else {
		hx = (RW / 2) * 16 * SUB, hy = (RH - 3) * 16 * SUB;
		if (R->type == R_START && floor_no)
			hy = (RH / 2 + 1) * 16 * SUB;
	}
	ohx = hx, ohy = hy;		/* (in a new room: not drawn between) */
	kb_t = atk_t = 0;
	shut = R->nmon > 0;
	for (k = 0; k < R->nmon; k++) {		/* its monsters, away from the way in */
		int tries;

		for (tries = 0; tries < 100; tries++) {
			x = 1 + rnd(RW - 2), y = 1 + rnd(RH - 2);
			if (R->mon[k] == M_KLANK)
				x = RW / 2 - 1, y = 2;
			if (R->t[y][x] != T_FLOOR && R->t[y][x] != T_FLOORX)
				continue;
			if (labs(x * 16 * SUB - hx) + labs(y * 16 * SUB - hy) < 5 * 16 * SUB)
				continue;
			break;
		}
		{
			struct ent *e = spawn(K_MON, R->mon[k], x * 16 * SUB, y * 16 * SUB);

			if (e) {
				e->hp = mk[R->mon[k]].hp + (R->mon[k] == M_KLANK ? 0 : floor_no / 4);
				e->dir = rnd(4);
				e->t = rnd(40);
			}
		}
	}
	warm_room();
	room_draw();
	if (R->type == R_BOSS && shut)
		say("Dark Lord Klank!");
}

/* ---- drawing a frame ---- */

/* each thing's frame now */
static void look_of(struct ent *e, int *f, int *flip, int *how)
{
	const struct mkind *m;
	int a;

	*flip = 0, *how = 0;
	switch (e->kind) {
	case K_MON:
		m = &mk[e->sub];
		if (e->hurt && (e->hurt & 2))
			*how = 1;
		if (m->layout == L_SS) {
			if (e->state) {
				*f = F_PUFF0 + (e->t / 8 > 2 ? 2 : e->t / 8);
				return;
			}
			a = (e->t >> 3) & 1;
			if (e->sub == M_KLANK)
				*f = F_KLANK0 + ((e->t >> 4) & 1);
			else if (e->dir == D_DOWN)
				*f = m->f0 + a;
			else if (e->dir == D_UP)
				*f = m->f0 + 2 + a;
			else
				*f = m->f0 + 4 + a, *flip = e->dir == D_LEFT;
		} else {
			int nidle = m->layout == L_BAT ? 3 : 2, nmov = m->layout == L_BAT ? 2 : 3;
			int b = e->dir == D_RIGHT || (e->dir != D_LEFT && (e->x & 0x100));

			/* (rows A, B: idle nidle, then the other facing's; moving nmov each; dying 4) */
			if (e->state)
				*f = m->f0 + 2 * nidle + 2 * nmov + (b ? 4 : 0) + (e->t / 6 > 3 ? 3 : e->t / 6);
			else if (m->ai == A_HOP && e->t % 60 >= 22)
				*f = m->f0 + (b ? nidle : 0) + ((e->t >> 4) % nidle);
			else
				*f = m->f0 + 2 * nidle + (b ? nmov : 0) + ((e->t >> 2) % nmov);
		}
		return;
	case K_SHOT:
		if (e->sub == F_ARROWH) {	/* (pointed the way it goes: across,
						 * flipped for left; down, up its own) */
			*f = e->dir == D_DOWN ? F_ARROWD : e->dir == D_UP ? F_ARROWU : F_ARROWH;
			*flip = e->dir == D_LEFT;
			return;
		}
		*f = e->sub + ((e->t >> 2) & (e->sub == F_FIRE0 ? 1 : 3));
		return;
	case K_FX:
		a = e->t / e->state;
		*f = e->sub + (a < e->hp ? a : e->hp - 1);
		*flip = e->dir == D_LEFT;
		return;
	case K_ITEM:
		a = (e->t >> 3) & 3;
		switch (e->sub) {
		case I_HEART: *f = F_HEART0 + a; return;
		case I_HALF: *f = F_HALF0 + a; return;
		case I_GEM: *f = F_GEM0 + a; return;
		case I_COINS: *f = F_COINS0 + a; return;
		case I_KEY: *f = F_KEY0 + a; return;
		case I_POTION: *f = F_POTION0 + a; return;
		case I_ARROWS: *f = F_ARROWH; return;
		case I_BIGHEART: *f = F_BIGHEART; return;
		case I_BOW: *f = F_BWD0; return;
		case I_MOOF: *f = F_MOOF; return;
		}
	}
	*f = F_PUFF0;
}

static void hero_look(int *f, int *flip)
{
	int left = hdir == D_LEFT, a = hero_is_a_left ? left : !left;

	*flip = 0;
	if (dead_t) {
		*f = (a ? F_HDIEA0 : F_HDIEB0) + (dead_t / 10 > 2 ? 2 : dead_t / 10);
		return;
	}
	if (atk_t) {
		int k = atk_t / 5 > 3 ? 3 : atk_t / 5;

		if (hdir == D_UP || hdir == D_DOWN)
			*f = hdir == D_UP ? F_HBACK : F_HFRONT;
		else
			*f = (a ? F_HATKA0 : F_HATKB0) + k;
		return;
	}
	if (hdir == D_UP || hdir == D_DOWN) {
		*f = hdir == D_UP ? F_HBACK : F_HFRONT;
		*flip = walk_t && ((walk_t >> 3) & 1);
		return;
	}
	*f = (a ? F_HWALKA0 : F_HWALKB0) + (walk_t ? 1 + ((walk_t >> 3) & 1) : 0);
}

static struct ent *order[MAXE + 2];

static int by_y(const void *a, const void *b)
{
	const struct ent *p = *(const struct ent *const *)a, *q = *(const struct ent *const *)b;

	return p->was.y1 - q->was.y1;
}

static int torch_f;

/* (16 x 16 bits to 32: muls.w, not a library call) */
static inline __attribute__((always_inline)) long m16(short a, short b)
{
	long r = a;

	__asm__("muls.w %1,%0" : "+d" (r) : "dmi" (b));
	return r;
}

/* a thing drawn ialpha sixteenths of the way from a step ago to now (a
 * jump -- a room, a knock -- not drawn between): moving as smoothly as
 * time does, whatever the frames */
static int ialpha = 16;

static long between(long o, long c)
{
	long d = c - o;

	return d > 2048 || d < -2048 ? c : o + (m16(d, ialpha) >> 4);
}

/* ---- the Plus's two screens: drawn on the one not shown, shown at the
 * blank (no thing seen half moved); each owes what the other was given
 * since it was last drawn on ---- */
#define MACPLUSFB_PAGE		_IOW('F', 0x90, int)
#define MACPLUSFB_VBLS		_IOR('F', 0x91, unsigned long)
#define MACPLUSFB_ALT		_IOR('F', 0x92, unsigned long)
static int flipping, pback;
static unsigned long frame_done;	/* (the blanks' count as a frame was done: 0, none drawn) */
static unsigned char *porg[2];		/* (each page's corner of our part) */
static unsigned long flip_vbl, show_at;
static struct rect owed[2][NDIRTY];
static int nowed[2], owed_all[2];

static unsigned long vbl0;		/* (the game's clock, flipping: the blanks since this) */

static long vbl_ms(unsigned long v)	/* (a blank's time: 16.625 ms each) */
{
	return (long)(v - vbl0) * 133 >> 3;
}

static unsigned long vbl_count(void);

/* the game's clock: the next blank's time (flipping), or the time */
static long game_now(void)
{
	return flipping ? vbl_ms(vbl_count() + 1) : now_ms();
}

static unsigned long vbl_count(void)
{
	unsigned long v;

	if (vblp)
		return *vblp & 0x7fffffff;
	ioctl(fbfd, MACPLUSFB_VBLS, &v);
	return v & 0x7fffffff;
}

/* (rects owed the other page: r on it next time) */
static void owe(int k, const struct rect *r)
{
	if (owed_all[k])
		return;
	if (nowed[k] == NDIRTY) {
		owed_all[k] = 1;
		return;
	}
	owed[k][nowed[k]++] = *r;
}

static void draw_frame(void)
{
	int i, n = 0, f, flip, how, k;

	frame_done = 0;

	/* the torches' fire: on */
	k = (now_ms() / 150) & 3;
	if (k != torch_f) {
		int x;

		torch_f = k;
		for (x = 0; x < RW; x++)
			if (R->t[1][x] == T_TORCH)
				draw_tile(x, 1, k);
	}
	/* where each thing is now */
	for (i = 0; i < MAXE; i++) {
		struct ent *e = &ent[i];

		if (e->kind == K_NONE) {
			if (e->drawn)
				mark(&e->was), e->drawn = 0;
			continue;
		}
		look_of(e, &f, &flip, &how);
		{
			int X = ox0 + (int)(between(e->ox, e->x) >> 4) * sx, Y = oy0 + SYP((int)(between(e->oy, e->y) >> 4));
			struct rect r;

			frame_rect(f, flip, X, Y, &r);
			if (e->drawn && e->frame == f && e->flip == flip && e->how == how && X == e->px && Y == e->py)
				goto keep;
			mark2(&e->was, e->drawn, &r);
			e->was = r;
			e->drawn = 1;
			e->frame = f, e->flip = flip, e->how = how, e->px = X, e->py = Y;
		}
keep:
		order[n++] = e;
	}
	/* the hero, and the sword's swing */
	hero_look(&f, &flip);
	{
		int show = !(hurt_t && !dead_t && (hurt_t & 4)) || won;
		int X = ox0 + (int)(between(ohx, hx) >> 4) * sx, Y = oy0 + SYP((int)(between(ohy, hy) >> 4));
		struct rect r;

		frame_rect(f, flip, X, Y, &r);
		if (!show) {
			if (hero.drawn)
				mark(&hero.was), hero.drawn = 0;
		} else if (!hero.drawn || hero.frame != f || hero.flip != flip || X != hero.px || Y != hero.py) {
			mark2(&hero.was, hero.drawn, &r);
			hero.was = r, hero.drawn = 1, hero.frame = f, hero.flip = flip, hero.px = X, hero.py = Y;
		}
		if (hero.drawn)
			order[n++] = &hero;
		if (atk_t && !dead_t) {
			static const int base[4] = { F_SWD0, F_SWU0, F_SWL0, F_SWR0 };
			int sf = base[hdir] + (atk_t / 4 > 4 ? 4 : atk_t / 4);
			/* (the pack's swings are round a figure in the middle of
			 * their 48: in to the hero's hand, a few pixels back) */
			int SX = X - ddx[hdir] * 6 * sx, SY = Y - SYP(ddy[hdir] * 6);

			frame_rect(sf, 0, SX, SY, &r);
			if (!sword.drawn || sword.frame != sf || SX != sword.px || SY != sword.py) {
				mark2(&sword.was, sword.drawn, &r);
				sword.was = r, sword.drawn = 1, sword.frame = sf, sword.flip = 0;
				sword.px = SX, sword.py = SY;
			}
			order[n++] = &sword;
		} else if (sword.drawn)
			mark(&sword.was), sword.drawn = 0;
	}
	if (!ndirty && !all_dirty)
		return;
	if (all_dirty) {
		memcpy(work, bg, stride * scr_h);
		ndirty = 0;
	} else
		for (i = 0; i < ndirty; i++)
			copy_rect(work, bg, &dirty[i]);
	qsort(order, n, sizeof(order[0]), by_y);
	for (i = 0; i < n; i++) {
		struct ent *e = order[i];

		if (!all_dirty) {
			for (k = 0; k < ndirty && !overlaps(&e->was, &dirty[k]); k++)
				;
			if (k == ndirty)
				continue;
		}
		blit(work, e->frame, e->flip, e->px, e->py, e->how);
	}
	if (flipping) {
		/* the page not shown: once it's free (the last flip's blank
		 * come), what it owes and what's new, then shown at show_at */
		int pk = pback, all = all_dirty || owed_all[pk];
		struct rect a = { 0, 0, 0, 0 };
		unsigned long now;

		while (vbl_count() == flip_vbl)
			;
		org = porg[pk];
		a.x1 = stride, a.y1 = scr_h;
		if (all)
			to_screen(&a);
		else {
			for (i = 0; i < nowed[pk]; i++)
				to_screen(&owed[pk][i]);
			for (i = 0; i < ndirty; i++)
				to_screen(&dirty[i]);
		}
		nowed[pk] = owed_all[pk] = 0;
		if (all_dirty)
			owed_all[pk ^ 1] = 1;
		else
			for (i = 0; i < ndirty; i++)
				owe(pk ^ 1, &dirty[i]);
		frame_done = vbl_count();
		while ((long)((show_at - 1) - (now = vbl_count())) > 0)
			;
		flip_vbl = ioctl(fbfd, MACPLUSFB_PAGE, pk);
		pback ^= 1;
	} else if (all_dirty) {
		struct rect a = { 0, 0, 0, 0 };

		a.x1 = stride, a.y1 = scr_h;
		to_screen(&a);
	} else
		for (i = 0; i < ndirty; i++)
			to_screen(&dirty[i]);
	ndirty = all_dirty = 0;
}

/* ---- the screens: the title, paused, the end ---- */

static void screen_text(const char *const *lines, int big_line)
{
	int i, y = scr_h / 5;

	memset(work, 0, stride * scr_h);
	for (i = 0; lines[i]; i++) {
		if (i == big_line) {
			int k = sx == 2 ? 4 : 6, k2 = 4;

			ptext_big(work, (scr_w - 6 * k * (int)strlen(lines[i])) / 2, y, lines[i], k, k2);
			y += 13 * k2 + 16;
		} else {
			ptext(work, (scr_w - 6 * (int)strlen(lines[i])) / 2, y, lines[i]);
			y += 18;
		}
	}
	{
		struct rect a = { 0, 0, 0, 0 };

		a.x1 = stride, a.y1 = scr_h;
		if (flipping) {		/* (both pages: whichever's shown) */
			org = porg[0];
			to_screen(&a);
			org = porg[1];
			to_screen(&a);
			owed_all[0] = owed_all[1] = 1;	/* (the game's picture again, after) */
		} else
			to_screen(&a);
	}
}

static int read_keys(void (*press)(int))
{
	struct input_event ev[16];
	int n, i, k;

	for (n = sizeof(ev); kfd >= 0 && n == (int)sizeof(ev) && (n = read(kfd, ev, sizeof(ev))) > 0;)
		for (i = 0; i < n / (int)sizeof(ev[0]); i++) {
			if (ev[i].type != EV_KEY || ev[i].code >= KEY_MAX)
				continue;
			k = ev[i].code;
			if (ev[i].value)
				held[k >> 3] |= 1 << (k & 7);
			else
				held[k >> 3] &= ~(1 << (k & 7));
			if (ev[i].value != 1)
				continue;
			if (k == KEY_Q && (HELD(KEY_LEFTCTRL) || HELD(KEY_RIGHTCTRL) || HELD(KEY_LEFTMETA)))
				return -1;
			if (press)
				press(k);
			else
				return k;
		}
	return 0;
}

static int wait_key(void)
{
	struct nug_event e;
	int r, k;

	for (;;) {
		while ((r = nug_event(&e, 0)) > 0)
			if (e.type == NUG_CLOSED)
				return -1;
		if (r < 0)
			return -1;
		k = read_keys(NULL);
		if (k)
			return k;
		usleep(30000);
	}
}

static void title(void)
{
	static const char *const l[] = {
		"LEGEND OF MOOF", "",
		"Dark Lord Klank and his Minions of Eep have taken",
		"Moof, the famous dog wizard, ten floors down.", "",
		"Arrows or W A S D: walk (Shift: run).    Space: the sword.",
		"X: the bow, once you've found it.    P: a potion.",
		"Esc: pause.", "",
		"Press Space to begin.", NULL };

	screen_text(l, 0);
}

static void new_game(void)
{
	floor_no = 0;
	if (demo)
		floor_no = demo - 1;
	hpmax = 6, hp = 6;
	keys = gems = arrows = potions = has_bow = won = dead_t = hurt_t = 0;
	tries = 3;
	hdir = D_UP;
	make_floor(floor_no);
	if (demo)
		hpmax = hp = 20;	/* (a test's: to see more) */
	if (access("/tmp/moofboss", F_OK) == 0) {	/* (a test's: in the Klank's room) */
		int x, y;

		for (y = 0; y < FH; y++)
			for (x = 0; x < FW; x++)
				if (rooms[y][x].type == R_BOSS || rooms[y][x].type == R_STAIRS)
					rx = x, ry = y;
		hpmax = hp = 20;
	}
	enter_room(-1);
	say(floor_no ? "Legend of Moof." : "Klank's dungeon. Moof is ten floors down.");
}

static int test_floor(void)
{
	int fd = open("/tmp/mooffloor", O_RDONLY), l = 1;
	char nb[4] = { 0 };

	if (fd >= 0) {
		if (read(fd, nb, 3) > 0)
			l = atoi(nb);
		close(fd);
	}
	return l >= 1 && l <= NFLOOR ? l : 1;
}

/* (a test's: the hero walks and swings by himself) */
static void demo_keys(long t)
{
	static const int ks[4] = { KEY_UP, KEY_LEFT, KEY_DOWN, KEY_RIGHT };
	int i, k = (t / 1200) & 3;

	for (i = 0; i < 4; i++)
		held[ks[i] >> 3] &= ~(1 << (ks[i] & 7));
	held[ks[k] >> 3] |= 1 << (ks[k] & 7);
	if ((t / 400) % 3 == 0 && !atk_t)
		key_pressed(KEY_SPACE);
}

int main(void)
{
	struct nug_event e;
	struct fb_fix_screeninfo fix;
	long last, t;
	int r, paused = 0;

	if (nug_init() < 0 || !(tc = calloc(NTC, sizeof(*tc))) || !(sfo = calloc(QA_NFRAMES, sizeof(*sfo))))
		return 1;
	nug_about("Legend of Moof\nRescue Moof, the famous dog wizard, from Dark Lord\n"
		  "Klank and the Minions of Eep.\n"
		  "The dungeon's art: a CC0 pack, and Small Strangers.\nPart of Nugget Linux.");
	nug_help("Legend of Moof",
		 "Legend of Moof\n"
		 "Dark Lord Klank holds Moof, the famous dog wizard,\n"
		 "ten floors down his dungeon. Fight through the\n"
		 "Minions of Eep to free him. A room's doors shut\n"
		 "while Minions are about; a locked door takes a\n"
		 "key, found in a chest once a room is cleared.\n"
		 "\n"
		 "Arrows or W A S D: walk (Shift: run).\n"
		 "Space or Z: swing the sword (and open a chest).\n"
		 "X: shoot the bow, once it's found.\n"
		 "P: drink a potion.\n"
		 "Esc: pause; Esc again goes on, Q quits.\n"
		 "Command-Q: quit.");
	/* (a window first: the desktop's waiting for one, its "Opening..."
	 * box up -- and drawn, again and again, till it comes) */
	if (nug_window(320, 60, NUG_REDRAWS | NUG_DIRECT | NUG_NOPOINTER, "Legend of Moof") < 0)
		return 1;
	rs_w = nug_screen_w, rs_h = nug_screen_h;
	rs_stride = (rs_w + 7) / 8;
	if (rs_w >= 700) {		/* (the Lisa: its pixels tall -- a tile 32 x 22 --
				 * and the play's part of its screen kept, not all) */
		syn = 22;
		scr_w = RW * 16 * sx;
		scr_h = 54 + RH * syn;
	} else
		scr_w = rs_w, scr_h = rs_h;
	stride = (scr_w + 7) / 8;
	make_dith();
	make_hud_bits();
	ox0 = (scr_w - RW * 16 * sx) / 2;
	oy0 = scr_h - RH * syn;
	hud_h = oy0;
	fbfd = open("/dev/fb0", O_RDWR);
	if (fbfd < 0 || ioctl(fbfd, FBIOGET_FSCREENINFO, &fix))
		return 1;
	scr = mmap(NULL, rs_stride * rs_h, PROT_READ | PROT_WRITE, MAP_SHARED, fbfd, 0);
	/* (each its own: the Lisa's free memory in pieces, none so big) */
	bg = malloc((long)stride * scr_h);
	work = malloc((long)stride * scr_h);
	pool = malloc(POOL);
	spool = malloc(SPOOL);
	if (scr == MAP_FAILED || !bg || !work || !pool || !spool)
		return 1;
	{
		unsigned long a = 0;

		if (ioctl(fbfd, MACPLUSFB_VBLADDR, &a) == 0 && a)
			vblp = (volatile unsigned long *)a;
	}
	if (!nug_fullscreen(1)) {
		nug_beep();
		return 1;
	}
	{	/* (the second page, the whole screen ours: flipped) */
		unsigned long alt = 0;

		if (scr_w == rs_w && scr_h == rs_h && ioctl(fbfd, MACPLUSFB_ALT, &alt) == 0 && alt) {
			flipping = 1;
			porg[0] = scr, porg[1] = (unsigned char *)alt;
			pback = 1;	/* (the main one's the desktop's, shown: the other first) */
			flip_vbl = vbl_count() - 1;
			vbl0 = flip_vbl + 1;
			owed_all[0] = owed_all[1] = 1;
		}
	}
	{	/* (where on the screen: the middle, on a word; round it white, a
		 * black line at its edge) */
		int bx = ((rs_w - scr_w) / 16) & ~1, by = (rs_h - scr_h) / 2, y;

		org = scr + (long)by * rs_stride + bx;
		if (scr_w != rs_w) {
			memset(scr, 0, (long)rs_stride * rs_h);
			for (y = by - 2; y <= by + scr_h + 1; y++)
				if (y >= 0 && y < rs_h) {
					unsigned char *q = scr + (long)y * rs_stride + bx;

					if (y == by - 2 || y == by + scr_h + 1)
						memset(q - 1, 0xff, stride + 2);
					else
						q[-1] |= 0x01, q[stride] |= 0x80;
				}
		}
	}
	memset(bg, 0, stride * scr_h);
	srand(time(NULL) ^ getpid());
	kfd = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
	if (kfd >= 0 && !grabbed) {
		grabbed = 1;
		ioctl(kfd, EVIOCGRAB, 1);
	}
	if (access("/tmp/mooftest", F_OK) == 0)
		demo = test_floor();
	if (access("/tmp/moofflip", F_OK) == 0)
		hero_is_a_left = 1;
again:
	if (!demo) {
		title();
		do
			r = wait_key();
		while (r > 0 && r != KEY_SPACE && r != KEY_ENTER);
		if (r < 0)
			goto out;
	}
	new_game();
	last = game_now();
	for (;;) {
		static int look;
		static long cost16 = 16;	/* (a frame's, in sixteenths of a blank) */
		int steps, i;
		unsigned long vb = 0;

		if (!(look++ & 3))
			while ((r = nug_event(&e, 0)) > 0)
				if (e.type == NUG_CLOSED)
					goto out;
		r = read_keys(paused ? NULL : key_pressed);
		if (r < 0)
			goto out;
		if (HELD(KEY_ESC) && !paused) {
			static const char *const l[] = { "Paused", "", "Esc: go on.    Q: quit.    N: a new game.", NULL };

			held[KEY_ESC >> 3] &= ~(1 << (KEY_ESC & 7));
			screen_text(l, 0);
			for (;;) {
				r = wait_key();
				if (r < 0 || r == KEY_Q)
					goto out;
				if (r == KEY_N) {
					memset(held, 0, sizeof(held));
					new_game();
					break;
				}
				if (r == KEY_ESC)
					break;
			}
			memset(held, 0, sizeof(held));
			all_dirty = 1;
			last = game_now();
		}
		/* (flipping: a frame's shown when it's ready -- reckoned from the
		 * last ones' -- the steps run up to then, and things drawn as
		 * they are at that moment, between two steps) */
		if (flipping) {
			vb = vbl_count();
			show_at = vb + ((cost16 + 8) >> 4);
			if ((long)(show_at - (flip_vbl + 2)) < 0)
				show_at = flip_vbl + 2;
			t = vbl_ms(show_at);
		} else
			t = now_ms();
		if (demo && !dead_t)
			demo_keys(now_ms());
		for (steps = 0; t - last >= STEP && steps < 4; steps++, last += STEP) {
			for (i = 0; i < MAXE; i++)
				ent[i].ox = ent[i].x, ent[i].oy = ent[i].y;
			ohx = hx, ohy = hy;
			step();
		}
		if (t - last > 200)
			last = t;
		ialpha = !flipping ? 16 : t < last ? 0 : (int)((t - last) * 13) >> 4;
		if (ialpha > 16)		/* (behind, steps owed: not drawn past where it is) */
			ialpha = 16;
		if (msg[0] && now_ms() > msg_until) {
			msg[0] = 0;
			hud_draw();
		}
		draw_frame();
		if (entered) {			/* (a new room: the time it took, not caught up --
					 * a run of steps, a lurch -- nor the frame's cost) */
			entered = 0;
			last = game_now();
			for (i = 0; i < MAXE; i++)
				ent[i].ox = ent[i].x, ent[i].oy = ent[i].y;
			ohx = hx, ohy = hy;
		} else if (flipping && frame_done) {
			cost16 += ((long)(frame_done - vb) * 16 - cost16) >> 2;
			if (cost16 < 16)
				cost16 = 16;
		}
		if (demo && (!flipping || frame_done)) {	/* (a test's: the frames a second, in the HUD) */
			static long f0;
			static int nf;

			nf++;
			if (t - f0 >= 2000) {
				char b[24];

				strcpy(num(b, nf * 1000 / (t - f0)), " fps");
				say(b);
				nf = 0, f0 = t;
			}
		}
		if (dead_t > 120 && !won && tries > 0 && !demo) {	/* (fallen: up again, this room afresh) */
			static char left[40];
			static const char *l[] = { "Fallen", "", left, "", "Space: go on.    Q: quit.", NULL };

			num(strcpy(left, "Tries left: ") + 12, tries);
			screen_text(l, 0);
			memset(held, 0, sizeof(held));
			do
				r = wait_key();
			while (r > 0 && r != KEY_SPACE && r != KEY_Q && r != KEY_ENTER);
			if (r < 0 || r == KEY_Q)
				goto out;
			memset(held, 0, sizeof(held));
			tries--;
			hp = hpmax;
			dead_t = hurt_t = kb_t = atk_t = 0;
			enter_room(-1);
			say(tries == 1 ? "Up again. One try left." : tries ? "Up again." : "Up again. Last try!");
			all_dirty = 1;
			last = game_now();
			entered = 0;
			continue;
		}
		if (dead_t > 120 || won) {
			static const char *const lose[] = { "Fallen", "", "The Minions of Eep have you. Moof waits still.", "",
							    "Space: try again.    Q: quit.", NULL };
			static const char *const win[] = { "Moof is free!", "", "Dark Lord Klank is beaten, and the famous dog wizard is",
							   "on his way home -- with you.",
							   "", "Space: play again.    Q: quit.", NULL };

			if (won) {
				long w0 = now_ms();

				while (now_ms() - w0 < 1500)
					draw_frame(), usleep(20000);
			}
			screen_text(won ? win : lose, 0);
			if (demo)
				goto out;
			memset(held, 0, sizeof(held));
			do
				r = wait_key();
			while (r > 0 && r != KEY_SPACE && r != KEY_Q && r != KEY_ENTER);
			if (r < 0 || r == KEY_Q)
				goto out;
			goto again;
		}
		if (flipping) {			/* (nothing to draw: the next blank) */
			if (!frame_done) {
				unsigned long v = vbl_count();

				while (vbl_count() == v)
					;
			}
		} else if (t - last < STEP - 5) {	/* (ahead: the next blank, the Plus's; else a moment) */
			if (vblp) {
				unsigned long v = *vblp;

				while (*vblp == v)
					;
			} else if (!vbl_ok || ioctl(fbfd, FBIO_WAITFORVSYNC, 0) < 0)
				vbl_ok = 0, sched_yield();
		}
	}
out:
	if (grabbed)
		ioctl(kfd, EVIOCGRAB, 0);
	nug_fullscreen(0);
	return 0;
}
