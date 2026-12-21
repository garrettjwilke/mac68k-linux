/*
 * gbjit.c: the Game Boy's code, from its ROM, translated for the 68000 a
 * block at a time (a straight run of instructions, to a jump: 32 at most)
 * and kept, by its address and bank -- run instead of interpreted.
 *
 * The translated code (gbjit_s.S has its registers): a4 the gb_t, d7 the
 * clock, d4 A, d6 the flags as the 68000's own CCR (Z, and C kept in both
 * C and X: ADC, RL and the rest use X); F's N and H in gb_t's nh. B, C, D,
 * E, H, L and SP stay in gb_t -- a 68000 instruction reaches each (d16(a4))
 * as cheaply as most would a register. Memory at a known place is reached
 * as it is (work RAM, HRAM: their own addresses; bank 0's ROM: its byte,
 * there and then); through a register, gbjit_s.S's rd and wr (a page's
 * pointer, or C for the rest). A block's clocks are added at its exits
 * (and before C's I/O, which wants the time); each exit looks at the time
 * (the next event) and goes on to the next block -- the first time through
 * the dispatcher, then (in the same bank) a jump patched straight to it.
 *
 * Not translated (C's interpreter does them, one at a time): code in RAM,
 * DAA, HALT, STOP, and the rest that's seldom.
 *
 * Copyright (C) 2026 the Nugget Linux port. GPL-2.0-or-later.
 */
/* (speed, not size, for the machine and its translator: the app's -Os
 * made them a call where an instruction would do) */
#pragma GCC optimize ("O2")

#include <stdint.h>
#include <string.h>
#include <stddef.h>
#include <sys/mman.h>
#include "gbcore.h"

#define NHASH		4096	/* (gbjit_s.S's mask: 4095) */
#define PIECE		32768		/* (the code's room: pieces of this) */
#define NPIECE		12		/* (4 our own; the rest 16 KB each, the front
					 * end's -- gb_jit_more -- when they're full) */
#define MAXBLOCK	32		/* (instructions a block, at most) */
#define ROOM		4096		/* (a block's worst: room left for one) */

/* gb_t's places (gbcore.h) */
#define O_B		2
#define O_SP		8
#define O_TARGET	16
#define O_RD		20
#define O_IME		148
#define O_IMENEXT	149
#define O_HALTED	150
#define O_NH		154

struct hent { uint32_t key; void *code; };

struct jit {
	struct hent *hash;
	uint8_t *blkn;			/* (a check's, NULL else: each block's instructions,
					 * as it runs them) */
	uint8_t *chk;			/* (a check's: times it's been checked) */
	void (*check)(const char *);	/* (on: the interpreter checks each new block) */
	uint8_t *piece[NPIECE];
	long psize[NPIECE];
	int npiece, nbase, cur;
	uint8_t *end;
	long made, flushes;		/* (blocks made; times all were thrown away) */
	uint32_t link_key;		/* (the key the exit at gb_t's jlink wants) */
	uint32_t nosp[64];		/* (blocks whose stack frame wasn't in work RAM: made
					 * again without the shortcut -- their keys) */
	int nnosp;
	uint8_t heat[NHASH];		/* (times a block not yet made has been come to,
					 * by its key's place in the hash: see HOT) */
};

/*
 * A block's made only once it's been come to HOT times: till then the
 * interpreter runs it (cold_run). Most are run a few times and never again
 * -- a scene's setting up: in Princess and Wizard 62% of the blocks, two
 * thirds of all there is to translate, run 8 times or fewer, under half a
 * percent of what's run -- and making one costs some 8,000 cycles an
 * instruction, interpreting it a few hundred a time: made at once, a scene
 * changing was seconds of nothing but translating, and the code's room
 * filled with what would never run again, all of it thrown away the
 * sooner. The counts are kept when the code's thrown away: what was hot is
 * made again at once.
 */
#define HOT	12

/* gbjit_s.S's */
void gb_jit_enter(gb_t *g, void *code);
void gb_jit_dispatch(void), gb_jit_link(void), gb_jit_time(void), gb_jit_interp(void);
void gb_jit_rd(void), gb_jit_wr(void), gb_jit_spin(void), gb_jit_spin_line(void);
void gb_jit_push16(void), gb_jit_pop16(void), gb_jit_nosp(void), gb_jit_rd_ic(void), gb_jit_wr_ic(void),
     gb_jit_rd_p(void), gb_jit_ly(void), gb_jit_stat(void), gb_jit_wr_c(void), gb_jit_wr_mbc(void),
     gb_jit_ret_ic(void);
extern void gb_step(gb_t *g);
extern int gb_irq(gb_t *g);

#define ADDR(f)		((uint32_t)(uintptr_t)(f))


/* ---- the 68000's instructions, as words ---- */

static uint8_t *cp;		/* (where the next goes) */

/* (inline: a call each word -- most instructions two to four -- was most
 * of a block's making) */
static inline __attribute__((always_inline)) void w16(unsigned v)
{
#ifdef __mc68000__			/* (the code's words even: one store) */
	*(uint16_t *)cp = v;
#else
	cp[0] = v >> 8;
	cp[1] = v;
#endif
	cp += 2;
}

static inline __attribute__((always_inline)) void w32(uint32_t v)
{
#ifdef __mc68000__
	*(uint16_t *)cp = v >> 16;
	*(uint16_t *)(cp + 2) = v;
	cp += 4;
#else
	w16(v >> 16);
	w16(v & 0xffff);
#endif
}

/* an operand: its effective address (mode << 3 | register) and extension */
typedef struct { uint16_t ea; uint8_t n; uint32_t x; } op_t;

static op_t DR(int n) { op_t o = { (uint16_t)n, 0, 0 }; return o; }
static op_t GF(int off) { op_t o = { 0x2c, 1, (uint32_t)off }; return o; }	/* d16(a4) */
static op_t ABS(uint32_t a) { op_t o = { 0x39, 2, a }; return o; }
static op_t IMM(uint32_t v, int sz) { op_t o = { 0x3c, (uint8_t)(sz == 2 ? 2 : 1), v }; return o; }

static inline __attribute__((always_inline)) void ext(op_t o)
{
	if (o.n == 1)
		w16(o.x & 0xffff);
	else if (o.n == 2)
		w32(o.x);
}

/* sizes: 0 byte, 1 word, 2 long (MOVE's own: 1, 3, 2) */
static void mov(int sz, op_t s, op_t d)
{
	static const int msz[3] = { 1, 3, 2 };

	w16(msz[sz] << 12 | (d.ea & 7) << 9 | (d.ea >> 3) << 6 | s.ea);
	ext(s);
	ext(d);
}

#define ADD	0xd000
#define SUB	0x9000
#define AND	0xc000
#define OR	0x8000
#define CMP	0xb000

static void alu(int base, int sz, op_t s, int dn)	/* op <ea>,Dn */
{
	w16(base | dn << 9 | sz << 6 | s.ea);
	ext(s);
}

static void eor(int sz, int dn, op_t d)			/* eor Dn,<ea> */
{
	w16(0xb000 | dn << 9 | (4 + sz) << 6 | d.ea);
	ext(d);
}

#define ADDI	0x0600
#define SUBI	0x0400
#define ANDI	0x0200
#define ORI	0x0000
#define EORI	0x0a00

static void imm(int base, int sz, uint32_t v, op_t d)
{
	w16(base | sz << 6 | d.ea);
	if (sz == 2)
		w32(v);
	else
		w16(v & (sz ? 0xffff : 0xff));
	ext(d);
}

static void addq(int sub, int q, int sz, op_t d)
{
	w16(0x5000 | (q & 7) << 9 | (sub ? 0x100 : 0) | sz << 6 | d.ea);
	ext(d);
}

static void moveq(int v, int dn) { w16(0x7000 | dn << 9 | (v & 0xff)); }
static void clr(int sz, op_t d) { w16(0x4200 | sz << 6 | d.ea); ext(d); }
static void not_(int sz, op_t d) { w16(0x4600 | sz << 6 | d.ea); ext(d); }

/* btst 0, bchg 1, bclr 2, bset 3: #bit */
static void bit_(int t, int b, op_t d)
{
	w16(0x0800 | t << 6 | d.ea);
	w16(b);
	ext(d);
}

/* a shift or rotate of Dn: type 0 AS, 1 LS, 2 ROX, 3 RO; left 1 */
static void shf(int type, int left, int cnt, int sz, int dn)
{
	w16(0xe000 | (cnt & 7) << 9 | left << 8 | sz << 6 | type << 3 | dn);
}

static uint8_t *sr_end;		/* (just after the last move.w sr,d6: the CCR there
				 * is d6's -- a branch can test it) */
static void sr_to(int dn) { w16(0x40c0 | dn); if (dn == 6) sr_end = cp; }	/* move.w sr,Dn */
static void to_ccr(int dn) { w16(0x44c0 | dn); }	/* move.w Dn,ccr */
static void jsr_(uint32_t a) { w16(0x4eb9); w32(a); }
static void jmp_(uint32_t a) { w16(0x4ef9); w32(a); }

#define CC_NE	6
#define CC_EQ	7
#define CC_CS	5
#define CC_LT	13

/* bcc.w, its displacement filled in later (fix) */
static uint8_t *bcc_w(int cc)
{
	uint8_t *at = cp;

	w16(0x6000 | cc << 8);
	w16(0);
	return at;
}

static void fix(uint8_t *at)
{
	int d = cp - (at + 2);

	at[2] = d >> 8;
	at[3] = d;
}


/* ---- the hash: code by key (pc, and its bank above) ---- */

static uint32_t key_of(gb_t *g, uint16_t pc)
{
	return pc < 0x4000 ? pc : (uint32_t)g->jbank << 16 | pc;
}

static struct hent *hent_of(struct jit *j, uint32_t key)
{
	return &j->hash[(((key >> 16) << 5) ^ (key & 0xffff)) & (NHASH - 1)];
}

/* (two ways: a key's place, and its pair's other) */
static struct hent *find(struct jit *j, uint32_t key)
{
	struct hent *h = hent_of(j, key);

	if (h->key == key && h->code)
		return h;
	h = &j->hash[(h - j->hash) ^ 1];
	return h->key == key && h->code ? h : NULL;
}

static void *lookup(struct jit *j, uint32_t key)
{
	struct hent *h = find(j, key);

	return h ? h->code : NULL;
}


/* ---- translating ---- */

static gb_t *G;
static struct jit *J;
static int pend;		/* (clocks so far, not yet added to d7) */
static int blk_n;		/* (the block's instructions, as it runs them) */
static int nh_live = 1;		/* (the instruction being translated: its N and H wanted) */
static int zc_live = 3;		/* (and its Z, its C: 1, 2) */
static int src_romx;		/* (the block's in 4000-7FFF: its bank's) */

static void flush(void)
{
	if (!pend)
		return;
	if (pend <= 8)
		addq(0, pend, 2, DR(7));
	else
		imm(ADDI, 2, pend, DR(7));
	pend = 0;
}

/*
 * HL lives in d3 in the translated code (gbjit_s.S's way in loads it, its
 * way out keeps it): L its low byte, H the high -- the most used of the
 * pairs, the pointer of most memory reached.
 */
int gb_jit_bad_r;		/* (a test's: R(4), H, asked for -- never should be) */

/* the GB's register r (B C D E L A; not H, not (HL)) as an operand */
static op_t R(int r)
{
	if (r == 4)
		gb_jit_bad_r++;
	return r == 7 ? DR(4) : r == 5 ? DR(3) : GF(O_B + r);
}

/* a pair (BC DE HL SP) as a word operand */
static op_t RW(int k)
{
	return k == 2 ? DR(3) : GF(O_B + 2 * k);
}

/* the GB's register r's byte into Dn (H: d3's high byte) */
static void rd8(int r, int dn)
{
	if (r == 4) {
		mov(1, DR(3), DR(dn));
		shf(1, 0, 8, 1, dn);		/* lsr.w #8,dn */
	} else
		mov(0, R(r), DR(dn));
}

/* Dn's byte into the GB's register r */
static void wr8(int r, int dn)
{
	if (r == 4) {
		shf(3, 0, 8, 1, 3);		/* ror.w #8,d3 */
		mov(0, DR(dn), DR(3));
		shf(3, 0, 8, 1, 3);
	} else
		mov(0, DR(dn), R(r));
}

/* (HL)'s address into d0 */
static void hl_addr(void)
{
	mov(1, DR(3), DR(0));
}

/*
 * The stack frame's shortcut. C compiled for the Game Boy (SDCC: GBDK's,
 * GB Studio's engine) keeps its variables on the stack and reaches each
 * as LD HL,SP+e then (HL) -- most of such a game's memory accesses, each
 * through the pages (rd_inline's 70-odd cycles). So within a block, HL is
 * followed while it's SP at the block's start plus a known k (LD HL,SP+e;
 * INC HL, DEC HL, (HL+), (HL-); pushes and pops moving SP); the block's
 * start checks that SP plus the least and the most k it uses is in work
 * RAM, and points a1 at SP's byte there: each such (HL) then one
 * instruction, k(a1). The check failing (the stack somewhere else), the
 * block's made again without it (gb_jit_nosp), the old one a jump to that.
 */
static void call_rd(void), call_wr(void);
int gb_jit_opt_nosp;
void *(*gb_jit_more)(void);	/* (the front end's: 16 KB more room for code, or NULL) */		/* (a test's: the shortcut off -- /tmp/gbnosp) */

static int sp_guard;		/* (this block has the check: a1 SP's byte) */
static int sp_ok;		/* (SP followed: its change since the start, spd) */
static int spd;
static int hl_known, hl_k;	/* (HL is SP at the start plus hl_k) */
static int sp_used, sp_min, sp_max;	/* (the k's used) */
static uint8_t *guard_at;

static op_t A1K(int k) { op_t o = { 0x29, 1, (uint32_t)(uint16_t)k }; return o; }	/* d16(a1) */

static void sp_note(int k)
{
	if (!sp_used || k < sp_min)
		sp_min = k;
	if (!sp_used || k > sp_max)
		sp_max = k;
	sp_used = 1;
}

static void hl_note(void)
{
	sp_note(hl_k);
}

/* (HL)'s byte into d5 */
static void rd_hl(void)
{
	if (sp_guard && hl_known) {
		hl_note();
		mov(0, A1K(hl_k), DR(5));
		return;
	}
	hl_addr();
	call_rd();
}

/* d5 into (HL) */
static void wr_hl(void)
{
	if (sp_guard && hl_known) {
		hl_note();
		mov(0, DR(5), A1K(hl_k));
		return;
	}
	hl_addr();
	call_wr();
}

/* (after an instruction: what it did to HL and SP, as followed) */
static void track(uint8_t op, uint8_t b1)
{
	switch (op) {
	case 0xf8:
		hl_known = sp_ok;
		hl_k = spd + (int8_t)b1;
		return;
	case 0x23: case 0x22: case 0x2a:
		hl_k++;
		return;
	case 0x2b: case 0x32: case 0x3a:
		hl_k--;
		return;
	case 0xe8:
		spd += (int8_t)b1;
		return;
	case 0x33:			/* INC SP, DEC SP (SDCC drops a byte so) */
		spd++;
		return;
	case 0x3b:
		spd--;
		return;
	case 0xc5: case 0xd5: case 0xe5: case 0xf5:
		spd -= 2;
		return;
	case 0xc1: case 0xd1: case 0xf1:
		spd += 2;
		return;
	case 0xe1:
		spd += 2;
		hl_known = 0;
		return;
	case 0x31: case 0xf9:
		sp_ok = 0;
		return;
	case 0x21: case 0x09: case 0x19: case 0x29: case 0x39:
	case 0x24: case 0x25: case 0x2c: case 0x2d: case 0x26: case 0x2e:
		hl_known = 0;
		return;
	case 0xcb:			/* (a CB op on H or L, not BIT) */
		if (((b1 & 7) == 4 || (b1 & 7) == 5) && (b1 & 0xc0) != 0x40)
			hl_known = 0;
		return;
	}
	if (op >= 0x60 && op < 0x70)	/* (LD H, r; LD L, r) */
		hl_known = 0;
}

/*
 * Reading d0.w's byte into d5, and writing d5 there: in the code itself,
 * through gb_t's rdb and wrb (a3, a2: each page's pointer less its address)
 * -- a call only for the pages without one (I/O, the cartridge's
 * registers, VRAM and OAM written: gbjit_s.S's rd and wr, then C).
 * Reading uses d5 and a0, writing a0 (d1 kept in a6 meanwhile).
 */
/*
 * (its inline cache: each such access remembers the page it last found,
 * patched into the code -- gbjit_s.S's rd_ic and wr_ic do so the first
 * time, for a page whose memory never moves (bank 0, VRAM to read, work
 * RAM); then a compare and the access itself. A read that finds another
 * page (banked, I/O, or a second one) is rewritten instead: a lookup
 * through rdb, there, a call only for no page. After the call, a word:
 * the block's clocks so far, for C's.)
 */
static void call_rd(void)
{
	w16(0x3a00);				/* move.w d0,d5 */
	w16(0x0245); w16(0xf000);		/* andi.w #f000,d5: the page */
	w16(0x0c45); w16(0x0001);		/* cmpi.w #PAGE,d5 (patched; 1: none yet) */
	w16(0x660c);				/* bne.s: the call */
	w16(0x41f9); w32(0);			/* lea PAGE's less its address,a0 (patched) */
	w16(0x1a30); w16(0x0000);		/* move.b 0(a0,d0.w),d5 */
	w16(0x6008);				/* bra.s past */
	jsr_(ADDR(gb_jit_rd_ic));
	w16(pend);
}

static void call_wr(void)
{
	w16(0x2c41);				/* movea.l d1,a6 */
	w16(0x3200);				/* move.w d0,d1 */
	w16(0x0241); w16(0xf000);		/* andi.w #f000,d1 */
	w16(0x0c41); w16(0x0001);		/* cmpi.w #PAGE,d1 */
	w16(0x660e);				/* bne.s: the call */
	w16(0x220e);				/* move.l a6,d1 */
	w16(0x41f9); w32(0);			/* lea PAGE's,a0 */
	w16(0x1185); w16(0x0000);		/* move.b d5,0(a0,d0.w) */
	w16(0x600a);				/* bra.s past */
	w16(0x220e);				/* move.l a6,d1 */
	jsr_(ADDR(gb_jit_wr_ic));
	w16(pend);
}

/* (the same, through gbjit_s.S's rd and wr: the stack's, and those that
 * are I/O -- smaller code, a call each) */
static void call_rd_s(void) { flush(); jsr_(ADDR(gb_jit_rd)); }
static void call_wr_s(void) { flush(); jsr_(ADDR(gb_jit_wr)); }

/* F's N and H: nh = H's bit (0x10, in d) moved up, and N */
static void nh_from(int dn, int n)
{
	if (!nh_live)
		return;
	imm(ANDI, 0, 0x10, DR(dn));
	alu(ADD, 0, DR(dn), dn);		/* (0x10 to 0x20: H) */
	if (n)
		imm(ORI, 0, 0x40, DR(dn));
	mov(0, DR(dn), GF(O_NH));
}

static void nh_set(int v)
{
	if (!nh_live)
		return;
	if (v)
		mov(0, IMM(v, 0), GF(O_NH));
	else
		clr(0, GF(O_NH));
}

/* d6's X the same as its C (after an op that sets C but not X) */
static void x_from_c(void)
{
	imm(ANDI, 0, 0x05, DR(6));		/* (Z and C) */
	bit_(0, 0, DR(6));
	w16(0x6704);				/* beq.s +4 */
	imm(ORI, 0, 0x10, DR(6));
}

/* load a known address's byte into Dn */
static void rd_const(uint16_t a, int dn)
{
	if (a < 0x4000) {			/* bank 0: the byte itself */
		mov(0, IMM(G->rom0[a], 0), DR(dn));
		return;
	}
	if (a < 0x8000) {			/* the bank's: through its page, if it's in */
		uint8_t *bq, *br;

		w16(0x2a2c); w16(176 + 4 * (a >> 12));	/* move.l rdb(a4),d5 */
		bq = cp;
		w16(0x6700);				/* beq.s: not in yet */
		w16(0x2045);				/* movea.l d5,a0 */
		mov(0, (op_t){ 0x28, 1, a }, DR(dn));	/* move.b d16(a0),dn */
		br = cp;
		w16(0x6000);				/* bra.s past */
		bq[1] = cp - (bq + 2);
		mov(1, IMM(a, 1), DR(0));		/* (rd_p: the page brought in, by C) */
		jsr_(ADDR(gb_jit_rd_p));
		w16(pend);
		if (dn != 5)
			mov(0, DR(5), DR(dn));
		br[1] = cp - (br + 2);
		return;
	}
	if (a < 0xa000) {
		mov(0, ABS(ADDR(G->vram + (a - 0x8000))), DR(dn));
		return;
	}
	if (a >= 0xc000 && a < 0xfe00) {
		mov(0, ABS(ADDR(G->wram + ((a - 0xc000) & 0x1fff))), DR(dn));
		return;
	}
	if (a >= 0xfe00 && a < 0xfea0) {
		mov(0, ABS(ADDR(G->oam + (a - 0xfe00))), DR(dn));
		return;
	}
	if (a >= 0xff80 && a < 0xffff) {
		mov(0, ABS(ADDR(G->hram + (a - 0xff80))), DR(dn));
		return;
	}
	if (a == 0xffff) {
		mov(0, ABS(ADDR(&G->ie)), DR(dn));
		return;
	}
	if (a >= 0xff00 && a < 0xff80) {	/* (I/O: most registers read as written --
					 * there straight; LY and STAT, gbjit_s.S's) */
		if (a == 0xff44 || a == 0xff41) {
			flush();
			jsr_(ADDR(a == 0xff44 ? gb_jit_ly : gb_jit_stat));
			if (dn != 5)
				mov(0, DR(5), DR(dn));
			return;
		}
		if (a == 0xff00) {		/* (P1: as it reads, kept) */
			mov(0, GF(311), DR(dn));
			return;
		}
		if (a != 0xff04 && a != 0xff05 && a != 0xff07 && a != 0xff0f) {
			mov(0, ABS(ADDR(G->io + (a - 0xff00))), DR(dn));
			return;
		}
	}
	mov(1, IMM(a, 1), DR(0));
	if (a >= 0xa000 && a < 0xc000)
		call_rd();
	else
		call_rd_s();
	if (dn != 5)
		mov(0, DR(5), DR(dn));
}

/* store Dn at a known address; 1 if it may have changed a bank (the block
 * ends) */
static int wr_const(uint16_t a, int dn)
{
	if ((a >= 0xc000 && a < 0xfe00)) {
		mov(0, DR(dn), ABS(ADDR(G->wram + ((a - 0xc000) & 0x1fff))));
		return 0;
	}
	if (a >= 0xff80 && a < 0xffff) {
		mov(0, DR(dn), ABS(ADDR(G->hram + (a - 0xff80))));
		return 0;
	}
	if (a >= 0xff10 && a < 0xff40) {	/* (the sound's: kept, nothing else) */
		mov(0, DR(dn), ABS(ADDR(G->io + (a - 0xff00))));
		return 0;
	}
	if (dn != 5)
		mov(0, DR(dn), DR(5));
	mov(1, IMM(a, 1), DR(0));
	if (a >= 0xa000 && a < 0xc000)
		call_wr();
	else {				/* (the rest: C's -- or an MBC5's bank,
					 * gbjit_s.S's) */
		flush();
		jsr_(ADDR(a >= 0x2000 && a < 0x3000 ? gb_jit_wr_mbc : gb_jit_wr_c));
	}
	return a < 0x8000;
}

/* an exit to pc: its clocks added, then on -- to its code straight, if
 * it's there and may be (linkable), else the linker (which patches this
 * exit, then) or the dispatcher. (The time's looked at as a block begins:
 * once a block, not at each of its exits.) */
static void exit_to(uint16_t pc, int linkable)
{
	void *code;

	if (pend > 8 && pend < 128) {	/* (d0's the pc's next, or not wanted: moveq,
					 * add.l -- 4 bytes, not addi.l's 6, and quicker) */
		moveq(pend, 0);
		alu(ADD, 2, DR(0), 7);
		pend = 0;
	}
	flush();
	if (pc >= 0x8000) {
		mov(1, IMM(pc, 1), DR(0));
		jmp_(ADDR(gb_jit_dispatch));
		return;
	}
	if (linkable && (code = lookup(J, key_of(G, pc)))) {
		jmp_(ADDR(code));
		return;
	}
	mov(1, IMM(pc, 1), DR(0));
	if (linkable)
		jsr_(ADDR(gb_jit_link));
	else
		jmp_(ADDR(gb_jit_dispatch));
}

/* (a jump's target: linkable if it's in bank 0, or in the bank this block's in) */
static int linkable(uint16_t to)
{
	return to < 0x4000 || (to < 0x8000 && src_romx);
}

/* an exit through the dispatcher: d0 the pc (already there) */
static void exit_dyn(void)
{
	flush();
	jmp_(ADDR(gb_jit_dispatch));
}

/*
 * (a return's exit: where this one went last time remembered in the code
 * -- its pc, its bank (if 4000-7FFF), its code: straight there if the same
 * again, the time looked at as that code begins; else gbjit_s.S's ret_ic
 * finds it, through the hash, and remembers it)
 */
static void exit_ret(void)
{
	flush();
	w16(0x0c40); w16(0xffff);		/* cmpi.w #PC,d0 (patched) */
	w16(0x660e);				/* bne.s: the call */
	w16(0x0c6c); w16(0); w16(156);		/* cmpi.w #BANK,jbank(a4) (or bra.s past) */
	w16(0x6606);				/* bne.s: the call */
	jmp_(ADDR(gb_jit_dispatch));		/* jmp CODE (patched) */
	jsr_(ADDR(gb_jit_ret_ic));
}

/* (a loop that only waits, going round again: its turns skipped -- k
 * clocks each -- up to when what it reads may change) */
static void spin(int k, int line)
{
	flush();
	mov(1, IMM(k, 1), DR(1));
	jsr_(ADDR(line ? gb_jit_spin_line : gb_jit_spin));
}

/* (an interrupt waiting -- IF and IE, both -- d1 nonzero, Z clear) */
static void irq_waiting(void)
{
	w16(0x206c); w16(316);			/* movea.l jif(a4),a0 */
	w16(0x1210);				/* move.b (a0),d1 */
	w16(0x206c); w16(320);			/* movea.l jie(a4),a0 */
	w16(0xc210);				/* and.b (a0),d1 */
	w16(0x0201); w16(0x001f);		/* andi.b #0x1f,d1 */
}

/* back to C to interpret the one at pc */
static void exit_interp(uint16_t pc)
{
	flush();
	mov(1, IMM(pc, 1), DR(0));
	jmp_(ADDR(gb_jit_interp));
}

/* push: d5 for each byte, given by put(hi) */
/* (the stack's: no clocks added first -- it's memory, its time doesn't
 * matter to it) */
static void push_begin(void)
{
	mov(1, GF(O_SP), DR(0));
}

static void push_byte(op_t v)
{
	addq(1, 1, 1, DR(0));			/* subq.w #1,d0 */
	mov(0, v, DR(5));
	call_wr_s();
}

static void push_end(void)
{
	mov(1, DR(0), GF(O_SP));
}

/* a word pushed: d5.w (gbjit_s.S's push16: both bytes at once) */
static void push_word(op_t v)
{
	if (sp_guard && sp_ok) {		/* (the frame's shortcut: SP's bytes off a1) */
		int k = spd - 2;

		sp_note(k);
		sp_note(k + 1);
		mov(1, v, DR(5));
		mov(0, DR(5), A1K(k));		/* (low, at SP - 2) */
		shf(1, 0, 8, 1, 5);		/* lsr.w #8,d5 */
		mov(0, DR(5), A1K(k + 1));	/* (high) */
		addq(1, 2, 1, GF(O_SP));	/* subq.w #2,SP */
		return;
	}
	push_begin();
	mov(1, v, DR(5));
	jsr_(ADDR(gb_jit_push16));
	push_end();
}

static void push_const(uint16_t v)
{
	push_word(IMM(v, 1));
}

/* a word popped into d5.w, SP moved on (pop16) */
static void pop_word(void)
{
	if (sp_guard && sp_ok) {		/* (the frame's shortcut) */
		sp_note(spd);
		sp_note(spd + 1);
		mov(0, A1K(spd + 1), DR(5));	/* (high) */
		shf(1, 1, 8, 1, 5);		/* lsl.w #8,d5 */
		mov(0, A1K(spd), DR(5));	/* (low) */
		addq(0, 2, 1, GF(O_SP));	/* addq.w #2,SP */
		return;
	}
	mov(1, GF(O_SP), DR(0));
	jsr_(ADDR(gb_jit_pop16));
	mov(1, DR(0), GF(O_SP));
}

/* F into d5 (from d6 and nh) */
static void f_to_d5(void)
{
	moveq(0, 5);
	bit_(0, 2, DR(6));
	w16(0x6704);
	imm(ORI, 0, 0x80, DR(5));
	bit_(0, 0, DR(6));
	w16(0x6704);
	imm(ORI, 0, 0x10, DR(5));
	alu(OR, 0, GF(O_NH), 5);
}

/* the 8-bit ALU on A: src (not (HL): that's loaded into d1 first) */
static void alu8(int k, op_t s)
{
	if (k == 7 && !zc_live && !nh_live)	/* (CP, its flags all unread: nothing) */
		return;
	if (k == 4 || k == 6) {			/* AND, OR */
		alu(k == 4 ? AND : OR, 0, s, 4);
		if (zc_live) {
			sr_to(6);
			imm(ANDI, 0, 0x04, DR(6));
		}
		nh_set(k == 4 ? 0x20 : 0);
		return;
	}
	if (!nh_live && (k == 0 || k == 2)) {	/* ADD, SUB: from where it is */
		alu(k ? SUB : ADD, 0, s, 4);
		if (zc_live)
			sr_to(6);
		return;
	}
	if (!nh_live && k == 7) {		/* CP: A, less it, into d2 */
		mov(0, DR(4), DR(2));
		alu(SUB, 0, s, 2);
		sr_to(6);
		return;
	}
	if (s.ea != 1)
		mov(0, s, DR(1));
	if (k == 5) {				/* XOR */
		eor(0, 1, DR(4));
		if (zc_live) {
			sr_to(6);
			imm(ANDI, 0, 0x04, DR(6));
		}
		nh_set(0);
		return;
	}
	if (nh_live)
		mov(0, DR(4), DR(0));		/* (A before) */
	switch (k) {
	case 0:
		alu(ADD, 0, DR(1), 4);
		break;
	case 1:
		to_ccr(6);
		w16(0x003c); w16(0x0004);	/* ori #4,ccr: Z, as ADDX wants it */
		w16(0xd901);			/* addx.b d1,d4 */
		break;
	case 2:
		alu(SUB, 0, DR(1), 4);
		break;
	case 3:
		to_ccr(6);
		w16(0x003c); w16(0x0004);
		w16(0x9901);			/* subx.b d1,d4 */
		break;
	default:				/* CP: into d2, A as it was */
		mov(0, DR(4), DR(2));
		alu(SUB, 0, DR(1), 2);
		sr_to(6);
		if (nh_live) {
			eor(0, 1, DR(0));
			eor(0, 2, DR(0));
			nh_from(0, 1);
		}
		return;
	}
	if (zc_live)
		sr_to(6);
	if (nh_live) {
		eor(0, 1, DR(0));
		eor(0, 4, DR(0));
		nh_from(0, k >= 2);
	}
}

/* INC r, DEC r */
static void incdec8(int r, int dec)
{
	if (!(zc_live & 1) && !nh_live) {	/* (its flags unread: the byte alone) */
		if (r == 6) {
			rd_hl();
			addq(dec, 1, 0, DR(5));
			wr_hl();
		} else if (r == 4)		/* (H: d3's high byte) */
			imm(dec ? SUBI : ADDI, 1, 0x100, DR(3));
		else
			addq(dec, 1, 0, R(r));
		return;
	}
	if (!nh_live) {			/* (Z wanted, N and H not: Z as it comes, C kept) */
		if (r == 6) {
			rd_hl();
			addq(dec, 1, 0, DR(5));
			w16(0x57c2);			/* seq d2 */
			wr_hl();
		} else if (r == 4) {
			shf(3, 0, 8, 1, 3);		/* ror.w #8,d3 */
			addq(dec, 1, 0, DR(3));
			w16(0x57c2);			/* seq d2 */
			shf(3, 0, 8, 1, 3);
		} else {
			addq(dec, 1, 0, R(r));
			w16(0x57c2);			/* seq d2 */
		}
		imm(ANDI, 0, 0x11, DR(6));
		imm(ANDI, 0, 0x04, DR(2));
		alu(OR, 0, DR(2), 6);
		return;
	}
	if (r == 6) {
		rd_hl();
		mov(0, DR(5), DR(1));
	} else
		rd8(r, 1);
	mov(0, DR(1), DR(2));
	addq(dec, 1, 0, DR(1));
	sr_to(0);
	imm(ANDI, 0, 0x11, DR(6));		/* (C kept) */
	imm(ANDI, 0, 0x04, DR(0));
	alu(OR, 0, DR(0), 6);
	if (r == 6) {
		mov(0, DR(1), DR(5));
		wr_hl();
	} else
		wr8(r, 1);
	if (nh_live) {
		eor(0, 1, DR(2));
		nh_from(2, dec);
	}
}

/* CB: the op on d1 (the byte), its flags */
static void cb_op(int op)
{
	int b = (op >> 3) & 7;

	if (!zc_live && (op >> 6) == 0) {	/* (its flags unread: the byte alone) */
		switch (b) {
		case 0: shf(3, 1, 1, 0, 1); break;
		case 1: shf(3, 0, 1, 0, 1); break;
		case 2: to_ccr(6); shf(2, 1, 1, 0, 1); break;
		case 3: to_ccr(6); shf(2, 0, 1, 0, 1); break;
		case 4: shf(0, 1, 1, 0, 1); break;
		case 5: shf(0, 0, 1, 0, 1); break;
		case 6: shf(3, 1, 4, 0, 1); break;
		default: shf(1, 0, 1, 0, 1); break;
		}
		nh_set(0);
		return;
	}
	if (!(zc_live & 1) && !nh_live && (op >> 6) == 1)
		return;				/* (BIT, unread) */
	switch (op >> 6) {
	case 0:
		switch (b) {
		case 0: shf(3, 1, 1, 0, 1); sr_to(6); x_from_c(); break;	/* RLC */
		case 1: shf(3, 0, 1, 0, 1); sr_to(6); x_from_c(); break;	/* RRC */
		case 2: to_ccr(6); shf(2, 1, 1, 0, 1); sr_to(6); break;		/* RL */
		case 3: to_ccr(6); shf(2, 0, 1, 0, 1); sr_to(6); break;		/* RR */
		case 4: shf(0, 1, 1, 0, 1); sr_to(6); break;			/* SLA */
		case 5: shf(0, 0, 1, 0, 1); sr_to(6); break;			/* SRA */
		case 6: shf(3, 1, 4, 0, 1); sr_to(6);				/* SWAP */
			imm(ANDI, 0, 0x04, DR(6)); break;
		default: shf(1, 0, 1, 0, 1); sr_to(6); break;			/* SRL */
		}
		/* (ROXL/ROXR set Z by the result -- all of these do) */
		imm(ANDI, 0, 0x15, DR(6));
		nh_set(0);
		break;
	case 1:					/* BIT */
		bit_(0, b, DR(1));
		sr_to(2);
		imm(ANDI, 0, 0x04, DR(2));
		imm(ANDI, 0, 0x11, DR(6));
		alu(OR, 0, DR(2), 6);
		nh_set(0x20);
		break;
	case 2:
		bit_(2, b, DR(1));
		break;
	default:
		bit_(3, b, DR(1));
		break;
	}
}

static uint8_t lens[256];

static int len_of(uint8_t op)
{
	return lens[op];
}

static void lens_make(void)
{
	static const uint8_t l2[] = { 0x06, 0x0e, 0x16, 0x1e, 0x26, 0x2e, 0x36, 0x3e, 0x18, 0x20, 0x28,
				      0x30, 0x38, 0xc6, 0xce, 0xd6, 0xde, 0xe6, 0xee, 0xf6, 0xfe, 0xcb,
				      0xe0, 0xf0, 0xe8, 0xf8, 0x10 };
	static const uint8_t l3[] = { 0x01, 0x11, 0x21, 0x31, 0x08, 0xc2, 0xc3, 0xca, 0xd2, 0xda, 0xc4,
				      0xcc, 0xd4, 0xdc, 0xcd, 0xea, 0xfa };
	unsigned i;

	memset(lens, 1, sizeof(lens));
	for (i = 0; i < sizeof(l2); i++)
		lens[l2[i]] = 2;
	for (i = 0; i < sizeof(l3); i++)
		lens[l3[i]] = 3;
}

extern const uint8_t gb_cyc_op[256];

/* a conditional's test: branch (to the not-taken code) if cc fails */
static uint8_t *cc_skip(int cc)
{
	if (sr_end == cp)	/* (the flags just set: the CCR itself -- NZ skips
				 * if Z, Z if NZ, NC if C, C if NC) */
		return bcc_w(cc == 0 ? CC_EQ : cc == 1 ? CC_NE : cc == 2 ? 5 : 4);
	bit_(0, cc < 2 ? 2 : 0, DR(6));
	/* NZ, NC: skip if the bit's set; Z, C: if it's clear */
	return bcc_w(cc & 1 ? CC_EQ : CC_NE);
}

/*
 * One block, from pc: its code (in the cache), or NULL (no room: all
 * thrown away -- try again).
 */
/*
 * F's N and H, as the instruction before pc set them: needed? Only DAA
 * (here, C's: the block ends at it) and PUSH AF read them; nearly every
 * arithmetic instruction sets both, before. So: the instructions from pc
 * on, in the block -- one that reads them, yes; one that sets both first,
 * no; the block's end (a jump, a call, a return), no (as good as never:
 * DAA follows its ADD or SUB, there and then).
 */
/* (one instruction, as nh_needed has it: 1 it reads N and H -- wanted;
 * 0 it sets both first, or ends the block -- not; -1 neither: on) */
static int nh_step(uint8_t op, uint8_t b1)
{
	if (op == 0x27 || op == 0xf5)			/* DAA, PUSH AF */
		return 1;
	if ((op >= 0x80 && op < 0xc0) || (op >= 0xc6 && (op & 7) == 6) ||
	    (op < 0x40 && ((op & 7) == 4 || (op & 7) == 5)) ||	/* INC r, DEC r */
	    (op < 0x40 && (op & 0x0f) == 0x09) ||		/* ADD HL, rr */
	    op == 0x07 || op == 0x0f || op == 0x17 || op == 0x1f ||
	    op == 0x2f || op == 0x37 || op == 0x3f || op == 0xf1 || op == 0xe8 || op == 0xf8)
		return 0;
	if (op == 0xcb)
		return (b1 & 0xc0) >= 0x80;	/* (RES, SET: not theirs) */
	switch (op) {				/* (the block's end) */
	case 0x18: case 0x20: case 0x28: case 0x30: case 0x38: case 0xc0: case 0xc2: case 0xc3:
	case 0xc4: case 0xc7: case 0xc8: case 0xc9: case 0xca: case 0xcc: case 0xcd: case 0xcf:
	case 0xd0: case 0xd2: case 0xd4: case 0xd7: case 0xd8: case 0xd9: case 0xda: case 0xdc:
	case 0xdf: case 0xe7: case 0xe9: case 0xef: case 0xf7: case 0xff: case 0x76: case 0xfb:
	case 0x10:
		return 0;
	}
	return -1;
}

static int nh_needed(gb_t *g, uint16_t pc)
{
	int n;

	for (n = 0; n < MAXBLOCK; n++) {
		uint8_t op = gb_rd(g, pc);
		int r = nh_step(op, op == 0xcb ? gb_rd(g, pc + 1) : 0);

		if (r >= 0)
			return r;
		pc += len_of(op);
	}
	return 1;
}

/*
 * A loop that only waits -- reads something, looks at it, back to its
 * start (a line's number, STAT, a flag an interrupt sets): each time round
 * the same, nothing changed, until what it reads does. Then the time it'd
 * spend can be skipped: its turns, whole, up to the next event (the time's
 * target -- an interrupt's, the next frame's), or for LY and STAT the next
 * change of line or mode -- the same as running it, turn for turn, just
 * not each one. So: from pc, instructions that read a known address (not
 * DIV, TIMA: they count by themselves), move registers, compare and test,
 * then a conditional jump back to pc; each register (and flag) they read
 * either never written in the loop, or written in it first. 0, not one;
 * else its turn's clocks, and *line: it reads LY or STAT.
 */
static int poll_loop(gb_t *g, uint16_t pc0, int *line)
{
	uint16_t pc;
	int n, k, pass;
	unsigned w = 0, def;		/* (registers B C D E H L - A, then Z 8, C 9) */

	*line = 0;
	for (pass = 0; pass < 2; pass++) {	/* (the first: what's written; the second:
						 * read before it's written, that's not) */
		pc = pc0, k = 0, def = 0;
		for (n = 0; ; n++) {
			uint8_t op = gb_rd(g, pc), b1 = gb_rd(g, pc + 1);
			unsigned rd = 0, wr = 0;

			if (n == 8)
				return 0;
			if (op == 0xf0 || op == 0xfa) {			/* LDH A, (n); LD A, (nn) */
				uint16_t a = op == 0xf0 ? 0xff00 | b1 : (uint16_t)(b1 | gb_rd(g, pc + 2) << 8);

				if (a == 0xff04 || a == 0xff05 || (a >= 0xa000 && a < 0xc000 && g->mbc == 3))
					return 0;
				if (a == 0xff41 || a == 0xff44)
					*line = 1;
				wr = 1 << 7;
			} else if (op >= 0x40 && op < 0x80 && (op & 7) != 6 && ((op >> 3) & 7) != 6)
				rd = 1 << (op & 7), wr = 1 << ((op >> 3) & 7);	/* LD r, r' */
			else if (op >= 0xa0 && op < 0xc0 && (op & 7) != 6)	/* AND XOR OR CP r */
				rd = 1 << 7 | 1 << (op & 7), wr = (op < 0xb8 ? 1 << 7 : 0) | 3 << 8;
			else if (op == 0xe6 || op == 0xee || op == 0xf6 || op == 0xfe)	/* ... n */
				rd = 1 << 7, wr = (op != 0xfe ? 1 << 7 : 0) | 3 << 8;
			else if (op == 0xcb && (b1 & 0xc0) == 0x40 && (b1 & 7) != 6)	/* BIT b, r */
				rd = 1 << (b1 & 7), wr = 1 << 8;
			else if ((op == 0x20 || op == 0x28 || op == 0x30 || op == 0x38 ||
				  op == 0xc2 || op == 0xca || op == 0xd2 || op == 0xda) &&
				 (op < 0x40 ? (uint16_t)(pc + 2 + (int8_t)b1) :
					      (uint16_t)(b1 | gb_rd(g, pc + 2) << 8)) == pc0) {
				rd = (op & 0x10) ? 1 << 9 : 1 << 8;		/* the jump back */
				if (pass && (rd & ~def & w))
					return 0;
				k += gb_cyc_op[op] + 4;
				break;
			} else
				return 0;
			if (pass && (rd & ~def & w))
				return 0;
			def |= wr;
			w |= wr;
			k += gb_cyc_op[op] + (op == 0xcb ? 8 : 0);
			pc += len_of(op);
		}
	}
	return k;
}

/*
 * F's Z and C, as the instruction before pc set them: wanted (1 Z, 2 C)?
 * Like nh_needed: the instructions from pc on, in the block -- one that
 * reads a flag, it's wanted; one that sets it first, not. The block's end
 * (a jump, a call, a return, C's): whatever's not been set, wanted (the
 * next block may read it).
 */
/* (one instruction, as zc_needed has it: the flags it reads, *rd, and
 * sets, *wr -- 1 Z, 2 C; 1 back if it ends the block, or reads them all) */
static int zc_step(uint8_t op, uint8_t b, unsigned *rdp, unsigned *wrp)
{
	unsigned rd = 0, wr = 0;

	if (op == 0xcb) {
		if (b < 0x40)		/* rotates, shifts: RL, RR read C */
			rd = (b & 0xf0) == 0x10 ? 2 : 0, wr = 3;
		else if (b < 0x80)	/* BIT: Z */
			wr = 1;
	} else if ((op >= 0x80 && op < 0xc0) || (op >= 0xc6 && (op & 7) == 6)) {
		int k = (op >> 3) & 7;	/* ALU: ADC, SBC read C */

		rd = k == 1 || k == 3 ? 2 : 0, wr = 3;
	} else if (op < 0x40 && ((op & 7) == 4 || (op & 7) == 5) && op != 0x34 && op != 0x35)
		wr = 1;			/* INC r, DEC r: Z (C kept) */
	else if (op == 0x34 || op == 0x35)
		wr = 1;
	else if (op == 0x07 || op == 0x0f)
		wr = 3;
	else if (op == 0x17 || op == 0x1f)
		rd = 2, wr = 3;
	else if (op < 0x40 && (op & 0x0f) == 0x09)	/* ADD HL, rr: C */
		wr = 2;
	else if (op == 0x37)
		wr = 2;
	else if (op == 0x3f)
		rd = 2, wr = 2;
	else if (op == 0xe8 || op == 0xf8)
		wr = 3;
	else if (op == 0xf1)
		wr = 3;
	else if (op == 0x2f || (op >= 0x40 && op < 0x80 && op != 0x76) || op == 0x00 ||
		 (op < 0x40 && ((op & 7) == 1 || (op & 7) == 2 || (op & 7) == 3 || (op & 7) == 6)) ||
		 op == 0xe0 || op == 0xf0 || op == 0xe2 || op == 0xf2 || op == 0xea || op == 0xfa ||
		 op == 0xf9 || op == 0xf3 || ((op & 0xcf) == 0xc1 && op != 0xf1) || ((op & 0xcf) == 0xc5 && op != 0xf5) ||
		 op == 0x08)
		;			/* (neither: loads, stores, INC rr...) */
	else
		return 1;	/* (the block's end, or one that reads all) */
	*rdp = rd, *wrp = wr;
	return 0;
}

static int zc_needed(gb_t *g, uint16_t pc)
{
	int n;
	unsigned want = 0, set = 0;

	for (n = 0; n < MAXBLOCK && set != 3; n++) {
		uint8_t op = gb_rd(g, pc);
		unsigned rd, wr;

		if (zc_step(op, op == 0xcb ? gb_rd(g, pc + 1) : 0, &rd, &wr))
			return want | (3 & ~set);
		want |= rd & ~set;
		set |= wr;
		pc += len_of(op);
	}
	return want | (3 & ~set);
}

static int sp_off;		/* (fallen back too often -- a game whose stack isn't
				 * in work RAM: the shortcut off, for all) */

static int nosp_has(struct jit *j, uint32_t key)
{
	int i;

	for (i = 0; i < 64 && i < j->nnosp; i++)
		if (j->nosp[i] == key)
			return 1;
	return 0;
}

#define DONE(k)	do { blk_n = (k); return start; } while (0)

static void *translate_body(gb_t *g, uint16_t pc0)
{
	struct jit *j = g->jit;
	uint8_t *start;
	uint16_t pc = pc0;
	int n, poll, poll_line, nd;
	uint8_t nhL[MAXBLOCK], zcL[MAXBLOCK], dop[MAXBLOCK], db1[MAXBLOCK], db2[MAXBLOCK];
	uint8_t drd[MAXBLOCK], dwr[MAXBLOCK], dend[MAXBLOCK];
	uint16_t dpc[MAXBLOCK];

	if (cp + ROOM > j->end) {
		void *p;

		if (j->cur + 1 < j->npiece) {
			j->cur++;
			cp = j->piece[j->cur];
			j->end = cp + j->psize[j->cur];
		} else if (j->npiece < NPIECE && gb_jit_more && (p = gb_jit_more())) {
			/* (all full: more room, if the front end can spare it,
			 * before all of it's thrown away -- made again, it's
			 * seconds of a scene's start) */
			j->piece[j->npiece] = p;
			j->psize[j->npiece] = 16384;
			j->cur = j->npiece++;
			cp = p;
			j->end = cp + 16384;
		} else
			return NULL;
	}
	G = g;
	J = j;
	pend = 0;
	src_romx = pc0 >= 0x4000;
	start = cp;
	poll = poll_loop(g, pc0, &poll_line);
	/* (the time: up, back to C with this block's pc) */
	alu(CMP, 2, GF(O_TARGET), 7);		/* cmp.l target(a4),d7 */
	w16(0x6d0a);				/* blt.s +10 */
	mov(1, IMM(pc0, 1), DR(0));
	jmp_(ADDR(gb_jit_time));
	/* (each instruction's N, H and Z, C wanted after it: the block's
	 * instructions decoded first, then looked at backward -- a scan forward
	 * from each was the block's length squared in reads) */
	{
		uint16_t q = pc0;
		int i, nhn, zcn;

		for (nd = 0; nd < MAXBLOCK; nd++) {
			uint8_t o = gb_rd(g, q);
			int l = len_of(o);
			unsigned rd, wr;

			if ((pc0 < 0x4000 && q + l > 0x4000) || q + l > 0x8000)
				break;
			dop[nd] = o, dpc[nd] = q;
			db1[nd] = l > 1 ? gb_rd(g, q + 1) : 0;
			db2[nd] = l > 2 ? gb_rd(g, q + 2) : 0;
			q += l;
			dend[nd] = zc_step(o, db1[nd], &rd, &wr);
			drd[nd] = rd, dwr[nd] = wr;
			if (dend[nd]) {				/* (the block's end) */
				nd++;
				break;
			}
		}
		/* (after the last: as the scan has it -- if the block goes on there;
		 * ended by a jump, those after don't matter) */
		{
			unsigned rd, wr;

			(void)rd, (void)wr;
			if (nd && dend[nd - 1] && nh_step(dop[nd - 1], db1[nd - 1]) == 0)	/* (a jump...) */
				nhn = 0, zcn = 3;
			else
				nhn = nh_needed(g, q), zcn = zc_needed(g, q);
		}
		for (i = nd - 1; i >= 0; i--) {
			int r = nh_step(dop[i], db1[i]);

			nhL[i] = nhn, zcL[i] = zcn;
			if (r >= 0)
				nhn = r;
			if (dend[i])
				zcn = 3;
			else
				zcn = drd[i] | (zcn & ~dwr[i]);
		}
	}
	/* (the stack frame's shortcut: its check, the k's filled in at the end) */
	sp_ok = 1, spd = 0, hl_known = 0, sp_used = 0;
	guard_at = NULL;
	sp_guard = 0;
	if (!gb_jit_opt_nosp && !sp_off && !nosp_has(j, key_of(g, pc0))) {
		int i, st = 0;			/* (an LD HL,SP+e, or two or more stack ops) */

		for (i = 0; i < nd && !sp_guard; i++) {
			uint8_t op = dop[i];

			if (op == 0xf8)
				sp_guard = 1;
			else if (op == 0xc5 || op == 0xd5 || op == 0xe5 || (op & 0xcf) == 0xc1 || op == 0xcd ||
				 (op & 0xe7) == 0xc4 || op == 0xc9 || op == 0xd9 || (op & 0xe7) == 0xc0 ||
				 (op & 0xc7) == 0xc7)
				sp_guard = ++st >= 2;
		}
	}
	if (sp_guard) {
		guard_at = cp;
		w16(0x302c); w16(O_SP);			/* move.w 8(a4),d0 */
		w16(0x0440); w16(0);			/* subi.w #lo,d0 */
		w16(0x0c40); w16(0);			/* cmpi.w #hi-lo,d0 (unsigned: in range?) */
		w16(0x6400); w16(0);			/* bcc.w fail (at the block's end) */
		w16(0x43f9); w32(0);			/* lea work RAM's byte lo,a1 */
		w16(0xd2c0);				/* adda.w d0,a1 */
	}
	for (n = 0; ; n++) {
		uint8_t op = n < nd ? dop[n] : gb_rd(g, pc), op0 = op, b1, b2;
		uint16_t nn, next;
		int len = len_of(op), r, d;

		if (n >= MAXBLOCK || (pc0 < 0x4000 && pc + len > 0x4000) || pc + len > 0x8000) {
			exit_to(pc, linkable(pc));
			blk_n = n;
			break;
		}
		if (n < nd)		/* (decoded already) */
			b1 = db1[n], b2 = db2[n];
		else
			b1 = gb_rd(g, pc + 1), b2 = gb_rd(g, pc + 2);
		nn = b1 | b2 << 8;
		next = pc + len;
		pend += gb_cyc_op[op];
		nh_live = n < nd ? nhL[n] : nh_needed(g, next);
		zc_live = n < nd ? zcL[n] : zc_needed(g, next);

		if (op >= 0x40 && op < 0x80 && op != 0x76) {	/* LD r, r' */
			r = (op >> 3) & 7, d = op & 7;
			if (d == 6) {
				rd_hl();
				wr8(r, 5);
			} else if (r == 6) {
				rd8(d, 5);
				wr_hl();
			} else if (r != d) {
				if (r == 4 || d == 4) {		/* (H: through d1) */
					rd8(d, 1);
					wr8(r, 1);
				} else
					mov(0, R(d), R(r));
			}
			track(op, b1);
			pc = next;
			continue;
		}
		if (op >= 0x80 && op < 0xc0) {			/* ALU A, r */
			d = op & 7;
			if (d == 6) {
				rd_hl();
				mov(0, DR(5), DR(1));
				alu8((op >> 3) & 7, DR(1));
			} else if (d == 4) {
				rd8(4, 1);
				alu8((op >> 3) & 7, DR(1));
			} else
				alu8((op >> 3) & 7, R(d));
			pc = next;
			continue;
		}
		switch (op) {
		case 0x00:
			break;
		case 0x01: case 0x11: case 0x21:
			mov(1, IMM(nn, 1), RW(op >> 4));
			break;
		case 0x31:
			mov(1, IMM(nn, 1), GF(O_SP));
			break;
		case 0x02: case 0x12:				/* LD (BC/DE), A */
			mov(1, GF(O_B + 2 * (op >> 4)), DR(0));
			mov(0, DR(4), DR(5));
			call_wr();
			break;
		case 0x22: case 0x32:				/* LD (HL+/-), A */
			mov(0, DR(4), DR(5));
			wr_hl();
			addq(op == 0x32, 1, 1, DR(3));
			break;
		case 0x0a: case 0x1a:
			mov(1, GF(O_B + 2 * (op >> 4)), DR(0));
			call_rd();
			mov(0, DR(5), DR(4));
			break;
		case 0x2a: case 0x3a:
			rd_hl();
			mov(0, DR(5), DR(4));
			addq(op == 0x3a, 1, 1, DR(3));
			break;
		case 0x03: case 0x13: case 0x23: case 0x33:	/* INC rr */
		case 0x0b: case 0x1b: case 0x2b: case 0x3b:	/* DEC rr */
			addq(op & 8, 1, 1, RW(op >> 4));
			break;
		case 0x09: case 0x19: case 0x29: case 0x39:	/* ADD HL, rr */
			mov(1, RW(op >> 4), DR(1));
			if (nh_live)
				mov(1, DR(3), DR(2));
			alu(ADD, 1, DR(1), 3);		/* add.w d1,d3 */
			if (zc_live & 2) {		/* (its C: only if it's read) */
				sr_to(0);
				imm(ANDI, 0, 0x04, DR(6));
				imm(ANDI, 1, 0x0001, DR(0));
				w16(0x6704);
				imm(ORI, 0, 0x11, DR(6));
			}
			if (nh_live) {
				eor(1, 1, DR(2));
				eor(1, 3, DR(2));
				imm(ANDI, 1, 0x1000, DR(2));
				shf(1, 0, 7, 1, 2);		/* lsr.w #7,d2: to 0x20 */
				mov(0, DR(2), GF(O_NH));
			}
			break;
		case 0x04: case 0x0c: case 0x14: case 0x1c: case 0x24: case 0x2c: case 0x34: case 0x3c:
			incdec8((op >> 3) & 7, 0);
			break;
		case 0x05: case 0x0d: case 0x15: case 0x1d: case 0x25: case 0x2d: case 0x35: case 0x3d:
			incdec8((op >> 3) & 7, 1);
			break;
		case 0x06: case 0x0e: case 0x16: case 0x1e: case 0x26: case 0x2e: case 0x3e:
			if (op == 0x26) {			/* (H: d3's high byte) */
				imm(ANDI, 1, 0x00ff, DR(3));
				if (b1)
					imm(ORI, 1, b1 << 8, DR(3));
			} else
				mov(0, IMM(b1, 0), R((op >> 3) & 7));
			break;
		case 0x36:
			mov(0, IMM(b1, 0), DR(5));
			wr_hl();
			break;
		case 0x07: case 0x0f: case 0x17: case 0x1f:	/* RLCA RRCA RLA RRA */
			if (op & 0x10)
				to_ccr(6);
			shf(op & 0x10 ? 2 : 3, !(op & 8), 1, 0, 4);
			if (zc_live) {
				w16(0x55c6);			/* scs d6 */
				imm(ANDI, 0, 0x11, DR(6));	/* (Z clear) */
			}
			nh_set(0);
			break;
		case 0x2f:					/* CPL */
			not_(0, DR(4));
			if (nh_live)
				imm(ORI, 0, 0x60, GF(O_NH));
			break;
		case 0x37:					/* SCF */
			imm(ANDI, 0, 0x04, DR(6));
			imm(ORI, 0, 0x11, DR(6));
			nh_set(0);
			break;
		case 0x3f:					/* CCF */
			imm(EORI, 0, 0x11, DR(6));
			nh_set(0);
			break;
		case 0x08:					/* LD (nn), SP */
			mov(1, IMM(nn, 1), DR(0));
			mov(0, GF(O_SP + 1), DR(5));
			call_wr_s();
			addq(0, 1, 1, DR(0));
			mov(0, GF(O_SP), DR(5));
			call_wr_s();
			break;
		case 0x18:					/* JR */
			pc = next + (int8_t)b1;
			exit_to(pc, linkable(pc));
			DONE(n + 1);
		case 0x20: case 0x28: case 0x30: case 0x38: {	/* JR cc */
			uint16_t to = next + (int8_t)b1;
			int p = pend;
			uint8_t *sk = cc_skip((op >> 3) & 3);

			pend += 4;
			if (to == pc0 && poll)
				spin(poll, poll_line);
			exit_to(to, linkable(to));
			fix(sk);
			pend = p;
			exit_to(next, linkable(next));
			DONE(n + 1);
		}
		case 0xc3:					/* JP nn */
			exit_to(nn, linkable(nn));
			DONE(n + 1);
		case 0xc2: case 0xca: case 0xd2: case 0xda: {	/* JP cc, nn */
			int p = pend;
			uint8_t *sk = cc_skip((op >> 3) & 3);

			pend += 4;
			if (nn == pc0 && poll)
				spin(poll, poll_line);
			exit_to(nn, linkable(nn));
			fix(sk);
			pend = p;
			exit_to(next, linkable(next));
			DONE(n + 1);
		}
		case 0xe9:					/* JP HL */
			mov(1, DR(3), DR(0));
			exit_dyn();
			DONE(n + 1);
		case 0xcd:					/* CALL nn */
			push_const(next);
			exit_to(nn, linkable(nn));
			DONE(n + 1);
		case 0xc4: case 0xcc: case 0xd4: case 0xdc: {	/* CALL cc, nn */
			int p = pend;
			uint8_t *sk = cc_skip((op >> 3) & 3);

			pend += 12;
			push_const(next);
			exit_to(nn, linkable(nn));
			fix(sk);
			pend = p;
			exit_to(next, linkable(next));
			DONE(n + 1);
		}
		case 0xc7: case 0xcf: case 0xd7: case 0xdf: case 0xe7: case 0xef: case 0xf7: case 0xff:
			push_const(next);			/* RST */
			exit_to(op & 0x38, 1);
			DONE(n + 1);
		case 0xc9: case 0xd9:				/* RET, RETI */
			pop_word();
			mov(1, DR(5), DR(0));
			if (op == 0xd9) {			/* (IME on: and C looks, now) */
				/* (IME on: and C looks -- only if an interrupt's
				 * waiting; else on, through the dispatcher) */
				mov(0, IMM(1, 0), GF(O_IME));
				flush();
				irq_waiting();
					{
					uint8_t *sk = bcc_w(CC_EQ);	/* (none) */

					mov(2, DR(7), GF(O_TARGET));
					fix(sk);
				}
			}
			exit_ret();
			DONE(n + 1);
		case 0xc0: case 0xc8: case 0xd0: case 0xd8: {	/* RET cc */
			int p = pend;
			uint8_t *sk = cc_skip((op >> 3) & 3);

			pend += 12;
			pop_word();
			mov(1, DR(5), DR(0));
			exit_ret();
			fix(sk);
			pend = p;
			exit_to(next, linkable(next));
			DONE(n + 1);
		}
		case 0xc1: case 0xd1: case 0xe1:		/* POP */
			pop_word();
			mov(1, DR(5), RW((op >> 4) & 3));
			break;
		case 0xf1:					/* POP AF */
			pop_word();
			mov(1, DR(5), DR(1));
			shf(1, 0, 8, 1, 1);			/* lsr.w #8,d1: A */
			mov(0, DR(1), DR(4));
			{				/* F: into d6, nh */
				moveq(0, 6);
				bit_(0, 7, DR(5));
				w16(0x6704);
				imm(ORI, 0, 0x04, DR(6));
				bit_(0, 4, DR(5));
				w16(0x6704);
				imm(ORI, 0, 0x11, DR(6));
				imm(ANDI, 0, 0x60, DR(5));
				mov(0, DR(5), GF(O_NH));
			}
			break;
		case 0xc5: case 0xd5: case 0xe5:		/* PUSH */
			push_word(RW((op >> 4) & 3));
			break;
		case 0xf5:					/* PUSH AF */
			push_begin();
			push_byte(DR(4));
			addq(1, 1, 1, DR(0));
			f_to_d5();
			call_wr_s();
			push_end();
			break;
		case 0xc6: case 0xce: case 0xd6: case 0xde: case 0xe6: case 0xee: case 0xf6: case 0xfe:
			alu8((op >> 3) & 7, IMM(b1, 0));
			break;
		case 0xcb: {
			op = b1;
			d = op & 7;
			pend += (d == 6 ? ((op & 0xc0) == 0x40 ? 12 : 16) : 8);
			if (d == 6) {
				rd_hl();
				mov(0, DR(5), DR(1));
			} else
				rd8(d, 1);
			cb_op(op);
			if ((op & 0xc0) != 0x40) {		/* (not BIT: the byte back) */
				if (d == 6) {
					mov(0, DR(1), DR(5));
					wr_hl();
				} else
					wr8(d, 1);
			}
			break;
		}
		case 0xe0:					/* LDH (n), A */
			if (wr_const(0xff00 | b1, 4)) {
				pc = next;
				exit_to(pc, linkable(pc));
				DONE(n + 1);
			}
			break;
		case 0xf0:
			rd_const(0xff00 | b1, 4);
			break;
		case 0xe2:					/* LD (C), A */
			mov(1, IMM(0xff00, 1), DR(0));
			mov(0, GF(O_B + 1), DR(0));
			mov(0, DR(4), DR(5));
			call_wr_s();
			break;
		case 0xf2:
			mov(1, IMM(0xff00, 1), DR(0));
			mov(0, GF(O_B + 1), DR(0));
			call_rd_s();
			mov(0, DR(5), DR(4));
			break;
		case 0xea:					/* LD (nn), A */
			if (wr_const(nn, 4)) {
				pc = next;
				exit_to(pc, linkable(pc) && pc < 0x4000);
				DONE(n + 1);
			}
			break;
		case 0xfa:
			rd_const(nn, 4);
			break;
		case 0xe8: case 0xf8:				/* ADD SP,e; LD HL,SP+e -- GBDK's
								 * stack frames: 1 in 20 of a game's */
			mov(1, GF(O_SP), DR(0));
			if (zc_live || nh_live) {
				mov(0, DR(0), DR(2));
				alu(ADD, 0, IMM(b1, 0), 2);	/* (SP's low byte + e: its C) */
			}
			if (zc_live) {
				w16(0x55c6);			/* scs d6 */
				imm(ANDI, 0, 0x11, DR(6));	/* (Z clear) */
			}
			if (nh_live) {				/* H: from bit 3 */
				mov(0, DR(0), DR(1));
				imm(EORI, 0, b1, DR(1));
				eor(0, 2, DR(1));
				nh_from(1, 0);
			}
			imm(ADDI, 1, (uint16_t)(int16_t)(int8_t)b1, DR(0));
			mov(1, DR(0), op == 0xe8 ? GF(O_SP) : DR(3));
			break;
		case 0xf9:					/* LD SP, HL */
			mov(1, DR(3), GF(O_SP));
			break;
		case 0xf3:					/* DI */
			clr(0, GF(O_IME));
			clr(0, GF(O_IMENEXT));
			break;
		case 0xfb: {					/* EI */
			/* (no interrupt waiting: IME on now, and on -- one can only
			 * come at an event, after the next instruction anyway; one
			 * waiting: C sees to it, after the next) */
			uint8_t *sk;

			flush();
			irq_waiting();
			sk = bcc_w(CC_EQ);
			mov(0, IMM(1, 0), GF(O_IMENEXT));
			mov(2, DR(7), GF(O_TARGET));
			exit_to(next, 0);
			fix(sk);
			mov(0, IMM(1, 0), GF(O_IME));
			break;
		}
		case 0x76: {					/* HALT */
			/* (the clock on to the next event, halted: C sees to it --
			 * an interrupt, or on waiting; IME off and one waiting,
			 * it doesn't halt, as gb_step has it: on) */
			uint8_t *s1, *s2;

			flush();
			w16(0x4a2c); w16(O_IME);		/* tst.b ime(a4) */
			s1 = bcc_w(CC_NE);
			irq_waiting();
			s2 = bcc_w(CC_EQ);
			exit_to(next, linkable(next));
			fix(s1);
			fix(s2);
			mov(0, IMM(1, 0), GF(O_HALTED));
			alu(CMP, 2, GF(O_TARGET), 7);	/* cmp.l target(a4),d7 */
			w16(0x6c04);				/* bge.s: past it already */
			mov(2, GF(O_TARGET), DR(7));		/* move.l target(a4),d7 */
			mov(1, IMM(next, 1), DR(0));
			jmp_(ADDR(gb_jit_time));
			DONE(n + 1);
		}
		default:	/* (DAA, STOP, none such) */
			pend -= gb_cyc_op[op];
			exit_interp(pc);
			DONE(n);
		}
		track(op0, b1);
		pc = next;
	}
	return start;
}

/* a block: made (translate_body), then its stack frame's check filled in
 * -- SP plus the least k at least C000, plus the most at most DFFF -- or
 * stepped over, if no (HL) used it */
static void *translate(gb_t *g, uint16_t pc0)
{
	void *code = translate_body(g, pc0);

	if (code && guard_at) {
		if (!sp_used) {
			guard_at[0] = 0x60, guard_at[1] = 22;	/* bra.s past it */
		} else {
			long lo = 0xc000L - sp_min, hi = 0xe000L - sp_max;
			uint32_t a = ADDR(g->wram) + (lo - 0xc000);
			int d;

			if (lo < 0 || hi > 0xffff || lo >= hi)
				lo = 0, hi = 0;			/* (never: always made again) */
			guard_at[6] = lo >> 8, guard_at[7] = lo;
			guard_at[10] = (hi - lo) >> 8, guard_at[11] = hi - lo;
			guard_at[18] = a >> 24, guard_at[19] = a >> 16, guard_at[20] = a >> 8, guard_at[21] = a;
			/* (the check failing: back, made again without -- here, after the
			 * block) */
			d = cp - (guard_at + 14);
			guard_at[14] = d >> 8, guard_at[15] = d;
			w16(0x303c); w16(pc0);		/* move.w #pc0,d0 */
			jmp_(ADDR(gb_jit_nosp));
		}
	}
	return code;
}

long gb_jit_deopts;		/* (a test's: blocks made again without the shortcut) */
volatile unsigned long *gb_jit_clock;	/* (a test's: the blanks' count, to time translating) */
unsigned long gb_jit_tvbls;
long gb_jit_exits[4];		/* (a test's: back to C, by why -- time, no code, interpret) */

/* the code for g's pc (made, if it isn't yet); *ix its place in the hash */
static void *code_for(gb_t *g, int *ix)
{
	struct jit *j = g->jit;
	uint32_t key = key_of(g, g->pc);
	void *code = lookup(j, key);
	struct hent *h;

	if (code) {
		*ix = find(j, key) - j->hash;
		return code;
	}
	{
		unsigned long t0 = gb_jit_clock ? *gb_jit_clock : 0;

		code = translate(g, g->pc);
		if (gb_jit_clock)
			gb_jit_tvbls += *gb_jit_clock - t0;
	}
	if (!code) {				/* (full: all of it thrown away) */
		memset(j->hash, 0, NHASH * sizeof(struct hent));
		j->cur = 0;
		cp = j->piece[0];
		j->end = cp + PIECE;
		j->flushes++;
		g->jlink = NULL;
		code = translate(g, g->pc);
		if (!code)
			return NULL;
	}
	j->made++;
	h = hent_of(j, key);		/* (its place, if it's free; else its pair's other, if
					 * that is; else the one there to the other, this first
					 * -- always that, two at a pair took each other's place
					 * in turn, and were made again and again) */
	{
		struct hent *o = &j->hash[(h - j->hash) ^ 1];
		int hi = h - j->hash, oi = o - j->hash;

		if (h->code && !o->code)
			h = o;
		else if (h->code) {
			*o = *h;
			if (j->chk) {
				j->blkn[oi] = j->blkn[hi];
				j->chk[oi] = j->chk[hi];
			}
		}
	}
	h->key = key;
	h->code = code;
	*ix = h - j->hash;
	if (j->chk) {
		j->blkn[*ix] = blk_n;
		j->chk[*ix] = 0;
	}
	if (g->jlink && j->link_key == key) {	/* (the exit that came here: straight to it --
						 * that one's own: an interrupt taken meanwhile,
						 * its handler's code is the next made, not this) */
		uint8_t *s = g->jlink;

		s[0] = 0x4e, s[1] = 0xf9;
		s[2] = ADDR(code) >> 24, s[3] = ADDR(code) >> 16, s[4] = ADDR(code) >> 8, s[5] = ADDR(code);
		g->jlink = NULL;
	}
	return code;
}

/* the translator for g (its room taken the first time, kept: emptied for
 * a new game); 0, or -1 (no room: the interpreter alone) */
int gb_jit_init(gb_t *g)
{
	static struct jit *j;
	int i;

	if (j) {
		memset(j->hash, 0, NHASH * sizeof(struct hent));
		while (j->npiece > j->nbase) {	/* (the front end's room: given back) */
			j->npiece--;
			munmap(j->piece[j->npiece], j->psize[j->npiece]);
		}
		j->cur = 0;
		cp = j->piece[0];
		j->end = cp + PIECE;
		goto set;
	}
	lens_make();
	j = mmap(NULL, sizeof(*j), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (j == MAP_FAILED) {
		j = NULL;
		return -1;
	}
	memset(j, 0, sizeof(*j));
	j->hash = mmap(NULL, NHASH * sizeof(struct hent), PROT_READ | PROT_WRITE,
		       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (j->hash == MAP_FAILED) {
		j = NULL;
		return -1;
	}
	memset(j->hash, 0, NHASH * sizeof(struct hent));
	for (i = 0; i < NPIECE; i++) {
		void *p = mmap(NULL, PIECE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

		if (p == MAP_FAILED)
			break;
		j->psize[j->npiece] = PIECE;
		j->piece[j->npiece++] = p;
		if (j->npiece == 4)
			break;
	}
	j->nbase = j->npiece;
	if (!j->npiece) {
		j = NULL;
		return -1;
	}
	j->cur = 0;
	cp = j->piece[0];
	j->end = cp + PIECE;
set:
	memset(j->heat, 0, sizeof(j->heat));
	sp_off = 0;			/* (a new game: the shortcut tried again) */
	gb_jit_deopts = 0;
	j->nnosp = 0;
	g->jhash = j->hash;
	g->jfn_rd = (void *)gb_rd_io;
	g->jfn_wr = (void *)gb_wr_io;
	g->jit = j;
	return 0;
}

/* (F, as d6 and nh have it, and back) */
static void f_out(gb_t *g)
{
	g->f = (g->jccr & 4 ? FZ : 0) | (g->jccr & 1 ? FC : 0) | (g->nh & 0x60);
}

static void f_in(gb_t *g)
{
	g->jccr = (g->f & FZ ? 4 : 0) | (g->f & FC ? 0x11 : 0);
	g->nh = g->f & 0x60;
}

/* a check (gb_jit_check): the block run as translated, then the same
 * instructions interpreted from the state before; any difference said */
static gb_t *s0, *s1;		/* (a check's: the machine before, and after the block --
				 * up to fb: the CPU's, memory, the cartridge's, the
				 * timer's, the LCD's timing; not the picture's caches) */
#define CHK_SZ	offsetof(gb_t, fb)

/* (a test's, at the start, while there's room in one piece: a check's two
 * machines' parts -- 32 KB each, as the system rounds them) */
void gb_jit_check_room(void)
{
	if (s0)
		return;
	s0 = mmap(NULL, CHK_SZ, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	s1 = mmap(NULL, CHK_SZ, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (s0 == MAP_FAILED || s1 == MAP_FAILED)
		s0 = NULL;
}

static void check_block(gb_t *g, void *code, int n, int ix)
{
	struct jit *j = g->jit;
	char m[120], *p;
	const char *what = NULL;
	int i, a = 0, b = 0;

	if (!s0) {
		gb_jit_check_room();
		if (!s0) {
			if (j->check)
				j->check("jit check: no room -- off\n");
			j->check = NULL;
			s0 = NULL;
			return;
		}
	}
	if (n < 0)
		return;
	memcpy(s0, g, CHK_SZ);
	g->target = g->cyc + 1;			/* (the block alone: the next one's start sees
						 * the time up, and comes back) */
	f_in(g);
	g->jexit = 0;
	g->jlink = NULL;
	gb_jit_enter(g, code);
	f_out(g);
	if (g->jexit == 3) {			/* (its check failed: nothing run -- the next
					 * time round, made again) */
		memcpy(g, s0, CHK_SZ);
		gb_rom_bank(g);		/* (a page let go meanwhile: rdb as it is now) */
		g->target = g->cyc;
		return;
	}
	memcpy(s1, g, CHK_SZ);
	memcpy(g, s0, CHK_SZ);
	gb_rom_bank(g);			/* (a page read in by the block may have let
					 * go one rdb had: as pagetab has them now) */
	g->target = g->cyc;
	for (i = 0; i < n; i++)
		gb_step(g);
#define CK(f, nm) if (!what && s1->f != g->f) what = nm, a = s1->f, b = g->f
	CK(a, "A");
	{			/* (F: Z and C where what follows reads them -- the
				 * translator leaves them, else; N and H, the same) */
		int zc = zc_needed(g, g->pc), fm = (zc & 1 ? FZ : 0) | (zc & 2 ? FC : 0);

		if (!what && (s1->f & fm) != (g->f & fm))
			what = "F", a = s1->f, b = g->f;
	}
	CK(b, "B"); CK(c, "C"); CK(d, "D"); CK(e, "E");
	CK(h, "H"); CK(l, "L"); CK(sp, "SP"); CK(pc, "PC"); CK(cyc, "cycles");
	/* (EI: on now, if nothing's waiting -- not after the next, as the
	 * interpreter has it: the same, then) */
	if (!what && (s1->ime | s1->ime_next) != (g->ime | g->ime_next))
		what = "IME", a = s1->ime << 4 | s1->ime_next, b = g->ime << 4 | g->ime_next;
	CK(ie, "IE");
	if (!what && memcmp(s1->wram, g->wram, sizeof(g->wram)))
		what = "work RAM";
	if (!what && memcmp(s1->hram, g->hram, sizeof(g->hram)))
		what = "HRAM";
	if (!what && memcmp(s1->vram, g->vram, sizeof(g->vram)))
		what = "VRAM";
	if (!what && memcmp(s1->oam, g->oam, sizeof(g->oam)))
		what = "OAM";
	if (!what && memcmp(s1->io, g->io, sizeof(g->io)))
		what = "I/O";
	if (what && j->check) {
		static const char hx[] = "0123456789abcdef";
		int k;

		p = m;
#define HEX(v, nd) for (k = (nd) - 1; k >= 0; k--) *p++ = hx[((v) >> (4 * k)) & 15]
		memcpy(p, "jit: block ", 11); p += 11;
		HEX(s0->pc, 4); *p++ = ' '; *p++ = 'b'; HEX(s0->jbank, 2);
		*p++ = ' '; *p++ = 'n'; HEX(n, 2); *p++ = ':'; *p++ = ' ';
		while (*what)
			*p++ = *what++;
		memcpy(p, " jit ", 5); p += 5; HEX(a, 4);
		memcpy(p, " int ", 5); p += 5; HEX(b, 4);
		memcpy(p, " (op", 4); p += 4;
		for (i = 0; i < 3; i++) {	/* (not k: HEX's own) */
			*p++ = ' ';
			HEX(gb_rd(g, s0->pc + i), 2);
		}
		memcpy(p, ")\n", 3); p += 2;
		*p = 0;
		j->check(m);
	}
	(void)ix;
	g->target = g->cyc;			/* (gb_frame sees to the next event) */
}

/* checks on (report: where they're said) */
void gb_jit_check(gb_t *g, void (*report)(const char *))
{
	struct jit *j = g->jit;

	if (j && !j->chk) {		/* (its arrays: only now -- 8 KB) */
		uint8_t *p = mmap(NULL, 2 * NHASH, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

		if (p == MAP_FAILED) {
			report("jit check: no room -- off\n");
			return;
		}
		memset(p, 0, 2 * NHASH);
		j->blkn = p;
		j->chk = p + NHASH;
	}
	if (j)
		j->check = report;
	check_block(g, NULL, -1, 0);		/* (its room taken now) */
}

/* a block not yet worth making: its instructions interpreted, to its first
 * jump taken (or 32 of them, the next event, an EI, a HALT, RAM) */
static void cold_run(gb_t *g)
{
	int n = 32;

	do {
		uint16_t pc = g->pc;

		gb_step(g);
		if (g->pc < pc || g->pc > pc + 3)
			break;
	} while (--n && g->cyc < g->target && !g->halted && !g->ime_next && g->pc < 0x8000);
}

long gb_jit_cold;			/* (a test's: blocks run so) */
int gb_jit_hot = HOT;			/* (a test's /tmp/gbhot: another count; 0, all made
					 * at once, as it was) */

void gb_jit_run(gb_t *g)
{
	if (g->ime_next) {
		g->ime_next = 0;
		g->ime = 1;
		if (!g->halted)
			gb_step(g);
	}
	gb_irq(g);
	if (g->halted) {
		if (g->cyc < g->target)
			g->cyc = g->target;
		return;
	}
	while (g->cyc < g->target && !g->halted && !g->ime_next) {
		void *code;
		int ix;

		if (g->tim_in) {	/* (the timer's handler, watched: gbcore.c's) */
			g->jlink = NULL;
			gb_step(g);
			continue;
		}
		code = NULL;
		if (g->pc < 0x8000) {
			struct jit *j = g->jit;
			uint32_t key = key_of(g, g->pc);
			struct hent *e = find(j, key);

			if (e)
				code = e->code, ix = e - j->hash;
			else if (!j->check) {	/* (not made yet, and not yet come to
						 * often enough: interpreted) */
				uint8_t *h = &j->heat[hent_of(j, key) - j->hash];

				if (*h < gb_jit_hot) {
					(*h)++;
					gb_jit_cold++;
					g->jlink = NULL;
					cold_run(g);
					continue;
				}
			}
		}
		if (g->pc >= 0x8000 || (!code && !(code = code_for(g, &ix)))) {
			/* (OAM's copy -- from HRAM, as it must be -- waits for it:
			 * DEC A, JR NZ back, A times: all at once) */
			if (g->pc >= 0xff80 && g->pc < 0xfffd && g->hram[g->pc - 0xff80] == 0x3d &&
			    g->hram[g->pc - 0xff7f] == 0x20 && g->hram[g->pc - 0xff7e] == 0xfd) {
				int n = g->a ? g->a : 256;

				if (g->cyc + n * 16 - 4 <= g->target) {
					g->cyc += n * 16 - 4;
					g->a = 0;
					g->f = (g->f & FC) | FZ | FN;
					g->pc += 3;
					continue;
				}
			}
			gb_step(g);
			continue;
		}
		if (((struct jit *)g->jit)->check && ((struct jit *)g->jit)->chk[ix] < 3) {
			((struct jit *)g->jit)->chk[ix]++;
			check_block(g, code, ((struct jit *)g->jit)->blkn[ix], ix);
			continue;
		}
		f_in(g);
		g->jexit = 0;
		g->jlink = NULL;
		gb_jit_enter(g, code);
		f_out(g);
		gb_jit_exits[g->jexit & 3]++;
		if (g->jlink)		/* (an exit to link: the key it wants, now) */
			((struct jit *)g->jit)->link_key = key_of(g, g->pc);
		if (g->jexit == 3) {	/* (its stack frame not in work RAM: made again
					 * without the shortcut, the old a jump to it) */
			struct jit *j = g->jit;
			uint32_t key = key_of(g, g->pc);
			struct hent *h = find(j, key);
			long fl = j->flushes;

			if (++gb_jit_deopts > 32)
				sp_off = 1;
			j->nosp[j->nnosp++ & 63] = key;
			if (h) {
				uint8_t *old = h->code;
				void *nc;

				h->code = NULL;
				nc = code_for(g, &ix);
				if (nc && j->flushes == fl) {
					old[0] = 0x4e, old[1] = 0xf9;
					old[2] = ADDR(nc) >> 24, old[3] = ADDR(nc) >> 16;
					old[4] = ADDR(nc) >> 8, old[5] = ADDR(nc);
				}
			}
			continue;
		}
		if (g->jexit == 2)
			gb_step(g);
		else if (g->jexit == 1 && g->pc >= 0x8000)
			gb_step(g);
	}
}

/* (a test's: blocks made, times all thrown away, the room used now) */
void gb_jit_stats(gb_t *g, long *made, long *flushes, long *used)
{
	struct jit *j = g->jit;

	*made = j ? j->made : 0;
	*flushes = j ? j->flushes : 0;
	*used = 0;
	if (j) {
		int i;

		for (i = 0; i < j->cur; i++)
			*used += j->psize[i];
		*used += cp - j->piece[j->cur];
	}
}

/* (for gbhost: the code made, as bytes) */
long gb_jit_dump(gb_t *g, uint16_t pc, uint8_t *out, long max)
{
	uint8_t *s;
	long n;

	if (!g->jit)
		return 0;
	s = translate(g, pc);
	if (!s)
		return 0;
	n = cp - s;
	if (n > max)
		n = max;
	memcpy(out, s, n);
	return n;
}

/* (a test's: the code made -- each block's address and key, "jmap ADDR
 * KEY" lines -- for a profile's samples to be put to the Game Boy's code;
 * out takes a chunk of lines at a time) */
void gb_jit_map(gb_t *g, void (*out)(const char *))
{
	static const char hx[] = "0123456789abcdef";
	static char buf[2048];
	struct jit *j = g->jit;
	char *p = buf;
	int i, k;

	if (!j)
		return;
	for (i = 0; i < NHASH; i++) {
		uint32_t a = ADDR(j->hash[i].code), key = j->hash[i].key;

		if (!j->hash[i].code)
			continue;
		memcpy(p, "jmap ", 5), p += 5;
		for (k = 7; k >= 0; k--)
			*p++ = hx[(a >> (4 * k)) & 15];
		*p++ = ' ';
		for (k = 5; k >= 0; k--)
			*p++ = hx[(key >> (4 * k)) & 15];
		*p++ = '\n';
		if (p - buf > (long)sizeof(buf) - 40) {
			*p = 0;
			out(buf);
			p = buf;
		}
	}
	*p = 0;
	out(buf);
}
