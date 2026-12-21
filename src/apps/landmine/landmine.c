/*
 * Landmine: Microwindows' game (src/demos/nanox/nxmine.c, by David I.
 * Bell; its README.landmine), its rules as they were, made again for the
 * SDK (nugapp.h) and black and white: an app of its own, which on the Lisa
 * lives in the ProFile's Games folder.
 *
 * Walk from the top left corner of the board to the bottom right. Each
 * cell you've stood on shows how many mines are next to it (of its eight
 * neighbors); you may step onto any cell next to one you've stood on.
 * Step on a mine and it takes a leg (and is gone); lose both and the game
 * is lost. There is always a way through, and none next to the start.
 *
 * Shift-click (or the Mark button, then a click) marks a cell you think
 * has a mine, so you can't step there by mistake; again, the mark goes.
 * At the end the mines are shown, and marks that were wrong are crossed.
 * N or New Game starts again; Command-Q and -W close.
 */
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include "nugapp.h"

#define SIZE	15			/* cells a side */
#define MINES	(SIZE * SIZE * 15 / 100)
#define FULL	(SIZE + 2)		/* with an edge round it */
#define POS(r, c)	((r) * FULL + (c))

/* a cell */
#define C_MINE		0x01
#define C_EDGE		0x02
#define C_OLD		0x04		/* stood on: count is its number */
#define C_MARK		0x08		/* marked as a mine */
#define C_REACH		0x10		/* (checkpath's) */
#define C_SHOW		0x20		/* the game's over: a mine, shown */
#define C_WRONG		0x40		/* the game's over: marked, no mine */

static unsigned char cell[FULL * FULL], count[FULL * FULL];
static const int around[8] = { -FULL - 1, -FULL, -FULL + 1, -1, 1, FULL - 1, FULL, FULL + 1 };
static int playing, legs, steps, marking, held;
static int won2, won1, lost;

/* the layout: cells look square on the Lisa (its pixels are tall) too */
static int win, cw = 18, ch = 18, bx = 8, by = 8, px, pw = 124, ww, wh, fh;
#define BTN_H	20
#define NEW_Y	8
#define MARK_Y	(NEW_Y + BTN_H + 8)
#define STAT_Y	(MARK_Y + BTN_H + 14)

/* ---- the rules (nxmine.c's) ---- */

/* with a mine at pos, is there still a way from start to end? (if not,
 * it isn't put there) */
static int checkpath(int pos)
{
	int end = POS(SIZE, SIZE), i, p, n = 0, more;

	cell[pos] |= C_MINE;
	for (i = 0; i < 8; i++)
		if (cell[pos + around[i]] & (C_MINE | C_EDGE))
			n++;
	if (n < 2)			/* (fewer than two: it can't block) */
		return 1;
	for (p = 0; p < FULL * FULL; p++)
		cell[p] &= ~C_REACH;
	cell[POS(1, 1)] |= C_REACH;
	do {
		more = 0;
		for (p = POS(1, 1); p <= end; p++)
			if (cell[p] & C_REACH)
				for (i = 0; i < 8; i++)
					if (!(cell[p + around[i]] & (C_MINE | C_REACH | C_EDGE))) {
						cell[p + around[i]] |= C_REACH;
						more = 1;
					}
		if (cell[end] & C_REACH)
			return 1;
	} while (more);
	cell[pos] &= ~C_MINE;
	return 0;
}

static int mines_next(int pos)
{
	int i, n = 0;

	for (i = 0; i < 8; i++)
		if (cell[pos + around[i]] & C_MINE)
			n++;
	return n;
}

static void new_game(void)
{
	int r, c, n = 0, pos;

	for (r = 0; r < FULL; r++)
		for (c = 0; c < FULL; c++)
			cell[POS(r, c)] = (r == 0 || c == 0 || r == FULL - 1 || c == FULL - 1) ? C_EDGE : 0;
	while (n < MINES) {
		do
			r = (rand() / 16) % (SIZE * SIZE + 1);
		while (r == SIZE * SIZE);
		pos = POS(r / SIZE + 1, r % SIZE + 1);
		if (pos == POS(1, 1) || pos == POS(1, 2) || pos == POS(2, 1) || pos == POS(2, 2) ||
		    pos == POS(SIZE, SIZE))
			continue;
		if (!(cell[pos] & C_MINE) && checkpath(pos))
			n++;
	}
	cell[POS(1, 1)] |= C_OLD;
	count[POS(1, 1)] = mines_next(POS(1, 1));
	playing = 1;
	legs = 2;
	steps = 0;
	marking = 0;
}

/* ---- drawing ---- */

static void text(int x, int y, const char *s, int color)
{
	nug_text(win, x, y, NUG_SYSTEM, color, s, strlen(s));
}

/* a filled ellipse in the box (rows of fills) */
static void disc(int x0, int y0, int x1, int y1, int pat)
{
	int rx = (x1 - x0) / 2, ry = (y1 - y0) / 2, cx = x0 + rx, cy = y0 + ry, dy;

	for (dy = -ry; dy <= ry; dy++) {
		int h = rx;

		while (h > 0 && (long)h * h * ry * ry + (long)dy * dy * rx * rx > (long)rx * rx * ry * ry)
			h--;
		nug_fill(win, cx - h, cy + dy, cx + h + 1, cy + dy + 1, pat);
	}
}

static void cell_box(int pos, int *x0, int *y0)
{
	*x0 = bx + (pos % FULL - 1) * cw;
	*y0 = by + (pos / FULL - 1) * ch;
}

static void draw_cell(int pos)
{
	int x0, y0, c = cell[pos];

	cell_box(pos, &x0, &y0);
	/* (not stood on: a light dotted gray, so the numbers stand out) */
	static const unsigned char dots[8] = { 0x88, 0x00, 0x22, 0x00, 0x88, 0x00, 0x22, 0x00 };

	if (c & C_OLD)
		nug_fill(win, x0, y0, x0 + cw, y0 + ch, NUG_WHITE);
	else
		nug_fill_pat(win, x0, y0, x0 + cw, y0 + ch, dots);
	nug_frame(win, x0, y0, x0 + cw + 1, y0 + ch + 1);
	if (c & C_OLD) {
		char s[2] = { '0' + count[pos], 0 };

		if (count[pos])
			text(x0 + (cw - nug_text_w(NUG_SYSTEM, s, 1)) / 2 + 1, y0 + (ch - fh) / 2 + 1,
			     s, NUG_TEXT_BLACK);
	} else if (c & (C_MARK | C_SHOW)) {
		nug_fill(win, x0 + 2, y0 + 2, x0 + cw - 1, y0 + ch - 1, NUG_WHITE);
		disc(x0 + 4, y0 + 3, x0 + cw - 3, y0 + ch - 2, NUG_BLACK);
		if (c & C_WRONG) {		/* (marked, but no mine: crossed) */
			int t, n = ch - 5;

			for (t = 0; t <= n; t++) {
				int y = y0 + 2 + t, xa = x0 + 2 + t * (cw - 5) / n,
				    xb = x0 + cw - 3 - t * (cw - 5) / n;

				nug_fill(win, xa, y, xa + 2, y + 1, NUG_INVERT);
				nug_fill(win, xb - 1, y, xb + 1, y + 1, NUG_INVERT);
			}
		}
	}
	if (pos == POS(SIZE, SIZE) && !(c & C_OLD))	/* the way out: a box in it */
		nug_frame(win, x0 + 4, y0 + 3, x0 + cw - 3, y0 + ch - 2);
}

static void button(int y, const char *t, int on)
{
	nug_fill(win, px, y, px + pw, y + BTN_H, on ? NUG_BLACK : NUG_WHITE);
	nug_frame(win, px, y, px + pw, y + BTN_H);
	text(px + (pw - nug_text_w(NUG_SYSTEM, t, strlen(t))) / 2, y + (BTN_H - fh) / 2, t,
	     on ? NUG_TEXT_WHITE : NUG_TEXT_BLACK);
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

static void line(int i, const char *a, long v, int show)
{
	char s[40];

	strcpy(s, a);
	if (show)
		num(s + strlen(s), v);
	text(px, STAT_Y + i * (fh + 3), s, NUG_TEXT_BLACK);
}

static void draw_panel(void)
{
	nug_fill(win, px, 0, ww, wh, NUG_WHITE);
	button(NEW_Y, "New Game", held == 1);
	button(MARK_Y, marking ? "Marking: on" : "Mark", marking || held == 2);
	line(0, !playing ? (legs ? "You made it!" : "Blown up.") : "Legs: ", legs, playing);
	line(1, "Steps: ", steps, 1);
	line(3, "Won, two legs: ", won2, 1);
	line(4, "Won, one leg: ", won1, 1);
	line(5, "Lost: ", lost, 1);
	text(px, wh - fh - 6, "Shift-click: mark", NUG_TEXT_BLACK);
}

static void draw_all(void)
{
	int r, c;

	nug_fill(win, 0, 0, px, wh, NUG_WHITE);
	nug_frame(win, bx - 2, by - 2, bx + SIZE * cw + 3, by + SIZE * ch + 3);
	for (r = 1; r <= SIZE; r++)
		for (c = 1; c <= SIZE; c++)
			draw_cell(POS(r, c));
	draw_panel();
}

/* ---- playing ---- */

static void game_over(void)
{
	int p;

	playing = 0;
	if (legs)		/* (made it: a rising arpeggio) */
		nug_play(legs == 2 ? "T180 V6 C5/16 E5/16 G5/16 C6/8 E6/16 G6/4"
				   : "T180 V5 C5/16 E5/16 G5/16 C6/4");
	else			/* (blown up: a short falling phrase, after the thud) */
		nug_play("T120 V5 R/8 E4/8 C4/8 A3/4");
	if (legs == 2)
		won2++;
	else if (legs == 1)
		won1++;
	else
		lost++;
	for (p = 0; p < FULL * FULL; p++) {
		if ((cell[p] & C_MARK) && !(cell[p] & C_MINE))
			cell[p] |= C_WRONG;
		if (cell[p] & C_MINE)
			cell[p] |= C_SHOW;
	}
	draw_all();
}

static int quit_now, redraw;

/* ---- sounds (one pluck each; nothing waits) ---- */

static void pluck(int hz, int hz2, int ms, int vol)
{
	struct nug_note n = { hz, hz2, ms, vol, NUG_FADE };

	nug_notes(&n, 1);
}

/* a mine gone off: flashed, then gone (what comes meanwhile: a close
 * kept, an expose drawn after, the rest dropped) */
static void explode(int pos)
{
	int x0, y0, i;
	struct nug_event e;

	/* (a low falling thud, softening as it goes) */
	nug_sound_stop();
	pluck(400, 80, 420, 170);
	cell_box(pos, &x0, &y0);
	for (i = 0; i < 4; i++) {
		disc(x0 + 2, y0 + 1, x0 + cw - 1, y0 + ch, NUG_INVERT);
		nug_show();
		if (nug_event(&e, 150) > 0) {
			if (e.type == NUG_CLOSED)
				quit_now = 1;
			else if (e.type == NUG_EXPOSE)
				redraw = 1;
		}
	}
}

static void step(int pos)
{
	int i, n = 0, boom = 0;

	if (!playing || (cell[pos] & (C_EDGE | C_OLD | C_MARK)))
		return;
	for (i = 0; i < 8; i++)		/* next to where we've stood? */
		if (cell[pos + around[i]] & C_OLD)
			n++;
	if (!n)
		return;
	steps++;
	if (cell[pos] & C_MINE) {	/* a leg gone, and the mine */
		legs--;
		boom = 1;
		cell[pos] &= ~C_MINE;
		explode(pos);
		for (i = 0; i < 8; i++)
			if (cell[pos + around[i]] & C_OLD) {
				count[pos + around[i]]--;
				draw_cell(pos + around[i]);
			}
	}
	cell[pos] |= C_OLD;
	count[pos] = mines_next(pos);
	if (!boom && pos != POS(SIZE, SIZE))	/* (a soft tick; brighter, none near) */
		pluck(count[pos] ? 900 : 1300, 0, count[pos] ? 18 : 35, count[pos] ? 110 : 130);
	draw_cell(pos);
	if (legs <= 0 || pos == POS(SIZE, SIZE))
		game_over();
	else
		draw_panel();
}

static void mark(int pos)
{
	if (!playing || (cell[pos] & (C_EDGE | C_OLD)))
		return;
	cell[pos] ^= C_MARK;
	/* (a click up for a mark, down for one taken off) */
	pluck(cell[pos] & C_MARK ? 1500 : 1000, 0, 15, 110);
	draw_cell(pos);
}

static int cell_at(int x, int y)
{
	if (x < bx || y < by || x >= bx + SIZE * cw || y >= by + SIZE * ch)
		return -1;
	return POS((y - by) / ch + 1, (x - bx) / cw + 1);
}

static int button_at(int x, int y)
{
	if (x < px || x >= px + pw)
		return 0;
	return y >= NEW_Y && y < NEW_Y + BTN_H ? 1 : y >= MARK_Y && y < MARK_Y + BTN_H ? 2 : 0;
}

/* Shift held? (the console's shift state: an app's fd 0 isn't the console) */
static int shift_held(void)
{
	static int fd = -2;
	char c = 6;

	if (fd == -2)
		fd = open("/dev/tty0", O_RDONLY);
	return fd >= 0 && ioctl(fd, TIOCLINUX, &c) == 0 && (c & 1);
}

int main(void)
{
	struct nug_event e;
	int i;

	if (nug_init() < 0)
		return 1;
	/* (the application menu's About) */
	nug_about("Landmine\n"
		  "Walk a minefield, corner to corner.\n"
		  "After Microwindows' game, by David I. Bell.");
	fh = nug_font_h(NUG_SYSTEM);
	if (nug_screen_h < nug_screen_w / 2 + 40)	/* (the Lisa's 720 x 364: tall pixels) */
		ch = 12;
	px = bx + SIZE * cw + 14;
	ww = px + pw + 8;
	wh = by + SIZE * ch + 10;
	if (wh < STAT_Y + 7 * (fh + 3) + fh + 10)
		wh = STAT_Y + 7 * (fh + 3) + fh + 10;
	srand(time(NULL) ^ getpid());
	new_game();
	/* (the menu bar's File: New Game, its N key) */
	nug_item_keys(NUG_FILE, "New Game", 'N', "N");
	nug_item(NUG_FILE, "-", 0, 0);
	/* (the Help menu: a quick guide, in a window the SDK keeps) */
	nug_help("Landmine",
		 "Landmine\n"
		 "Walk from the top left corner of the board to the bottom right.\n"
		 "Each cell you've stood on shows how many mines are next to it.\n"
		 "You may step onto any cell next to one you've stood on.\n"
		 "Step on a mine and it takes a leg; lose both and the game is\n"
		 "lost. There's always a way through, and no mine by the start.\n"
		 "\n"
		 "Shift-click (or click Mark, then a cell) marks a cell you think\n"
		 "hides a mine, so you can't step there by mistake. Mark it again\n"
		 "to take the mark off. At the end the mines are shown, and\n"
		 "wrong marks are crossed out.\n"
		 "\n"
		 "N starts a new game.");
	if ((win = nug_window(ww, wh, NUG_REDRAWS | NUG_DIRECT, "Landmine")) < 0)
		return 1;
	while (!quit_now && nug_event(&e, -1) >= 0) {
		switch (e.type) {
		case NUG_DOWN:
			if ((held = button_at(e.x, e.y)))
				draw_panel();
			else if ((i = cell_at(e.x, e.y)) >= 0) {
				if (marking || shift_held())
					mark(i);
				else
					step(i);
			}
			break;
		case NUG_UP:
			if (held) {
				int h = held;

				held = 0;
				if (button_at(e.x, e.y) == h) {
					if (h == 1) {
						new_game();
						draw_all();
						break;
					}
					marking = !marking;
				}
				draw_panel();
			}
			break;
		case NUG_KEY:
			for (i = 0; i < e.n; i++) {
				char c = e.key[i];

				if (c == 033 && i + 2 < e.n && e.key[i + 1] == '[')
					i += 2;
				else if (c == 'n' || c == 'N') {
					new_game();
					draw_all();
				} else if (c == 'm' || c == 'M') {
					marking = !marking;
					draw_panel();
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
		if (redraw) {
			redraw = 0;
			draw_all();
		}
	}
	return 0;
}
