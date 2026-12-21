/*
 * romfont.h: the desktop's own system font in an app's own pictures (a
 * game's cards, its score line drawn aside, not text through the desktop):
 * the Plus ROM's Chicago 12 (FONT 12 in its resources, read as the desktop
 * reads it), the kernel's 6x11 where there's none (the Lisa). font_load()
 * first; then fbits, fwid, rf_h -- and rf_width, rf_draw.
 * (Solitaire's, made shared.) Needs font6x11.h (-I/tmp: nugdesk-fonts.sh).
 */
#ifndef ROMFONT_H
#define ROMFONT_H

/*
 * The desktop's own system font, so the cards look as its text would:
 * the Plus ROM's Chicago 12 (FONT 12 in its resources, read as the
 * desktop reads it), the kernel's 6x11 where there's none (the Lisa).
 */
#include "font6x11.h"

#define CH_FIRST	32
#define CH_COUNT	95
static unsigned short fbits[CH_COUNT][16];
static unsigned char fwid[CH_COUNT];
static int rf_h = 11;			/* (its rows) */

#define ROM_BASE	((const unsigned char *)0x400000)
/* (the Plus's ROM is 128 KB; the SE's and the Classic's (version word not
 * 0x0075) 256 and 512, their resources' data reaching past 128 KB) */
#define ROM_SIZE	((ROM_BASE[8] << 8 | ROM_BASE[9]) == 0x0075 ? 0x20000UL : 0x40000UL)

static unsigned rd16(const unsigned char *p) { return p[0] << 8 | p[1]; }
static unsigned long rd32(const unsigned char *p) { return (unsigned long)rd16(p) << 16 | rd16(p + 2); }

/* FONT 12 in the ROM: its data, or NULL */
static const unsigned char *rom_font(void)
{
	const unsigned char *r = ROM_BASE, *map, *tl, *e;
	unsigned long m = rd32(r + 0x1a);	/* the resource map's offset */
	int nt, i, j;

	if (m < 0x100 || m + 4 + 32 > ROM_SIZE)
		return NULL;
	map = r + m + 4;
	tl = map + rd16(map + 24);		/* the type list */
	if (tl < r || tl + 2 > r + ROM_SIZE)
		return NULL;
	nt = rd16(tl) + 1;
	for (i = 0; i < nt && i < 64; i++) {
		const unsigned char *t = tl + 2 + 8 * i;

		if (t + 8 > r + ROM_SIZE || memcmp(t, "FONT", 4))
			continue;
		for (j = 0; j <= (int)rd16(t + 4); j++) {
			unsigned long d;

			e = tl + rd16(t + 6) + 12 * j;
			if (e + 8 > r + ROM_SIZE || rd16(e) != 12)
				continue;
			d = rd32(e + 4) & 0xffffff;
			return d + 26 < ROM_SIZE ? r + d : NULL;
		}
	}
	return NULL;
}

static int font_chicago(void)
{
	const unsigned char *f = rom_font(), *bits, *loc, *ow;
	int fc, lc, h, rw, kern, c, y, x;

	if (!f)
		return 0;
	fc = rd16(f + 2);
	lc = rd16(f + 4);
	kern = (short)rd16(f + 8);
	h = rd16(f + 14);
	rw = rd16(f + 24);
	if (fc > CH_FIRST || lc < CH_FIRST + CH_COUNT - 1 || h > 16 || h < 8 || rw < 1)
		return 0;
	rf_h = h;
	bits = f + 26;
	loc = bits + rw * 2 * h;
	ow = loc + 2 * (lc - fc + 3);
	if (ow + 2 * (lc - fc + 3) > ROM_BASE + ROM_SIZE)
		return 0;
	for (c = 0; c < CH_COUNT; c++) {
		int i = CH_FIRST + c - fc, owv, x0, x1, off, wid;

		if (rd16(ow + 2 * i) == 0xffff)
			i = lc - fc + 1;
		owv = rd16(ow + 2 * i);
		x0 = rd16(loc + 2 * i);
		x1 = rd16(loc + 2 * i + 2);
		off = (owv >> 8) + kern;
		wid = owv & 0xff;
		fwid[c] = wid > 16 ? 16 : wid;
		for (y = 0; y < h; y++) {
			unsigned short v = 0;

			for (x = x0; x < x1; x++) {
				int px = off + x - x0;

				if (px >= 0 && px < 16 && (bits[y * rw * 2 + x / 8] >> (7 - x % 8) & 1))
					v |= 0x8000 >> px;
			}
			fbits[c][y] = v;
		}
	}
	return 1;
}

static void font_load(void)
{
	int c, r;

	if (nug_screen_w == 512 && font_chicago())	/* (the Plus: its ROM's) */
		return;
	for (c = 0; c < CH_COUNT; c++) {
		fwid[c] = 6;
		for (r = 0; r < 11; r++)
			fbits[c][r] = font6x11[(CH_FIRST + c) * 11 + r] << 8;
	}
}


/* s's width, in pixels */
static int rf_width(const char *s)
{
	int w = 0;

	for (; *s; s++) {
		int c = (unsigned char)*s - CH_FIRST;

		w += fwid[c >= 0 && c < CH_COUNT ? c : '?' - CH_FIRST];
	}
	return w;
}

/* s drawn, black, into bm (rows of words 16-bit words, h of them) at x, y */
static void rf_draw(unsigned short *bm, int words, int h, int x, int y, const char *s)
{
	for (; *s; s++) {
		int c = (unsigned char)*s - CH_FIRST, r;

		if (c < 0 || c >= CH_COUNT)
			c = '?' - CH_FIRST;
		for (r = 0; r < rf_h && r < 16; r++) {
			unsigned long v = (unsigned long)fbits[c][r] << 16 >> (x & 15);
			int yy = y + r, wd = x >> 4;

			if (yy < 0 || yy >= h || x < 0 || !v)
				continue;
			if (wd < words)
				bm[yy * words + wd] |= v >> 16;
			if (wd + 1 < words)
				bm[yy * words + wd + 1] |= (unsigned short)v;
		}
		x += fwid[c];
	}
}
#endif
