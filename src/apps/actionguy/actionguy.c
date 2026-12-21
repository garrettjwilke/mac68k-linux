/*
 * actionguy.c: Super Action Guy -- a platformer, full screen, on the SDK
 * (nugapp.h). He runs, jumps and flies through twenty levels: get every key, and the door opens;
 * coins for the count, hearts for lives; stomp the walkers, keep off the
 * fliers and the spikes, and don't fall.
 *
 * The art is Kenney's 1-Bit Platformer Pack (CC0, kenney.nl): agart.h,
 * its tiles (mkagart.py), white on black as the pack draws them, each
 * drawn twice its size (32 by 32: 16 tiles across, 10 down in sight).
 *
 * Drawing: the screen's two pages, one shown while the other's drawn
 * (macplusfb's). The view follows him, smoothly: across a byte (8 pixels)
 * at a time, up and down by any row. The level's picture is kept in ring,
 * all its rows and RC of its columns round the view, each column drawn as
 * it comes into the ring (one at a time as the view moves on) -- not the
 * whole view again. A page is the view copied from ring (20 KB: a frame's
 * work) when the view's moved since that page was drawn; else only where
 * the sprites were on it is put back, a few hundred bytes. A tile changed
 * (a coin taken, the door opened): into ring, and each page copied again.
 *
 * The game's own time: steps of 20 ms (50 a second), as many as the time
 * that's passed, whatever the frames.
 */
#pragma GCC optimize ("O2", "omit-frame-pointer")	/* (the drawing's speed: not the library's -Os) */
#include <string.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <linux/input.h>
#include <linux/fb.h>
#include "nugapp.h"
#include "font6x13.h"	/* (the desktop's terminal font: the HUD's, the menu's) */
#include "agart.h"	/* the tiles (mkagart.py) */
#include "aglevels.h"	/* the levels (mkaglevels.py) */

#define MACPLUSFB_PAGE	_IOW('F', 0x90, int)		/* (macplusfb's: 0 main, 1 alternate) */
#define MACPLUSFB_VBLS	_IOR('F', 0x91, unsigned long)
#define MACPLUSFB_ALT	_IOR('F', 0x92, unsigned long)
#define MACPLUSFB_WAITVBL _IOW('F', 0x93, unsigned long)	/* (a blank after that count) */
#define MACPLUSFB_VBLADDR _IOR('F', 0x95, unsigned long)	/* (the count's own address) */

#define HUDH	22			/* the status line's rows, at the top */
#define VROWS	20			/* the level's rows */
#define SROWS	10			/* its rows in sight (each tile drawn twice
					 * its size: 32 by 32) */
#define VCOLS	16			/* its columns in sight */
#define PFH	(SROWS * 32)		/* 320: the playfield's rows */
#define PF	(HUDH * 64)		/* (its first byte on a page) */
#define MAXW	256			/* (the widest level) */
#define STEP	20			/* ms a step of the game */

/* ---- the screen ---- */

static int win = -1, fbfd = -1, back, pfull[2] = { 1, 1 };
static int pcx[2] = { -1, -1 }, pcy[2];	/* (the view where each page was drawn) */
static unsigned char *page[2];
static unsigned long flip_vbl;
#define RC	20			/* the ring's columns (17 in sight at most; the
					 * rest drawn ahead, a frame at a time) */
#define SLOT(c)	((unsigned short)(c) % RC)	/* (a column's ring slot: divu, not a call -- c >= 0) */
#define RB	(RC * 4)		/* (its bytes across: 4 a column) */
#define RS	(RB + 4)		/* (a row's: and its first 4 again, after it -- a
					 * long read across its end, in one: agcopy.S) */
/* the level's picture round the view: its tiles twice as wide, but their
 * rows once (each drawn twice as it's copied out); and ring1, the same a
 * byte to the left -- so a copy's from an even byte either way, a long at
 * a time (from an odd one, the 68000 moves bytes: the view's copy 80 ms) */
/* (and ring4, ring5: those two 4 pixels on -- the view moves across 4
 * pixels at a time, not a byte's 8: smoother). Each allocated on its own
 * at the start (rings_get): in the program's data they made it one block
 * of 256 KB, which after another game had run was seldom there -- "not
 * enough memory" -- where four of 32 KB were */
#define RINGSZ	(VROWS * 16 * RS)
static unsigned char *ring, *ring1, *ring4, *ring5;

/* (each its own piece, zeroed: mmap's, not calloc -- malloc's would bring
 * in sysconf and with it stdio, 7 KB of the program's code) */
static void *zalloc(long n)
{
	void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	return p == MAP_FAILED ? NULL : p;
}

static int rings_get(void)
{
	return (ring = zalloc(RINGSZ)) && (ring1 = zalloc(RINGSZ)) &&
	       (ring4 = zalloc(RINGSZ)) && (ring5 = zalloc(RINGSZ));
}
static short slot_col[RC];		/* (the level's column in each, -1 none) */
static short slot_t[RC][VROWS];		/* (the tile each place in the ring has: the
					 * same again, nothing to do -- most are sky) */
static unsigned long slot_ar[RC][3];	/* (each's rows with something that turns: bit ty;
					 * [0] coins, [1] plants, [2] conveyors -- anim_of's
					 * 1, 2, 4 -- so coins_turn looks at those alone) */
static int kfd = -1, grabbed;
static unsigned char held[KEY_MAX / 8 + 1];
/* (and pressed since the game last stepped: a tap down and up again
 * between two frames -- quick, when frames are slow -- still a step's
 * press, not lost: a flap missed, he didn't get up there) */
static unsigned char tapped[KEY_MAX / 8 + 1];
#define HELD(k)	((held[(k) >> 3] | tapped[(k) >> 3]) & (1 << ((k) & 7)))

/* what each page had drawn on it over the level: the sprites' boxes
 * (bytes x0 to x1, rows y0 to y1, the screen's) */
struct box { short x0, x1, y0, y1; };
#define NBOX	32
static struct box olds[2][NBOX];
static int nold[2];

static unsigned long vbl0;		/* (the game's clock: the screen's blanks since this) */

static long vbl_ms(unsigned long v)	/* (a blank's time: 16.625 ms each) */
{
	return (long)(v - vbl0) * 133 >> 3;
}

static long vbl_now(void);	/* (the next blank's time) */

static long now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/*
 * The blanks so far (the low 31 bits): read where the kernel keeps them
 * (MACPLUSFB_VBLADDR: no MMU), no system call -- a wait for a blank is a
 * look at it, again and again, no sleep (each a trip through the
 * scheduler, tens of thousands of cycles) and the time free for drawing
 * the level's columns ahead. (An older kernel: asked, as before.)
 */
static volatile unsigned long *vblp;

static unsigned long vbl_count(void)
{
	unsigned long v;

	if (vblp)
		return *vblp & 0x7fffffff;
	ioctl(fbfd, MACPLUSFB_VBLS, &v);
	return v & 0x7fffffff;
}

static long vbl_now(void)
{
	return vbl_ms(vbl_count() + 1);
}

/* ---- the level ---- */

static char (*g)[MAXW + 1];		/* [VROWS]: its characters (aglevels.h's) */
static unsigned short (*lvm)[MAXW + 1];	/* [VROWS]: the level's tiles: the rows of each with
					 * any white -- a bit a row; 0, black. (These two
					 * allocated: levels 256 wide, 15 KB) */
/*
 * The coins turn: their tile (2) and, past the art's 400, three more made
 * from it -- narrower, edge on -- shown in turn, a frame each 6 steps.
 */
#define COIN_T	400
#define SLIDE_T	(COIN_T + 3)		/* (and his own, made here too: sliding, */
#define FLAP_T	(COIN_T + 4)		/* and standing, his ears down: a flap; */
#define LIFT_T	(COIN_T + 5)		/* his arms up, a key held high -- */
#define KEYUP_T	(COIN_T + 6)		/* the key's tile turned, pointing up) */
#define SWAY_T	(COIN_T + 7)		/* (the plants, swaying: each leaning right, then left) */
#define NPLANT	5
#define BELT_T	(SWAY_T + 2 * NPLANT)	/* (a conveyor running: its middle, its ends 4 on, 8 on -- its pattern a
					 * pixel on each time -- it's 4 across) */
static const short plant_t[NPLANT] = { 16, 38, 18, 36, C120 };
#define ART_N	(CRUMB_T + NCRUMBT)	/* (and past those, the caves' tiles, the flames', the
					 * falling block's breaking: agart.h) */
static unsigned short coin_art[7 + 2 * NPLANT + 12][16];
static int belt_ph;			/* (the conveyors: how far they've run) */
static int plant_ph;			/* (the wind: where its gust is) */
static int has_belt;			/* (the level has conveyors: they run) */
static int coin_f;			/* (its frame now: 0 1 2 1) */

static void coin_make(void)
{
	static const char *const art[2][10] = {
		{ "......####......", ".....#....#.....", "....#..##..#....", "....#.#..#.#....",
		  "....#.#..#.#....", "....#.#..#.#....", "....#.#..#.#....", "....#..##..#....",
		  ".....#....#.....", "......####......" },
		{ ".......##.......", "......#..#......", "......#..#......", "......#..#......",
		  "......#..#......", "......#..#......", "......#..#......", "......#..#......",
		  "......#..#......", ".......##......." } };
	static const char *const hero[3][16] = {
		{ "................", "................", "................", "................",
		  "................", "................", "................", "................",
		  "#####.#.####.#..", ".#####.######.#.", ".......######...", "......##.##.##..",
		  "....##.##..##.##", ".......#######..", "........######..", ".......#....####" },
		{ "................", "................", "................", "................",
		  "................", "................", "................", "###.#.####.#.###",
		  "##.#.######.#.##", "#....######....#", "....##.##.##....", "....##.##.##....",
		  "..##.##..##.##..", "..##.######.##..", ".....######.....", "....#......#...." },
		{ "................", "................", "................", "....#......#....",
		  "....#......#....", ".#.##......##.#.", ".#.##......##.#.", ".#..#.####.#..#.",
		  "..##.######.##..", ".....######.....", "....##.##.##....", "....##.##.##....",
		  ".....##..##.....", ".....######.....", ".....######.....", "....#......#...." } };
	int k, r, x;

	for (k = 0; k < 3; k++)
		for (r = 0; r < 16; r++)
			for (x = 0, coin_art[k + 3][r] = 0; x < 16; x++)
				if (hero[k][r][x] == '#')
					coin_art[k + 3][r] |= 0x8000 >> x;
	memcpy(coin_art[0], tiles[tix[2]], sizeof(coin_art[0]));
	/* (the belt's middle, run on k pixels; and its ends, their tread
	 * the same, their rollers kept: the left end's 4 columns, 8 through
	 * the roller's middle rows; the right's the same, mirrored) */
	for (k = 0; k < 4; k++)
		for (r = 0; r < 16; r++) {
			unsigned short w = tiles[tix[125]][r], m = r >= 4 && r <= 7 ? 0x00ff : 0x0fff;

			w = k ? w << k | w >> (16 - k) : w;
			coin_art[7 + 2 * NPLANT + k][r] = w;
			coin_art[11 + 2 * NPLANT + k][r] = (tiles[tix[124]][r] & ~m) | (w & m);
			m = r >= 4 && r <= 7 ? 0xff00 : 0xfff0;
			coin_art[15 + 2 * NPLANT + k][r] = (tiles[tix[126]][r] & ~m) | (w & m);
		}
	for (k = 0; k < NPLANT; k++) {		/* (the plants leaning: right, left) */
		const unsigned short *b = tiles[tix[plant_t[k]]];
		int top = 0;

		while (top < 15 && !b[top])
			top++;
		for (r = 0; r < 16; r++) {
			int lean = r < top + (16 - top) / 2;

			coin_art[7 + 2 * k][r] = lean ? b[r] >> 1 : b[r];
			coin_art[8 + 2 * k][r] = lean ? b[r] << 1 : b[r];
		}
	}
	for (r = 0; r < 16; r++)		/* (the key turned: its right, up) */
		for (x = 0, coin_art[6][r] = 0; x < 16; x++)
			if (tiles[tix[96]][x] & (0x8000 >> (15 - r)))
				coin_art[6][r] |= 0x8000 >> x;
	for (k = 0; k < 2; k++)
		for (r = 0; r < 10; r++)
			for (x = 0, coin_art[k + 1][r + 3] = 0; x < 16; x++)
				if (art[k][r][x] == '#')
					coin_art[k + 1][r + 3] |= 0x8000 >> x;
}

/* (a tile's rows: the art's, or a coin's turning) */
static const unsigned short *tile_bits(int t)
{
	return t >= COIN_T && t < CAVE_T ? coin_art[t - COIN_T] : tiles[tix[t]];
}

/* (the plants that sway: flowers, grass, tall grass, a sprout, the caves'
 * plant -- each one's tile as it stands, or leaning: its upper half a
 * pixel over. A gust goes by, left to right, every 32 columns: as it
 * comes, it leans with it, two turns; back the other way, one; then up.
 * Only those where it is change -- all of them swaying at once, the
 * frame each turn redrew every plant in sight, and the game lagged) */
static int plant(int i, int x)
{
	int d = (plant_ph - x) & 31;

	return d < 2 ? SWAY_T + 2 * i : d == 2 ? SWAY_T + 2 * i + 1 : plant_t[i];
}

static unsigned short tile_rows(int t)
{
	unsigned short m = 0;
	const unsigned short *b = t >= 0 ? tile_bits(t) : NULL;
	int i;

	for (i = 0; b && i < 16; i++)
		if (b[i])
			m |= 1 << i;
	return m;
}

/* (tiles changed, the level's columns and rows: put on each page as it's
 * next drawn) */
#define NTCH	96			/* (the coins turning, the plants, the belts: a screen's of them) */
static unsigned char tch[2][NTCH][2];
static int ntch[2];
static int lw, level;			/* (its columns) */
static int camx, camy;			/* the view's corner: the screen's pixels (2x) of
					 * the level, camx a multiple of 8 */
static int cam_fx, cam_fy, cam_ty;	/* (where it's easing, 1/16; its row's aim) */
static int ocam_fx, ocam_fy;		/* (where it was a step ago) */
static unsigned short dbl[256];		/* (a byte's bits each twice: drawn 2x) */
static int coins, coins_all, keys, keys_all, lives = 3;

/* (the ground: grass, stone, crates, the factory's metal, the castle's
 * stones, steel, brick, the caves' cobbles; conveyors) */
static unsigned char solid_of[128];
#define SOLID(c)	(solid_of[(c) & 127])
static int theme;			/* (the level's: its platforms' look) */
static unsigned char anim_of[128];	/* (what's drawn again as it turns: 1 coins, 2 plants) */

/* (inline, each of these: called dozens of times a step, for him and each
 * foe -- a call each was much of a step's time) */
#define FAST	static inline __attribute__((always_inline))
FAST char at(int x, int y)
{
	if (x < 0 || x >= lw)
		return '#';		/* (the sides: walls) */
	if (y < 0 || y >= VROWS)
		return ' ';		/* (above: sky; below: a fall) */
	return g[y][x];
}

/* a ladder's top: stood on, as a platform (climbed down from) */
FAST int ladder_top(int x, int y)
{
	return at(x, y) == 'H' && at(x, y - 1) != 'H';
}

/* the tile drawn for the level's (x, y): its number, -1 none */
static int ground_tile(int x, int y, char c, int base)
{
	int l = at(x - 1, y) == c || x == 0, r = at(x + 1, y) == c || x == lw - 1;
	int u = y > 0 && at(x, y - 1) == c, d = y == VROWS - 1 || at(x, y + 1) == c;
	int col = !l && !r ? 3 : !l ? 0 : !r ? 2 : 1, row = !u && !d ? 3 : !u ? 0 : !d ? 2 : 1;

	return (5 + row) * 20 + base + col;
}

/* (the caves' cobbles: as ground_tile, from the caves' scene -- its top's
 * middle one of several, and specks within, by where it is) */
static int cave_tile(int x, int y)
{
	static const short top[7] = { C130, C131, C134, C135, C136, C137, C138 };
	static const short foot[3] = { C162, C164, C165 };
	int l = at(x - 1, y) == 'C' || x == 0, r = at(x + 1, y) == 'C' || x == lw - 1;
	int u = y > 0 && at(x, y - 1) == 'C', d = y == VROWS - 1 || at(x, y + 1) == 'C';
	unsigned h = (x * 7 + y * 13) & 31;

	if (!u)
		return !l ? C129 : !r ? C142 : top[(unsigned short)h % 7];
	if (!d)
		return !l ? C161 : !r ? C174 : foot[(unsigned short)h % 3];
	return !l ? C145 : !r ? C158 : h == 3 ? C168 : h == 17 ? C169 : h == 9 ? C216 : h == 26 ? C221 : -1;
}

static int tile_of(int x, int y)
{
	char c = at(x, y);

	switch (c) {
	case '#': return ground_tile(x, y, c, 15);
	case 'B': return ground_tile(x, y, c, 10);
	case 'M': {			/* (the factory's: within, its pattern here and there) */
		int t = ground_tile(x, y, c, 10);

		return t == 131 && ((x * 7 + y * 13) & 7) ? -1 : t + 80;
	}
	case 'R': return ground_tile(x, y, c, 15) + 80;		/* (the castle's) */
	case 'I': return ground_tile(x, y, c, 10) + 160;	/* (steel) */
	case 'K': return ground_tile(x, y, c, 15) + 160;	/* (brick) */
	case 'C': return cave_tile(x, y);
	case '=': {
		static const short pl[5][3] = {	/* (each theme's: its left, middle, right) */
			{ 147, 148, 149 }, { 103, 104, 106 }, { 160, 161, 162 },
			{ C50, C50, C50 }, { 63, 64, 66 } };
		const short *q = pl[theme];

		return at(x - 1, y) != '=' && at(x + 1, y) == '=' ? q[0] :
			at(x + 1, y) != '=' && at(x - 1, y) == '=' ? q[2] : q[1];
	}
	case '{': case '}':		/* (conveyors: to the left, the right) */
		return at(x - 1, y) != c && at(x + 1, y) != c ? 123 :
			BELT_T + ((c == '{' ? belt_ph : -belt_ph) & 3) +
			(at(x - 1, y) != c ? 4 : at(x + 1, y) != c ? 8 : 0);	/* (its ends: 4 on, 8) */
	case 'V': return 166;		/* (spikes, hanging) */
	case 'c': return 13;		/* (to look at: a cloud, */
	case 'z': return 35;		/* a dead tree, */
	case 'l': return 223;		/* a fence, */
	case 'q': return 248;		/* a torch, */
	case 'r': return 12;		/* a gravestone; the caves': */
	case 'j': return C103;		/* a chain, */
	case 'i': return C243;		/* a pillar, */
	case 'e': return C118;		/* a mushroom, */
	case 'a': return C122;		/* a rock, */
	case 'n': return C76;		/* a vent) */
	case 'H': return 80;
	case '^': return 122;
	case 'o': return COIN_T + (coin_f == 3 ? 1 : coin_f);
	case 'k': return 96;
	case 'h': return 41;
	case 'D': return 56;
	case 'O': return 58;		/* (the door, open) */
	case 'x': return 10;
	case ',': return plant(0, x);
	case '"': return plant(1, x);
	case 'g': return plant(2, x);
	case 'y': return plant(3, x);
	case 'p': return plant(4, x);
	case 'm': return 53;
	case '>': return 186;
	case '!': return 185;
	case 'A': return 74;		/* (signs: up there, down there -- what's off the screen) */
	case 'Q': return 75;
	case 'J': return FIRE_T + 10;	/* (flamethrowers: up, down) */
	case 'L': return FIRE_T + 11;
	case 'X': return 71;		/* (a block that falls, a moment after he's on it: */
	case 'Y': return CRUMB_T;	/*  cracking, */
	case 'Z': return CRUMB_T + 1;	/*  cracked more, */
	case 'W': return CRUMB_T + 2;	/*  and shaking, a pixel over) */
	}
	return -1;
}

/* (a tile's row, its bits each twice: 32) */
static unsigned long dbl32(unsigned short v)
{
	return (unsigned long)dbl[v >> 8] << 16 | dbl[v & 0xff];
}

/* (the tiles drawn, each row twice as wide and as the screen has it --
 * worked out the first time a tile's drawn, kept: NTC of them) */
#define NTC	96
static unsigned long tcache[NTC][16];
static short tc_of[ART_N];		/* (its place in tcache, plus 1; 0 not yet) */
static int ntc;

static const unsigned long *tile2(int t)
{
	static const unsigned long black[16] = {
		~0UL, ~0UL, ~0UL, ~0UL, ~0UL, ~0UL, ~0UL, ~0UL,
		~0UL, ~0UL, ~0UL, ~0UL, ~0UL, ~0UL, ~0UL, ~0UL };
	int i, k;

	if (t < 0)
		return black;
	if (!tc_of[t]) {
		static unsigned long spare[16];	/* (the cache full: one not kept) */
		unsigned long *d = ntc < NTC ? tcache[k = ntc++] : spare;

		for (i = 0; i < 16; i++)
			d[i] = ~dbl32(tile_bits(t)[i]);
		if (d == spare)
			return spare;
		tc_of[t] = k + 1;
	}
	return tcache[tc_of[t] - 1];
}

/* the level's tile (tc, ty) into the ring, twice as wide -- in ring a
 * long a row; in ring1 (a byte to the left) a byte, a word, a byte */
static int ring_tile_(int tc, int ty, int turned)
{
	int sl = SLOT(tc), i, o = sl * 4, ob = o ? o - 1 : RB - 1, ob2 = ob ? ob - 1 : RB - 1;
	unsigned char *q = ring + ty * 16 * RS + o, *q1 = ring1 + ty * 16 * RS;
	unsigned char *q4 = ring4 + ty * 16 * RS, *q5 = ring5 + ty * 16 * RS;
	int t = tile_of(tc, ty), a = anim_of[(unsigned char)g[ty][tc] & 127], k;
	unsigned long bit = 1UL << ty;
	const unsigned long *tl;

	for (k = 0; k < 3; k++)		/* (what turns here, if anything) */
		if (a & (1 << k))
			slot_ar[sl][k] |= bit;
		else
			slot_ar[sl][k] &= ~bit;
	unsigned long was[16];
	int old = slot_t[sl][ty], same = turned && old >= -1 && old < ART_N;	/* (a turning
					 * thing's next frame, over its last: else all of it) */

	if (old == t)
		return 0;
	slot_t[sl][ty] = t;
	if (same)			/* (copied: tile2's spare is shared, the cache full) */
		memcpy(was, tile2(old), sizeof(was));
	tl = tile2(t);
	for (i = 0; i < 16; i++, q += RS, q1 += RS, q4 += RS, q5 += RS) {
		unsigned long v = tl[i];

		if (same && v == was[i])
			continue;	/* (a row as it was: a turning thing's mostly are) */

		/* (ring4: the tile's 32 pixels over 5 bytes, the outer two
		 * halves shared with its neighbors; ring5[j]: ring4[j + 1]) */
		q4[ob] = (q4[ob] & 0xf0) | (v >> 28);
		q4[o] = v >> 20, q4[o + 1] = v >> 12, q4[o + 2] = v >> 4;
		q4[o + 3] = (q4[o + 3] & 0x0f) | (v << 4);
		q5[ob2] = (q5[ob2] & 0xf0) | (v >> 28);
		q5[ob] = v >> 20, q5[o] = v >> 12, q5[o + 1] = v >> 4;
		q5[o + 2] = (q5[o + 2] & 0x0f) | (v << 4);
		if (o <= 4) {			/* (their first 4 bytes, again after) */
			q4[RB] = q4[0], q4[RB + 1] = q4[1], q4[RB + 2] = q4[2], q4[RB + 3] = q4[3];
			q5[RB] = q5[0], q5[RB + 1] = q5[1], q5[RB + 2] = q5[2], q5[RB + 3] = q5[3];
		}

		*(unsigned long *)q = v;
		q1[ob] = v >> 24;
		*(unsigned short *)(q1 + o) = v >> 8;
		q1[o + 2] = v;
		if (o == 0) {			/* (the row's first 4 bytes, again after it) */
			*(unsigned long *)(q + RB) = v;
			q1[RB] = q1[0], q1[RB + 1] = q1[1], q1[RB + 2] = q1[2];
		} else if (o == 4)
			q1[RB + 3] = q1[3];
	}
	return 1;
}

/* (a tile drawn whole: scrolling in, a coin taken -- compared row by row, a
 * different tile's rows hardly ever the same, it cost more than it saved) */
static int ring_tile(int tc, int ty)
{
	return ring_tile_(tc, ty, 0);
}

/* (the column being drawn ahead, a few tiles a frame: its next row) */
static int col_pend = -1, col_row;

static void ring_col(int tc)
{
	int ty;

	if (col_pend >= 0 && SLOT(col_pend) == SLOT(tc))
		col_pend = -1;		/* (its slot taken: that one's off) */
	for (ty = 0; ty < VROWS; ty++)
		ring_tile(tc, ty);
	slot_col[SLOT(tc)] = tc;
}

/* the columns in sight in the ring, drawn if they're not (all of them
 * again: all) */
static void ring_need(int all)
{
	int c, k, c0 = camx / 32, c1 = (camx + 511) / 32;

	if (all) {
		for (c = 0; c < RC; c++)
			slot_col[c] = -1;
		memset(slot_t, 0x80, sizeof(slot_t));	/* (-32640 each: no tile) */
		memset(slot_ar, 0, sizeof(slot_ar));
		col_pend = -1;
	}
	if (c1 >= lw)
		c1 = lw - 1;
	for (c = c0, k = SLOT(c0); c <= c1; c++, k = k + 1 == RC ? 0 : k + 1)
		if (slot_col[k] != c)			/* (k: its slot, no divide each time) */
			ring_col(c);
}

/* (a frame's spare time: the next column out of sight, the way he
 * faces, drawn ahead -- so the view's moving on finds it there) */
static void ring_ahead(int dir)
{
	int k, c0 = camx / 32, c1 = (camx + 511) / 32, n;

	if (col_pend < 0)
		for (k = 1; k <= RC - 17; k++) {	/* (the next one not there) */
			int c = dir > 0 ? c1 + k : c0 - k;

			if (c < 0 || c >= lw)
				return;
			if (slot_col[SLOT(c)] != c) {
				col_pend = c;
				col_row = 0;
				slot_col[SLOT(c)] = -1;	/* (not whole till it's done) */
				break;
			}
		}
	if (col_pend < 0)
		return;
	/* (a third of it a frame: drawn whole, a column took most of one) */
	for (n = 0; n < 7 && col_row < VROWS; n++)
		ring_tile(col_pend, col_row++);
	if (col_row == VROWS) {
		slot_col[SLOT(col_pend)] = col_pend;
		col_pend = -1;
	}
}

/* a tile of the level changed: in the ring, and each page drawn again */
static void set_at(int x, int y, char c)
{
	int k;

	g[y][x] = c;
	lvm[y][x] = tile_rows(tile_of(x, y));
	if (x == col_pend)		/* (being drawn ahead: from its top again) */
		col_row = 0;
	if (slot_col[SLOT(x)] == x)
		ring_tile(x, y);
	for (k = 0; k < 2; k++)
		if (ntch[k] < NTCH) {
			tch[k][ntch[k]][0] = x;
			tch[k][ntch[k]++][1] = y;
		} else
			pfull[k] = 1;
}

/* the coins a frame on (each 6 steps): each in the ring drawn again, and
 * those in sight put on each page as it's next drawn */
static int noanim;	/* (a test's, /tmp/agnoanim: nothing turns -- what turning costs) */
static int anim_want, anim_gusts;	/* (turned since the last frame drawn: 1 coins, 2 plants,
					 * 4 conveyors; the gust's steps) */

/* a step's turning: the coins, the gust, the conveyors on -- only counted
 * here, drawn (anim_draw) once a frame: steps run several a frame when it's
 * behind (the Plus: ~17 frames a second, the conveyors on 25 times), and
 * each drew them all, for a frame to show the last -- the more conveyors
 * in sight, the further behind */
static void coins_turn(void)
{
	static int n, bn;

	if (++n >= 6) {
		n = 0;
		coin_f = (coin_f + 1) & 3;
		anim_want |= 1;
		{			/* (and the plants: the gust a column on, with the coins
					 * -- one look over the ring for both; on a tick of its
					 * own, every 4 steps, scrolling across went from 34
					 * frames a second to 26) */
			plant_ph++;
			anim_want |= 2;
			anim_gusts++;
		}
	}
	if (has_belt && ++bn >= 2) {	/* (the conveyors: on a pixel each 2 steps) */
		bn = 0;
		belt_ph++;
		anim_want |= 4;
	}
}

/* what turned since the last frame: in the ring, as it is now, and on each
 * page as it's next drawn (those in sight) */
static void anim_draw(void)
{
	int k, ty, c, c0, c1, want = anim_want, gusts = anim_gusts;

	anim_want = anim_gusts = 0;
	if (!want || noanim)
		return;
	c0 = camx / 32, c1 = (camx + 511) / 32;
	for (k = 0; k < RC; k++) {
		int w = want;

		if ((c = slot_col[k]) < 0)
			continue;
		if ((w & 2) && gusts == 1) {	/* (the plants: only where the gust is do they
					 * change -- the gust a column on; more, any may have) */
			int d = (plant_ph - c) & 31;

			if (d != 0 && d != 2 && d != 3)
				w &= ~2;
		}
		{
			unsigned long rows = (w & 1 ? slot_ar[k][0] : 0) | (w & 2 ? slot_ar[k][1] : 0) |
					     (w & 4 ? slot_ar[k][2] : 0);

			if (!rows)
				continue;	/* (nothing that turns: most columns) */
			for (ty = 0; rows; ty++, rows >>= 1) {
				if (!(rows & 1))
					continue;
				/* (on the pages only if it changed: most plants don't) */
				if (ring_tile_(c, ty, 1) && c >= c0 && c <= c1) {
					int j;

					for (j = 0; j < 2; j++)
						if (ntch[j] < NTCH) {
							tch[j][ntch[j]][0] = c;
							tch[j][ntch[j]++][1] = ty;
						} else
							pfull[j] = 1;
				}
			}
		}
	}
}

/* ---- the things that move: him, the foes ---- */

/* (positions in 1/16 of a pixel, the level's) */
#define PX(v)	((v) >> 4)
enum { M_BLOB, M_BEETLE, M_DRONE, M_BAT, M_FLAME };
#define NMOB	48
static struct mob {
	char kind, dir, dead;		/* (dead: steps left squashed; -1 gone) */
	int x, y, vy, by;		/* (by: a flier's middle) */
	int hx, range, amp;		/* (a drone: its home, how far either side; a bat: how far up and down) */
	int ox, oy;			/* (a step ago: drawn between) */
	int t;
} mob[NMOB];
static int nmob;

/* (the blocks that fall, once he's on one: crumbs_step) */
#define NCRUMB	24
#define CR_CRACK 2			/* (steps from his landing on it: a crack, at
					 * once; */
#define CR_WARN	10			/*  more, and shaking, faster as it goes; */
#define CR_FALL	36			/*  broken, its pieces flying: 0.7 s) */
#define CR_BACK	(CR_FALL + 250)		/* (back) */
static struct { short x, y, t; } crumb[NCRUMB];
static int ncrumb;
/* (a broken one's pieces: bits_step) */
#define NBIT	24
static struct bit { int x, y, vx, vy, ox, oy; short t, tile; } bits[NBIT];
static int nbits;

/* He: the box he's in (10 by 12 pixels, its picture 3 left of it, 4
 * above), its speeds; on the ground, on a ladder; how long since it left
 * the ground and since Jump was pressed (a jump a moment late, or early,
 * still one) */
#define BW	10
#define BH	12
static int bx, by, bvx, bvy, on_ground, climbing, face, coyote, jbuf, jheld;
static int dash_t, dash_cd, dheld;	/* (Option: the slide -- its steps left, and till the next) */
static int flaps, flap_t, fheld;
static int lift_t;			/* (a key taken: held up a moment, as he goes on) */	/* (Space in the air: the flaps this time up, and showing one) */
static int obx, oby;			/* (him a step ago) */
static int dying, won_t, walk_t, msg_t;
static const char *msg;
static int over;			/* (1 game over, 2 won: the title next) */

/* the steps' numbers, per step (1/16 pixel) */
#define ACC	4			/* running: faster */
#define AIRACC	3
#define FRIC	5			/* (let go: slower) */
#define MAXV	36			/* (2.25 pixels a step: 112 a second) */
#define GRAV	6
#define JUMPV	112			/* (nearly 4 tiles: 3 up, with room) */
#define CUTV	40			/* (Jump let go: no faster up than this) */
#define MAXFALL	90
#define CLIMBV	24
#define RUNV	56			/* (Shift: running, 3.5 pixels a step) */
#define DASHV	80			/* (Option: the slide) */
#define DASH_N	22			/* (its steps, at most -- while Option's held) */
#define FLAPV	84			/* (a flap: up, about 2 tiles) */
#define FLAP_N	3			/* (flaps, each time off the ground) */

static void sfx(int hz, int hz2, int ms)
{
	struct nug_note n = { hz, hz2, ms, 200, NUG_FADE };

	nug_notes(&n, 1);
}

/*
 * The view: eased toward him (a little ahead, the way he faces); up and
 * down only once he's landed or is climbing -- not each jump -- or he's
 * near its top or foot. at once: there, no easing (a level's start).
 */
static int cam_hx, cam_vmove;		/* (the view's aim across, within its slack; moving
					 * up or down now) */

static void cam_follow(int at_once)
{
	int sy = PX(by) * 2 - camy, tx, mx = lw * 32 - 512, my = VROWS * 32 - PFH, dy;

	if (dying)
		return;
	/* across: a little ahead the way he faces, with 32 pixels' slack either
	 * way -- a hop or a turn round doesn't move it (each move: the whole
	 * view drawn again) */
	tx = PX(bx) * 2 + BW - 256 + face * 32;
	if (at_once || tx > cam_hx + 32)
		cam_hx = at_once ? tx : tx - 32;
	else if (tx < cam_hx - 32)
		cam_hx = tx + 32;
	cam_hx = cam_hx < 0 ? 0 : cam_hx > mx ? mx : cam_hx;
	/* up and down: once he's landed (or climbs, or nears an edge); and then
	 * only if it's 24 pixels off, quickly -- a few frames, not many */
	if (on_ground || climbing || sy < 72 || sy > PFH - 72)
		cam_ty = PX(by) * 2 - 200;
	cam_ty = cam_ty < 0 ? 0 : cam_ty > my ? my : cam_ty;
	dy = (cam_ty << 4) - cam_fy;
	if (dy > 24 * 16 || dy < -24 * 16)
		cam_vmove = 1;
	else if (dy < 2 * 16 && dy > -2 * 16)
		cam_vmove = 0;
	if (at_once) {
		cam_fx = cam_hx << 4;
		cam_fy = cam_ty << 4;
	} else {
		cam_fx += ((cam_hx << 4) - cam_fx) >> 3;	/* (an eighth of the way: a shift,
							 * not a library divide) */
		if (cam_vmove)
			cam_fy += dy >> 2;
	}
	if (at_once) {			/* (else each frame's: drawn between steps) */
		ocam_fx = cam_fx, ocam_fy = cam_fy;
		camx = (cam_fx >> 4) & ~3;
		camy = (cam_fy >> 4) & ~1;
		ring_need(0);
	}
}

static int test_x;			/* (/tmp/agx: a test's start, its column) */

static void start_level(int l)
{
	int x, y;

	level = l;
	lw = levels[l].w;
	theme = levels[l].theme;
	memset(tc_of, 0, sizeof(tc_of));	/* (the tiles drawn: this level's, kept) */
	ntc = 0;
	if (lw > MAXW)
		lw = MAXW;
	coins = coins_all = keys = keys_all = 0;
	nmob = has_belt = ncrumb = nbits = 0;
	for (y = 0; y < VROWS; y++) {
		const char *r = levels[l].row[y];	/* (its runs: mkaglevels.py's) */

		memset(g[y], ' ', lw);
		for (x = 0; *r && x < lw; )
			if (*r == '~' && r[1] && r[2]) {
				int n = r[1] - 32;

				while (n-- > 0 && x < lw)
					g[y][x++] = r[2];
				r += 3;
			} else
				g[y][x++] = *r++;
		g[y][lw] = 0;
		for (x = 0; x < lw; x++) {
			char c = g[y][x];
			int k = c == 'w' ? M_BLOB : c == 'b' ? M_BEETLE : c == 'f' || c == 'F' ? M_DRONE :
				c == 'v' || c == 'U' ? M_BAT : c == 'J' || c == 'L' ? M_FLAME : -1;

			if (c == 'o')
				coins_all++;
			if (c == 'k')
				keys_all++;
			if (c == '{' || c == '}')
				has_belt = 1;
			if (c == 'P') {
				bx = (x * 16 + 3) << 4;
				by = (y * 16 + 4) << 4;
				g[y][x] = ' ';
			}
			if (k >= 0 && nmob < NMOB) {
				struct mob *m = &mob[nmob++];

				memset(m, 0, sizeof(*m));
				m->kind = k;
				m->x = (x * 16) << 4;
				m->y = m->by = (y * 16) << 4;
				m->dir = x & 1 ? 1 : -1;
				m->t = x * 5;
				m->hx = m->x;		/* (f: 4 tiles either side, F: 8; v: 1.5 up and down, U: 4) */
				m->range = (c == 'F' ? 8 * 16 : 4 * 16) << 4;
				m->amp = c == 'U' ? 64 : 24;
				if (k == M_FLAME) {	/* (the nozzle stays, a tile; its flame a foe:
							 * up or down, how long found as it starts) */
					m->dir = c == 'J' ? -1 : 1;
					m->t = 0;
					m->range = 0;
				} else
					g[y][x] = ' ';
			}
		}
	}
	if (test_x > 0 && test_x < lw) {	/* (a test's: started over that column, up high) */
		bx = (test_x * 16 + 3) << 4;
		by = (2 * 16) << 4;
	}
	bvx = bvy = 0;
	on_ground = climbing = dying = won_t = 0;
	coyote = jbuf = 0;
	dash_t = dash_cd = flaps = flap_t = lift_t = 0;
	face = 1;
	for (y = 0; y < VROWS; y++)		/* (the tiles' rows with white in them; none
						 * past the level's end -- ag_plan_row reads on) */
		for (x = 0; x <= MAXW; x++)
			lvm[y][x] = x < lw ? tile_rows(tile_of(x, y)) : 0;
	ntch[0] = ntch[1] = 0;
	cam_ty = PX(by) * 2 - 200;
	cam_follow(1);
	ring_need(1);
	obx = bx, oby = by;		/* (nothing drawn between: it's new) */
	for (x = 0; x < nmob; x++)
		mob[x].ox = mob[x].x, mob[x].oy = mob[x].y;
	pfull[0] = pfull[1] = 1;
	msg = NULL;			/* (the status line's own: "Level 2: ...", from the start) */
	msg_t = 0;
}

/* (a box's tiles, in pixels x0 to x1, y0 to y1 -- inclusive -- any so) */
FAST int box_solid(int x0, int y0, int x1, int y1)
{
	int x, y;

	for (y = y0 >> 4; y <= y1 >> 4; y++)
		for (x = x0 >> 4; x <= x1 >> 4; x++)
			if (SOLID(at(x, y)))
				return 1;
	return 0;
}

/* (the tile under a foot at pixel x, the row y: stood on?) */
FAST int floor_at(int x, int y)
{
	char c = at(x >> 4, y >> 4);

	return SOLID(c) || c == '=' || ladder_top(x >> 4, y >> 4);
}

/* (a row's top, at pixel y, under pixels x0 to x1: to stand on -- a
 * platform or a ladder's top only if not going down through it) */
FAST int standable(int x0, int x1, int y, int down)
{
	char a = at(x0 >> 4, y >> 4), b = at(x1 >> 4, y >> 4);

	if (SOLID(a) || SOLID(b))
		return 1;
	return !down && (floor_at(x0, y) || floor_at(x1, y));
}

/* ---- his step ---- */

static int demo;			/* (a test's, /tmp/agdemo: he runs, to and fro, and
					 * can't die -- the level again instead) */
static void start_level(int l);

/*
 * The blocks that fall (X): stood on, one waits 2 s -- shaking (Z) its
 * last 0.8 -- then goes; back 5 s later, once he's not where it was (or
 * a way he needed back would be gone for good)
 */

/* the pieces of a block broken (its quarters, rubble): flying, falling,
 * each its own sprite, gone off the bottom (or after 2 s) */

static void bits_burst(int cx, int cy)
{
	static const signed char v[6][3] = {	/* (quarter or rubble: vx, vy, tile) */
		{ -14, -46, 3 }, { 14, -46, 4 }, { -20, -24, 5 }, { 20, -24, 6 },
		{ -6, -60, 7 }, { 8, -54, 8 } };
	int i;

	for (i = 0; i < 6 && nbits < NBIT; i++) {
		struct bit *b = &bits[nbits++];

		b->x = b->ox = (cx * 16) << 4;
		b->y = b->oy = (cy * 16) << 4;
		b->vx = v[i][0] + ((cx * 7 + i * 5) & 7) - 3;	/* (a little each its own) */
		b->vy = v[i][1];
		b->t = 0;
		b->tile = CRUMB_T + v[i][2];
	}
}

static void bits_step(void)
{
	int i;

	for (i = 0; i < nbits; i++) {
		struct bit *b = &bits[i];

		b->ox = b->x, b->oy = b->y;
		b->vy += GRAV;
		if (b->vy > MAXFALL)
			b->vy = MAXFALL;
		b->x += b->vx;
		b->y += b->vy;
		if (++b->t > 100 || PX(b->y) > VROWS * 16 + 16)
			bits[i--] = bits[--nbits];	/* (gone: the last in its place, looked at next) */
	}
}

static void crumb_start(int x, int y)
{
	int i;

	if (at(x, y) != 'X' || ncrumb == NCRUMB)
		return;
	for (i = 0; i < ncrumb; i++)
		if (crumb[i].x == x && crumb[i].y == y)
			return;
	crumb[ncrumb].x = x, crumb[ncrumb].y = y, crumb[ncrumb++].t = 0;
}

static void crumbs_step(void)
{
	int i;

	for (i = 0; i < ncrumb; i++) {
		int x = crumb[i].x, y = crumb[i].y, t = ++crumb[i].t;

		if (t == CR_CRACK)
			set_at(x, y, 'Y');
		else if (t >= CR_WARN && t < CR_FALL) {
			/* (shaking: a pixel over and back, every 4 steps, then 2) */
			int every = t < CR_FALL - 12 ? 4 : 2;

			if (!((t - CR_WARN) % every))
				set_at(x, y, ((t - CR_WARN) / every) & 1 ? 'W' : 'Z');
		} else if (t == CR_FALL) {
			set_at(x, y, ' ');
			bits_burst(x, y);
			sfx(180, 50, 160);
		} else if (t >= CR_BACK) {
			int x0 = PX(bx) >> 4, x1 = (PX(bx) + BW - 1) >> 4;
			int y0 = PX(by) >> 4, y1 = (PX(by) + BH - 1) >> 4;

			if (x >= x0 && x <= x1 && y >= y0 && y <= y1)
				continue;	/* (he's there: when he isn't) */
			set_at(x, y, 'X');
			crumb[i--] = crumb[--ncrumb];
		}
	}
}

static void die(void)
{
	if (dying || won_t || over)	/* (over: the game's done -- the frame's
					 * last steps don't die again) */
		return;
	if (demo) {
		start_level(level);
		return;
	}
	dying = 70;			/* (a hop, a fall off the screen, then again) */
	bvy = -70;
	bvx = 0;
	climbing = 0;
	sfx(330, 80, 500);
}

static void take(int x, int y)
{
	char c = at(x, y);

	if (c == 'o') {
		set_at(x, y, ' ');
		coins++;
		nug_play("T300 V5 B6/32 E7/16");
	} else if (c == 'k') {
		set_at(x, y, ' ');
		if (++keys == keys_all) {
			int dx, dy;		/* (every door: open -- row by row; each cell's
						 * row and column a divide and a remainder, the
						 * 68000's slowest, was a lurch at the last key) */

			for (dy = 0; dy < VROWS; dy++)
				for (dx = 0; dx < lw; dx++)
					if (g[dy][dx] == 'D')
						set_at(dx, dy, 'O');
			msg = "All the keys: the door's open!";
			nug_play("T300 V6 E6/32 G6/32 C7/16");	/* (short: a sound costs the game ~10% while it plays) */
		} else {
			msg = "A key!";
			nug_play("T300 V6 G5/32 C6/16");
		}
		msg_t = 100;
		lift_t = 15;		/* (0.3 s: enough to see he has it; held up as
					 * he goes: not a stop -- stopped, he'd
					 * drop down a hole he was jumping, or into a foe) */
	} else if (c == 'h') {
		set_at(x, y, ' ');
		if (lives < 5)
			lives++;
		msg = "A life!";
		msg_t = 80;
		nug_play("T300 V6 G6/32 E7/16");
	} else if (c == 'O' && !won_t) {
		won_t = 90;
		msg = level + 1 < NLEVEL ? "Out!" : "Super Action Guy wins!";
		msg_t = 90;
		nug_play("T180 V6 C6/16 E6/16 G6/16 C7/16 G6/16 C7/4");
	}
}

static void guy_step(void)
{
	int left = HELD(KEY_LEFT) || HELD(KEY_A), right = HELD(KEY_RIGHT) || HELD(KEY_D);
	int up = HELD(KEY_UP) || HELD(KEY_W), down = HELD(KEY_DOWN) || HELD(KEY_S);
	int jump = HELD(KEY_SPACE) || HELD(KEY_UP) || HELD(KEY_W) || HELD(KEY_Z);
	int run = HELD(KEY_LEFTSHIFT) || HELD(KEY_RIGHTSHIFT), top = run ? RUNV : MAXV;
	int opt = HELD(KEY_LEFTALT) || HELD(KEY_RIGHTALT), fly = HELD(KEY_SPACE) || HELD(KEY_Z) ||
	    HELD(KEY_W) || HELD(KEY_UP);	/* (W as Space: the jump, and the flap in the air) */
	int dpress = opt && !dheld, fpress = fly && !fheld;
	int cx, ny, nx, x0, x1, y, oy;

	dheld = opt;
	fheld = fly;
	if (lift_t)				/* (a key held up a moment, as he moves) */
		lift_t--;

	if (over)
		return;
	if (dying) {			/* (falling, through everything) */
		bvy += GRAV;
		by += bvy;
		if (--dying == 0) {
			if (--lives <= 0) {
				over = 1;
				return;
			}
			start_level(level);
		}
		return;
	}
	if (won_t) {
		if (--won_t == 0) {
			if (level + 1 < NLEVEL)
				start_level(level + 1);
			else
				over = 2;
		}
		return;
	}
	if (flap_t)
		flap_t--;
	if (dash_cd)
		dash_cd--;
	if (dash_t && (!opt || !--dash_t))
		dash_t = 0;			/* (Option let go, or the slide's run out) */
	if (jump && !jheld)
		jbuf = 6;			/* (pressed: a jump for the next 6 steps) */
	else if (jbuf)
		jbuf--;
	cx = PX(bx) + BW / 2;
	/* the ladder: Up or Down at one (Down: from the top of one too) */
	if (!climbing && ((up && at(cx >> 4, (PX(by) + BH / 2) >> 4) == 'H') ||
			  (down && on_ground && ladder_top(cx >> 4, (PX(by) + BH) >> 4)))) {
		climbing = 1;
		bx = (((cx >> 4) * 16 + 8 - BW / 2)) << 4;	/* (on it, in the middle) */
		bvx = 0;
		jbuf = 0;
	}
	if (climbing) {
		dash_t = flaps = flap_t = 0;
		bvy = up ? -CLIMBV : down ? CLIMBV : 0;
		ny = by + bvy;
		/* (off its top: standing on it; off its foot: let go) */
		if (at(cx >> 4, (PX(ny) + BH - 1) >> 4) != 'H' && at(cx >> 4, (PX(ny) + BH / 2) >> 4) != 'H') {
			climbing = 0;
			if (bvy < 0)		/* (up off the top: onto it) */
				ny = (((PX(ny) + BH) >> 4) * 16 + 16 - BH) << 4;
		}
		if (down && floor_at(cx, PX(ny) + BH) && !ladder_top(cx >> 4, (PX(ny) + BH) >> 4) &&
		    at(cx >> 4, (PX(ny) + BH) >> 4) != 'H')
			climbing = 0;	/* (down onto the ground) */
		by = ny;
		if (jbuf && (left || right)) {	/* (a jump off it, sideways) */
			climbing = 0;
			bvy = -JUMPV * 3 / 4;
			jbuf = 0;
		}
		walk_t += bvy != 0;
		jheld = jump;
		goto hits;
	}
	/* the slide: Option on the ground -- fast, low, ahead; on while
	 * it's held, a moment at most; it knocks out what it meets */
	if (dpress && on_ground && !dash_cd) {
		dash_t = DASH_N;
		dash_cd = DASH_N + 10;
		sfx(260, 120, 90);
	}
	/* running (Shift: faster) */
	if (dash_t)
		bvx = face * DASHV;
	else if (left && !right) {
		bvx -= on_ground ? ACC : AIRACC;
		face = -1;
	} else if (right && !left) {
		bvx += on_ground ? ACC : AIRACC;
		face = 1;
	} else if (bvx > 0)
		bvx = bvx > FRIC ? bvx - FRIC : 0;
	else if (bvx < 0)
		bvx = bvx < -FRIC ? bvx + FRIC : 0;
	if (!dash_t && bvx > top)		/* (past it -- a slide, Shift let go: slowing) */
		bvx = bvx - 8 > top ? bvx - 8 : top;
	if (!dash_t && bvx < -top)
		bvx = bvx + 8 < -top ? bvx + 8 : -top;
	/* jumping: from the ground, or just off it */
	coyote = on_ground ? 6 : coyote ? coyote - 1 : 0;
	if (jbuf && coyote) {
		bvy = -JUMPV;
		jbuf = coyote = 0;
		on_ground = 0;
		dash_t = 0;			/* (out of a slide: its speed kept a moment) */
		sfx(380, 760, 70);
	} else if (fpress && !on_ground && flaps < FLAP_N) {
		bvy = -FLAPV;			/* (in the air: his ears flap -- up, 3 times) */
		flaps++;
		flap_t = 14;
		jbuf = 0;
		sfx(620, 900 + flaps * 120, 45);
	}
	if (!jump && !flap_t && bvy < -CUTV)	/* (let go early: a smaller jump) */
		bvy = -CUTV;
	jheld = jump;
	bvy += GRAV;
	if (bvy > MAXFALL)
		bvy = MAXFALL;
	/* across (a conveyor under him: carried), then up or down: stopped by blocks */
	nx = bx + bvx;
	if (on_ground) {	/* (either foot on it: carried right off its end) */
		int fy = (PX(by) + BH) >> 4;
		char ul = at(PX(bx) >> 4, fy), ur = at((PX(bx) + BW - 1) >> 4, fy);

		nx += ul == '{' || ur == '{' ? -20 : ul == '}' || ur == '}' ? 20 : 0;
	}
	if (box_solid(PX(nx), PX(by), PX(nx) + BW - 1, PX(by) + BH - 1)) {
		nx = nx > bx ? ((((PX(nx) + BW - 1) >> 4) * 16 - BW) << 4) : ((((PX(nx) >> 4) + 1) * 16) << 4);
		bvx = 0;
		dash_t = 0;
	}
	bx = nx;
	x0 = PX(bx);
	x1 = x0 + BW - 1;
	oy = PX(by) + BH;			/* (just under the feet, before) */
	ny = by + bvy;
	if (bvy > 0) {				/* (each row's top passed: stood on?) */
		for (y = (oy + 15) & ~15; y <= PX(ny) + BH; y += 16)
			if (standable(x0, x1, y, down)) {
				ny = (y - BH) << 4;
				bvy = 0;
				break;
			}
	} else if (bvy < 0 && box_solid(x0, PX(ny), x1, PX(ny))) {
		ny = (((PX(ny) >> 4) + 1) * 16) << 4;	/* (a head bumped) */
		bvy = 0;
	}
	by = ny;
	on_ground = bvy >= 0 && !((PX(by) + BH) & 15) && standable(x0, x1, PX(by) + BH, down);
	if (on_ground) {
		flaps = flap_t = 0;
		bvy = 0;
		by = PX(by) << 4;		/* (on it exactly: no creeping down) */
		walk_t += bvx != 0;
		crumb_start(x0 >> 4, (PX(by) + BH) >> 4);	/* (a block that falls: under either foot) */
		crumb_start(x1 >> 4, (PX(by) + BH) >> 4);
	}
hits:
	if (demo && PX(by) + BH > 17 * 16 && bvy > 0) {	/* (the test's demo: no pits -- level 1's
						 * ground's height, all the way: it only scrolls) */
		by = (17 * 16 - BH) << 4;
		bvy = 0;
		on_ground = 1;
	}
	if (PX(by) > VROWS * 16 + 8) {		/* (fell) */
		die();
		return;
	}
	/* what it's touching: taken; spikes (their lower half) */
	{
		int tx, ty, yy0 = PX(by), yy1 = PX(by) + BH - 1;

		for (ty = yy0 >> 4; ty <= yy1 >> 4; ty++)
			for (tx = PX(bx) >> 4; tx <= (PX(bx) + BW - 1) >> 4; tx++) {
				if (at(tx, ty) == '^' && yy1 >= ty * 16 + 8)
					die();
				if (at(tx, ty) == 'V' && yy0 < ty * 16 + 8)
					die();		/* (spikes overhead: their upper half) */
				take(tx, ty);
			}
	}
	cam_follow(0);
}

/* ---- the foes' step ---- */

static const signed char wave[16] = { 0, 6, 11, 15, 16, 15, 11, 6, 0, -6, -11, -15, -16, -15, -11, -6 };

static void mob_step(struct mob *m)
{
	int speed = m->kind == M_BLOB ? 12 : m->kind == M_BEETLE ? 20 : 14, nx, x0, y1;

	m->t++;
	if (m->dead) {
		if (m->dead > 0)
			m->dead--;
		if (!m->dead)
			m->dead = -1;
		return;
	}
	if (m->kind == M_FLAME) {
		if (!m->range) {	/* (its length: to what's solid, 5 at most; facing
					 * another flamethrower, its share of the way) */
			int tx = PX(m->x) >> 4, ty = PX(m->y) >> 4, n = 0;
			char e;

			while (n < 8 && !SOLID(e = at(tx, ty + m->dir * (n + 1))))
				n++;
			e = at(tx, ty + m->dir * (n + 1));
			if (e == (m->dir < 0 ? 'L' : 'J'))
				n = m->dir < 0 ? n / 2 : (n + 1) / 2;
			m->range = n < 1 ? 1 : n > 5 ? 5 : n;
		}
		return;
	}
	if (m->kind == M_BAT) {		/* (a big patrol, slower) */
		m->y = m->by + wave[(m->t >> (m->amp > 24 ? 3 : 2)) & 15] * m->amp;
		return;
	}
	nx = m->x + m->dir * speed;
	x0 = PX(nx) + 2;
	if (m->kind == M_DRONE) {
		if (box_solid(x0, PX(m->y) + 3, x0 + 11, PX(m->y) + 12) ||
		    (m->dir > 0 ? nx > m->hx + m->range : nx < m->hx - m->range))
			m->dir = -m->dir;
		else
			m->x = nx;
		m->y = m->by + wave[(m->t >> 2) & 15] * 3;
		return;
	}
	/* walkers: stand, or fall; walk, turn at a wall or an edge */
	y1 = PX(m->y) + 16;			/* (just under its feet) */
	if (!(y1 & 15) && (floor_at(PX(m->x) + 3, y1) || floor_at(PX(m->x) + 12, y1)))
		m->vy = 0;
	else {
		int y;

		m->vy += GRAV;
		if (m->vy > MAXFALL)
			m->vy = MAXFALL;
		m->y += m->vy;
		for (y = (y1 + 15) & ~15; y <= PX(m->y) + 16; y += 16)
			if (floor_at(PX(m->x) + 3, y) || floor_at(PX(m->x) + 12, y)) {
				m->y = (y - 16) << 4;
				m->vy = 0;
				break;
			}
		if (PX(m->y) > VROWS * 16 + 16) {
			m->dead = -1;
			return;
		}
	}
	if (m->vy == 0) {
		int fx = m->dir > 0 ? x0 + 12 : x0 - 1;

		if (box_solid(x0, PX(m->y) + 4, x0 + 11, PX(m->y) + 15) || !floor_at(fx, PX(m->y) + 16))
			m->dir = -m->dir;
		else
			m->x = nx;
	}
}

/* a flamethrower's now: 0 off, 1 about to (a spark at its mouth), 2 on --
 * 3.2 s round, 1.2 of it burning; those along a row a beat apart, one
 * facing down half a round from the one facing up */
#define FL_ROUND	160
static int flame_state(const struct mob *m)
{
	int s = (m->t + (PX(m->x) >> 4) * 20 + (m->dir > 0 ? FL_ROUND / 2 : 0)) % FL_ROUND;

	return s < 84 ? 0 : s < 100 ? 1 : 2;
}

/* how far it reaches now, burning: shooting out, a tile each 3 steps; at
 * its end, drawn back in, a tile each 2 */
static int flame_len(const struct mob *m)
{
	int s = (m->t + (PX(m->x) >> 4) * 20 + (m->dir > 0 ? FL_ROUND / 2 : 0)) % FL_ROUND, n;

	if (s < 100)
		return 0;
	n = (s - 100) / 3 + 1;
	if (n > (FL_ROUND - s + 1) / 2)
		n = (FL_ROUND - s + 1) / 2;
	return n < 1 ? 1 : n > m->range ? m->range : n;
}

/* He against the foes: on top of a walker, a stomp; else hurt */
static void mob_hits(void)
{
	int i, ax0 = PX(bx), ay0 = PX(by), ax1 = ax0 + BW, ay1 = ay0 + BH;

	if (dying || won_t || demo)	/* (the test's demo: through them -- it only scrolls) */
		return;
	for (i = 0; i < nmob; i++) {
		struct mob *m = &mob[i];
		int x0 = PX(m->x) + 2, x1 = x0 + 12, y0 = PX(m->y) + (m->kind <= M_BEETLE ? 5 : 3), y1 = y0 + 10;

		if (m->kind == M_FLAME) {	/* (burning: its column, a little in from its edges) */
			int len = flame_len(m), top = m->dir < 0 ? PX(m->y) - len * 16 + 3 : PX(m->y) + 16,
			    bot = m->dir < 0 ? PX(m->y) : PX(m->y) + 16 + len * 16 - 3;

			if (flame_state(m) == 2 && ax1 > PX(m->x) + 3 && ax0 < PX(m->x) + 13 &&
			    ay1 > top && ay0 < bot)
				die();
			continue;
		}
		if (m->dead || ax1 <= x0 || ax0 >= x1 || ay1 <= y0 || ay0 >= y1)
			continue;
		if (dash_t) {			/* (slid into: knocked out) */
			m->dead = m->kind <= M_BEETLE ? 25 : 12;
			sfx(240, 120, 90);
		} else if (bvy > 0 && ay1 - PX(bvy) <= y0 + 4 && m->kind != M_DRONE) {
			m->dead = m->kind <= M_BEETLE ? 25 : 12;	/* (squashed a moment, then gone) */
			bvy = jheld ? -JUMPV : -64;
			flaps = 0;		/* (and his flaps back) */
			sfx(240, 120, 90);
		} else
			die();
	}
}

/* ---- drawing ---- */

static unsigned short rev16(unsigned short v)
{
	v = (v >> 1 & 0x5555) | (v & 0x5555) << 1;
	v = (v >> 2 & 0x3333) | (v & 0x3333) << 2;
	v = (v >> 4 & 0x0f0f) | (v & 0x0f0f) << 4;
	return v >> 8 | v << 8;
}

/* a tile drawn as a sprite on page p at pixel x, the playfield's row y:
 * its white, and black round it (a pixel's outline, so it stands out on
 * the tiles); flipped across for -1. Where it went: olds. */

/* (a frame as drawn: its rows twice as wide -- what it covers, and its
 * black within that -- each flip; worked out the first time it's drawn) */
#define NSC	48
static struct sc {
	short t, flip;
	unsigned long m[16], v[16];
} sc[NSC];
static int nsc;
static unsigned char sc_ix[ART_N][2];	/* (each tile's and flip's: its slot + 1, or 0) */

static const struct sc *sc_get(int t, int flip)
{
	struct sc *c;
	int i, r;

	flip = !!flip;
	if (sc_ix[t][flip])
		return &sc[sc_ix[t][flip] - 1];
	i = nsc < NSC ? nsc++ : NSC - 1;	/* (full: the last, again) */
	c = &sc[i];
	if (i == NSC - 1 && c->t >= 0 && sc_ix[c->t][c->flip] == NSC)
		sc_ix[c->t][c->flip] = 0;
	sc_ix[t][flip] = i + 1;
	c->t = t;
	c->flip = flip;
	for (r = 0; r < 16; r++) {
		const unsigned short *b = tile_bits(t);
		unsigned short w = b[r], m = w | w << 1 | w >> 1;

		if (r)
			m |= b[r - 1];
		if (r < 15)
			m |= b[r + 1];	/* (the outline: the white, grown by one) */
		if (flip)
			w = rev16(w), m = rev16(m);
		c->m[r] = dbl32(m);
		c->v[r] = dbl32(m & ~w);	/* (black: within, not white) */
	}
	return c;
}

/* (a sprite's row on the screen: q's 5 bytes, m off and v on -- bytes
 * 0-3 in am and av, 1-4 in bm and bv; the long on the even address) */
static inline void sp_line(unsigned char *q, int odd, unsigned long am, unsigned long av,
			   unsigned long bm, unsigned long bv)
{
	if (!odd) {
		unsigned long *l = (unsigned long *)q;

		*l = (*l & ~am) | av;
		if ((unsigned char)bm)		/* (byte 4: only when the shift reaches it) */
			q[4] = (q[4] & ~(unsigned char)bm) | (unsigned char)bv;
	} else {
		unsigned long *l = (unsigned long *)(q + 1);
		unsigned char m0 = am >> 24;

		if (m0)				/* (byte 0: only if it has any) */
			q[0] = (q[0] & ~m0) | (unsigned char)(av >> 24);
		*l = (*l & ~bm) | bv;
	}
}

/*
 * (a frame shifted right sh pixels as drawn: each row's mask and ink as
 * bytes 0-3 (a) and 1-4 (b) -- worked out once, not shifted again each
 * row each frame: variable shifts are 2 cycles a bit on the 68000. NSS
 * of them, the oldest made again when full)
 */
#define NSS	32
static struct ss {
	short t;
	unsigned char flip, sh, used;
	unsigned long am[16], av[16], bm[16], bv[16];
} ss[NSS];
static int nss_next;
static unsigned char ss_ix[ART_N][2][8];	/* (its slot + 1, or 0) */

static const struct ss *ss_get(int t, int flip, int sh)
{
	struct ss *e;
	const struct sc *c;
	int i = ss_ix[t][flip][sh], r;

	if (i)
		return &ss[i - 1];
	i = nss_next;
	nss_next = nss_next + 1 == NSS ? 0 : nss_next + 1;
	e = &ss[i];
	if (e->used)			/* (its old one: forgotten) */
		ss_ix[e->t][e->flip][e->sh] = 0;
	e->used = 1;
	c = sc_get(t, flip);
	e->t = t, e->flip = flip, e->sh = sh;
	for (r = 0; r < 16; r++) {
		e->am[r] = c->m[r] >> sh, e->av[r] = c->v[r] >> sh;
		e->bm[r] = c->m[r] << (8 - sh), e->bv[r] = c->v[r] << (8 - sh);
	}
	ss_ix[t][flip][sh] = i + 1;
	return e;
}

static void sprite(unsigned char *p, int x, int y, int t, int flip)
{
	const struct sc *c;
	int r, b, bx0, sh, k = back;

	/* (the level's pixels to the screen's: twice, from the view's corner) */
	x = x * 2 - camx;
	y = y * 2 - camy;
	if (x <= -32 || x >= 512 || y <= -32 || y >= PFH)
		return;
	flip = !!flip;
	bx0 = x >> 3;
	sh = x & 7;
	if (bx0 >= 0 && bx0 + 5 <= 64 && y >= 0 && y + 32 <= PFH) {
		/* all of it on the screen: its rows as worked out, no shifts */
		const struct ss *e = ss_get(t, flip, sh);
		unsigned char *q = p + PF + y * 64 + bx0;
		int odd = bx0 & 1;

		for (r = 0; r < 16; r++, q += 128)
			if (e->am[r] | e->bm[r]) {
				sp_line(q, odd, e->am[r], e->av[r], e->bm[r], e->bv[r]);
				sp_line(q + 64, odd, e->am[r], e->av[r], e->bm[r], e->bv[r]);
			}
		goto drawn;
	}
	c = sc_get(t, flip);
	{
		/* its rows' 5 bytes as a long and a byte (the long on the even
		 * address): two shifts a row. Part off the screen at the side:
		 * those bytes masked off (written back as they were -- the next
		 * or the last row's, nothing drawn there); at the top or foot:
		 * those rows left out */
		unsigned long ka = ~0UL, kb = ~0UL;
		unsigned char *q = p + PF + y * 64 + bx0;
		int odd = bx0 & 1;

		if (bx0 < 0 || bx0 + 5 > 64) {
			ka = kb = 0;
			for (b = 0; b < 5; b++)	/* (bytes 0-4: on the screen?) */
				if (bx0 + b >= 0 && bx0 + b < 64) {
					if (b < 4)
						ka |= 0xffUL << (24 - 8 * b);	/* bytes 0-3 */
					if (b > 0)
						kb |= 0xffUL << (32 - 8 * b);	/* bytes 1-4 */
				}
		}
		for (r = 0; r < 16; r++, q += 128) {
			unsigned long m = c->m[r], v = c->v[r], am, av, bm, bv;
			int yy = y + 2 * r;

			if (!m || yy <= -2 || yy >= PFH)
				continue;
			am = (m >> sh) & ka, av = (v >> sh) & ka;		/* bytes 0-3 */
			bm = (m << (8 - sh)) & kb, bv = (v << (8 - sh)) & kb;	/* bytes 1-4 */
			if (yy >= 0)
				sp_line(q, odd, am, av, bm, bv);
			if (yy + 1 < PFH)
				sp_line(q + 64, odd, am, av, bm, bv);
		}
	}
drawn:
	if (nold[k] < NBOX) {
		struct box *o = &olds[k][nold[k]++];

		o->x0 = bx0 < 0 ? 0 : bx0;
		o->x1 = bx0 + 5 > 64 ? 64 : bx0 + 5;
		o->y0 = y < 0 ? 0 : y;
		o->y1 = y + 32 > PFH ? PFH : y + 32;
	} else
		pfull[k] = 1;
}

/* (n bytes, d and s both odd or both even: a sprite's few, not memcpy's
 * call a row) */
static inline void cpy(unsigned char *d, const unsigned char *s, int n)
{
	if ((long)d & 1) {
		if (n <= 0)
			return;
		*d++ = *s++;
		n--;
	}
	for (; n >= 4; n -= 4, d += 4, s += 4)
		*(unsigned long *)d = *(const unsigned long *)s;
	if (n & 2) {
		*(unsigned short *)d = *(const unsigned short *)s;
		d += 2, s += 2;
	}
	if (n & 1)
		*d = *s;
}

/* (page p's rows y0 to y1 of bytes x0 to x1, the view's, from the ring
 * -- ring1 when the view starts on an odd byte, so the copy's even to
 * even: a row in one copy, or two where it wraps round) */
/* (n bytes, n 1 to 5, from s to d, both odd or both even: 5 as a long and
 * a byte -- two writes, not five: each of the screen's is slow, shared
 * with the video -- else byte moves) */
static inline void cpy5(unsigned char *d, const unsigned char *s, int n)
{
	if (n == 5) {
		if (!((long)d & 1)) {
			*(unsigned long *)d = *(const unsigned long *)s;
			d[4] = s[4];
		} else {
			d[0] = s[0];
			*(unsigned long *)(d + 1) = *(const unsigned long *)(s + 1);
		}
		return;
	}
	switch (n) {
	case 5: d[4] = s[4];	/* (and on) */
	case 4: d[3] = s[3];
	case 3: d[2] = s[2];
	case 2: d[1] = s[1];
	case 1: d[0] = s[0];
	}
}

static int draw_moved;			/* (the last frame's view moved: its cost so reckoned --
					 * 2 up or down: what was there made black first, a
					 * third more than across) */
static int draw_full;			/* (and it was drawn whole -- a level's start, back
					 * from the menu: its cost not reckoned at all. A
					 * level's first, 15 blanks, made a moving frame's
					 * reckoned 9, not 3 -- each frame of the first
					 * scrolling timed that late, coming down a quarter a
					 * frame: the first run each level lurched) */
static int rest_sb0;			/* (the view's first byte in the ring: draw's, a frame) */
static void restore_slow(unsigned char *p, int x0, int x1, int y0, int y1);

static void restore(unsigned char *p, int x0, int x1, int y0, int y1)
{
	int odd = (camx / 8) & 1, n = x1 - x0, sb = rest_sb0 + x0;

	if (sb >= RB)
		sb -= RB;
	/* a sprite's box (5 bytes at most), not across the ring's end (its
	 * first 4 bytes are after it again: most aren't): each ring row read
	 * once, onto its two screen rows */
	if (n <= 5 && sb + n <= RB + 4 && y0 < y1) {
		const unsigned char *r = camx & 4 ? (odd ? ring5 : ring4) : odd ? ring1 : ring;
		const unsigned char *s = r + (unsigned short)((camy + y0) >> 1) * (unsigned short)RS + sb;
		unsigned char *d = p + PF + y0 * 64 + x0;

		if ((camy + y0) & 1) {	/* (a ring row's second screen row, first) */
			cpy5(d, s, n);
			d += 64, s += RS, y0++;
		}
		for (; y0 + 1 < y1; y0 += 2, d += 128, s += RS) {
			cpy5(d, s, n);
			cpy5(d + 64, s, n);
		}
		if (y0 < y1)
			cpy5(d, s, n);
		return;
	}
	restore_slow(p, x0, x1, y0, y1);
}

static void restore_slow(unsigned char *p, int x0, int x1, int y0, int y1)
{
	int odd = (camx / 8) & 1, sb = (camx / 8 - odd + x0) % RB, n = x1 - x0,
	    a = n < RB - sb ? n : RB - sb;
	const unsigned char *r = camx & 4 ? (odd ? ring5 : ring4) : odd ? ring1 : ring;
	unsigned char *d = p + PF + y0 * 64 + x0;
	const unsigned char *s;
	int half = (camy + y0) & 1;

	if (y0 >= y1)
		return;
	s = r + ((camy + y0) >> 1) * RS;	/* (then a ring row each two) */
	for (; y0 < y1; y0++, d += 64) {
		cpy(d, s + sb, a);
		if (n > a)
			cpy(d + a, s, n - a);
		if (half)
			s += RS;
		half ^= 1;
	}
}

/*
 * Page p's view from the ring -- but only where there's something to draw:
 * the screen in cells of 32 by 32 (a tile's size), and of a cell only its
 * rows with white in them, now or when the page was last drawn; the rest is
 * black on the page already and stays so. (Mostly sky: on the Plus the
 * screen's bytes are slow to write, shared with the video. Copying every
 * row of a cell with anything in it -- and working out which, row by row
 * -- was most of a scrolling frame.)
 */
#define NCY	(PFH / 32)

/*
 * Each page's cells as last drawn: the rows of each (lo to hi, a tile's
 * rows, hi past the last) with white in them, for the view as it was then
 * (span_camy: its camy, or -1, drawn whole next). A cell's rows to draw
 * now: those with white now, and those that had it -- both from the ring
 * (black where there's nothing): the old white cleared, the new drawn, in
 * one copy. Most of the screen is black sky, most of a platform's or a
 * coin's tile black too: only those rows are copied, not every row of a
 * cell with anything in it.
 */
static unsigned char span_lo[2][NCY + 1][16], span_hi[2][NCY + 1][16];
static int span_camy[2] = { -1, -1 };
static unsigned char row_lo[256], row_hi[256];	/* (a byte's lowest bit set, and past
						 * its highest: 0..8) */

static void rows_init(void)
{
	int v, b;

	for (v = 1; v < 256; v++) {
		for (b = 0; !(v >> b & 1); b++)
			;
		row_lo[v] = b;
		for (b = 7; !(v >> b & 1); b--)
			;
		row_hi[v] = b + 1;
	}
}

/* (a cell's n ring rows from s to the page at d: each twice, 4 bytes) */
static void cell_copy(unsigned char *d, const unsigned char *s, int n)
{
	for (; n > 0; n--, d += 128, s += RS) {
		unsigned long v = *(const unsigned long *)s;

		*(unsigned long *)d = v;
		*(unsigned long *)(d + 64) = v;
	}
}

/* the view's rows from the ring, whole: agcopy.S's */
void ag_rows(unsigned char *d, const unsigned char *s, long sb, long n, const unsigned short *nmr,
	     long tr, unsigned short *pm, long all);

/*
 * The view's copy in two: worked out (view_plan: which cells' rows, from
 * where) before the page is free -- while the last flip's blank is
 * waited for -- and done (view_do) once it is: the wait's time not lost.
 */
static struct vop {
	unsigned short d;		/* (the page's byte, from PF) */
	unsigned char rows;		/* (ring rows) */
	unsigned char whole;		/* 1: rows whole (ag_rows), from s's row */
	const unsigned char *s;		/* (the ring's: a cell's 4 bytes, or a row's start) */
	unsigned char tr;		/* (whole: the ring row) */
} vops[(NCY + 1) * 16];
static int nvop, vop_clear, vop_sb0;
static unsigned short clr_d[(NCY + 1) * 16];	/* (the view moved up or down: what to make
						 * black first -- a cell's 4 bytes, rows of them) */
static unsigned short clr_rows[(NCY + 1) * 16];
static int nclr;

long ag_plan_row(const unsigned short *lv, long sub, unsigned char *pl, unsigned char *ph, long vlo, long vhi,
		 const unsigned char *rlo, const unsigned char *rhi, unsigned char *out);	/* (agcopy.S) */

/* (its own function, not inlined into main: there, short of registers,
 * nearly every variable lived on the stack -- most of a frame's time) */
static void __attribute__((noinline)) view_plan(int all)
{
	int odd = (camx / 8) & 1, sb0 = (camx / 8 - odd) % RB, k = back, cy, cx;
	int c0 = camx >> 5, sub = (camx & 31) != 0, ty0 = camy >> 5, off = camy & 31;
	int lim = lw - c0;			/* (the cells past the level's end: none) */
	const unsigned char *r = camx & 4 ? (odd ? ring5 : ring4) : odd ? ring1 : ring;

	nvop = 0;
	vop_sb0 = sb0;
	/* the view up or down since this page was drawn (or drawn whole): its
	 * cells' rows all moved -- the page made black, the white drawn on it
	 * (black filled at once: far quicker than copied a row at a time) */
	vop_clear = all || span_camy[k] < 0;
	nclr = 0;
	if (!vop_clear && span_camy[k] != camy) {
		/* (moved up or down, not drawn whole: only what's on it made
		 * black -- each cell's rows drawn there, where they were -- not
		 * all of it, 20 KB, mostly black already) */
		int ooff = span_camy[k] & 31;

		for (cy = 0; cy <= NCY; cy++)
			for (cx = 0; cx < 16; cx++) {
				int a = span_lo[k][cy][cx], b = span_hi[k][cy][cx], y0, y1;

				if (a >= b)
					continue;
				y0 = cy * 32 - ooff + 2 * a, y1 = cy * 32 - ooff + 2 * b;
				y0 = y0 < 0 ? 0 : y0, y1 = y1 > PFH ? PFH : y1;
				if (y0 < y1) {
					clr_d[nclr] = y0 * 64 + 4 * cx;
					clr_rows[nclr++] = y1 - y0;
				}
			}
	}
	if (vop_clear || span_camy[k] != camy) {
		memset(span_hi[k], 0, sizeof(span_hi[k]));
		span_camy[k] = camy;
	}
	for (cy = 0; cy <= NCY; cy++) {
		int sy0 = cy * 32 - off, ty = ty0 + cy, vlo = sy0 < 0 ? -sy0 / 2 : 0;
		int vhi = (PFH - sy0) / 2 > 16 ? 16 : (PFH - sy0) / 2, n = 0, lo_all = 16, hi_all = 0;
		unsigned char *pl = span_lo[k][cy], *ph = span_hi[k][cy];
		const unsigned short *lv = ty < VROWS ? &lvm[ty][c0] : NULL;

		if (vlo >= vhi)
			continue;
		{			/* (the row's cells, by hand: agcopy.S) */
			static const unsigned short none[17];
			static unsigned short rsx[17];		/* (a span row's place in the ring) */
			unsigned char out[48];
			const unsigned char *t, *te;

			if (!rsx[1])
				for (n = 0; n < 17; n++)
					rsx[n] = n * RS;
			n = ag_plan_row(lv ? lv : none, sub, pl, ph, vlo, vhi, row_lo, row_hi, out);
			if (!n)
				continue;
			te = out + 3 * n;
			if (n >= 10) {		/* (most of the band: its rows whole, movem) */
				struct vop *o = &vops[nvop++];

				for (t = out; t < te; t += 3) {
					lo_all = t[1] < lo_all ? t[1] : lo_all;
					hi_all = t[2] > hi_all ? t[2] : hi_all;
				}
				o->d = (sy0 + 2 * lo_all) * 64;
				o->s = r + (unsigned short)(ty * 16) * (unsigned short)RS + rsx[lo_all];
				o->rows = hi_all - lo_all;
				o->tr = ty * 16 + lo_all;
				o->whole = 1;
				continue;
			}
			{
				const unsigned char *src = r + (unsigned short)(ty * 16) * (unsigned short)RS;
				unsigned short d0 = sy0 * 64;
				struct vop *o = &vops[nvop];

				for (t = out; t < te; t += 3, o++) {
					int sb = sb0 + (t[0] << 2);

					if (sb >= RB)
						sb -= RB;	/* (a long across the ring's end: its first 4 again after it) */
					o->d = d0 + (t[1] << 7) + (t[0] << 2);
					o->s = src + rsx[t[1]] + sb;
					o->rows = t[2] - t[1];
					o->whole = 0;
				}
				nvop += n;
			}
		}
	}
}

static void view_do(unsigned char *p)
{
	static const unsigned short ones[16] = {
		0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff,
		0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff };
	static unsigned short pm_none[16];
	const struct vop *o = vops, *e = vops + nvop;

	if (vop_clear)
		memset(p + PF, 0xff, PFH * 64);
	{
		int i;

		for (i = 0; i < nclr; i++) {
			unsigned long *q = (unsigned long *)(p + PF + clr_d[i]);
			int r;

			for (r = clr_rows[i]; r > 0; r--, q += 16)
				*q = 0xffffffff;
		}
	}
	for (; o < e; o++)
		if (o->whole)
			ag_rows(p + PF + o->d, o->s, vop_sb0, o->rows, ones, o->tr, pm_none, 1);
		else
			cell_copy(p + PF + o->d, o->s, o->rows);
}

/* (text in the fixed font, white, on page p at x, y) */
static void ptext(unsigned char *p, int x, int y, const char *s)
{
	for (; *s && x + 6 <= 512; s++, x += 6) {
		const unsigned char *gl = font6x13 + 13 * (*s < 32 || *s > 126 ? 0 : *s - 32);
		unsigned char *q = p + y * 64 + (x >> 3);
		int r;

		for (r = 0; r < 13; r++, q += 64) {
			unsigned v = (unsigned)(gl[r] & 0xfc) << 8 >> (x & 7);

			q[0] &= ~(v >> 8);
			if ((x >> 3) + 1 < 64)
				q[1] &= ~v;
		}
	}
}

/* (big text: the font's pixels k by k, white) */
static void ptext_big(unsigned char *p, int x, int y, const char *s, int k)
{
	int r, c, i;

	for (; *s; s++, x += 6 * k) {
		const unsigned char *gl = font6x13 + 13 * (*s < 32 || *s > 126 ? 0 : *s - 32);

		for (r = 0; r < 13; r++)
			for (c = 0; c < 6; c++)
				if (gl[r] & 0x80 >> c)
					for (i = 0; i < k; i++) {
						int xx = x + c * k, yy = y + r * k + i, j;

						for (j = 0; j < k; j++)
							p[yy * 64 + ((xx + j) >> 3)] &= ~(0x80 >> ((xx + j) & 7));
					}
	}
}

/* (a tile, opaque, on page p at x (a multiple of 8), y) */
static void ptile(unsigned char *p, int x, int y, int t)
{
	int r;

	for (r = 0; r < 16; r++) {
		unsigned v = (unsigned short)~tile_bits(t)[r];

		p[(y + r) * 64 + (x >> 3)] = v >> 8;
		p[(y + r) * 64 + (x >> 3) + 1] = v;
	}
}

/* (a tile, opaque, twice its size, on page p at x (a multiple of 8), y --
 * cut at the screen's foot) */
static void ptile2(unsigned char *p, int x, int y, int t)
{
	int r, h, b;

	for (r = 0; r < 16; r++) {
		unsigned long v = ~dbl32(tile_bits(t)[r]);

		for (h = 0; h < 2; h++)
			if (y + 2 * r + h < 342)
				for (b = 0; b < 4; b++)
					p[(y + 2 * r + h) * 64 + (x >> 3) + b] = v >> (24 - 8 * b);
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

/* the status line: lives, coins, keys, the level -- or a message (each
 * page's as last drawn: only again when it's changed) */
static char hud_was[2][80];
static char fps_msg[16];		/* (F's: the frames a second) */

static struct { int lives, coins, coins_all, keys, keys_all; const char *m; char fps[16]; } hud_sig[2];

static void hud(unsigned char *p)
{
	char line[80], *q = line;
	const char *m = msg && msg_t ? msg : levels[level].name;
	int i;

	/* (as this page has it already: nothing -- the numbers compared,
	 * not the line made and compared, each frame) */
	if (hud_sig[back].lives == lives && hud_sig[back].coins == coins &&
	    hud_sig[back].coins_all == coins_all && hud_sig[back].keys == keys &&
	    hud_sig[back].keys_all == keys_all && hud_sig[back].m == m &&
	    (m != fps_msg || !strcmp(hud_sig[back].fps, fps_msg)))
		return;
	hud_sig[back].lives = lives, hud_sig[back].coins = coins;
	hud_sig[back].coins_all = coins_all, hud_sig[back].keys = keys;
	hud_sig[back].keys_all = keys_all, hud_sig[back].m = m;
	strcpy(hud_sig[back].fps, fps_msg);

	*q++ = '0' + lives;
	*q++ = '|';
	q = num(q, coins);
	*q++ = '/';
	q = num(q, coins_all);
	*q++ = '|';
	q = num(q, keys);
	*q++ = '/';
	q = num(q, keys_all);
	*q++ = '|';
	strcpy(q, msg && msg_t ? msg : levels[level].name);
	if (!strcmp(line, hud_was[back]))
		return;
	strcpy(hud_was[back], line);
	memset(p, 0xff, HUDH * 64);		/* (black) */
	for (i = 0; i < lives && i < 5; i++)
		ptile(p, 8 + i * 16, 3, 40);
	ptile(p, 104, 3, 2);
	q = line;
	q = num(q, coins);
	*q++ = '/';
	q = num(q, coins_all);
	ptext(p, 124, 5, line);
	ptile(p, 184, 3, 96);
	q = num(line, keys);
	*q++ = '/';
	num(q, keys_all);
	ptext(p, 204, 5, line);
	{
		const char *m = msg && msg_t ? msg : levels[level].name;
		char lv[48];

		if (!(msg && msg_t)) {
			q = num(strcpy(lv, "Level ") + 6, level + 1);
			*q++ = ':';
			*q++ = ' ';
			strcpy(q, m);
			m = lv;
		}
		ptext(p, 504 - 6 * (int)strlen(m), 5, m);
	}
	for (i = 0; i < 64; i++)		/* (a line under it) */
		p[(HUDH - 1) * 64 + i] = 0;
}

/* the page to draw into: once it's no longer shown */
static void page_wait(void)
{
	if (!vblp) {
		ioctl(fbfd, MACPLUSFB_WAITVBL, flip_vbl);
		return;
	}
	while (vbl_count() == flip_vbl)
		ring_ahead(face);
}

/* (the flip answers with the blanks so far: one system call, not two) */
static void flip(void)
{
	flip_vbl = ioctl(fbfd, MACPLUSFB_PAGE, back);
	back ^= 1;
}

static int show_fps, fps_n;		/* (F: the frames a second, in the status line) */
static long fps_t0;

/* (16 x 16 bits to 32: muls.w -- gcc's own sometimes calls __mulsi3) */
static inline __attribute__((always_inline)) long m16(short a, short b)
{
	long r = a;

	__asm__("muls.w %1,%0" : "+d" (r) : "dmi" (b));
	return r;
}

/* a things's place a (sixteenths) of the way from a step ago to now (a jump
 * -- a new level -- not drawn between) */
static int between(int o, int c, int a)
{
	int d = c - o;

	return d > 4096 || d < -4096 ? c : o + (m16(d, a) >> 4);
}

/* the frame: things a (sixteenths of a step) on from the last step; shown
 * at the blank show_at, or as soon after as it's done (its answer: the
 * blanks' count then) */
static unsigned long draw(long t, int a, unsigned long show_at)
{
	unsigned char *p = page[back];
	int i, k = back;
	unsigned long now, done;

	camx = (between(ocam_fx, cam_fx, a) >> 4) & ~3;
	camy = (between(ocam_fy, cam_fy, a) >> 4) & ~1;
	int moved = pfull[k] || camx != pcx[k] || camy != pcy[k];

	draw_moved = moved ? (camy != pcy[k] ? 2 : 1) : 0;
	draw_full = pfull[k];

	rest_sb0 = (camx / 8 - ((camx / 8) & 1)) % RB;

	ring_need(0);
	anim_draw();			/* (what turned: once a frame, however many steps) */
	if (moved)			/* (worked out while the page's still shown) */
		view_plan(pfull[k]);
	page_wait();
	if (moved) {			/* (the view moved) */
		view_do(p);
		pfull[k] = 0;
		pcx[k] = camx;
		pcy[k] = camy;
	}
	for (i = 0; i < nold[k]; i++)		/* (where the sprites were: as it is now) */
		restore(p, olds[k][i].x0, olds[k][i].x1, olds[k][i].y0, olds[k][i].y1);
	for (i = 0; i < ntch[k] && !moved; i++) {	/* (tiles changed: a coin taken; the
						 * view moved, its copy has them -- the coins,
						 * turning, were each put on twice: up to 3 blanks a
						 * frame where they're thick, as a level starts) */
		int x0 = tch[k][i][0] * 32 - camx, y0 = tch[k][i][1] * 32 - camy;

		if (x0 > -32 && x0 < 512 && y0 > -32 && y0 < PFH)
			restore(p, x0 < 0 ? 0 : x0 >> 3, x0 + 32 > 512 ? 64 : (x0 + 32 + 7) >> 3,
				y0 < 0 ? 0 : y0, y0 + 32 > PFH ? PFH : y0 + 32);
	}
	ntch[k] = 0;
	nold[k] = 0;
	for (i = 0; i < nmob; i++) {
		struct mob *m = &mob[i];
		int f, base = m->kind == M_BLOB ? 320 : m->kind == M_BEETLE ? 360 : m->kind == M_DRONE ? 380 : 383;

		if (m->kind == M_FLAME) {	/* (its column, one box to put right after) */
			int st = flame_state(m), fx = PX(m->x), fy = PX(m->y), d = m->dir, fl = (m->t >> 2) & 1;
			int n0 = nold[k], j, down = d > 0 ? 5 : 0;

			if (st == 1)
				sprite(p, fx, fy + d * 16, FIRE_T + down + 4, 0);
			else if (st == 2) {
				int len = flame_len(m);

				for (j = 1; j <= len; j++)	/* (each tile the other frame
								 * to its neighbor's: rippling) */
					sprite(p, fx, fy + d * 16 * j,
					       FIRE_T + down + (j == len ? 2 : 0) + ((fl + j) & 1), 0);
			}
			if (nold[k] > n0 + 1 && !pfull[k]) {
				struct box *o = &olds[k][n0];

				for (j = n0 + 1; j < nold[k]; j++) {
					struct box *q = &olds[k][j];

					o->x0 = q->x0 < o->x0 ? q->x0 : o->x0;
					o->x1 = q->x1 > o->x1 ? q->x1 : o->x1;
					o->y0 = q->y0 < o->y0 ? q->y0 : o->y0;
					o->y1 = q->y1 > o->y1 ? q->y1 : o->y1;
				}
				nold[k] = n0 + 1;
			}
			continue;
		}
		if (m->dead < 0)
			continue;
		f = m->dead ? (m->kind <= M_BEETLE ? base + 4 : base) :
		    m->kind <= M_BEETLE ? base + ((m->t >> 3) & 3) : base + ((m->t >> 2) & 1);
		sprite(p, PX(between(m->ox, m->x, a)), PX(between(m->oy, m->y, a)), f, m->dir > 0);
	}
	for (i = 0; i < nbits; i++)		/* (a broken block's pieces) */
		sprite(p, PX(between(bits[i].ox, bits[i].x, a)), PX(between(bits[i].oy, bits[i].y, a)),
		       bits[i].tile, 0);
	{
		int f = dying ? 266 : lift_t ? LIFT_T : dash_t ? SLIDE_T : flap_t ? ((flap_t >> 2) & 1 ? FLAP_T : 260) :
			climbing ? 262 + ((walk_t >> 3) & 1) :
			!on_ground ? (bvy < 0 ? 264 : 265) : bvx ? 260 + ((walk_t >> 2) & 1) : 260;

		sprite(p, PX(between(obx, bx, a)) - 3, PX(between(oby, by, a)) - 4, f, face < 0);
		if (lift_t)
			sprite(p, PX(between(obx, bx, a)) - 3, PX(between(oby, by, a)) - 4 - 11, KEYUP_T, 0);
	}
	hud(p);
	done = now = vbl_count();
	while ((long)((show_at - 1) - now) > 0) {
		if (vblp)
			ring_ahead(face);	/* (the wait's time: the columns ahead) */
		else
			ioctl(fbfd, MACPLUSFB_WAITVBL, now);
		now = vbl_count();
	}
	flip();
	ring_ahead(face);		/* (while this page waits to be shown) */
	fps_n++;
	if (t - fps_t0 >= 2000) {
		if (demo) {		/* (the test's demo: the frames a second, in tenths, out the modem port) */
			char b[24], *e;

			strcpy(b, "agfps ");
			e = num(b + 6, (int)((long)fps_n * 10000 / (t - fps_t0)));
			*e++ = '\n';
			{
				int fd = open("/dev/ttyS0", O_WRONLY | O_NOCTTY | O_NONBLOCK);

				if (fd >= 0) {
					write(fd, b, e - b);
					close(fd);
				}
			}
		}
		if (show_fps) {
			strcpy(num(fps_msg, fps_n * 1000 / (t - fps_t0)), " fps");
			msg = fps_msg;
			msg_t = 150;
		}
		fps_n = 0;
		fps_t0 = t;
	}
	return done;
}

/* ---- the menus ---- */

enum { K_NONE, K_UP, K_DOWN, K_OK, K_BACK, K_QUIT, K_LEFT, K_RIGHT, K_CODE };

/* (the title's code, typed: JUMPY -- a level to start at, chosen there.
 * Kept till the game's quit) */
static int unlocked, pick;
static int code_at;			/* (how much of it's been typed) */
static const char code[] = "jumpy";
static const unsigned short code_k[] = { KEY_J, KEY_U, KEY_M, KEY_P, KEY_Y };

/* a letter typed: 1 when it ends the code */
static int code_key(int c)
{
	if (c == code[code_at])
		code_at++;
	else
		code_at = c == code[0];
	if (code_at == 5) {
		code_at = 0;
		return 1;
	}
	return 0;
}

static void grab_check(void)
{
	if (kfd >= 0 && !grabbed) {
		grabbed = 1;
		ioctl(kfd, EVIOCGRAB, 1);
		memset(held, 0, sizeof(held)), memset(tapped, 0, sizeof(tapped));
	}
}

static int menu_key(void)
{
	for (;;) {
		struct nug_event e;
		struct input_event ev[8];
		fd_set rd;
		int n, i, top = nug_fd();

		grab_check();
		while ((n = nug_event(&e, 0)) > 0) {
			if (e.type == NUG_CLOSED)
				return K_QUIT;
			if (e.type != NUG_KEY || !e.n)
				continue;
			if (e.key[0] == 033 && e.n >= 3 && e.key[1] == '[')
				return e.key[2] == 'A' ? K_UP : e.key[2] == 'B' ? K_DOWN :
				       e.key[2] == 'D' ? K_LEFT : e.key[2] == 'C' ? K_RIGHT : K_NONE;
			if (e.key[0] == '\r' || e.key[0] == ' ')
				return K_OK;
			if (e.key[0] == 033)
				return K_BACK;
			if (e.key[0] >= 'a' && e.key[0] <= 'z' && code_key(e.key[0]))
				return K_CODE;
			if (e.key[0] >= 'A' && e.key[0] <= 'Z' && code_key(e.key[0] | 0x20))
				return K_CODE;
		}
		if (n < 0)
			return K_QUIT;
		while (kfd >= 0 && (n = read(kfd, ev, sizeof(ev))) > 0)
			for (i = 0; i < n / (int)sizeof(ev[0]); i++) {
				int k = ev[i].code;

				if (ev[i].type != EV_KEY)
					continue;
				if (ev[i].value)
					held[k >> 3] |= 1 << (k & 7);
				else
					held[k >> 3] &= ~(1 << (k & 7));
				if (ev[i].value != 1)
					continue;
				if (k == KEY_Q && (HELD(KEY_LEFTCTRL) || HELD(KEY_RIGHTCTRL)))
					return K_QUIT;
				if (k == KEY_UP || k == KEY_W)
					return K_UP;
				if (k == KEY_DOWN || k == KEY_S)
					return K_DOWN;
				if (k == KEY_ENTER || k == KEY_KPENTER || k == KEY_SPACE)
					return K_OK;
				if (k == KEY_ESC)
					return K_BACK;
				if (k == KEY_LEFT || k == KEY_A)
					return K_LEFT;
				if (k == KEY_RIGHT || k == KEY_D)
					return K_RIGHT;
				{
					int j, c = 0;

					for (j = 0; j < 5; j++)
						if (k == code_k[j])
							c = code[j];
					if (code_key(c))	/* (another key: the code begun again) */
						return K_CODE;
				}
			}
		FD_ZERO(&rd);
		FD_SET(top, &rd);
		if (kfd >= 0) {
			FD_SET(kfd, &rd);
			if (kfd > top)
				top = kfd;
		}
		select(top + 1, &rd, NULL, NULL, NULL);
	}
}

static void menu_draw(const char *const *line, int n, int sel, const char *head)
{
	unsigned char *p = page[back];
	int i, x;

	page_wait();
	memset(p, 0xff, 64 * 342);		/* (black) */
	ptext_big(p, (512 - 5 * 6 * 5) / 2, 14, "SUPER", 5);
	ptext_big(p, (512 - 10 * 6 * 5) / 2, 80, "ACTION GUY", 5);
	ptext(p, (512 - (int)strlen(head) * 6) / 2, 140, head);
	for (i = 0; i < n; i++) {
		int y = 176 + i * 24;

		int lx = (512 - (int)strlen(line[i]) * 6) / 2;

		ptext(p, lx, y, line[i]);
		if (i == sel) {
			int r, c, c0 = lx / 8 - 2, c1 = (lx + (int)strlen(line[i]) * 6) / 8 + 3;

			if (c0 > 22)		/* (the bar at least as it was: a short line's) */
				c0 = 22;
			if (c1 < 42)
				c1 = 42;
			if (c0 < 0)
				c0 = 0;
			if (c1 > 64)
				c1 = 64;
			for (r = y - 5; r < y + 17; r++)
				for (c = c0; c < c1; c++)
					p[r * 64 + c] ^= 0xff;
		}
	}
	for (x = 0; x < 512; x += 32) {		/* (a bit of ground, him on it) */
		ptile2(p, x, 310, 116);
	}
	ptile2(p, 232, 278, 260);
	ptile2(p, 312, 278, 56);
	ptext(p, (512 - 50 * 6) / 2, 244, "Arrows: run. Space or Up: jump. Up, Down: ladders.");
	ptext(p, (512 - 68 * 6) / 2, 258, "Shift: faster. Option: slide. Space or W in the air: flap (3 times).");
	flip();
	pfull[0] = pfull[1] = 1;
	hud_was[0][0] = hud_was[1][0] = 0;
	memset(hud_sig, 0, sizeof(hud_sig));
}

/* 0 quit, 1 play (or go on), 2 the level again */
static int menu(int playing, const char *head)
{
	static char start[64];
	const char *top[3];
	int n, sel = 0, k, it[3];

	for (;;) {
		n = 0;
		if (playing) {
			top[n] = "Resume", it[n++] = 1;
			top[n] = "Restart Level", it[n++] = 2;
		} else if (unlocked) {	/* (the code typed: where to start, Left and Right) */
			char *q = start;

			q = num(strcpy(q, "< Start: Level ") + 15, pick + 1);
			*q++ = ',', *q++ = ' ';
			strcpy(q, levels[pick].name);
			strcat(q, " >");
			top[n] = start, it[n++] = 1;
		} else
			top[n] = "Start Game", it[n++] = 1;
		top[n] = "Quit", it[n++] = 0;
		menu_draw(top, n, sel, head);
		k = menu_key();
		if (k == K_QUIT)
			return 0;
		if (k == K_CODE && !playing && !unlocked) {
			unlocked = 1;
			head = "Level select! Left and Right choose.";
			sel = 0;
			continue;
		}
		if ((k == K_LEFT || k == K_RIGHT) && !playing && unlocked && sel == 0) {
			pick = (pick + (k == K_RIGHT ? 1 : NLEVEL - 1)) % NLEVEL;
			continue;
		}
		if (k == K_UP)
			sel = (sel + n - 1) % n;
		else if (k == K_DOWN)
			sel = (sel + 1) % n;
		else if (k == K_BACK && playing)
			return 1;
		else if (k == K_OK)
			return it[sel];
	}
}

/* ---- the screen, the game ---- */

static int set_full(void)
{
	struct fb_fix_screeninfo fix;
	unsigned long alt = 0;

	fbfd = open("/dev/fb0", O_RDWR);
	if (fbfd < 0 || ioctl(fbfd, FBIOGET_FSCREENINFO, &fix) || ioctl(fbfd, MACPLUSFB_ALT, &alt) || !alt)
		return 0;
	if (!nug_fullscreen(1))
		return 0;
	page[0] = (unsigned char *)fix.smem_start;
	page[1] = (unsigned char *)alt;
	back = 1;			/* (the alternate first: the main one's the desktop's, shown) */
	{
		unsigned long a = 0;

		if (ioctl(fbfd, MACPLUSFB_VBLADDR, &a) == 0 && a)
			vblp = (volatile unsigned long *)a;
	}
	ioctl(fbfd, MACPLUSFB_VBLS, &flip_vbl);
	vbl0 = flip_vbl & 0x7fffffff;
	flip_vbl--;
	return 1;
}

/* a test's (/tmp/agtest): no menu, the level in /tmp/aglevel; he runs
 * right and jumps (/tmp/agdemo) */
static int test_level(void)
{
	int fd = open("/tmp/aglevel", O_RDONLY), l = 0;
	char nb[4] = { 0 }, *q;

	if (fd >= 0) {
		if (read(fd, nb, 3) > 0)
			for (q = nb; *q >= '0' && *q <= '9'; q++)
				l = l * 10 + *q - '0';
		l--;
		close(fd);
	}
	if ((fd = open("/tmp/agx", O_RDONLY)) >= 0) {
		memset(nb, 0, sizeof(nb));
		if (read(fd, nb, 3) > 0)
			for (q = nb, test_x = 0; *q >= '0' && *q <= '9'; q++)
				test_x = test_x * 10 + *q - '0';
		close(fd);
	}
	return l >= 0 && l < NLEVEL ? l : 0;
}

int main(void)
{
	struct nug_event e;
	int r, test, look = 0;
	long t, last;
	const char *head = "Get every key; the door opens. Stomp the walkers.";

	if (nug_init() < 0 || !rings_get() || !(g = zalloc(VROWS * sizeof(*g))) ||
	    !(lvm = zalloc(VROWS * sizeof(*lvm))))
		return 1;
	nug_about("Super Action Guy\nA platformer: twenty levels, keys and a door.\nThe art: Kenney's 1-Bit Platformer Pack (kenney.nl, CC0).\nPart of Nugget Linux.");
	nug_help("Super Action Guy",
		 "Super Action Guy\n"
		 "Get every key in the level and the door opens:\n"
		 "go through it. Coins for the count, hearts for a\n"
		 "life. Land on a walker to squash it; keep clear of\n"
		 "the fliers, the spikes, and the gaps.\n"
		 "\n"
		 "Left, Right (or A, D): run.\n"
		 "Space, Up (or W): jump -- hold it for higher.\n"
		 "Again in the air: flap (3 times).\n"
		 "Up, Down at a ladder: climb. Down on a platform:\n"
		 "through it.\n"
		 "F: the frames a second, shown or not.\n"
		 "Escape: the menu. Command-Q: quit.");
	win = nug_window(320, 60, NUG_REDRAWS | NUG_DIRECT | NUG_NOPOINTER, "Super Action Guy");
	rows_init();
	for (r = 0; r < 256; r++) {		/* (each bit twice: the 2x drawing's) */
		int b;

		for (dbl[r] = 0, b = 0; b < 8; b++)
			if (r & 0x80 >> b)
				dbl[r] |= 0xc000 >> (2 * b);
	}
	if (win < 0)
		return 1;
	if (!set_full()) {
		nug_fill(win, 0, 0, 320, 60, NUG_WHITE);
		nug_text(win, 10, 20, NUG_SYSTEM, NUG_TEXT_BLACK, "It needs the whole screen: not free now.", 40);
		nug_show();
		while (nug_event(&e, -1) > 0 && e.type != NUG_CLOSED)
			;
		return 0;
	}
	coin_make();
	{
		const char *q;

		for (q = "#BxMRIKC{}XYZWJL"; *q; q++)
			solid_of[(int)*q] = 1;
		anim_of['o'] = 1;
		anim_of['{'] = anim_of['}'] = 4;
		for (q = ",\"gyp"; *q; q++)
			anim_of[(int)*q] = 2;
	}
	kfd = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
	test = access("/tmp/agtest", F_OK) == 0;
	demo = access("/tmp/agdemo", F_OK) == 0;
	show_fps = access("/tmp/agfps", F_OK) == 0;	/* (a test's: the frames a second) */
	noanim = access("/tmp/agnoanim", F_OK) == 0;
	for (;;) {				/* (a game: from the title) */
		if (!test && !menu(0, head))
			return 0;
		lives = 3;
		start_level(test ? test_level() : pick);
		test = 0;


		last = vbl_now();
		for (;;) {
			struct input_event ev[16];
			int n, i, k, steps = 0;
			unsigned long vb, show;
			/* (a frame's cost, in sixteenths of a blank: one for frames
			 * whose view moves -- the whole view copied -- one for those
			 * where it doesn't, a few sprites put right. One reckoning
			 * for both took some frames to catch up as he started to
			 * run: those frames timed for a blank they missed, drawn
			 * where things were a moment before -- sluggish) */
			static long cost_vm = 56, cost_mv = 48, cost_st = 16;	/* (a moving one's, to start: what it
							 * comes to -- from 32, the first moves came late) */
			int mv;

			/* (the desktop's events: every fourth frame -- a system
			 * call or more each look; the keys come straight) */
			if (!(++look & 3)) {
				while ((r = nug_event(&e, 0)) > 0)
					if (e.type == NUG_CLOSED)
						return 0;
				if (r < 0)
					return 0;
			}
			grab_check();
			for (n = sizeof(ev); kfd >= 0 && n == (int)sizeof(ev) && (n = read(kfd, ev, sizeof(ev))) > 0;)
				for (i = 0; i < n / (int)sizeof(ev[0]); i++) {
					if (ev[i].type != EV_KEY || ev[i].code >= KEY_MAX)
						continue;
					k = ev[i].code;
					if (ev[i].value == 1)
						tapped[k >> 3] |= 1 << (k & 7);
					if (ev[i].value)
						held[k >> 3] |= 1 << (k & 7);
					else
						held[k >> 3] &= ~(1 << (k & 7));
					if (ev[i].value != 1)
						continue;
					if (k == KEY_Q && (HELD(KEY_LEFTCTRL) || HELD(KEY_RIGHTCTRL)))
						return 0;
					if (k == KEY_F) {	/* (the frames a second, shown or not) */
						show_fps = !show_fps;
						if (!show_fps && msg == fps_msg)
							msg_t = 0;
					}
					if (k == KEY_ESC) {
						int m = menu(1, levels[level].name);

						if (!m)
							return 0;
						if (m == 2)
							start_level(level);
						memset(held, 0, sizeof(held)), memset(tapped, 0, sizeof(tapped));
						last = vbl_now();
					}
				}
			if (demo) {		/* (the test's: 5 s right, 5 s left; a jump each second) */
				int dir = (now_ms() / 5000) & 1 ? -1 : 1;	/* (5 s each way) */

				held[KEY_RIGHT >> 3] &= ~(1 << (KEY_RIGHT & 7));
				held[KEY_LEFT >> 3] &= ~(1 << (KEY_LEFT & 7));
				if (dir > 0)
					held[KEY_RIGHT >> 3] |= 1 << (KEY_RIGHT & 7);
				else
					held[KEY_LEFT >> 3] |= 1 << (KEY_LEFT & 7);
				if ((now_ms() / 500) & 1)
					held[KEY_SPACE >> 3] |= 1 << (KEY_SPACE & 7);
				else
					held[KEY_SPACE >> 3] &= ~(1 << (KEY_SPACE & 7));
			}
			/* a frame's seen when it's ready -- how long that is, in
			 * blanks (16.6 ms each), reckoned from the last ones'
			 * -- and the game's steps run up to then; what's drawn
			 * is that moment's, between two steps: things move as
			 * smoothly as time does, at whatever rate frames come */
			vb = vbl_count();
			mv = ((cam_fx >> 4) & ~3) != pcx[back] || ((cam_fy >> 4) & ~1) != pcy[back] || cam_fx != ocam_fx;
			{	/* (and about to: easing still, or him at the edge of
				 * its slack and going on -- the steps to come move the
				 * view, and a moving frame's costlier: reckoned a still
				 * one, it came late, and the scrolling's start lurched) */
				int tx = PX(bx) * 2 + BW - 256 + face * 32, d = (cam_hx << 4) - cam_fx;

				int sy = PX(by) * 2 - camy;

				if (d >= 4 * 16 || d <= -4 * 16 || cam_vmove ||
				    (bvx > 0 && tx > cam_hx + 16) || (bvx < 0 && tx < cam_hx - 16))
					mv = 1;
				/* (up or down: costlier again -- easing so, or about
				 * to, him rising or falling near the view's edge) */
				if (cam_vmove || ((cam_fy >> 4) & ~1) != pcy[back] ||
				    (!on_ground && ((bvy < 0 && sy < 96) || (bvy > 0 && sy > PFH - 96))))
					mv = 2;
			}
			show = vb + (((mv == 2 ? cost_vm : mv ? cost_mv : cost_st) + 8) >> 4);	/* (the nearest blank: none waited for) */
			if ((long)(show - (flip_vbl + 2)) < 0)
				show = flip_vbl + 2;
			t = vbl_ms(show);
			while (t - last >= STEP && steps < 5) {
				obx = bx, oby = by, ocam_fx = cam_fx, ocam_fy = cam_fy;
				for (i = 0; i < nmob; i++)
					mob[i].ox = mob[i].x, mob[i].oy = mob[i].y;
				guy_step();
				memset(tapped, 0, sizeof(tapped));	/* (seen: a step's) */
				crumbs_step();
				bits_step();
				coins_turn();
				for (i = 0; i < nmob; i++)	/* (those near the view: the rest wait) */
					if (PX(mob[i].x) * 2 > camx - 512 && PX(mob[i].x) * 2 < camx + 1024)
						mob_step(&mob[i]);
				mob_hits();
				if (msg_t)
					msg_t--;
				last += STEP;
				steps++;
			}
			if (t - last > STEP)	/* (far behind: caught up, not run on) */
				last = t;
			if (over) {		/* (game over, or won: the title) */
				int o = over;

				over = 0;
				if (!menu(0, o == 2 ? "All twenty done. Super!" : "Game over."))
					return 0;
				lives = 3;
				start_level(pick);	/* (0, but for the code's level) */
				last = vbl_now();
				continue;
			}
			{
				long c = (long)(draw(t, t < last ? 0 : (int)((t - last) * 13) >> 4, show) - vb) * 16;
				long *e = draw_moved == 2 ? &cost_vm : draw_moved ? &cost_mv : &cost_st;

				if (draw_full)
					e = &c;		/* (drawn whole: not a guide) */

				*e += (c - *e) >> (c > *e ? 1 : 2);	/* (up quicker than down: late,
							 * a frame lurches; early, it's only waited for) */
				if (*e < 16)
					*e = 16;
			}
		}
	}
}

