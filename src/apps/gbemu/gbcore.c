/*
 * gbcore.c: the Game Boy itself (gbcore.h). Portable C: tried on the Mac
 * that builds it (gbhost.c, a test ROM's serial output, pictures) as well
 * as run on the Plus.
 *
 * Time is kept in clocks (4.19 MHz) since the frame began. Nothing is
 * stepped a clock at a time: the CPU runs till the next event (VBlank, a
 * STAT interrupt that's wanted, the timer's overflow, the frame's end),
 * the events are seen to, and on. LY and STAT are worked out from the clock
 * when they're read. The picture's drawn a line at a time but only when
 * it must be: before anything it shows changes (VRAM, OAM, the scroll,
 * the palettes...), the lines it has reached are drawn as they were; the
 * rest at VBlank. A frame the front end won't show isn't drawn at all.
 *
 * Copyright (C) 2026 the Nugget Linux port. GPL-2.0-or-later.
 */
/* (speed, not size, for the machine and its translator: the app's -Os
 * made them a call where an instruction would do) */
#pragma GCC optimize ("O2")

#include <string.h>
#include "gbcore.h"

#define IO(r)		g->io[(r) & 0x7f]
#define R_P1		0xff00
#define R_SB		0xff01
#define R_SC		0xff02
#define R_DIV		0xff04
#define R_TIMA		0xff05
#define R_TMA		0xff06
#define R_TAC		0xff07
#define R_IF		0xff0f
#define R_LCDC		0xff40
#define R_STAT		0xff41
#define R_SCY		0xff42
#define R_SCX		0xff43
#define R_LY		0xff44
#define R_LYC		0xff45
#define R_DMA		0xff46
#define R_BGP		0xff47
#define R_OBP0		0xff48
#define R_OBP1		0xff49
#define R_WY		0xff4a
#define R_WX		0xff4b

#include <stddef.h>
/* (gbjit_s.S's places in gb_t: the 68000's, its pointers 4 bytes) */
#ifdef __mc68000__
_Static_assert(offsetof(gb_t, sp) == 8 && offsetof(gb_t, pc) == 10 && offsetof(gb_t, cyc) == 12 &&
	       offsetof(gb_t, target) == 16 && offsetof(gb_t, rd) == 20 && offsetof(gb_t, wr) == 84 &&
	       offsetof(gb_t, ime) == 148 && offsetof(gb_t, jccr) == 152 && offsetof(gb_t, nh) == 154 &&
	       offsetof(gb_t, jexit) == 155 && offsetof(gb_t, jbank) == 156 && offsetof(gb_t, jhash) == 160 &&
	       offsetof(gb_t, jfn_rd) == 164 && offsetof(gb_t, jfn_wr) == 168 && offsetof(gb_t, jlink) == 172 &&
	       offsetof(gb_t, rdb) == 176 && offsetof(gb_t, wrb) == 240 &&
	       offsetof(gb_t, jhram) == 304 && offsetof(gb_t, jlcd) == 308 && offsetof(gb_t, jio) == 312 &&
	       offsetof(gb_t, jif) == 316 && offsetof(gb_t, jie) == 320 &&
	       offsetof(gb_t, rom_bank) == 324 && offsetof(gb_t, jmask) == 328 && offsetof(gb_t, pagetab) == 332,
	       "gb_t's places, as gbjit_s.S has them");
#endif

#define VBLANK_AT	(144 * GB_LINE)
#define NEVER		0x7fffffff

static uint16_t spread[256];	/* (a tile row's byte: its 8 bits each at the top of 2) */
static uint8_t flipb[256];	/* (a byte's bits the other way round) */

#define timer_next	g->timer_next
#define vblank_done	g->vblank_done


/* ---- the cartridge ---- */

int gb_ram_size(const uint8_t *rom0)
{
	static const int k[] = { 0, 2, 8, 32, 128, 64 };
	int t = rom0[0x147], r = rom0[0x149];

	if (t == 0x05 || t == 0x06)
		return 512;		/* (MBC2: its own, 512 half bytes) */
	return r < 6 ? k[r] * 1024 : 0;
}

/* (rdb, wrb: pages i0 to i1 - 1 as rd and wr have them now) */
static void bias(gb_t *g, int i0, int i1)
{
	int i;

	for (i = i0; i < i1; i++) {
		long o = (int16_t)(i << 12);

		g->rdb[i] = g->rd[i] ? g->rd[i] - o : NULL;
		g->wrb[i] = g->wr[i] ? g->wr[i] - o : NULL;
	}
}

void gb_rom_bank(gb_t *g)
{
	int n = g->rom_bank & (g->rom_banks - 1);	/* (a power of 2) */
	const uint8_t *p;
	int i;

	g->jbank = n;
	if (g->page_fn) {		/* (a page at a time: those kept, mapped -- the
					 * front end's table; the rest as they're touched,
					 * gb_rd_io) */
		const uint8_t **t = g->pagetab + (n << 2);

		for (i = 0; i < 4; i++) {
			p = t[i];
			g->rd[4 + i] = p;
			g->rdb[4 + i] = p ? p - ((4 + i) << 12) : NULL;
		}
		return;
	}
	p = g->bank_fn(g->bank_ctx, n);
	for (i = 0; i < 4; i++) {	/* (rdb: each page less its address, as a word,
					 * signed -- for 4000-7FFF, all the bank less 4000) */
		g->rd[4 + i] = p + i * 0x1000;
		g->rdb[4 + i] = p - 0x4000;
	}
}

void gb_set_pages(gb_t *g, gb_page_fn fn, const uint8_t **tab)
{
	g->page_fn = fn;
	g->pagetab = tab;
	g->jmask = g->mbc == 5 ? g->rom_banks - 1 : 0;
	gb_rom_bank(g);
}

void gb_page_gone(gb_t *g, int bank, int page)
{
	if (g->page_fn && bank == g->jbank) {
		g->rd[4 + page] = NULL;
		g->rdb[4 + page] = NULL;
	}
}

/* the cartridge's RAM, read and written as it is (a small one, MBC3's
 * clock: through gb_rd_io, gb_wr_io); turned on, it's taken as written --
 * saved as the game's left (a game turns it on to write to it) */
static void ram_map(gb_t *g)
{
	uint8_t *p = NULL;

	if (g->ram_on && g->sram && !(g->mbc == 3 && g->ram_bank >= 8) && g->ram_size >= 0x2000) {
		p = g->sram + (g->ram_bank & (g->ram_size / 0x2000 - 1)) * 0x2000;	/* (sizes: powers of 2) */
		g->sram_dirty = 1;
	}
	g->rd[0xa] = g->wr[0xa] = p;
	g->rd[0xb] = g->wr[0xb] = p ? p + 0x1000 : NULL;
	bias(g, 0xa, 0xc);
}

static void mbc_write(gb_t *g, uint16_t a, uint8_t v)
{
	int ram_on = g->ram_on, ram_bank = g->ram_bank;

	switch (g->mbc) {
	case 1:
		if (a < 0x2000)
			g->ram_on = (v & 0x0f) == 0x0a;
		else if (a < 0x4000) {
			v &= 0x1f;
			g->rom_bank = (g->rom_bank & 0x60) | (v ? v : 1);
		} else if (a < 0x6000) {
			g->rom_bank = (g->rom_bank & 0x1f) | (v & 3) << 5;
			g->ram_bank = v & 3;
		} else
			g->mbc1_mode = v & 1;
		break;
	case 3:
		if (a < 0x2000)
			g->ram_on = (v & 0x0f) == 0x0a;
		else if (a < 0x4000)
			g->rom_bank = (v & 0x7f) ? (v & 0x7f) : 1;
		else if (a < 0x6000)
			g->ram_bank = v & 0x0f;
		else
			g->rtc_latch = v;	/* (the clock: not kept -- it stays as it was) */
		break;
	case 5:
		if (a < 0x2000)
			g->ram_on = (v & 0x0f) == 0x0a;
		else if (a < 0x3000)
			g->rom_bank = (g->rom_bank & 0x100) | v;
		else if (a < 0x4000)
			g->rom_bank = (g->rom_bank & 0xff) | (v & 1) << 8;
		else if (a < 0x6000)
			g->ram_bank = v & 0x07;	/* (bit 3: a rumble cartridge's motor) */
		break;
	default:
		return;
	}
	/* (games switch banks often -- the same one again, as often as not:
	 * only what changed) */
	if ((g->rom_bank & (g->rom_banks - 1)) != g->jbank)
		gb_rom_bank(g);
	if (g->ram_on != ram_on || g->ram_bank != ram_bank)
		ram_map(g);
}

typedef uint32_t __attribute__((may_alias)) u32a;	/* (4 bytes of a byte array as one) */

static void pal_make(uint8_t *t, uint8_t p);

int gb_init(gb_t *g, gb_bank_fn fn, void *ctx)
{
	static int once;
	const uint8_t *r0;
	int t, i;

	if (!once) {
		for (i = 0; i < 256; i++) {
			int p, v = 0, f = 0;

			for (p = 0; p < 8; p++) {
				if (i & (0x80 >> p))
					v |= 1 << (14 - 2 * p);
				if (i & (1 << p))
					f |= 0x80 >> p;
			}
			spread[i] = v;
			flipb[i] = f;
		}
		once = 1;
	}
	memset(g, 0, sizeof(*g));
	g->bank_fn = fn;
	g->bank_ctx = ctx;
	r0 = g->rom0 = fn(ctx, 0);
	if (!r0)
		return -1;
	t = r0[0x147];
	if (t == 0)
		g->mbc = 0;
	else if (t <= 3)
		g->mbc = 1;
	else if (t >= 0x0f && t <= 0x13)
		g->mbc = 3;
	else if (t >= 0x19 && t <= 0x1e)
		g->mbc = 5;
	else
		return -1;		/* (MBC2, and the rest: not yet) */
	g->rom_banks = 2 << r0[0x148];
	if (r0[0x148] > 8)
		return -1;
	for (i = 0; i < 4; i++) {
		g->rd[i] = r0 + i * 0x1000;
		g->wr[i] = NULL;
	}
	g->rom_bank = 1;
	gb_rom_bank(g);
	for (i = 4; i < 8; i++)
		g->wr[i] = NULL;
	g->rd[8] = g->vram;		/* (written through gb_wr_io: the picture drawn first) */
	g->rd[9] = g->vram + 0x1000;
	g->rd[0xc] = g->wram;
	g->rd[0xd] = g->wram + 0x1000;
	g->wr[0xc] = g->wram;
	g->wr[0xd] = g->wram + 0x1000;
	g->rd[0xe] = g->wram;		/* (E000-EFFF: C000-CFFF again) */
	g->wr[0xe] = g->wram;
	ram_map(g);
	bias(g, 0, 16);
	g->jhram = g->hram + 128;
	g->jio = g->io + 256;
	g->jif = &IO(R_IF);
	g->jie = &g->ie;

	/* as the boot ROM leaves it (DMG) */
	g->a = 0x01, g->f = 0xb0, g->b = 0x00, g->c = 0x13;
	g->d = 0x00, g->e = 0xd8, g->h = 0x01, g->l = 0x4d;
	g->sp = 0xfffe;
	g->pc = 0x0100;
	IO(R_P1) = 0x30;
	IO(R_LCDC) = 0x91;
	IO(R_BGP) = 0xfc;
	IO(R_OBP0) = IO(R_OBP1) = 0xff;
	IO(0xff26) = 0xf1;
	g->lcd_on = 1;
	g->jlcd = 1;
	g->draw = 1;
	pal_make(g->bgpal, 0xfc);		/* (their tables, as they're set) */
	pal_make(g->obpal[0], 0xff);
	pal_make(g->obpal[1], 0xff);
	g->stile_ok = 0;
	g->next_stat = NEVER;
	timer_next = NEVER;
	vblank_done = 0;
	return 0;
}


/* ---- the timer ---- */

static const uint8_t tac_shift[4] = { 10, 4, 6, 8 };	/* (clocks a count: 1024, 16, 64, 256) */

static void timer_sync(gb_t *g)
{
	int sh = tac_shift[IO(R_TAC) & 3];
	int32_t n;
	int v;

	if (!(IO(R_TAC) & 4)) {
		g->tima_t = g->cyc;
		timer_next = NEVER;
		return;
	}
	n = (g->cyc - g->tima_t) >> sh;
	if (n > 0) {
		g->tima_t += n << sh;
		v = IO(R_TIMA) + n;
		if (v > 255) {
			int per = 256 - IO(R_TMA);

			IO(R_IF) |= 0x04;
			v = IO(R_TMA) + (v - 256) % per;
		}
		IO(R_TIMA) = v;
	}
	if (g->tim_skip) {		/* (its interrupt not raised: the counter kept, once a
					 * frame -- unless it's the only one there is) */
		if (g->ie & 0x1b)
			IO(R_IF) &= ~0x04;
		timer_next = NEVER;
		return;
	}
	timer_next = g->tima_t + ((int32_t)(256 - IO(R_TIMA)) << sh);
}


/* ---- the picture ---- */

static void pal_make(uint8_t *t, uint8_t p)
{
	uint8_t m[4];
	int a, b, c, d;

	for (a = 0; a < 4; a++)
		m[a] = (p >> (2 * a)) & 3;
	for (a = 0; a < 4; a++)		/* (4 pixels' colors, each through the palette) */
		for (b = 0; b < 4; b++)
			for (c = 0; c < 4; c++) {
				uint8_t v = m[a] << 6 | m[b] << 4 | m[c] << 2;

				for (d = 0; d < 4; d++)
					*t++ = v | m[d];
			}
}

/* 160 pixels of a tile map (bg or window) into out[20]: the screen's
 * pixel 0 its pixel x0 (0..255), its row y (0..255); sh not NULL: through
 * the background's palette into it too */
#ifdef __mc68000__
void gb_map_line(uint16_t *raw, uint8_t *dst, const uint8_t *maprow, const uint16_t *tdec_row,
		 int x0, int xorv, const uint8_t *pal);	/* (gbdraw.S's) */
#endif

static void map_line(gb_t *g, uint16_t *out, uint16_t *sh, const uint8_t *map, int x0, int y)
{
	/* (8000's tiles 0-255; 8800's: 256 + the number signed -- 128-383) */
	uint8_t x = IO(R_LCDC) & 0x10 ? 0 : 0x80;
	const uint16_t *t = &g->tdec[x ? 128 : 0][y & 7];

	map += (y >> 3) * 32;
#ifdef __mc68000__
	gb_map_line(out, (uint8_t *)sh, map, t, x0 & 255, x, g->bgpal);
#else
	{
		int fine = x0 & 7, col = (x0 & 255) >> 3, i;
		uint16_t w[21];

		for (i = 0; i < 21; i++)
			w[i] = t[(uint8_t)(map[(col + i) & 31] ^ x) << 3];
		for (i = 0; i < 20; i++)
			out[i] = fine ? (uint16_t)((((uint32_t)w[i] << 16) | w[i + 1]) >> (16 - 2 * fine)) : w[i];
		if (sh)
			for (i = 0; i < 20; i++)
				sh[i] = g->bgpal[out[i] >> 8] << 8 | g->bgpal[out[i] & 0xff];
	}
#endif
}

/* each line's sprites (10 at most: the first in OAM), from OAM -- again
 * only when it, or their height, changed */
static void spr_lists(gb_t *g)
{
	int i, h = IO(R_LCDC) & 0x04 ? 16 : 8;

	if (g->spr_ok)
		return;
	memset(g->spr_n, 0, sizeof(g->spr_n));
	for (i = 0; i < 40; i++) {
		int y0 = g->oam[i * 4] - 16, y;

		for (y = y0 < 0 ? 0 : y0; y < y0 + h && y < GB_H; y++)
			if (g->spr_n[y] < 10)
				g->spr_l[y][g->spr_n[y]++] = i;
	}
	g->spr_ok = 1;
}

long gb_lines;		/* (a test's: lines drawn) */

/* a tile row, as the screen has it (stile): its decoded word's two bytes'
 * parts, or'd -- stb's, made for the palette and the dither by stile_all */
static inline void stile_make(gb_t *g, int t, int r)
{
	uint16_t w = g->tdec[t][r];

	g->stile[t][r] = g->stb[0][w >> 8] | g->stb[1][w & 0xff];
}

static void stile_all(gb_t *g)
{
	int t, r, k, x;

	for (k = 0; k < 2; k++)		/* (each byte's part: its 4 pixels' shades
					 * through BGP, then dithered) */
		for (x = 0; x < 256; x++) {
			uint8_t a = g->bgpal[x];
			uint32_t v;

			if (g->scale == 1) {
				uint8_t *s = (uint8_t *)&v;
				int p, e;

				for (p = 0; p < 2; p++)
					for (e = 0; e < 2; e++)
						s[2 * p + e] = g->dth1[e][p][a] << (k ? 0 : 4);
			} else
				v = (uint32_t)g->dth[0][a] << 8 * (k ? 2 : 3) | (uint32_t)g->dth[1][a] << (k ? 0 : 8);
			g->stb[k][x] = v;
		}
	for (t = 0; t < 384; t++)
		for (r = 0; r < 8; r++)
			stile_make(g, t, r);
	g->stile_ok = 1;
}

static uint8_t half[256];	/* (a byte of 2-bit masks, 00 or 11, as 4 bits) */

void gb_scr_set(gb_t *g, uint8_t *scr, int stride, int scale)
{
	int r, p, a, k;

	g->scr = scr;
	g->scr_stride = stride;
	g->scale = scale;
	g->gen++;
	/* (scale 1: a pixel's 1 bit -- its gray's 2 x 2, at the screen's own
	 * evenness of x and y: the same dither, a quarter of it) */
	for (r = 0; r < 2; r++)
		for (p = 0; p < 2; p++)
			for (a = 0; a < 256; a++) {
				int v = 0;

				for (k = 0; k < 4; k++) {
					int sh = (a >> (6 - 2 * k)) & 3;

					if ((g->dth[r][sh * 0x55] >> (7 - ((k + p) & 1))) & 1)
						v |= 8 >> k;
				}
				g->dth1[r][p][a] = v;
			}
	for (a = 0; a < 256; a++) {
		int v = 0;

		for (k = 0; k < 4; k++)
			if (a & (0x80 >> (2 * k)))
				v |= 8 >> k;
		half[a] = v;
	}
	g->stile_ok = 0;
}

#ifdef __mc68000__
void gb_map_line_scr(uint8_t *top, const uint8_t *maprow, const uint32_t *stile_row, int x0, int xorv,
		     int stride);	/* (gbdraw.S's) */
void gb_map_line_scr1(uint8_t *dst, const uint8_t *maprow, const uint8_t *stile_byte, int x0, int xorv);
#endif

/*
 * A tile map's line (the background's, or the window's) straight onto the
 * screen at d (its top row; scale 2, the bottom one too): the map's pixel
 * x0 (0..255) its first, its row y (0..255); e the screen row's evenness
 * and p its first pixel's x's (scale 1's dither)
 */
static void scr_map(gb_t *g, uint8_t *d, int stride, int mapbase, int x0, int y, int e, int p)
{
	uint8_t x = IO(R_LCDC) & 0x10 ? 0 : 0x80;
	const uint8_t *map = g->vram + mapbase + (y >> 3) * 32;
	const uint32_t *st = &g->stile[x ? 128 : 0][y & 7];

	x0 &= 255;
	if (g->scale == 1) {
		const uint8_t *sb = (const uint8_t *)st + 2 * p + e;
#ifdef __mc68000__
		gb_map_line_scr1(d, map, sb, x0, x);
#else
		int fine = x0 & 7, col = x0 >> 3, i;
		uint8_t w[21];

		for (i = 0; i < 21; i++)
			w[i] = sb[(uint8_t)(map[(col + i) & 31] ^ x) * 32];
		for (i = 0; i < 20; i++)
			d[i] = fine ? (uint8_t)(((w[i] << 8) | w[i + 1]) >> (8 - fine)) : w[i];
#endif
		return;
	}
#ifdef __mc68000__
	gb_map_line_scr(d, map, st, x0, x, stride);
#else
	{
		int fine = x0 & 7, col = x0 >> 3, i;
		uint32_t w[21];

		for (i = 0; i < 21; i++)
			w[i] = st[(uint8_t)(map[(col + i) & 31] ^ x) << 3];
		for (i = 0; i < 20; i++) {
			uint16_t t = fine ? (uint16_t)((((w[i] >> 16) << 16) | (w[i + 1] >> 16)) >> (16 - 2 * fine)) : w[i] >> 16;
			uint16_t b = fine ? (uint16_t)((((w[i] & 0xffff) << 16) | (w[i + 1] & 0xffff)) >> (16 - 2 * fine)) : w[i];

			d[2 * i] = t >> 8, d[2 * i + 1] = t;
			d[stride + 2 * i] = b >> 8, d[stride + 2 * i + 1] = b;
		}
	}
#endif
}

/* the line's raw color numbers (for the sprites behind the background):
 * the background's, the window's over it */
static void line_raw(gb_t *g, int ly, int win, uint16_t *raw)
{
	uint8_t lcdc = IO(R_LCDC);
	int i;

	if (lcdc & 0x01)
		map_line(g, raw, NULL, g->vram + (lcdc & 0x08 ? 0x1c00 : 0x1800), IO(R_SCX), (ly + IO(R_SCY)) & 255);
	else
		memset(raw, 0, 40);
	if (win) {
		int xs = IO(R_WX) - 7;
		uint16_t wl[20];

		map_line(g, wl, NULL, g->vram + (lcdc & 0x40 ? 0x1c00 : 0x1800), xs <= 0 ? -xs : 0, g->win_line);
		if (xs <= 0)
			memcpy(raw, wl, 40);
		else {
			/* (its pixel 0 at the screen's xs: shifted right into place) */
			int q = xs >> 3, f = xs & 7;

			for (i = 19; i >= q; i--) {
				int j = i - q;
				uint32_t a = wl[j], b = j >= 1 ? wl[j - 1] : 0;
				uint16_t sw = (uint16_t)(((b << 16) | a) >> (2 * f));

				if (i > q || !f)
					raw[i] = sw;
				else {
					uint16_t m = 0xffff >> (2 * f);

					raw[i] = (raw[i] & ~m) | (sw & m);
				}
			}
		}
	}
}

struct spr { uint8_t y, x, t, f; int i; };

/* the line's sprites, lowest priority first (the greater x, then the later
 * in OAM): n of them */
static int line_sprites(gb_t *g, int ly, struct spr *s)
{
	int n = 0, i, j;
	struct spr t;

	for (j = 0; j < g->spr_n[ly]; j++) {
		const uint8_t *o = g->oam + g->spr_l[ly][j] * 4;

		s[n].y = ly - (o[0] - 16), s[n].x = o[1], s[n].t = o[2], s[n].f = o[3];
		s[n].i = g->spr_l[ly][j];
		n++;
	}
	for (i = 1; i < n; i++)		/* (by x, greatest first: an insertion sort of 10) */
		for (j = i; j > 0 && (s[j].x > s[j - 1].x || (s[j].x == s[j - 1].x && s[j].i > s[j - 1].i)); j--)
			t = s[j], s[j] = s[j - 1], s[j - 1] = t;
	return n;
}

/* a sprite's row: its 8 pixels' color numbers (0: none), x-flipped as it says */
static uint16_t spr_pix(gb_t *g, const struct spr *s, int h)
{
	int y = s->f & 0x40 ? h - 1 - s->y : s->y, tn = s->t;
	const uint8_t *p;
	uint8_t b0, b1;

	if (h == 16)
		tn = (tn & 0xfe) | (y >> 3);
	p = g->vram + tn * 16 + (y & 7) * 2;
	b0 = p[0], b1 = p[1];
	if (s->f & 0x20)
		b0 = flipb[b0], b1 = flipb[b1];
	return spread[b0] | spread[b1] << 1;
}

/* (the background's colors 1-3 under a sprite at sx: its pixels' masks) */
static uint16_t raw_under(const uint16_t *raw, int sx)
{
	int b = 2 * sx, q = b >> 4, f = b & 15;
	uint32_t hi = q >= 0 && q < 20 ? raw[q] : 0, lo = q + 1 >= 0 && q + 1 < 20 ? raw[q + 1] : 0;
	uint16_t r = (uint16_t)(((hi << 16 | lo) << f) >> 16);

	return (uint16_t)(((r | r >> 1) & 0x5555) * 3);
}

/* (a times b, both under 65536: the 68000's mulu) */
static inline int32_t mul16(int a, int b)
{
#ifdef __mc68000__
	uint32_t v = (uint16_t)a;

	__asm__("mulu.w %1,%0" : "+d" (v) : "d" ((uint16_t)b));
	return v;
#else
	return (int32_t)a * b;
#endif
}

/* bits v (mask m: those of them drawn) into a screen row at bit b (may be
 * off its left: down to -16), n bits of them (16 or 8); nb the row's bytes */
static void put_bits(uint8_t *row, int nb, int b, uint32_t v, uint32_t m, int n)
{
	int q = b >> 3, s = b & 7, k, nk = n / 8 + 1;

	v <<= 8 - s;
	m <<= 8 - s;
	if (q >= 0 && q + nk <= nb) {	/* (all on the row: each byte, unrolled) */
		uint8_t *p = row + q, mb;

		if (n == 16) {
			mb = m >> 16;
			p[0] = (p[0] & ~mb) | ((v >> 16) & mb);
			p++;
		}
		mb = m >> 8;
		p[0] = (p[0] & ~mb) | ((v >> 8) & mb);
		mb = m;
		p[1] = (p[1] & ~mb) | (v & mb);
		return;
	}
	for (k = 0; k < nk; k++) {
		int i = q + k, sh = 8 * (nk - 1 - k);
		uint8_t mb = m >> sh;

		if (i >= 0 && i < nb && mb)
			row[i] = (row[i] & ~mb) | ((v >> sh) & mb);
	}
}

/* a line straight onto the screen: the background, the window, the sprites */
static void draw_line_scr(gb_t *g, int ly)
{
	uint8_t lcdc = IO(R_LCDC);
	int sc = g->scale, stride = g->scr_stride, nb = 20 * sc, r;
	uint8_t *d = g->scr + mul16(sc == 2 ? ly << 1 : ly, stride);
	int win = (lcdc & 0x21) == 0x21 && IO(R_WY) <= ly && IO(R_WX) <= 166;
	int xs = IO(R_WX) - 7, e = ly & 1, n = 0, i, behind = 0;
	struct spr s[10];
	uint16_t raw[20];

	if (!g->stile_ok)
		stile_all(g);
	g->line_gen[ly] = g->gen;
	g->scr_dirty = 1;
	g->scr_line[ly] = 1;
	if ((lcdc & 0x02) && (spr_lists(g), g->spr_n[ly])) {
		n = line_sprites(g, ly, s);
		for (i = 0; i < n; i++)
			behind |= s[i].f & 0x80;
		if (behind)
			line_raw(g, ly, win, raw);
	}
	if (!(lcdc & 0x01)) {
		for (r = 0; r < sc; r++)
			memset(d + r * stride, 0, nb);
	} else {
		if (!win || xs > 0)
			scr_map(g, d, stride, lcdc & 0x08 ? 0x1c00 : 0x1800, IO(R_SCX), (ly + IO(R_SCY)) & 255,
				e, IO(R_SCX) & 1);
		if (win && xs <= 0)
			scr_map(g, d, stride, lcdc & 0x40 ? 0x1c00 : 0x1800, -xs, g->win_line, e, -xs & 1);
		else if (win && xs < 160) {
			/* (its pixel 0 at the screen's xs: drawn aside, then
			 * shifted right into place) */
			uint8_t tmp[2 * 40];
			int b = xs * sc, q = b >> 3, f = b & 7;

			scr_map(g, tmp, 40, lcdc & 0x40 ? 0x1c00 : 0x1800, 0, g->win_line, e, xs & 1);
			for (r = 0; r < sc; r++) {
				uint8_t *o = d + r * stride, *t = tmp + r * 40;

				for (i = q; i < nb; i++) {
					int j = i - q;
					uint8_t v = (uint8_t)(((j ? t[j - 1] : 0) << (8 - f)) | (t[j] >> f));

					if (i == q && f) {
						uint8_t m = 0xff >> f;

						o[i] = (o[i] & ~m) | (v & m);
					} else
						o[i] = v;
				}
			}
		}
	}
	if (win)
		g->win_line++;
	/* the sprites, over it */
	for (i = 0; i < n; i++) {
		int h = lcdc & 0x04 ? 16 : 8, sx = s[i].x - 8;
		const uint8_t *pal = g->obpal[(s[i].f >> 4) & 1];
		uint16_t pix, m, col;

		if (sx <= -8 || sx >= 160 || !(pix = spr_pix(g, &s[i], h)))
			continue;
		m = (uint16_t)(((pix | pix >> 1) & 0x5555) * 3);	/* (the pixels not color 0) */
		if (s[i].f & 0x80)		/* (behind the background's colors 1-3) */
			m &= ~raw_under(raw, sx);
		if (!m)
			continue;
		col = pal[pix >> 8] << 8 | pal[pix & 0xff];
		if (sc == 2) {
			for (r = 0; r < 2; r++)
				put_bits(d + r * stride, nb, 2 * sx, g->dth[r][col >> 8] << 8 | g->dth[r][col & 0xff], m, 16);
		} else {
			const uint8_t *t = g->dth1[e][sx & 1];

			put_bits(d, nb, sx, t[col >> 8] << 4 | t[col & 0xff], half[m >> 8] << 4 | half[m & 0xff], 8);
		}
	}
}

static void draw_line(gb_t *g, int ly)
{
	uint8_t lcdc = IO(R_LCDC), *dst = g->fb[ly];
	uint16_t raw[20], sh[20];
	int win = (lcdc & 0x21) == 0x21 && IO(R_WY) <= ly && IO(R_WX) <= 166, i;

	gb_lines++;
	if (g->scr) {
		draw_line_scr(g, ly);
		return;
	}
	/* into fb (the machine that builds it: the screen's checked against it) */
	line_raw(g, ly, win, raw);
	if (win)
		g->win_line++;
	for (i = 0; i < 20; i++)
		sh[i] = g->bgpal[raw[i] >> 8] << 8 | g->bgpal[raw[i] & 0xff];

	/* the sprites: up to 10 on the line, in OAM's order; drawn lowest
	 * priority first (the greater x, then the later) */
	if ((lcdc & 0x02) && (spr_lists(g), g->spr_n[ly])) {
		struct spr s[10];
		int n = line_sprites(g, ly, s), h = lcdc & 0x04 ? 16 : 8;

		for (i = 0; i < n; i++) {
			int sx = s[i].x - 8, k;
			const uint8_t *pal = g->obpal[(s[i].f >> 4) & 1];
			uint16_t pix, m, col;

			if (sx <= -8 || sx >= 160 || !(pix = spr_pix(g, &s[i], h)))
				continue;
			m = (uint16_t)(((pix | pix >> 1) & 0x5555) * 3);
			col = pal[pix >> 8] << 8 | pal[pix & 0xff];
			/* into sh at pixel sx: word q from bit f on, and the next */
			{
				int q = ((sx + 8) >> 3) - 1, f = sx - 8 * q;

				for (k = 0; k < 2; k++) {
					int w = q + k;
					uint16_t mm, cc;

					if (w < 0 || w >= 20 || (k && !f))
						continue;
					if (!k)
						mm = m >> (2 * f), cc = col >> (2 * f);
					else
						mm = m << (16 - 2 * f), cc = col << (16 - 2 * f);
					if (s[i].f & 0x80) {	/* (behind the background's colors 1-3) */
						uint16_t r = raw[w];

						mm &= (uint16_t)~(((r & 0xaaaa) >> 1 | (r & 0x5555)) * 3);
					}
					sh[w] = (sh[w] & ~mm) | (cc & mm);
				}
			}
		}
	}
	for (i = 0; i < 20; i++) {
		dst[2 * i] = sh[i] >> 8;
		dst[2 * i + 1] = sh[i];
	}
}

/* (a line showing something VRAM changed: drawn again -- now, if this
 * frame's still to draw it; and in the next frame drawn) */
static void mark_line(gb_t *g, int ly)
{
	if (ly >= 0 && ly < GB_H) {
		g->ldirty_next[ly] = 1;
		if (ly >= g->line_drawn)
			g->ldirty[ly] = 1;
	}
}

/* (map 0 or 1's row r changed: the lines showing it, the background's by
 * SCY, the window's from WY) */
static void mark_row(gb_t *g, int map, int r)
{
	uint8_t lcdc = IO(R_LCDC);
	int k;

	if ((lcdc & 0x01) && (lcdc & 0x08 ? 1 : 0) == map) {
		int y0 = r * 8 - IO(R_SCY);

		for (k = 0; k < 8; k++)
			mark_line(g, (y0 + k) & 255);
	}
	if ((lcdc & 0x21) == 0x21 && IO(R_WX) <= 166 && (lcdc & 0x40 ? 1 : 0) == map)
		for (k = 0; k < 8; k++)
			mark_line(g, IO(R_WY) + r * 8 + k);
}

/* (each visible row's tiles: tmask, the background's [0] and the window's
 * [1] -- a tile number, the rows of its map it's in) */
static void tmask_make(gb_t *g)
{
	uint8_t lcdc = IO(R_LCDC);
	int k, r, i;

	memset(g->tmask, 0, sizeof(g->tmask));
	for (k = 0; k < 2; k++) {
		int map, r0, nr, c0;

		if (!k) {
			if (!(lcdc & 0x01))
				continue;
			map = lcdc & 0x08 ? 1 : 0;
			r0 = IO(R_SCY) >> 3, nr = 19, c0 = IO(R_SCX) >> 3;
		} else {
			if ((lcdc & 0x21) != 0x21 || IO(R_WX) > 166 || IO(R_WY) >= GB_H)
				continue;
			map = lcdc & 0x40 ? 1 : 0;
			r0 = 0, nr = (GB_H - IO(R_WY) + 7) >> 3, c0 = 0;
		}
		for (r = r0; r < r0 + nr; r++) {
			const uint8_t *e = g->vram + 0x1800 + map * 0x400 + (r & 31) * 32;
			uint32_t bit = 1UL << (r & 31);

			for (i = 0; i < 21; i++)
				g->tmask[k][e[(c0 + i) & 31]] |= bit;
		}
	}
	g->tmask_gen = g->gen + 1;
}

/* (a map entry written, v: its row noted for that tile -- the one it held,
 * still noted too: drawn again, needlessly, at worst) */
static void tmask_add(gb_t *g, int map, int r, uint8_t v)
{
	uint8_t lcdc = IO(R_LCDC);

	if (g->tmask_gen != g->gen + 1)
		return;
	if ((lcdc & 0x08 ? 1 : 0) == map)
		g->tmask[0][v] |= 1UL << r;
	if ((lcdc & 0x40 ? 1 : 0) == map)
		g->tmask[1][v] |= 1UL << r;
}

/* (tile t changed -- the first time since the last frame drawn began:
 * each visible map row with it in, each sprite of it) */
static void mark_tile(gb_t *g, int t)
{
	uint8_t lcdc = IO(R_LCDC);
	int k, i;

	if (g->tmask_gen != g->gen + 1)
		tmask_make(g);
	/* (the tile's number in the maps, as LCDC has the tiles) */
	if (!(lcdc & 0x10 ? t >= 256 : t < 128)) {
		uint8_t n = lcdc & 0x10 ? t : (uint8_t)(t - 256);

		for (k = 0; k < 2; k++) {
			uint32_t m = g->tmask[k][n];
			int map = k ? (lcdc & 0x40 ? 1 : 0) : (lcdc & 0x08 ? 1 : 0), r;

			for (r = 0; m; r++, m >>= 1)
				if (m & 1)
					mark_row(g, map, r);
		}
	}
	if ((lcdc & 0x02) && t < 256) {		/* (sprites: tiles 0-255) */
		int h = lcdc & 0x04 ? 16 : 8, y;

		for (i = 0; i < 0xa0; i += 4) {
			uint8_t tn = g->oam[i + 2];

			if (h == 16 ? (tn & 0xfe) != (t & 0xfe) : tn != t)
				continue;
			for (y = g->oam[i] - 16; y < g->oam[i] - 16 + h; y++)
				mark_line(g, y);
		}
	}
}

/*
 * Lines up to "to" drawn -- those on the screen as they were last drawn,
 * no sprite on them changed, not (it's there): looked at here, not in
 * draw_line, whose frame's setting up was a call's worth each line
 */
static void draw_upto(gb_t *g, int to)
{
	while (g->line_drawn < to) {
		int ly = g->line_drawn, e = ly;

		if (g->scr) {		/* (a run of lines as they were: passed over at
					 * once -- the window's line counter moved on
					 * for those it's on) */
			const uint32_t *lg = g->line_gen;
			const uint8_t *ld = g->ldirty;
			uint32_t gen = g->gen;

			while (e < to && lg[e] == gen && !ld[e])
				e++;
			if (e > ly) {
				uint8_t lcdc = IO(R_LCDC);

				if ((lcdc & 0x21) == 0x21 && IO(R_WX) <= 166) {
					int wy = IO(R_WY);

					g->win_line += e - (wy > ly ? (wy < e ? wy : e) : ly);
				}
				gb_lines += e - ly;
				g->line_drawn = e;
				continue;
			}
		}
		g->line_drawn = ly + 1;
		draw_line(g, ly);
	}
}

/* the line a clock's in, and where in it (games read LY and STAT over and
 * over: the 68000's divu, not libgcc's 32-bit divide, a call and a loop) */
static inline int line_of(int32_t c, int *pos)
{
#ifdef __mc68000__
	uint32_t q = c < 0 ? 0 : (uint32_t)c;

	__asm__("divu.w %1,%0" : "+d" (q) : "d" ((uint16_t)GB_LINE));
	*pos = q >> 16;
	return q & 0xffff;
#else
	*pos = c % GB_LINE;
	return c / GB_LINE;
#endif
}

/* (line l's first clock: the 68000's mulu, not libgcc's 32-bit multiply) */
static inline int32_t line_at(int l)
{
#ifdef __mc68000__
	uint32_t v = (uint16_t)l;

	__asm__("mulu.w %1,%0" : "+d" (v) : "d" ((uint16_t)GB_LINE));
	return v;
#else
	return (int32_t)l * GB_LINE;
#endif
}

/* the lines the clock's passed (their drawing: as mode 3 begins), drawn
 * as things were */
static void catch_up(gb_t *g)
{
	int line, to;

	if (!g->draw || !g->lcd_on || g->line_drawn >= GB_H)
		return;
	{
		int p;

		line = line_of(g->cyc, &p);
		to = line + (p >= 80);
	}
	if (to > GB_H)
		to = GB_H;
	draw_upto(g, to);
}

static int ly_now(gb_t *g)
{
	int l, p;

	if (!g->lcd_on)
		return 0;
	l = line_of(g->cyc, &p);
	return l < 154 ? l : 153;
}

static int stat_mode(gb_t *g)
{
	int l, p;

	if (!g->lcd_on)
		return 0;
	l = line_of(g->cyc, &p);
	if (l >= 144)
		return 1;
	return p < 80 ? 2 : p < 252 ? 3 : 0;
}

/* the STAT interrupt's line, now: any wanted source */
static int stat_level(gb_t *g)
{
	uint8_t s = IO(R_STAT);
	int m = stat_mode(g);

	if (!g->lcd_on)
		return 0;
	return ((s & 0x40) && ly_now(g) == IO(R_LYC)) || ((s & 0x08) && m == 0) ||
	       ((s & 0x10) && m == 1) || ((s & 0x20) && m == 2);
}

/* when the STAT line may next change (that matters): NEVER, if no source's on */
static void stat_next(gb_t *g)
{
	uint8_t s = IO(R_STAT);
	int32_t c = g->cyc, l, p;

	g->next_stat = NEVER;
	if (!g->lcd_on || !(s & 0x78))
		return;
	{
		int pp;

		l = line_of(c, &pp);
		p = pp;
	}
	if (s & 0x28) {			/* (mode 0 or 2: each line, twice) */
		if (l < 144 && p < 80)
			g->next_stat = line_at(l) + 80;
		else if (l < 144 && p < 252)
			g->next_stat = line_at(l) + 252;
		else
			g->next_stat = line_at(l + 1);
		return;
	}
	if (s & 0x40) {			/* (LY = LYC: its line, and the next) */
		int32_t at = line_at(IO(R_LYC));

		if (IO(R_LYC) < 154 && at > c)
			g->next_stat = at;
		else if (IO(R_LYC) < 154 && at + GB_LINE > c)
			g->next_stat = at + GB_LINE;
	}
	if ((s & 0x10) && !vblank_done && VBLANK_AT < g->next_stat)
		g->next_stat = VBLANK_AT;
}


/* ---- I/O ---- */

/* (P1, the joypad, as it reads: its select bits, the keys held -- kept in
 * jp1, for the translated code's reads) */
static void p1_set(gb_t *g)
{
	uint8_t v = IO(R_P1) | 0xcf;

	if (!(v & 0x10))
		v &= ~(g->keys & 0x0f);
	if (!(v & 0x20))
		v &= ~(g->keys >> 4);
	g->jp1 = v;
}

uint8_t gb_rd_io(gb_t *g, uint16_t a)
{
	if (a >= 0x4000 && a < 0x8000 && g->page_fn) {	/* (the bank's page, first touched) */
		int i = a >> 12;
		const uint8_t *p = g->page_fn(g->bank_ctx, g->jbank, i - 4, 1);

		g->rd[i] = p;
		g->rdb[i] = p - (i << 12);
		return p[a & 0xfff];
	}
	if (a >= 0xa000 && a < 0xc000) {		/* (the cartridge's RAM, off; MBC3's clock) */
		if (!g->ram_on)
			return 0xff;
		if (g->mbc == 3 && g->ram_bank >= 8)
			return g->ram_bank <= 0x0c ? g->rtc[g->ram_bank - 8] : 0xff;
		if (g->sram && g->ram_size)
			return g->sram[(a - 0xa000) & (g->ram_size - 1)];
		return 0xff;
	}
	if (a < 0xfe00)
		return g->wram[(a - 0xe000) & 0x1fff];
	if (a < 0xfea0)
		return g->oam[a - 0xfe00];
	if (a < 0xff00)
		return 0xff;
	if (a >= 0xff80)
		return a == 0xffff ? g->ie : g->hram[a - 0xff80];
	switch (a) {
	case R_P1:
		p1_set(g);
		return g->jp1;
	case R_DIV:
		return (g->cyc - g->div_base) >> 8;
	case R_TIMA:
		timer_sync(g);
		return IO(R_TIMA);
	case R_TAC:
		return IO(R_TAC) | 0xf8;
	case R_IF:
		return IO(R_IF) | 0xe0;
	case R_STAT:
		return 0x80 | (IO(R_STAT) & 0x78) | (ly_now(g) == IO(R_LYC) && g->lcd_on ? 4 : 0) | stat_mode(g);
	case R_LY:
		return ly_now(g);
	}
	return IO(a);
}

void gb_wr_io(gb_t *g, uint16_t a, uint8_t v)
{
	if (g->tim_in && !g->tim_nest) {
		/* (in the timer's handler, watched: the sound's registers,
		 * what's looked for; the picture's memory, the machine's other
		 * registers but the timer's own: not the sound's alone) */
		if (a >= 0xff10 && a < 0xff40)
			g->tim_apu++;
		else if ((a >= 0x8000 && a < 0xa000) || (a >= 0xfe00 && a < 0xff80 && (a < 0xff05 || a > 0xff07)))
			g->tim_bad = 1;
	}
	if (a < 0x8000) {
		mbc_write(g, a, v);
		return;
	}
	if (a < 0xa000) {
		if (g->vram[a - 0x8000] != v) {	/* (the same again: nothing to draw first) */
			int o = a - 0x8000;

			catch_up(g);
			g->vram[o] = v;
			g->vdirty = 1;
			/* (which tile, or which map row: the lines showing it drawn
			 * again -- not all of them) */
			if (g->scr) {
				if (o >= 0x1800) {
					mark_row(g, (o - 0x1800) >> 10, ((o - 0x1800) >> 5) & 31);
					tmask_add(g, (o - 0x1800) >> 10, ((o - 0x1800) >> 5) & 31, v);
				}
				else if (!g->tseen[o >> 4]) {
					g->tseen[o >> 4] = 1;
					mark_tile(g, o >> 4);
				}
			}
			if (o < 0x1800) {		/* (a tile's: its row decoded again) */
				const uint8_t *p = g->vram + (o & ~1);

				g->tdec[o >> 4][(o >> 1) & 7] = spread[p[0]] | spread[p[1]] << 1;
				if (g->scr && g->stile_ok)
					stile_make(g, o >> 4, (o >> 1) & 7);
			}
		}
		return;
	}
	if (a < 0xc000) {
		if (!g->ram_on)
			return;
		if (g->mbc == 3 && g->ram_bank >= 8) {
			if (g->ram_bank <= 0x0c)
				g->rtc[g->ram_bank - 8] = v;
			return;
		}
		if (g->sram && g->ram_size) {	/* (a small one: wrapped) */
			g->sram[(a - 0xa000) & (g->ram_size - 1)] = v;
			g->sram_dirty = 1;
		}
		return;
	}
	if (a < 0xfe00) {
		g->wram[(a - 0xe000) & 0x1fff] = v;
		return;
	}
	if (a < 0xfea0) {
		if (g->oam[a - 0xfe00] != v) {
			catch_up(g);
			g->oam[a - 0xfe00] = v;
			g->vdirty = 1;
			g->spr_ok = 0;
			if (g->line_drawn > 0 && g->line_drawn < GB_H)
				g->gen++;	/* (mid-frame: what's left, all of it) */
		}
		return;
	}
	if (a < 0xff00)
		return;
	if (a >= 0xff80) {
		if (a == 0xffff) {
			g->ie = v;
			g->target = g->cyc;	/* (an interrupt may be due now) */
		} else
			g->hram[a - 0xff80] = v;
		return;
	}
	switch (a) {
	case R_P1:
		IO(R_P1) = v & 0x30;
		if ((v & 0x30) != 0x30)
			g->p1_polls++;
		p1_set(g);
		return;
	case R_SC:
		IO(R_SC) = v;
		if ((v & 0x81) == 0x81) {	/* (a byte out, at once: nobody at the other end) */
			if (g->serial_out)
				g->serial_out(IO(R_SB));
			IO(R_SB) = 0xff;
			IO(R_SC) = v & 0x7f;
			IO(R_IF) |= 0x08;
			g->target = g->cyc;
		}
		return;
	case R_DIV:
		g->div_base = g->cyc;
		return;
	case R_TIMA:
		timer_sync(g);
		IO(R_TIMA) = v;
		timer_sync(g);
		g->target = g->cyc;
		return;
	case R_TMA:
		timer_sync(g);
		IO(R_TMA) = v;
		return;
	case R_TAC:
		timer_sync(g);
		IO(R_TAC) = v & 7;
		g->tima_t = g->cyc;
		timer_sync(g);
		g->target = g->cyc;
		return;
	case R_IF:
		IO(R_IF) = v & 0x1f;
		g->target = g->cyc;
		return;
	case R_LCDC:
		if (IO(R_LCDC) == v)
			return;
		catch_up(g);
		g->vdirty = 1;
		g->spr_ok = 0;
		g->gen++;
		if ((v ^ IO(R_LCDC)) & 0x80) {
			if (v & 0x80) {		/* (on: the frame begins again, line 0 now) */
				int32_t d = g->cyc;

				g->lcd_on = g->jlcd = 1;
				g->cyc -= d, g->target -= d, g->div_base -= d, g->tima_t -= d;
				if (timer_next != NEVER)
					timer_next -= d;
				g->line_drawn = 0;
				g->win_line = 0;
				vblank_done = 0;
			} else {
				g->lcd_on = g->jlcd = 0;
				if (g->draw)
					memset(g->fb, 0, sizeof(g->fb));
				if (g->draw && g->scr) {	/* (off: white) */
					int y;

					g->scr_dirty = 1;
					memset(g->scr_line, 1, sizeof(g->scr_line));
				for (y = 0; y < g->scale * GB_H; y++)
						memset(g->scr + y * g->scr_stride, 0, GB_W / 8 * g->scale);
				}
			}
		}
		IO(R_LCDC) = v;
		stat_next(g);
		g->target = g->cyc;
		return;
	case R_STAT:
		IO(R_STAT) = v & 0x78;
		g->jstat = v & 0x78;
		g->stat_line = stat_level(g);
		stat_next(g);
		g->target = g->cyc;
		return;
	case R_LY:
		return;
	case R_LYC:
		IO(R_LYC) = v;
		g->jlyc = v;
		stat_next(g);
		g->target = g->cyc;
		return;
	case R_DMA: {
		int i;

		const uint8_t *src = g->rdb[v >> 4];
		uint8_t buf[0xa0];

		catch_up(g);
		if (src)
			src += (int16_t)(v << 8);
		else {			/* (from I/O's pages: a byte at a time) */
			for (i = 0; i < 0xa0; i++)
				buf[i] = gb_rd(g, (v << 8) | i);
			src = buf;
		}
		if (memcmp(g->oam, src, 0xa0)) {	/* (the same again, as often: nothing) */
			memcpy(g->oam, src, 0xa0);
			g->vdirty = 1;
			g->spr_ok = 0;
			if (g->line_drawn > 0 && g->line_drawn < GB_H)
				g->gen++;	/* (mid-frame: all of it) */
		}
		IO(R_DMA) = v;
		return;
	}
	case R_SCY: case R_SCX: case R_WY: case R_WX:
		if (IO(a) != v) {
			catch_up(g);
			IO(a) = v;
			g->vdirty = 1;
			g->gen++;
		}
		return;
	case R_BGP:
		if (IO(a) != v) {		/* (the same again -- games set it each
					 * frame: nothing; a white one, too, as was) */
			catch_up(g);
			IO(a) = v;
			pal_make(g->bgpal, v);
			g->vdirty = 1;
			g->gen++;
			g->stile_ok = 0;		/* (made again as it's next drawn) */
		}
		return;
	case R_OBP0: case R_OBP1:
		if (IO(a) != v) {
			catch_up(g);
			IO(a) = v;
			pal_make(g->obpal[a - R_OBP0], v);
			g->vdirty = 1;
			g->gen++;
		}
		return;
	}
	IO(a) = v;
}


/* ---- events: the clock reached target ---- */

static void set_target(gb_t *g)
{
	int32_t t = GB_FRAME;

	if (!vblank_done && g->lcd_on && VBLANK_AT < t)
		t = VBLANK_AT;
	if (g->next_stat < t)
		t = g->next_stat;
	if (timer_next < t)
		t = timer_next;
	g->target = t;
}

void gb_events(gb_t *g)
{
	if (!vblank_done && g->cyc >= VBLANK_AT) {
		vblank_done = 1;
		if (g->lcd_on) {
			catch_up(g);
			if (g->draw)
				draw_upto(g, GB_H);
			IO(R_IF) |= 0x01;
		}
	}
	if (g->cyc >= g->next_stat) {
		int lv = stat_level(g);

		if (lv && !g->stat_line)
			IO(R_IF) |= 0x02;
		g->stat_line = lv;
		stat_next(g);
		if (g->next_stat <= g->cyc)	/* (at a boundary exactly: past it) */
			g->next_stat = g->cyc + 1;
	}
	if (g->cyc >= timer_next)
		timer_sync(g);
	if (g->cyc >= GB_FRAME)
		g->frame_done = 1;
	set_target(g);
}

void gb_frame(gb_t *g)
{
	int drawing;

	p1_set(g);			/* (the keys, as the front end has them now) */
	timer_sync(g);			/* (its count kept up, were its interrupt not raised) */

	/* (nothing shown changed since the last frame drawn: that one again) */
	if (g->draw && !g->vdirty && g->fb_valid)
		g->draw = 0;
	if (g->draw)
		g->vdirty = 0;
	drawing = g->draw;
	if (drawing && g->scr) {
		/* (each sprite changed since the last frame drawn: the lines it
		 * was on, and is on, drawn again) */
		int i, h = IO(R_LCDC) & 0x04 ? 16 : 8;

		memset(g->ldirty, 0, sizeof(g->ldirty));
		for (i = 0; i < 0xa0; i += 4) {
			const uint8_t *o = g->oam + i, *l = g->oam_last + i;
			int k, y, y0;

			if (*(const u32a *)o == *(const u32a *)l)	/* (its 4 bytes as one) */
				continue;
			for (k = 0; k < 2; k++) {
				y0 = (k ? l[0] : o[0]) - 16;
				for (y = y0 < 0 ? 0 : y0; y < y0 + h && y < GB_H; y++)
					g->ldirty[y] = 1;
			}
		}
		memcpy(g->oam_last, g->oam, 0xa0);
		/* (VRAM written since the last frame drawn began: its lines) */
		for (i = 0; i < GB_H / 4; i++)	/* (4 lines at a time) */
			((u32a *)g->ldirty)[i] |= ((u32a *)g->ldirty_next)[i];
		memset(g->ldirty_next, 0, sizeof(g->ldirty_next));
		memset(g->tseen, 0, sizeof(g->tseen));
	}
	g->frame_done = 0;
	stat_next(g);
	set_target(g);
	while (!g->frame_done) {
#ifdef GB_JIT
		if (g->jit) {
			extern void gb_jit_run(gb_t *g);

			gb_jit_run(g);
		} else
#endif
			gb_interpret(g);
		if (g->cyc >= g->target)
			gb_events(g);
		else
			set_target(g);
	}
	/* the next frame: the clocks from 0 again */
	g->cyc -= GB_FRAME;
	g->div_base -= GB_FRAME;
	g->tima_t -= GB_FRAME;
	if (timer_next != NEVER)
		timer_next -= GB_FRAME;
	g->line_drawn = 0;
	g->win_line = 0;
	vblank_done = 0;
	g->stat_line = stat_level(g);
	if (drawing)
		g->fb_valid = 1;
}


/* ---- the CPU ---- */

/* clocks each opcode takes (a conditional one: not taken) */
const uint8_t gb_cyc_op[256] = {
	 4,12, 8, 8, 4, 4, 8, 4,20, 8, 8, 8, 4, 4, 8, 4,
	 4,12, 8, 8, 4, 4, 8, 4,12, 8, 8, 8, 4, 4, 8, 4,
	 8,12, 8, 8, 4, 4, 8, 4, 8, 8, 8, 8, 4, 4, 8, 4,
	 8,12, 8, 8,12,12,12, 4, 8, 8, 8, 8, 4, 4, 8, 4,
	 4, 4, 4, 4, 4, 4, 8, 4, 4, 4, 4, 4, 4, 4, 8, 4,
	 4, 4, 4, 4, 4, 4, 8, 4, 4, 4, 4, 4, 4, 4, 8, 4,
	 4, 4, 4, 4, 4, 4, 8, 4, 4, 4, 4, 4, 4, 4, 8, 4,
	 8, 8, 8, 8, 8, 8, 4, 8, 4, 4, 4, 4, 4, 4, 8, 4,
	 4, 4, 4, 4, 4, 4, 8, 4, 4, 4, 4, 4, 4, 4, 8, 4,
	 4, 4, 4, 4, 4, 4, 8, 4, 4, 4, 4, 4, 4, 4, 8, 4,
	 4, 4, 4, 4, 4, 4, 8, 4, 4, 4, 4, 4, 4, 4, 8, 4,
	 4, 4, 4, 4, 4, 4, 8, 4, 4, 4, 4, 4, 4, 4, 8, 4,
	 8,12,12,16,12,16, 8,16, 8,16,12, 0,12,24, 8,16,
	 8,12,12, 4,12,16, 8,16, 8,16,12, 4,12, 4, 8,16,
	12,12, 8, 4, 4,16, 8,16,16, 4,16, 4, 4, 4, 8,16,
	12,12, 8, 4, 4,16, 8,16,12, 8,16, 4, 4, 4, 8,16,
};

#define BC	((g->b << 8) | g->c)
#define DE	((g->d << 8) | g->e)
#define HL	((g->h << 8) | g->l)
#define SETBC(v) (g->b = (v) >> 8, g->c = (v))
#define SETDE(v) (g->d = (v) >> 8, g->e = (v))
#define SETHL(v) (g->h = (v) >> 8, g->l = (v))
#define RD(a)	gb_rd(g, (a))
#define WR(a, v) gb_wr(g, (a), (v))
#define IMM8()	RD(g->pc++)

static inline uint16_t imm16(gb_t *g)
{
	uint16_t v = RD(g->pc);

	v |= RD(g->pc + 1) << 8;
	g->pc += 2;
	return v;
}

static inline void push(gb_t *g, uint16_t v)
{
	g->sp -= 2;
	WR(g->sp + 1, v >> 8);
	WR(g->sp, v);
}

static inline uint16_t pop(gb_t *g)
{
	uint16_t v = RD(g->sp) | RD(g->sp + 1) << 8;

	g->sp += 2;
	return v;
}

/* register r (B C D E H L (HL) A) */
static inline uint8_t get_r(gb_t *g, int r)
{
	switch (r) {
	case 0: return g->b;
	case 1: return g->c;
	case 2: return g->d;
	case 3: return g->e;
	case 4: return g->h;
	case 5: return g->l;
	case 6: return RD(HL);
	default: return g->a;
	}
}

static inline void set_r(gb_t *g, int r, uint8_t v)
{
	switch (r) {
	case 0: g->b = v; break;
	case 1: g->c = v; break;
	case 2: g->d = v; break;
	case 3: g->e = v; break;
	case 4: g->h = v; break;
	case 5: g->l = v; break;
	case 6: WR(HL, v); break;
	default: g->a = v; break;
	}
}

static inline void alu(gb_t *g, int op, uint8_t v)
{
	int a = g->a, r, c;

	switch (op) {
	case 0:		/* ADD */
		r = a + v;
		g->f = ((r & 0xff) ? 0 : FZ) | (((a & 0xf) + (v & 0xf)) > 0xf ? FH : 0) | (r > 0xff ? FC : 0);
		g->a = r;
		break;
	case 1:		/* ADC */
		c = (g->f >> 4) & 1;
		r = a + v + c;
		g->f = ((r & 0xff) ? 0 : FZ) | (((a & 0xf) + (v & 0xf) + c) > 0xf ? FH : 0) | (r > 0xff ? FC : 0);
		g->a = r;
		break;
	case 2:		/* SUB */
		r = a - v;
		g->f = ((r & 0xff) ? 0 : FZ) | FN | ((a & 0xf) < (v & 0xf) ? FH : 0) | (r < 0 ? FC : 0);
		g->a = r;
		break;
	case 3:		/* SBC */
		c = (g->f >> 4) & 1;
		r = a - v - c;
		g->f = ((r & 0xff) ? 0 : FZ) | FN | ((a & 0xf) - (v & 0xf) - c < 0 ? FH : 0) | (r < 0 ? FC : 0);
		g->a = r;
		break;
	case 4:		/* AND */
		g->a = a & v;
		g->f = (g->a ? 0 : FZ) | FH;
		break;
	case 5:		/* XOR */
		g->a = a ^ v;
		g->f = g->a ? 0 : FZ;
		break;
	case 6:		/* OR */
		g->a = a | v;
		g->f = g->a ? 0 : FZ;
		break;
	default:	/* CP */
		r = a - v;
		g->f = ((r & 0xff) ? 0 : FZ) | FN | ((a & 0xf) < (v & 0xf) ? FH : 0) | (r < 0 ? FC : 0);
		break;
	}
}

static inline int cond(gb_t *g, int cc)
{
	switch (cc) {
	case 0: return !(g->f & FZ);
	case 1: return g->f & FZ;
	case 2: return !(g->f & FC);
	default: return g->f & FC;
	}
}

static void cb(gb_t *g, uint8_t op)
{
	int r = op & 7, b = (op >> 3) & 7;
	uint8_t v = get_r(g, r), c;

	g->cyc += r == 6 ? ((op & 0xc0) == 0x40 ? 12 : 16) : 8;
	switch (op >> 6) {
	case 0:
		switch (b) {
		case 0: c = v >> 7; v = v << 1 | c; break;			/* RLC */
		case 1: c = v & 1; v = v >> 1 | c << 7; break;			/* RRC */
		case 2: c = v >> 7; v = v << 1 | ((g->f >> 4) & 1); break;	/* RL */
		case 3: c = v & 1; v = v >> 1 | (g->f & FC) << 3; break;	/* RR */
		case 4: c = v >> 7; v <<= 1; break;				/* SLA */
		case 5: c = v & 1; v = (v >> 1) | (v & 0x80); break;		/* SRA */
		case 6: c = 0; v = v << 4 | v >> 4; break;			/* SWAP */
		default: c = v & 1; v >>= 1; break;				/* SRL */
		}
		g->f = (v ? 0 : FZ) | (c ? FC : 0);
		set_r(g, r, v);
		break;
	case 1:		/* BIT */
		g->f = (g->f & FC) | FH | ((v >> b) & 1 ? 0 : FZ);
		break;
	case 2:		/* RES */
		set_r(g, r, v & ~(1 << b));
		break;
	default:	/* SET */
		set_r(g, r, v | 1 << b);
		break;
	}
}

/* an interrupt due: taken (IME), or a HALT ended */
int gb_irq(gb_t *g)
{
	uint8_t p = g->ie & IO(R_IF) & 0x1f;
	int i;

	if (!p)
		return 0;
	g->halted = 0;
	if (!g->ime)
		return 0;
	for (i = 0; !(p & (1 << i)); i++)
		;
	IO(R_IF) &= ~(1 << i);
	g->ime = 0;
	push(g, g->pc);
	if (g->tim_in) {		/* (in the timer's: this one's writes not its) */
		if (!g->tim_nest)
			g->tim_nest = 1, g->nest_sp = g->sp;
	} else if (i == 2 && !g->tim_bad && !g->tim_skip && !g->mus_off) {
		/* (the first 64 watched, then one in 16: seen to write the
		 * sound's often enough, and nothing else: no more of them) */
		if (g->tim_seen >= 64 && g->tim_apu >= 16)
			g->tim_skip = 1;
		else if (g->tim_seen < 64 || !(++g->tim_n & 15)) {
			g->tim_seen++;
			g->tim_in = 1;
			g->tim_sp = g->sp;
		}
	}
	g->pc = 0x40 + 8 * i;
	g->cyc += 20;
	return 1;
}

static void step1(gb_t *g);

/* one instruction at pc (the timer's handler, watched: is it out of it) */
void gb_step(gb_t *g)
{
	step1(g);
	if (g->tim_in) {
		if (g->sp > g->tim_sp)
			g->tim_in = g->tim_nest = 0;
		else if (g->tim_nest && g->sp > g->nest_sp)
			g->tim_nest = 0;
	}
}

static void step1(gb_t *g)
{
	uint8_t op = IMM8();
	int t;
	uint16_t w;

	g->cyc += gb_cyc_op[op];
	if (op >= 0x40 && op < 0x80) {			/* LD r, r' (and HALT) */
		if (op == 0x76) {
			if (!g->ime && (g->ie & IO(R_IF) & 0x1f))
				return;		/* (the HALT bug: left out -- it just doesn't halt) */
			g->halted = 1;
			g->target = g->cyc;
			return;
		}
		set_r(g, (op >> 3) & 7, get_r(g, op & 7));
		return;
	}
	if (op >= 0x80 && op < 0xc0) {			/* ALU A, r */
		alu(g, (op >> 3) & 7, get_r(g, op & 7));
		return;
	}
	switch (op) {
	case 0x00: break;
	case 0x01: w = imm16(g); SETBC(w); break;
	case 0x11: w = imm16(g); SETDE(w); break;
	case 0x21: w = imm16(g); SETHL(w); break;
	case 0x31: g->sp = imm16(g); break;
	case 0x02: WR(BC, g->a); break;
	case 0x12: WR(DE, g->a); break;
	case 0x22: w = HL; WR(w, g->a); w++; SETHL(w); break;
	case 0x32: w = HL; WR(w, g->a); w--; SETHL(w); break;
	case 0x0a: g->a = RD(BC); break;
	case 0x1a: g->a = RD(DE); break;
	case 0x2a: w = HL; g->a = RD(w); w++; SETHL(w); break;
	case 0x3a: w = HL; g->a = RD(w); w--; SETHL(w); break;
	case 0x03: w = BC + 1; SETBC(w); break;
	case 0x13: w = DE + 1; SETDE(w); break;
	case 0x23: w = HL + 1; SETHL(w); break;
	case 0x33: g->sp++; break;
	case 0x0b: w = BC - 1; SETBC(w); break;
	case 0x1b: w = DE - 1; SETDE(w); break;
	case 0x2b: w = HL - 1; SETHL(w); break;
	case 0x3b: g->sp--; break;
	case 0x09: case 0x19: case 0x29: case 0x39: {
		uint16_t hl = HL, v = op == 0x09 ? BC : op == 0x19 ? DE : op == 0x29 ? hl : g->sp;
		uint32_t r = (uint32_t)hl + v;

		g->f = (g->f & FZ) | (((hl & 0xfff) + (v & 0xfff)) > 0xfff ? FH : 0) | (r > 0xffff ? FC : 0);
		SETHL(r);
		break;
	}
	case 0x04: case 0x0c: case 0x14: case 0x1c: case 0x24: case 0x2c: case 0x34: case 0x3c: {
		int r = (op >> 3) & 7;
		uint8_t v = get_r(g, r) + 1;

		g->f = (g->f & FC) | (v ? 0 : FZ) | ((v & 0xf) == 0 ? FH : 0);
		set_r(g, r, v);
		break;
	}
	case 0x05: case 0x0d: case 0x15: case 0x1d: case 0x25: case 0x2d: case 0x35: case 0x3d: {
		int r = (op >> 3) & 7;
		uint8_t v = get_r(g, r) - 1;

		g->f = (g->f & FC) | FN | (v ? 0 : FZ) | ((v & 0xf) == 0xf ? FH : 0);
		set_r(g, r, v);
		break;
	}
	case 0x06: case 0x0e: case 0x16: case 0x1e: case 0x26: case 0x2e: case 0x36: case 0x3e:
		set_r(g, (op >> 3) & 7, IMM8());
		break;
	case 0x07: t = g->a >> 7; g->a = g->a << 1 | t; g->f = t ? FC : 0; break;		/* RLCA */
	case 0x0f: t = g->a & 1; g->a = g->a >> 1 | t << 7; g->f = t ? FC : 0; break;		/* RRCA */
	case 0x17: t = g->a >> 7; g->a = g->a << 1 | ((g->f >> 4) & 1); g->f = t ? FC : 0; break; /* RLA */
	case 0x1f: t = g->a & 1; g->a = g->a >> 1 | (g->f & FC) << 3; g->f = t ? FC : 0; break;	/* RRA */
	case 0x08: w = imm16(g); WR(w, g->sp); WR(w + 1, g->sp >> 8); break;
	case 0x10: g->pc++; break;					/* STOP (as a NOP) */
	case 0x18: { int8_t e = IMM8(); g->pc += e; break; }
	case 0x20: case 0x28: case 0x30: case 0x38: {
		int8_t e = IMM8();

		if (cond(g, (op >> 3) & 3)) {
			g->pc += e;
			g->cyc += 4;
		}
		break;
	}
	case 0x27: {						/* DAA */
		int a = g->a, u = 0, c = g->f & FC;

		if ((g->f & FH) || (!(g->f & FN) && (a & 0xf) > 9))
			u = 6;
		if (c || (!(g->f & FN) && a > 0x99)) {
			u |= 0x60;
			c = FC;
		}
		a = g->f & FN ? a - u : a + u;
		g->a = a;
		g->f = (g->a ? 0 : FZ) | (g->f & FN) | c;
		break;
	}
	case 0x2f: g->a = ~g->a; g->f |= FN | FH; break;
	case 0x37: g->f = (g->f & FZ) | FC; break;
	case 0x3f: g->f = (g->f & FZ) | ((g->f & FC) ^ FC); break;

	case 0xc0: case 0xc8: case 0xd0: case 0xd8:
		if (cond(g, (op >> 3) & 3)) {
			g->pc = pop(g);
			g->cyc += 12;
		}
		break;
	case 0xc9: g->pc = pop(g); break;
	case 0xd9: g->pc = pop(g); g->ime = 1; g->target = g->cyc; break;
	case 0xc1: w = pop(g); SETBC(w); break;
	case 0xd1: w = pop(g); SETDE(w); break;
	case 0xe1: w = pop(g); SETHL(w); break;
	case 0xf1: w = pop(g); g->a = w >> 8; g->f = w & 0xf0; break;
	case 0xc5: push(g, BC); break;
	case 0xd5: push(g, DE); break;
	case 0xe5: push(g, HL); break;
	case 0xf5: push(g, g->a << 8 | g->f); break;
	case 0xc2: case 0xca: case 0xd2: case 0xda:
		w = imm16(g);
		if (cond(g, (op >> 3) & 3)) {
			g->pc = w;
			g->cyc += 4;
		}
		break;
	case 0xc3: g->pc = imm16(g); break;
	case 0xe9: g->pc = HL; break;
	case 0xc4: case 0xcc: case 0xd4: case 0xdc:
		w = imm16(g);
		if (cond(g, (op >> 3) & 3)) {
			push(g, g->pc);
			g->pc = w;
			g->cyc += 12;
		}
		break;
	case 0xcd: w = imm16(g); push(g, g->pc); g->pc = w; break;
	case 0xc7: case 0xcf: case 0xd7: case 0xdf: case 0xe7: case 0xef: case 0xf7: case 0xff:
		push(g, g->pc);
		g->pc = op & 0x38;
		break;
	case 0xc6: case 0xce: case 0xd6: case 0xde: case 0xe6: case 0xee: case 0xf6: case 0xfe:
		alu(g, (op >> 3) & 7, IMM8());
		break;
	case 0xcb: cb(g, IMM8()); break;
	case 0xe0: WR(0xff00 | IMM8(), g->a); break;
	case 0xf0: g->a = RD(0xff00 | IMM8()); break;
	case 0xe2: WR(0xff00 | g->c, g->a); break;
	case 0xf2: g->a = RD(0xff00 | g->c); break;
	case 0xea: WR(imm16(g), g->a); break;
	case 0xfa: g->a = RD(imm16(g)); break;
	case 0xe8: case 0xf8: {
		int8_t e = IMM8();
		uint16_t sp = g->sp, r = sp + e;

		g->f = (((sp & 0xf) + (e & 0xf)) > 0xf ? FH : 0) | (((sp & 0xff) + (e & 0xff)) > 0xff ? FC : 0);
		if (op == 0xe8)
			g->sp = r;
		else
			SETHL(r);
		break;
	}
	case 0xf9: g->sp = HL; break;
	case 0xf3: g->ime = 0; g->ime_next = 0; break;
	case 0xfb: g->ime_next = 1; g->target = g->cyc; break;	/* (on after the next) */
	default:	/* (no such instruction: the real one locks up -- here, it waits) */
		g->pc--;
		g->halted = 1;
		g->ime = 0;
		g->target = g->cyc;
		break;
	}
}

void gb_interpret(gb_t *g)
{
	if (g->ime_next) {		/* (EI's: on, but one more instruction first -- a DI
					 * there turns it off again) */
		g->ime_next = 0;
		g->ime = 1;
		if (!g->halted)
			gb_step(g);
	}
	gb_irq(g);
	if (g->halted) {
		if (g->cyc < g->target)
			g->cyc = g->target;	/* (nothing till the next event) */
		return;
	}
	while (g->cyc < g->target)
		gb_step(g);
}
