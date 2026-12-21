/*
 * Wallpaper: the desktop's pattern (nugdesk's, the Plus's desktop/
 * wallpaper.c), as an app of its own (nugapp.h): on the Lisa it lives on
 * the ProFile and costs no RAM until it's opened. A palette of patterns to
 * pick from, the chosen one in fat bits to draw in (a click turns a pixel
 * over, a drag paints), and a preview. Set Desktop (or Return) puts it on
 * the desktop; Save keeps it on the ProFile too (NugPrefs:Desktop), and the
 * desktop puts it back whenever it starts. Esc, Command-W or -Q close.
 *
 * NUG_REDRAWS: the desktop keeps no picture of the window (12 KB).
 */
#include <string.h>
#include "nugapp.h"

#define WP_W	392
#define WP_H	262
#define WFX	16		/* the fat bits */
#define WFY	34
#define WC	11
#define WPVX	(WFX + 8 * WC + 16)	/* the preview */
#define WPVY	WFY
#define WPVW	(WP_W - 16 - WPVX)
#define WPVH	(8 * WC + 1)
#define WSY	(WFY + WPVH + 14)	/* the palette */
#define WSW	20
#define WSG	3
#define WSN	16
#define WSX	((WP_W - WSN * (WSW + WSG) + WSG) / 2)
#define WMY	(WSY + 2 * (WSW + WSG) + 6)	/* the message */
#define WBW_SAVE	96
#define WBW_SET	112
#define WBTN_H	20
#define WBTN_Y	(WP_H - 32)

static const unsigned char pats[][8] = {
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
#define NPAT	(int)(sizeof(pats) / sizeof(pats[0]))

static int win, held = -1, sel = -1, paint = -1, saving;
static unsigned char pat[8];
static const char *msg = "";

/* a w by h rectangle at x, y filled with p (its origin at x, y, as the
 * desktop's own fills are) */
static void pat_fill(int x, int y, int w, int h, const unsigned char *p)
{
	nug_fill_pat(win, x, y, x + w, y + h, p);
}

static int bx(int i) { return i ? WP_W - 16 - WBW_SET : 16; }
static int bw(int i) { return i ? WBW_SET : WBW_SAVE; }

static void text(int x, int y, const char *s, int color)
{
	nug_text(win, x, y, NUG_SYSTEM, color, s, strlen(s));
}

static void pat_msg(void)
{
	msg = memcmp(pat, nug_desk_pat, 8) ? "Apply new desktop pattern." :
	      "This is the current desktop pattern.";
}

static void draw_msg(void)
{
	nug_fill(win, 16, WMY, WP_W - 16, WMY + nug_font_h(NUG_SYSTEM), NUG_WHITE);
	text(16, WMY, msg, NUG_TEXT_BLACK);
}

static void draw_cell(int r, int c)
{
	int x = WFX + 1 + c * WC, y = WFY + 1 + r * WC;

	nug_fill(win, x, y, x + WC - 1, y + WC - 1, pat[r] >> (7 - c) & 1 ? NUG_BLACK : NUG_WHITE);
}

static void draw_pattern(void)	/* the fat bits and the preview */
{
	int r, c;

	nug_fill(win, WFX + 1, WFY + 1, WFX + 8 * WC, WFY + 8 * WC, NUG_WHITE);

	nug_frame(win, WFX, WFY, WFX + 8 * WC + 1, WFY + 8 * WC + 1);
	for (r = 1; r < 8; r++) {
		nug_fill(win, WFX, WFY + r * WC, WFX + 8 * WC, WFY + r * WC + 1, NUG_BLACK);
		nug_fill(win, WFX + r * WC, WFY, WFX + r * WC + 1, WFY + 8 * WC, NUG_BLACK);
	}
	for (r = 0; r < 8; r++)		/* (white already: only the black ones) */
		for (c = 0; c < 8; c++)
			if (pat[r] >> (7 - c) & 1)
				draw_cell(r, c);
	nug_frame(win, WPVX, WPVY, WPVX + WPVW, WPVY + WPVH);
	pat_fill(WPVX + 1, WPVY + 1, WPVW - 2, WPVH - 2, pat);
}

static void draw_swatch(int i, int whole)
{
	int x = WSX + i % WSN * (WSW + WSG), y = WSY + i / WSN * (WSW + WSG);

	if (whole)
		pat_fill(x + 1, y + 1, WSW - 2, WSW - 2, pats[i]);
	/* the chosen one in a heavier frame; drawn again, the others' white */
	if (i == sel) {
		nug_frame(win, x - 1, y - 1, x + WSW + 1, y + WSW + 1);
		nug_frame(win, x - 2, y - 2, x + WSW + 2, y + WSW + 2);
	} else if (!whole) {
		nug_fill(win, x - 2, y - 2, x + WSW + 2, y, NUG_WHITE);
		nug_fill(win, x - 2, y + WSW, x + WSW + 2, y + WSW + 2, NUG_WHITE);
		nug_fill(win, x - 2, y, x, y + WSW, NUG_WHITE);
		nug_fill(win, x + WSW, y, x + WSW + 2, y + WSW, NUG_WHITE);
	}
	nug_frame(win, x, y, x + WSW, y + WSW);
}

static void draw_palette(void)
{
	int i;

	/* (white behind it all at once, then each swatch: its pattern, its frame) */
	nug_fill(win, WSX - 2, WSY - 2, WSX + WSN * (WSW + WSG) + 2,
		 WSY + 2 * (WSW + WSG) + 2, NUG_WHITE);
	for (i = 0; i < NPAT; i++)
		draw_swatch(i, 1);
}

/* the chosen one now i (-1: none): only the two frames drawn again */
static void choose(int i)
{
	int old = sel;

	sel = i;
	if (old >= 0)
		draw_swatch(old, 0);
	if (i >= 0)
		draw_swatch(i, 0);
}

static void draw_button(int i)
{
	static const char *const lab[2] = { "Save", "Set Desktop" };
	int x = bx(i), y = WBTN_Y, w = bw(i);

	nug_fill(win, x, y, x + w, y + WBTN_H, i == held ? NUG_BLACK : NUG_WHITE);
	nug_frame(win, x, y, x + w, y + WBTN_H);
	if (i) {
		nug_frame(win, x - 2, y - 2, x + w + 2, y + WBTN_H + 2);
		nug_frame(win, x - 3, y - 3, x + w + 3, y + WBTN_H + 3);
	}
	text(x + (w - nug_text_w(NUG_SYSTEM, lab[i], strlen(lab[i]))) / 2,
	     y + (WBTN_H - nug_font_h(NUG_SYSTEM)) / 2, lab[i],
	     i == held ? NUG_TEXT_WHITE : NUG_TEXT_BLACK);
}

static void draw_all(void)
{
	nug_fill(win, 0, 0, WP_W, WP_H, NUG_WHITE);
	text(16, 10, "Pick a pattern, or click in the big one to draw.", NUG_TEXT_BLACK);
	draw_pattern();
	draw_palette();
	draw_msg();
	draw_button(0);
	draw_button(1);
}

static int fat_at(int x, int y, int *r, int *c)
{
	if (x < WFX + 1 || y < WFY + 1 || x >= WFX + 8 * WC || y >= WFY + 8 * WC)
		return 0;
	*c = (x - WFX - 1) / WC;
	*r = (y - WFY - 1) / WC;
	return 1;
}

static int swatch_at(int x, int y)
{
	int i;

	for (i = 0; i < NPAT; i++) {
		int sx = WSX + i % WSN * (WSW + WSG), sy = WSY + i / WSN * (WSW + WSG);

		if (x >= sx && x < sx + WSW && y >= sy && y < sy + WSW)
			return i;
	}
	return -1;
}

static int btn_at(int x, int y)
{
	int i;

	for (i = 0; i < 2; i++)
		if (x >= bx(i) && x < bx(i) + bw(i) && y >= WBTN_Y && y < WBTN_Y + WBTN_H)
			return i;
	return -1;
}

static void set_bit(int r, int c, int v)
{
	unsigned char m = 0x80 >> c;

	if (((pat[r] & m) != 0) == v)
		return;
	pat[r] ^= m;
	draw_cell(r, c);
	pat_fill(WPVX + 1, WPVY + 1, WPVW - 2, WPVH - 2, pat);
	if (sel >= 0)
		choose(-1);
	pat_msg();
	draw_msg();
}

static void set_desktop(int save)
{
	nug_desk_pattern(pat, save);
	if (save) {
		saving = 1;
		msg = "Saving on the ProFile...";
	} else
		msg = "Desktop pattern applied.";
	draw_msg();
}

int main(void)
{
	struct nug_event e;
	int i, r, c;

	if (nug_init() < 0)
		return 1;
	/* (the application menu's About) */
	nug_about("Wallpaper\n"
		  "The desktop's pattern, chosen and kept.\n"
		  "Part of Nugget Linux.");
	memcpy(pat, nug_desk_pat, 8);	/* (the desktop's, from its hello) */
	for (i = 0; i < NPAT; i++)
		if (!memcmp(pat, pats[i], 8))
			sel = i;
	msg = "This is the current desktop pattern.";
	if ((win = nug_window(WP_W, WP_H, NUG_REDRAWS, "Wallpaper")) < 0)
		return 1;
	/* (drawn when the desktop's first expose comes, not before: drawn
	 * now it was drawn again for that, and for the "Opening" notice) */
	while (nug_event(&e, -1) >= 0) {
		switch (e.type) {
		case NUG_DOWN:
			if (fat_at(e.x, e.y, &r, &c)) {
				paint = !(pat[r] >> (7 - c) & 1);
				set_bit(r, c, paint);
			} else if ((i = swatch_at(e.x, e.y)) >= 0) {
				choose(i);
				memcpy(pat, pats[i], 8);
				pat_msg();
				draw_pattern();
				draw_msg();
			} else if ((held = btn_at(e.x, e.y)) >= 0)
				draw_button(held);
			break;
		case NUG_DRAG:		/* a drag in the fat bits paints */
			if (paint >= 0 && fat_at(e.x, e.y, &r, &c))
				set_bit(r, c, paint);
			break;
		case NUG_UP:
			paint = -1;
			if (held >= 0) {
				int b = held;

				held = -1;
				draw_button(b);
				if (btn_at(e.x, e.y) == b)
					set_desktop(b == 0);
			}
			break;
		case NUG_DONE:		/* the Save's answer */
			if (saving) {
				saving = 0;
				msg = e.x ? "Saved on the ProFile: the desktop starts with it." :
				      "Not saved: the ProFile wasn't ready.";
				draw_msg();
			}
			break;
		case NUG_KEY:
			for (i = 0; i < e.n; i++) {
				int k = (unsigned char)e.key[i];

				if (k == 033 && i + 2 < e.n && e.key[i + 1] == '[') {
					i += 2;		/* (an arrow) */
					continue;
				}
				if (k == '\r' || k == '\n')
					set_desktop(0);
				else if (k == 033 || k == 'W' - '@' || k == 'Q' - '@')
					return 0;
			}
			break;
		case NUG_EXPOSE:	/* (only what's in the part to draw is sent) */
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
