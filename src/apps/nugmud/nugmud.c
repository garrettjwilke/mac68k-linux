/*
 * NugMUD: a MUD client for the Nugget Linux desktop (the SDK's, nugapp.h).
 *
 * The window: a status line (the world, the room you're in), what the MUD
 * says with its scroll bar, and a line to type in, the size box at its end.
 * Text is drawn by NugMUD itself, in a font that comes with it (four sizes,
 * from Linux's and X's fonts), a line at a time as one bitmap: bold,
 * underlined and inverse as the MUD asks (ANSI), black on white or white on
 * black.
 *
 * Telnet: the MUD's echo off for passwords, the window's size (NAWS), the
 * terminal type, prompts (GA, EOR), and GMCP and MSDP for where you are.
 *
 * The map (a window of its own): each room you walk into, placed by the
 * way you went, its exits; the room numbers and exits the MUD sends (GMCP's
 * Room.Info, MSDP's ROOM), or else the room's name and its "Exits:" line
 * read from the text. A click on a room walks you there. Each world's map
 * is kept on the apps disk.
 *
 * Also: worlds (ten, a name and password sent when asked), aliases
 * ("k $1" -> "kill $1"), triggers (a line that has some text: something
 * sent, the line bold, a beep, or the line hidden), speedwalks (".3n2e"),
 * the commands typed (Up, Down), and a log of the session onto the apps
 * disk (NugMUD Logs).
 */
#define _GNU_SOURCE		/* (strcasestr) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "nugapp.h"
#include "font6x10.h"
#include "font6x13.h"
#include "font7x14.h"
#include "font8x16.h"

#define MX	8		/* the left margin (on a byte: each row a straight copy) */
#define SBW	16		/* a scroll bar's width */
#define MAXC	120		/* cells across, the most */
#define MAXL	500		/* lines kept */
#define LMAX	1000		/* a line's characters, the most */
#define MAXR	64		/* a line's rows, the most */
#define INMAX	250
#define NHIST	40
#define NWORLD	10
#define NALIAS	30
#define NTRIG	30
#define MAXROOMS 1000
#define NDIR	10
#define MINW	260
#define MINH	120


static long long now_ms(void)
{
	struct timeval tv;

	gettimeofday(&tv, NULL);
	return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

/* ---- the fonts: printable ASCII, a byte a row (the leftmost pixel its top bit) ---- */

static const struct font {
	const unsigned char *g;
	int w, h;
	const char *name;
} fonts[] = {
	{ font6x10, 6, 10, "Small (6 x 10)" },
	{ font6x13, 6, 13, "Medium (6 x 13)" },
	{ font7x14, 7, 14, "Large (7 x 14)" },
	{ font8x16, 8, 16, "Larger (8 x 16)" },
};
#define NFONT	4

static int FW = 6, FH = 13;		/* the font's */
static int MFW = 6, MFH = 13, SFH = 12;	/* the desktop's fixed font's; its system font's */

/* ---- settings ---- */

struct world { char name[24], host[64], port[6], user[24], pass[40]; };
struct alias { char name[16], cmd[160]; };
struct trig { char pat[64], cmd[120]; int bold, beep, gag; };

static struct cfg {
	int font, dark, colors, echo, mapwin, start;
	struct world w[NWORLD];
	struct alias a[NALIAS];
	struct trig t[NTRIG];
} cfg, ed;

static const struct world def_world[] = {
	{ "Aardwolf", "aardmud.org", "4000", "", "" },
	{ "Discworld", "discworld.atuin.net", "4242", "", "" },
	{ "Achaea", "achaea.com", "23", "", "" },
	{ "Alter Aeon", "alteraeon.com", "3000", "", "" },
	{ "BatMUD", "batmud.bat.org", "23", "", "" },
};

static char last_world[80], custom[80];
static int pref_w, pref_h, map_w, map_h;

/* ---- the text: lines kept, and the one coming in ---- */

enum { A_BOLD = 1, A_INV = 2, A_UL = 4, A_COLOR = 8 };

struct line {
	char *t;
	unsigned char *a;	/* (NULL: plain) */
	short n, nr, nw;	/* characters; rows at nw across */
};
static struct line lines[MAXL];
static int nlines, lhead;

static struct { char t[LMAX + 1]; unsigned char a[LMAX]; int n; } ol;	/* the open line */
static int ol_rows;			/* (its rows as last counted) */
static int pw_mode;

/*
 * What's typed masked: the MUD echoes (WILL ECHO) and the prompt asks for a
 * password. (WILL ECHO alone masked everything in a MUD that echoes all a
 * session -- the commands typed were all stars.)
 */
static int pw_now(void)
{
	if (!pw_mode || !ol.n)
		return 0;
	ol.t[ol.n] = 0;
	return strcasestr(ol.t, "pass") != NULL;
}
static unsigned char attr;		/* ANSI's, now */
static int after_prompt;		/* (a prompt's ended, or a command's sent: what comes, a line of its own) */
static int is_prompt;			/* (the line ending is a prompt: no room's name) */

/* ---- the window ---- */

static int win = -1, W, H, cols, rows, oy0, iny, sbx;
static int sb, pend, tail, full, thumb = -2, sdirty;
static char in[INMAX + 1];
static struct nf inf;			/* the line typed (nugfield.h) */
static char shown[MAXC];		/* the input row as drawn, */
static unsigned char shinv[MAXC];	/* (its cells inverted) */
static int ishown, idrag;		/* (idrag: selecting in it, the button down) */
static char hist[NHIST][INMAX + 1];
static int nhist, hpos;

/* ---- the connection ---- */

static int sock = -1, state;	/* 0 none, 1 connecting, 2 on */
static int looking, port_to, tries;
static unsigned short dns_id;
static long long conn_t0;
static char host[64], wname[32];
static int wslot = -1;			/* the world's slot (its map), -1 none */
static struct world conn;
static int login_step;
static long long login_t0;

/* ---- the map ---- */

struct room {
	long vnum;
	short x, y, z;
	unsigned short exits;	/* (a bit a direction) */
	short link[NDIR];	/* the room that way: index + 1, 0 not known */
	long exv[NDIR];		/* (its number, from the MUD) */
	char name[32];
};
static struct room *rooms;
static int nrooms, crooms, here = -1, map_dirty;
static int room_data;		/* the MUD sends rooms (GMCP, MSDP): the text isn't read */
static char area[32];
static int mwin = -1, mW, mH;
static unsigned short *mbm;	/* the map's picture */

static const char *const dname[NDIR] = { "north", "northeast", "east", "southeast", "south",
					 "southwest", "west", "northwest", "up", "down" };
static const char *const dshort[NDIR] = { "n", "ne", "e", "se", "s", "sw", "w", "nw", "u", "d" };
static const signed char ddx[NDIR] = { 0, 1, 1, 1, 0, -1, -1, -1, 0, 0 };
static const signed char ddy[NDIR] = { -1, -1, 0, 1, 1, 1, 0, -1, 0, 0 };
static const signed char ddz[NDIR] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, -1 };

static int opp(int d) { return d < 8 ? (d + 4) % 8 : d == 8 ? 9 : 8; }

/* a direction's word ("n", "north"): which, or -1 */
static int dir_of(const char *s, int n)
{
	int d;

	for (d = 0; d < NDIR; d++)
		if (((int)strlen(dshort[d]) == n && !strncasecmp(s, dshort[d], n)) ||
		    ((int)strlen(dname[d]) == n && !strncasecmp(s, dname[d], n)))
			return d;
	return -1;
}

/* the ways walked, not yet seen arrived */
static struct { signed char d; long long t; } moves[32];
static int nmoves;

static void move_sent(int d)
{
	if (nmoves == 32)
		memmove(moves, moves + 1, --nmoves * sizeof(moves[0]));
	moves[nmoves].d = d;
	moves[nmoves++].t = now_ms();
}

/* the next way walked (-1: none), the stale dropped */
static int move_next(void)
{
	int d;

	while (nmoves && now_ms() - moves[0].t > 30000)
		memmove(moves, moves + 1, --nmoves * sizeof(moves[0]));
	if (!nmoves)
		return -1;
	d = moves[0].d;
	memmove(moves, moves + 1, --nmoves * sizeof(moves[0]));
	return d;
}

/* ---- the log ---- */

#define LOG_TMP		"/tmp/.nugmud.log"
static int log_fd = -1;
static long log_len;

static void send_cmd(const char *s, int echo);
static void map_draw(void);
static void status_now(void) { sdirty = 1; }

/* ==== drawing: cells of the font, as a bitmap ==== */

static unsigned short bm[(MAXC * 8 / 16 + 2) * 16];

/*
 * n cells of t (attributes a, NULL: plain) at x, y; the caret's cell
 * inverted. (A pointer down the rows, no multiplying: on the 68000 an int
 * multiply is a library call, and it was one for each row of each glyph --
 * 65 ms a line.)
 */
/*
 * The font's glyphs made ready to draw: each glyph's rows shifted to each
 * of the 8 bit places in a byte, as the 2 bytes they cover, plain and bold
 * -- drawing a character is then two ORs a row. (Shifted as drawn, by as
 * many as 15 bits, a 68000 shift costing 2 cycles a bit, half of NugMUD's
 * time in a burst of text was this.) [bold][phase][glyph][row][2]
 */
static unsigned char *gtab;
static int gtab_font = -1, gstride;	/* (a glyph's bytes) */
static unsigned char cellm[8][2];	/* a cell's mask, at each place */
static int phoff[16], goff[95];		/* (offsets, not multiplied as drawn) */

static int gtab_make(void)
{
	const struct font *F = &fonts[cfg.font];
	int bold, ph, g, r;
	unsigned char *o;

	gstride = F->h * 2;
	o = realloc(gtab, 2 * 8 * 95 * gstride);
	if (!o)
		return -1;
	gtab = o;
	for (bold = 0; bold < 2; bold++)
		for (ph = 0; ph < 8; ph++)
			for (g = 0; g < 95; g++)
				for (r = 0; r < F->h; r++) {
					unsigned v = F->g[g * F->h + r] << 8;

					if (bold)
						v |= v >> 1;
					v >>= ph;
					*o++ = v >> 8;
					*o++ = v;
				}
	for (ph = 0; ph < 8; ph++) {
		unsigned v = ((0xffffu << (16 - F->w)) & 0xffff) >> ph;

		cellm[ph][0] = v >> 8;
		cellm[ph][1] = v;
	}
	for (ph = 0; ph < 16; ph++)	/* (bold's: 8 on) */
		phoff[ph] = ph * 95 * gstride;
	for (g = 0; g < 95; g++)
		goff[g] = g * gstride;
	gtab_font = cfg.font;
	return 0;
}

static void render_cells(unsigned short *bmw, const char *t, const unsigned char *a, int n, int caret)
{
	unsigned char *bm = (unsigned char *)bmw;	/* (big-endian: a word's bytes in order) */
	int stride = ((n * FW + 15) >> 4) * 2, i, r, px, total = stride * FH;
	int fh = FH;

	memset(bm, 0, total);
	if (gtab_font != cfg.font && gtab_make() < 0)
		return;
	for (i = 0, px = 0; i < n; i++, px += FW) {
		unsigned char c = t[i], at = a ? a[i] : 0;
		int inv = !!(at & A_INV) != (i == caret), ph = px & 7, last = (px >> 3) + 1 >= stride;
		unsigned char *q = bm + (px >> 3);

		if (c > 32 && c < 127) {
			int bold = (at & A_BOLD) || ((at & A_COLOR) && cfg.colors);
			const unsigned char *g = gtab + phoff[ph + (bold ? 8 : 0)] + goff[c - 32];

			if (last)
				for (r = fh; r; r--, g += 2, q += stride)
					q[0] |= g[0];
			else
				for (r = fh; r; r--, g += 2, q += stride) {
					q[0] |= g[0];
					q[1] |= g[1];
				}
			q = bm + (px >> 3);
		}
		if (at & A_UL) {
			unsigned char *u = q + (fh - 1) * stride;

			u[0] |= cellm[ph][0];
			if (!last)
				u[1] |= cellm[ph][1];
		}
		if (inv)
			for (r = fh; r; r--, q += stride) {
				q[0] ^= cellm[ph][0];
				if (!last)
					q[1] ^= cellm[ph][1];
			}
	}
	if (cfg.dark) {		/* (a long at a time: rows are whole words, so even) */
		unsigned long *l = (unsigned long *)bm;

		for (i = total >> 2; i; i--, l++)
			*l = ~*l;
		if (total & 2)
			*(unsigned short *)l = ~*(unsigned short *)l;
	}
}

static void draw_cells(int w, int x, int y, const char *t, const unsigned char *a, int n, int caret)
{
	if (n <= 0 || w < 0)
		return;
	render_cells(bm, t, a, n, caret);
	nug_bits(w, x, y, n * FW, FH, bm, NUG_COPY);
}

/* the desktop's fixed font, whole cells (the status line) */
static void mcells(int w, int x, int y, const char *s, int n, int inv)
{
	if (w >= 0 && n > 0)
		nug_text(w, x, y, NUG_MONO, inv ? NUG_CELLS_INVERSE : NUG_CELLS, s, n);
}

static void stext(int w, int x, int y, const char *s)
{
	nug_text(w, x, y, NUG_SYSTEM, NUG_TEXT_BLACK, s, strlen(s));
}

/* ---- scroll bars and the size box (as NugIRC's) ---- */

static void bar_frame(int w, int x, int y0, int y1)
{
	int i;

	nug_fill(w, x, y0, x + SBW, y1, NUG_WHITE);
	nug_fill(w, x, y0, x + 1, y1, NUG_BLACK);
	nug_fill(w, x, y0 + SBW - 1, x + SBW, y0 + SBW, NUG_BLACK);
	nug_fill(w, x, y1 - SBW, x + SBW, y1 - SBW + 1, NUG_BLACK);
	for (i = 0; i < 5; i++) {
		nug_fill(w, x + 8 - i, y0 + 4 + i, x + 9 + i, y0 + 5 + i, NUG_BLACK);
		nug_fill(w, x + 8 - i, y1 - 5 - i, x + 9 + i, y1 - 4 - i, NUG_BLACK);
	}
}

static int bar_thumb(int y0, int y1, int pos, int max)
{
	int track = y1 - y0 - 2 * SBW;

	if (max <= 0 || track < SBW)
		return -1;
	if (pos > max)
		pos = max;
	if (pos < 0)
		pos = 0;
	return y0 + SBW + (int)((long)(track - SBW) * pos / max);
}

static void bar_track(int w, int x, int y0, int y1, int ty)
{
	if (y1 - y0 < 2 * SBW)
		return;
	nug_fill(w, x + 1, y0 + SBW, x + SBW, y1 - SBW, ty < 0 ? NUG_WHITE : NUG_GRAY);
	if (ty >= 0) {
		nug_fill(w, x + 1, ty, x + SBW, ty + SBW, NUG_WHITE);
		nug_frame(w, x, ty, x + SBW, ty + SBW);
	}
}

enum { H_NONE, H_UP, H_DN, H_PUP, H_PDN, H_THUMB };

static int bar_hit(int y, int y0, int y1, int ty)
{
	if (y < y0 + SBW)
		return H_UP;
	if (y >= y1 - SBW)
		return H_DN;
	if (ty < 0)
		return H_NONE;
	return y < ty ? H_PUP : y >= ty + SBW ? H_PDN : H_THUMB;
}

static void grow_box(int w, int W_, int H_, int y0)
{
	int gx = W_ - SBW, sy = y0 + (H_ - y0 - 9) / 2 - 1;

	nug_fill(w, gx, y0, W_, H_, NUG_WHITE);
	nug_fill(w, gx, y0, gx + 1, H_, NUG_BLACK);
	nug_frame(w, gx + 6, sy + 3, gx + 13, sy + 9);
	nug_frame(w, gx + 4, sy + 1, gx + 9, sy + 6);
}

/* ==== the text's rows ==== */

/* where each row of s (n long) starts at w across: how many rows */
static int breaks(const char *s, int n, int w, short *st)
{
	int a = 0, k = 1, j;

	st[0] = 0;
	while (n - a > w && k < MAXR) {
		for (j = a + w; j > a && s[j] != ' '; j--)
			;
		a = j > a ? j + 1 : a + w;
		st[k++] = a;
	}
	return k;
}

static struct line *line_at(int i) { return &lines[(lhead + i) % MAXL]; }

static int lrows(struct line *L)
{
	short st[MAXR];

	if (L->nw != cols) {
		L->nr = breaks(L->t, L->n, cols, st);
		L->nw = cols;
	}
	return L->nr;
}

static int open_rows(void)
{
	short st[MAXR];

	return ol.n ? breaks(ol.t, ol.n, cols, st) : 0;
}

static int ltotal;		/* the kept lines' rows, all of them (kept up to date) */

static void total_again(void)
{
	int i;

	ltotal = 0;
	for (i = 0; i < nlines; i++)
		ltotal += lrows(line_at(i));
}

static int total_rows(void) { return ltotal + open_rows(); }

/* row j of a line (t, a, n), drawn as row r of the window */
/*
 * The rows being drawn, rendered here first and then sent together, right
 * behind the scroll before them: sent as each was rendered (some 9 ms a
 * row), the desktop showed the scroll before its rows came.
 */
static unsigned short *tb;
static int tb_size, tb_r0;

static void draw_row(int r, const char *t, const unsigned char *a, int n, int j)
{
	char rt[MAXC];
	unsigned char ra[MAXC];
	short st[MAXR];
	int k, s, e;

	memset(rt, ' ', cols);
	memset(ra, 0, cols);
	if (t) {
		k = breaks(t, n, cols, st);
		s = st[j];
		e = j + 1 < k ? st[j + 1] : n;
		if (e - s > cols)
			e = s + cols;
		memcpy(rt, t + s, e - s);
		if (a)
			memcpy(ra, a + s, e - s);
	}
	render_cells(tb + (r - tb_r0) * ((cols * FW + 15) >> 4) * FH, rt, ra, cols, -1);
}

/* rows r0 to r1 - 1 of the window (0 the top) */
static void text_rows(int r0, int r1)
{
	int kt = sb + rows - 1 - r0, kb = sb + rows - r1;	/* (rows up from the bottom) */
	int i, j, k, acc = 0, nr, need = ((cols * FW + 15) >> 4) * FH * (r1 - r0) * 2;

	if (r1 <= r0 || win < 0)
		return;
	if (need > tb_size) {
		free(tb);
		tb = malloc(need);
		tb_size = tb ? need : 0;
		if (!tb)
			return;
	}
	tb_r0 = r0;
	nr = open_rows();
	for (j = 0; j < nr; j++) {		/* the open line, the last */
		k = nr - 1 - j;
		if (k >= kb && k <= kt)
			draw_row(sb + rows - 1 - k, ol.t, ol.a, ol.n, j);
	}
	acc = nr;
	for (i = nlines - 1; i >= 0 && acc <= kt; i--) {
		struct line *L = line_at(i);

		nr = lrows(L);
		for (j = 0; j < nr; j++) {
			k = acc + nr - 1 - j;
			if (k >= kb && k <= kt)
				draw_row(sb + rows - 1 - k, L->t, L->a, L->n, j);
		}
		acc += nr;
	}
	for (k = acc > kb ? acc : kb; k <= kt; k++)
		draw_row(sb + rows - 1 - k, NULL, NULL, 0, 0);
	nug_bits(win, MX, oy0 + r0 * FH, cols * FW, (r1 - r0) * FH, tb, NUG_COPY);
}

#define BAR_Y0	(MFH + 2)
#define BAR_Y1	(iny - 3)

static int text_max(void) { return total_rows() - rows; }

static int text_thumb(void)
{
	int m = text_max();

	return bar_thumb(BAR_Y0, BAR_Y1, m - sb, m);
}

static void layout(void)
{
	FW = fonts[cfg.font].w;
	FH = fonts[cfg.font].h;
	oy0 = MFH + 4;
	iny = H - FH - 3;
	rows = (iny - 4 - oy0) / FH;
	if (rows < 1)
		rows = 1;
	sbx = W - SBW;
	cols = (sbx - MX) / FW;
	if (cols > MAXC)
		cols = MAXC;
	if (cols < 10)
		cols = 10;
	ishown = 0;
	thumb = -2;
	total_again();
}


static void draw_all(void);

static void draw_status(void)
{
	char s[MAXC + 1];
	int n = (W - 2 * MX) / MFW, k;
	const char *st = state == 2 ? "" : looking ? "  (looking up)" : state ? "  (connecting)" :
			 "  (not connected)";

	sdirty = 0;
	if (n > MAXC)
		n = MAXC;
	if (here >= 0 && state == 2)
		snprintf(s, sizeof(s), " %s: %s%s%s%s%s", wname, rooms[here].name, area[0] ? " (" : "",
			 area, area[0] ? ")" : "", sb ? "  -- more --" : "");
	else
		snprintf(s, sizeof(s), " %s%s%s%s", wname[0] ? wname : "NugMUD", st,
			 log_fd >= 0 ? "  (logging)" : "", sb ? "  -- more --" : "");
	if ((k = strlen(s)) < n)
		memset(s + k, ' ', n - k);
	mcells(win, MX, 1, s, n, 1);
}

/* the line typed in: the cells that changed (the caret, the selection) */
static void input_run(void *ctx, int i, int n, int inv)
{
	static const unsigned char ia[MAXC] = { [0 ... MAXC - 1] = A_INV };

	(void)ctx;
	draw_cells(win, MX + i * FW, iny, shown + i, inv ? ia : NULL, n, -1);
}

static void draw_input(void)
{
	char s[MAXC], was[MAXC];
	unsigned char inv[MAXC], wasinv[MAXC];
	int vis = cols - 2, k;

	if (vis < 2 || win < 0)
		return;
	if (!inf.s)
		nf_init(&inf, in, sizeof(in));
	memset(s, ' ', cols);
	memset(inv, 0, cols);
	s[0] = '>';
	nf_cells(&inf, vis, 1, s + 2, inv + 2);
	for (k = 0; pw_now() && k < vis && k < inf.len - inf.top; k++)
		s[2 + k] = '*';
	memcpy(was, shown, cols);
	memcpy(wasinv, shinv, cols);
	memcpy(shown, s, cols);
	memcpy(shinv, inv, cols);
	nf_diff(was, wasinv, s, inv, cols, !ishown, input_run, NULL);
	ishown = 1;
}

/* the window's part x0, y0 to x1, y1 (an expose's): only the rows in it drawn */
static void draw_part(int x0, int y0, int x1, int y1)
{
	int r0 = (y0 - oy0) / FH, r1 = (y1 - oy0 + FH - 1) / FH;

	if (win < 0)
		return;
	(void)x0;
	if (y0 < oy0 || y1 > oy0 + rows * FH || x1 > sbx) {
		draw_all();		/* (more than the text: all of it, as it's cut to the part) */
		return;
	}
	if (r0 < 0)
		r0 = 0;
	if (r1 > rows)
		r1 = rows;
	text_rows(r0, r1);
}

static void draw_all(void)
{
	int y1 = BAR_Y1;

	if (win < 0)
		return;
	nug_fill(win, 0, 0, W, H, cfg.dark ? NUG_BLACK : NUG_WHITE);
	nug_fill(win, 0, 0, W, MFH + 2, NUG_BLACK);
	nug_fill(win, 0, y1, W, y1 + 1, cfg.dark ? NUG_WHITE : NUG_BLACK);
	bar_frame(win, sbx, BAR_Y0, y1);
	grow_box(win, W, H, y1 + 1);
	ishown = 0;
	pend = tail = full = 0;
	text_rows(0, rows);
	thumb = text_thumb();
	bar_track(win, sbx, BAR_Y0, y1, thumb);
	draw_status();
	draw_input();
}

/* what's changed, drawn (before the app waits: what came in, together) */
static void flush(void)
{
	int m, t;

	if (win < 0)
		return;
	m = text_max();
	if (sb > 0 && sb > m) {
		sb = m > 0 ? m : 0;
		full = 1;
	}
	if (full || pend >= rows || tail >= rows) {
		text_rows(0, rows);
	} else {
		if (pend)
			nug_scroll(win, MX, oy0, MX + cols * FW, oy0 + rows * FH, 0, -pend * FH);
		if (tail)
			text_rows(rows - tail, rows);
	}
	full = pend = tail = 0;
	t = text_thumb();
	if (t != thumb) {
		bar_track(win, sbx, BAR_Y0, BAR_Y1, t);
		thumb = t;
	}
	if (sdirty)
		draw_status();
	draw_input();
}

/* rows k added at the bottom (the open line grown, a line come) */
static void rows_added(int k)
{
	if (sb) {			/* (scrolled back: kept where it is) */
		sb += k;
		return;
	}
	pend += k;
	tail += k;
}

static void text_to(int s)
{
	int m = text_max(), d;

	if (s > m)
		s = m;
	if (s < 0)
		s = 0;
	d = s - sb;
	if (!d)
		return;
	if (!sb || !s)
		sdirty = 1;
	sb = s;
	if (pend || tail || full || d >= rows || -d >= rows) {
		full = 1;
		return;
	}
	nug_scroll(win, MX, oy0, MX + cols * FW, oy0 + rows * FH, 0, d * FH);
	if (d > 0)
		text_rows(0, d);
	else
		text_rows(rows + d, rows);
}

/* ==== lines in ==== */

static void log_line(const char *t, int n);
static void triggers(const char *t, int *gag, int *bold);
static void command(char *s, int depth);
static void text_room(const char *t, int n);
static void login_check(const char *t, int n);

/* the open line, as the MUD sent it so far, changed: its rows again */
static void open_changed(void)
{
	int r = open_rows();

	if (r > ol_rows)
		rows_added(r - ol_rows);
	else if (r < ol_rows)
		full = 1;
	if (!sb && r > tail)
		tail = r;
	else if (sb && sb < r)
		full = 1;
	ol_rows = r;
}

static void ol_put(char c, unsigned char a)
{
	if (ol.n < LMAX) {
		ol.t[ol.n] = c;
		ol.a[ol.n++] = a;
	}
}

/*
 * The lines kept: their text (and attributes) in one block, used as a ring,
 * the oldest lines giving way to the newest. (A malloc a line: on the Plus,
 * with no MMU, its memory in pieces after a while; a line that got none
 * was lost after it was on the screen, and every scroll after was out by
 * its rows -- text that stuck.)
 */
#define ASZ	65536
static char *arena;
static int ap;			/* where the next line goes */

static void drop_oldest(void)
{
	ltotal -= lrows(line_at(0));
	lhead = (lhead + 1) % MAXL;
	nlines--;
}

/* the oldest line's text is in [o, o + n) */
static int oldest_in(int o, int n)
{
	struct line *L = line_at(0);
	int lo = L->t - arena, ln = L->n * (L->a ? 2 : 1) + 1;

	return lo < o + n && o < lo + ln;
}

/* a trigger's commands: sent once the line is kept (sent in the midst of
 * keeping it, the line was ended again from inside) */
static char tq[4][200];
static int ntq;

static void trig_run(void)
{
	char q[4][200];
	int i, n = ntq;

	memcpy(q, tq, sizeof(q));
	ntq = 0;
	for (i = 0; i < n; i++)
		command(q[i], 1);
}

/* the open line ended: kept (or hidden by a trigger) */
static void line_end(void)
{
	struct line *L;
	int i, plain = 1, gag = 0, bold = 0, need;

	ol.t[ol.n] = 0;
	if (login_step && state == 2)
		login_check(ol.t, ol.n);
	triggers(ol.t, &gag, &bold);
	if (bold && !gag) {
		for (i = 0; i < ol.n; i++)
			ol.a[i] |= A_BOLD | A_UL;
		if (!sb && tail < ol_rows)
			tail = ol_rows;
	}
	if (!room_data && !is_prompt)
		text_room(ol.t, ol.n);
	if (gag) {			/* (hidden: its rows taken back) */
		full = 1;
		if (sb)
			sb = sb > ol_rows ? sb - ol_rows : 0;
		ol.n = ol_rows = 0;
		trig_run();
		return;
	}
	for (i = 0; i < ol.n; i++)
		if (ol.a[i])
			plain = 0;
	need = ol.n * (plain ? 1 : 2) + 1;
	if (!arena && !(arena = malloc(ASZ))) {
		full = 1;		/* (no room for any: it's not kept) */
		ol.n = ol_rows = 0;
		return;
	}
	if (ap + need > ASZ) {		/* (round to the start: those past here, the oldest, out first) */
		while (nlines && line_at(0)->t - arena >= ap)
			drop_oldest();
		ap = 0;
	}
	while (nlines && (nlines == MAXL || oldest_in(ap, need)))
		drop_oldest();
	L = &lines[(lhead + nlines++) % MAXL];
	L->t = arena + ap;
	memcpy(L->t, ol.t, ol.n + 1);
	L->a = plain ? NULL : (unsigned char *)L->t + ol.n + 1;
	if (!plain)
		memcpy(L->a, ol.a, ol.n);
	ap += need;
	L->n = ol.n;
	L->nw = 0;
	ltotal += lrows(L);
	log_line(L->t, L->n);
	ol.n = ol_rows = 0;
	trig_run();
}

/* text for the screen, as if the MUD had sent it (NugMUD's own notes) */
static void note(const char *fmt, ...)
{
	char s[300];
	va_list ap;
	int i, n;

	va_start(ap, fmt);
	n = vsnprintf(s, sizeof(s), fmt, ap);
	va_end(ap);
	if (n > (int)sizeof(s) - 1)
		n = sizeof(s) - 1;
	if (ol.n) {
		open_changed();
		line_end();
	}
	for (i = 0; i < n; i++)
		ol_put(s[i], A_BOLD);
	open_changed();
	line_end();
}

/* ANSI, what's coming in */
static int esc, npar, par[16];
static int utf;			/* (a UTF-8 character's bytes still to come) */

static void sgr(void)
{
	int i;

	if (!npar)
		par[npar++] = 0;
	for (i = 0; i < npar; i++) {
		int p = par[i];

		if (p == 0)
			attr = 0;
		else if (p == 1)
			attr |= A_BOLD;
		else if (p == 22)
			attr &= ~A_BOLD;
		else if (p == 4)
			attr |= A_UL;
		else if (p == 24)
			attr &= ~A_UL;
		else if (p == 7)
			attr |= A_INV;
		else if (p == 27)
			attr &= ~A_INV;
		else if ((p >= 31 && p <= 36) || (p >= 91 && p <= 96))
			attr |= A_COLOR;
		else if (p == 30 || p == 37 || p == 39 || p == 90 || p == 97)
			attr &= ~A_COLOR;
		else if (p == 38 || p == 48) {	/* (256 colors, or 24 bits: passed over) */
			if (p == 38)
				attr |= A_COLOR;
			i += i + 1 < npar && par[i + 1] == 5 ? 2 : 4;
		}
		if (p >= 90 && p <= 97)
			attr |= A_BOLD;
	}
}

static void out_char(unsigned char c)
{
	if (esc == 1) {
		esc = c == '[' ? 2 : 0;
		npar = 0;
		par[0] = 0;
		return;
	}
	if (esc == 2) {
		if (c >= '0' && c <= '9') {
			if (!npar)
				npar = 1;
			par[npar - 1] = par[npar - 1] * 10 + c - '0';
		} else if (c == ';') {
			if (!npar)
				npar = 1;
			if (npar < 16)
				par[npar++] = 0;
		} else if (c >= 0x40 && c <= 0x7e) {
			if (c == 'm')
				sgr();
			esc = 0;
		}
		return;
	}
	if (utf) {
		if ((c & 0xc0) == 0x80) {
			utf--;
			return;
		}
		utf = 0;
	}
	if (c == 033)
		esc = 1;
	else if (c == '\n') {
		open_changed();
		line_end();
		after_prompt = 0;
	} else if (c == '\t') {
		do
			ol_put(' ', attr);
		while (ol.n % 8);
	} else if (c == 7)
		nug_beep();
	else if (c >= 32 && c < 127) {
		if (after_prompt && ol.n) {	/* (the prompt kept as a line; this, the next) */
			open_changed();
			is_prompt = 1;
			line_end();
			is_prompt = 0;
		}
		after_prompt = 0;
		ol_put(c, attr);
	}
	else if (c >= 0xc0) {
		utf = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : 1;
		ol_put('?', attr);
	} else if (c >= 0xa0)
		ol_put('?', attr);
}

/* ==== the session's log ==== */

static void log_line(const char *t, int n)
{
	if (log_fd < 0)
		return;
	if (write(log_fd, t, n) == n && write(log_fd, "\n", 1) == 1)
		log_len += n + 1;
}

static void log_start(void)
{
	log_fd = open(LOG_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	log_len = 0;
	if (log_fd < 0)
		note("-- Couldn't start a log: %s", strerror(errno));
}

/* the log so far onto the apps disk: NugMUD Logs:<world> <date> */
static void log_save(void)
{
	char req[160], name[40];
	time_t t = time(NULL);
	struct tm *tm = localtime(&t);
	int k;

	if (log_fd < 0)
		return;
	close(log_fd);
	log_fd = -1;
	if (log_len) {
		k = snprintf(name, sizeof(name), "%.16s", wname[0] ? wname : "NugMUD");
		snprintf(name + k, sizeof(name) - k, " %02d%02d %02d%02d", tm->tm_mon + 1, tm->tm_mday,
			 tm->tm_hour, tm->tm_min);
		nug_disk("k\t@0:NugMUD Logs", NULL, NULL);
		snprintf(req, sizeof(req), "c\t" LOG_TMP "\t@0:NugMUD Logs:%s", name);
		if (nug_disk(req, NULL, NULL) < 0)
			note("-- The log couldn't be saved on the apps disk.");
		else {
			nug_disk("f\t@0", NULL, NULL);
			note("-- The log is saved: NugMUD Logs:%s (the apps disk).", name);
		}
	}
	unlink(LOG_TMP);
	status_now();
}

/* ==== the connection ==== */

static void send_raw(const void *p, int n)
{
	int off = 0;

	while (sock >= 0 && off < n) {
		int k = write(sock, (const char *)p + off, n - off);

		if (k < 0 && (errno == EAGAIN || errno == EINTR)) {
			fd_set w;
			struct timeval tv = { 2, 0 };

			FD_ZERO(&w);
			FD_SET(sock, &w);
			if (select(sock + 1, NULL, &w, NULL, &tv) <= 0)
				break;
			continue;
		}
		if (k <= 0)
			break;
		off += k;
	}
}

enum { IAC = 255, DONT = 254, DO = 253, WONT = 252, WILL = 251, SB = 250, GA = 249, SE = 240,
       EOR_ = 239, T_ECHO = 1, T_SGA = 3, T_TTYPE = 24, T_EOR = 25, T_NAWS = 31, T_MSDP = 69,
       T_GMCP = 201 };

static void tel3(int a, int b)
{
	unsigned char s[3] = { IAC, a, b };

	send_raw(s, 3);
}

static void tel_sb(int opt, const char *data, int n)
{
	unsigned char s[600];
	int k = 0, i;

	s[k++] = IAC, s[k++] = SB, s[k++] = opt;
	for (i = 0; i < n && k < (int)sizeof(s) - 3; i++) {
		s[k++] = data[i];
		if ((unsigned char)data[i] == IAC)
			s[k++] = IAC;
	}
	s[k++] = IAC, s[k++] = SE;
	send_raw(s, k);
}

static int naws_on;

static void naws(void)
{
	char d[4] = { cols >> 8, cols, rows >> 8, rows };

	if (naws_on && state == 2)
		tel_sb(T_NAWS, d, 4);
}

static void gmcp_send(const char *s)
{
	tel_sb(T_GMCP, s, strlen(s));
}

/* MSDP: REPORT, and SEND, of the room's */
static void msdp_ask(void)
{
	static const char *const v[] = { "ROOM", "ROOM_VNUM", "ROOM_NAME", "ROOM_EXITS", "ROOM_AREA" };
	char d[200];
	int k, i, j;

	for (j = 0; j < 2; j++) {
		k = 0;
		d[k++] = 1;
		k += sprintf(d + k, "%s", j ? "SEND" : "REPORT");
		for (i = 0; i < 5; i++) {
			d[k++] = 2;
			k += sprintf(d + k, "%s", v[i]);
		}
		tel_sb(T_MSDP, d, k);
	}
}

static void disconnect(const char *why);

static void map_save(void);
static void map_load(int slot);

/* the connection to a, started (the loop waits for it) */
static void connect_addr(struct in_addr a)
{
	struct sockaddr_in sa;

	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(port_to);
	sa.sin_addr = a;
	sock = socket(AF_INET, SOCK_STREAM, 0);
	if (sock < 0) {
		note("-- No socket: %s", strerror(errno));
		state = 0;
		return;
	}
	fcntl(sock, F_SETFL, fcntl(sock, F_GETFL) | O_NONBLOCK);
	if (connect(sock, (struct sockaddr *)&sa, sizeof(sa)) < 0 && errno != EINPROGRESS) {
		note("-- Couldn't connect: %s", strerror(errno));
		close(sock);
		sock = -1;
		state = 0;
		status_now();
		return;
	}
	state = 1;
	conn_t0 = now_ms();
	note("-- Connecting to %s (%s), port %d...", host, inet_ntoa(a), port_to);
	status_now();
}

/* DNS, asked of the name server ourselves (as NugIRC: the window keeps working) */
static void dns_send(void)
{
	unsigned char q[300];
	const char *p = host;
	int n = 12;

	memset(q, 0, 12);
	q[0] = dns_id >> 8;
	q[1] = dns_id;
	q[2] = 1;
	q[5] = 1;
	while (*p && n < 260) {
		int l = strcspn(p, ".");

		q[n++] = l;
		memcpy(q + n, p, l);
		n += l;
		p += l + (p[l] == '.');
	}
	q[n++] = 0;
	q[n++] = 0, q[n++] = 1;
	q[n++] = 0, q[n++] = 1;
	send(sock, q, n, 0);
	conn_t0 = now_ms();
}

static int dns_skip(const unsigned char *m, int n, int o)
{
	while (o < n && m[o]) {
		if ((m[o] & 0xc0) == 0xc0)
			return o + 2;
		o += m[o] + 1;
	}
	return o + 1;
}

static void dns_answer(void)
{
	unsigned char m[512];
	int n = recv(sock, m, sizeof(m), 0), o, k, an;

	if (n < 12 || (m[0] << 8 | m[1]) != dns_id)
		return;
	close(sock);
	sock = -1;
	looking = 0;
	an = m[6] << 8 | m[7];
	o = dns_skip(m, n, 12) + 4;
	for (k = 0; (m[3] & 15) == 0 && k < an && o + 10 <= n; k++) {
		int type, len;

		o = dns_skip(m, n, o);
		type = m[o] << 8 | m[o + 1];
		len = m[o + 8] << 8 | m[o + 9];

		o += 10;
		if (type == 1 && len == 4 && o + 4 <= n) {
			struct in_addr a;

			memcpy(&a, m + o, 4);
			connect_addr(a);
			return;
		}
		o += len;
	}
	note("-- There's no %s.", host);
	state = 0;
	status_now();
}

static int name_server(struct in_addr *a)
{
	char b[200], *p;
	int fd = open("/tmp/resolv.conf", O_RDONLY), n = 0;

	if (fd >= 0) {
		n = read(fd, b, sizeof(b) - 1);
		close(fd);
	}
	b[n > 0 ? n : 0] = 0;
	if (!(p = strstr(b, "nameserver")))
		return 0;
	p += 10;
	p[strcspn(p, "\r\n")] = 0;
	return inet_aton(p + strspn(p, " \t"), a);
}

static void prefs_save(void);
static void worlds_menu(void);

/* to world W (slot: the menu's, its map kept; -1 not) */
static void connect_to(const struct world *w, int slot, const char *keep)
{
	struct sockaddr_in sa;
	struct in_addr a;

	disconnect(NULL);
	if (keep && strcmp(keep, last_world)) {
		snprintf(last_world, sizeof(last_world), "%s", keep);
		prefs_save();
	}
	conn = *w;
	snprintf(wname, sizeof(wname), "%s", w->name[0] ? w->name : w->host);
	snprintf(host, sizeof(host), "%s", w->host);
	port_to = atoi(w->port) > 0 ? atoi(w->port) : 23;
	if (slot != wslot) {
		map_save();
		map_load(slot);
	}
	wslot = slot;
	room_data = naws_on = pw_mode = 0;
	nmoves = 0;
	area[0] = 0;
	if (inet_aton(host, &a)) {
		connect_addr(a);
		return;
	}
	if (!name_server(&a)) {
		note("-- No name server: is the network up (the Network panel)?");
		return;
	}
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(53);
	sa.sin_addr = a;
	sock = socket(AF_INET, SOCK_DGRAM, 0);
	if (sock < 0 || connect(sock, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		note("-- No socket: %s", strerror(errno));
		if (sock >= 0)
			close(sock);
		sock = -1;
		return;
	}
	fcntl(sock, F_SETFL, fcntl(sock, F_GETFL) | O_NONBLOCK);
	state = 1;
	looking = 1;
	tries = 1;
	dns_id = rand();
	note("-- Looking up %s...", host);
	dns_send();
	status_now();
	worlds_menu();
}

static void connected(void)
{
	int err = 0;
	socklen_t l = sizeof(err);

	getsockopt(sock, SOL_SOCKET, SO_ERROR, &err, &l);
	if (err) {
		note("-- Couldn't connect: %s", strerror(err));
		close(sock);
		sock = -1;
		state = 0;
		status_now();
		return;
	}
	state = 2;
	note("-- Connected.");
	login_step = conn.user[0] ? 1 : 0;
	login_t0 = now_ms();
	status_now();
	worlds_menu();
}

static void disconnect(const char *why)
{
	if (sock < 0) {
		state = looking = 0;
		return;
	}
	close(sock);
	sock = -1;
	state = looking = 0;
	pw_mode = 0;
	if (ol.n) {
		open_changed();
		line_end();
	}
	note("-- Disconnected%s%s.", why ? ": " : "", why ? why : "");
	map_save();
	status_now();
	worlds_menu();
}

/* ---- telnet, from the MUD ---- */

static int tstate, tcmd, sbn;
static unsigned char sbuf[2048];
static void gmcp_got(char *s, int n);
static void msdp_got(const unsigned char *s, int n);

static void tel_opt(int cmd, int opt)
{
	if (cmd == WILL) {
		if (opt == T_ECHO) {
			pw_mode = 1;
			tel3(DO, opt);
		} else if (opt == T_SGA || opt == T_EOR)
			tel3(DO, opt);
		else if (opt == T_GMCP) {
			tel3(DO, opt);
			gmcp_send("Core.Hello { \"client\": \"NugMUD\", \"version\": \"1.0\" }");
			gmcp_send("Core.Supports.Set [ \"Room 1\", \"room 1\" ]");
		} else if (opt == T_MSDP) {
			tel3(DO, opt);
			msdp_ask();
		} else
			tel3(DONT, opt);
	} else if (cmd == WONT) {
		if (opt == T_ECHO)
			pw_mode = 0;
	} else if (cmd == DO) {
		if (opt == T_NAWS) {
			tel3(WILL, opt);
			naws_on = 1;
			naws();
		} else if (opt == T_TTYPE)
			tel3(WILL, opt);
		else
			tel3(WONT, opt);
	}
}

static void tel_sb_end(void)
{
	if (!sbn)
		return;
	if (sbuf[0] == T_TTYPE && sbn >= 2 && sbuf[1] == 1)
		tel_sb(T_TTYPE, "\0NugMUD", 7);
	else if (sbuf[0] == T_GMCP) {
		sbuf[sbn < (int)sizeof(sbuf) ? sbn : sbn - 1] = 0;
		gmcp_got((char *)sbuf + 1, sbn - 1);
	} else if (sbuf[0] == T_MSDP)
		msdp_got(sbuf + 1, sbn - 1);
}

static void from_mud(const unsigned char *p, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		unsigned char c = p[i];

		switch (tstate) {
		case 0:
			if (c >= 32 && c < 127 && !esc && !utf && !after_prompt && ol.n < LMAX) {
				ol.t[ol.n] = c;		/* (the most of it: a character, straight in) */
				ol.a[ol.n++] = attr;
			} else if (c == IAC)
				tstate = 1;
			else
				out_char(c);
			break;
		case 1:				/* IAC ... */
			tstate = 0;
			if (c == IAC)
				out_char(c);
			else if (c >= WILL && c <= DONT) {
				tcmd = c;
				tstate = 2;
			} else if (c == SB) {
				sbn = 0;
				tstate = 3;
			} else if (c == GA || c == EOR_) {	/* a prompt: shown as it is */
				after_prompt = 1;
				if (ol.n)
					open_changed();
				if (login_step && ol.n)
					login_check(ol.t, ol.n);
			}
			break;
		case 2:
			tel_opt(tcmd, c);
			tstate = 0;
			break;
		case 3:				/* SB ... */
			if (c == IAC)
				tstate = 4;
			else if (sbn < (int)sizeof(sbuf) - 1)
				sbuf[sbn++] = c;
			break;
		case 4:
			if (c == SE) {
				tel_sb_end();
				tstate = 0;
			} else {
				if (sbn < (int)sizeof(sbuf) - 1)
					sbuf[sbn++] = c;
				tstate = 3;
			}
			break;
		}
	}
	if (ol.n)			/* (a prompt without a newline: shown) */
		open_changed();
	if (login_step && ol.n)
		login_check(ol.t, ol.n);
}

static long long last_flush;

/* more from the MUD waiting, now */
static int sock_ready(void)
{
	fd_set r;
	struct timeval tv = { 0, 0 };

	FD_ZERO(&r);
	FD_SET(sock, &r);
	return select(sock + 1, &r, NULL, NULL, &tv) > 0;
}

static void read_sock(void)
{
	unsigned char b[2048];
	int k = read(sock, b, sizeof(b));

	if (k <= 0) {
		if (k < 0 && (errno == EAGAIN || errno == EINTR))
			return;
		disconnect("the MUD closed the connection");
		return;
	}
	from_mud(b, k);
}

/* the name, then the password, when the MUD asks for them */
static void login_check(const char *t, int n)
{
	char s[200];

	if (n > (int)sizeof(s) - 1)
		n = sizeof(s) - 1;
	memcpy(s, t, n);
	s[n] = 0;
	if (now_ms() - login_t0 > 60000) {
		login_step = 0;
		return;
	}
	if (login_step == 1 && (strcasestr(s, "name") || strcasestr(s, "login") ||
				strcasestr(s, "who are you") || strcasestr(s, "account"))) {
		login_step = conn.pass[0] ? 2 : 0;
		send_cmd(conn.user, 1);
	} else if (login_step == 2 && strcasestr(s, "password")) {
		login_step = 0;
		send_cmd(conn.pass, 0);
	}
}

/* ==== the map ==== */

static int room_add(long vnum, const char *name, int x, int y, int z)
{
	struct room *R;

	if (nrooms == MAXROOMS)
		return -1;
	if (nrooms == crooms) {
		int c = crooms ? crooms * 2 : 64;
		struct room *nr = realloc(rooms, c * sizeof(*nr));

		if (!nr)
			return -1;
		rooms = nr;
		crooms = c;
	}
	R = &rooms[nrooms];
	memset(R, 0, sizeof(*R));
	R->vnum = vnum;
	R->x = x, R->y = y, R->z = z;
	snprintf(R->name, sizeof(R->name), "%s", name);
	return nrooms++;
}

static int room_vnum(long v)
{
	int i;

	for (i = 0; v && i < nrooms; i++)
		if (rooms[i].vnum == v)
			return i;
	return -1;
}

/* the room at x, y, z with this name (the text's: no numbers) */
static int room_at(int x, int y, int z, const char *name)
{
	int i;

	for (i = 0; i < nrooms; i++)
		if (rooms[i].x == x && rooms[i].y == y && rooms[i].z == z &&
		    (!name || !strcmp(rooms[i].name, name)))
			return i;
	return -1;
}

/* a free place for a room come to some other way (recall, a portal) */
static void room_place(int *x, int *y, int *z)
{
	int i, mx = 0;

	for (i = 0; i < nrooms; i++)
		if (rooms[i].x > mx)
			mx = rooms[i].x;
	*x = nrooms ? mx + 6 : 0;
	*y = 0;
	*z = 0;
}

/*
 * A room arrived in: its number (0: none, the text's), name, exits (and
 * their rooms' numbers, the MUD's). The way walked: the first sent and not
 * yet seen arrived -- or, with numbers, the exit of the last room that
 * leads here.
 */
static void room_seen(long vnum, const char *name, unsigned exits, const long *exv)
{
	int d = -1, r = -1, x, y, z, k;
	struct room *P = here >= 0 ? &rooms[here] : NULL;

	if (vnum && P) {
		for (k = 0; k < NDIR; k++)
			if (P->exv[k] == vnum)
				break;
		if (k < NDIR) {		/* (the way that leads here: those before it dropped) */
			while (nmoves && moves[0].d != k)
				move_next();
			move_next();
			d = k;
		} else
			nmoves = 0;	/* (not by an exit: a recall, a portal) */
	} else
		d = move_next();
	if (vnum)
		r = room_vnum(vnum);
	if (r < 0 && P && d >= 0 && P->link[d] && !vnum &&
	    !strcmp(rooms[P->link[d] - 1].name, name))
		r = P->link[d] - 1;
	if (r < 0 && P && d >= 0)
		r = vnum ? -1 : room_at(P->x + ddx[d], P->y + ddy[d], P->z + ddz[d], name);
	if (r < 0) {
		if (P && d >= 0)
			x = P->x + ddx[d], y = P->y + ddy[d], z = P->z + ddz[d];
		else
			room_place(&x, &y, &z);
		r = room_add(vnum, name, x, y, z);
		if (r < 0)
			return;
		P = here >= 0 ? &rooms[here] : NULL;	/* (moved, perhaps) */
	}
	rooms[r].exits = exits;
	if (exv)
		memcpy(rooms[r].exv, exv, sizeof(rooms[r].exv));
	if (name[0])
		snprintf(rooms[r].name, sizeof(rooms[r].name), "%s", name);
	if (P && d >= 0 && here != r) {
		P->link[d] = r + 1;
		if (exits & 1 << opp(d) && !rooms[r].link[opp(d)])
			rooms[r].link[opp(d)] = here + 1;
	}
	if (vnum)			/* (rooms whose exits lead here: joined) */
		for (k = 0; k < nrooms; k++) {
			int j;

			for (j = 0; j < NDIR; j++)
				if (rooms[k].exv[j] == vnum && !rooms[k].link[j])
					rooms[k].link[j] = r + 1;
		}
	here = r;
	map_dirty = 1;
	status_now();
	map_draw();
}

/* the MUD's rooms begin: those read from the text (before its first) taken out */
static void rooms_from_data(void)
{
	short *to;
	int i, j, k = 0;

	if (room_data)
		return;
	room_data = 1;
	to = malloc((nrooms + 1) * sizeof(short));
	if (!to)
		return;
	for (i = 0; i < nrooms; i++)
		to[i] = rooms[i].vnum ? k++ : -1;
	for (i = 0, k = 0; i < nrooms; i++) {
		if (!rooms[i].vnum)
			continue;
		rooms[k] = rooms[i];
		for (j = 0; j < NDIR; j++)
			if (rooms[k].link[j])
				rooms[k].link[j] = to[rooms[k].link[j] - 1] + 1;
		k++;
	}
	here = here >= 0 ? to[here] : -1;
	nrooms = k;
	free(to);
}

/* ---- rooms from the text: its name, the first line after a command; its exits line ---- */

static char name_cand[32];
static int want_name;

static void text_room(const char *t, int n)
{
	char s[200], *p;
	unsigned ex = 0;
	int k, words = 0, odd = 0;

	if (n > (int)sizeof(s) - 1)
		n = sizeof(s) - 1;
	memcpy(s, t, n);
	s[n] = 0;
	while (n && s[n - 1] == ' ')
		s[--n] = 0;
	if (want_name && n >= 2 && n <= 60 && s[n - 1] != '.' && s[n - 1] != '!' &&
	    s[n - 1] != '?' && !strcasestr(s, "exits")) {
		snprintf(name_cand, sizeof(name_cand), "%s", s + strspn(s, " "));
		want_name = 0;
		return;
	}
	if (nmoves && (strcasestr(s, "can't go") || strcasestr(s, "cannot go") ||
		       strcasestr(s, "no exit") || strcasestr(s, "alas, you") ||
		       strcasestr(s, "you can't go") || strcasestr(s, "is closed"))) {
		move_next();		/* (that way failed: not walked) */
		want_name = nmoves > 0;
		return;
	}
	if (!(p = strcasestr(s, "exit")) || p - s > 30)
		return;
	if (strchr(p, ':'))
		p = strchr(p, ':') + 1;
	else
		p += strcspn(p, " ");
	while (*p) {			/* the words: directions, and a few others */
		p += strspn(p, " ,.[]()<>{}");
		k = strcspn(p, " ,.[]()<>{}");
		if (!k)
			break;
		if (dir_of(p, k) >= 0)
			ex |= 1 << dir_of(p, k), words++;
		else if (!strncasecmp(p, "none", 4))
			words++;
		else if (strncasecmp(p, "and", k) && strncasecmp(p, "are", k) && strncasecmp(p, "is", k))
			odd++;
		p += k;
	}
	if (!words || odd > 2 || !name_cand[0])
		return;
	room_seen(0, name_cand, ex, NULL);
	name_cand[0] = 0;
	want_name = nmoves > 0;		/* (more walked: the next room's name next) */
}

/* ---- rooms from GMCP: Room.Info { "num": 1, "name": "...", "exits": { "n": 2 } } ---- */

/* the value of "key" in JSON at s: its start (after the colon), or NULL */
static char *json_key(char *s, const char *key)
{
	char k[40];
	char *p;

	snprintf(k, sizeof(k), "\"%s\"", key);
	for (p = s; (p = strcasestr(p, k)); p += strlen(k)) {
		char *q = p + strlen(k);

		q += strspn(q, " \t\r\n");
		if (*q == ':')
			return q + 1 + strspn(q + 1, " \t\r\n");
	}
	return NULL;
}

static void json_str(char *v, char *out, int max)
{
	int n = 0;

	if (!v || *v != '"') {
		out[0] = 0;
		return;
	}
	for (v++; *v && *v != '"' && n < max - 1; v++) {
		if (*v == '\\' && v[1])
			v++;
		out[n++] = *v;
	}
	out[n] = 0;
}

static long str_hash(const char *s)
{
	unsigned long h = 5381;

	while (*s)
		h = h * 33 + (unsigned char)*s++;
	return (long)(h & 0x7fffffff) | 1;
}

static void gmcp_got(char *s, int n)
{
	char name[64], ar[40], *p, *e;
	long vnum = 0, exv[NDIR];
	unsigned ex = 0;
	int d;

	(void)n;
	if (strncasecmp(s, "room.info", 9))
		return;
	s += 9;
	memset(exv, 0, sizeof(exv));
	if ((p = json_key(s, "num")) || (p = json_key(s, "vnum")))
		vnum = *p == '"' ? (json_str(p, name, sizeof(name)), str_hash(name)) : atol(p);
	else if ((p = json_key(s, "identifier")) || (p = json_key(s, "id")))
		vnum = *p == '"' ? (json_str(p, name, sizeof(name)), str_hash(name)) : atol(p);
	json_str(json_key(s, "name"), name, sizeof(name));
	if ((p = json_key(s, "zone")) || (p = json_key(s, "area")))
		json_str(p, ar, sizeof(ar)), snprintf(area, sizeof(area), "%s", ar);
	if ((p = json_key(s, "exits")) && (*p == '{' || *p == '[')) {
		char close = *p == '{' ? '}' : ']';

		e = strchr(p, close);
		if (e)
			*e = 0;
		while ((p = strchr(p, '"'))) {	/* "n": 123, or "n", */
			char k[16];
			int len = strcspn(p + 1, "\"");

			if (len < (int)sizeof(k)) {
				memcpy(k, p + 1, len);
				k[len] = 0;
				d = dir_of(k, len);
			} else
				d = -1;
			p += len + 2;
			p += strspn(p, " \t");
			if (d >= 0) {
				ex |= 1 << d;
				if (*p == ':') {
					p++;
					p += strspn(p, " \t");
					if (*p == '"') {
						char v[64];

						json_str(p, v, sizeof(v));
						exv[d] = str_hash(v);
						p += strlen(v) + 2;
					} else
						exv[d] = atol(p);
				}
			}
		}
	}
	if (!vnum)
		return;
	rooms_from_data();
	room_seen(vnum, name, ex, exv);
}

/* ---- rooms from MSDP: VAR "ROOM" VAL TABLE { VNUM, NAME, AREA, EXITS { n: 2 } } ---- */

enum { M_VAR = 1, M_VAL, M_TOPEN, M_TCLOSE, M_AOPEN, M_ACLOSE };

static struct { long vnum; char name[64]; unsigned ex; long exv[NDIR]; int got; } mr;

static int msdp_str(const unsigned char *s, int n, int i, char *out, int max)
{
	int k = 0;

	while (i < n && s[i] > M_ACLOSE) {
		if (k < max - 1)
			out[k++] = s[i];
		i++;
	}
	out[k] = 0;
	return i;
}

/* a value at i, for the variable path (ROOM, ROOM.EXITS ...): past it */
static int msdp_val(const unsigned char *s, int n, int i, const char *path)
{
	char v[64], key[32], p2[64];

	if (i < n && s[i] == M_TOPEN) {
		i++;
		while (i < n && s[i] != M_TCLOSE) {
			if (s[i] == M_VAR) {
				i = msdp_str(s, n, i + 1, key, sizeof(key));
				snprintf(p2, sizeof(p2), "%s.%s", path, key);
				while (i < n && s[i] == M_VAL)
					i = msdp_val(s, n, i + 1, p2);
			} else
				i++;
		}
		return i + 1;
	}
	if (i < n && s[i] == M_AOPEN) {
		i++;
		while (i < n && s[i] != M_ACLOSE)
			i = s[i] == M_VAL ? msdp_val(s, n, i + 1, path) : i + 1;
		return i + 1;
	}
	i = msdp_str(s, n, i, v, sizeof(v));
	if (!strcasecmp(path, "ROOM.VNUM") || !strcasecmp(path, "ROOM_VNUM"))
		mr.vnum = atol(v) ? atol(v) : str_hash(v), mr.got = 1;
	else if (!strcasecmp(path, "ROOM.NAME") || !strcasecmp(path, "ROOM_NAME"))
		snprintf(mr.name, sizeof(mr.name), "%s", v), mr.got = 1;
	else if (!strcasecmp(path, "ROOM.AREA") || !strcasecmp(path, "ROOM_AREA"))
		snprintf(area, sizeof(area), "%s", v);
	else if (!strncasecmp(path, "ROOM.EXITS.", 11) || !strncasecmp(path, "ROOM_EXITS.", 11)) {
		int d = dir_of(path + 11, strlen(path + 11));

		if (d >= 0) {
			mr.ex |= 1 << d;
			mr.exv[d] = atol(v) ? atol(v) : str_hash(v);
		}
	}
	return i;
}

static void msdp_got(const unsigned char *s, int n)
{
	char var[32];
	int i = 0;

	memset(&mr, 0, sizeof(mr));
	while (i < n) {
		if (s[i] != M_VAR) {
			i++;
			continue;
		}
		i = msdp_str(s, n, i + 1, var, sizeof(var));
		while (i < n && s[i] == M_VAL)
			i = msdp_val(s, n, i + 1, var);
	}
	if (mr.got && mr.vnum) {
		rooms_from_data();
		room_seen(mr.vnum, mr.name, mr.ex, mr.exv);
	}
}

/* ---- walking: a path on the map ---- */

/* room i's neighbor that way (-1 none known) */
static int nbr(int i, int d)
{
	if (rooms[i].link[d])
		return rooms[i].link[d] - 1;
	return rooms[i].exv[d] ? room_vnum(rooms[i].exv[d]) : -1;
}

/* the way from here to room t, sent: 0, or -1 (no way known) */
static int walk_to(int t)
{
	short *prev, *pdir, *q;
	int qh = 0, qt = 0, i, d, n;
	int steps[200];

	if (here < 0 || t == here)
		return -1;
	prev = malloc(nrooms * 3 * sizeof(short));
	if (!prev)
		return -1;
	pdir = prev + nrooms;
	q = pdir + nrooms;
	for (i = 0; i < nrooms; i++)
		prev[i] = -2;
	prev[here] = -1;
	q[qt++] = here;
	while (qh < qt && prev[t] == -2) {
		int c = q[qh++];

		for (d = 0; d < NDIR; d++) {
			int m = nbr(c, d);

			if (m >= 0 && prev[m] == -2) {
				prev[m] = c;
				pdir[m] = d;
				q[qt++] = m;
			}
		}
	}
	if (prev[t] == -2) {
		free(prev);
		return -1;
	}
	for (n = 0, i = t; i != here && n < 200; i = prev[i])
		steps[n++] = pdir[i];
	free(prev);
	for (i = n - 1; i >= 0; i--) {
		send_cmd(dshort[steps[i]], 0);	/* (each a move: send_cmd notes it) */
	}
	note("-- Walking to %s: %d step%s.", rooms[t].name, n, n == 1 ? "" : "s");
	return 0;
}

/* "/walk name": the nearest room by that name */
static void walk_named(const char *s)
{
	int i, best = -1;

	for (i = 0; i < nrooms; i++)
		if (i != here && strcasestr(rooms[i].name, s)) {
			best = i;
			if (!walk_to(i))
				return;
		}
	note(best < 0 ? "-- No room on the map is called that." : "-- The map has no way there yet.");
}

/* ---- the map's window ---- */

#define MAP_TOP	(SFH + 6)
#define G	14		/* rooms apart */
#define B	7		/* a room's box */

static int mbw;			/* the picture's words a row */

static void pset(int x, int y)
{
	int h = mH - MAP_TOP;

	if (x >= 0 && y >= 0 && x < mW && y < h)
		mbm[y * mbw + (x >> 4)] |= 0x8000 >> (x & 15);
}

static void pclr(int x, int y)
{
	int h = mH - MAP_TOP;

	if (x >= 0 && y >= 0 && x < mW && y < h)
		mbm[y * mbw + (x >> 4)] &= ~(0x8000 >> (x & 15));
}

static void mline(int x0, int y0, int x1, int y1)
{
	int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
	int err = dx + dy;

	for (;;) {
		pset(x0, y0);
		if (x0 == x1 && y0 == y1)
			break;
		if (2 * err >= dy)
			err += dy, x0 += sx;
		if (2 * err <= dx)
			err += dx, y0 += sy;
	}
}

static void room_xy(int i, int *x, int *y)
{
	struct room *C = &rooms[here], *R = &rooms[i];

	*x = mW / 2 + (R->x - C->x) * G;
	*y = (mH - MAP_TOP) / 2 + (R->y - C->y) * G;
}

static void map_draw(void)
{
	int h = mH - MAP_TOP, i, d, x, y, k;
	char t[80];

	if (mwin < 0 || !mbm)
		return;
	memset(mbm, 0, mbw * 2 * h);
	if (here >= 0) {
		int z = rooms[here].z;

		for (i = 0; i < nrooms; i++) {		/* exits: lines out, to the rooms they lead to */
			if (rooms[i].z != z)
				continue;
			room_xy(i, &x, &y);
			if (x < -G || y < -G || x > mW + G || y > h + G)
				continue;
			for (d = 0; d < 8; d++) {
				int m;

				if (!(rooms[i].exits & 1 << d))
					continue;
				m = nbr(i, d);
				if (m >= 0 && rooms[m].z == z && rooms[m].x == rooms[i].x + ddx[d] &&
				    rooms[m].y == rooms[i].y + ddy[d])
					mline(x, y, x + ddx[d] * G / 2, y + ddy[d] * G / 2);
				else		/* (not known, or not beside it: a short line) */
					mline(x, y, x + ddx[d] * (B / 2 + 3), y + ddy[d] * (B / 2 + 3));
			}
		}
		for (i = 0; i < nrooms; i++) {		/* the rooms: boxes, here filled */
			if (rooms[i].z != z)
				continue;
			room_xy(i, &x, &y);
			if (x < -B || y < -B || x > mW + B || y > h + B)
				continue;
			for (k = -B / 2; k <= B / 2; k++) {
				int j;

				for (j = -B / 2; j <= B / 2; j++)
					if (i == here || abs(k) == B / 2 || abs(j) == B / 2)
						pset(x + j, y + k);
					else
						pclr(x + j, y + k);
			}
			if (rooms[i].exits & 1 << 8)		/* up, down: marks inside */
				(i == here ? pclr : pset)(x, y - 1);
			if (rooms[i].exits & 1 << 9)
				(i == here ? pclr : pset)(x, y + 1);
		}
	}
	if (cfg.dark)
		for (i = 0; i < mbw * h; i++)
			mbm[i] = ~mbm[i];
	nug_fill(mwin, 0, 0, mW, MAP_TOP, NUG_WHITE);
	if (here >= 0)
		snprintf(t, sizeof(t), "%s%s%s%s  (%d room%s)", rooms[here].name, area[0] ? " - " : "",
			 area, rooms[here].z ? " (another level)" : "", nrooms, nrooms == 1 ? "" : "s");
	else
		snprintf(t, sizeof(t), "Rooms appear here as you walk.");
	nug_clip(mwin, 0, 0, mW - 4, MAP_TOP);	/* (a long name: cut, not drawn past the window) */
	stext(mwin, 6, 3, t);
	nug_clip_off();
	nug_fill(mwin, 0, MAP_TOP - 1, mW, MAP_TOP, NUG_BLACK);
	nug_bits(mwin, 0, MAP_TOP, mW, h, mbm, NUG_COPY);
	grow_box(mwin, mW, mH, mH - 12);
}

static void map_layout(void)
{
	free(mbm);
	mbw = (mW + 15) / 16;
	mbm = malloc(mbw * 2 * (mH - MAP_TOP > 0 ? mH - MAP_TOP : 1));
}

static void map_open(void)
{
	if (mwin >= 0)
		return;
	if (!map_w)
		map_w = 240, map_h = 200;
	mW = map_w, mH = map_h;
	mwin = nug_window(mW, mH, NUG_GROW | NUG_OWN_GROW, "Map");
	if (mwin < 0) {
		note("-- Too many windows: close one first.");
		return;
	}
	nug_min_size(mwin, 120, 100);
	map_layout();
	map_draw();		/* (the desktop keeps its picture: drawn now, not asked for) */
}

static void map_close(void)
{
	if (mwin >= 0)
		nug_close(mwin);
	mwin = -1;
}

/* a click on the map: walk to that room */
static void map_click(int x, int y)
{
	int i, rx, ry, best = -1, bd = 1 << 30;

	if (here < 0 || y < MAP_TOP)
		return;
	y -= MAP_TOP;
	for (i = 0; i < nrooms; i++) {
		int dd;

		if (rooms[i].z != rooms[here].z)
			continue;
		room_xy(i, &rx, &ry);
		dd = (rx - x) * (rx - x) + (ry - y) * (ry - y);
		if (dd < bd)
			bd = dd, best = i;
	}
	if (best < 0 || bd > G * G / 2 || best == here)
		return;
	if (walk_to(best) < 0)
		note("-- The map has no way there yet.");
}

/* ---- a world's map, kept: NugPrefs:MUD Map N ---- */

#define MAP_TMP		"/tmp/.nugmud.map"

static void map_save(void)
{
	char req[100], b[400];
	int fd, i, d, k;

	if (wslot < 0 || !map_dirty)
		return;
	map_dirty = 0;
	fd = open(MAP_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0)
		return;
	for (i = 0; i < nrooms; i++) {
		struct room *R = &rooms[i];

		k = snprintf(b, sizeof(b), "%ld %d %d %d %u", R->vnum, R->x, R->y, R->z, R->exits);
		for (d = 0; d < NDIR; d++)
			k += snprintf(b + k, sizeof(b) - k, " %d %ld", R->link[d], R->exv[d]);
		k += snprintf(b + k, sizeof(b) - k, " %s\n", R->name);
		if (write(fd, b, k) != k)
			break;
	}
	close(fd);
	nug_disk("k\t@0:NugPrefs", NULL, NULL);
	snprintf(req, sizeof(req), "x\t@0:NugPrefs:MUD Map %d", wslot);
	nug_disk(req, NULL, NULL);
	snprintf(req, sizeof(req), "c\t" MAP_TMP "\t@0:NugPrefs:MUD Map %d", wslot);
	nug_disk(req, NULL, NULL);
	nug_disk("f\t@0", NULL, NULL);
	unlink(MAP_TMP);
}

static void map_clear(void)
{
	nrooms = 0;
	here = -1;
	area[0] = 0;
	map_dirty = 1;
}

static void map_load(int slot)
{
	char req[100], *b, *p, *e;
	int fd, n, d;
	long len;

	map_clear();
	map_dirty = 0;
	if (slot < 0)
		return;
	unlink(MAP_TMP);
	snprintf(req, sizeof(req), "c\t@0:NugPrefs:MUD Map %d\t" MAP_TMP, slot);
	if (nug_disk(req, NULL, NULL) < 0 || (fd = open(MAP_TMP, O_RDONLY)) < 0)
		return;
	len = lseek(fd, 0, SEEK_END);
	lseek(fd, 0, SEEK_SET);
	b = malloc(len + 1);
	n = b ? read(fd, b, len) : 0;
	close(fd);
	unlink(MAP_TMP);
	if (!b)
		return;
	b[n > 0 ? n : 0] = 0;
	for (p = b; *p; p = e) {
		struct room R;
		int x, y, z, k, r;
		unsigned ex;

		e = p + strcspn(p, "\n");
		if (*e)
			*e++ = 0;
		memset(&R, 0, sizeof(R));
		if (sscanf(p, "%ld %d %d %d %u%n", &R.vnum, &x, &y, &z, &ex, &k) != 5)
			continue;
		p += k;
		for (d = 0; d < NDIR; d++) {
			int l;
			long v;

			if (sscanf(p, " %d %ld%n", &l, &v, &k) != 2)
				break;
			R.link[d] = l, R.exv[d] = v;
			p += k;
		}
		p += *p == ' ';
		r = room_add(R.vnum, p, x, y, z);
		if (r < 0)
			break;
		rooms[r].exits = ex;
		memcpy(rooms[r].link, R.link, sizeof(R.link));
		memcpy(rooms[r].exv, R.exv, sizeof(R.exv));
	}
	free(b);
	if (nrooms)
		note("-- The map of %s: %d rooms.", wname, nrooms);
}

/* ==== commands: aliases, speedwalks, NugMUD's own ==== */

static void send_line(const char *s)
{
	char b[INMAX + 4];
	int n = snprintf(b, sizeof(b) - 2, "%s", s);

	if (n > (int)sizeof(b) - 3)
		n = sizeof(b) - 3;
	b[n++] = '\r';
	b[n++] = '\n';
	send_raw(b, n);
}

/* one command to the MUD; echo: shown (bold, after the prompt) */
static void send_cmd(const char *s, int echo)
{
	int i, d;

	if (state != 2) {
		note("-- Not connected: choose a world from the Worlds menu.");
		return;
	}
	send_line(s);
	(void)echo;
	(void)i;
	if (ol.n) {			/* (the prompt: a line, before the answer's first) */
		open_changed();
		is_prompt = 1;
		line_end();
		is_prompt = 0;
	}
	after_prompt = 1;		/* (the answer: on a line of its own) */
	d = dir_of(s, strlen(s));
	if (d >= 0)
		move_sent(d);
	want_name = 1;
	name_cand[0] = 0;
}

/* ".3n2e": walked */
static int speedwalk(const char *s)
{
	const char *p = s + 1;
	int ok = 1, k, n, d;

	for (p = s + 1; *p && ok; ) {		/* (checked first: all of it a walk) */
		n = 0;
		while (*p >= '0' && *p <= '9')
			p++;
		k = p[1] && dir_of(p, 2) >= 0 && strchr("nsNS", *p) ? 2 : 1;
		ok = dir_of(p, k) >= 0;
		p += k;
	}
	if (!ok || !s[1])
		return 0;
	for (p = s + 1; *p; ) {
		n = 0;
		while (*p >= '0' && *p <= '9')
			n = n * 10 + *p++ - '0';
		k = p[1] && dir_of(p, 2) >= 0 && strchr("nsNS", *p) ? 2 : 1;
		d = dir_of(p, k);
		p += k;
		for (n = n ? n : 1; n > 0 && n < 50; n--)
			send_cmd(dshort[d], 0);
	}
	return 1;
}

static void command(char *s, int depth);

/* an alias's: $1..$9 the words after it, $* all of them */
static int alias(char *s, int depth)
{
	char *w[10], buf[INMAX + 1], out[INMAX * 2];
	int i, n = 0, k = 0;
	const char *rest;

	for (i = 0; i < NALIAS; i++) {
		int l = strlen(cfg.a[i].name);

		if (l && !strncmp(s, cfg.a[i].name, l) && (!s[l] || s[l] == ' '))
			break;
	}
	if (i == NALIAS || depth > 3)
		return 0;
	rest = s + strlen(cfg.a[i].name);
	rest += strspn(rest, " ");
	snprintf(buf, sizeof(buf), "%s", rest);
	for (char *p = strtok(buf, " "); p && n < 10; p = strtok(NULL, " "))
		w[n++] = p;
	{
		const char *c = cfg.a[i].cmd;

		while (*c && k < (int)sizeof(out) - 100) {
			if (c[0] == '$' && c[1] >= '1' && c[1] <= '9') {
				int a = c[1] - '1';

				if (a < n)
					k += snprintf(out + k, sizeof(out) - k, "%s", w[a]);
				c += 2;
			} else if (c[0] == '$' && c[1] == '*') {
				k += snprintf(out + k, sizeof(out) - k, "%s", rest);
				c += 2;
			} else
				out[k++] = *c++;
		}
		out[k] = 0;
	}
	command(out, depth + 1);
	return 1;
}

static void settings_open(int which);
static void edit_open(int kind);

/* a line typed (or an alias's, a trigger's): its commands, apart at ';' */
static void command(char *s, int depth)
{
	char *p, *e;

	for (p = s; p; p = e) {
		if ((e = strchr(p, ';')) && depth >= 0)
			*e++ = 0;
		else
			e = NULL;
		p += strspn(p, " ");
		if (p[0] == '.' && speedwalk(p))
			continue;
		if (p[0] == '/' && p[1] != '/') {
			char *a = p + 1 + strcspn(p + 1, " ");

			if (*a)
				*a++ = 0;
			a += strspn(a, " ");
			if (!strcasecmp(p + 1, "connect")) {
				struct world w;
				char *port = a + strcspn(a, " :");

				memset(&w, 0, sizeof(w));
				if (*port)
					*port++ = 0;
				snprintf(w.host, sizeof(w.host), "%s", a);
				snprintf(w.port, sizeof(w.port), "%s", *port ? port : "23");
				if (w.host[0])
					connect_to(&w, -1, NULL);
			} else if (!strcasecmp(p + 1, "disconnect") || !strcasecmp(p + 1, "dc"))
				disconnect(NULL);
			else if (!strcasecmp(p + 1, "walk"))
				walk_named(a);
			else if (!strcasecmp(p + 1, "map"))
				map_open();
			else
				note("-- No such command: /%s (Help, in the menu bar, has them)", p + 1);
			continue;
		}
		if (depth < 4 && alias(p, depth))
			continue;
		send_cmd(p[0] == '/' ? p + 1 : p, depth == 0);
	}
}

/* ---- triggers: a line with the text (* anything) ---- */

/* s matches pattern pat (* anything; the rest a substring): captures into cap */
static int match(const char *pat, const char *s, char cap[][64], int *ncap)
{
	char part[64];
	const char *p = pat, *q = s;
	int first = 1;

	*ncap = 0;
	while (*p) {
		int k = strcspn(p, "*");
		const char *f;

		memcpy(part, p, k < 63 ? k : 63);
		part[k < 63 ? k : 63] = 0;
		f = k ? strcasestr(q, part) : q;
		if (!f)
			return 0;
		if (!first && *ncap < 9) {	/* (what a * stood for) */
			int n = f - q < 63 ? f - q : 63;

			memcpy(cap[*ncap], q, n);
			cap[(*ncap)++][n] = 0;
		}
		q = f + k;
		p += k;
		if (*p == '*') {
			p++;
			first = 0;
			if (!*p && *ncap < 9) {
				snprintf(cap[*ncap], 64, "%s", q);
				(*ncap)++;
			}
		}
	}
	return 1;
}

static void triggers(const char *t, int *gag, int *bold)
{
	char cap[10][64], *out;
	int i, nc, k;

	for (i = 0; i < NTRIG; i++) {
		struct trig *T = &cfg.t[i];

		if (!T->pat[0] || !match(T->pat, t, cap, &nc))
			continue;
		if (T->gag)
			*gag = 1;
		if (T->beep)
			nug_beep();
		if (T->bold)
			*bold = 1;
		if (T->cmd[0] && state == 2 && ntq < 4) {
			const char *c = T->cmd;

			out = tq[ntq++];
			k = 0;
			while (*c && k < (int)sizeof(tq[0]) - 70) {
				if (c[0] == '$' && c[1] >= '1' && c[1] <= '9') {
					if (c[1] - '1' < nc)
						k += snprintf(out + k, sizeof(tq[0]) - k, "%s", cap[c[1] - '1']);
					c += 2;
				} else
					out[k++] = *c++;
			}
			out[k] = 0;
		}
	}
}

/* ==== the line typed in ==== */

static void enter(void)
{
	char s[INMAX + 1];

	strcpy(s, in);
	nf_set(&inf, "");
	text_to(0);
	if (pw_now()) {			/* (a password: not kept, not shown) */
		send_cmd(s, 0);
		return;
	}
	if (s[0] && (!nhist || strcmp(hist[nhist - 1], s))) {
		if (nhist == NHIST)
			memmove(hist, hist + 1, --nhist * sizeof(hist[0]));
		strcpy(hist[nhist++], s);
	}
	hpos = nhist;
	if (cfg.echo && state == 2 && !pw_mode) {	/* (as typed, bold, after the prompt;
						 * not when the MUD echoes it itself) */
		int i;

		for (i = 0; s[i]; i++)
			ol_put(s[i], A_BOLD);
		open_changed();
		is_prompt = 1;		/* (yours: no room's name) */
		line_end();
		is_prompt = 0;
	}
	if (!s[0] && state == 2) {	/* (Return alone: sent, as a MUD expects) */
		send_cmd("", 1);
		return;
	}
	command(s, 0);
}

static void hist_to(int k)
{
	if (k < 0 || k > nhist)
		return;
	hpos = k;
	nf_set(&inf, k == nhist ? "" : hist[k]);
}

static void typed(const char *k, int n)
{
	int i, used, shift = nug_mods() & NUG_MOD_SHIFT;

	if (!inf.s)
		nf_init(&inf, in, sizeof(in));
	for (i = 0; i < n; i += used ? used : 1) {
		unsigned char c = k[i];

		used = 0;
		if (c == 033 && i + 2 < n && k[i + 1] == '[' && (k[i + 2] == 'A' || k[i + 2] == 'B')) {
			if (k[i + 2] == 'A') {
				if (shift) text_to(sb + rows - 1); else hist_to(hpos - 1);
			} else {
				if (shift) text_to(sb - rows + 1); else hist_to(hpos + 1);
			}
			used = 3;
		} else if (c == '\r' || c == '\n')
			enter();
		else if (c == 'U' - '@')
			nf_set(&inf, "");
		else if (c == 'E' - '@')
			nf_key(&inf, "\033[F", 3, &used), used = 1;
		else
			nf_key(&inf, k + i, n - i, &used);
	}
}

static void paste(void)
{
	char s[INMAX];
	int fd = open("/tmp/.clipboard", O_RDONLY), n;

	if (fd < 0)
		return;
	n = read(fd, s, sizeof(s));
	close(fd);
	if (n > 0)
		typed(s, n);
}

/* ==== forms: Settings, Aliases, Triggers, Custom (as NugIRC's, with lists) ==== */

enum { C_FIELD, C_CHECK, C_RADIO, C_BUTTON, C_LABEL, C_LIST };

struct ctl {
	char kind, secret;
	short x, y, w, rows;
	const char *label;
	char *buf;
	short max;
	int *flag, val, id;
	int *sel, top, n;			/* (a list's) */
	const char *(*item)(int i);
};

#define MAXCTL	32
struct form {
	int win, W, H, n, focus, held, def, cancel;
	struct nf tf;				/* the field typed in (nugfield.h) */
	int fdrag;				/* (selecting in it, the button down) */
	struct ctl c[MAXCTL];
	void (*done)(int id);
	void (*picked)(int i);			/* (a list's row chosen) */
};
static struct form fs = { -1 }, fe = { -1 }, fc = { -1 };

#define FLD_H	(MFH + 4)

/* (the field in focus: its text, to type in, all of it selected) */
static void form_tf(struct form *f)
{
	struct ctl *c = &f->c[f->focus];

	if (c->kind != C_FIELD)
		return;
	nf_init(&f->tf, c->buf, c->max);
	f->tf.a = 0;
}

static struct ctl *ctl_add(struct form *f, int kind, int x, int y, int w, const char *label)
{
	struct ctl *c = &f->c[f->n++];

	memset(c, 0, sizeof(*c));
	c->kind = kind, c->x = x, c->y = y, c->w = w, c->label = label;
	return c;
}

static struct ctl *field(struct form *f, int x, int y, int w, char *buf, int max, int secret)
{
	struct ctl *c = ctl_add(f, C_FIELD, x, y, w, NULL);

	c->buf = buf, c->max = max, c->secret = secret;
	return c;
}

static void label(struct form *f, int x, int y, const char *s) { ctl_add(f, C_LABEL, x, y, 0, s); }

static struct ctl *check(struct form *f, int x, int y, int *v, const char *s)
{
	struct ctl *c = ctl_add(f, C_CHECK, x, y, 0, s);

	c->flag = v;
	return c;
}

static void radio(struct form *f, int x, int y, int *v, int val, const char *s)
{
	struct ctl *c = ctl_add(f, C_RADIO, x, y, 0, s);

	c->flag = v, c->val = val;
}

static void button(struct form *f, int x, int y, int w, const char *s, int id)
{
	ctl_add(f, C_BUTTON, x, y, w, s)->id = id;
}

static void list(struct form *f, int x, int y, int w, int rows_, int n, int *sel,
		 const char *(*item)(int))
{
	struct ctl *c = ctl_add(f, C_LIST, x, y, w, NULL);

	c->rows = rows_, c->n = n, c->sel = sel, c->item = item;
}

static int sw(const char *t) { return nug_text_w(NUG_SYSTEM, t, strlen(t)); }

/* a list: its rows, and a scroll bar if they're more than show */
static void list_draw(struct form *f, struct ctl *c)
{
	int i, w = c->w * MFW + 4, more = c->n > c->rows, x1 = c->x + w + (more ? SBW - 1 : 0);
	char s[MAXC];

	nug_frame(f->win, c->x, c->y, x1, c->y + c->rows * MFH + 4);
	for (i = 0; i < c->rows; i++) {
		int k = c->top + i;
		const char *t = k < c->n ? c->item(k) : "";

		snprintf(s, sizeof(s), " %-*.*s", c->w - 1, c->w - 1, t);
		mcells(f->win, c->x + 2, c->y + 2 + i * MFH, s, c->w, k == *c->sel);
	}
	if (more) {
		bar_frame(f->win, c->x + w - 1, c->y, c->y + c->rows * MFH + 4);
		bar_track(f->win, c->x + w - 1, c->y, c->y + c->rows * MFH + 4,
			  bar_thumb(c->y, c->y + c->rows * MFH + 4, c->top, c->n - c->rows));
		nug_fill(f->win, c->x + w + SBW - 2, c->y, c->x + w + SBW - 1, c->y + c->rows * MFH + 4,
			 NUG_BLACK);
	}
}

static void ctl_draw(struct form *f, int i)
{
	struct ctl *c = &f->c[i];
	int w = f->win;

	if (c->kind == C_LABEL) {
		stext(w, c->x, c->y + (FLD_H - SFH) / 2, c->label);
	} else if (c->kind == C_FIELD) {
		char s[MAXC];
		unsigned char inv[MAXC];
		int n = strlen(c->buf), k, j;

		memset(s, ' ', c->w);
		memset(inv, 0, c->w);
		if (i == f->focus)		/* (its selection, or the caret) */
			nf_cells(&f->tf, c->w, 1, s, inv);
		else
			memcpy(s, c->buf, n < c->w ? n : c->w);
		j = i == f->focus ? f->tf.len - f->tf.top : n;	/* (a password's: as stars) */
		for (k = 0; c->secret && k < c->w && k < j; k++)
			s[k] = '*';
		nug_frame(w, c->x, c->y, c->x + c->w * MFW + 6, c->y + FLD_H);
		for (k = 0; k < c->w; k = j) {	/* (runs: inverted, or not) */
			for (j = k + 1; j < c->w && inv[j] == inv[k]; j++)
				;
			mcells(w, c->x + 3 + k * MFW, c->y + 2, s + k, j - k, inv[k]);
		}
	} else if (c->kind == C_CHECK || c->kind == C_RADIO) {
		int y = c->y + 2, on = c->kind == C_CHECK ? *c->flag : *c->flag == c->val, k;

		nug_fill(w, c->x, y, c->x + 12, y + 12, NUG_WHITE);
		if (c->kind == C_CHECK) {
			nug_frame(w, c->x, y, c->x + 12, y + 12);
			if (on)
				for (k = 0; k < 10; k++) {
					nug_fill(w, c->x + 1 + k, y + 1 + k, c->x + 2 + k, y + 2 + k, NUG_BLACK);
					nug_fill(w, c->x + 10 - k, y + 1 + k, c->x + 11 - k, y + 2 + k, NUG_BLACK);
				}
		} else {		/* (round: a square's corners off) */
			nug_frame(w, c->x + 1, y, c->x + 11, y + 12);
			nug_frame(w, c->x, y + 1, c->x + 12, y + 11);
			nug_fill(w, c->x + 1, y + 1, c->x + 11, y + 11, NUG_WHITE);
			if (on)
				nug_fill(w, c->x + 3, y + 3, c->x + 9, y + 9, NUG_BLACK);
		}
		stext(w, c->x + 17, y + (12 - SFH) / 2 + 1, c->label);
	} else if (c->kind == C_LIST) {
		list_draw(f, c);
	} else {
		int x = c->x, y = c->y, x1 = x + c->w, y1 = y + 20, tw = sw(c->label), on = f->held == i;

		nug_fill(w, x - 3, y - 3, x1 + 3, y1 + 3, NUG_WHITE);
		nug_fill(w, x, y, x1, y1, on ? NUG_BLACK : NUG_WHITE);
		nug_frame(w, x, y, x1, y1);
		if (c->id == f->def) {
			nug_frame(w, x - 2, y - 2, x1 + 2, y1 + 2);
			nug_frame(w, x - 3, y - 3, x1 + 3, y1 + 3);
		}
		nug_text(w, x + (c->w - tw) / 2, y + (20 - SFH) / 2, NUG_SYSTEM,
			 on ? NUG_TEXT_WHITE : NUG_TEXT_BLACK, c->label, strlen(c->label));
	}
}

static void form_draw(struct form *f)
{
	int i;

	nug_fill(f->win, 0, 0, f->W, f->H, NUG_WHITE);
	for (i = 0; i < f->n; i++)
		ctl_draw(f, i);
}

/* the fields again (a list's row chosen: they're its now) */
static void form_fields(struct form *f)
{
	int i;

	for (i = 0; i < f->n; i++)
		if (f->c[i].kind == C_FIELD || f->c[i].kind == C_CHECK)
			ctl_draw(f, i);
}

static void form_focus(struct form *f, int i)
{
	int was = f->focus;

	f->focus = i;
	form_tf(f);
	if (was >= 0 && was != i)
		ctl_draw(f, was);
	ctl_draw(f, i);
}

static void form_tab(struct form *f, int d)
{
	int i = f->focus;

	do
		i = (i + d + f->n) % f->n;
	while (f->c[i].kind != C_FIELD && i != f->focus);
	form_focus(f, i);
}

static void form_key(struct form *f, const char *k, int n)
{
	int i, changed = 0, used;

	for (i = 0; i < n; i += used ? used : 1) {
		unsigned char ch = k[i];

		used = 0;
		if (ch == 033 && n == 1) {
			f->done(f->cancel);
			return;
		} else if (ch == '\r' || ch == '\n') {
			f->done(f->def);
			return;
		} else if (ch == '\t') {
			form_tab(f, nug_mods() & NUG_MOD_SHIFT ? -1 : 1);
		} else if (f->c[f->focus].kind != C_FIELD) {
			;
		} else if (ch == 'U' - '@') {
			nf_set(&f->tf, "");
			changed = 1;
		} else if (nf_key(&f->tf, k + i, n - i, &used))
			changed = 1;
	}
	if (changed)
		ctl_draw(f, f->focus);
}

static int ctl_at(struct form *f, int x, int y)
{
	int i;

	for (i = 0; i < f->n; i++) {
		struct ctl *c = &f->c[i];
		int x1 = c->kind == C_FIELD ? c->x + c->w * MFW + 6 : c->kind == C_BUTTON ? c->x + c->w :
			 c->kind == C_LIST ? c->x + c->w * MFW + 4 + (c->n > c->rows ? SBW : 0) :
			 c->kind == C_LABEL ? c->x : c->x + 17 + sw(c->label);
		int y1 = c->kind == C_BUTTON ? c->y + 20 : c->kind == C_LIST ? c->y + c->rows * MFH + 4 :
			 c->y + FLD_H;

		if (c->kind != C_LABEL && x >= c->x && x < x1 && y >= c->y && y < y1)
			return i;
	}
	return -1;
}

static void form_down(struct form *f, int x, int y, int clicks)
{
	int i = ctl_at(f, x, y);
	struct ctl *c;

	if (i < 0)
		return;
	c = &f->c[i];
	if (c->kind == C_FIELD) {	/* (a selection's start: dragged on) */
		if (i != f->focus)
			form_focus(f, i);
		if (nug_mods() & NUG_MOD_SHIFT)
			nf_shift(&f->tf, nf_cell_index(&f->tf, (x - c->x - 3 + MFW / 2) / MFW));
		else
			nf_down(&f->tf, nf_cell_index(&f->tf, (x - c->x - 3 + MFW / 2) / MFW), clicks);
		f->fdrag = 1;
		ctl_draw(f, i);
	} else if (c->kind == C_CHECK) {
		*c->flag = !*c->flag;
		ctl_draw(f, i);
	} else if (c->kind == C_RADIO) {
		int k;

		*c->flag = c->val;
		for (k = 0; k < f->n; k++)
			if (f->c[k].kind == C_RADIO && f->c[k].flag == c->flag)
				ctl_draw(f, k);
	} else if (c->kind == C_LIST) {
		int w = c->w * MFW + 4, h = c->rows * MFH + 4;

		if (c->n > c->rows && x >= c->x + w - 1) {	/* (its bar) */
			int ty = bar_thumb(c->y, c->y + h, c->top, c->n - c->rows), p = bar_hit(y, c->y, c->y + h, ty);

			c->top += p == H_UP ? -1 : p == H_DN ? 1 : p == H_PUP ? -c->rows : p == H_PDN ? c->rows : 0;
			if (c->top > c->n - c->rows)
				c->top = c->n - c->rows;
			if (c->top < 0)
				c->top = 0;
		} else {
			int r = (y - c->y - 2) / MFH;

			if (r >= 0 && r < c->rows && c->top + r < c->n) {
				*c->sel = c->top + r;
				if (f->picked)
					f->picked(*c->sel);
				form_fields(f);
			}
		}
		ctl_draw(f, i);
	} else if (c->kind == C_BUTTON) {
		f->held = i;
		ctl_draw(f, i);
	}
}

/* (a field's selection, dragged) */
static void form_drag(struct form *f, int x)
{
	struct ctl *c = &f->c[f->focus];

	if (c->kind == C_FIELD && nf_drag(&f->tf, nf_cell_index(&f->tf, (x - c->x - 3 + MFW / 2) / MFW)))
		ctl_draw(f, f->focus);
}

static void form_up(struct form *f, int x, int y)
{
	int i = f->held;

	f->fdrag = 0;
	if (i < 0)
		return;
	f->held = -1;
	ctl_draw(f, i);
	if (ctl_at(f, x, y) == i)
		f->done(f->c[i].id);
}

static int form_open(struct form *f, const char *title)
{
	int k;

	f->held = -1;
	for (k = 0; k < f->n && f->c[k].kind != C_FIELD; k++)
		;
	f->focus = k < f->n ? k : 0;
	form_tf(f);
	f->win = nug_window(f->W, f->H, NUG_REDRAWS, title);
	if (f->win < 0)
		note("-- Too many windows: close one first.");
	return f->win;
}

static void form_close(struct form *f)
{
	if (f->win >= 0)
		nug_close(f->win);
	f->win = -1;
}

static struct form *form_of(int w)
{
	return w < 0 ? NULL : fs.win == w ? &fs : fe.win == w ? &fe : fc.win == w ? &fc : NULL;
}

enum { B_SAVE = 1, B_CANCEL, B_CONNECT };

static int max_w(const char *const *t, int n)
{
	int i, m = 0;

	for (i = 0; i < n; i++)
		if (sw(t[i]) > m)
			m = sw(t[i]);
	return m;
}

/* ---- Settings: the font, colors, options, and the worlds ---- */

static int ed_world;

static const char *world_item(int i)
{
	return ed.w[i].name[0] ? ed.w[i].name : ed.w[i].host[0] ? ed.w[i].host : "-";
}

static int wf0;			/* the world's first field */

static void world_bind(int i)
{
	struct world *w = &ed.w[i];
	struct ctl *c = &fs.c[wf0];

	c[0].buf = w->name, c[1].buf = w->host, c[2].buf = w->port;
	c[3].buf = w->user, c[4].buf = w->pass;
	if (fs.focus >= wf0 && fs.focus < wf0 + 5)
		form_tf(&fs);
}

static void worlds_menu(void);
static void menus_now(void);

static void settings_done(int id)
{
	int i, relay;

	if (id == B_SAVE) {
		for (i = 0; i < NWORLD; i++)
			if (!ed.w[i].name[0] && ed.w[i].host[0])
				snprintf(ed.w[i].name, sizeof(ed.w[i].name), "%s", ed.w[i].host);
		relay = ed.font != cfg.font || ed.dark != cfg.dark || ed.colors != cfg.colors;
		cfg = ed;
		if (relay && win >= 0) {
			layout();
			draw_all();
			naws();
		}
		if (relay)
			map_draw();
		worlds_menu();
		prefs_save();
	}
	form_close(&fs);
}

static void settings_open(int which)
{
	static const char *const wl[] = { "Name", "Address", "Port", "Character", "Password" };
	struct form *f = &fs;
	int y, i, lx, fx, Wd = 470;

	if (f->win >= 0)
		return;
	ed = cfg;
	ed_world = which;
	f->n = 0;
	f->done = settings_done;
	f->picked = world_bind;
	f->def = B_SAVE, f->cancel = B_CANCEL;
	label(f, 8, 4, "Font:");
	for (i = 0; i < NFONT; i++)
		radio(f, 16 + (i % 2) * 150, 22 + (i / 2) * 16, &ed.font, i, fonts[i].name);
	check(f, 8, 60, &ed.dark, "White on black");
	check(f, 170, 60, &ed.colors, "Colored text in bold");
	check(f, 8, 76, &ed.echo, "Show what I type");
	check(f, 170, 76, &ed.mapwin, "Open the map on connecting");
	check(f, 8, 92, &ed.start, "Connect to the last world at start");
	label(f, 8, 114, "Worlds (the Worlds menu):");
	y = 134;
	list(f, 8, y, 16, NWORLD, NWORLD, &ed_world, world_item);
	lx = 8 + 16 * MFW + 4 + 14;
	fx = lx + max_w(wl, 5) + 10;
	for (i = 0; i < 5; i++)
		label(f, lx, y + i * 22, wl[i]);
	wf0 = f->n;
	field(f, fx, y, 20, NULL, sizeof(ed.w[0].name), 0);
	field(f, fx, y + 22, (Wd - fx - 14) / MFW, NULL, sizeof(ed.w[0].host), 0);
	field(f, fx, y + 44, 6, NULL, sizeof(ed.w[0].port), 0);
	field(f, fx, y + 66, 20, NULL, sizeof(ed.w[0].user), 0);
	field(f, fx, y + 88, 20, NULL, sizeof(ed.w[0].pass), 1);
	world_bind(which);
	f->W = Wd;
	f->H = y + NWORLD * MFH + 4 + 10;	/* (the list's bottom; the buttons beside it) */
	button(f, Wd - 196, f->H - 34, 84, "Cancel", B_CANCEL);
	button(f, Wd - 96, f->H - 34, 84, "Save", B_SAVE);
	form_open(f, "NugMUD Settings");
	if (which && f->win >= 0)
		form_focus(f, wf0 + 1);
}

/* ---- Aliases, Triggers: a list, and the one chosen's fields ---- */

static int ed_kind, ed_sel;		/* 0 aliases, 1 triggers */
static char ebuf[2][160];

static const char *edit_item(int i)
{
	static char s[40];

	if (ed_kind == 0)
		snprintf(s, sizeof(s), "%s", ed.a[i].name[0] ? ed.a[i].name : "-");
	else
		snprintf(s, sizeof(s), "%s", ed.t[i].pat[0] ? ed.t[i].pat : "-");
	return s;
}

static void edit_bind(int i)
{
	struct ctl *c = fe.c;
	int k;

	for (k = 0; k < fe.n; k++, c++) {
		if (c->id == 101)
			c->buf = ed_kind ? ed.t[i].pat : ed.a[i].name;
		else if (c->id == 102)
			c->buf = ed_kind ? ed.t[i].cmd : ed.a[i].cmd;
		else if (c->id == 103)
			c->flag = &ed.t[i].bold;
		else if (c->id == 104)
			c->flag = &ed.t[i].beep;
		else if (c->id == 105)
			c->flag = &ed.t[i].gag;
	}
	form_tf(&fe);
}

static void edit_done(int id)
{
	if (id == B_SAVE) {
		memcpy(cfg.a, ed.a, sizeof(cfg.a));
		memcpy(cfg.t, ed.t, sizeof(cfg.t));
		prefs_save();
	}
	form_close(&fe);
}

static void edit_open(int kind)
{
	struct form *f = &fe;
	int x, y = 8, k, fx;

	if (f->win >= 0)
		return;
	ed = cfg;
	ed_kind = kind;
	ed_sel = 0;
	(void)ebuf;
	f->n = 0;
	f->done = edit_done;
	f->picked = edit_bind;
	f->def = B_SAVE, f->cancel = B_CANCEL;
	list(f, 8, y, 16, 14, kind ? NTRIG : NALIAS, &ed_sel, edit_item);
	x = 8 + 16 * MFW + 4 + SBW + 14;
	if (!kind) {
		static const char *const l[] = { "Alias", "Sends" };

		fx = x + max_w(l, 2) + 10;
		label(f, x, y, "Alias");
		field(f, fx, y, 14, NULL, sizeof(ed.a[0].name), 0)->id = 101;
		label(f, x, y + 24, "Sends");
		field(f, fx, y + 24, (440 - fx - 14) / MFW, NULL, sizeof(ed.a[0].cmd), 0)->id = 102;
		label(f, x, y + 54, "Typed as its first word, it sends");
		label(f, x, y + 70, "instead: $1, $2... the words after");
		label(f, x, y + 86, "it, $* all of them; ; between");
		label(f, x, y + 102, "commands. \"k\" sending \"kill $1\":");
		label(f, x, y + 118, "\"k rat\" sends \"kill rat\".");
	} else {
		static const char *const l[] = { "When a line has", "Send" };

		fx = x;
		label(f, x, y, l[0]);
		field(f, fx, y + 18, (440 - fx - 14) / MFW, NULL, sizeof(ed.t[0].pat), 0)->id = 101;
		label(f, x, y + 42, l[1]);
		field(f, fx, y + 60, (440 - fx - 14) / MFW, NULL, sizeof(ed.t[0].cmd), 0)->id = 102;
		check(f, x, y + 86, &ed.t[0].bold, "Make the line bold")->id = 103;
		check(f, x, y + 102, &ed.t[0].beep, "Beep")->id = 104;
		check(f, x, y + 118, &ed.t[0].gag, "Hide the line")->id = 105;
		label(f, x, y + 140, "* stands for anything: what it");
		label(f, x, y + 156, "matched is $1, $2... in Send.");
	}
	k = 8 + 14 * MFH + 4;
	f->W = 440;
	f->H = k + 40;
	button(f, f->W - 196, f->H - 28, 84, "Cancel", B_CANCEL);
	button(f, f->W - 96, f->H - 28, 84, "Save", B_SAVE);
	edit_bind(0);
	form_open(f, kind ? "Triggers" : "Aliases");
}

/* ---- Custom: a world not in the menu ---- */

static char cu_host[64], cu_port[6];

static void custom_done(int id)
{
	if (id == B_CONNECT && cu_host[0]) {
		struct world w;
		char keep[80];

		memset(&w, 0, sizeof(w));
		snprintf(w.host, sizeof(w.host), "%s", cu_host);
		snprintf(w.port, sizeof(w.port), "%s", cu_port[0] ? cu_port : "23");
		snprintf(keep, sizeof(keep), "%s:%s", w.host, w.port);
		snprintf(custom, sizeof(custom), "%s", keep);
		form_close(&fc);
		connect_to(&w, -1, keep);
		return;
	}
	form_close(&fc);
}

static void custom_open(void)
{
	struct form *f = &fc;
	char *c;

	if (f->win >= 0)
		return;
	snprintf(cu_host, sizeof(cu_host), "%s", custom);
	strcpy(cu_port, "23");
	if ((c = strchr(cu_host, ':'))) {
		*c = 0;
		snprintf(cu_port, sizeof(cu_port), "%s", c + 1);
	}
	f->n = 0;
	f->done = custom_done;
	f->picked = NULL;
	f->def = B_CONNECT, f->cancel = B_CANCEL;
	label(f, 10, 8, "Address");
	field(f, 90, 8, 30, cu_host, sizeof(cu_host), 0);
	label(f, 10, 30, "Port");
	field(f, 90, 30, 6, cu_port, sizeof(cu_port), 0);
	f->W = 300, f->H = 90;
	button(f, 300 - 196, 60, 84, "Cancel", B_CANCEL);
	button(f, 300 - 96, 60, 84, "Connect", B_CONNECT);
	form_open(f, "Connect to a World");
}

/* ==== the settings on the disk: NugPrefs:MUD ==== */

#define PREFS_TMP	"/tmp/.nugmud"

static void cfg_defaults(void)
{
	int i;

	memset(&cfg, 0, sizeof(cfg));
	cfg.font = 1;
	cfg.colors = cfg.echo = cfg.mapwin = cfg.start = 1;
	for (i = 0; i < (int)(sizeof(def_world) / sizeof(def_world[0])); i++)
		cfg.w[i] = def_world[i];
	strcpy(cfg.a[0].name, "k");
	strcpy(cfg.a[0].cmd, "kill $1");
}

/* field i of a line's tab-separated fields (f: their starts), into d */
static void fcopy(char *d, int max, char **f, int nf, int i)
{
	snprintf(d, max, "%s", i < nf ? f[i] : "");
}

static int split(char *s, char **f, int max)
{
	int n = 0;

	f[n++] = s;
	while (n < max && (s = strchr(s, '\t'))) {
		*s++ = 0;
		f[n++] = s;
	}
	return n;
}

static void prefs_load(void)
{
	static char b[16384];
	char *p, *e, *v, *f[6];
	int fd, n = 0, worlds = 0, aliases = 0, nf, i;

	unlink(PREFS_TMP);
	if (nug_disk("c\t@0:NugPrefs:MUD\t" PREFS_TMP, NULL, NULL) < 0)
		return;
	if ((fd = open(PREFS_TMP, O_RDONLY)) >= 0) {
		n = read(fd, b, sizeof(b) - 1);
		close(fd);
	}
	unlink(PREFS_TMP);
	b[n > 0 ? n : 0] = 0;
	for (p = b; *p; p = e) {
		e = p + strcspn(p, "\n");
		if (*e)
			*e++ = 0;
		if (!(v = strchr(p, '=')))
			continue;
		*v++ = 0;
		if (!strcmp(p, "font"))
			cfg.font = atoi(v) >= 0 && atoi(v) < NFONT ? atoi(v) : 1;
		else if (!strcmp(p, "opts") && strlen(v) >= 5) {
			cfg.dark = v[0] == '1', cfg.colors = v[1] == '1', cfg.echo = v[2] == '1';
			cfg.mapwin = v[3] == '1', cfg.start = v[4] == '1';
		} else if (!strcmp(p, "last"))
			snprintf(last_world, sizeof(last_world), "%s", v);
		else if (!strcmp(p, "custom"))
			snprintf(custom, sizeof(custom), "%s", v);
		else if (!strcmp(p, "size"))
			sscanf(v, "%d,%d", &pref_w, &pref_h);
		else if (!strcmp(p, "map"))
			sscanf(v, "%d,%d", &map_w, &map_h);
		else if (!strcmp(p, "worlds")) {
			if (!worlds++)
				memset(cfg.w, 0, sizeof(cfg.w));
		} else if (!strcmp(p, "aliases")) {
			if (!aliases++)
				memset(cfg.a, 0, sizeof(cfg.a));
		} else if (p[0] == 'w' && (i = atoi(p + 1)) >= 0 && i < NWORLD) {
			struct world *w = &cfg.w[i];

			nf = split(v, f, 5);
			fcopy(w->name, sizeof(w->name), f, nf, 0);
			fcopy(w->host, sizeof(w->host), f, nf, 1);
			fcopy(w->port, sizeof(w->port), f, nf, 2);
			fcopy(w->user, sizeof(w->user), f, nf, 3);
			fcopy(w->pass, sizeof(w->pass), f, nf, 4);
		} else if (p[0] == 'a' && (i = atoi(p + 1)) >= 0 && i < NALIAS) {
			nf = split(v, f, 2);
			fcopy(cfg.a[i].name, sizeof(cfg.a[i].name), f, nf, 0);
			fcopy(cfg.a[i].cmd, sizeof(cfg.a[i].cmd), f, nf, 1);
		} else if (p[0] == 't' && (i = atoi(p + 1)) >= 0 && i < NTRIG) {
			nf = split(v, f, 3);
			fcopy(cfg.t[i].pat, sizeof(cfg.t[i].pat), f, nf, 0);
			fcopy(cfg.t[i].cmd, sizeof(cfg.t[i].cmd), f, nf, 1);
			if (nf > 2) {
				cfg.t[i].bold = strchr(f[2], 'b') != NULL;
				cfg.t[i].beep = strchr(f[2], 'p') != NULL;
				cfg.t[i].gag = strchr(f[2], 'h') != NULL;
			}
		}
	}
}

static void prefs_save(void)
{
	static char b[16384];
	int fd, l, i;

	l = snprintf(b, sizeof(b), "font=%d\nopts=%d%d%d%d%d\nlast=%s\ncustom=%s\nsize=%d,%d\n"
		     "map=%d,%d\nworlds=\naliases=\n", cfg.font, cfg.dark, cfg.colors, cfg.echo,
		     cfg.mapwin, cfg.start, last_world, custom, pref_w, pref_h, map_w, map_h);
	for (i = 0; i < NWORLD && l < (int)sizeof(b) - 300; i++) {
		struct world *w = &cfg.w[i];

		if (w->name[0] || w->host[0])
			l += snprintf(b + l, sizeof(b) - l, "w%d=%s\t%s\t%s\t%s\t%s\n", i, w->name, w->host,
				      w->port, w->user, w->pass);
	}
	for (i = 0; i < NALIAS && l < (int)sizeof(b) - 300; i++)
		if (cfg.a[i].name[0])
			l += snprintf(b + l, sizeof(b) - l, "a%d=%s\t%s\n", i, cfg.a[i].name, cfg.a[i].cmd);
	for (i = 0; i < NTRIG && l < (int)sizeof(b) - 300; i++)
		if (cfg.t[i].pat[0])
			l += snprintf(b + l, sizeof(b) - l, "t%d=%s\t%s\t%s%s%s-\n", i, cfg.t[i].pat,
				      cfg.t[i].cmd, cfg.t[i].bold ? "b" : "", cfg.t[i].beep ? "p" : "",
				      cfg.t[i].gag ? "h" : "");
	fd = open(PREFS_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0)
		return;
	l = write(fd, b, l) == l;
	close(fd);
	if (l) {
		nug_disk("k\t@0:NugPrefs", NULL, NULL);
		nug_disk("x\t@0:NugPrefs:MUD", NULL, NULL);
		nug_disk("c\t" PREFS_TMP "\t@0:NugPrefs:MUD", NULL, NULL);
		nug_disk("f\t@0", NULL, NULL);
	}
	unlink(PREFS_TMP);
}

/* ==== menus ==== */

static int m_worlds, m_map;
enum { ID_SETTINGS = 80, ID_ALIASES, ID_TRIGGERS, ID_LOG, ID_DISC = 90, ID_CUSTOM, ID_EDITW,
       ID_WORLD = 100, ID_MAP = 150, ID_MAPCLEAR };

static void worlds_menu(void)
{
	int i;

	nug_menu_clear(m_worlds);
	for (i = 0; i < NWORLD; i++)
		if (cfg.w[i].host[0])
			nug_item(m_worlds, cfg.w[i].name[0] ? cfg.w[i].name : cfg.w[i].host, ID_WORLD + i, 0);
	nug_item(m_worlds, "Custom...", ID_CUSTOM, 'K');
	nug_item(m_worlds, "-", 0, 0);
	nug_item(m_worlds, "Edit Worlds...", ID_EDITW, 0);
	nug_item(m_worlds, "-", 0, 0);
	nug_item(m_worlds, "Disconnect", ID_DISC, 0);
	nug_item_enable(ID_DISC, sock >= 0);
}

static void menus_now(void)
{
	nug_item_check(ID_LOG, log_fd >= 0);
	nug_item_check(ID_MAP, mwin >= 0);
	nug_item_enable(ID_DISC, sock >= 0);
}

static const char help_text[] =
	"NugMUD\n"
	"Choose a world from the Worlds menu (Settings: your own, with a\n"
	"character and password sent when the MUD asks). Type commands\n"
	"below; Up and Down bring back ones typed, Shift-Up and Shift-Down\n"
	"scroll. ; between commands sends each.\n"
	"\n"
	"The map (Map > Show Map) draws each room you walk into; click one\n"
	"to walk there. It's kept for each of the Worlds menu's worlds.\n"
	"\n"
	".3n2e          walks 3 north, 2 east (ne, nw, se, sw, u, d too)\n"
	"/walk name     walks to the nearest room on the map called that\n"
	"/connect host port   /disconnect   /map\n"
	"File > Aliases and Triggers: your own commands, and actions on\n"
	"what the MUD says. File > Log Session saves what's shown onto\n"
	"the apps disk (NugMUD Logs) when it's turned off.";

/* ==== events ==== */

static struct { int on, part, y, dy; long long next; } held;

static void bar_step(void)
{
	int m = text_max(), ty = bar_thumb(BAR_Y0, BAR_Y1, m - sb, m);

	if (held.part != bar_hit(held.y, BAR_Y0, BAR_Y1, ty))
		return;
	text_to(sb + (held.part == H_UP ? 1 : held.part == H_DN ? -1 :
		      held.part == H_PUP ? rows - 1 : -(rows - 1)));
}

static void clicked(int x, int y, int clicks)
{
	if (x >= sbx && y >= BAR_Y0 && y < BAR_Y1) {
		int m = text_max(), ty = bar_thumb(BAR_Y0, BAR_Y1, m - sb, m);

		held.on = 1;
		held.y = y;
		held.part = bar_hit(y, BAR_Y0, BAR_Y1, ty);
		held.dy = y - ty;
		held.next = now_ms() + 350;
		if (held.part != H_THUMB && held.part != H_NONE)
			bar_step();
		return;
	}
	if (y >= iny - 2 && x < W - SBW) {	/* (a selection's start: dragged on) */
		int i = nf_cell_index(&inf, (x - MX + FW / 2) / FW - 2);

		if (nug_mods() & NUG_MOD_SHIFT)
			nf_shift(&inf, i);
		else
			nf_down(&inf, i, clicks);
		idrag = 1;
	}
}

static void dragged(int y)
{
	int m = text_max(), track = BAR_Y1 - BAR_Y0 - 3 * SBW;

	held.y = y;
	if (held.part != H_THUMB || track <= 0 || m <= 0)
		return;
	text_to(m - (int)(((long)(y - held.dy - BAR_Y0 - SBW) * m + track / 2) / track));
}

static int handle(struct nug_event *e)
{
	struct form *f = form_of(e->win);
	int mw = mwin >= 0 && e->win == mwin, main_w = e->win == win;

	switch (e->type) {
	case NUG_EXPOSE:
		if (main_w)
			flush();
		nug_clip(e->win, e->x, e->y, e->x1, e->y1);
		if (main_w)
			draw_part(e->x, e->y, e->x1, e->y1);
		else if (mw)
			map_draw();
		else if (f)
			form_draw(f);
		nug_clip_off();
		break;
	case NUG_SIZE:
		if (main_w) {
			W = pref_w = e->x, H = pref_h = e->y;
			layout();
			draw_all();
			naws();
		} else if (mw) {
			mW = map_w = e->x, mH = map_h = e->y;
			map_layout();
			map_draw();
		}
		break;
	case NUG_KEY:
		if (f)
			form_key(f, e->key, e->n);
		else
			typed(e->key, e->n);
		break;
	case NUG_DOWN:
		held.on = 0;
		if (f)
			form_down(f, e->x, e->y, e->clicks);
		else if (mw)
			map_click(e->x, e->y);
		else if (main_w)
			clicked(e->x, e->y, e->clicks);
		break;
	case NUG_DRAG:
		if (held.on)
			dragged(e->y);
		else if (f && f->fdrag)
			form_drag(f, e->x);
		else if (main_w && idrag && nf_drag(&inf, nf_cell_index(&inf, (e->x - MX + FW / 2) / FW - 2)))
			draw_input();
		break;
	case NUG_UP:
		held.on = 0;
		idrag = 0;
		if (f)
			form_up(f, e->x, e->y);
		break;
	case NUG_MENU:
		if (e->x >= ID_WORLD && e->x < ID_WORLD + NWORLD) {
			struct world *w = &cfg.w[e->x - ID_WORLD];

			connect_to(w, e->x - ID_WORLD, w->name[0] ? w->name : w->host);
		} else if (e->x == ID_CUSTOM)
			custom_open();
		else if (e->x == ID_EDITW)
			settings_open(wslot > 0 ? wslot : 0);
		else if (e->x == ID_SETTINGS)
			settings_open(0);
		else if (e->x == ID_ALIASES)
			edit_open(0);
		else if (e->x == ID_TRIGGERS)
			edit_open(1);
		else if (e->x == ID_DISC)
			disconnect(NULL);
		else if (e->x == ID_LOG) {
			if (log_fd >= 0)
				log_save();
			else {
				log_start();
				if (log_fd >= 0)
					note("-- Logging: File > Log Session again saves it onto the apps disk.");
			}
			status_now();
		} else if (e->x == ID_MAP) {
			if (mwin >= 0)
				map_close();
			else
				map_open();
		} else if (e->x == ID_MAPCLEAR) {
			map_clear();
			note("-- The map of %s is cleared.", wname[0] ? wname : "this world");
			map_draw();
			status_now();
		} else if (e->x == NUG_MPASTE && f && f->c[f->focus].kind == C_FIELD) {
			nf_paste(&f->tf);
			ctl_draw(f, f->focus);
		} else if (e->x == NUG_MPASTE)
			paste();
		else if (e->x >= NUG_MCUT && e->x <= NUG_MSELALL && (!f || f->c[f->focus].kind == C_FIELD)) {
			struct nf *t = f ? &f->tf : &inf;	/* (Cut, Copy, Clear, Select All) */

			if (!inf.s)
				nf_init(&inf, in, sizeof(in));
			if ((f ? f->c[f->focus].secret : pw_now()) && (e->x == NUG_MCUT || e->x == NUG_MCOPY))
				;		/* (a password stays put) */
			else if (e->x == NUG_MCUT)
				nf_cut(t);
			else if (e->x == NUG_MCOPY)
				nf_copy(t);
			else if (e->x == NUG_MCLEAR)
				nf_clear(t);
			else if (e->x == NUG_MSELALL)
				nf_all(t);
			if (f)
				ctl_draw(f, f->focus);
			else
				draw_input();
		}
		menus_now();
		break;
	case NUG_CLOSED:
		if (f) {
			f->win = -1;
			break;
		}
		if (mw) {
			mwin = -1;
			menus_now();
			break;
		}
		if (main_w) {
			win = -1;
			return -1;
		}
		break;
	}
	return 0;
}

int main(void)
{
	struct nug_event e;
	int i, sw0, sh0;

	if (nug_init() < 0)
		return 1;
	MFW = nug_text_w(NUG_MONO, "m", 1);
	MFH = nug_font_h(NUG_MONO);
	SFH = nug_font_h(NUG_SYSTEM);
	srand(time(NULL) ^ getpid());
	cfg_defaults();
	prefs_load();
	FW = fonts[cfg.font].w;
	FH = fonts[cfg.font].h;
	nug_about("NugMUD\nA MUD client, with a map. Part of Nugget Linux.");
	nug_help("NugMUD", help_text);
	nug_item(NUG_FILE, "Settings...", ID_SETTINGS, 0);
	nug_item(NUG_FILE, "Aliases...", ID_ALIASES, 0);
	nug_item(NUG_FILE, "Triggers...", ID_TRIGGERS, 0);
	nug_item(NUG_FILE, "-", 0, 0);
	nug_item(NUG_FILE, "Log Session", ID_LOG, 'L');
	nug_item(NUG_FILE, "-", 0, 0);
	m_worlds = nug_menu("Worlds");
	worlds_menu();
	m_map = nug_menu("Map");
	nug_item(m_map, "Show Map", ID_MAP, 'M' - 1);	/* (Command-L, -M taken: none) */
	nug_item(m_map, "-", 0, 0);
	nug_item(m_map, "Clear This Map", ID_MAPCLEAR, 0);
	nug_item_enable(NUG_MPASTE, 1);
	nug_item_enable(NUG_MCUT, 1);	/* (the line typed's, or a field's) */
	nug_item_enable(NUG_MCOPY, 1);
	nug_item_enable(NUG_MCLEAR, 1);
	nug_item_enable(NUG_MSELALL, 1);
	menus_now();
	/* (80 columns, or what fits centered: a window's left is on a byte,
	 * so on the Plus 496 wide, at 8, is centered -- 504 hung off the right) */
	W = MX + 80 * FW + SBW;
	if (W > nug_screen_w - 16)
		W = nug_screen_w - 16;
	H = nug_screen_h - 56;
	if (pref_w >= MINW && pref_h >= MINH)
		W = pref_w, H = pref_h;
	if (W > nug_screen_w - 8)
		W = nug_screen_w - 8;
	if (H > nug_screen_h - 48)
		H = nug_screen_h - 48;
	sw0 = pref_w = W, sh0 = pref_h = H;
	/*
	 * Not NUG_REDRAWS: the desktop keeps the window's picture, so a scroll
	 * under the map is done in it whole, and nothing's asked for again (the
	 * rows coming out from under the map were drawn again at each scroll,
	 * and each row drawn a part at a time around it).
	 */
	win = nug_window(W, H, NUG_GROW | NUG_OWN_GROW, "NugMUD");
	if (win < 0)
		return 1;
	nug_min_size(win, MINW, MINH);
	layout();
	draw_all();
	note("-- Welcome to NugMUD. Choose a world from the Worlds menu.");
	if (cfg.start && last_world[0]) {
		for (i = 0; i < NWORLD; i++)
			if (cfg.w[i].host[0] && (!strcmp(last_world, cfg.w[i].name) ||
						 !strcmp(last_world, cfg.w[i].host)))
				break;
		if (i < NWORLD)
			connect_to(&cfg.w[i], i, NULL);
	}
	for (;;) {
		fd_set r, w;
		struct timeval tv = { 1, 0 };
		int fd = nug_fd(), m = fd;

		if (nug_queued()) {
			if (nug_event(&e, 0) > 0 && handle(&e) < 0)
				break;
			continue;
		}
		if (held.on && held.part != H_THUMB && now_ms() >= held.next) {
			bar_step();
			held.next = now_ms() + (held.part == H_UP || held.part == H_DN ? 60 : 150);
		}
		if (state == 2 && cfg.mapwin && mwin < 0 && here >= 0 && !map_w) {
			map_open();	/* (the first room seen, the first time) */
			menus_now();
		}
		if (log_fd >= 0 && log_len > 120000) {	/* (a long one: saved, and another begun) */
			log_save();
			log_start();
		}
		/*
		 * Drawn at most every quarter second while the MUD's still
		 * sending (a fight's lines: the screen's rows rendered once for
		 * all that came, not again for each read of it).
		 */
		if (state != 2 || sock < 0 || now_ms() - last_flush >= 250 || !sock_ready()) {
			flush();
			last_flush = now_ms();
		}
		FD_ZERO(&r);
		FD_ZERO(&w);
		FD_SET(fd, &r);
		if (sock >= 0) {
			FD_SET(sock, state == 1 && !looking ? &w : &r);
			if (sock > m)
				m = sock;
		}
		if (held.on && held.part != H_THUMB) {
			long long d = held.next - now_ms();

			if (d < 0)
				d = 0;
			tv.tv_sec = d / 1000;
			tv.tv_usec = d % 1000 * 1000;
		}
		nug_show();
		if (select(m + 1, &r, &w, NULL, &tv) < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (sock >= 0 && looking) {
			if (FD_ISSET(sock, &r))
				dns_answer();
			else if (now_ms() - conn_t0 > 2000) {
				if (tries++ < 3) {
					note("-- No answer from the name server yet...");
					dns_send();
				} else {
					note("-- The name server didn't answer. Is the network up?");
					close(sock);
					sock = -1;
					looking = state = 0;
					status_now();
				}
			}
		} else if (sock >= 0 && state == 1) {
			if (FD_ISSET(sock, &w))
				connected();
			else if (now_ms() - conn_t0 > 20000) {
				note("-- No answer from %s.", host);
				close(sock);
				sock = -1;
				state = 0;
				status_now();
			}
		} else if (sock >= 0 && FD_ISSET(sock, &r)) {
			/* all that's come, before it's drawn (a fight's lines, a
			 * scroll for them all): read while there's more, for up to
			 * a tenth of a second */
			long long t0 = now_ms();

			do
				read_sock();
			while (sock >= 0 && state == 2 && now_ms() - t0 < 100 && sock_ready());
		}
		if (FD_ISSET(fd, &r)) {
			i = nug_event(&e, 0);
			if (i < 0 || (i > 0 && handle(&e) < 0))
				break;
		}
	}
	map_close();
	form_close(&fs);
	form_close(&fe);
	form_close(&fc);
	disconnect(NULL);
	map_save();
	log_save();
	if (pref_w != sw0 || pref_h != sh0 || mwin >= 0)
		prefs_save();
	return 0;
}
