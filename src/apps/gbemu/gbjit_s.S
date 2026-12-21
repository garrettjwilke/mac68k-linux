/*
 * gbjit_s.S: what gbjit.c's translated code needs around it, by hand --
 * the way in from C and back, the dispatcher (a Game Boy address's code,
 * by its bank), the linker (a block's exit made a jump straight to the next
 * block, the first time it's taken), and reading and writing the Game
 * Boy's memory.
 *
 * In translated code: a4 the gb_t, d7 the clock (gb_t's cyc), d4 A, d3 HL, d6 the
 * flags as the 68000's CCR (Z: bit 2; C: bits 0 and 4, C and X), F's N and
 * H in gb_t's nh; a3 gb_t's rdb, a2 its wrb (the pages, for reading and
 * writing in the code itself: gbjit.c's rd_inline, wr_inline). a5 never touched (-msep-data's: C's data).
 *
 * gb_t's places (gbcore.h; gbcore.c checks them): sp 8, pc 10, cyc 12,
 * target 16, rd 20, wr 84, jccr 152, jexit 155, jbank 156, jhash 160,
 * jfn_rd 164, jfn_wr 168, jlink 172.
 *
 * Copyright (C) 2026 the Nugget Linux port. GPL-2.0-or-later.
 */
	.text
	.even

/* void gb_jit_enter(gb_t *g, void *code) */
	.globl	gb_jit_enter
	.type	gb_jit_enter, @function
gb_jit_enter:
	movem.l	%d2-%d7/%a2-%a6,-(%sp)		/* (11: 44 bytes) */
	move.l	48(%sp),%a4
	move.l	52(%sp),%a0
	lea	240(%a4),%a2			/* (wrb) */
	lea	176(%a4),%a3			/* (rdb) */
	move.l	12(%a4),%d7
	moveq	#0,%d4
	move.b	(%a4),%d4
	move.w	152(%a4),%d6
	move.w	6(%a4),%d3			/* (HL: d3, while in here) */
	jmp	(%a0)

/* back to C: d0.w the pc to go on from (gb_t's jexit set) */
	.globl	gb_jit_leave
gb_jit_leave:
	move.w	%d0,10(%a4)
	move.l	%d7,12(%a4)
	move.b	%d4,(%a4)
	move.w	%d6,152(%a4)
	move.w	%d3,6(%a4)
	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts

/* time's up (the clock reached target): back, jexit 0 */
	.globl	gb_jit_time
gb_jit_time:
	clr.b	155(%a4)
	bra.s	gb_jit_leave

/* a block's stack frame not in work RAM (gbjit.c's shortcut's check): back,
 * jexit 3 -- C makes it again without (pc d0) */
	.globl	gb_jit_nosp
gb_jit_nosp:
	move.b	#3,155(%a4)
	bra.s	gb_jit_leave

/* one to interpret (pc d0): back, jexit 2 */
	.globl	gb_jit_interp
gb_jit_interp:
	move.b	#2,155(%a4)
	bra.s	gb_jit_leave

/* d0.w: a pc -- its code (its bank's, at 4000-7FFF), or back to C. The
 * key: pc, and the bank above it (bank 0 for 0000-3FFF); its place in the
 * hash: (bank << 5 ^ pc) & 4095, 8 bytes each (key, code) -- that and
 * its pair's other (the place ^ 1), two ways */
	.globl	gb_jit_dispatch
gb_jit_dispatch:
	cmp.l	16(%a4),%d7
	bge	gb_jit_time
	cmp.w	#0x8000,%d0
	bcc.s	8f				/* (RAM: C interprets it) */
	moveq	#0,%d1
	move.w	%d0,%d1
	moveq	#0,%d2
	cmp.w	#0x4000,%d0
	bcs.s	1f
	move.w	156(%a4),%d2
	swap	%d2				/* (the bank, above) */
	or.l	%d2,%d1
	swap	%d2
1:	lsl.w	#5,%d2
	eor.w	%d0,%d2
	and.w	#0xfff,%d2
	lsl.w	#3,%d2
	move.l	160(%a4),%a0
	cmp.l	0(%a0,%d2.w),%d1
	beq.s	2f
	eor.w	#8,%d2				/* (its pair's other) */
	cmp.l	0(%a0,%d2.w),%d1
	bne.s	8f
2:	move.l	4(%a0,%d2.w),%a0
	jmp	(%a0)
8:	move.b	#1,155(%a4)			/* (none yet: C makes it) */
	bra	gb_jit_leave

/*
 * jsr'd from a return's exit (gbjit.c's exit_ret, 26 bytes to here), its
 * compare failed: d0.w's code found (else the dispatcher's), remembered
 * there -- the pc 24 bytes back, the bank 18 (or, below 4000, "bra.s" 20
 * back over its compare), the code 10 -- and jumped to.
 */
	.globl	gb_jit_ret_ic
gb_jit_ret_ic:
	move.l	(%sp)+,%a6
	cmp.w	#0x8000,%d0
	bcc	gb_jit_dispatch
	moveq	#0,%d1
	move.w	%d0,%d1
	moveq	#0,%d2
	cmp.w	#0x4000,%d0
	bcs.s	1f
	move.w	156(%a4),%d2
	swap	%d2
	or.l	%d2,%d1
	swap	%d2
1:	lsl.w	#5,%d2
	eor.w	%d0,%d2
	and.w	#0xfff,%d2
	lsl.w	#3,%d2
	move.l	160(%a4),%a0
	cmp.l	0(%a0,%d2.w),%d1
	beq.s	2f
	eor.w	#8,%d2
	cmp.l	0(%a0,%d2.w),%d1
	bne	gb_jit_dispatch			/* (none yet: there, C makes it) */
2:	move.l	4(%a0,%d2.w),%a0
	move.w	%d0,-24(%a6)
	move.w	#0x0c6c,-20(%a6)
	cmp.w	#0x4000,%d0
	bcc.s	3f
	move.w	#0x6004,-20(%a6)		/* (bank 0's: no bank to compare) */
3:	move.w	156(%a4),-18(%a6)
	move.l	%a0,-10(%a6)
	jmp	(%a0)

/* jsr'd from a block's exit, after its "move.w #pc,d0" (10 bytes in all):
 * that pc's code, if there is some -- the exit then made "jmp" to it */
	.globl	gb_jit_link
gb_jit_link:
	move.l	(%sp)+,%a1
	sub.w	#10,%a1
	moveq	#0,%d1
	move.w	%d0,%d1
	moveq	#0,%d2
	cmp.w	#0x4000,%d0
	bcs.s	1f
	move.w	156(%a4),%d2
	swap	%d2
	or.l	%d2,%d1
	swap	%d2
1:	lsl.w	#5,%d2
	eor.w	%d0,%d2
	and.w	#0xfff,%d2
	lsl.w	#3,%d2
	move.l	160(%a4),%a0
	cmp.l	0(%a0,%d2.w),%d1
	beq.s	2f
	eor.w	#8,%d2
	cmp.l	0(%a0,%d2.w),%d1
	bne.s	8f
2:	move.l	4(%a0,%d2.w),%a0
	move.w	#0x4ef9,(%a1)			/* jmp abs.l */
	move.l	%a0,2(%a1)
	jmp	(%a0)
8:	move.l	%a1,172(%a4)			/* (C patches it, the code made) */
	move.b	#1,155(%a4)
	bra	gb_jit_leave

/* a loop that only waits, about to go round again (gbjit.c's poll_loop):
 * d1.w its clocks a turn -- whole turns skipped, up to the time's target
 * (the next event). Uses d0-d3. */
	.globl	gb_jit_spin
gb_jit_spin:
.Lspin:	move.l	16(%a4),%d0
.Lspin_to:
	sub.l	%d7,%d0
	ble.s	9f
	cmp.l	#0x80000,%d0			/* (a frame's at most: divu's quotient fits) */
	bcc.s	9f
	divu.w	%d1,%d0
	mulu.w	%d1,%d0
	add.l	%d0,%d7
9:
.Lspin_done:
	rts

/* the same, for one that reads LY or STAT: up to the next line, or mode
 * (80 clocks into a line, 252), if that's sooner */
	.globl	gb_jit_spin_line
gb_jit_spin_line:
	move.l	%d7,%d0
	bmi.s	.Lspin_done
	cmp.l	#154*456,%d0
	bcc.s	.Lspin
	divu.w	#456,%d0
	move.l	%d0,%d2
	swap	%d2				/* (where in the line) */
	move.w	%d0,%a0			/* (the line: d3 is HL) */
	mulu.w	#456,%d0			/* (its start) */
	cmp.w	#144,%a0
	bcc.s	3f
	cmp.w	#80,%d2
	bcs.s	2f
	cmp.w	#252,%d2
	bcc.s	3f
	add.l	#252,%d0
	bra.s	4f
2:	add.l	#80,%d0
	bra.s	4f
3:	add.l	#456,%d0
4:	cmp.l	16(%a4),%d0
	ble.s	.Lspin_to
	move.l	16(%a4),%d0
	bra.s	.Lspin_to

/*
 * gbjit.c's inline cache's calls: its compare failed (the page not the
 * one it remembers). jsr'd with a word after it -- the block's clocks so
 * far, for C's -- returned to past that. The access done; and the page
 * remembered in the code there (the cmpi's page, the lea's pointer:
 * before the word, 22 and 16 bytes for a read, 26 and 18 for a write) if
 * its memory never moves: bank 0 (0-3), VRAM read (8-9), work RAM (C-E).
 * rd_ic keeps all but d5 and a0 (a6 its own); wr_ic all but a0 and a6.
 */
	.globl	gb_jit_rd_ic
gb_jit_rd_ic:
	move.l	%d1,-(%sp)
	move.l	4(%sp),%a6			/* (the word) */
	addq.l	#2,4(%sp)
	move.w	%d0,%d1
	rol.w	#6,%d1
	and.w	#0x3c,%d1			/* (the page, times 4) */
	move.l	0(%a3,%d1.w),%d5		/* (rdb's) */
	beq.s	3f
	move.l	%d5,%a0
	move.b	0(%a0,%d0.w),%d5
	lsr.w	#2,%d1				/* (one that stays put?) */
	cmp.w	#3,%d1
	bls.s	1f
	cmp.w	#8,%d1
	bcs.s	5f
	cmp.w	#9,%d1
	bls.s	1f
	cmp.w	#12,%d1
	bcs.s	5f
	cmp.w	#14,%d1
	bhi.s	5f
1:	cmp.w	#1,-22(%a6)			/* (none remembered yet: this one) */
	bne.s	5f
	move.w	%d0,%d1				/* (remembered there) */
	and.w	#0xf000,%d1
	move.w	%d1,-22(%a6)
	move.l	%a0,-16(%a6)
2:	move.l	(%sp)+,%d1
	rts
5:	bsr.s	.Lrd_any			/* (a banked page, or a second one: the
						 * lookup in the code itself from now on) */
	move.l	(%sp)+,%d1
	rts
3:	move.l	(%sp)+,%d1			/* (no page: rd's, C -- the block's clocks
						 * for it meanwhile) */
	bsr.s	.Lrd_any
	bra.s	.Lrd_p

/*
 * (a read's code rewritten, the same 30 bytes before its word: any page,
 * through rdb, there; none, gb_jit_rd_p)
 *	move.w d0,d5; rol.w #6,d5; andi.w #0x3c,d5; move.l 0(a3,d5.w),d5
 *	beq.s 1f; movea.l d5,a0; move.b 0(a0,d0.w),d5; bra.s past
 *   1:	jsr gb_jit_rd_p; (the word)
 */
.Lrd_any:
	move.l	#0x3a00ed5d,-30(%a6)
	move.l	#0x0245003c,-26(%a6)
	move.l	#0x2a335000,-22(%a6)
	move.l	#0x670a2045,-18(%a6)
	move.l	#0x1a300000,-14(%a6)
	move.w	#0x600a,-10(%a6)
	lea	gb_jit_rd_p(%pc),%a0		/* (pc-relative: the text's not relocated) */
	move.l	%a0,-4(%a6)
	rts

/* (rd, with the block's clocks for C's: the word after the jsr) */
	.globl	gb_jit_rd_p
gb_jit_rd_p:
	move.l	(%sp),%a6
	addq.l	#2,(%sp)
.Lrd_p:
	move.w	(%a6),%a0
	add.l	%a0,%d7
	move.l	%a6,-(%sp)
	bsr	gb_jit_rd
	move.l	(%sp)+,%a6
	move.w	(%a6),%a0
	sub.l	%a0,%d7
	rts

	.globl	gb_jit_wr_ic
gb_jit_wr_ic:
	move.l	%d1,-(%sp)
	move.l	4(%sp),%a6
	addq.l	#2,4(%sp)
	move.w	%d0,%d1
	rol.w	#6,%d1
	and.w	#0x3c,%d1
	tst.l	0(%a2,%d1.w)			/* (wrb's) */
	beq.s	3f
	move.l	0(%a2,%d1.w),%a0
	move.b	%d5,0(%a0,%d0.w)
	lsr.w	#2,%d1				/* (work RAM: C-E) */
	cmp.w	#12,%d1
	bcs.s	5f
	cmp.w	#14,%d1
	bhi.s	5f
	cmp.w	#1,-26(%a6)			/* (none remembered yet: this one) */
	bne.s	5f
	move.w	%d0,%d1
	and.w	#0xf000,%d1
	move.w	%d1,-26(%a6)
	move.l	%a0,-18(%a6)
2:	move.l	(%sp)+,%d1
	rts
5:	bsr.s	.Lwr_any			/* (another page: the lookup in the code) */
	move.l	(%sp)+,%d1
	rts
3:	move.l	(%sp)+,%d1
	bsr.s	.Lwr_any
	bra.s	.Lwr_p

/*
 * (a write's code rewritten, the same 36 bytes before its word)
 *	movea.l d1,a6; move.w d0,d1; rol.w #6,d1; andi.w #0x3c,d1
 *	move.l 0(a2,d1.w),d1; beq.s 1f; movea.l d1,a0; move.l a6,d1
 *	move.b d5,0(a0,d0.w); bra.s past; (2 bytes)
 *   1:	move.l a6,d1; jsr gb_jit_wr_p; (the word)
 */
.Lwr_any:
	move.l	#0x2c413200,-36(%a6)
	move.l	#0xed590241,-32(%a6)
	move.l	#0x003c2232,-28(%a6)
	move.l	#0x1000670c,-24(%a6)
	move.l	#0x2041220e,-20(%a6)
	move.l	#0x11850000,-16(%a6)
	move.w	#0x600c,-12(%a6)
	lea	gb_jit_wr_p(%pc),%a0		/* (pc-relative: the text's not relocated) */
	move.l	%a0,-4(%a6)
	rts

/* (wr, with the block's clocks for C's: the word after the jsr) */
	.globl	gb_jit_wr_p
gb_jit_wr_p:
	move.l	(%sp),%a6
	addq.l	#2,(%sp)
.Lwr_p:
	move.l	%a6,-(%sp)
	move.w	(%a6),%a0
	add.l	%a0,%d7
	bsr	gb_jit_wr
	move.l	(%sp),%a6
	move.w	(%a6),%a0
	sub.l	%a0,%d7
	addq.l	#4,%sp
	rts

/* d0.w an address -> d5.b its byte. Keeps all but d5 and a0. */
	.globl	gb_jit_rd
gb_jit_rd:
	move.w	%d0,%d5
	rol.w	#6,%d5				/* (the page, times 4) */
	and.w	#0x3c,%d5
	move.l	0(%a3,%d5.w),%d5		/* (rdb's: the page less its address) */
	beq.s	1f
	move.l	%d5,%a0
	move.b	0(%a0,%d0.w),%d5
	rts
1:	cmp.w	#0xff80,%d0			/* (HRAM: there straight) */
	bcs.s	3f
	cmp.w	#0xffff,%d0
	beq.s	2f
	move.l	304(%a4),%a0
	move.b	0(%a0,%d0.w),%d5
	rts
3:	cmp.w	#0xff44,%d0			/* (LY, STAT: games read them over and over --
						 * worked out here, not in C) */
	beq.s	.Lly
	cmp.w	#0xff41,%d0
	beq.s	.Lstat
2:	move.l	%d7,12(%a4)			/* (C's: the clock as it is) */
	movem.l	%d0-%d1/%a1,-(%sp)
	moveq	#0,%d5
	move.w	%d0,%d5
	move.l	%d5,-(%sp)
	move.l	%a4,-(%sp)
	move.l	164(%a4),%a0
	jsr	(%a0)				/* gb_rd_io(g, a) */
	addq.l	#8,%sp
	move.l	%d0,%d5
	movem.l	(%sp)+,%d0-%d1/%a1
	move.l	12(%a4),%d7			/* (the LCD turned on: the clock from 0) */
	rts

/*
 * LY and STAT, as gbcore.c's ly_now and stat_mode have them: the line the
 * clock's in (d7: clocks since the frame began, 456 a line), where in it;
 * gb_t's jlcd, jstat, jlyc (copies: lcd_on, STAT's bits 3-6, LYC). d5 the
 * byte; keeps all but d5 and a0.
 */
	.globl	gb_jit_ly
gb_jit_ly:
.Lly:
	moveq	#0,%d5
	tst.b	308(%a4)			/* (the LCD off: 0) */
	beq.s	9f
	move.l	%d7,%d5
	bpl.s	1f
	moveq	#0,%d5
1:	divu.w	#456,%d5			/* (the line, low; where in it, high) */
	cmp.w	#153,%d5
	bls.s	2f
	move.w	#153,%d5
2:	and.l	#0xff,%d5
9:	rts

	.globl	gb_jit_stat
gb_jit_stat:
.Lstat:
	move.l	%d1,%a0
	moveq	#0,%d5
	move.b	309(%a4),%d5			/* (its bits 3-6) */
	or.b	#0x80,%d5
	tst.b	308(%a4)
	beq.s	9f				/* (off: mode 0, no LY = LYC) */
	move.l	%d7,%d1
	bpl.s	1f
	moveq	#0,%d1
1:	divu.w	#456,%d1
	cmp.w	#153,%d1
	bls.s	2f
	move.w	#153,%d1
2:	cmp.b	310(%a4),%d1			/* (LY = LYC) */
	bne.s	3f
	or.b	#0x04,%d5
3:	cmp.w	#144,%d1
	bcs.s	4f
	or.b	#0x01,%d5			/* (mode 1: the blank) */
	bra.s	9f
4:	swap	%d1				/* (where in the line) */
	cmp.w	#80,%d1
	bcc.s	5f
	or.b	#0x02,%d5			/* (mode 2: OAM) */
	bra.s	9f
5:	cmp.w	#252,%d1
	bcc.s	9f				/* (mode 0: the line's blank) */
	or.b	#0x03,%d5			/* (mode 3: drawing) */
9:	move.l	%a0,%d1
	rts

/*
 * The stack's: d0.w SP. push16: d5.w pushed (its high byte at SP - 1, its
 * low at SP - 2), d0 then SP - 2. pop16: d5.w popped (SP's byte low, SP +
 * 1's high), d0 then SP + 2. Both bytes in one page (as nearly always): its
 * pointer once, no calls; else a byte at a time, through rd and wr. Keep
 * all but d0, d5, a0 and a6.
 */
	.globl	gb_jit_push16
	.type	gb_jit_push16, @function
gb_jit_push16:
	subq.w	#2,%d0
	move.l	%d1,%a6
	move.w	%d0,%d1
	and.w	#0xfff,%d1
	cmp.w	#0xfff,%d1			/* (SP - 1 on the next page) */
	beq.s	8f
	move.w	%d0,%d1
	rol.w	#6,%d1
	and.w	#0x3c,%d1
	move.l	0(%a2,%d1.w),%d1		/* (wrb's) */
	beq.s	8f
	move.l	%d1,%a0
	move.b	%d5,0(%a0,%d0.w)		/* (low) */
	move.w	%d5,%d1
	lsr.w	#8,%d1
	move.b	%d1,1(%a0,%d0.w)		/* (high) */
	move.l	%a6,%d1
	rts
8:	move.l	%a6,%d1
	addq.w	#1,%d0
	move.w	%d5,-(%sp)
	lsr.w	#8,%d5
	bsr	gb_jit_wr			/* (high, at SP - 1) */
	move.w	(%sp)+,%d5
	subq.w	#1,%d0
	bra	gb_jit_wr			/* (low, at SP - 2) */

	.globl	gb_jit_pop16
	.type	gb_jit_pop16, @function
gb_jit_pop16:
	move.l	%d1,%a6
	move.w	%d0,%d1
	and.w	#0xfff,%d1
	cmp.w	#0xfff,%d1			/* (SP + 1 on the next page) */
	beq.s	8f
	move.w	%d0,%d1
	rol.w	#6,%d1
	and.w	#0x3c,%d1
	move.l	0(%a3,%d1.w),%d1		/* (rdb's) */
	beq.s	8f
	move.l	%d1,%a0
	move.b	1(%a0,%d0.w),%d5		/* (high) */
	lsl.w	#8,%d5
	move.b	0(%a0,%d0.w),%d5		/* (low) */
	addq.w	#2,%d0
	move.l	%a6,%d1
	rts
8:	move.l	%a6,%d1
	bsr	gb_jit_rd			/* (low) */
	move.w	%d5,-(%sp)
	addq.w	#1,%d0
	bsr	gb_jit_rd			/* (high) */
	lsl.w	#8,%d5
	move.b	1(%sp),%d5
	addq.l	#2,%sp
	addq.w	#1,%d0
	rts

/* d0.w an address, d5.b its byte to write. Keeps all but a0 and a6. */
	.globl	gb_jit_wr
gb_jit_wr:
	move.l	%d1,%a6
	move.w	%d0,%d1
	rol.w	#6,%d1
	and.w	#0x3c,%d1
	move.l	0(%a2,%d1.w),%d1		/* (wrb's) */
	beq.s	1f
	move.l	%d1,%a0
	move.l	%a6,%d1
	move.b	%d5,0(%a0,%d0.w)
	rts
1:	move.l	%a6,%d1
	cmp.w	#0xff80,%d0			/* (HRAM: there straight) */
	bcs.s	3f
	cmp.w	#0xffff,%d0
	beq.s	2f
	move.l	304(%a4),%a0
	move.b	%d5,0(%a0,%d0.w)
	rts
3:	cmp.w	#0xff10,%d0			/* (the sound's, FF10-FF3F: kept, nothing
						 * else -- games write them all the time) */
	bcs.s	4f
	cmp.w	#0xff40,%d0
	bcc.s	2f
	move.l	312(%a4),%a0
	move.b	%d5,0(%a0,%d0.w)
	rts
/* (gbjit.c's writes to a known address that's C's: straight here) */
	.globl	gb_jit_wr_c
gb_jit_wr_c:
2:
	move.l	%d7,12(%a4)
	movem.l	%d0-%d1/%d5/%a1,-(%sp)
	moveq	#0,%d1
	move.b	%d5,%d1
	move.l	%d1,-(%sp)
	moveq	#0,%d1
	move.w	%d0,%d1
	move.l	%d1,-(%sp)
	move.l	%a4,-(%sp)
	move.l	168(%a4),%a0
	jsr	(%a0)				/* gb_wr_io(g, a, v) */
	lea	12(%sp),%sp
	movem.l	(%sp)+,%d0-%d1/%d5/%a1
	move.l	12(%a4),%d7
	rts
/* (and its writes to 2000-2FFF: here) */
	.globl	gb_jit_wr_mbc
gb_jit_wr_mbc:
4:	cmp.w	#0x2000,%d0			/* (an MBC5's bank, its low 8 bits, 2000-2FFF:
						 * games switch it ~20 times a frame -- the
						 * same bank again as often as not) */
	bcs.s	2b
	cmp.w	#0x3000,%d0
	bcc.s	2b
	tst.w	328(%a4)			/* (jmask: 0, C's) */
	beq.s	2b
	move.l	%d1,%a6
	move.l	324(%a4),%d1			/* (rom_bank: its bit 8 kept) */
	and.w	#0x100,%d1
	move.b	%d5,%d1
	move.l	%d1,324(%a4)
	and.w	328(%a4),%d1
	cmp.w	156(%a4),%d1			/* (jbank: the one mapped) */
	beq.s	8f
	move.w	%d1,156(%a4)
	lsl.w	#4,%d1				/* (its 4 pages in pagetab: rd and rdb, as
						 * gb_rom_bank sets them) */
	move.l	332(%a4),%a0
	add.w	%d1,%a0
	.irp	i,0,1,2,3
	move.l	(%a0)+,%d1			/* (rdb alone: C reads it too) */
	beq.s	7f
	sub.l	#(4+\i)<<12,%d1
7:	move.l	%d1,192+\i*4(%a4)
	.endr
8:	move.l	%a6,%d1
	rts
