/*
 * Time Guy 3D: a time traveller in a medieval keep, frogs in the halls, a
 * hand cannon, and his time machine to get back to -- in 3D, Wolfenstein's
 * way, on the Plus, for the desktop (nugapp.h). Officers too, lost in time,
 * who shoot. Three levels: rid it of them all, then the time machine (its
 * metal door: Option) takes you on.
 *
 * Twenty levels: the first three drawn by hand, the rest made (rooms,
 * corridors, doors; the same each time), bigger as they go -- 16 blocks
 * across to 32 -- and more foes, and worse (foe[]).
 *
 * The view: a map of blocks (32 by 32 at most) seen from inside, a ray cast each
 * column (the grid stepped through, "DDA", in fixed point: the 68000 has
 * no floating point; rayfill.S, by hand), each a column 8 pixels wide, its
 * wall as high as it's near, textured (raytex.h), gray by how far (a
 * dither, the screen's 1 bit, its own pixels). The frogs and the pickups
 * (raysprites.h) drawn over it, far to near, hidden where a wall's nearer;
 * the gun over all.
 *
 * Full screen: the desktop lends us the screen (nug_fullscreen), and the
 * Plus's two screens are drawn in turn -- each frame into the one not
 * shown, then shown (page flipping: no copy, nothing half drawn seen). If
 * the screen can't be had, the same view in a window of its own.
 *
 * The keys held, not typed (the keyboard's events, /dev/input/event0, the
 * keyboard ours alone while we're in front): W and S or Up and Down,
 * forward and back; A and D or Left and Right, or the mouse, turning;
 * Command, Return or a click, the cannon; Space or Option, a door opened
 * (or the time machine). N: the
 * level again (or the game, once it's over). - and +: the view smaller
 * or bigger (faster or slower). Escape:
 * the menu (as it starts: Start Game, Options -- the view's size
 * -- Quit). Q quits.
 */
#pragma GCC optimize ("O2", "omit-frame-pointer")	/* (the drawing's speed: not the library's -Os) */
#pragma GCC optimize ("O2")	/* (the apps are built -Os: this one's frames are its C too) */
#include <string.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <sys/ioctl.h>
#include <linux/input.h>
#include <linux/fb.h>
#include "nugapp.h"
#include "font6x13.h"	/* (full screen's status line: the desktop's terminal font) */
#include "raytex.h"	/* the walls' textures (mkraytex.py) */
#include "raysprites.h"	/* the frog, the pickups, the gun (mkraysprites.py) */
#include "raypack.h"	/* ... packed (mkraypack.py): those used, unpacked at the start */

/*
 * The art, unpacked at the start (art_unpack) into pieces of their own:
 * built in as it is, it made the program 218 KB -- a block of 256 KB to
 * start it, seldom free after another game had run ("not enough memory").
 * Packed (raypack.h), the program's under 128 KB; and its pieces, 4 to 16
 * KB each, fit between what's there. raytex.h's and raysprites.h's own
 * arrays are left unused (and out of the program): these in their place.
 */
#define SPR_PIECE	8192		/* (a piece of the sprites: 4096 of spr_off's 2s) */
#define SPR_TAIL	64		/* (each the next's start after it: a column's
					 * wholly in the piece it starts in) */
#define SPR_PIECES	((SPR_LEN + SPR_PIECE - 1) / SPR_PIECE)
static unsigned char *texp[TEX_N];	/* each wall's: [column x][row y] */
static unsigned char *sprp[SPR_PIECES];
static unsigned short (*spr_offu)[32];
static unsigned char (*spr_y0u)[32], (*spr_y1u)[32];
static unsigned char *facep, *gunp;
static const unsigned char *gun_bmu[4][2][2];

static unsigned char *unpack_back;

/* z unpacked (mkraypack.py's packing), n bytes, into dst's pieces of len
 * each (and tail more: the next's start) */
static void unpack(const unsigned char *z, long n, unsigned char *const *dst, long len, int tail)
{
	unsigned char *back = unpack_back;	/* (the last 4096: what's copied from;
					 * art_unpack's, for its while) */
	unsigned w = 0;
	long i = 0, in = 0;
	int k = 0;

#define PUT(c)	do { unsigned char c_ = (c); back[w++ & 4095] = c_; dst[k][in] = c_; \
		     if (tail && k && in < tail) dst[k - 1][len + in] = c_; \
		     if (++in == len) in = 0, k++; i++; } while (0)
	while (i < n) {
		int flags = *z++, b;

		for (b = 0x80; b && i < n; b >>= 1)
			if (flags & b)
				PUT(*z++);
			else {
				unsigned d = ((z[0] << 4) | (z[1] >> 4)) + 1;
				int m = (z[1] & 15) + 3;

				z += 2;
				while (m-- && i < n)
					PUT(back[(w - d) & 4095]);
			}
	}
#undef PUT
}

static int art_unpack(void)
{
	unsigned char *tab[4], *one[1];
	unsigned short *o;
	int i, j, k;
	long sum, at;

	if (!(unpack_back = malloc(4096)))
		return 0;

	for (i = 0; i < TEX_N; i++)
		if (!(texp[i] = malloc(4096)))
			return 0;
	unpack(tex_z, TEX_LEN, texp, 4096, 0);
	for (i = 0; i < SPR_PIECES; i++)
		if (!(sprp[i] = calloc(1, SPR_PIECE + SPR_TAIL)))
			return 0;
	unpack(spr_z, SPR_LEN, sprp, SPR_PIECE, SPR_TAIL);
	/* (the columns' places, as steps; their first rows; their last's next) */
	spr_offu = malloc(SPR_N * sizeof(*spr_offu));
	spr_y0u = malloc(SPR_N * sizeof(*spr_y0u));
	spr_y1u = malloc(SPR_N * sizeof(*spr_y1u));
	if (!spr_offu || !spr_y0u || !spr_y1u)
		return 0;
	tab[0] = (unsigned char *)spr_offu, tab[1] = tab[0] + SPR_N * 32;
	tab[2] = &spr_y0u[0][0], tab[3] = &spr_y1u[0][0];
	unpack(sprtab_z, SPRTAB_LEN, tab, SPR_N * 32, 0);
	for (o = &spr_offu[0][0], sum = i = 0; i < SPR_N * 32; i++)
		sum = (sum + o[i]) & 0xffff, o[i] = sum;
	if (!(facep = malloc(FACE_LEN)) || !(gunp = malloc(GUN_LEN)))
		return 0;
	one[0] = facep;
	unpack(face_z, FACE_LEN, one, FACE_LEN, 0);
	one[0] = gunp;
	unpack(gun_z, GUN_LEN, one, GUN_LEN, 0);
	for (at = i = 0; i < 4; i++)		/* (gun_bm's order) */
		for (j = 0; j < 2; j++)
			for (k = 0; k < 2; k++) {
				gun_bmu[i][j][k] = gunp + at;
				at += gun_len[(i * 2 + j) * 2 + k];
			}
	free(unpack_back);
	unpack_back = NULL;
	return 1;
}

#define VH	160
#define COLS	64			/* rays, at most: a column each, 8 pixels wide */
#define TOP	16			/* the status line above it */
#define MAPN	32			/* (the biggest map; a smaller one walled round to it) */
#define CEIL	16			/* the ceiling, black; the floor, white (no dither:
					 * a big gray shimmered as you moved; draw fills
					 * them so: solid) */
#define FLOOR	0

/*
 * The levels: walls 1-9 and A (raytex.h's: 1 stone bricks, 2 cobbles,
 * 3 stone blocks, 4 gray bricks, 5 planks, 6 a portrait in stone, 7 a jail
 * cell, 8 the time machine's metal, 9 a portrait in wood, A a chalice);
 * '.' open; P where you start (facing north); F a frog; G an officer;
 * H health; M bullets; S shells; W the machine gun; C the cannon; T the time machine's panel (its GO button, lit once
 * the foes are gone: Option there, on through time).
 */
#define NHAND	3			/* (levels drawn by hand: the rest made, gen_level) */
#define NLEVEL	20
#define DOOR	11			/* (a map's D: a wooden door, Option opens it) */
#define PANEL	12			/* (T: the time machine's panel; PANEL_LIT, its button
					 * lit -- the two in turn, a blink, when it's time) */
#define PANEL_LIT 13
static const struct level {
	const char *name;
	char map[16][17];
} levels[NHAND] = {
	{ "The Dungeon", {
		"1111111111111111",
		"1....7..7..7...1",
		"1..............1",
		"1..22222..2222.1",
		"1..2.F.M..2..F.1",
		"1..2.......H...1",
		"1..2222D2222...1",
		"1..............1",
		"1......333D33..1",
		"1......3....3.F1",
		"1..H...3..G.3..1",
		"1......333333..1",
		"1..............1",
		"1....8888......1",
		"1..P.T..8...M..1",
		"1111188881111111" } },
	{ "The Great Hall", {
		"5555595555A55555",
		"5..............5",
		"5....G......F..5",
		"5..............5",
		"5..444..44..444A",
		"5..4F4..44..4.45",
		"9..4....H...D.45",
		"5..444..44..4445",
		"5....M.........5",
		"5......9F.9..G.5",
		"5......5..5....9",
		"5..H...5..5..W.5",
		"5..............5",
		"58.8....F......5",
		"58P8...........5",
		"58T8555555555555" } },
	{ "The Keep", {
		"1111111111111111",
		"1F...1....S..G.1",
		"1....1.........7",
		"1..F.1..666....1",
		"1....1..6.6..F.7",
		"1.H.......6....1",
		"11111D11111.1111",
		"1......C.......1",
		"1.33..G...33...7",
		"1.3.......3..F.1",
		"1.33.H..F.33...7",
		"1..............1",
		"1.....2222..M..1",
		"18.8..2..2..G..1",
		"18P8...........1",
		"18T8111111111111" } },
};
static int level;
/*
 * (A door opened: opened, 1 at its square. It swings back against one side
 * of its opening, inside it: the face of the block beside it that faces
 * into the opening -- doorface, at that block:
 * 1 + its side (0 an x side, 1 a y side) * 2 + 1 if it's the rays going
 * the + way that see it. any_open: one is.)
 */
static unsigned char opened[MAPN][MAPN + 1], doorface[MAPN][MAPN + 1];
static int any_open;
static int map_ver;			/* (the map changed: a door opened, a level) */
static int mapn;			/* (this level's size: blocks across) */

static int win = -1;
/* the map as the rays see it: 0 open, else the block's kind (1-3) */
static char mapb[MAPN][MAPN + 1];
static short *sintab;			/* [1024 + 256]: sin, 1/16384; cos(a) is sintab[a + 256]
					 * (this and recip allocated: in the program's data,
					 * they took it past the 32 KB block) */
static unsigned char pat[17][4];		/* gray at 0 (white) to 16 (black): a row's 4 bits */
static short camtab[COLS];		/* each column's place across the view, 1/16384 */
#define HMAX	(160 * 256 / 32)		/* (the tallest wall: the biggest view's rh, the
					 * nearest a wall gets, rayfill.S's 32) */
static long *recip;			/* [HMAX + 1]: 64 * 65536 / h, a wall's texture's step
					 * (h 0-HMAX; 640 was too few: a wall close by read
					 * past it) */
/*
 * The view's size, smaller for speed (- and +, as Wolfenstein's): its rays
 * (cols, each 8 pixels across), its rows worked out (rh: each two screen
 * rows), where it is (vxb, vy: under the status line); dw, dh: its size on
 * the screen.
 */
static const short sizes[][2] = { { 128, 80 }, { 160, 100 }, { 192, 120 }, { 224, 140 }, { 256, 160 } };
#define NSIZE	5
static int size = 2, cols, rh, vw, vxb, vy, dw, dh;
/* (no full screen: a window, the view as big as one can be: 224 by 140's) */
#define ZW	448
#define ZH	280
static int ww = ZW, wh = ZH;
#define SHADES	9
/*
 * Drawn as it goes on the screen, in fb2 -- a byte a column, 8 pixels, a
 * picture row two screen rows, each its dither's row: ntw, a texel's byte,
 * [shade][level * 4 + the row]; flat_lv, the flat grays' "textures". fb2:
 * the page not shown (full screen), or buf2 (a window's, copied to it);
 * its rows w2 bytes, s2 apart (the screen's 64, full screen).
 */
static unsigned char ntw[SHADES][68], flat_lv[17][64];
static unsigned char ntw_l[SHADES][68], ntw_r[SHADES][68];	/* (ntw's left half, its right) */
static unsigned short ntw2[SHADES][68];	/* (ntw's bytes twice: two columns at once) */
static unsigned long ntw4[SHADES][68];	/* (four times: four) */
/*
 * (fast: full screen, while the view turns or steps aside, every other
 * column cast and drawn, each beside itself too -- the walls are most of a
 * frame, and sideways it looks like a blur; walking on, or still, each its
 * own, as ever: going forward the halving showed. moving: this frame's;
 * sideways: a step aside this frame)
 */
static int fast = 1, moving, sideways;
/* (the mouse's turning: Options' Mouse Speed, 1-5 -- of the 1024, a count
 * turns mspeed_f[ms] / 2: 3, 2 a count, the default) */
static int mspeed = 3;
static const unsigned char mspeed_f[6] = { 0, 2, 3, 4, 6, 8 };
static unsigned char *fb2, *buf2;
static int w2, s2;
/*
 * (Full screen: the main screen and the alternate (macplusfb's) -- page:
 * their addresses; back: the one drawn into; flip_vbl: the blank count as
 * the last was shown (drawn into again only after the next); pinit: to
 * clear first (its border, its HUD))
 */
static int health;			/* (the game's, below) */
#define FVY	4			/* (full screen: the view's top -- 240 rows at most) */
#define FVH	240
#define MSG_Y	249			/* (a message's line, under the view) */
#define HUD_Y	266			/* (the HUD: from its line to the screen's foot) */
#define FULL_MAX 2			/* (the biggest view full screen, the HUD under it) */
static int full, back, fbfd = -1, pinit[2];
static unsigned char *page[2];
static unsigned long flip_vbl;
static void hud_frame(unsigned char *p);
static void ptext_big(unsigned char *p, int x, int y, const char *s, int k);
static char *num(char *s, int v);
/*
 * (A window: only the band of picture rows with walls or sprites in it
 * drawn, cleared and copied -- this frame's and the last's; above and below
 * it, solid ceiling and floor already, as they were. b_lo, b_hi: this
 * frame's band; p_lo, p_hi: the last's; b_full: all of it (opened, sized,
 * exposed))
 */
static int b_lo, b_hi, p_lo, p_hi, b_full = 1, cl_a, cl_b;	/* (cl: the gun's rows touched) */
/*
 * (Each column's rows not ceiling or floor as last drawn -- a wall, a
 * sprite: [dlo, dhi) -- on each page, and the window's (2). A frame clears
 * only those, less where its own wall goes: a wall's column draws all of
 * its own rows anyway)
 */
static unsigned char dlo[3][COLS], dhi[3][COLS];
static int gun_state(long t);
static long row2[VH + 1];		/* (a picture row's place in fb2: 2 y s2 -- an int's
					 * multiply a library call on the 68000) */
void tex_col_w(unsigned char *p, long n, const unsigned char *t, const unsigned char *nt, long v,
	       long dv, long ph, long stride);
void spr_col_w(unsigned char *p, long n, const unsigned char *t, const unsigned char *nt, long v,
	       long dv, long ph, long stride);
void copy_w(unsigned char *dst, const unsigned char *src, long rows, long stride, long bytes,
	    long sstride);
void clear_rows(unsigned char *p, long rows, long stride, long bytes, long v);
/* (full screen's: rows 64 apart, at fixed places) */
void tex_col64(unsigned char *p, long n, const unsigned char *t, const unsigned char *nt, long v,
	       long dv, long ph);
void tex_col64q(unsigned char *p, long n, const unsigned char *t, const unsigned long *nt4, long v,
		long dv, long ph);
void tex_col64w(unsigned char *p, long n, const unsigned char *t, const unsigned short *nt2, long v,
		long dv, long ph);	/* (two columns at once, p even: the view moving) */
void spr_col64(unsigned char *p, long n, const unsigned char *t, const unsigned char *nt, long v,
	       long dv, long ph);
void spr_col64l(unsigned char *p, long n, const unsigned char *t, const unsigned char *nt, long v,
		long dv, long ph);	/* (half a byte: its left 4 pixels; r, its right) */
void spr_col64r(unsigned char *p, long n, const unsigned char *t, const unsigned char *nt, long v,
		long dv, long ph);
void spr_col64p(unsigned char *p, long n, const unsigned char *tl, const unsigned char *tr,
		const unsigned char *ntl, const unsigned char *ntr, long v, long dv, long ph);
/* (full screen: each page's band as last drawn on it -- cleared, since,
 * only where it or this frame's is) */
static int pb_lo[2], pb_hi[2];
/* (the gun's picture -- still 0, firing 1 -- as last drawn on each page,
 * and the window's (2); -1, none: its rows outside the band left alone if
 * it's the same) */
static int gun_on[3] = { -1, -1, -1 };
#define KICK	4			/* (the pistol's kick, a step of it: rows up) */
static int kfd = -1, grabbed;		/* (the keyboard's events, ours: grabbed) */
static unsigned char held[KEY_MAX / 8 + 1];
#define HELD(k)	(held[(k) >> 3] & (1 << ((k) & 7)))

static volatile unsigned long *vblp;	/* (the kernel's count of blanks: MACPLUSFB_VBLADDR's) */

/* the time, in ms: the blanks counted (16.625 ms each, 60.15 a second) --
 * the system's clock moves only at its tick, 40 ms: a frame often found no
 * time gone, nothing moved, the same view drawn again */
static long now_ms(void)
{
	struct timespec t;

	if (vblp) {
		unsigned long n = *vblp & 0x7fffffff;

		return (long)(n * 16 + (n * 5 >> 3));
	}
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* sin by its recurrence, s(n+1) = 2 cos(d) s(n) - s(n-1), in 1/2^30 */
static int make_tables(void)
{
	static const unsigned char bayer[4][4] = {
		{ 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
	long long c2 = 2147443222LL, s0 = 0, s1 = 6588356, s2;
	int i, l, y, x;

	if (!(sintab = malloc((1024 + 256) * sizeof(*sintab))) || !(recip = malloc((HMAX + 1) * sizeof(*recip))))
		return 0;
	for (i = 0; i < 1024 + 256; i++) {
		sintab[i] = (short)((s0 + (1 << 15)) >> 16);
		s2 = ((c2 * s1) >> 30) - s0;
		s0 = s1;
		s1 = s2;
	}
	for (l = 0; l <= 16; l++)
		for (y = 0; y < 4; y++) {
			pat[l][y] = 0;
			for (x = 0; x < 4; x++)
				if (bayer[y][x] < l)
					pat[l][y] |= 8 >> x;
		}
	recip[0] = 64L << 16;
	for (i = 1; i <= HMAX; i++)
		recip[i] = (64L << 16) / i;
	/* (a texel's 8 pixels, shaded by how far: each gray the same step
	 * darker -- its contrast kept; a share of the way to black flattened it) */
	for (i = 0; i < SHADES; i++)
		for (l = 0; l <= 16; l++)
			for (y = 0; y < 4; y++) {
				int k = l + i > 16 ? 16 : l + i;

				ntw[i][l * 4 + y] = pat[k][y] << 4 | pat[k][y];
				ntw2[i][l * 4 + y] = ntw[i][l * 4 + y] * 0x101;
				ntw4[i][l * 4 + y] = ntw[i][l * 4 + y] * 0x1010101UL;
				ntw_l[i][l * 4 + y] = pat[k][y] << 4;
				ntw_r[i][l * 4 + y] = pat[k][y];
			}
	for (l = 0; l <= 16; l++)		/* (levels times 4, as the textures') */
		memset(flat_lv[l], l * 4, 64);
	return 1;
}

/* where you are (1/256 of a block) and which way (0-1023) */
static long px = 8 * 256 + 128, py = 13 * 256 + 128;
static int ang = 768;			/* (up the map) */

static int wall_at(long x, long y)
{
	int mx = x >> 8, my = y >> 8;

	if (mx < 0 || my < 0 || mx >= MAPN || my >= MAPN)
		return 1;
	return mapb[my][mx];
}

/* the 68000's own: 16 by 16 bits, and 32 by 16 (gcc -Os calls a library's
 * 32-bit multiply and divide, a few hundred cycles each) */
static inline long muls16(short a, short b)
{
	long r = a;

	__asm__("muls.w %1,%0" : "+d" (r) : "dm" (b));
	return r;
}

static inline unsigned long mulu16(unsigned short a, unsigned short b)
{
	unsigned long r = a;

	__asm__("mulu.w %1,%0" : "+d" (r) : "dm" (b));
	return r;
}

static inline unsigned short divu16(unsigned long a, unsigned short b)	/* (a / b under 65536) */
{
	__asm__("divu.w %1,%0" : "+d" (a) : "dm" (b));
	return a;
}

/* each column's: its wall's top and foot, its flat gray, its shade; its
 * texture column, and down it (16.16) at its top row and a row (rayfill.S's
 * cast_cols makes them: as laid out there) */
struct col {
	short top, bot, lvl, shade;
	const unsigned char *tex;
	long v, dv;
	short side;			/* (the side, and the square, it hit) */
	const char *cell;
	short h;			/* (its wall's height: how near, for the sprites) */
};
static struct col col[COLS];
static short cam_even[COLS / 2];	/* (the even columns' places across) */
struct ray_in {
	short dx, dy, plx, ply;
	long px, py;
	short fx, fy;
	const char *here;
	long rh;
	const short *camtab;
	const unsigned char *tex;
	const long *recip;
	long cols;
	struct col *out;
	long stride;			/* (out's: a column's, or every other's) */
};
void cast_cols(struct ray_in *in);
static const int textured = 1;		/* (walls always textured: flat grays were no faster) */

/*
 * Each column's ray: the grid's lines crossed in turn, x's or y's,
 * whichever's nearer, till a block; its distance square to the view
 * (no fish-eye), its wall that much shorter.
 */
/*
 * The rays: every other column's cast (cast_cols, by hand); a column
 * between two that hit the same side of the same block, the two's
 * average (a flat wall's height and texture go evenly across it); else
 * its own ray. Half the rays, much the same picture.
 */
/* a door opened: its picture, not the wall's, on the face it lies against
 * (its column in it the same) */
static void door_side(struct col *c, short cam, const struct ray_in *in)
{
	const char *cell = c->cell;
	long r;
	int v;

	if (!cell || !textured)
		return;
	v = doorface[0][cell - &mapb[0][0]];
	if (!v || ((v - 1) >> 1) != c->side)
		return;
	r = c->side == 0 ? in->dx + (muls16(in->plx, cam) >> 14) : in->dy + (muls16(in->ply, cam) >> 14);
	if ((r > 0) != ((v - 1) & 1))		/* (the face toward the ray: that side's) */
		return;
	for (v = 0; v < TEX_N; v++)		/* (its column, on the door's own) */
		if (c->tex >= texp[v] && c->tex < texp[v] + 4096) {
			c->tex = texp[DOOR - 1] + (c->tex - texp[v]);
			break;
		}
}

/*
 * The rays: every other column's cast (cast_cols, by hand); a column
 * between two that hit the same side of the same block, the two's
 * average (a flat wall's height and texture go evenly across it); else
 * its own ray. Half the rays, much the same picture. (Every third was
 * tried: on far walls, a block a few columns wide, most threes straddle
 * two blocks -- more rays, not fewer.)
 */
static void cast(void)
{
	struct ray_in in;
	int k, half = cols / 2;

	in.dx = sintab[ang + 256], in.dy = sintab[ang];			/* (1/16384) */
	in.plx = muls16(-in.dy, 10813) >> 14, in.ply = muls16(in.dx, 10813) >> 14;	/* (66 degrees across) */
	in.px = px, in.py = py;
	in.fx = px & 255, in.fy = py & 255;
	in.here = &mapb[py >> 8][px >> 8];
	in.rh = rh;
	in.tex = (const unsigned char *)texp;	/* (the walls' table: rayfill.S) */
	in.recip = recip;
	in.camtab = cam_even;
	in.cols = half;
	in.out = col;
	in.stride = 2 * sizeof(struct col);	/* (into every other) */
	cast_cols(&in);
	if (any_open)
		for (k = 0; k < half; k++)
			door_side(&col[2 * k], cam_even[k], &in);
	if (moving) {			/* (each odd column its pair's even one's: the
					 * pairs start where the screen's byte is even) */
		for (k = 1; k < cols; k += 2)
			col[k] = col[(vxb & 1) && k + 1 < cols ? k + 1 : k - 1];
		return;
	}
	in.stride = sizeof(struct col);
	for (k = 0; k < half; k++) {
		struct col *c = &col[2 * k + 1];
		const struct col *L = c - 1, *R = c + 1;

		if (k + 1 < half && L->cell == R->cell && L->side == R->side) {
			long d = R->tex - L->tex;	/* (columns of one texture: 64s apart) */

			c->top = (L->top + R->top) >> 1;
			c->bot = (L->bot + R->bot + 1) >> 1;
			c->lvl = L->lvl, c->shade = L->shade, c->side = L->side, c->cell = L->cell;
			c->tex = L->tex + d / 128 * 64;
			c->v = (L->v + R->v) >> 1;
			c->dv = (L->dv + R->dv) >> 1;
			c->h = (L->h + R->h) >> 1;
		} else {			/* (a corner, an edge: its own ray) */
			in.camtab = &camtab[2 * k + 1];
			in.cols = 1;
			in.out = c;
			cast_cols(&in);
			if (any_open)
				door_side(c, camtab[2 * k + 1], &in);
		}
	}
}

/* dv (16.16, under 2^23) times rows (under 65536): two 16-bit multiplies,
 * not the library's 32-bit one */
static inline long mul_dv(long dv, unsigned short n)
{
	return (long)(mulu16(dv >> 16, n) << 16) + mulu16(dv, n);
}

/* ---- full screen: the Plus's two pages ---- */

#define MACPLUSFB_PAGE	_IOW('F', 0x90, int)		/* (macplusfb's: 0 main, 1 alternate) */
#define MACPLUSFB_VBLS	_IOR('F', 0x91, unsigned long)
#define MACPLUSFB_ALT	_IOR('F', 0x92, unsigned long)
#define MACPLUSFB_WAITVBL _IOW('F', 0x93, unsigned long)	/* (a blank after that count) */
#define MACPLUSFB_VBLADDR _IOR('F', 0x95, unsigned long)	/* (the count's own address) */

/*
 * A blank after count n (the page then shown, no longer): where the kernel
 * keeps the count read (MACPLUSFB_VBLADDR: no MMU), again and again -- no
 * system call, no sleep (each a trip through the scheduler). (An older
 * kernel: asked, and slept for, as before.)
 */
static void vbl_after(unsigned long n)
{
	if (!vblp)
		ioctl(fbfd, MACPLUSFB_WAITVBL, n);
	else
		while ((*vblp & 0x7fffffff) == n)
			;
}

/* (a row of page p, from byte x0, n bytes: v; its pixels at x, black) */
static void pbytes(unsigned char *p, int y, int x0, int n, int v)
{
	memset(p + y * 64 + x0, v, n);
}

static void pdot(unsigned char *p, int x, int y)
{
	p[y * 64 + (x >> 3)] |= 0x80 >> (x & 7);
}

/* (text in the fixed font, black, at x, y on page p) */
static void ptext(unsigned char *p, int x, int y, const char *s)
{
	for (; *s && x + 6 <= 512; s++, x += 6) {
		const unsigned char *g = font6x13 + 13 * (*s < 32 || *s > 126 ? 0 : *s - 32);
		unsigned char *q = p + y * 64 + (x >> 3);
		int r;

		for (r = 0; r < 13; r++, q += 64) {
			unsigned v = (unsigned)(g[r] & 0xfc) << 8 >> (x & 7);

			q[0] |= v >> 8;
			if ((x >> 3) + 1 < 64)
				q[1] |= v;
		}
	}
}

/* the page to draw into: shown no longer (the last flip's blank passed),
 * cleared if it's to be (its frame round the view) */
static void full_prep(void)
{
	unsigned char *p = page[back];

	vbl_after(flip_vbl);		/* (a blank since the flip) */
	fb2 = p + (FVY + vy) * 64 + vxb;
	if (!pinit[back])
		return;
	pinit[back] = 0;
	{
		int c;				/* (all of its view to clear: its ceiling black) */

		for (c = 0; c < COLS; c++)
			dlo[back][c] = 0, dhi[back][c] = rh;
	}
	gun_on[back] = -1;
	memset(p, 0, 64 * 342);			/* (white; its HUD drawn anew) */
	hud_frame(p);
	if (vxb > 0) {				/* (a black line round the view) */
		int y, y0 = FVY + vy;

		pbytes(p, y0 - 1, vxb, w2, 0xff);
		pbytes(p, y0 + dh, vxb, w2, 0xff);
		for (y = y0 - 1; y <= y0 + dh; y++) {
			pdot(p, vxb * 8 - 1, y);
			pdot(p, vxb * 8 + dw, y);
		}
	}
}

/* the page drawn, shown (from the next blank); the other the one to draw */
static void full_flip(void)
{
	pb_lo[back] = b_lo, pb_hi[back] = b_hi;	/* (its band, with the sprites') */
	flip_vbl = ioctl(fbfd, MACPLUSFB_PAGE, back);	/* (it answers with the blanks so far) */
	back ^= 1;
}

/* the walls, a column at a time, into fb2 -- their band's rows, and
 * the last frame's, cleared first) */
/* (column c's picture rows a to b: ceiling above mid, floor below) */
static void clear_col(int c, int a, int b, int mid, unsigned char cv, unsigned char fv)
{
	unsigned char *q;

	if (a >= b)
		return;
	q = fb2 + row2[a] + c;
	for (; a < b; a++, q += 2 * s2)
		q[0] = q[s2] = a < mid ? cv : fv;
}

#define SAME_COL(a, b)	((a)->tex == (b)->tex && (a)->top == (b)->top && (a)->bot == (b)->bot && \
			 (a)->shade == (b)->shade)

static void draw_w(long t)
{
	int c, lo = rh, hi = 0, g = full ? back : 2, mid = rh / 2, skip = 0;
	int gc0 = (w2 - 16) / 2, gn = 16, gtop = (2 * rh - 128 - 2 * KICK) / 2;	/* (the gun's columns, its
								 * top row: kicked up, too) */
	unsigned char cv = CEIL ? 0xff : 0, fv = FLOOR ? 0xff : 0;

	if (gtop < 0)
		gtop = 0;
	if (b_full && !full)			/* (all of it: none as it's thought) */
		for (c = 0; c < cols; c++)
			dlo[2][c] = 0, dhi[2][c] = rh;
	if (gun_on[g] != gun_state(t))		/* (a new gun picture: its rows cleared) */
		for (c = gc0; c < gc0 + gn && c < cols; c++) {
			if (dlo[g][c] > gtop)
				dlo[g][c] = gtop;
			dhi[g][c] = rh;
		}
	p_lo = b_lo, p_hi = b_hi;
	cl_a = rh, cl_b = 0;
	for (c = 0; c < cols; c++) {
		const struct col *L = &col[c];
		int tl = L->top, bl = L->bot, ol = dlo[g][c], oh = dhi[g][c];

		if (tl >= bl)			/* (no wall: none of it its) */
			tl = bl = mid;
		/* (last time's, less the wall: above it, below it) */
		clear_col(c, ol, oh < tl ? oh : tl, mid, cv, fv);
		clear_col(c, ol > bl ? ol : bl, oh, mid, cv, fv);
		if (c >= gc0 && c < gc0 + gn) {	/* (the gun's: its rows touched) */
			int a0 = ol < tl ? ol : tl, a1 = oh > bl ? oh : bl;

			if (ol >= oh)
				a0 = tl, a1 = bl;
			if (a0 < cl_a)
				cl_a = a0;
			if (a1 > cl_b)
				cl_b = a1;
		}
		dlo[g][c] = tl < bl ? tl : rh, dhi[g][c] = tl < bl ? bl : 0;	/* (now's: the sprites' too) */
		if (tl >= bl)
			continue;
		if (tl < lo)
			lo = tl;
		if (bl > hi)
			hi = bl;
		/* (full screen, from an even byte: the columns after it that show
		 * the same column of the same texture over the same rows -- a wall
		 * near enough that its texture's wider than the screen's columns,
		 * or the view moving, each pair one ray's -- drawn with it, two
		 * or four at once: a word, a long, where a byte went) */
		if (skip)
			skip--;			/* (drawn with the one before) */
		else if (s2 == 64 && textured && ((c ^ vxb) & 1) == 0 && c + 1 < cols && SAME_COL(L, L + 1)) {
			if (c + 3 < cols && SAME_COL(L, L + 2) && SAME_COL(L, L + 3)) {
				tex_col64q(fb2 + row2[tl] + c, bl - tl, L->tex, ntw4[L->shade],
					   L->v > 0 ? L->v : 0, L->dv, (2 * tl) & 3);
				skip = 3;
			} else {
				tex_col64w(fb2 + row2[tl] + c, bl - tl, L->tex, ntw2[L->shade],
					   L->v > 0 ? L->v : 0, L->dv, (2 * tl) & 3);
				skip = 1;
			}
		} else if (s2 == 64)		/* (full screen) */
			tex_col64(fb2 + row2[tl] + c, bl - tl, textured ? L->tex : flat_lv[L->lvl],
				  ntw[textured ? L->shade : 0], textured && L->v > 0 ? L->v : 0,
				  textured ? L->dv : 0, (2 * tl) & 3);
		else if (textured)
			tex_col_w(fb2 + row2[tl] + c, bl - tl, L->tex, ntw[L->shade], L->v < 0 ? 0 : L->v,
				  L->dv, (2 * tl) & 3, s2);
		else
			tex_col_w(fb2 + row2[tl] + c, bl - tl, flat_lv[L->lvl], ntw[0], 0, 0,
				  (2 * tl) & 3, s2);
		if (tl > 0)			/* (its top and foot: a line) */
			fb2[row2[tl] + c] = 0xff;
		if (bl < rh)
			fb2[row2[bl] - s2 + c] = 0xff;
	}
	b_lo = lo, b_hi = hi;
	if (b_full && !full)
		p_lo = 0, p_hi = rh;
}

/* the walls: full screen, into the page not shown (once it's not) */
static void draw(long t)
{
	if (full)
		full_prep();
	draw_w(t);
}

static long fire_t = -1000, turn_t;	/* (turn_t: the turning's start) */
static long auto_t = -1000;		/* (the machine gun last held: its flash flickers) */

/* (a window's) the view on the screen: at once if it's ours, else through
 * the desktop */
static void show(void)
{
	int stride, y, x0 = vxb * 8, y0 = TOP + vy;
	unsigned char *s = nug_screen_at(win, x0, y0, x0 + dw, y0 + dh, &stride);

	if (!s) {
		for (y = 0; y < dh; y++)
			nug_bits(win, x0, y0 + y, dw, 1, (const unsigned short *)(fb2 + y * w2), NUG_COPY);
		return;
	}
	s += y0 * stride + vxb;
	{
		/* (the band, now's and the last's; and the gun's own rectangle,
		 * below it, 16 bytes across) */
		int a = b_lo < p_lo ? b_lo : p_lo, b = b_hi > p_hi ? b_hi : p_hi, g = rh - 64;

		if (b_full)
			a = 0, b = rh;
		b_full = 0;
		if (g < 0)
			g = 0;
		if ((long)s & 1) {
			for (y = 2 * a; y < 2 * b; y++)
				memcpy(s + y * stride, fb2 + y * w2, w2);
			for (y = 2 * (b > g ? b : g); y < dh; y++)
				memcpy(s + y * stride + (w2 - 16) / 2, fb2 + y * w2 + (w2 - 16) / 2, 16);
			return;
		}
		if (a < b)
			copy_w(s + 2 * a * stride, fb2 + row2[a], 2 * (b - a), stride, w2, w2);
		if (g < a)		/* (above the band: the gun's top) */
			copy_w(s + 2 * g * stride + (w2 - 16) / 2, fb2 + row2[g] + (w2 - 16) / 2,
			       2 * (a - g), stride, 16, w2);
		if (b < rh)		/* (below it: the gun's rest) */
			copy_w(s + 2 * (b > g ? b : g) * stride + (w2 - 16) / 2,
			       fb2 + row2[b > g ? b : g] + (w2 - 16) / 2,
			       2 * (rh - (b > g ? b : g)), stride, 16, w2);
	}
}

/* round the view: white, a black line at its edge (its ceiling's black) */
static void border(void)
{
	int x0 = vxb * 8, y0 = TOP + vy;

	if (full) {			/* (both pages, as each is next drawn) */
		pinit[0] = pinit[1] = 1;
		b_full = 1;
		return;
	}
	b_full = 1;			/* (all of the view again) */
	gun_on[2] = -1;
	nug_fill(win, 0, TOP, ww, TOP + wh, NUG_WHITE);
	if (dw < ww)
		nug_frame(win, x0 - 1, y0 - 1, x0 + dw + 1, y0 + dh + 1);
}

/* the view's size: its rays across, its rows, its place; its border */
static void set_size(int i)
{
	int c;

	c = full ? FULL_MAX : NSIZE - 2;	/* (a window: 224 at most) */
	size = i < 0 ? 0 : i > c ? c : i;
	vw = sizes[size][0];
	rh = sizes[size][1];		/* (a column 8 pixels across, a row 2 down) */
	dw = 2 * vw;
	dh = 2 * rh;
	w2 = dw / 8;
	s2 = full ? 64 : w2;
	for (c = 0; c <= rh && c <= VH; c++)
		row2[c] = (long)mulu16(2 * c, s2);
	if (!full && !buf2 && !(buf2 = malloc(ZW / 8 * ZH)))	/* (the largest, once) */
		return;
	cols = vw / 4;
	if (full) {			/* (the whole screen: under the status line) */
		vxb = (64 * 8 - dw) / 16;
		vy = (FVH - dh) / 2;
	} else {
		vxb = (ww - dw) / 16;
		vy = (wh - dh) / 2;
		fb2 = buf2;
	}
	for (c = 0; c < cols; c++)
		camtab[c] = (long)(2 * c + 1) * 16384 / cols - 16384;
	for (c = 0; c < cols / 2; c++)
		cam_even[c] = camtab[2 * c];
	border();
}

/* ---- the game: the frogs, the pickups, you ---- */

#define NENT	80
enum { E_FOE, E_HEALTH, E_AMMO, E_SHELLS, E_MGUN, E_CANNON };
#define FOE(e)	((e)->kind == E_FOE)

/*
 * The foes' kinds (raysprites.h's, in its order; each KF frames: walking 4,
 * aiming, firing -- or biting --, hurt, dying 5): how tough, how fast
 * (1/256 of a block a second), whether they shoot (else bite, close), how
 * much they hurt you, how sure a shot (near: worse farther), how long
 * between (and as much again, at random); and what a shooter drops, dead
 * (its gun's: bullets, or a heavy one's shells)
 */
static const struct foe {
	short hp, speed;
	char ranged, dmin, dmax, acc;
	short delay;
	char drop;
} foe[NKIND] = {
	{ 100, 300, 0, 8, 13, 0, 900, 0 },		/* frog */
	{ 60, 230, 1, 4, 8, 75, 1400, E_AMMO },		/* ratman */
	{ 80, 256, 1, 6, 12, 85, 1100, E_AMMO },	/* officer */
	{ 90, 420, 0, 8, 14, 0, 700, 0 },		/* bmonkey: quick */
	{ 70, 360, 0, 6, 10, 0, 600, 0 },		/* bug */
	{ 100, 256, 1, 7, 13, 85, 1000, E_AMMO },	/* outcast */
	{ 160, 380, 0, 12, 20, 0, 800, 0 },	/* hindring: a beast */
	{ 140, 220, 1, 8, 14, 90, 800, E_AMMO },	/* droid */
	{ 150, 240, 1, 10, 16, 80, 900, E_AMMO },	/* wargrin: flame */
	{ 260, 180, 1, 14, 22, 85, 1300, E_SHELLS },	/* harubus: heavy */
	{ 320, 260, 1, 12, 20, 95, 700, E_SHELLS },	/* outleader: theirs */
};
enum { F_IDLE, F_CHASE, F_DYING, F_DEAD };
static struct ent {
	long x, y;			/* (1/256 of a block) */
	char kind, state, on;		/* (on: a pickup not taken yet) */
	char type;			/* (a foe's: foe[]) */
	short hp;
	long t0, hit_t, seen_t;		/* (its state's start; its last bite -- an officer's
					 * next shot; its last look) */
	long aim_t, pain_t;		/* (an officer's: aiming from, 0 not; last hit) */
	char shot;			/* (this aim's shot fired; a pickup's: dropped,
					 * so less in it) */
	long d;				/* (this frame: how far, for the order) */
} *ent;					/* ([NENT], allocated: in the program's data it
					 * took it past 32 KB) */
static int nent, frogs_left;		/* (foes left) */
static char *panel_at[4];		/* (the time machine's panel: its blocks) */
static int npanel;
static int health, dead, won;

/*
 * The weapons (1 to 4: the number keys): the knife (close, no ammo), the
 * pistol and the machine gun (bullets; the machine gun's held down), the
 * hand cannon (shells: slow, and hard). The knife and the pistol from the
 * start; the others picked up (W, C on a map).
 */
#define NWEAP	4
static const struct weap {
	const char *name;
	char ammo, autofire;		/* (ammo: none, bullets, shells) */
	short dmg, rate, reach;		/* (rate: ms between; reach: how far, 0 any) */
	short hz, hz2, ms;		/* (its sound) */
} weap[NWEAP] = {
	{ "KNIFE", 0, 0, 35, 450, 320, 300, 200, 60 },
	{ "PISTOL", 1, 0, 25, 380, 0, 700, 90, 120 },
	{ "MACHINE GUN", 1, 1, 16, 100, 0, 900, 300, 40 },
	{ "CANNON", 2, 0, 70, 700, 0, 200, 60, 250 },
};
static int weapon = 1, owned = 3, ammo[3];	/* (owned: a bit a weapon; ammo[1] bullets, [2] shells) */
static long hurt_t = -10000, pick_t = -10000, kill_t = -10000, msg_t;	/* (the face's) */
static const char *msg;			/* (a line in the status, for a while) */
static char note[40];			/* (what you picked up: over msg, till note_t) */
static long note_t;

static void sfx(int hz, int hz2, int ms)
{
	struct nug_note n = { hz, hz2, ms, 200, NUG_FADE };

	nug_notes(&n, 1);
}

/* ---- the levels after the first three: made, each the same every time
 * (its own seed) -- rooms, corridors between them, doors where a corridor
 * meets a room, the time machine in a wall of the room farthest from where
 * you start; bigger, with more foes and worse, as they go ---- */

static char grid[MAPN][MAPN + 1];	/* (a level as characters, as levels[]'s) */
static unsigned long gseed;
static const char *const made_name[NLEVEL - NHAND] = {
	"The Cellars", "The Barracks", "The Armory", "The Long Gallery", "The Crypt",
	"The Kitchens", "The Chapel", "The Library", "The Throne Room", "The Dungeons Below",
	"The Watchtower", "The Catacombs", "The Forge", "The Great Stair", "The Vaults",
	"The Ramparts", "The Heart of the Keep" };
/* (when each kind first comes: its level, from 0) */
static const char foe_from[NKIND] = { 0, 3, 1, 4, 5, 7, 9, 11, 13, 15, 17 };

static int grnd(int n)
{
	gseed = gseed * 1103515245UL + 12345;
	return (int)((gseed >> 16) & 0x7fff) % n;
}

static int g_wall(int x, int y)
{
	char c = grid[y][x];

	return c != '.' && c != 'D';
}

static void g_corridor(int x0, int y0, int x1, int y1)
{
	int across = grnd(2);

	while (x0 != x1 || y0 != y1) {
		if (grid[y0][x0] != 'D')
			grid[y0][x0] = '.';
		if ((across && x0 != x1) || y0 == y1)
			x0 += x1 > x0 ? 1 : -1;
		else
			y0 += y1 > y0 ? 1 : -1;
	}
	grid[y0][x0] = '.';
}

/* (a square seen through: open, or something on it -- not a wall, nor a
 * door shut) */
static int g_open(int x, int y)
{
	char c = grid[y][x];

	return c == '.' || c == 'P' || (c >= 'a' && c <= 'z') || (c && strchr("HMSWC", c));
}

/* (from square a to b: nothing in the way -- the line between its middles,
 * an eighth of a block at a time; or either beside it, a third of a block
 * over: a corner grazed, seen) */
static int g_line(int x0, int y0, int x1, int y1)
{
	int dx = x1 - x0, dy = y1 - y0, i, n = (abs(dx) > abs(dy) ? abs(dx) : abs(dy)) + 1;

	for (i = 1; i < n; i++)
		if (!g_open((x0 + dx * i / n) / 8, (y0 + dy * i / n) / 8))
			return 0;
	return 1;
}

static int g_sees(int ax, int ay, int bx, int by)
{
	int x0 = ax * 8 + 4, y0 = ay * 8 + 4, x1 = bx * 8 + 4, y1 = by * 8 + 4;
	int ox = by > ay ? -3 : by < ay ? 3 : 0, oy = bx > ax ? 3 : bx < ax ? -3 : 0;

	return g_line(x0, y0, x1, y1) || g_line(x0 + ox, y0 + oy, x1 + ox, y1 + oy) ||
	       g_line(x0 - ox, y0 - oy, x1 - ox, y1 - oy);
}

/* (a character on an open square of room k, far enough from you -- a foe,
 * out of your sight as you start: placed) */
static int g_place(const signed char *rm, int k, char c, int sx, int sy)
{
	int t;

	for (t = 0; t < 60; t++) {
		int x = rm[0] + grnd(rm[2]), y = rm[1] + grnd(rm[3]);

		if (grid[y][x] == '.' && abs(x - sx) + abs(y - sy) > 5 &&
		    !(c >= 'a' && c <= 'z' && g_sees(sx, sy, x, y))) {
			grid[y][x] = c;
			return 1;
		}
	}
	(void)k;
	return 0;
}

static void gen_level(int l)
{
	static signed char rm[24][4];	/* (each room: x, y, across, down) */
	static char inroom[MAPN][MAPN];
	int n = 18 + (l - NHAND) * 14 / (NLEVEL - 1 - NHAND), nr = 0, want = 4 + n * n / 60;
	int i, j, k, x, y, sx, sy, far = 0, nfoe, shots = 0, kinds = 0;
	char wc = "13452"[l % 5], kind_ok[NKIND];

	gseed = 0x5eed + (unsigned long)l * 7919;
	mapn = n;
	memset(inroom, 0, sizeof(inroom));
	for (y = 0; y < MAPN; y++) {
		memset(grid[y], y < n ? wc : '1', MAPN);
		grid[y][MAPN] = 0;
	}
	for (k = 0; k < 400 && nr < want && nr < 24; k++) {	/* (rooms, apart) */
		int w = 3 + grnd(5), h = 3 + grnd(5), rx = 1 + grnd(n - w - 1), ry = 1 + grnd(n - h - 1);

		for (i = 0; i < nr; i++)
			if (rx < rm[i][0] + rm[i][2] + 1 && rm[i][0] < rx + w + 1 &&
			    ry < rm[i][1] + rm[i][3] + 1 && rm[i][1] < ry + h + 1)
				break;
		if (i < nr)
			continue;
		rm[nr][0] = rx, rm[nr][1] = ry, rm[nr][2] = w, rm[nr][3] = h;
		for (y = ry; y < ry + h; y++)
			for (x = rx; x < rx + w; x++)
				grid[y][x] = '.', inroom[y][x] = 1;
		nr++;
	}
	for (i = 1; i < nr; i++) {		/* (each to the nearest before it) */
		int best = 0, bd = 9999;

		for (j = 0; j < i; j++) {
			int d = abs(rm[i][0] - rm[j][0]) + abs(rm[i][1] - rm[j][1]);

			if (d < bd)
				bd = d, best = j;
		}
		g_corridor(rm[i][0] + rm[i][2] / 2, rm[i][1] + rm[i][3] / 2,
			   rm[best][0] + rm[best][2] / 2, rm[best][1] + rm[best][3] / 2);
	}
	for (k = 0; k < nr / 4; k++) {		/* (and a few more: ways round) */
		i = grnd(nr), j = grnd(nr);
		g_corridor(rm[i][0] + rm[i][2] / 2, rm[i][1] + rm[i][3] / 2,
			   rm[j][0] + rm[j][2] / 2, rm[j][1] + rm[j][3] / 2);
	}
	for (y = 1; y < n - 1; y++)		/* doors: a corridor into a room */
		for (x = 1; x < n - 1; x++) {
			if (grid[y][x] != '.' || inroom[y][x] || grnd(2) || grid[y - 1][x] == 'D' ||
			    grid[y + 1][x] == 'D' || grid[y][x - 1] == 'D' || grid[y][x + 1] == 'D')
				continue;		/* (and none beside another) */
			if (g_wall(x - 1, y) && g_wall(x + 1, y) && !g_wall(x, y - 1) && !g_wall(x, y + 1) &&
			    (inroom[y - 1][x] || inroom[y + 1][x]))
				grid[y][x] = 'D';
			else if (g_wall(x, y - 1) && g_wall(x, y + 1) && !g_wall(x - 1, y) &&
				 !g_wall(x + 1, y) && (inroom[y][x - 1] || inroom[y][x + 1]))
				grid[y][x] = 'D';
		}
	for (y = 1; y < n - 1; y++)		/* (a portrait, a cell, a chalice, here and there) */
		for (x = 1; x < n - 1; x++)
			if (grid[y][x] == wc && (inroom[y - 1][x] || inroom[y + 1][x] || inroom[y][x - 1] ||
						 inroom[y][x + 1]) && !grnd(14))
				grid[y][x] = "679A"[grnd(4)];
	sx = rm[0][0] + rm[0][2] / 2, sy = rm[0][1] + rm[0][3] / 2;
	grid[sy][sx] = 'P';
	for (i = 1; i < nr; i++)		/* the room farthest */
		if (abs(rm[i][0] - sx) + abs(rm[i][1] - sy) > abs(rm[far][0] - sx) + abs(rm[far][1] - sy))
			far = i;
	/* the time machine: in a wall of it, its panel in the middle */
	for (k = 0; k < 4; k++) {
		int cx = rm[far][0] + rm[far][2] / 2, cy = rm[far][1] + rm[far][3] / 2;
		int hz = k < 2, wx = hz ? cx : k == 2 ? rm[far][0] - 1 : rm[far][0] + rm[far][2];
		int wy = !hz ? cy : k == 0 ? rm[far][1] - 1 : rm[far][1] + rm[far][3];
		int ax = hz, ay = !hz;

		if (g_wall(wx, wy) && g_wall(wx - ax, wy - ay) && g_wall(wx + ax, wy + ay)) {
			grid[wy][wx] = 'T';
			grid[wy - ay][wx - ax] = grid[wy + ay][wx + ax] = '8';
			break;
		}
	}
	/* the foes: the kinds come by now, the newest likelier */
	for (i = 0; i < NKIND; i++)
		if ((kind_ok[i] = foe_from[i] <= l))
			kinds++;
	nfoe = 4 + l + n * n / 100;
	for (k = 0; k < nfoe + (l == NLEVEL - 1 ? 2 : 0); k++) {
		int ty;

		if (k >= nfoe)
			ty = NKIND - 1;			/* (the last: theirs, twice) */
		else {
			int pick = grnd(100) < 45 && kinds > 2 ? kinds - 1 - grnd(2) : grnd(kinds);

			for (ty = 0; ty < NKIND; ty++)	/* (the pick-th come, by when) */
				if (kind_ok[ty]) {
					int before = 0;

					for (j = 0; j < NKIND; j++)
						if (kind_ok[j] && (foe_from[j] < foe_from[ty] ||
								   (foe_from[j] == foe_from[ty] && j < ty)))
							before++;
					if (before == pick)
						break;
				}
		}
		if (nr > 1 && g_place(rm[1 + grnd(nr - 1)], 0, 'a' + ty, sx, sy))
			shots += (foe[ty].hp + 39) / 40;
	}
	/* shot enough (some missed: a third more), and health */
	for (k = 0; k < (shots * 4 / 3 - 15) / 10 + 2; k++)
		g_place(rm[grnd(nr)], 0, 'M', sx, sy);
	for (k = 0; k < 2 + l / 3 + n * n / 200; k++)
		g_place(rm[grnd(nr)], 0, 'H', sx, sy);
	for (k = 0; k < 1 + l / 4; k++)
		g_place(rm[grnd(nr)], 0, 'S', sx, sy);
	g_place(rm[grnd(nr)], 0, 'W', sx, sy);	/* (the guns: ammo, if they're had) */
	g_place(rm[grnd(nr)], 0, 'C', sx, sy);
}

/* the level: its blocks, where you start, its foes and pickups */
static void start_level(int l, int keep)
{
	int x, y;

	level = l;
	if (l < NHAND) {
		for (y = 0; y < MAPN; y++) {
			memset(grid[y], '1', MAPN);
			grid[y][MAPN] = 0;
		}
		for (y = 0; y < 16; y++)
			memcpy(grid[y], levels[l].map[y], 16);
		mapn = 16;
	} else
		gen_level(l);
	map_ver++;
	nent = 0;
	npanel = 0;
	memset(opened, 0, sizeof(opened));
	memset(doorface, 0, sizeof(doorface));
	any_open = 0;
	frogs_left = 0;
	for (y = 0; y < MAPN; y++)
		for (x = 0; x < MAPN; x++) {
			char c = grid[y][x];
			struct ent *e = &ent[nent];
			int ty = c == 'F' ? 0 : c == 'G' ? 2 : c >= 'a' && c < 'a' + NKIND ? c - 'a' : -1;

			mapb[y][x] = c >= '1' && c <= '9' ? c - '0' : c == 'A' ? 10 : c == 'D' ? DOOR :
				     c == 'T' ? PANEL : 0;	/* (P, foes, pickups: open) */
			if (c == 'T' && npanel < 4)
				panel_at[npanel++] = &mapb[y][x];
			if (c == 'P') {
				px = x * 256 + 128, py = y * 256 + 128;
				ang = 768;
			}
			if ((ty >= 0 || (c && strchr("HMSWC", c))) && nent < NENT) {
				memset(e, 0, sizeof(*e));
				e->x = x * 256 + 128, e->y = y * 256 + 128;
				e->kind = ty >= 0 ? E_FOE : c == 'H' ? E_HEALTH : c == 'M' ? E_AMMO :
					  c == 'S' ? E_SHELLS : c == 'W' ? E_MGUN : E_CANNON;
				e->type = ty >= 0 ? ty : 0;
				e->on = 1;
				e->hp = ty >= 0 ? foe[ty].hp : 0;
				nent++;
				if (FOE(e))
					frogs_left++;
			}
		}
	for (y = 0; y < MAPN; y++)
		mapb[y][MAPN] = 1;		/* (the column past: a wall, as all round) */
	if (!keep)
		health = 100, ammo[1] = 40, ammo[2] = 0;
	if (!keep && l == 0)			/* (a new game: the knife and the pistol) */
		owned = 3, weapon = 1;
	if (!(owned >> weapon & 1))
		weapon = 1;
	dead = won = 0;
	note_t = 0;
	msg = l < NHAND ? levels[l].name : made_name[l - NHAND], msg_t = now_ms() + 2500;
}

/* a square's open? (for the frogs' moves and looks) */
static int open_at(long x, long y)
{
	return !wall_at(x, y);
}

/* can it see you? the line between, a quarter block at a time */
static int sees(const struct ent *e)
{
	long dx = px - e->x, dy = py - e->y, n = (labs(dx) > labs(dy) ? labs(dx) : labs(dy)) >> 6, i;

	for (i = 1; i < n; i++)
		if (!open_at(e->x + dx * i / n, e->y + dy * i / n))
			return 0;
	return 1;
}

static void hurt(long t, int n)
{
	health -= n;
	hurt_t = t;
	if (health <= 0) {
		health = 0;
		dead = 1;
		msg = "You died. N: try again", msg_t = 0;
		nug_play("T90 V7 E3/4 C3/4 A2/2");
	}
}

/* an officer chasing: closer, to a block and a half; now and then stopped,
 * aiming, and a shot (surer the nearer) */
static void guard(struct ent *e, long t, long dt, long d, long dx, long dy)
{
	const struct foe *k = &foe[(int)e->type];

	if (e->aim_t) {
		if (!e->shot && t - e->aim_t >= 400) {
			e->shot = 1;
			sfx(900, 150, 90);
			if (sees(e) && rand() % 100 < (d < 2048 ? k->acc - (int)(d >> 6) : 25))
				hurt(t, k->dmin + rand() % (k->dmax - k->dmin + 1));
		}
		if (t - e->aim_t >= 650)
			e->aim_t = 0, e->hit_t = t + k->delay + rand() % k->delay;
		return;
	}
	if (t - e->pain_t < 250)		/* (hit: a moment, flinching) */
		return;
	if (t >= e->hit_t && d < 10 * 256 && sees(e)) {
		e->aim_t = t, e->shot = 0;
		return;
	}
	if (d > 384) {				/* (its speed, round walls) */
		long step = k->speed * dt / 1000, mx = dx * step / (d ? d : 1), my = dy * step / (d ? d : 1);

		if (open_at(e->x + mx + (mx < 0 ? -64 : 64), e->y))
			e->x += mx;
		if (open_at(e->x, e->y + my + (my < 0 ? -64 : 64)))
			e->y += my;
	}
}

/* the foes: see you, come for you -- to bite, or to shoot (their kind's);
 * die (their frames) */
static void frogs(long t, long dt)
{
	int i;

	for (i = 0; i < nent; i++) {
		struct ent *e = &ent[i];
		long dx = px - e->x, dy = py - e->y, ax = labs(dx), ay = labs(dy);
		long d = ax > ay ? ax + ay / 2 : ay + ax / 2;	/* (near enough a distance) */

		if (!FOE(e))
			continue;
		if (e->state == F_DYING && t - e->t0 > 600)
			e->state = F_DEAD;
		if (e->state >= F_DYING || dead)
			continue;
		if (t - e->seen_t > 300) {		/* (a look now and then: not each frame) */
			e->seen_t = t;
			if (e->state == F_IDLE && d < 8 * 256 && sees(e))
				e->state = F_CHASE, e->t0 = t, e->hit_t = t + 500 + rand() % 800;
		}
		if (e->state != F_CHASE)
			continue;
		if (foe[(int)e->type].ranged) {
			guard(e, t, dt, d, dx, dy);
			continue;
		}
		if (t - e->pain_t < 250)		/* (hit: a moment, flinching) */
			continue;
		if (d > 200) {				/* (its speed, round walls) */
			long step = foe[(int)e->type].speed * dt / 1000, mx = dx * step / (d ? d : 1), my = dy * step / (d ? d : 1);

			if (open_at(e->x + mx + (mx < 0 ? -64 : 64), e->y))
				e->x += mx;
			if (open_at(e->x, e->y + my + (my < 0 ? -64 : 64)))
				e->y += my;
		} else if (t - e->hit_t > foe[(int)e->type].delay) {	/* (a bite) */
			const struct foe *k = &foe[(int)e->type];

			e->hit_t = t;
			sfx(320, 140, 140);
			hurt(t, k->dmin + rand() % (k->dmax - k->dmin + 1));
		}
	}
}

/* pickups by you (within 3/4 of a block: no need to stand on one) */
static void pickups(long t)
{
	int i, x = px >> 8, y = py >> 8;

	for (i = 0; i < nent; i++) {
		struct ent *e = &ent[i];

		if (FOE(e) || !e->on || labs(px - e->x) > 200 || labs(py - e->y) > 200)
			continue;
		if (e->kind == E_HEALTH && health >= 100)
			continue;
		e->on = 0;
		if (e->kind == E_HEALTH) {
			int n = e->shot ? 15 : 25;	/* (a foe's: less) */

			if (health + n >= 100)
				strcpy(note, "Health restored");
			else
				strcpy(num(strcpy(note, "+") + 1, n), " health");
			health = health + n > 100 ? 100 : health + n;
		} else if (e->kind == E_AMMO) {
			int n = e->shot ? 6 : 10;

			ammo[1] += n;
			strcpy(num(strcpy(note, "+") + 1, n), " bullets");
		} else if (e->kind == E_SHELLS) {
			int n = e->shot ? 3 : 8;

			ammo[2] += n;
			strcpy(num(strcpy(note, "+") + 1, n), " shells");
		} else {			/* (a gun: yours, in hand if it's new) */
			int w = e->kind == E_MGUN ? 2 : 3;

			ammo[weap[w].ammo] += w == 2 ? 50 : 6;
			strcpy(note, owned >> w & 1 ? "" : w == 2 ? "Machine gun! " : "Hand cannon! ");
			strcat(note, w == 2 ? "+50 bullets" : "+6 shells");
			if (!(owned >> w & 1))
				weapon = w;
			owned |= 1 << w;
		}
		note_t = now_ms() + 1500;
		pick_t = now_ms();
		nug_play("T240 V6 C5/16 G5/16");
	}
	(void)x, (void)y, (void)t;
}

/*
 * A door opened: swung back against one side of its opening, inside it --
 * its walls west and east, the west one's face toward it (the rays going
 * west see it); north and south, the north one's (the rays going north).
 * One side only: the other's stone.
 */
static void door_open(int x, int y)
{
	int ns = mapb[y][x - 1] && mapb[y][x + 1];	/* (its walls west and east: a way north-south) */

	mapb[y][x] = 0;
	opened[y][x] = 1;
	any_open = 1;
	map_ver++;
	if (ns)
		doorface[y][x - 1] = 1 + 0 + 0;		/* (an x side, its face east) */
	else
		doorface[y - 1][x] = 1 + 2 + 0;		/* (a y side, its face south) */
}

/* an open door shut again: if no one's in its square (you, a foe alive) */
static int door_close(int x, int y)
{
	int i, ns = mapb[y][x - 1] && mapb[y][x + 1];

	for (i = 0; i < nent; i++)
		if (FOE(&ent[i]) && ent[i].state < F_DYING && ent[i].x >> 8 == x && ent[i].y >> 8 == y)
			return 0;
	mapb[y][x] = DOOR;
	opened[y][x] = 0;
	doorface[ns ? y : y - 1][ns ? x - 1 : x] = 0;
	map_ver++;
	return 1;
}

/*
 * Option: what's in front of you, within reach -- a door opened, or shut
 * again; or the time machine's panel, once the foes are gone: on through
 * time.
 */
static void use(long t)
{
	long dx = sintab[ang + 256], dy = sintab[ang];
	int r;

	for (r = 64; r <= 320; r += 64) {	/* (a block and a bit: the first thing there) */
		int x = (px + (dx * r >> 14)) >> 8, y = (py + (dy * r >> 14)) >> 8;

		if (x < 0 || y < 0 || x >= MAPN || y >= MAPN)
			return;
		if (x == px >> 8 && y == py >> 8)
			continue;			/* (where you stand: not it) */
		if (mapb[y][x] == DOOR) {
			door_open(x, y);
			sfx(160, 90, 350);		/* (a creak) */
			return;
		}
		if (opened[y][x]) {			/* (an open door: shut, if nothing's in it) */
			if (door_close(x, y))
				sfx(120, 70, 300);
			return;
		}
		if (mapb[y][x] == 8 || mapb[y][x] == PANEL || mapb[y][x] == PANEL_LIT) {
			if (frogs_left) {
				msg = "Not yet: they're not all gone!", msg_t = t + 2000;
				sfx(150, 140, 40);
				return;
			}
			if (mapb[y][x] == 8) {	/* (its metal: the button's on its panel) */
				msg = "The extraction button: on the time machine's panel", msg_t = t + 2500;
				return;
			}
			{	/* (ker-chunk: a big button pressed home -- a short
				 * bright click as it gives, a moment, then the heavy
				 * thud of it bottoming out, falling away) */
				static const struct nug_note kc[] = {
					{ 1100, 380, 22, 180, NUG_FADE },	/* ker */
					{ 0, 0, 55, 0, 0 },
					{ 700, 160, 10, 255, 0 },		/* chunk: its hit */
					{ 190, 42, 190, 255, NUG_FADE },	/* and its weight */
				};

				nug_notes(kc, 4);
			}
			if (level + 1 < NLEVEL)
				start_level(level + 1, 1);
			else {
				won = 1;
				msg = "Time is fixed! You win. N: again", msg_t = 0;
			}
			return;
		}
		if (mapb[y][x])
			return;
	}
}

/* (out of its ammo: the best weapon had that has some -- the knife at worst) */
static void next_weapon(void)
{
	int w;

	for (w = NWEAP - 1; w > 0; w--)
		if ((owned >> w & 1) && ammo[(int)weap[w].ammo] > 0)
			break;
	weapon = w;
}

/* the weapon in hand: the nearest foe in the middle of the view (in reach),
 * if no wall's nearer */
static void drops(const struct ent *f);

static void fire(long t)
{
	const struct weap *W = &weap[weapon];
	int i, best = -1, mid = cols / 2, a = W->ammo;
	long bd = 0x7fffffff, dx = sintab[ang + 256], dy = sintab[ang];

	if (t - fire_t < W->rate)
		return;
	if (a && ammo[a] <= 0) {
		sfx(150, 140, 40), fire_t = t;		/* (click: empty) */
		next_weapon();
		return;
	}
	if (a)
		ammo[a]--;
	/* (held, an automatic keeps its beat -- a slow frame fires the shots
	 * it missed; else from now) */
	fire_t = W->autofire && t - fire_t < 2 * W->rate ? fire_t + W->rate : t;
	sfx(W->hz, W->hz2, W->ms);
	for (i = 0; i < nent; i++) {
		struct ent *e = &ent[i];
		long rx = e->x - px, ry = e->y - py;
		long depth = (rx * dx + ry * dy) >> 14, lat = (ry * dx - rx * dy) >> 14;

		if (!FOE(e) || e->state >= F_DYING || depth < -16)
			continue;
		/* (in the middle: within a third of a block of the line ahead --
		 * right up close, a little more: it fills the view) */
		if (labs(lat) > (depth < 256 ? 120 : 90) || depth >= bd || (W->reach && depth > W->reach))
			continue;
		if (col[mid].h > (long)rh * 256 / (depth < 32 ? 32 : depth))	/* (a wall nearer) */
			continue;
		bd = depth, best = i;
	}
	if (best >= 0) {
		struct ent *e = &ent[best];

		e->hp -= W->dmg;
		if (e->state == F_IDLE)
			e->hit_t = t + 600;	/* (startled: a moment before it shoots) */
		e->state = F_CHASE;
		e->pain_t = t, e->aim_t = 0;	/* (an officer's aim spoiled) */
		if (e->hp <= 0) {
			e->state = F_DYING, e->t0 = t;
			drops(e);
			frogs_left--;
			kill_t = t;
			sfx(260, 60, 400);
			if (!frogs_left)
				msg = "All gone! Find the extraction button (GO, lit) and press Space",
				msg_t = 0;	/* (till you're gone) */
		} else
			sfx(500, 300, 80);
	}
}

/* a pickup dropped by a foe, by it (off toward d's side, if open there) */
static void drop_at(const struct ent *f, int kind, long ox, long oy)
{
	struct ent *e;

	if (nent == NENT)
		return;
	e = &ent[nent++];
	memset(e, 0, sizeof(*e));
	e->kind = kind, e->on = 1, e->shot = 1;
	e->x = f->x, e->y = f->y;
	if (open_at(f->x + ox, f->y + oy))
		e->x += ox, e->y += oy;
}

/* a foe dead: its gun's ammo, if it shot; now and then, health */
static void drops(const struct ent *f)
{
	long dx = px - f->x, dy = py - f->y, d = labs(dx) + labs(dy);
	long ox = d ? dx * 56 / d : 0, oy = d ? dy * 56 / d : 0;	/* (toward you) */

	if (foe[(int)f->type].drop)
		drop_at(f, foe[(int)f->type].drop, ox, oy);
	if (rand() % 5 == 0)		/* (beside it: across from the ammo) */
		drop_at(f, E_HEALTH, -oy, ox);
}

/* ---- the foes and pickups drawn: scaled, far to near, behind walls ---- */


/* (a sprite's column u: its rows there, on the view (y, y1: none, y >= y1),
 * and its column's pointer, as if all 32 rows were stored) */
static const unsigned char *spr_rows(int f, int u, int top, int hs, int *y, int *y1)
{
	unsigned o = spr_offu[f][u];

	*y = top + mul_dv(hs, spr_y0u[f][u]) / 32;
	*y1 = top + (mul_dv(hs, spr_y1u[f][u]) + 31) / 32;
	if (*y < 0)
		*y = 0;
	if (*y1 > rh)
		*y1 = rh;
	return sprp[o >> 12] + 2 * (o & 4095) + 1 - spr_y0u[f][u];
}

/* (rows y to y1 at view column c, drawn: to clear next time) */
static void spr_dirty(int c, int y, int y1)
{
	int g = full ? back : 2;

	if (y < b_lo)				/* (the band: its rows too) */
		b_lo = y;
	if (y1 > b_hi)
		b_hi = y1;
	if (y < dlo[g][c])
		dlo[g][c] = y;
	if (y1 > dhi[g][c])
		dhi[g][c] = y1;
}

/* (part of a column, rows y to y1: how -- 0 the whole byte, 1 its left
 * half, 2 its right) */
static void spr_part(const unsigned char *t, int c, int how, int y, int y1, int top, long dv,
		     int shade)
{
	if (y >= y1)
		return;
	if (s2 != 64)
		spr_col_w(fb2 + row2[y] + c, y1 - y, t, ntw[shade], mul_dv(dv, y - top), dv,
			  (2 * y) & 3, s2);
	else
		(how == 0 ? spr_col64 : how == 1 ? spr_col64l : spr_col64r)
			(fb2 + row2[y] + c, y1 - y, t, ntw[shade], mul_dv(dv, y - top), dv, (2 * y) & 3);
}

/*
 * One, its middle column cc and width w (both times 256), its height hs
 * rows from the floor. Full screen, in half columns (4 pixels): a sprite's
 * detail twice the walls' across -- a byte's two halves at once where both
 * have rows (spr_col64p), or the byte whole if they're the same texel.
 */
static void draw_sprite(int f, long cc, long w, int hs, int shade)
{
	int c0 = (cc - w / 2) >> 8, c1 = (cc + w / 2) >> 8, c, bot = rh / 2 + hs / 2, top = bot - hs;
	long dv = (32L << 16) / (hs ? hs : 1), du = (32L << 16) / w, x0 = cc - w / 2;

	if (c0 < 0)
		c0 = 0;
	if (c1 > cols - 1)
		c1 = cols - 1;
	for (c = c0; c <= c1; c++) {
		long ul, ur;
		int ly, ly1, ry, ry1, a, b, okl, okr;
		const unsigned char *tl, *tr;

		if (col[c].h > hs)		/* (a wall nearer) */
			continue;
		if (s2 != 64) {			/* (a window: whole columns) */
			ul = (((long)c * 256 + 128 - x0) * du) >> 16;
			if (ul < 0 || ul > 31)
				continue;
			tl = spr_rows(f, ul, top, hs, &ly, &ly1);
			if (ly < ly1)
				spr_dirty(c, ly, ly1), spr_part(tl, c, 0, ly, ly1, top, dv, shade);
			continue;
		}
		ul = (((long)c * 256 + 64 - x0) * du) >> 16;
		ur = (((long)c * 256 + 192 - x0) * du) >> 16;
		okl = ul >= 0 && ul <= 31, okr = ur >= 0 && ur <= 31;
		if (okl)
			tl = spr_rows(f, ul, top, hs, &ly, &ly1);
		if (okr)
			tr = spr_rows(f, ur, top, hs, &ry, &ry1);
		if (okl && ly >= ly1)
			okl = 0;
		if (okr && ry >= ry1)
			okr = 0;
		if (okl && okr && ul == ur) {	/* (the same texel: the byte) */
			spr_dirty(c, ly, ly1);
			spr_part(tl, c, 0, ly, ly1, top, dv, shade);
			continue;
		}
		if (okl)
			spr_dirty(c, ly, ly1);
		if (okr)
			spr_dirty(c, ry, ry1);
		if (!okl || !okr) {		/* (one half only) */
			if (okl)
				spr_part(tl, c, 1, ly, ly1, top, dv, shade);
			if (okr)
				spr_part(tr, c, 2, ry, ry1, top, dv, shade);
			continue;
		}
		/* (the rows both have: at once; the rest, a half each) */
		a = ly > ry ? ly : ry, b = ly1 < ry1 ? ly1 : ry1;
		if (a >= b) {
			spr_part(tl, c, 1, ly, ly1, top, dv, shade);
			spr_part(tr, c, 2, ry, ry1, top, dv, shade);
			continue;
		}
		spr_col64p(fb2 + row2[a] + c, b - a, tl, tr, ntw_l[shade], ntw_r[shade],
			   mul_dv(dv, a - top), dv, (2 * a) & 3);
		spr_part(tl, c, 1, ly, a, top, dv, shade);
		spr_part(tl, c, 1, b, ly1, top, dv, shade);
		spr_part(tr, c, 2, ry, a, top, dv, shade);
		spr_part(tr, c, 2, b, ry1, top, dv, shade);
	}
}

static void sprites(long t)
{
	struct ent *ord[NENT];
	long dx = sintab[ang + 256], dy = sintab[ang];
	int i, j, n = 0;

	for (i = 0; i < nent; i++) {
		struct ent *e = &ent[i];
		long rx = e->x - px, ry = e->y - py;

		if (!FOE(e) && !e->on)
			continue;
		e->d = (rx * dx + ry * dy) >> 14;		/* (how far ahead) */
		if (e->d < 40)
			continue;
		for (j = n; j > 0 && ord[j - 1]->d < e->d; j--)	/* (far first) */
			ord[j] = ord[j - 1];
		ord[j] = e;
		n++;
	}
	for (i = 0; i < n; i++) {
		struct ent *e = ord[i];
		long rx = e->x - px, ry = e->y - py;
		long lat = (ry * dx - rx * dy) >> 14, q = (lat << 14) / e->d, cam, cc, w;
		int hs = (long)rh * 256 / e->d, f, shade = e->d >> 9;	/* (as the walls': each 2 blocks) */

		if (q > 80000 || q < -80000)
			continue;
		cam = q * 24814 >> 14;		/* (across the view: 1 / 0.66, the view's width) */
		cc = (long)cols * 128 + (cam * cols * 128 >> 14);
		w = (long)cols * 256 * 194 / e->d;	/* (a block wide) */
		if (FOE(e)) {			/* (its kind's frames: KF each) */
			int b = e->type * KF, d = (t - e->t0) / 120;

			f = e->state == F_DEAD ? b + 11 :
			    e->state == F_DYING ? b + 7 + (d > 4 ? 4 : d) :
			    t - e->pain_t < 250 ? b + 6 :
			    e->aim_t ? b + (t - e->aim_t >= 400 && t - e->aim_t < 520 ? 5 : 4) :
			    !foe[(int)e->type].ranged && t - e->hit_t < 250 ? b + 5 :	/* (a bite) */
			    e->state == F_CHASE ? b + (t / 160 + (i & 3)) % 4 : b;
		} else
			f = e->kind == E_HEALTH ? SPR_HEALTH : e->kind == E_AMMO ? SPR_AMMO :
			    e->kind == E_SHELLS ? SPR_SHELLS : e->kind == E_MGUN ? SPR_MGUN : SPR_CANNON;
		draw_sprite(f, cc, w, hs, shade > 6 ? 6 : shade);
	}
}

/* (the gun's picture now: the weapon's, firing or not -- 2 a weapon; and
 * the pistol's kick, up as it fires, 16 a step of it) */
static int gun_state(long t)
{
	int f = weapon == 2 && t - auto_t < 150 ? (t / 70) & 1 :	/* (firing: a flicker) */
		t - fire_t < (weapon ? 120 : 220);
	int k = weapon == 1 ? (t - fire_t < 80 ? 2 : t - fire_t < 180 ? 1 : 0) : 0;

	return weapon * 2 + f + 16 * k;
}

/* the weapon in hand, at the foot of the view (its flash a moment as it fires) */
static void draw_gun(long t)
{
	/* (its own picture, 128 square, into fb2: longs) */
	int on = gun_state(t), f = on & 1, g = full ? back : 2, same = gun_on[g] == on;
	const unsigned long *b0 = (const unsigned long *)gun_bmu[weapon][f][0];
	const unsigned long *m0 = (const unsigned long *)gun_bmu[weapon][f][1];
	int kick = KICK * (on >> 4), top = gun_top[weapon][f];
	int y2 = 2 * rh - 128 - kick, r = y2 < 0 ? -y2 : 0;
	unsigned long *p;

	/* (a new picture: draw_w cleared its rows first) */
	gun_on[g] = on;
	/* (fb2's rows: a multiple of 8 bytes; the gun's middle, of 4. Its
	 * picture stored from gun_top: the rows above it empty. Kicked up, its
	 * last row again below it, to the view's foot) */
	if (r < top)
		r = top;
	p = (unsigned long *)(fb2 + (y2 + r) * s2 + (w2 - 16) / 2);
	for (; r < 128 + kick; r++, p += s2 / 4) {
		const unsigned long *b2 = b0 + 4 * ((r < 128 ? r : 127) - top);
		const unsigned long *m2 = m0 + 4 * ((r < 128 ? r : 127) - top);

		if ((m2[0] | m2[1] | m2[2] | m2[3]) &&
		    !(same && ((y2 + r) >> 1 < cl_a || (y2 + r) >> 1 >= cl_b))) {
			p[0] = (p[0] & ~m2[0]) | b2[0];
			p[1] = (p[1] & ~m2[1]) | b2[1];
			p[2] = (p[2] & ~m2[2]) | b2[2];
			p[3] = (p[3] & ~m2[3]) | b2[3];
		}
	}
}

/* ---- the status line: the level, health, shot, frogs; and a message ---- */

/* (a number, written at s; the end) */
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

static char shown[64];
static int shown_h = -1;

static void status(const char *s, int fps)
{
	char line[64], *p;
	int y = (TOP - 1 - nug_font_h(NUG_SYSTEM)) / 2, bx = 6, bw = 50;

	p = line;
	if (s)
		strcpy(p, s);
	else {
		*p++ = 'L', *p++ = '0' + level + 1, *p++ = ' ', *p++ = ' ';
		p = num(strcpy(p, "Shot ") + 5, weap[weapon].ammo ? ammo[(int)weap[weapon].ammo] : 0);
		p = num(strcpy(p, "  Foes ") + 7, frogs_left);
		strcpy(num(strcpy(p, "  ") + 2, fps), " fps");
	}
	if (!strcmp(line, shown) && health == shown_h)
		return;
	nug_fill(win, 0, 0, ww, TOP - 1, NUG_WHITE);
	if (!s) {			/* (health: a bar) */
		nug_frame(win, bx, 3, bx + bw, TOP - 4);
		nug_fill(win, bx + 1, 4, bx + 1 + (bw - 2) * health / 100, TOP - 5, NUG_BLACK);
		bx += bw + 6;
	} else
		bx = 6;
	nug_text(win, bx, y, NUG_SYSTEM, NUG_TEXT_BLACK, line, strlen(line));
	nug_fill(win, 0, TOP - 1, ww, TOP, NUG_BLACK);
	strcpy(shown, line);
	shown_h = health;
}

/* ---- full screen's HUD, under the view: the map, health, the face, shot,
 * the level, the foes; a message's line above it. Each page's as drawn
 * (hs): a part drawn again only when it's changed -- the map each frame ---- */

static unsigned char hud_mapc[2];
static struct {
	int health, ammo, level, foes, face, weapon;
	char msg[100];
	const char *m;			/* (the message line's: its text's, its speed) */
	int fps;
	unsigned long map;		/* (the map's: what's on it, summed) */
} hs[2];

/* (page p's pixels x0 to x1, rows y0 to y1: 0 white, 1 black, 2 gray) */
static void pfill(unsigned char *p, int x0, int y0, int x1, int y1, int pat)
{
	int y, b0 = x0 >> 3, b1 = (x1 - 1) >> 3;
	unsigned char m0 = 0xff >> (x0 & 7), m1 = 0xff << (7 - ((x1 - 1) & 7));

	if (b0 == b1)
		m0 &= m1;
	for (y = y0; y < y1; y++) {
		unsigned char v = pat == 0 ? 0 : pat == 1 ? 0xff : y & 1 ? 0x55 : 0xaa, *q = p + y * 64;

		q[b0] = (q[b0] & ~m0) | (v & m0);
		if (b1 > b0) {
			unsigned char *d = q + b0 + 1, *e = q + b1;
			unsigned long vl = v * 0x01010101UL;

			/* (the bytes between: longs, not a memset call a row --
			 * the HUD's boxes, each number drawn again) */
			if ((long)d & 1 && d < e)
				*d++ = v;
			for (; d + 4 <= e; d += 4)
				*(unsigned long *)d = vl;
			for (; d < e; d++)
				*d = v;
			q[b1] = (q[b1] & ~m1) | (v & m1);
		}
	}
}

/* the HUD's boxes, across: x0, x1 (their frames'); the number's label */
#define HB_Y0	270
#define HB_Y1	336
enum { HB_MAP, HB_HEALTH, HB_FACE, HB_WEAP, HB_LEVEL, HB_FOES };
static const struct { short x0, x1; const char *label; } hb[6] = {
	{ 15, 81, NULL }, { 92, 172, "HEALTH" }, { 183, 249, NULL },
	{ 260, 394, NULL }, { 404, 450, "LEVEL" }, { 458, 504, "FOES" } };
#define HMAP_B	2			/* (the map's, the face's, the weapon's picture's
					 * first byte across: theirs copied whole) */
#define HFACE_B	23
#define HICON_B	33

/* (its gray, its boxes, their labels; nothing in them yet -- hs says) */
static void hud_frame(unsigned char *p)
{
	int i, k = p == page[1];

	pfill(p, 0, HUD_Y, 512, HUD_Y + 1, 1);
	pfill(p, 0, HUD_Y + 1, 512, 342, 2);
	for (i = 0; i < 6; i++) {
		pfill(p, hb[i].x0, HB_Y0, hb[i].x1, HB_Y1, 1);
		pfill(p, hb[i].x0 + 1, HB_Y0 + 1, hb[i].x1 - 1, HB_Y1 - 1, 0);
		if (hb[i].label)
			ptext(p, (hb[i].x0 + hb[i].x1 - 6 * (int)strlen(hb[i].label)) / 2, HB_Y0 + 4,
			      hb[i].label);
	}
	hs[k].health = hs[k].ammo = hs[k].level = hs[k].foes = hs[k].face = hs[k].weapon = -1;
	hud_mapc[k] = 0;			/* (its map at once) */
	hs[k].map = 0;
	hs[k].m = "";				/* (its line made again) */
	hs[k].msg[0] = 1;			/* (none drawn: not "") */
}

/* (a box's number, big, if it's changed) */
static void hud_num(unsigned char *p, int b, int v, int *was, const char *after)
{
	char d[12];
	int w;

	if (v == *was)
		return;
	*was = v;
	strcpy(num(d, v), after);
	w = 18 * strlen(d);
	pfill(p, hb[b].x0 + 1, HB_Y0 + 20, hb[b].x1 - 1, HB_Y1 - 1, 0);
	ptext_big(p, (hb[b].x0 + hb[b].x1 - w) / 2, HB_Y0 + 22, d, 3);
}

/* the weapon in hand: its name, its picture, its ammo (the knife's: none) */
static void hud_weapon(unsigned char *p, int k)
{
	int w = weapon, a = weap[w].ammo ? ammo[(int)weap[w].ammo] : -1, y, x0 = hb[HB_WEAP].x0;
	char d[8];

	if (w != hs[k].weapon) {
		const char *nm = weap[w].name;

		hs[k].weapon = w, hs[k].ammo = -2;
		pfill(p, x0 + 1, HB_Y0 + 1, hb[HB_WEAP].x1 - 1, HB_Y0 + 18, 0);
		ptext(p, (x0 + hb[HB_WEAP].x1 - 6 * (int)strlen(nm)) / 2, HB_Y0 + 4, nm);
		for (y = 0; y < 32; y++)
			memcpy(p + (HB_Y0 + 24 + y) * 64 + HICON_B, weap_icon[w] + y * 5, 5);
	}
	if (a == hs[k].ammo)
		return;
	hs[k].ammo = a;
	pfill(p, 306, HB_Y0 + 20, hb[HB_WEAP].x1 - 1, HB_Y1 - 1, 0);
	if (a >= 0) {
		strcpy(num(d, a), "");
		ptext_big(p, 350 - 9 * (int)strlen(d), HB_Y0 + 22, d, 3);
	} else
		ptext_big(p, 350 - 9, HB_Y0 + 22, "-", 3);
}

/* the face: hit, a foe down, something picked up -- a moment; else his
 * hurt, looking about */
static int face_now(long t)
{
	static long look_t;
	static int look = 1;
	int tier;

	if (dead)
		return FACE_DEAD;
	if (t - hurt_t < 500)
		return FACE_OUCH;
	if (t - kill_t < 700)
		return FACE_GLARE;
	if (t - pick_t < 900)
		return FACE_GRIN;
	if (health < 10)
		return FACE_WORST;
	tier = health >= 86 ? 0 : health >= 72 ? 1 : health >= 58 ? 2 : health >= 44 ? 3 :
	       health >= 30 ? 4 : health >= 18 ? 5 : 6;
	if (t >= look_t) {		/* (ahead mostly; now and then a look aside) */
		int r = rand() % 5;

		look = r == 0 ? 0 : r == 1 ? 2 : 1;
		look_t = t + 600 + rand() % 1400;
	}
	return tier * 3 + look;
}

/* the map: its walls (gray; doors lighter; the time machine black), as
 * last made -- a block 4, 3 or 2 dots across (16, 21, 32 across), centered */
static unsigned char mapbits[64][8] __attribute__((aligned(4)));
static int mapbits_ver = -1, msc = 4, mof;

static void make_mapbits(void)
{
	int bx, by, r, c;

	memset(mapbits, 0, sizeof(mapbits));
	msc = 64 / mapn;
	mof = (64 - mapn * msc) / 2;
	for (by = 0; by < mapn; by++)
		for (bx = 0; bx < mapn; bx++) {
			int k = mapb[by][bx];

			if (!k)
				continue;
			for (r = 0; r < msc; r++)
				for (c = 0; c < msc; c++) {
					int x = mof + bx * msc + c, y = mof + by * msc + r;
					int on = k == 8 || k >= PANEL ? 1 : k == DOOR ? !(x & 1) && !(y & 1) :
						 (x + y) & 1;

					if (on)
						mapbits[y][x >> 3] |= 0x80 >> (x & 7);
				}
		}
	mapbits_ver = map_ver;
}

static void mdot(unsigned char *p, int x, int y, int on)
{
	unsigned char *q;

	if (x < 0 || y < 0 || x > 63 || y > 63)
		return;
	q = p + (HB_Y0 + 1 + y) * 64 + HMAP_B + (x >> 3);
	if (on)
		*q |= 0x80 >> (x & 7);
	else
		*q &= ~(0x80 >> (x & 7));
}

/* the map, each frame: you (a ring, a dot ahead of it), the foes (dots),
 * the pickups not taken (gray dots: two corners of one) */
/* (a place's on the map: its 1/256 of a block times the scale -- one
 * muls, not a call each: the map's every dot) */
#define MSC(v)	((int)(short)(v) * (short)msc >> 8)

static void hud_map(unsigned char *p, int k)
{
	int i, y, x0, y0, dx, dy;
	unsigned long sig;
	unsigned long *q;

	if (mapbits_ver != map_ver)
		make_mapbits();
	x0 = mof + MSC(px), y0 = mof + MSC(py);
	dx = (sintab[ang + 256] * 3 + 8192) >> 14, dy = (sintab[ang] * 3 + 8192) >> 14;
	/* (what's on it -- where you are, which way, each dot, the blink --
	 * summed: the same as this page has, nothing to draw) */
	sig = map_ver * 977 + (x0 << 16) + (y0 << 10) + ((dx + 4) << 5) + (dy + 4) +
	      (!frogs_left && npanel && *panel_at[0] == PANEL_LIT ? 0x40000000 : 0);
	for (i = 0; i < nent; i++) {
		const struct ent *e = &ent[i];

		sig = sig * 31 + (FOE(e) ? (e->state >= F_DYING ? 1 : 2) : e->on ? 3 : 4);
		if (FOE(e) ? e->state < F_DYING : e->on)
			sig = sig * 31 + (MSC(e->x) << 8) + MSC(e->y);
	}
	sig |= 1;				/* (0: none drawn) */
	if (sig == hs[k].map)
		return;
	hs[k].map = sig;
	q = (unsigned long *)(p + (HB_Y0 + 1) * 64 + HMAP_B);
	for (y = 0; y < 64; y++, q += 16) {
		q[0] = ((const unsigned long *)mapbits[y])[0];
		q[1] = ((const unsigned long *)mapbits[y])[1];
	}
	for (i = 0; i < nent; i++) {
		const struct ent *e = &ent[i];
		int x = mof + MSC(e->x), yy = mof + MSC(e->y);

		if (!FOE(e)) {
			if (e->on)
				mdot(p, x, yy, 1), mdot(p, x - 1, yy, 0), mdot(p, x, yy - 1, 0),
				mdot(p, x - 1, yy - 1, 1);
			continue;
		}
		if (e->state >= F_DYING)
			continue;
		mdot(p, x, yy, 1), mdot(p, x - 1, yy, 1), mdot(p, x, yy - 1, 1), mdot(p, x - 1, yy - 1, 1);
	}
	for (i = 0; i < npanel && !frogs_left; i++) {	/* (the button: a blink, as it is) */
		int at = panel_at[i] - &mapb[0][0], bx = mof + at % (MAPN + 1) * msc,
		    by = mof + at / (MAPN + 1) * msc, xx, on = *panel_at[i] == PANEL_LIT;

		for (y = by - 1; y <= by + msc; y++)
			for (xx = bx - 1; xx <= bx + msc; xx++)
				mdot(p, xx, y, on);
	}
	for (y = -1; y <= 1; y++)
		for (i = -1; i <= 1; i++)
			mdot(p, x0 + i, y0 + y, y || i);
	mdot(p, x0 + dx, y0 + dy, 1);
}

/* the HUD on the page being drawn: what's changed on it */
static void full_hud(long t, const char *m, int fps)
{
	unsigned char *p = page[back];
	int k = back, f = face_now(t), y;
	char line[100], fp[12];

	if (m == hs[k].m && fps == hs[k].fps &&
	    (!m || (!strncmp(m, hs[k].msg, strlen(m)) && hs[k].msg[strlen(m)] == '|')))
		line[0] = 0;			/* (as it was: not made again, each frame) */
	else {
		hs[k].m = m, hs[k].fps = fps;
		strcpy(num(fp, fps), " fps");
		strcpy(line, m ? m : "");
		strcat(line, "|");
		strcat(line, fp);
	}
	if (line[0] && strcmp(line, hs[k].msg)) {	/* (the message, centered; the speed, right) */
		strcpy(hs[k].msg, line);
		pfill(p, 0, MSG_Y - 1, 512, MSG_Y + 14, 0);
		if (m)
			ptext(p, (512 - 6 * (int)strlen(m)) / 2, MSG_Y, m);
		ptext(p, 504 - 6 * (int)strlen(fp), MSG_Y, fp);
	}
	hud_num(p, HB_HEALTH, health, &hs[k].health, "%");
	hud_weapon(p, k);
	hud_num(p, HB_LEVEL, level + 1, &hs[k].level, "");
	hud_num(p, HB_FOES, frogs_left, &hs[k].foes, "");
	if (f != hs[k].face) {
		hs[k].face = f;
		for (y = 0; y < 64; y++)
			memcpy(p + (HB_Y0 + 1 + y) * 64 + HFACE_B, facep + f * 64 * 8 + y * 8, 8);
	}
	if (!(hud_mapc[k]++ & 1) || !frogs_left)	/* (each page's: every other time it's
						 * drawn -- a frame's 1%; the button
						 * blinking on it, each time) */
		hud_map(p, k);
}

/* (the window: the view in it, if full screen can't be had; -1, none) */
static int open_win(void)
{
	if (win >= 0)
		nug_close(win);
	shown[0] = 0;
	win = nug_window(ww, TOP + wh, NUG_REDRAWS | NUG_DIRECT | NUG_NOPOINTER, "Time Guy 3D");
	if (win >= 0)
		set_size(size);
	return win;
}

/*
 * Full screen: the screen lent us by the desktop (nug_fullscreen), the view
 * on it, page flipping (0: not had -- the window, then)
 */
static int set_full(void)
{
	struct fb_fix_screeninfo fix;
	unsigned long alt = 0;

	if (fbfd < 0)
		fbfd = open("/dev/fb0", O_RDWR);
	if (fbfd < 0 || ioctl(fbfd, FBIOGET_FSCREENINFO, &fix) || ioctl(fbfd, MACPLUSFB_ALT, &alt) || !alt)
		return 0;		/* (no second screen: an older kernel) */
	if (!nug_fullscreen(1))
		return 0;
	page[0] = (unsigned char *)fix.smem_start;
	page[1] = (unsigned char *)alt;
	full = 1;
	back = 1;			/* (the alternate first: the main one's the desktop's, shown) */
	{
		unsigned long a = 0;

		if (ioctl(fbfd, MACPLUSFB_VBLADDR, &a) == 0 && a)
			vblp = (volatile unsigned long *)a;
	}
	ioctl(fbfd, MACPLUSFB_VBLS, &flip_vbl);
	flip_vbl--;			/* (the alternate's not shown: drawn at once) */
	set_size(size);
	return 1;
}

/* (a foe alive, too near x, y -- and nearer than from where you are: not
 * into one, so it's always ahead to be shot; away from one, always) */
static int foe_in_way(long x, long y)
{
	int i;

	for (i = 0; i < nent; i++) {
		const struct ent *e = &ent[i];
		long nx = labs(e->x - x), ny = labs(e->y - y);

		if (FOE(e) && e->state < F_DYING && nx < 150 && ny < 150 &&
		    nx + ny < labs(e->x - px) + labs(e->y - py))
			return 1;
	}
	return 0;
}

/* (a move: not into a block, a little room kept; nor into a foe) */
static void walk(long ddx, long ddy)
{
	long m = 48;

	if (!wall_at(px + ddx + (ddx < 0 ? -m : m), py) && !foe_in_way(px + ddx, py))
		px += ddx;
	if (!wall_at(px, py + ddy + (ddy < 0 ? -m : m)) && !foe_in_way(px, py + ddy))
		py += ddy;
}

/* ---- the menu: Start Game (or Resume), Options, Quit ---- */

enum { M_NONE, M_UP, M_DOWN, M_LEFT, M_RIGHT, M_OK, M_BACK, M_QUIT, M_EXPOSE };

/* (the keyboard ours while we're in front -- or full screen: all of it) */
static void grab_check(void)
{
	if (kfd >= 0 && (full || nug_direct(win)) != grabbed) {
		grabbed = full || nug_direct(win);
		ioctl(kfd, EVIOCGRAB, grabbed);
		memset(held, 0, sizeof(held));
	}
}

/* the next key for the menu: the keyboard's own (grabbed), or the
 * desktop's typed ones (a window behind) */
static int menu_key(void)
{
	for (;;) {
		struct nug_event e;
		struct input_event ev[8];
		fd_set rd;
		int n, i, top = nug_fd();

		grab_check();
		while ((n = nug_event(&e, 0)) > 0) {	/* (the desktop's first) */
			if (e.type == NUG_CLOSED)
				return M_QUIT;
			if (e.type == NUG_EXPOSE) {
				border();
				return M_EXPOSE;
			}
			if (e.type != NUG_KEY || !e.n)
				continue;
			if (e.key[0] == 033 && e.n >= 3 && e.key[1] == '[')
				return e.key[2] == 'A' ? M_UP : e.key[2] == 'B' ? M_DOWN :
				       e.key[2] == 'C' ? M_RIGHT : e.key[2] == 'D' ? M_LEFT : M_NONE;
			if (e.key[0] == '\r' || e.key[0] == ' ')
				return M_OK;
			if (e.key[0] == 033)
				return M_BACK;
		}
		if (n < 0)
			return M_QUIT;
		while (kfd >= 0 && (n = read(kfd, ev, sizeof(ev))) > 0)
			for (i = 0; i < n / (int)sizeof(ev[0]); i++) {
				int k = ev[i].code;

				if (ev[i].type != EV_KEY || ev[i].value != 1)
					continue;
				if (k == KEY_UP || k == KEY_W)
					return M_UP;
				if (k == KEY_DOWN || k == KEY_S)
					return M_DOWN;
				if (k == KEY_LEFT || k == KEY_A)
					return M_LEFT;
				if (k == KEY_RIGHT || k == KEY_D)
					return M_RIGHT;
				if (k == KEY_ENTER || k == KEY_KPENTER || k == KEY_SPACE)
					return M_OK;
				if (k == KEY_ESC)
					return M_BACK;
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

/* (big text: the fixed font's pixels k by k, at x, y on page p) */
static void ptext_big(unsigned char *p, int x, int y, const char *s, int k)
{
	int r, c, i, j;

	/* (each glyph row made k times as wide by a table, then set in its k
	 * rows a long at a time -- not a pixel at a time, k * k of them: the
	 * HUD's ammo, drawn again each shot, was some 10 ms) */
	static unsigned long wide[5][64];
	int sh;

	if (k < 1 || k > 4)
		return;
	if (!wide[k][1])
		for (c = 0; c < 64; c++)
			for (i = 0, wide[k][c] = 0; i < 6; i++)
				wide[k][c] = wide[k][c] << k | (c & 32 >> i ? (1UL << k) - 1 : 0);
	for (; *s; s++, x += 6 * k) {
		const unsigned char *g = font6x13 + 13 * (*s < 32 || *s > 126 ? 0 : *s - 32);
		unsigned char *q0 = p + y * 64 + (x >> 3);
		int nb = 64 - (x >> 3) < 4 ? 64 - (x >> 3) : 4;

		sh = 32 - 6 * k - (x & 7);
		for (r = 0; r < 13; r++, q0 += k * 64) {
			unsigned long w;
			unsigned char *q = q0;

			if (!(g[r] & 0xfc))
				continue;
			w = wide[k][g[r] >> 2] << sh;
			for (i = 0; i < k; i++, q += 64)
				if (nb < 4)
					for (j = 0; j < nb; j++)
						q[j] |= w >> (24 - 8 * j);
				else if (!((long)q & 1))
					*(unsigned long *)q |= w;
				else {
					q[0] |= w >> 24;
					*(unsigned short *)(q + 1) |= w >> 8;
					q[3] |= w;
				}
		}
	}
}

/* (a row of page p's bytes x0 to x1 (bytes) inverted, rows y0 to y1) */
static void pinvert(unsigned char *p, int x0, int x1, int y0, int y1)
{
	int x, y;

	for (y = y0; y < y1; y++)
		for (x = x0; x < x1; x++)
			p[y * 64 + x] ^= 0xff;
}

/* the menu as it is: its title, its lines, the chosen one inverted */
static void menu_draw(const char *const *line, int n, int sel, const char *head)
{
	int i;

	if (full) {
		unsigned char *p = page[back];

		vbl_after(flip_vbl);	/* (the page not shown: once it's not) */
		memset(p, 0, 64 * 342);
		ptext_big(p, (512 - 11 * 6 * 4) / 2, 40, "TIME GUY 3D", 4);
		ptext(p, (512 - (int)strlen(head) * 6) / 2, 116, head);
		for (i = 0; i < n; i++) {
			int y = 160 + i * 26;

			ptext(p, (512 - (int)strlen(line[i]) * 6) / 2, y, line[i]);
			if (i == sel)
				pinvert(p, 18, 46, y - 5, y + 17);
		}
		ptext(p, (512 - 46 * 6) / 2, 318, "Up and Down: choose. Return: pick. Esc: back.");
		pinit[back] = 1;		/* (the game's border, its status line: again) */
		flip_vbl = ioctl(fbfd, MACPLUSFB_PAGE, back);
		back ^= 1;
		pinit[back] = 1;
		return;
	}
	nug_fill(win, 0, 0, ww, TOP + wh, NUG_WHITE);	/* (a window: through the desktop) */
	nug_text(win, (ww - nug_text_w(NUG_SYSTEM, "Time Guy 3D", 11)) / 2, 40, NUG_SYSTEM,
		 NUG_TEXT_BLACK, "Time Guy 3D", 11);
	nug_text(win, (ww - nug_text_w(NUG_SYSTEM, head, strlen(head))) / 2, 70, NUG_SYSTEM,
		 NUG_TEXT_BLACK, head, strlen(head));
	for (i = 0; i < n; i++) {
		int y = 120 + i * 24;

		nug_text(win, (ww - nug_text_w(NUG_SYSTEM, line[i], strlen(line[i]))) / 2, y, NUG_SYSTEM,
			 NUG_TEXT_BLACK, line[i], strlen(line[i]));
		if (i == sel)
			nug_fill(win, ww / 2 - 110, y - 4, ww / 2 + 110, y + 16, NUG_INVERT);
	}
	nug_show();
	shown[0] = 0;			/* (the status line: again) */
	b_full = 1;
}

/*
 * A saved game: on the startup disk (NugPrefs, as the apps' settings),
 * through the desktop's disk helper. What a level's play changes -- the
 * level itself made again from its number (start_level), then these over
 * it. Times kept as they were from when it was saved.
 */
#define SAVE_TMP	"/tmp/.timeguy"
#define SAVE_AT		"@0:NugPrefs:Time Guy Save"
#define SAVE_MAGIC	0x54475333		/* TGS3 */
static struct save {
	long magic, now, px, py;
	int level, ang, health, ammo[3], owned, weapon, nent, frogs_left, any_open;
	char mapb[MAPN][MAPN + 1];
	unsigned char opened[MAPN][MAPN + 1], doorface[MAPN][MAPN + 1];
	struct ent ent[NENT];
} *sv;					/* (allocated while it's used: in the program's
					 * data, 6 KB of the 32 KB it may have) */
static int have_save = -1;		/* (-1: not looked yet) */

static int save_game(void)
{
	int fd, ok;

	if (!(sv = malloc(sizeof(*sv))))
		return 0;
	sv->magic = SAVE_MAGIC, sv->now = now_ms();
	sv->px = px, sv->py = py, sv->level = level, sv->ang = ang, sv->health = health;
	memcpy(sv->ammo, ammo, sizeof(ammo));
	sv->owned = owned, sv->weapon = weapon, sv->nent = nent, sv->frogs_left = frogs_left;
	sv->any_open = any_open;
	memcpy(sv->mapb, mapb, sizeof(mapb));
	memcpy(sv->opened, opened, sizeof(opened));
	memcpy(sv->doorface, doorface, sizeof(doorface));
	memcpy(sv->ent, ent, NENT * sizeof(*ent));
	fd = open(SAVE_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	ok = fd >= 0 && write(fd, sv, sizeof(*sv)) == sizeof(*sv);
	if (fd >= 0)
		close(fd);
	free(sv);
	sv = NULL;
	if (ok) {			/* (the folder, made if it isn't there; the old one out) */
		nug_disk("k\t@0:NugPrefs", NULL, NULL);
		nug_disk("x\t" SAVE_AT, NULL, NULL);
		ok = nug_disk("c\t" SAVE_TMP "\t" SAVE_AT, NULL, NULL) == 0;
		nug_disk("f\t@0", NULL, NULL);		/* (written out) */
	}
	unlink(SAVE_TMP);
	if (ok)
		have_save = 1;
	return ok;
}

/* the saved game read in (into sv, kept if keep): 1, or 0 none */
static int read_save(int keep)
{
	int fd, n = 0, ok;

	unlink(SAVE_TMP);
	if (nug_disk("c\t" SAVE_AT "\t" SAVE_TMP, NULL, NULL) < 0)
		return 0;
	if (!(sv = malloc(sizeof(*sv)))) {
		unlink(SAVE_TMP);
		return 0;
	}
	if ((fd = open(SAVE_TMP, O_RDONLY)) >= 0) {
		n = read(fd, sv, sizeof(*sv));
		close(fd);
	}
	unlink(SAVE_TMP);
	ok = n == sizeof(*sv) && sv->magic == SAVE_MAGIC;
	if (!ok || !keep) {
		free(sv);
		sv = NULL;
	}
	return ok;
}

static int load_game(void)
{
	long d;
	int i;

	if (!read_save(1))
		return 0;
	start_level(sv->level, 1);	/* (its blocks, its name; the rest from sv) */
	d = now_ms() - sv->now;
	px = sv->px, py = sv->py, ang = sv->ang, health = sv->health;
	memcpy(ammo, sv->ammo, sizeof(ammo));
	owned = sv->owned, weapon = sv->weapon, nent = sv->nent, frogs_left = sv->frogs_left;
	any_open = sv->any_open;
	memcpy(mapb, sv->mapb, sizeof(mapb));
	memcpy(opened, sv->opened, sizeof(opened));
	memcpy(doorface, sv->doorface, sizeof(doorface));
	memcpy(ent, sv->ent, NENT * sizeof(*ent));
	for (i = 0; i < nent; i++) {	/* (their times: from now) */
		struct ent *e = &ent[i];

		e->t0 += d, e->hit_t += d, e->seen_t += d, e->pain_t += d;
		if (e->aim_t)
			e->aim_t += d;
	}
	free(sv);
	sv = NULL;
	map_ver++;
	return 1;
}

/*
 * The menu (playing: Resume, not Start Game): 1 play, 2 a saved game
 * loaded (play it), 0 quit. Playing, Save Game too; Load Game, if there's
 * one saved. Options:
 * the view's size (Left and Right: faster smaller, slower bigger).
 */
static int menu(int playing)
{
	static char vline[40], mline[24];
	const char *top[5], *opt[4] = { vline, NULL, mline, "Back" };
	int n, nt, it[5];		/* (it: each item's: 0 play, 1 save, 2 load, 3 options, 4 quit) */
	int sel = 0, in_opt = 0, k, big = full ? FULL_MAX : NSIZE - 2;
	const char *head = "Slaughter your foes, then find the extraction button";

	if (have_save < 0)
		have_save = read_save(0);
	for (;;) {
		char *q = vline;

		nt = 0;
		top[nt] = playing ? "Resume" : "Start Game", it[nt++] = 0;
		if (playing && !dead && !won)
			top[nt] = "Save Game", it[nt++] = 1;
		if (have_save)
			top[nt] = "Load Game", it[nt++] = 2;
		top[nt] = "Options", it[nt++] = 3;
		top[nt] = "Quit", it[nt++] = 4;

		q = num(strcpy(q, "View: ") + 6, 2 * sizes[size][0]);
		q = num(strcpy(q, " x ") + 3, 2 * sizes[size][1]);
		strcpy(q, size < 2 ? "  (faster)" : size > 2 ? "  (slower)" : "");
		opt[1] = fast ? "While Turning: Fast (blockier)" : "While Turning: Full Detail";
		q = num(strcpy(mline, "Mouse Speed: ") + 13, mspeed);
		strcpy(q, mspeed == 3 ? "  (usual)" : "");
		n = in_opt ? 4 : nt;
		if (in_opt)
			menu_draw(opt, 4, sel, "Options: Left and Right change it");
		else
			menu_draw(top, nt, sel, head);
		do
			k = menu_key();
		while (k == M_NONE);
		if (k == M_QUIT)
			return 0;
		if (k == M_UP)
			sel = (sel + n - 1) % n;
		else if (k == M_DOWN)
			sel = (sel + 1) % n;
		else if (in_opt && (k == M_LEFT || k == M_RIGHT) && sel == 0) {
			int n = size + (k == M_RIGHT ? 1 : -1);

			if (n >= 0 && n <= big)
				set_size(n);
		} else if (in_opt && (k == M_LEFT || k == M_RIGHT || k == M_OK) && sel == 1) {
			fast = !fast;	/* (the walls while turning or stepping aside: every other
					 * column, each twice -- or all of them) */
		} else if (in_opt && (k == M_LEFT || k == M_RIGHT) && sel == 2) {
			int m = mspeed + (k == M_RIGHT ? 1 : -1);

			if (m >= 1 && m <= 5)
				mspeed = m;
		} else if (k == M_BACK || (in_opt && k == M_OK && sel == 3)) {
			if (in_opt) {
				in_opt = 0;
				for (sel = 0; it[sel] != 3; sel++)
					;
			} else if (playing)
				return 1;	/* (Escape again: back to it) */
		} else if (k == M_OK && !in_opt) {
			switch (it[sel]) {
			case 0:
				return 1;
			case 1:
				if (save_game()) {
					msg = "Game saved", msg_t = now_ms() + 2000;
					return 1;
				}
				head = "Couldn't save the game on the startup disk";
				break;
			case 2:
				if (load_game()) {
					msg = "Game loaded", msg_t = now_ms() + 2000;
					return 2;
				}
				head = "Couldn't read the saved game";
				have_save = 0;
				break;
			case 3:
				in_opt = 1, sel = 0;
				break;
			default:
				return 0;
			}
		}
	}
}

int main(void)
{
	struct nug_event e;
	int frames = 0, r, demo, fps = 0, look = 0;
	long t, last, fps_t;

	if (nug_init() < 0 || !art_unpack())
		return 1;
	if ((fbfd = open("/dev/fb0", O_RDWR)) >= 0) {	/* (the blanks' count: the clock) */
		unsigned long a = 0;

		if (ioctl(fbfd, MACPLUSFB_VBLADDR, &a) == 0 && a)
			vblp = (volatile unsigned long *)a;
	}
	nug_about("Time Guy 3D\nA time traveller, a medieval keep, frogs.\nThe officer's art by Nmn.\nPart of Nugget Linux.");
	nug_help("Time Guy 3D",
		 "Time Guy 3D\n"
		 "Frogs have got into the keep, and officers lost\n"
		 "in time, who shoot back. Get rid of them all,\n"
		 "then find the extraction button (GO) on your\n"
		 "time machine: it lights up. Face it and press\n"
		 "Space to go on. Twenty levels, each bigger.\n"
		 "\n"
		 "W and S (or the arrows): forward and back.\n"
		 "A and D, or the mouse: turn. Q and E: step\n"
		 "left, right. Command, Return or a click:\n"
		 "fire.\n"
		 "1 to 4: knife, pistol, machine gun, cannon.\n"
		 "Space or Option: open a door (or use the time\n"
		 "machine).\n"
		 "N: the level again. - and +: the view's size.\n"
		 "Escape: the menu (Resume, Save, Load, Options, Quit).\n"
		 "Command-Q: quit.");
	if (!make_tables() || !(ent = calloc(NENT, sizeof(*ent))))
		return 1;
	if (!set_full()) {		/* (full screen; if it can't be, a window -- only
					 * then: one behind the game drawn for nothing,
					 * a flash of it before the game) */
		if (open_win() < 0)
			return 1;
		msg = "Full screen isn't free now: in a window", msg_t = now_ms() + 3000;
	}
	srand(time(NULL) ^ getpid());
	start_level(0, 0);
	kfd = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);	/* (the keyboard's) */
	demo = access("/tmp/raydemo", F_OK) == 0;
	if (access("/tmp/rayslow", F_OK) == 0)	/* (a test's: fast off) */
		fast = 0;
	if (access("/tmp/raytest", F_OK) == 0) {	/* (a test's: facing a frog, firing) */
		px = 13 * 256 + 128, py = 8 * 256 + 128, ang = 768;
		demo = access("/tmp/raynofire", F_OK) == 0 ? 3 : 2;
		if (access("/tmp/rayguard", F_OK) == 0)	/* (facing the first level's officer) */
			px = 8 * 256 + 128, py = 9 * 256 + 200, ang = 0;
		if (access("/tmp/raycorner", F_OK) == 0)	/* (in a corner, as near as can be) */
			px = 14 * 256 + 216, py = 14 * 256 + 216, ang = 128;
		{					/* (/tmp/raylevel: a level's number in it, its start) */
			int fd = open("/tmp/raylevel", O_RDONLY);
			char nb[4] = { 0 };

			if (fd >= 0) {
				if (read(fd, nb, 3) > 0 && atoi(nb) >= 1 && atoi(nb) <= NLEVEL)
					start_level(atoi(nb) - 1, 0);
				close(fd);
			}
		}
		{					/* (/tmp/rayweap: every weapon, that one in hand) */
			int fd = open("/tmp/rayweap", O_RDONLY);
			char nb[4] = { 0 };

			if (fd >= 0) {
				if (read(fd, nb, 3) > 0 && atoi(nb) >= 1 && atoi(nb) <= NWEAP)
					owned = 15, weapon = atoi(nb) - 1, ammo[2] = 20;
				close(fd);
			}
		}
		if (access("/tmp/raypick", F_OK) == 0) {	/* (a health pack ahead, no foes) */
			int i;

			px = 3 * 256 + 128, py = 12 * 256 + 128, ang = 768;
			for (i = 0; i < nent; i++)
				if (FOE(&ent[i]))
					ent[i].on = 0, ent[i].state = F_DEAD, ent[i].x = 0;
		}
		if (access("/tmp/raydoor", F_OK) == 0)		/* (a door ahead) */
			px = 7 * 256 + 128, py = 7 * 256 + 200, ang = 768;
		if (access("/tmp/rayopen", F_OK) == 0) {	/* (it opened, from its doorway) */
			px = 7 * 256 + 128, py = 7 * 256 + 128, ang = 768;
			use(now_ms());
			px = 7 * 256 + 128, py = 6 * 256 + 128, ang = 610;
			if (access("/tmp/rayopenw", F_OK) == 0)	/* (facing along it: west, east) */
				ang = 512 - 40;
			if (access("/tmp/rayopene", F_OK) == 0)
				ang = 40;
			if (access("/tmp/rayopenn", F_OK) == 0)	/* (from the room it swung into) */
				px = 6 * 256 + 160, py = 4 * 256 + 200, ang = 256 + 40;
		}
		if (access("/tmp/raypanel", F_OK) == 0) {	/* (the time machine's panel, the foes gone) */
			int i;

			px = 3 * 256 + 128, py = 14 * 256 + 128, ang = 0;
			for (i = 0; i < nent; i++)
				if (FOE(&ent[i]))
					ent[i].state = F_DEAD;
			frogs_left = 0;
		}
	}
	if (kfd < 0)
		msg = "No keyboard events: /dev/input/event0", msg_t = 0;
	if (!demo) {			/* (the menu first: Start Game, Options, Quit) */
		if (!(r = menu(0)))
			return 0;
		if (!full)
			border();
		if (r != 2)		/* (2: a saved game, loaded) */
			start_level(0, 0);	/* (its name shown from now) */
	}
	last = fps_t = now_ms();
	for (;;) {
		struct input_event ev[16];
		long dt, mv;
		int mdown;		/* (the mouse's button: held, the machine gun) */
		int n, i, k;

		/* (the desktop's events: every fourth frame -- a system call or
		 * more each look; the keys come straight) */
		r = 0;
		if (!full || !(++look & 3))
		while ((r = nug_event(&e, 0)) > 0)
			switch (e.type) {
			case NUG_KEY:		/* (not ours: the keyboard's events, then) */
				for (i = 0; i < e.n; i++)
					if (e.key[i] == 'q' || e.key[i] == 'Q' || e.key[i] == 'Q' - '@' ||
					    e.key[i] == 'W' - '@')
						return 0;
				break;
			case NUG_EXPOSE:
				border();
				shown[0] = 0;
				break;
			case NUG_CLOSED:
				return 0;
			}
		if (r < 0)
			return 0;
		/*
		 * The keyboard ours while the view's in front (EVIOCGRAB): its
		 * events here alone -- not the console's and the desktop's too, a
		 * key held a typed key 30 times a second, each the desktop woken
		 * (ahead of us) and a message to us, the frames down to none. Let
		 * go when we're not in front, the keys there for the others.
		 */
		grab_check();
		t = now_ms();
		/* (its events: a read, another only if it came full) */
		for (n = sizeof(ev); kfd >= 0 && n == (int)sizeof(ev) && (n = read(kfd, ev, sizeof(ev))) > 0;)
			for (i = 0; i < n / (int)sizeof(ev[0]); i++)
				if (ev[i].type == EV_KEY && ev[i].code < KEY_MAX) {
					k = ev[i].code;
					if (ev[i].value)
						held[k >> 3] |= 1 << (k & 7);
					else
						held[k >> 3] &= ~(1 << (k & 7));
					if (ev[i].value != 1)		/* (a press: not a repeat, not let go) */
						continue;
					if (k == KEY_Q && (HELD(KEY_LEFTCTRL) || HELD(KEY_RIGHTCTRL)))
						return 0;	/* (Command-Q: Q alone's a step aside) */
					if (k == KEY_ESC) {	/* (the menu: Resume, Save, Load, Options, Quit) */
						if (vblp && vblp[7] == 0x4E515431)
							vblp[8] = 0;	/* (the menu: as ever) */
						if (!menu(1))
							return 0;
						{	/* (the mouse's moves meanwhile: not turned on) */
							int a, b, c, d;

							nug_mouse(&a, &b, &c, &d);
						}
						if (!full)
							border();
						memset(held, 0, sizeof(held));
						t = last = now_ms();
						break;
					}
					if (k == KEY_LEFTCTRL || k == KEY_RIGHTCTRL ||
					    k == KEY_ENTER || k == KEY_KPENTER)
						if (!dead && !won)
							fire(t);
					if ((k == KEY_SPACE || k == KEY_LEFTALT || k == KEY_RIGHTALT) && !dead && !won)
						use(t);	/* (Space too: the action -- a door, the machine) */
					if (k == KEY_N)
						start_level(won ? 0 : level, !(dead || won) && level);
					if (k >= KEY_1 && k <= KEY_4 && (owned >> (k - KEY_1) & 1))
						weapon = k - KEY_1;	/* (the weapon: if it's had) */
					if (k == KEY_MINUS)
						set_size(size - 1);
					if (k == KEY_EQUAL)
						set_size(size + 1);
				}
		dt = t - last;
		last = t;
		if (dt > 500)		/* (a slow frame: held keys still take you as far) */
			dt = 500;
		/*
		 * The mouse, full screen and the keys ours (in a window it's the
		 * desktop's, for its menus): left and right turn -- 2 of the
		 * 1024 a count, twice that past 4 counts a blank (a quick flick
		 * round, a slow one to aim); a click fires, held the machine
		 * gun's too. The kernel's counts, read in place: no desktop.
		 */
		mdown = 0;
		{
			int mdx, mdy, mpress;

			if (nug_mouse(&mdx, &mdy, &mdown, &mpress) && full && grabbed && !dead && !won) {
				int a = mdx < 0 ? -mdx : mdx, th = 4 * (dt > 16 ? (int)(dt >> 4) : 1);

				if (a > th)
					a += a - th;
				a = a * mspeed_f[mspeed] >> 1;
				ang = (ang + (mdx < 0 ? -a : a)) & 1023;
				if (mpress)
					fire(t);
			} else
				mdown = 0;
		}
		if (!dead && !won) {
			/* (2.5 blocks a second. Turning: a twelfth of a turn a second
			 * as it starts, half a turn by 0.6 s held -- a tap about 3
			 * degrees, to aim; held, round quickly) */
			int tl = HELD(KEY_A) || HELD(KEY_LEFT), tr = HELD(KEY_D) || HELD(KEY_RIGHT);
			long rate = 85 + (t - turn_t > 600 ? 600 : t - turn_t) * 427 / 600;

			mv = 640 * dt / 1000;
			if (!tl && !tr)
				turn_t = t;
			if (tl)
				ang = (ang - rate * dt / 1000) & 1023;
			if (tr)
				ang = (ang + rate * dt / 1000) & 1023;
			sideways = HELD(KEY_Q) || HELD(KEY_E);
			if (sideways) {		/* (a step aside: a quarter turn left) */
				long lx = sintab[ang] * mv >> 14, ly = sintab[(ang - 256) & 1023] * mv >> 14;

				if (HELD(KEY_Q))
					walk(lx, ly);
				if (HELD(KEY_E))
					walk(-lx, -ly);
			}
			if (demo) {		/* (/tmp/raydemo: turning, firing, for a test) */
				if (demo == 1)
					ang = (ang + 128 * dt / 1000) & 1023;
				if (t - fire_t > 1500 && demo != 3)
					fire(t);
			}
			if (weap[weapon].autofire && (mdown || HELD(KEY_LEFTCTRL) ||
			    HELD(KEY_RIGHTCTRL) || HELD(KEY_ENTER) || HELD(KEY_KPENTER))) {
				int n;		/* (the machine gun: while it's held, ten a second) */

				for (n = 0; n < 3 && t - fire_t >= weap[weapon].rate && weapon == 2; n++)
					fire(t);
				auto_t = t;
			}
			if (HELD(KEY_W) || HELD(KEY_UP))
				walk(sintab[ang + 256] * mv >> 14, sintab[ang] * mv >> 14);
			if (HELD(KEY_S) || HELD(KEY_DOWN))
				walk(-(sintab[ang + 256] * mv >> 14), -(sintab[ang] * mv >> 14));
			frogs(t, dt);
			pickups(t);
		}
		for (i = 0; i < npanel && !frogs_left; i++)	/* (its button: a blink) */
			*panel_at[i] = (t / 400) & 1 ? PANEL_LIT : PANEL;
		{			/* (the view turned, or stepped aside, since the last
					 * frame -- not walked on: that's drawn in full) */
			static int la = -1;

			moving = fast && full && textured && (ang != la || sideways);
			la = ang;
			sideways = 0;
		}
		{			/* (the screen and the keys ours: the kernel's blanks
					 * quiet -- ints.c's, "NQT1" then its flag after the
					 * mouse's totals: 2, those kept up and no more) */
			static int noq = -1;

			if (noq < 0)
				noq = access("/tmp/raynoquiet", F_OK) == 0;	/* (a test's) */
			if (vblp && vblp[7] == 0x4E515431)
				vblp[8] = full && (grabbed || demo) && !noq ? 2 : 0;
		}
		cast();
		draw(t);
		sprites(t);
		draw_gun(t);
		frames++;
		if (demo) {		/* (a test's: the frames so far, every 10 s, out the
					 * modem port) */
			static long tot, at;

			tot++;
			if (t - at >= 10000) {
				char b[48], *q = b;
				int fd = open("/dev/ttyS0", O_WRONLY | O_NOCTTY);

				q = num(strcpy(q, "tgframes ") + 9, tot);
				q = num(strcpy(q, " ms ") + 4, t);
				*q++ = '\n';
				if (fd >= 0) {
					write(fd, b, q - b);
					close(fd);
				}
				at = t;
			}
		}
		if (t - fps_t >= 1000) {
			fps = frames * 1000 / (t - fps_t);
			frames = 0;
			fps_t = t;
		}
		if (full) {			/* (the HUD on the page too, then shown) */
			full_hud(t, t < note_t ? note : msg && (msg_t == 0 || t < msg_t) ? msg : NULL, fps);
			full_flip();
			continue;
		}
		if (nug_direct(win))
			show();
		status(t < note_t ? note : msg && (msg_t == 0 || t < msg_t) ? msg : NULL, fps);
		if (!nug_direct(win))
			usleep(50000);		/* (not ours, behind: no hurry) */
	}
}
