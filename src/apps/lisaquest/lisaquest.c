/*
 * LisaQuest: a dungeon crawl for the desktop (nugapp.h): an app of its own,
 * which on the Lisa lives in the ProFile's Games folder.
 *
 * Ten levels down, each made new: rooms and the corridors between them.
 * The Golden Twiggy lies on the tenth, and a dragon keeps it. Walk into a
 * monster to fight it; things you walk onto go in your pack (the first
 * weapon, armor, shield, helm or ring of its kind is put on at once). Each
 * move is a turn: the monsters move too.
 *
 *   arrows, W A S D, h j k l (and y u b n, the diagonals), or the number
 *   pad's 8 4 6 2 (7 9 1 3; 5 rests): move or fight
 *   a click: a step toward it (on yourself: rest, or down the stairs)
 *   . or space: rest a turn          Return/Enter (or >): down the stairs
 *   i: the inventory (what you carry: wield, wear, drink, read, drop)
 *   c: the character (level, experience, health, attack, defense, gear)
 *   q: drink a potion, r: read a scroll (the inventory, at the first)
 *   x: explore (walks on by itself to what you haven't seen, then to the
 *      stairs; stops when a monster comes into view; a key stops it)
 *   N: a new game
 * The menu bar's Hero menu has them too; the application menu's About,
 * the credits. Taking the stairs shows the level cleared first: how much of
 * the floor was explored, the enemies defeated, the things found (a bonus,
 * experience and gold, for each at 100%), what the floor gave. The
 * inventory, the character and the level cleared are dialogs over the map,
 * as the Mac's: play waits while one's open.
 *
 * A cell is 32 by 22 on the Lisa (its pixels are tall: square, so). The
 * hero and the monsters are 32 x 32 characters (the Doomsphere set, CC0),
 * the floors, walls, doors, stairs and gold 16 x 16 tiles ("Tileset 1bit
 * Color" by Clint Bellanger, CC-BY 3.0), a tile to a cell, twice as wide,
 * all made for the Lisa's pixels (lisaquest_art.h, mkquestart.py;
 * art/CREDITS.txt); the other things are LisaQuest's own, 16 by 16 drawn
 * here, 16 by 11 in the middle of a cell. The map is bigger than the
 * window: the view moves as the hero nears its edge. A creature or a
 * thing is cut out over the floor by a mask (its own pixels and one round
 * them). Rooms are lit while you're in them;
 * what you've seen stays on the map, faded; the rest is dark. Only cells
 * that change are drawn again, on the screen itself when the desktop
 * lets it (NUG_DIRECT).
 */
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include "nugapp.h"
#include "lisaquest_art.h"

/* ---- the pictures ---- */

enum {
	P_FLOOR, P_CORR, P_WALL, P_DOOR, P_STAIRS,	/* (tiles: lisaquest_art.h) */
	P_HERO, P_GOBLIN, P_SKELETON, P_DARKELF, P_ORC, P_GHOUL, P_SKNIGHT, P_WEREWOLF,
	P_VAMPIRE, P_OWLBEAR, P_DRAGON,		/* (qa_mon's, in its order) */
	P_POTION, P_SCROLL, P_WEAPON, P_ARMOR, P_GOLD, P_TWIGGY, P_SHIELD, P_HELM, P_RING,
	NPICS
};

/* (the things: '#' ink; short rows are white to the end) */
static const char *const art[NPICS][16] = {
	[P_POTION] = {
		"",
		"......####......",
		".......##.......",
		"......####......",
		".......##.......",
		"......#..#......",
		".....#....#.....",
		"....#......#....",
		"...#.######.#...",
		"...##########...",
		"...##########...",
		"...##########...",
		"....########....",
		".....######.....",
		"", "" },
	[P_SCROLL] = {
		"", "",
		"..############..",
		".#............#.",
		".#.##########.#.",
		"..#..........#..",
		"..#.########.#..",
		"..#..........#..",
		"..#.#######..#..",
		"..#..........#..",
		"..#.########.#..",
		".#............#.",
		".#.##########.#.",
		"..############..",
		"", "" },
	[P_WEAPON] = {
		"..............##",
		".............###",
		"............###.",
		"...........###..",
		"..........###...",
		".........###....",
		"........###.....",
		".......###......",
		"..##..###.......",
		"...#####........",
		"....###.........",
		"...#####........",
		"..##..##........",
		".##.............",
		"##..............",
		"" },
	[P_ARMOR] = {
		"",
		"..###......###..",
		".#####....#####.",
		".##############.",
		"..############..",
		"...##########...",
		"...##.####.##...",
		"...##########...",
		"...##.####.##...",
		"...##########...",
		"...##.####.##...",
		"...##########...",
		"....########....",
		"", "", "" },
	[P_GOLD] = {
		"", "", "", "", "",
		"......####......",
		".....#....#.....",
		"....#.####.#....",
		"....#.#..#.#....",
		"...####..#.#....",
		"..#....#####.#..",
		".#.####.#..##.#.",
		".#.#..#.#####.#.",
		".#.####.#....#..",
		"..#....#.####...",
		"" },
	[P_TWIGGY] = {
		"",
		".##############.",
		".#..#######...#.",
		".#..#######...#.",
		".#..##..###...#.",
		".#..##..###...#.",
		".#..#######...#.",
		".#............#.",
		".#.##########.#.",
		".#.#........#.#.",
		".#.#.######.#.#.",
		".#.#........#.#.",
		".#.#.#####..#.#.",
		".##############.",
		"#..#..#..#..#..#",
		"" },
	[P_SHIELD] = {
		"",
		"..############..",
		"..#....##....#..",
		"..#....##....#..",
		"..#....##....#..",
		"..############..",
		"..#....##....#..",
		"..#....##....#..",
		"...#...##...#...",
		"...#...##...#...",
		"....#..##..#....",
		".....#.##.#.....",
		"......####......",
		".......##.......",
		"", "" },
	[P_HELM] = {
		"", "", "",
		".....######.....",
		"...##########...",
		"..############..",
		".##############.",
		".##############.",
		".###........###.",
		".##############.",
		".#####.##.#####.",
		".####..##..####.",
		".###...##...###.",
		"", "", "" },
	[P_RING] = {
		"", "", "",
		".......##.......",
		"......#..#......",
		".......##.......",
		".....######.....",
		"....##....##....",
		"...##......##...",
		"...#........#...",
		"...##......##...",
		"....##....##....",
		".....######.....",
		"", "", "" },
};

static int tw = 32, th = 22;		/* a cell (the Lisa's) */
#define TH	QA_TH			/* a thing: 16 x TH */
static unsigned short pic[NPICS][TH], mask[NPICS][TH];		/* the things */
static unsigned short big[NPICS][QA_MH * 2], bigmask[NPICS][QA_MH * 2];	/* 32 wide */

static int ink(int p, int r, int c)	/* a thing's 16 x 16 */
{
	const char *row = art[p][r];

	return row && c < (int)strlen(row) && row[c] == '#';
}

/* a mask: the picture's ink, and a pixel round it (w 16 or 32 wide, h rows) */
static void make_mask(const unsigned short *pc, unsigned short *mk, int words, int h)
{
	/* (a row at once, as a long: its ink spread a pixel left and right,
	 * then each row the rows above and below it too -- a pixel at a time,
	 * nine looks each, it was most of the wait before the window opened) */
	unsigned long wide[QA_MH], top = words == 2 ? 0xffffffffUL : 0xffff0000UL;
	int r;

	for (r = 0; r < h; r++) {
		unsigned long v = words == 2 ? (unsigned long)pc[r * 2] << 16 | pc[r * 2 + 1] :
					       (unsigned long)pc[r] << 16;

		wide[r] = (v | v << 1 | v >> 1) & top;
	}
	for (r = 0; r < h; r++) {
		unsigned long m = wide[r] | (r ? wide[r - 1] : 0) | (r + 1 < h ? wide[r + 1] : 0);

		if (words == 2) {
			mk[r * 2] = m >> 16;
			mk[r * 2 + 1] = m;
		} else
			mk[r] = m >> 16;
	}
}

/*
 * The pictures at the start: the terrain a tile to a cell (32 x 22), the
 * creatures as they are with masks, the things squashed to 16 x 11 (the
 * nearest row) with masks; gold is a tile, as a thing.
 */
static void make_pics(void)
{
	static const unsigned char tile_of[] = { QA_FLOOR, QA_CORR, QA_WALL, QA_DOOR, QA_STAIRS };
	int p, r, c;

	for (p = P_FLOOR; p <= P_STAIRS; p++)
		memcpy(big[p], qa_terr[tile_of[p]], sizeof(big[p]));
	for (p = P_HERO; p <= P_DRAGON; p++) {
		memcpy(big[p], qa_mon[p - P_HERO], sizeof(big[p]));
		make_mask(big[p], bigmask[p], 2, QA_MH);
	}
	for (p = P_POTION; p < NPICS; p++) {
		for (r = 0; r < TH; r++) {
			int sr = (r * 16 + 8) / TH;

			pic[p][r] = 0;
			if (p == P_GOLD)
				pic[p][r] = qa_gold[r];
			else
				for (c = 0; c < 16; c++)
					if (ink(p, sr, c))
						pic[p][r] |= 0x8000 >> c;
		}
		make_mask(pic[p], mask[p], 1, TH);
	}
}

/* ---- the dungeon ---- */

#define MW	40
#define MH	20
#define DEEPEST	10

enum { T_ROCK, T_WALL, T_FLOOR, T_CORR, T_DOOR, T_STAIRS };

static unsigned char map[MH][MW], seen[MH][MW], lit[MH][MW];
static unsigned char known[MH][MW];	/* (rock too: where exploring needn't go) */
static signed char room_of[MH][MW];

struct room { int x0, y0, x1, y1; };	/* its walls' corners */
static struct room rooms[9];
static int nrooms;

/* the creatures */
struct kind { const char *name; int hp, att, def, xp, lo, hi, pic; };
static const struct kind kinds[] = {
	{ "goblin",   3, 1, 0,  1, 1, 3, P_GOBLIN },
	{ "skeleton", 4, 2, 0,  2, 1, 4, P_SKELETON },
	{ "dark elf", 6, 2, 1,  3, 2, 5, P_DARKELF },
	{ "orc",      8, 3, 1,  5, 2, 6, P_ORC },
	{ "ghoul",   10, 3, 2,  6, 3, 7, P_GHOUL },
	{ "skeleton knight", 12, 4, 2, 8, 4, 8, P_SKNIGHT },
	{ "werewolf",16, 5, 3, 12, 5, 9, P_WEREWOLF },
	{ "vampire", 14, 6, 3, 14, 6, 10, P_VAMPIRE },
	{ "owlbear", 24, 7, 4, 20, 7, 10, P_OWLBEAR },
	{ "dragon",  45, 9, 5, 60, 99, 99, P_DRAGON },	/* (the tenth's, only) */
};
#define NKINDS	(int)(sizeof(kinds) / sizeof(kinds[0]))
#define DRAGON	(NKINDS - 1)

#define MAXMON	24
static struct mon { int k, x, y, hp, awake; } mons[MAXMON];
static int nmons;

/* the things: on the floor (items), or carried (the pack) */
enum { I_NONE, I_POTION, I_SCROLL, I_WEAPON, I_ARMOR, I_SHIELD, I_HELM, I_RING, I_GOLD,
       I_TWIGGY };
#define MAXITEM	16
static struct item { int t, x, y, v, plus, orig; } items[MAXITEM];	/* (v: its kind; gold's sum;
							 * orig: the level's own, not dropped) */
static int nitems;

/* the gear, each kind's bonus (to attack, or to defense), and the depth
 * it's found from */
struct gear { const char *name; int bonus, lo; };
static const struct gear wtab[] = {
	{ "dagger", 1, 1 }, { "mace", 2, 2 }, { "sword", 3, 4 }, { "battle axe", 4, 6 },
	{ "war hammer", 5, 8 } };
static const struct gear atab[] = {
	{ "leather armor", 1, 1 }, { "scale mail", 2, 3 }, { "chain mail", 3, 5 },
	{ "plate armor", 4, 8 } };
static const struct gear stab[] = { { "buckler", 1, 1 }, { "tower shield", 2, 5 } };
static const struct gear htab[] = { { "leather cap", 1, 1 }, { "iron helm", 2, 5 } };
static const struct gear rtab[] = {
	{ "ring of strength", 2, 3 },	/* attack +2 */
	{ "ring of warding", 2, 3 },	/* defense +2 */
	{ "ring of mending", 0, 3 } };	/* health back three times as fast */
enum { R_STRENGTH, R_WARDING, R_MENDING };
static const char *const potion_n[] = { "healing", "strength", "vigor", "insight" };
static const char *const scroll_n[] = { "mapping", "teleportation", "enchant weapon",
					"enchant armor" };
enum { PO_HEAL, PO_STRENGTH, PO_VIGOR, PO_INSIGHT, NPOTION };
enum { SC_MAP, SC_TELEPORT, SC_WEAPON, SC_ARMOR, NSCROLL };

static const struct gear *gear_of(int t, int *n)
{
	const struct gear *g = t == I_WEAPON ? wtab : t == I_ARMOR ? atab : t == I_SHIELD ? stab :
			       t == I_HELM ? htab : rtab;

	*n = g == wtab ? 5 : g == atab ? 4 : g == rtab ? 3 : 2;
	return g;
}

/* the pack: potions and scrolls of a kind in one place (n), gear one each;
 * eq: wielded, worn or on a finger (one of each sort at once) */
#define PACK	12
static struct pk { unsigned char t, v, n, eq; signed char plus; } pack[PACK];
static int npack, pack_max = PACK;

/* the hero */
static int hx, hy, hp, maxhp, lvl, xp, gold, depth, deepest, might, turns, kills;
/* this level's: its monsters and things at the start, those killed and
 * found, the experience and gold when it began (the level-clear screen) */
static int lv_mons, lv_items, lv_kills, lv_found, lv_xp0, lv_gold0;
static int dead, won;

static int rnd(int n) { return n > 0 ? rand() % n : 0; }

/* ---- sounds: on events only, each a pluck or two (nothing waits) ---- */

#define F	NUG_FADE
static int walking, walk_sounds;	/* (exploring: one sound a walk) */

static void sfx(const struct nug_note *n, int count)
{
	if (!walking || !walk_sounds++)
		nug_notes(n, count);
}

/* (a player's action: what's still playing from the last one cut off) */
static void sfx_new(const struct nug_note *n, int count)
{
	if (!walking || !walk_sounds)
		nug_sound_stop();
	sfx(n, count);
}

static const struct nug_note s_hit[] = { { 880, 0, 35, 150, F } };
static const struct nug_note s_miss[] = { { 220, 0, 30, 110, F } };
static const struct nug_note s_hurt[] = { { 500, 250, 140, 150, F } };
static const struct nug_note s_kill[] = { { 784, 0, 60, 150, F }, { 1175, 0, 110, 150, F } };
static const struct nug_note s_gold[] = { { 1047, 0, 40, 140, F }, { 1568, 0, 70, 140, F } };
static const struct nug_note s_thing[] = { { 659, 0, 40, 140, F }, { 988, 0, 70, 140, F } };
static const struct nug_note s_potion[] = {
	{ 1047, 0, 35, 130, F }, { 1319, 0, 35, 130, F }, { 1568, 0, 80, 130, F } };
static const struct nug_note s_scroll[] = {
	{ 1175, 0, 35, 130, F }, { 1480, 0, 35, 130, F }, { 1760, 0, 80, 130, F } };
static const struct nug_note s_gear[] = { { 1200, 0, 15, 100, F } };
static const struct nug_note s_no[] = { { 330, 0, 40, 120, F }, { 247, 0, 70, 120, F } };
#define SFX(a)		sfx(a, sizeof(a) / sizeof(a[0]))
#define SFX_NEW(a)	sfx_new(a, sizeof(a) / sizeof(a[0]))

/* what the hero has on of sort t: its place in the pack, or -1 */
static int worn(int t)
{
	int i;

	for (i = 0; i < npack; i++)
		if (pack[i].t == t && pack[i].eq)
			return i;
	return -1;
}

static int gear_bonus(int t)
{
	int i = worn(t), n;

	return i < 0 ? 0 : gear_of(t, &n)[pack[i].v].bonus + pack[i].plus;
}

static int ring_is(int k)
{
	int i = worn(I_RING);

	return i >= 0 && pack[i].v == k;
}

static int att(void) { return 2 + lvl + might + gear_bonus(I_WEAPON) + (ring_is(R_STRENGTH) ? 2 : 0); }
static int def(void)
{
	return lvl / 2 + gear_bonus(I_ARMOR) + gear_bonus(I_SHIELD) + gear_bonus(I_HELM) +
	       (ring_is(R_WARDING) ? 2 : 0);
}
static int next_xp(void) { return lvl * lvl * 10; }

static int walkable(int x, int y)
{
	return x >= 0 && y >= 0 && x < MW && y < MH && map[y][x] >= T_FLOOR;
}

static struct mon *mon_at(int x, int y)
{
	int i;

	for (i = 0; i < nmons; i++)
		if (mons[i].hp > 0 && mons[i].x == x && mons[i].y == y)
			return &mons[i];
	return NULL;
}

static struct item *item_at(int x, int y)
{
	int i;

	for (i = 0; i < nitems; i++)
		if (items[i].t != I_NONE && items[i].x == x && items[i].y == y)
			return &items[i];
	return NULL;
}

/* a floor cell of room r with nothing on it */
static void free_spot(int r, int *x, int *y)
{
	int tries = 0;

	do {
		*x = rooms[r].x0 + 1 + rnd(rooms[r].x1 - rooms[r].x0 - 1);
		*y = rooms[r].y0 + 1 + rnd(rooms[r].y1 - rooms[r].y0 - 1);
	} while (++tries < 50 && (map[*y][*x] != T_FLOOR || mon_at(*x, *y) || item_at(*x, *y) ||
				  (*x == hx && *y == hy)));
}

/* a corridor from a to b: across, then down, then across (bent at mx) */
static void dig(int ax, int ay, int bx, int by, int horizontal)
{
	int x = ax, y = ay, m = horizontal ? ax + 1 + rnd(bx - ax - 1 > 0 ? bx - ax - 1 : 1) :
		ay + 1 + rnd(by - ay - 1 > 0 ? by - ay - 1 : 1);

	for (;;) {
		if (map[y][x] == T_ROCK)
			map[y][x] = T_CORR;
		if (x == bx && y == by)
			break;
		if (horizontal) {
			if (x != m && x != bx)
				x += x < bx ? 1 : -1;
			else if (y != by)
				y += y < by ? 1 : -1;
			else
				x += x < bx ? 1 : -1;
		} else {
			if (y != m && y != by)
				y += y < by ? 1 : -1;
			else if (x != bx)
				x += x < bx ? 1 : -1;
			else
				y += y < by ? 1 : -1;
		}
	}
}

static void connect(int a, int b, int horizontal)
{
	struct room *ra = &rooms[a], *rb = &rooms[b];
	int ax, ay, bx, by;

	if (horizontal) {		/* a's right wall to b's left */
		ax = ra->x1, ay = ra->y0 + 1 + rnd(ra->y1 - ra->y0 - 1);
		bx = rb->x0, by = rb->y0 + 1 + rnd(rb->y1 - rb->y0 - 1);
		map[ay][ax] = T_DOOR;
		map[by][bx] = T_DOOR;
		dig(ax + 1, ay, bx - 1, by, 1);
	} else {			/* a's floor to b's top */
		ax = ra->x0 + 1 + rnd(ra->x1 - ra->x0 - 1), ay = ra->y1;
		bx = rb->x0 + 1 + rnd(rb->x1 - rb->x0 - 1), by = rb->y0;
		map[ay][ax] = T_DOOR;
		map[by][bx] = T_DOOR;
		dig(ax, ay + 1, bx, by - 1, 0);
	}
}

static void add_item(int t, int v, int r)
{
	if (nitems == MAXITEM)
		return;
	items[nitems].t = t;
	items[nitems].v = v;
	items[nitems].plus = 0;
	items[nitems].orig = 1;
	free_spot(r, &items[nitems].x, &items[nitems].y);
	nitems++;
}

static void add_mon(int k, int r)
{
	if (nmons == MAXMON)
		return;
	mons[nmons].k = k;
	mons[nmons].hp = kinds[k].hp;
	mons[nmons].awake = 0;
	free_spot(r, &mons[nmons].x, &mons[nmons].y);
	nmons++;
}

/* a new level: nine rooms in a three by three, each joined to its
 * neighbors; the hero in one, the stairs (or the Twiggy) in another */
static void make_level(void)
{
	int i, j, r, start, n;

	memset(map, T_ROCK, sizeof(map));
	memset(seen, 0, sizeof(seen));
	memset(known, 0, sizeof(known));
	memset(room_of, -1, sizeof(room_of));
	nrooms = nmons = nitems = 0;
	for (j = 0; j < 3; j++)
		for (i = 0; i < 3; i++) {
			struct room *ro = &rooms[nrooms];
			int w = 6 + rnd(6), h = 3 + rnd(2), x, y;

			/* (in its sector, a row or column of rock to its neighbors) */
			ro->x0 = i * 13 + 1 + rnd(13 - w - 1);
			ro->y0 = j * 6 + 1 + rnd(6 - h - 1);
			ro->x1 = ro->x0 + w;
			ro->y1 = ro->y0 + h;
			for (y = ro->y0; y <= ro->y1; y++)
				for (x = ro->x0; x <= ro->x1; x++) {
					map[y][x] = y == ro->y0 || y == ro->y1 || x == ro->x0 || x == ro->x1 ?
						    T_WALL : T_FLOOR;
					room_of[y][x] = nrooms;
				}
			nrooms++;
		}
	for (j = 0; j < 3; j++)
		for (i = 0; i < 3; i++) {
			if (i < 2)
				connect(j * 3 + i, j * 3 + i + 1, 1);
			if (j < 2)
				connect(j * 3 + i, (j + 1) * 3 + i, 0);
		}
	start = rnd(nrooms);
	free_spot(start, &hx, &hy);
	r = (start + 1 + rnd(nrooms - 1)) % nrooms;
	if (depth < DEEPEST) {
		int x, y;

		free_spot(r, &x, &y);
		map[y][x] = T_STAIRS;
	} else {			/* the Twiggy, and its keeper */
		add_item(I_TWIGGY, 0, r);
		add_mon(DRAGON, r);
	}
	n = 3 + depth / 2 + rnd(3);
	while (n--) {
		int k, tries = 0;

		do
			k = rnd(NKINDS - 1);
		while (++tries < 40 && (depth < kinds[k].lo || depth > kinds[k].hi));
		r = rnd(nrooms);
		if (r != start)
			add_mon(k, r);
	}
	n = 3 + rnd(4);
	while (n--) {
		int t = rnd(20);

		r = rnd(nrooms);
		if (t < 6)
			add_item(I_GOLD, 5 + rnd(10 * depth), r);
		else if (t < 11)		/* (healing the likeliest) */
			add_item(I_POTION, rnd(2) ? PO_HEAL : rnd(NPOTION), r);
		else if (t < 14)
			add_item(I_SCROLL, rnd(NSCROLL), r);
		else {
			static const unsigned char sorts[] = { I_WEAPON, I_WEAPON, I_ARMOR, I_SHIELD,
							       I_HELM, I_RING };
			const struct gear *g;
			int s = sorts[t - 14], m, k;

			if (s == I_RING && depth < 3)
				s = I_HELM;
			g = gear_of(s, &m);
			while (m > 1 && g[m - 1].lo > depth)
				m--;		/* (the kinds found this deep) */
			k = rnd(m);
			if (s != I_RING && (r = rnd(m)) > k)
				k = r;		/* (the better of two: likelier) */
			r = rnd(nrooms);
			add_item(s, k, r);
			if (s != I_RING && rnd(6) == 0 && nitems)
				items[nitems - 1].plus = 1 + rnd(1 + depth / 4);
		}
	}
}

/* (make_level's last: the level's own counts) */
static void level_counts(void)
{
	lv_mons = nmons;
	lv_items = nitems;
	lv_kills = lv_found = 0;
	lv_xp0 = xp;
	lv_gold0 = gold;
}

/* what the hero sees: the room he's in, lit, and what's next to him */
static void look(void)
{
	int x, y, r = room_of[hy][hx];

	memset(lit, 0, sizeof(lit));
	if (r >= 0 && map[hy][hx] != T_DOOR)
		for (y = rooms[r].y0; y <= rooms[r].y1; y++)
			for (x = rooms[r].x0; x <= rooms[r].x1; x++)
				lit[y][x] = 1;
	for (y = hy - 1; y <= hy + 1; y++)
		for (x = hx - 1; x <= hx + 1; x++)
			if (x >= 0 && y >= 0 && x < MW && y < MH)
				lit[y][x] = 1;
	for (y = 0; y < MH; y++)
		for (x = 0; x < MW; x++)
			if (lit[y][x]) {
				known[y][x] = 1;
				if (map[y][x] != T_ROCK)
					seen[y][x] = 1;
			}
}

/*
 * Exploring: the first step of the shortest way (over what's been seen)
 * to the nearest cell next to the unknown -- or, with none, to the stairs.
 * 0 if there's nowhere to go.
 */
static int explore_step(int *dx, int *dy)
{
	/* (ints, not shorts: storing a cell's number in a short, gcc took it
	 * as a pointer's low word less a GOT slot's high one) */
	static int prev[MH * MW];
	static int q[MH * MW];
	int qh = 0, qt = 0, i, goal = -1, stairs_ok;

	for (stairs_ok = 0; stairs_ok < 2 && goal < 0; stairs_ok++) {
		for (i = 0; i < MH * MW; i++)
			prev[i] = -2;
		qh = qt = 0;
		q[qt++] = hy * MW + hx;
		prev[hy * MW + hx] = -1;
		while (qh < qt && goal < 0) {
			int c = q[qh++], x = c % MW, y = c / MW, ax, ay;

			if (c != hy * MW + hx) {
				if (stairs_ok ? map[y][x] == T_STAIRS :
				    ((x > 0 && !known[y][x - 1]) || (x < MW - 1 && !known[y][x + 1]) ||
				     (y > 0 && !known[y - 1][x]) || (y < MH - 1 && !known[y + 1][x]) ||
				     item_at(x, y))) {
					goal = c;
					break;
				}
			}
			for (ay = -1; ay <= 1; ay++)
				for (ax = -1; ax <= 1; ax++) {
					int nx = x + ax, ny = y + ay, n = ny * MW + nx;

					if ((!ax && !ay) || nx < 0 || ny < 0 || nx >= MW || ny >= MH)
						continue;
					if (prev[n] != -2 || !seen[ny][nx] || !walkable(nx, ny))
						continue;
					if (ax && ay && (map[ny][nx] == T_DOOR || map[y][x] == T_DOOR))
						continue;
					prev[n] = c;
					q[qt++] = n;
				}
		}
		if (stairs_ok && goal >= 0 && map[hy][hx] == T_STAIRS)
			goal = -1;
	}
	if (goal < 0)
		return 0;
	while (prev[goal] != hy * MW + hx)	/* (back to the first step) */
		goal = prev[goal];
	*dx = goal % MW - hx;
	*dy = goal / MW - hy;
	return 1;
}

/* ---- drawing ---- */

static int win, fh, ww, wh, mx0, my0, vw, vh, vx, vy;
static int shown[MH][MW];		/* (what each cell shows now: drawn when it changes) */
static char msg[80], shown_msg[80], shown_stat[100];

static int terrain_pic(int t)
{
	return t == T_WALL ? P_WALL : t == T_DOOR ? P_DOOR : t == T_STAIRS ? P_STAIRS :
	       t == T_CORR ? P_CORR : P_FLOOR;
}

static int item_pic(int t)
{
	return t == I_POTION ? P_POTION : t == I_SCROLL ? P_SCROLL : t == I_WEAPON ? P_WEAPON :
	       t == I_ARMOR ? P_ARMOR : t == I_GOLD ? P_GOLD : P_TWIGGY;
}

/* what a cell shows, as a number: drawn again when it changes */
static int cell_look(int x, int y)
{
	struct item *it;
	struct mon *m;
	int v;

	if (!seen[y][x])
		return 0;
	v = 1 + map[y][x];
	if (!lit[y][x])
		return v | 0x1000;	/* (remembered: faded, no creatures) */
	if ((it = item_at(x, y)))
		v |= (1 + it->t) << 4;
	if (x == hx && y == hy)
		v |= 0x800;
	else if ((m = mon_at(x, y)))
		v |= (1 + m->k) << 7;
	return v;
}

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

static void say(const char *a, const char *b, const char *c)
{
	msg[0] = 0;
	strcat(msg, a);
	if (b)
		strcat(msg, b);
	if (c)
		strcat(msg, c);
}

static void draw_text_lines(int all)
{
	char s[100], *p;

	if (all || strcmp(msg, shown_msg)) {
		nug_fill(win, 0, 0, ww, my0 - 1, NUG_WHITE);
		text(mx0, (my0 - 1 - fh) / 2, msg);
		strcpy(shown_msg, msg);
	}
	p = num(strcpy(s, "Depth ") + 6, depth);
	p = num(strcpy(p, "   Health ") + 10, hp > 0 ? hp : 0);
	p = num(strcpy(p, "/") + 1, maxhp);
	p = num(strcpy(p, "   Level ") + 9, lvl);
	p = num(strcpy(p, "   Exp ") + 7, xp);
	p = num(strcpy(p, "/") + 1, next_xp());
	p = num(strcpy(p, "   Attack ") + 10, att());
	p = num(strcpy(p, "   Defense ") + 11, def());
	num(strcpy(p, "   Gold ") + 8, gold);
	if (all || strcmp(s, shown_stat)) {
		int y = my0 + vh * th + 1;

		nug_fill(win, 0, y, ww, wh, NUG_WHITE);
		text(mx0, y + (wh - y - fh) / 2, s);
		strcpy(shown_stat, s);
	}
}

/* the view moved to keep the hero in it (the Plus's smaller screen) */
static int scroll_view(void)
{
	int ox = vx, oy = vy;

	if (hx < vx + 3 || hx >= vx + vw - 3)
		vx = hx - vw / 2;
	if (hy < vy + 2 || hy >= vy + vh - 2)
		vy = hy - vh / 2;
	if (vx > MW - vw)
		vx = MW - vw;
	if (vy > MH - vh)
		vy = MH - vh;
	if (vx < 0)
		vx = 0;
	if (vy < 0)
		vy = 0;
	return ox != vx || oy != vy;
}

/*
 * A cell made here, 32 x 22 into dst (stride words a row): its terrain, a
 * thing and a creature cut out over it, dark or faded -- then a row's run
 * of cells goes to the screen at once (each cell five drawings, each a
 * word at a time, painted a scrolled view across slowly).
 */
static void compose_cell(int x, int y, unsigned short *dst, int stride)
{
	int v = cell_look(x, y), r;
	const unsigned short *t;
	struct item *it;
	struct mon *m;
	int c = -1;

	shown[y][x] = v;
	if (!v) {
		for (r = 0; r < QA_MH; r++)
			dst[r * stride] = dst[r * stride + 1] = 0xffff;
		return;
	}
	t = big[terrain_pic(map[y][x])];
	for (r = 0; r < QA_MH; r++) {
		dst[r * stride] = t[r * 2];
		dst[r * stride + 1] = t[r * 2 + 1];
	}
	if (v & 0x1000) {		/* (remembered: faded, every other pixel white) */
		for (r = 0; r < QA_MH; r++) {
			unsigned short d = ((y - vy) * th + r) & 1 ? 0xaaaa : 0x5555;

			dst[r * stride] &= ~d;
			dst[r * stride + 1] &= ~d;
		}
		return;
	}
	if ((it = item_at(x, y))) {	/* (16 x TH, in the middle: bits 8-23) */
		int p = item_pic(it->t), o = (th - TH) / 2;

		for (r = 0; r < TH; r++) {
			unsigned short *d = dst + (r + o) * stride;

			d[0] = (d[0] & ~(mask[p][r] >> 8)) | (pic[p][r] >> 8);
			d[1] = (d[1] & ~(mask[p][r] << 8)) | (pic[p][r] << 8);
		}
	}
	if (x == hx && y == hy)
		c = P_HERO;
	else if ((m = mon_at(x, y)))
		c = kinds[m->k].pic;
	if (c >= 0)
		for (r = 0; r < QA_MH; r++) {
			unsigned short *d = dst + r * stride;

			d[0] = (d[0] & ~bigmask[c][r * 2]) | big[c][r * 2];
			d[1] = (d[1] & ~bigmask[c][r * 2 + 1]) | big[c][r * 2 + 1];
		}
}

static void draw_map(int all)
{
	static unsigned short strip[QA_MH * 2 * MW];
	int x, y;

	if (scroll_view())
		all = 1;
	for (y = vy; y < vy + vh; y++) {
		int a = -1, b = -1, n;

		for (x = vx; x < vx + vw; x++)	/* (the run that's changed) */
			if (all || cell_look(x, y) != shown[y][x]) {
				if (a < 0)
					a = x;
				b = x;
			}
		if (a < 0)
			continue;
		n = b - a + 1;
		for (x = a; x <= b; x++)
			compose_cell(x, y, strip + (x - a) * 2, n * 2);
		nug_bits(win, mx0 + (a - vx) * tw, my0 + (y - vy) * th, n * tw, QA_MH, strip, NUG_COPY);
	}
	draw_text_lines(all);
}

static int dlg;				/* a dialog open over the map (D_...) */
static int pending_menu;		/* (chosen while exploring: done after) */
static void dlg_draw(void);

static void draw_all(void)
{
	nug_fill(win, 0, 0, ww, wh, NUG_WHITE);
	nug_fill(win, mx0 - 1, my0 - 1, mx0 + vw * tw + 1, my0 + vh * th + 1, NUG_BLACK);
	draw_map(1);
	if (dlg)
		dlg_draw();
}

/* ---- playing ---- */

/* a thing's name: "sword +1", "2 potions of healing" */
static void name_of(int t, int v, int plus, int n, char *s)
{
	int m;

	*s = 0;
	if (t == I_POTION || t == I_SCROLL) {
		if (n > 1)
			strcat(num(s, n), " ");
		strcat(s, t == I_POTION ? "potion" : "scroll");
		strcat(s, n > 1 ? "s of " : " of ");
		strcat(s, t == I_POTION ? potion_n[v] : scroll_n[v]);
		return;
	}
	strcpy(s, gear_of(t, &m)[v].name);
	if (plus) {
		strcat(s, " +");
		num(s + strlen(s), plus);
	}
}

static void pk_name(int i, char *s)
{
	name_of(pack[i].t, pack[i].v, pack[i].plus, pack[i].n, s);
}

static void new_game(void)
{
	depth = deepest = 1;
	lvl = 1;
	xp = might = turns = kills = 0;
	maxhp = hp = 15;
	gold = 0;
	npack = 1;			/* (a potion of healing to start) */
	memset(pack, 0, sizeof(pack));
	pack[0].t = I_POTION;
	pack[0].v = PO_HEAL;
	pack[0].n = 1;
	dead = won = 0;
	nug_sound_stop();
	make_level();
	level_counts();
	look();
	say("You enter the dungeon. Find the Golden Twiggy, ten levels down. (i, c: you)",
	    NULL, NULL);
}

static int hits(int a, int d)
{
	int chance = 60 + 5 * (a - d);

	if (chance < 10)
		chance = 10;
	if (chance > 95)
		chance = 95;
	return rnd(100) < chance;
}

static void gain(int n)
{
	if (xp + n >= next_xp())	/* (a level: a rising jingle, after the rest) */
		nug_play("T200 V6 C5/16 E5/16 G5/16 C6/8");
	xp += n;
	while (xp >= next_xp()) {
		lvl++;
		maxhp += 5;
		hp = maxhp;
		say("You feel stronger: level ", NULL, NULL);
		num(msg + strlen(msg), lvl);
		strcat(msg, ".");
	}
}

static void fight(struct mon *m)
{
	const struct kind *k = &kinds[m->k];

	m->awake = 1;
	if (!hits(att(), k->def)) {
		SFX_NEW(s_miss);
		say("You miss the ", k->name, ".");
		return;
	}
	m->hp -= 1 + rnd(att());
	if (m->hp > 0) {
		SFX_NEW(s_hit);
		say("You hit the ", k->name, ".");
		return;
	}
	SFX_NEW(s_kill);
	say("You kill the ", k->name, "!");
	kills++;
	lv_kills++;
	gain(k->xp);
}

static void pick_up(void)
{
	struct item *it = item_at(hx, hy);
	char n[40];
	int i;

	if (!it)
		return;
	switch (it->t) {
	case I_GOLD:
		gold += it->v;
		SFX_NEW(s_gold);
		num(n, it->v);
		say("You find ", n, " gold pieces.");
		break;
	case I_TWIGGY:
		won = 1;
		nug_sound_stop();	/* (a fanfare) */
		nug_play("T160 V6 G4/16 C5/16 E5/16 G5/8. E5/16 G5/2");
		say("You hold the Golden Twiggy! You win. (N for a new game)", NULL, NULL);
		break;
	default:
		name_of(it->t, it->v, it->plus, 1, n);
		for (i = 0; i < npack; i++)	/* (potions and scrolls: with their kind) */
			if ((it->t == I_POTION || it->t == I_SCROLL) && pack[i].t == it->t &&
			    pack[i].v == it->v)
				break;
		if (i == npack) {
			if (npack >= pack_max) {
				say("Your pack is full: a ", n, " lies here.");
				return;
			}
			memset(&pack[i], 0, sizeof(pack[i]));
			pack[i].t = it->t;
			pack[i].v = it->v;
			pack[i].plus = it->plus;
			npack++;
		}
		pack[i].n++;
		SFX_NEW(s_thing);
		if (it->t >= I_WEAPON && worn(it->t) < 0) {	/* (nothing of its sort on) */
			pack[i].eq = 1;
			say(it->t == I_WEAPON ? "You wield the " : "You put on the ", n, ".");
		} else
			say("You find a ", n, " (i: your inventory).");
		break;
	}
	if (it->orig)
		lv_found++;
	it->t = I_NONE;
}

/* the monsters' turn: those that see the hero (or have) come at him */
static void monsters(void)
{
	int i, hurt = 0;

	for (i = 0; i < nmons; i++) {
		struct mon *m = &mons[i];
		const struct kind *k = &kinds[m->k];
		int dx, dy, nx, ny, d, best, bx, by, ax, ay;

		if (m->hp <= 0 || dead)
			continue;
		if (lit[m->y][m->x])
			m->awake = 1;
		if (!m->awake) {
			if (rnd(3))
				continue;	/* (asleep, or idle: now and then a step) */
		}
		dx = hx - m->x;
		dy = hy - m->y;
		if (m->awake && dx >= -1 && dx <= 1 && dy >= -1 && dy <= 1) {
			if (hits(k->att, def())) {
				hp -= 1 + rnd(k->att);
				hurt = 1;
				say("The ", k->name, " hits you.");
				if (hp <= 0) {
					dead = 1;
					say("The ", k->name, " kills you. (N for a new game)");
				}
			} else
				say("The ", k->name, " misses.");
			continue;
		}
		/* a step: toward the hero if awake, else anywhere */
		best = 1000, bx = m->x, by = m->y;
		for (ay = -1; ay <= 1; ay++)
			for (ax = -1; ax <= 1; ax++) {
				nx = m->x + ax, ny = m->y + ay;
				if ((!ax && !ay) || !walkable(nx, ny) || mon_at(nx, ny) || (nx == hx && ny == hy))
					continue;
				if (ax && ay && (map[ny][nx] == T_DOOR || map[m->y][m->x] == T_DOOR))
					continue;
				d = m->awake ? (abs(hx - nx) > abs(hy - ny) ? abs(hx - nx) : abs(hy - ny)) :
					rnd(100);
				if (d < best)
					best = d, bx = nx, by = ny;
			}
		m->x = bx, m->y = by;
	}
	if (dead) {			/* (a slow falling phrase) */
		nug_sound_stop();
		nug_play("T90 V5 E4/8 D4/8 C4/8 A3/2");
	} else if (hurt)		/* (once a turn, however many hit) */
		SFX(s_hurt);
}

static int monster_in_view(void)
{
	int i;

	for (i = 0; i < nmons; i++)
		if (mons[i].hp > 0 && lit[mons[i].y][mons[i].x])
			return 1;
	return 0;
}

static void turn(void)
{
	monsters();
	look();
	turns++;
	if (hp > 0 && hp < maxhp && rnd(ring_is(R_MENDING) ? 3 : 8) == 0)
		hp++;			/* (rest mends) */
}

static void step_to(int dx, int dy)
{
	int nx = hx + dx, ny = hy + dy;
	struct mon *m;

	if (dead || won)
		return;
	if ((m = mon_at(nx, ny))) {
		fight(m);
		turn();
		return;
	}
	if (!walkable(nx, ny))
		return;
	if (dx && dy && (map[ny][nx] == T_DOOR || map[hy][hx] == T_DOOR))
		return;			/* (no slipping through a door's corner) */
	hx = nx, hy = ny;
	msg[0] = 0;
	if (map[hy][hx] == T_STAIRS)
		say("Stairs down (Return/Enter to take them).", NULL, NULL);
	pick_up();
	turn();
}

static int dlg_open_clear(void);

/* the stairs: first the level-clear screen (go_down when it's closed) */
static void descend(void)
{
	if (dead || won || map[hy][hx] != T_STAIRS) {
		say("There are no stairs here.", NULL, NULL);
		return;
	}
	dlg_open_clear();
}

static void go_down(void)
{
	depth++;
	if (depth > deepest)
		deepest = depth;
	make_level();
	level_counts();
	look();
	nug_sound_stop();		/* (down: a falling arpeggio, lower at the last) */
	nug_play(depth == DEEPEST ? "T200 V5 E5/16 C5/16 A4/16 E4/8" : "T200 V5 G5/16 E5/16 C5/16 G4/8");
	say(depth == DEEPEST ? "The air is hot here. Something guards the Twiggy." :
	    "You go down the stairs.", NULL, NULL);
	memset(shown, -1, sizeof(shown));
	draw_all();
}

/* the pack's thing i taken out (one of a stack) */
static void pk_take(int i)
{
	if (--pack[i].n > 0)
		return;
	memmove(&pack[i], &pack[i + 1], (npack - i - 1) * sizeof(pack[0]));
	npack--;
}

/* a potion drunk or a scroll read: a turn */
static void use_item(int i)
{
	int t = pack[i].t, v = pack[i].v, w, x, y;
	char n[40];

	pk_take(i);
	if (t == I_POTION)		/* (a shimmer, three notes up) */
		SFX_NEW(s_potion);
	else
		SFX_NEW(s_scroll);
	if (t == I_POTION)
		switch (v) {
		case PO_HEAL:
			hp += 10 + 2 * lvl;
			if (hp > maxhp)
				hp = maxhp;
			say("You drink a potion of healing. You feel better.", NULL, NULL);
			break;
		case PO_STRENGTH:
			might++;
			say("You drink a potion of strength. You feel mighty: attack +1.", NULL, NULL);
			break;
		case PO_VIGOR:
			maxhp += 5;
			hp = maxhp;
			say("You drink a potion of vigor. You feel hale: health +5.", NULL, NULL);
			break;
		default:
			say("You drink a potion of insight. Your mind clears.", NULL, NULL);
			gain(next_xp() - xp);
			break;
		}
	else
		switch (v) {
		case SC_MAP:
			for (y = 0; y < MH; y++)
				for (x = 0; x < MW; x++)
					if (map[y][x] != T_ROCK)
						seen[y][x] = 1;
			say("A map of this level appears in your mind.", NULL, NULL);
			break;
		case SC_TELEPORT:
			free_spot(rnd(nrooms), &hx, &hy);
			say("You are somewhere else.", NULL, NULL);
			break;
		case SC_WEAPON:
			if ((w = worn(I_WEAPON)) < 0) {
				say("Your hands tingle, then nothing.", NULL, NULL);
				break;
			}
			pack[w].plus++;
			name_of(I_WEAPON, pack[w].v, 0, 1, n);
			say("Your ", n, " glows blue for a moment.");
			break;
		default:
			if ((w = worn(I_ARMOR)) < 0 && (w = worn(I_SHIELD)) < 0 &&
			    (w = worn(I_HELM)) < 0) {
				say("Your skin tingles, then nothing.", NULL, NULL);
				break;
			}
			pack[w].plus++;
			name_of(pack[w].t, pack[w].v, 0, 1, n);
			say("Your ", n, " glows silver for a moment.");
			break;
		}
	turn();
}

/* gear put on, or taken off (no turn: the Lisa's dungeon is kind) */
static void equip(int i)
{
	char n[40];
	int j;

	pk_name(i, n);
	if (pack[i].eq) {
		pack[i].eq = 0;
		say(pack[i].t == I_WEAPON ? "You put away the " : "You take off the ", n, ".");
		return;
	}
	for (j = 0; j < npack; j++)
		if (pack[j].t == pack[i].t)
			pack[j].eq = 0;
	pack[i].eq = 1;
	SFX(s_gear);
	say(pack[i].t == I_WEAPON ? "You wield the " : "You put on the ", n, ".");
}

/* one of the pack's thing i left on the floor here: 0 if there's no room */
static int drop(int i)
{
	char n[40];
	int j;

	if (item_at(hx, hy)) {
		say("There's something here already.", NULL, NULL);
		return 0;
	}
	for (j = 0; j < nitems && items[j].t != I_NONE; j++)
		;
	if (j == MAXITEM) {
		say("There's no room for it here.", NULL, NULL);
		return 0;
	}
	if (j == nitems)
		nitems++;
	items[j].t = pack[i].t;
	items[j].v = pack[i].v;
	items[j].plus = pack[i].plus;
	items[j].orig = 0;
	items[j].x = hx;
	items[j].y = hy;
	name_of(pack[i].t, pack[i].v, pack[i].plus, 1, n);
	say("You drop the ", n, ".");
	pack[i].eq = 0;
	pk_take(i);
	return 1;
}

/* a click: a step toward it */
static void click(int x, int y)
{
	int cx, cy, dx, dy;

	if (x < mx0 || y < my0)
		return;
	cx = vx + (x - mx0) / tw;
	cy = vy + (y - my0) / th;
	if (cx >= MW || cy >= MH)
		return;
	if (cx == hx && cy == hy) {
		if (map[hy][hx] == T_STAIRS)
			descend();
		else {
			msg[0] = 0;
			turn();
		}
		return;
	}
	dx = cx > hx ? 1 : cx < hx ? -1 : 0;
	dy = cy > hy ? 1 : cy < hy ? -1 : 0;
	if (dx && dy && !walkable(hx + dx, hy + dy) && !mon_at(hx + dx, hy + dy)) {
		/* (a corner in the way: along the longer of the two) */
		if (abs(cx - hx) >= abs(cy - hy))
			dy = 0;
		else
			dx = 0;
	}
	step_to(dx, dy);
}

static void draw_map(int all);

/* x: steps by itself until there's something to see to (a key stops it) */
static void explore_walk(void)
{
	struct nug_event e;
	int dx, dy, n = 0;

	if (dead || won)
		return;
	if (monster_in_view()) {
		say("Not with a monster in view.", NULL, NULL);
		return;
	}
	while (n++ < 300 && !dead && !won && explore_step(&dx, &dy)) {
		step_to(dx, dy);
		draw_map(0);
		if (monster_in_view() || hp * 3 < maxhp || map[hy][hx] == T_STAIRS)
			return;
		if (nug_event(&e, 60) > 0) {	/* (a key or a click: stop) */
			if (e.type == NUG_KEY || e.type == NUG_DOWN)
				return;
			if (e.type == NUG_MENU) {
				pending_menu = e.x;
				return;
			}
			if (e.type == NUG_EXPOSE)
				draw_map(1);
			if (e.type == NUG_CLOSED)
				exit(0);
		}
	}
	if (n == 1)
		say("Nothing more to explore here.", NULL, NULL);
}

/* (its sounds: one a walk) */
static void explore(void)
{
	walking = 1;
	walk_sounds = 0;
	explore_walk();
	walking = 0;
}


/* ---- the dialogs: the inventory, the character, About ---- */

/*
 * As the Mac's modal dialogs: a box over the map with a double border,
 * buttons with round corners (the default one ringed: Return), and play
 * waiting till it's closed. (Fills go to the screen at once, text through
 * the desktop after: so a row picked is drawn black, then its text white
 * -- never a fill over text.)
 */
enum { D_NONE, D_INV, D_CHAR, D_CLEAR };
enum { B_DONE = 1, B_USE, B_DROP };
static int dx, dy, dw, dh, rowh, sel, lx, ly, lw;
static struct btn { int x, y, w, h, act; } btns[3];
static int nbtn;

static void textc(int x, int y, const char *s, int white)
{
	nug_text(win, x, y, NUG_SYSTEM, white ? NUG_TEXT_WHITE : NUG_TEXT_BLACK, s, strlen(s));
}

static int tw_of(const char *s) { return nug_text_w(NUG_SYSTEM, s, strlen(s)); }

static void bold(int x, int y, const char *s)
{
	text(x, y, s);
	text(x + 1, y, s);
}

static void button(int x, int y, int w, const char *label, int act, int def)
{
	struct btn *b = &btns[nbtn++];
	int h = fh + 8;

	b->x = x, b->y = y, b->w = w, b->h = h, b->act = act;
	nug_fill(win, x - 4, y - 4, x + w + 4, y + h + 4, NUG_WHITE);
	nug_frame(win, x, y, x + w, y + h);
	nug_fill(win, x, y, x + 1, y + 1, NUG_WHITE);	/* (round corners) */
	nug_fill(win, x + w - 1, y, x + w, y + 1, NUG_WHITE);
	nug_fill(win, x, y + h - 1, x + 1, y + h, NUG_WHITE);
	nug_fill(win, x + w - 1, y + h - 1, x + w, y + h, NUG_WHITE);
	if (def) {
		nug_frame(win, x - 4, y - 3, x + w + 4, y + h + 3);
		nug_frame(win, x - 3, y - 2, x + w + 3, y + h + 2);
	}
	text(x + (w - tw_of(label)) / 2, y + 4, label);
}

static int button_at(int x, int y)
{
	int i;

	for (i = 0; i < nbtn; i++)
		if (x >= btns[i].x && x < btns[i].x + btns[i].w && y >= btns[i].y &&
		    y < btns[i].y + btns[i].h)
			return btns[i].act;
	return 0;
}

/* the box, its title, in the middle of the window */
static void dlg_box(const char *title)
{
	dx = (ww - dw) / 2;
	dy = (wh - dh) / 2;
	nug_fill(win, dx, dy, dx + dw, dy + dh, NUG_BLACK);
	nug_fill(win, dx + 1, dy + 1, dx + dw - 1, dy + dh - 1, NUG_WHITE);
	nug_fill(win, dx + 3, dy + 3, dx + dw - 3, dy + dh - 3, NUG_BLACK);
	nug_fill(win, dx + 5, dy + 5, dx + dw - 5, dy + dh - 5, NUG_WHITE);
	bold(dx + (dw - tw_of(title)) / 2, dy + 10, title);
	nbtn = 0;
}

/* a bar: v of m, w wide */
static void bar(int x, int y, int w, int v, int m)
{
	int f = m > 0 ? (w - 2) * (v < 0 ? 0 : v > m ? m : v) / m : 0;

	nug_frame(win, x, y, x + w, y + 7);
	nug_fill(win, x + 1, y + 1, x + 1 + f, y + 6, NUG_BLACK);
}

/* -- the inventory -- */

static void inv_row(int i)
{
	int y = ly + i * rowh, on = i == sel && i < npack;
	char n[40];

	nug_fill(win, lx, y, lx + lw, y + rowh, on ? NUG_BLACK : NUG_WHITE);
	if (i >= npack) {
		if (!i)
			textc(lx + 24, y + (rowh - fh) / 2, "Your pack is empty.", 0);
		return;
	}
	nug_bits(win, lx + 4, y + (rowh - TH) / 2, 16, TH, pic[item_pic(pack[i].t)],
		 on ? NUG_CLEAR : NUG_OR);
	pk_name(i, n);
	textc(lx + 24, y + (rowh - fh) / 2, n, on);
	if (pack[i].eq) {
		const char *st = pack[i].t == I_WEAPON ? "in hand" :
				 pack[i].t == I_RING ? "on finger" : "worn";

		textc(lx + lw - 6 - tw_of(st), y + (rowh - fh) / 2, st, on);
	}
}

/* what the thing picked does, and the hero's attack and defense now */
static void inv_detail(void)
{
	char s[60], *p;
	int y = ly + pack_max * rowh + 8, t = sel < npack ? pack[sel].t : I_NONE, m;
	static const char *const pd[] = { "Mends wounds.", "Attack +1, for good.",
					  "Health +5, for good, and mended.",
					  "Experience: to the next level." };
	static const char *const sd[] = { "Shows this level's map.", "Takes you elsewhere.",
					  "Your weapon +1.", "Your armor (or shield, or helm) +1." };
	static const char *const rd[] = { "Attack +2.", "Defense +2.",
					  "Wounds mend three times as fast." };

	nug_fill(win, dx + 8, y - 2, dx + dw - 8, y + fh + 2, NUG_WHITE);
	s[0] = 0;
	if (t == I_POTION)
		strcpy(s, pd[pack[sel].v]);
	else if (t == I_SCROLL)
		strcpy(s, sd[pack[sel].v]);
	else if (t == I_RING)
		strcpy(s, rd[pack[sel].v]);
	else if (t != I_NONE) {
		strcpy(s, t == I_WEAPON ? "Attack +" : "Defense +");
		num(s + strlen(s), gear_of(t, &m)[pack[sel].v].bonus + pack[sel].plus);
		strcat(s, ".");
	}
	textc(lx, y, s, 0);
	p = num(strcpy(s, "Attack ") + 7, att());
	num(strcpy(p, "   Defense ") + 11, def());
	textc(dx + dw - 14 - tw_of(s), y, s, 0);
}

static void inv_buttons(void)
{
	int bx = lx + lw + 18, bw = dx + dw - 14 - bx, by = ly + 4, t;
	const char *l = NULL;

	nug_fill(win, bx - 4, ly - 4, dx + dw - 6, ly + pack_max * rowh + 4, NUG_WHITE);
	nbtn = 0;
	if (sel < npack) {
		t = pack[sel].t;
		l = t == I_POTION ? "Drink" : t == I_SCROLL ? "Read" :
		    t == I_WEAPON ? (pack[sel].eq ? "Put Away" : "Wield") :
		    pack[sel].eq ? "Take Off" : t == I_RING ? "Put On" : "Wear";
		button(bx, by, bw, l, B_USE, 1);
		button(bx, by + fh + 16, bw, "Drop", B_DROP, 0);
	}
	button(bx, ly + pack_max * rowh - fh - 8, bw, "Done", B_DONE, !l);
}

static void inv_draw(void)
{
	int i;

	dlg_box("Inventory");
	nug_frame(win, lx - 1, ly - 1, lx + lw + 1, ly + pack_max * rowh + 1);
	for (i = 0; i < pack_max; i++)
		inv_row(i);
	inv_buttons();
	inv_detail();
}

/* -- the character -- */

static void line(int x, int y, const char *a, long v, const char *b, long w)
{
	char s[60], *p = strcpy(s, a) + strlen(a);

	p = num(p, v);
	if (b)
		num(strcpy(p, b) + strlen(b), w);
	text(x, y, s);
}

static void char_draw(void)
{
	static const char *const sorts[] = { "Weapon", "Armor", "Shield", "Helm", "Ring" };
	int lh = fh + 5, x, y, x2, i, j;
	char s[60];

	dlg_box("Character");		/* (where it is: dx, dy, from here on) */
	x = dx + 60, y = dy + fh + 22, x2 = dx + dw / 2 + 20;
	nug_bits(win, dx + 16, y, 32, QA_MH, big[P_HERO], NUG_OR);
	line(x, y, "Level ", lvl, NULL, 0);
	line(x, y + lh, "Experience ", xp, " of ", next_xp());
	bar(x, y + 2 * lh, 110, xp - (lvl - 1) * (lvl - 1) * 10,
	    next_xp() - (lvl - 1) * (lvl - 1) * 10);
	line(x, y + 2 * lh + 10, "Health ", hp > 0 ? hp : 0, " of ", maxhp);
	bar(x, y + 3 * lh + 10, 110, hp, maxhp);
	line(x, y + 3 * lh + 20, "Attack ", att(), NULL, 0);
	line(x, y + 4 * lh + 20, "Defense ", def(), NULL, 0);
	if (might)
		line(x, y + 5 * lh + 20, "Strength +", might, NULL, 0);
	for (i = 0; i < 5; i++) {
		text(x2, y + i * lh, sorts[i]);
		j = worn(I_WEAPON + i);
		if (j >= 0)
			pk_name(j, s);
		else
			strcpy(s, "none");
		text(x2 + 52, y + i * lh, s);
	}
	y = dy + dh - fh - 22;
	line(dx + 16, y, "Depth ", depth, ", deepest ", deepest);
	line(dx + 16, y + lh, "Gold ", gold, NULL, 0);
	line(dx + 110, y + lh, "Turns ", turns, NULL, 0);
	line(dx + 210, y + lh, "Slain ", kills, NULL, 0);
	button(dx + dw - 90, dy + dh - fh - 22, 70, "OK", B_DONE, 1);
}

/* -- the level cleared: how much of it, the bonuses for all of it -- */

static int cl_pct[3], cl_bxp[3], cl_bgold[3], cl_xp, cl_gold;

static int pct(int a, int b) { return b <= 0 ? 100 : a >= b ? 100 : a * 100 / b; }

/* the level's counts made percentages, a bonus for each at 100% (the
 * deeper, the more); the bonuses given */
static void clear_stats(void)
{
	int x, y, all = 0, seen_n = 0, i;

	for (y = 0; y < MH; y++)
		for (x = 0; x < MW; x++)
			if (map[y][x] != T_ROCK) {
				all++;
				seen_n += seen[y][x];	/* (a scroll of mapping: all of it) */
			}
	cl_pct[0] = pct(seen_n, all);
	cl_pct[1] = pct(lv_kills, lv_mons);
	cl_pct[2] = pct(lv_found, lv_items);
	cl_xp = xp - lv_xp0;
	cl_gold = gold - lv_gold0;
	for (i = 0; i < 3; i++) {
		cl_bxp[i] = cl_pct[i] == 100 ? 5 * depth : 0;
		cl_bgold[i] = cl_pct[i] == 100 ? 10 * depth : 0;
		gold += cl_bgold[i];
	}
	gain(cl_bxp[0] + cl_bxp[1] + cl_bxp[2]);
}

static void clear_draw(void)
{
	static const char *const what[3] = { "Floor explored", "Enemies defeated", "Items found" };
	int lh = fh + 6, y, x, i, bx_, b;
	char s[60], *p;

	num(strcpy(s, "Level ") + 6, depth);
	strcat(s, " Cleared");
	dlg_box(s);			/* (where it is: dx, dy, from here on) */
	y = dy + fh + 24, x = dx + 18, bx_ = dx + 140;
	for (i = 0; i < 3; i++, y += lh) {
		text(x, y, what[i]);
		bar(bx_, y + (fh - 7) / 2, 100, cl_pct[i], 100);
		p = num(s, cl_pct[i]);
		strcpy(p, "%");
		text(bx_ + 108, y, s);
		if (cl_bxp[i]) {
			p = num(strcpy(s, "Bonus! +") + 8, cl_bxp[i]);
			p = num(strcpy(p, " exp, +") + 7, cl_bgold[i]);
			strcpy(p, " gold");
			bold(bx_ + 146, y, s);
		}
	}
	y += 8;
	p = num(strcpy(s, "On this floor: ") + 15, cl_xp);
	p = num(strcpy(p, " experience, ") + 13, cl_gold);
	strcpy(p, " gold.");
	text(x, y, s);
	b = cl_bxp[0] + cl_bxp[1] + cl_bxp[2];
	if (b) {
		p = num(strcpy(s, "Bonuses: ") + 9, b);
		p = num(strcpy(p, " experience, ") + 13, cl_bgold[0] + cl_bgold[1] + cl_bgold[2]);
		strcpy(p, " gold.");
	} else
		strcpy(s, "Bonuses for 100% completion.");
	text(x, y + lh, s);
	button(dx + dw - 120, dy + dh - fh - 22, 100, "Continue", B_DONE, 1);
}

static void dlg_draw(void)
{
	if (dlg == D_INV)
		inv_draw();
	else if (dlg == D_CHAR)
		char_draw();
	else if (dlg == D_CLEAR)
		clear_draw();
}

static void dlg_open(int d, int at)
{
	int lh = fh + 5;

	dlg = d;
	dw = ww - 16 < 460 ? ww - 16 : 460;
	if (d == D_INV) {
		sel = at;
		dh = (fh + 22) + pack_max * rowh + fh + 22;
		dx = (ww - dw) / 2;
		dy = (wh - dh) / 2;
		lx = dx + 14;
		ly = dy + fh + 20;
		lw = dw - 14 - 130;
	} else if (d == D_CHAR)
		dh = fh + 22 + 6 * lh + 30 + 2 * lh + fh + 16;
	else
		dh = fh + 24 + 5 * (fh + 6) + 8 + fh + 30;
	if (dh > wh - 4)
		dh = wh - 4;
	dlg_draw();
}

/* closed: only what was under it drawn again (its cells; the whole window
 * if it reached past the map) */
static void dlg_close(void)
{
	int x, y, fx0 = mx0 - 1, fy0 = my0 - 1, fx1 = mx0 + vw * tw + 1, fy1 = my0 + vh * th + 1;

	if (dlg == D_CLEAR) {		/* (Continue: down the stairs) */
		dlg = D_NONE;
		go_down();
		return;
	}
	dlg = D_NONE;
	if (dx < fx0 || dy < fy0 || dx + dw > fx1 || dy + dh > fy1) {
		draw_all();
		return;
	}
	nug_fill(win, dx, dy, dx + dw, dy + dh, NUG_BLACK);	/* (the map's frame) */
	for (y = vy; y < vy + vh; y++)
		for (x = vx; x < vx + vw; x++) {
			int cx = mx0 + (x - vx) * tw, cy = my0 + (y - vy) * th;

			if (cx < dx + dw && cx + tw > dx && cy < dy + dh && cy + th > dy)
				shown[y][x] = -1;
		}
	draw_map(0);
}

static int dlg_open_clear(void)
{
	clear_stats();
	dlg_open(D_CLEAR, 0);
	draw_text_lines(0);
	return 0;
}

/* the first of the pack's things of sort t, or -1 */
static int first_of(int t)
{
	int i;

	for (i = 0; i < npack; i++)
		if (pack[i].t == t)
			return i;
	return -1;
}

static void inv_pick(int i)
{
	int old = sel;

	if (i < 0 || i >= npack || i == sel)
		return;
	sel = i;
	inv_row(old);
	inv_row(sel);
	inv_buttons();
	inv_detail();
}

static void inv_act(int a)
{
	int i;

	if (a == B_DONE) {
		dlg_close();
		return;
	}
	if (sel >= npack || dead || won) {
		SFX(s_no);
		return;
	}
	if (a == B_USE && pack[sel].t <= I_SCROLL) {	/* (a turn: back to the map) */
		use_item(sel);
		dlg_close();
		return;
	}
	if (a == B_USE)
		equip(sel);
	else if (!drop(sel)) {
		SFX(s_no);
		return;
	}
	if (sel >= npack && sel)
		sel = npack - 1;
	for (i = 0; i < pack_max; i++)
		inv_row(i);
	inv_buttons();
	inv_detail();
	draw_text_lines(0);
}

static void dlg_event(struct nug_event *e)
{
	int i, a;

	if (e->type == NUG_DOWN) {
		if ((a = button_at(e->x, e->y))) {
			if (dlg == D_INV)
				inv_act(a);
			else
				dlg_close();
			return;
		}
		if (dlg == D_INV && e->x >= lx && e->x < lx + lw && e->y >= ly &&
		    e->y < ly + pack_max * rowh) {
			i = (e->y - ly) / rowh;
			inv_pick(i);
			if (e->clicks == 2 && i == sel && i < npack)
				inv_act(B_USE);
			return;
		}
		if (e->x < dx || e->y < dy || e->x >= dx + dw || e->y >= dy + dh)
			SFX(s_no);	/* (outside the dialog: a soft no) */
		return;
	}
	if (e->type != NUG_KEY)
		return;
	for (i = 0; i < e->n && dlg; i++) {
		char k = e->key[i];

		if (k == 033 && i + 2 < e->n && e->key[i + 1] == '[') {
			k = e->key[i + 2] == 'A' ? 'k' : e->key[i + 2] == 'B' ? 'j' : 0;
			i += 2;
		}
		if (dlg != D_INV) {
			if (k == '\r' || k == '\n' || k == 033 || k == ' ' ||
			    (dlg != D_CLEAR && (k == 'c' || k == 'i')))
				dlg_close();
			continue;
		}
		switch (k) {
		case 'k': case 'w': case '8': inv_pick(sel - 1); break;
		case 'j': case 's': case '2': inv_pick(sel + 1); break;
		case '\r': case '\n': inv_act(sel < npack ? B_USE : B_DONE); break;
		case 'd': inv_act(B_DROP); break;
		case 033: case 'i': case ' ': inv_act(B_DONE); break;
		}
	}
}

/* -- the menus: File's New Game and About, and the Hero menu -- */

enum { M_NEW = 1, M_INV, M_CHAR, M_DRINK, M_READ, M_REST, M_EXPLORE, M_DOWN };

static void menus_make(void)
{
	int h;

	nug_item(NUG_FILE, "New Game", M_NEW, 'N');
	nug_item(NUG_FILE, "-", 0, 0);
	h = nug_menu("Hero");
	nug_item(h, "Inventory...", M_INV, 'I');
	nug_item(h, "Character...", M_CHAR, 'L');
	nug_item(h, "-", 0, 0);
	nug_item(h, "Drink a Potion...", M_DRINK, 0);
	nug_item(h, "Read a Scroll...", M_READ, 0);
	nug_item(h, "-", 0, 0);
	nug_item(h, "Rest", M_REST, 0);
	nug_item(h, "Explore", M_EXPLORE, 'E');
	nug_item(h, "Go Down the Stairs", M_DOWN, 'D');
	/* (the Help menu: a quick guide, in a window the SDK keeps) */
	nug_help("LisaQuest",
		 "LisaQuest\n"
		 "Find the Golden Twiggy, ten levels down; a dragon keeps it.\n"
		 "Walk into a monster to fight it. What you walk over goes in\n"
		 "your pack; the first weapon, armor, shield, helm or ring of\n"
		 "its kind is put on at once. Each move is a turn.\n"
		 "Leaving a floor shows how much of it you explored, and the\n"
		 "enemies and items you found: all of any one earns a bonus.\n"
		 "\n"
		 "Move with the arrows, W A S D, h j k l, or the number pad\n"
		 "(y u b n or 7 9 1 3 go diagonally); a click steps toward it.\n"
		 "Space or . rests a turn; Return/Enter takes the stairs down.\n"
		 "x explores by itself until a monster comes into view.\n"
		 "\n"
		 "i  your inventory: wield, wear, drink, read, drop.\n"
		 "c  your character: level, experience, health and gear.\n"
		 "q  drinks a potion, r reads a scroll. N starts a new game.");
}

/* (before each wait: what can be done now) */
static void menus_now(void)
{
	int play = !dlg && !dead && !won;

	nug_item_enable(M_DRINK, play && first_of(I_POTION) >= 0);
	nug_item_enable(M_READ, play && first_of(I_SCROLL) >= 0);
	nug_item_enable(M_REST, play);
	nug_item_enable(M_EXPLORE, play);
	nug_item_enable(M_DOWN, play && map[hy][hx] == T_STAIRS);
}


static void rest(void)
{
	if (!dead && !won) {
		msg[0] = 0;
		turn();
	}
}

/* q, r: the inventory at the first potion (scroll) */
static void inv_at(int t, const char *none)
{
	int i = first_of(t);

	if (i < 0)
		say(none, NULL, NULL);
	else
		dlg_open(D_INV, i);
}

static void menu_chosen(int id)
{
	if (dlg && id != M_NEW && id != M_INV && id != M_CHAR)
		return;
	if (dlg && id != M_NEW)
		dlg_close();
	switch (id) {
	case M_NEW:
		dlg = D_NONE;
		new_game();
		memset(shown, -1, sizeof(shown));
		draw_all();
		break;
	case M_INV: dlg_open(D_INV, 0); break;
	case M_CHAR: dlg_open(D_CHAR, 0); break;
	case M_DRINK: inv_at(I_POTION, "You have no potions."); break;
	case M_READ: inv_at(I_SCROLL, "You have no scrolls."); break;
	case M_REST: rest(); break;
	case M_EXPLORE: explore(); break;
	case M_DOWN: descend(); break;
	}
	if (!dlg)
		draw_map(0);
}

int main(void)
{
	struct nug_event e;
	int i;

	if (nug_init() < 0)
		return 1;
	/* (the application menu's About) */
	nug_about("LisaQuest\n"
		  "A dungeon crawl: find the Golden Twiggy,\n"
		  "ten levels down. Part of Nugget Linux.\n"
		  "\n"
		  "Tiles: \"Tileset 1bit Color\", Clint Bellanger (CC-BY 3.0).\n"
		  "Characters: the Doomsphere character set (CC0).");
	fh = nug_font_h(NUG_SYSTEM);
	/* (the pictures are the Lisa's, for its tall pixels: 32 x 22 cells,
	 * the view of the map moving with the hero) */
	/* (the Plus's 512: more room beside it, the window's place and edge) */
	vw = (nug_screen_w - (nug_screen_w < 600 ? 64 : 40)) / tw;
	vh = (nug_screen_h - 60 - 2 * (fh + 8)) / th;
	if (vw > MW)
		vw = MW;
	if (vh > MH)
		vh = MH;
	mx0 = 8;
	my0 = fh + 8;
	ww = mx0 + vw * tw + 8;
	wh = my0 + vh * th + fh + 9;
	make_pics();
	rowh = (fh > TH ? fh : TH) + 3;	/* (the inventory's rows: as many as fit) */
	while (pack_max > 6 && 2 * fh + 44 + pack_max * rowh > wh - 4)
		pack_max--;
	srand(time(NULL) ^ getpid());
	new_game();
	memset(shown, -1, sizeof(shown));
	menus_make();
	if ((win = nug_window(ww, wh, NUG_REDRAWS | NUG_DIRECT, "LisaQuest")) < 0)
		return 1;
	for (;;) {
		int acted = 0;

		menus_now();
		if (pending_menu) {
			e.type = NUG_MENU;
			e.x = pending_menu;
			pending_menu = 0;
		} else if (nug_event(&e, -1) < 0)
			break;
		if (e.type == NUG_EXPOSE) {
			nug_clip(win, e.x, e.y, e.x1, e.y1);
			draw_all();
			nug_clip_off();
			continue;
		}
		if (e.type == NUG_CLOSED)
			return 0;
		if (e.type == NUG_MENU) {
			menu_chosen(e.x);
			continue;
		}
		if (dlg) {
			dlg_event(&e);
			continue;
		}
		switch (e.type) {
		case NUG_DOWN:
			click(e.x, e.y);
			acted = 1;
			break;
		case NUG_KEY:
			for (i = 0; i < e.n && !dlg; i++) {
				char k = e.key[i];

				acted = 1;
				if (k == 033 && i + 2 < e.n && e.key[i + 1] == '[') {
					k = e.key[i + 2];
					i += 2;
					step_to(k == 'C' ? 1 : k == 'D' ? -1 : 0, k == 'B' ? 1 : k == 'A' ? -1 : 0);
					continue;
				}
				switch (k) {
				case 'h': case 'a': case '4': step_to(-1, 0); break;
				case 'l': case 'd': case '6': step_to(1, 0); break;
				case 'k': case 'w': case '8': step_to(0, -1); break;
				case 'j': case 's': case '2': step_to(0, 1); break;
				case 'y': case '7': step_to(-1, -1); break;
				case 'u': case '9': step_to(1, -1); break;
				case 'b': case '1': step_to(-1, 1); break;
				case 'n': case '3': step_to(1, 1); break;
				case '.': case ' ': case '5': rest(); break;
				case '>': case '\r': case '\n': descend(); break;
				case 'x': explore(); break;
				case 'i': dlg_open(D_INV, 0); break;
				case 'c': dlg_open(D_CHAR, 0); break;
				case 'q':
					if (!dead && !won)
						inv_at(I_POTION, "You have no potions.");
					break;
				case 'r':
					if (!dead && !won)
						inv_at(I_SCROLL, "You have no scrolls.");
					break;
				case 'N': menu_chosen(M_NEW); break;
				}
			}
			break;
		}
		if (acted && !dlg)
			draw_map(0);
	}
	return 0;
}
