/*
 * gbcore.h: a Game Boy (the original, DMG) for Nugget Linux -- the machine
 * itself, in portable C: the CPU (an interpreter: gbjit.c translates the
 * ROM's code for the 68000), memory and the cartridge's bank controller
 * (MBC1, MBC3, MBC5), the timer, the picture (a line at a time, drawn only
 * as it's needed), the joypad. No sound yet.
 *
 * Copyright (C) 2026 the Nugget Linux port. GPL-2.0-or-later.
 */
#ifndef GBCORE_H
#define GBCORE_H

#include <stdint.h>

#define GB_W		160
#define GB_H		144
#define GB_LINE		456		/* (clocks a line) */
#define GB_FRAME	(154 * GB_LINE)	/* 70224 clocks: 59.7 frames a second */
#define GB_CLOCK	4194304

/* the joypad's buttons (gb_t's keys: 1 held) */
#define GB_RIGHT	0x01
#define GB_LEFT		0x02
#define GB_UP		0x04
#define GB_DOWN		0x08
#define GB_A		0x10
#define GB_B		0x20
#define GB_SELECT	0x40
#define GB_START	0x80

/* the flags, F's bits */
#define FZ		0x80
#define FN		0x40
#define FH		0x20
#define FC		0x10

typedef struct gb gb_t;

/*
 * The cartridge's ROM, a 16 KB bank at a time (the front end's: from a
 * file in memory, or a cache of banks read from the disk as they're
 * wanted). Bank 0 is asked for once and kept.
 */
typedef const uint8_t *(*gb_bank_fn)(void *ctx, int bank);
/*
 * Or (gb_set_pages) a 4 KB page at a time, as it's first touched: bank's
 * page (0-3) -- load 0, only if it's kept already (else NULL); 1, read in
 * if it must be. The front end calls gb_page_gone when it lets one go.
 */
typedef const uint8_t *(*gb_page_fn)(void *ctx, int bank, int page, int load);

struct gb {
	/* the CPU (gbjit.c's code knows these places: keep them first) */
	uint8_t a, f, b, c, d, e, h, l;		/* 0..7 */
	uint16_t sp, pc;			/* 8, 10 */
	int32_t cyc;				/* 12: clocks since the frame began */
	int32_t target;				/* 16: run till cyc reaches it */
	const uint8_t *rd[16];			/* 20: reading a 4 KB page (NULL: gb_rd_io) --
						 * not 4000-7FFF's: rdb's, they're switched there */
	uint8_t *wr[16];			/* 84: writing one (NULL: gb_wr_io) */
	uint8_t ime, ime_next, halted, stopped;	/* 148 */
	/* the translator's (gbjit.c, gbjit_s.S: these places fixed too) */
	uint16_t jccr;				/* 152: the flags, as the 68000's CCR: Z bit 2, C
						 * bits 0 and 4 (C and X) -- F's Z and C */
	uint8_t nh;				/* 154: F's N and H, where F has them */
	uint8_t jexit;				/* 155: why it came back: 0 time's up (or
						 * looked at), 1 no code for pc, 2 one to interpret */
	uint16_t jbank;				/* 156: the 4000 page's bank (its code's) */
	uint16_t jpad;
	void *jhash;				/* 160: code by address and bank */
	void *jfn_rd;				/* 164: gb_rd_io */
	void *jfn_wr;				/* 168: gb_wr_io */
	void *jlink;				/* 172: a jump to patch, once its code's made */
	/* (rd and wr again, for the translated code's own reading and writing:
	 * each page's pointer less its address, as the 68000 takes it -- a
	 * word, signed -- so the page's plus the address is the byte; NULL as
	 * there: gb_rd_io, gb_wr_io) */
	const uint8_t *rdb[16];			/* 176 */
	uint8_t *wrb[16];			/* 240 */
	uint8_t *jhram;				/* 304: HRAM less FF80, as a word, signed (FF80 is
						 * -128): the I/O page's part that's memory */
	uint8_t jlcd, jstat, jlyc, jp1;		/* 308: lcd_on, STAT's bits 3-6, LYC -- copies, for
						 * gbjit_s.S's LY and STAT, read there; P1 as it
						 * reads (its select bits and keys: set as either
						 * changes) */
	uint8_t *jio;				/* 312: io less FF00, as a word, signed: the sound's
						 * registers written there straight (nothing plays) */
	uint8_t *jif, *jie;			/* 316, 320: IF and IE, where they are: an
						 * interrupt waiting? the code itself looks */
	int32_t rom_bank;			/* 324: the 4000 page's bank, as the MBC has it */
	uint16_t jmask;				/* 328: rom_banks - 1, for gbjit_s.S's bank switch
						 * (an MBC5's, pages from pagetab); 0: C's */
	uint16_t jpad3;
	const uint8_t **pagetab;		/* 332: (with page_fn: each bank's 4 pages as the
						 * front end keeps them, NULL those it hasn't --
						 * read at each switch, no call) */

	/* memory */
	uint8_t vram[0x2000];
	uint8_t wram[0x2000];
	uint8_t oam[0xa0] __attribute__((aligned(4)));
	uint8_t hram[0x80];
	uint8_t io[0x80];
	uint8_t ie;

	/* the cartridge */
	gb_bank_fn bank_fn;
	gb_page_fn page_fn;			/* (NULL: a bank at a time, bank_fn's) */
	void *bank_ctx;
	const uint8_t *rom0;			/* bank 0 */
	int rom_banks;				/* (16 KB) */
	int mbc;				/* 0 none, 1, 3, 5 */
	int ram_bank, ram_on, mbc1_mode;
	uint8_t *sram;				/* (the front end's: ram_size bytes) */
	int ram_size;
	int sram_dirty;				/* (written since the front end last saved it) */
	uint8_t rtc[5], rtc_latch;

	/* the timer */
	int32_t div_base;			/* (DIV: (cyc - div_base) >> 8) */
	int32_t tima_t;				/* (TIMA's clock: when it last counted) */
	int32_t timer_next;			/* (its next overflow) */
	int vblank_done;

	/* the picture */
	int lcd_on;
	int line_drawn;				/* (lines 0 .. line_drawn - 1 drawn this frame) */
	int win_line;				/* (the window's own line counter) */
	int draw;				/* (this frame is drawn: the front end's choice --
						 * left 0 by gb_frame if nothing it shows has changed
						 * since the last one drawn: fb as it is) */
	int vdirty;				/* (what it shows changed, since that frame began) */
	int fb_valid;				/* (fb's a whole frame) */
	int frame_done;
	int32_t next_stat;			/* (the next STAT event: its clock) */
	uint8_t stat_line;			/* (the STAT interrupt's line: raised, or not) */
	uint8_t fb[GB_H][GB_W / 4] __attribute__((aligned(4)));	/* the picture: 2 bits a pixel (0 white .. 3
						 * black), its first pixel the byte's top bits */
	uint8_t bgpal[256], obpal[2][256];	/* (4 pixels' colors through BGP, OBP0, OBP1) */
	uint16_t tdec[384][8];			/* (each tile's rows, decoded: 8 pixels' color
						 * numbers, 2 bits each -- kept as VRAM's written) */
	uint8_t spr_n[GB_H], spr_l[GB_H][10];	/* (each line's sprites, by OAM's order) */
	/* drawn straight to a screen (the front end's: scr not NULL), not fb:
	 * each Game Boy pixel 2 x 2 of its 1-bit pixels -- dth[0] a byte of
	 * shades (4 pixels: 2 bits each) as the top row's 8 bits, dth[1] the
	 * bottom's; stile each tile row so (through BGP): its top row's 16
	 * bits, then its bottom's */
	uint8_t *scr;				/* (pixel 0, line 0's top-left byte) */
	int scr_stride;
	int scale;				/* (2: each pixel 2 x 2 of the screen's; 1: one of
						 * them, its gray dithered by where it is on the
						 * screen -- gb_scr_set's) */
	uint8_t dth[2][256];
	uint8_t dth1[2][2][256];		/* (scale 1: a byte of shades as 4 bits -- by the
						 * row's evenness, then the first pixel's x's) */
	uint32_t stile[384][8];			/* (scale 1: its 4 bytes, each a row's 8 bits --
						 * byte 2 * x's evenness + the row's) */
	int stile_ok;				/* (stile as BGP and the tiles have it) */
	uint32_t stb[2][256];			/* (stile's parts: a decoded row's high byte's,
						 * its low's -- or'd, the row's) */
	/* (a line on the screen as it was last drawn: drawn again only if what
	 * it shows changed -- gen counts the changes to everything but the
	 * sprites (VRAM, scrolls, palettes, LCDC, the screen itself, OAM in
	 * mid-frame); the sprites, by OAM as the last frame drawn had it: each
	 * sprite changed since, the lines it was on and is on, ldirty) */
	uint32_t gen;
	int scr_dirty;				/* (a line drawn since the front end last looked) */
	uint8_t scr_line[GB_H];			/* (and which: the front end clears them -- a
						 * window's copy, only those) */
	uint32_t line_gen[GB_H];
	uint8_t oam_last[0xa0] __attribute__((aligned(4)));
	uint8_t ldirty[GB_H] __attribute__((aligned(4)));
	/* (VRAM written: the lines showing what changed marked there and then
	 * -- in ldirty, those of this frame still to be drawn; in ldirty_next,
	 * all of them, for the next frame drawn; tseen, the tiles already
	 * looked for since the last frame drawn began) */
	uint8_t ldirty_next[GB_H] __attribute__((aligned(4)));
	uint8_t tseen[384];
	/* (which rows show each tile number: the background's, the window's --
	 * made when first wanted after gen changed, added to as the maps are
	 * written; tmask_gen the gen it was made for, +1) */
	uint32_t tmask[2][256];
	uint32_t tmask_gen;
	int spr_ok;				/* (those lists as OAM and LCDC have them) */

	/* the joypad, serial (a test ROM's output) */
	uint8_t keys;
	uint8_t p1_polls;			/* (counts on as the game asks for them) */

	/* the sound's code, not run (no sound here): a timer interrupt whose
	 * handler has been seen to write the sound's registers and nothing
	 * else of the machine's isn't raised any more (tim_skip) -- a music
	 * driver's tick, several a frame. tim_in: in the handler, watched
	 * (interpreted; the stack at tim_sp or below), tim_nest another
	 * interrupt's in it (nest_sp); tim_seen those watched so far,
	 * tim_apu the sound's writes in them; tim_bad: it does more, left
	 * alone. mus_off the front end's: never */
	uint8_t mus_off, tim_skip, tim_in, tim_nest, tim_bad;
	uint16_t tim_sp, nest_sp, tim_n, tim_seen, tim_apu;
	void (*serial_out)(int c);

	/* the translator's (gbjit.c): its own; NULL, the interpreter alone */
	void *jit;
};

/* a cartridge's header: what's needed; 0, or -1 (not one we can run) */
int gb_init(gb_t *g, gb_bank_fn fn, void *ctx);
/* the cartridge's banks a page at a time from now on (bank 0 still bank_fn's) */
void gb_set_pages(gb_t *g, gb_page_fn fn, const uint8_t **tab);
/* (the front end's: that page let go -- its pointers taken away, if mapped) */
void gb_page_gone(gb_t *g, int bank, int page);
/* drawn straight onto a screen from now on (scr NULL: into fb): its
 * pixel 0's byte, a row's bytes, the scale (1, 2); dth set first */
void gb_scr_set(gb_t *g, uint8_t *scr, int stride, int scale);
/* its save RAM's size (0: none): the front end gives gb_t's sram that much */
int gb_ram_size(const uint8_t *rom0);
/* one frame of the machine's time (GB_FRAME clocks) */
void gb_frame(gb_t *g);

/* (for gbjit.c, and the interpreter) */
uint8_t gb_rd_io(gb_t *g, uint16_t a);
void gb_wr_io(gb_t *g, uint16_t a, uint8_t v);
void gb_events(gb_t *g);
void gb_interpret(gb_t *g);		/* run till cyc >= target (or something needs looking at) */
void gb_rom_bank(gb_t *g);		/* (the 4000-7FFF page: rom_bank's) */

static inline uint8_t gb_rd(gb_t *g, uint16_t a)
{
	const uint8_t *p = g->rdb[a >> 12];	/* (rdb, not rd: 4000-7FFF's kept
						 * only there, by gbjit_s.S) */

	return p ? p[(int16_t)a] : gb_rd_io(g, a);
}

static inline void gb_wr(gb_t *g, uint16_t a, uint8_t v)
{
	uint8_t *p = g->wr[a >> 12];

	if (p)
		p[a & 0xfff] = v;
	else
		gb_wr_io(g, a, v);
}

#endif
