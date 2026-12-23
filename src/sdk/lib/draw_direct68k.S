/*
 * draw_direct68k.S: hand-tuned 68000 / 68020 direct framebuffer primitives
 * for Nugget Linux SDK (NUG_DIRECT windows writing straight into /dev/fb0).
 *
 * Conventions:
 * - Only %d0/%d1/%a0/%a1 are scratch; %a5 (-msep-data) is never touched.
 * - Branches use local labels only (uClinux flat loader relocation rule).
 * - Safe on stock 68000 (no unaligned word/long accesses); uses #ifdef __mc68020__
 *   fast paths for 68020/Radius builds.
 */
	.text

/* =========================================================================
 * void mono6x13_cells_asm(unsigned char *dst, long stride,
 *                         const unsigned char *font, const char *s,
 *                         long n, long bitoff, long inv)
 *
 * Single-pass 6x13 monospace cell renderer into /dev/fb0 for NUG_CELLS
 * (inv == 0) and NUG_CELLS_INVERSE (inv != 0). Writes both background and
 * foreground bits in one pass (no prior scr_fill needed).
 *
 * dst    = scr + sy * stride + (sx >> 3)
 * bitoff = sx & 7 (0..7)
 * ========================================================================= */
	.even
	.globl	mono6x13_cells_asm
	.type	mono6x13_cells_asm, @function
mono6x13_cells_asm:
	/* Save d2-d7/a2-a4/a6 (10 regs = 40 bytes; args start at 44(%sp)) */
	movem.l	%d2-%d7/%a2-%a4/%a6,-(%sp)
	move.l	44(%sp),%a0		/* dst */
	move.l	48(%sp),%a6		/* stride */
	move.l	52(%sp),%a2		/* font */
	move.l	56(%sp),%a3		/* s */
	move.l	60(%sp),%d6		/* n */
	move.l	64(%sp),%d5		/* bitoff (0..7) */
	move.l	68(%sp),%d7		/* inv */
	tst.l	%d6
	jle	.Lm_done
	tst.l	%d7
	sne	%d7
	and.w	#0xfc,%d7		/* d7.b = 0xfc if inv else 0x00 */

	/* Fast path: byte-aligned 4-cell groups (4 * 6 = 24 bits = 3 exact bytes) */
	tst.l	%d5
	jne	.Lm_gen
.Lm_grp4:
	cmp.l	#4,%d6
	jlt	.Lm_gen
	sub.w	#16,%sp
	move.l	%sp,%a4
	moveq	#3,%d4
.Lm_g4_lookup:
	moveq	#0,%d0
	move.b	(%a3)+,%d0
	sub.w	#32,%d0
	cmp.w	#95,%d0
	jcs	.Lm_g4_ok
	moveq	#0,%d0
.Lm_g4_ok:
	/* d0 = d0 * 13 = (d0 << 3) + (d0 << 2) + d0 */
	move.w	%d0,%d1
	lsl.w	#2,%d1
	add.w	%d0,%d1
	lsl.w	#3,%d0
	add.w	%d1,%d0
	lea	(%a2,%d0.w),%a1
	move.l	%a1,(%a4)+
	dbra	%d4,.Lm_g4_lookup

	/* Save dst, font, s; load 4 glyph pointers into a1..a4 */
	move.l	%a0,-(%sp)		/* 0(sp) = dst */
	move.l	%a2,-(%sp)		/* 4(sp) = font */
	move.l	%a3,-(%sp)		/* 8(sp) = s */
	move.l	12(%sp),%a1		/* g0 */
	move.l	16(%sp),%a2		/* g1 */
	move.l	20(%sp),%a3		/* g2 */
	move.l	24(%sp),%a4		/* g3 */

	moveq	#12,%d4			/* 13 scanlines */
.Lm_g4_row:
	move.b	(%a1)+,%d0		/* g0 (top 6 bits) */
	move.b	(%a2)+,%d1		/* g1 */
	move.b	(%a3)+,%d2		/* g2 */
	move.b	(%a4)+,%d3		/* g3 */
	eor.b	%d7,%d0
	eor.b	%d7,%d1
	eor.b	%d7,%d2
	eor.b	%d7,%d3
	move.b	%d1,%d5
	lsr.b	#6,%d5
	or.b	%d0,%d5
	move.b	%d5,(%a0)		/* byte 0 = g0 | (g1 >> 6) */
	lsl.b	#2,%d1
	move.b	%d2,%d5
	lsr.b	#4,%d5
	or.b	%d1,%d5
	move.b	%d5,1(%a0)		/* byte 1 = (g1 << 2) | (g2 >> 4) */
	lsl.b	#4,%d2
	lsr.b	#2,%d3
	or.b	%d2,%d3
	move.b	%d3,2(%a0)		/* byte 2 = (g2 << 4) | (g3 >> 2) */
	add.l	%a6,%a0
	dbra	%d4,.Lm_g4_row

	move.l	(%sp)+,%a3		/* restore s */
	move.l	(%sp)+,%a2		/* restore font */
	move.l	(%sp)+,%a0		/* restore dst */
	add.w	#16,%sp
	addq.l	#3,%a0			/* dst += 3 bytes */
	subq.l	#4,%d6			/* n -= 4 */
	moveq	#0,%d5			/* restore bitoff = 0 */
	jra	.Lm_grp4

	/* General path: arbitrary bitoff (0..7) and any n >= 1 */
.Lm_gen:
	tst.l	%d6
	jle	.Lm_done
	/* Compute m0_keep = (u8)(0xff << (8 - bitoff)) and store in high word of d7 */
	moveq	#8,%d1
	sub.w	%d5,%d1
	moveq	#-1,%d0
	lsl.b	%d1,%d0			/* 0x00 when bitoff==0, 0x80..0xfe for 1..7 */
	and.w	#0xff,%d0
	swap	%d0
	move.w	%d7,%d0
	move.l	%d0,%d7			/* d7.low = inv mask (0/0xfc), d7.high = m0_keep */

	/* Stack slot 0(%sp) = current scanline r (0..12) */
	clr.w	-(%sp)
	subq.w	#1,%d6			/* d6 = n - 1 for dbra */

.Lm_gen_row:
	move.l	%a0,%a1			/* row dst */
	move.l	%a3,%a4			/* s */
	moveq	#0,%d0			/* acc */
	move.w	%d5,%d1			/* nb = bitoff */
	jeq	.Lm_gen_ch_start
	/* Pre-seed top bitoff bits from first destination byte */
	move.l	%d7,%d2
	swap	%d2			/* d2.b = m0_keep */
	and.b	(%a1),%d2
	moveq	#0,%d0
	move.b	%d2,%d0
	swap	%d0
	lsl.l	#8,%d0			/* bits 31..24 */
.Lm_gen_ch_start:
	move.w	%d6,%d3			/* char counter = n - 1 */
.Lm_gen_ch:
	moveq	#0,%d2
	move.b	(%a4)+,%d2
	sub.w	#32,%d2
	cmp.w	#95,%d2
	jcs	.Lm_gen_ok
	moveq	#0,%d2
.Lm_gen_ok:
	/* d2 = d2 * 13 + r */
	move.w	%d2,%d4
	lsl.w	#2,%d4
	add.w	%d2,%d4
	lsl.w	#3,%d2
	add.w	%d4,%d2
	add.w	(%sp),%d2
	moveq	#0,%d4
	move.b	(%a2,%d2.w),%d4
	eor.b	%d7,%d4			/* apply inv (0x00 or 0xfc) */
	swap	%d4
	lsl.l	#8,%d4			/* 6-bit glyph in bits 31..26 */
	lsr.l	%d1,%d4
	or.l	%d4,%d0
	addq.w	#6,%d1
	cmp.w	#8,%d1
	jlt	.Lm_gen_next
	rol.l	#8,%d0
	move.b	%d0,(%a1)+
	clr.b	%d0
	subq.w	#8,%d1
.Lm_gen_next:
	dbra	%d3,.Lm_gen_ch

	/* Flush trailing 1..7 bits if nb > 0 */
	tst.w	%d1
	jeq	.Lm_gen_row_next
	rol.l	#8,%d0			/* leftover bits in bits 7..(8-nb) of d0.b */
	move.w	#0xff,%d2
	lsr.b	%d1,%d2			/* keep_mask = 0xff >> nb */
	and.b	(%a1),%d2
	or.b	%d0,%d2
	move.b	%d2,(%a1)

.Lm_gen_row_next:
	add.l	%a6,%a0
	addq.w	#1,(%sp)
	cmp.w	#13,(%sp)
	jlt	.Lm_gen_row
	addq.w	#2,%sp

.Lm_done:
	movem.l	(%sp)+,%d2-%d7/%a2-%a4/%a6
	rts
	.size	mono6x13_cells_asm, . - mono6x13_cells_asm

/* =========================================================================
 * void blit_1bpp_shift_asm(unsigned char *dst, long dstride,
 *                          const unsigned short *src, long sstride_w,
 *                          long w, long h, long bitoff)
 *
 * Fast NUG_COPY 1-bit bitmap blitter to /dev/fb0 for arbitrary bitoff (0..7).
 * dst       = scr + sy * dstride + (sx >> 3)
 * sstride_w = source stride in 16-bit words
 * ========================================================================= */
	.even
	.globl	blit_1bpp_shift_asm
	.type	blit_1bpp_shift_asm, @function
blit_1bpp_shift_asm:
	/* Save d2-d7/a2-a4/a6 (10 regs = 40 bytes; args at 44(%sp)..68(%sp)) */
	movem.l	%d2-%d7/%a2-%a4/%a6,-(%sp)
	move.l	44(%sp),%a0		/* dst */
	move.l	48(%sp),%a6		/* dstride (bytes) */
	move.l	52(%sp),%a2		/* src (u16*) */
	move.l	56(%sp),%a3		/* sstride_w (words) */
	add.l	%a3,%a3			/* sstride_b = sstride_w * 2 (bytes) */
	move.l	60(%sp),%d6		/* w (pixels) */
	move.l	64(%sp),%d7		/* h (rows) */
	move.l	68(%sp),%d5		/* bitoff (0..7) */
	tst.l	%d6
	jle	.Lb_done
	tst.l	%d7
	jle	.Lb_done

	/* Precompute m0_keep = (u8)(0xff << (8 - bitoff)) in d4.b */
	moveq	#8,%d1
	sub.w	%d5,%d1
	moveq	#-1,%d4
	lsl.b	%d1,%d4
	and.w	#0xff,%d4		/* d4 = m0_keep */

	/* Precompute full_words = w >> 4, rem_bits = w & 15, rem_mask */
	move.l	%d6,%d3
	lsr.l	#4,%d3			/* full_words */
	and.w	#15,%d6			/* rem_bits (0..15) */
	/* Store full_words (word) and rem_mask (word) on stack:
	 * 0(%sp) = full_words, 2(%sp) = rem_mask */
	moveq	#16,%d0
	sub.w	%d6,%d0			/* 16 - rem_bits */
	move.w	#0xffff,%d1
	lsl.w	%d0,%d1			/* rem_mask (0 when rem_bits == 0) */
	move.w	%d1,-(%sp)		/* 2(sp) after next push */
	move.w	%d3,-(%sp)		/* 0(sp) = full_words */

	subq.l	#1,%d7			/* h - 1 for dbra */
.Lb_row:
	move.l	%a0,%a1			/* row dst */
	move.l	%a2,%a4			/* row src */
	moveq	#0,%d0			/* acc */
	move.w	%d5,%d1			/* nb = bitoff */
	jeq	.Lb_words
	move.b	(%a1),%d0
	and.b	%d4,%d0
	swap	%d0
	lsl.l	#8,%d0

.Lb_words:
	move.w	(%sp),%d3		/* full_words */
	jra	.Lb_w_chk
.Lb_w_lp:
	moveq	#0,%d2
	move.w	(%a4)+,%d2
	swap	%d2			/* 16 source bits in bits 31..16 */
	lsr.l	%d1,%d2
	or.l	%d2,%d0
#ifdef __mc68020__
	swap	%d0
	move.w	%d0,(%a1)+		/* 68020: emit 16 bits in one unaligned write */
	clr.w	%d0
#else
	rol.l	#8,%d0
	move.b	%d0,(%a1)+
	clr.b	%d0
	rol.l	#8,%d0
	move.b	%d0,(%a1)+
	clr.b	%d0
#endif
	/* nb was 0..7, +16 -16 leaves nb unchanged! */
.Lb_w_chk:
	dbra	%d3,.Lb_w_lp

	/* Trailing 1..15 pixels */
	tst.w	%d6
	jeq	.Lb_tail
	moveq	#0,%d2
	move.w	(%a4),%d2
	and.w	2(%sp),%d2		/* mask off unused low bits */
	swap	%d2
	lsr.l	%d1,%d2
	or.l	%d2,%d0
	add.w	%d6,%d1
.Lb_flush8:
	cmp.w	#8,%d1
	jlt	.Lb_tail
	rol.l	#8,%d0
	move.b	%d0,(%a1)+
	clr.b	%d0
	subq.w	#8,%d1
	jra	.Lb_flush8

.Lb_tail:
	tst.w	%d1
	jeq	.Lb_next_row
	rol.l	#8,%d0
	move.w	#0xff,%d2
	lsr.b	%d1,%d2			/* keep_mask = 0xff >> nb */
	and.b	(%a1),%d2
	or.b	%d0,%d2
	move.b	%d2,(%a1)

.Lb_next_row:
	add.l	%a6,%a0
	add.l	%a3,%a2
	dbra	%d7,.Lb_row
	addq.w	#4,%sp

.Lb_done:
	movem.l	(%sp)+,%d2-%d7/%a2-%a4/%a6
	rts
	.size	blit_1bpp_shift_asm, . - blit_1bpp_shift_asm

/* =========================================================================
 * void scroll_fb_rect_asm(unsigned char *fb, long stride,
 *                         long b0, long b1, long m0, long m1,
 *                         long r0, long r1, long dy)
 *
 * Vertical framebuffer scroll of rows [r0, r1) by dy pixels (dy != 0) inside
 * byte columns [b0, b1] inclusive, with left mask m0 and right mask m1.
 * Supports arbitrary pixel left/right boundaries with fast long-word interior.
 * ========================================================================= */
	.even
	.globl	scroll_fb_rect_asm
	.type	scroll_fb_rect_asm, @function
scroll_fb_rect_asm:
	/* Save d2-d7/a2-a4/a6 (10 regs = 40 bytes; args at 44(%sp)..76(%sp)) */
	movem.l	%d2-%d7/%a2-%a4/%a6,-(%sp)
	move.l	44(%sp),%a2		/* fb */
	move.l	48(%sp),%a6		/* stride */
	move.l	52(%sp),%d2		/* b0 */
	move.l	56(%sp),%d3		/* b1 */
	move.l	60(%sp),%d4		/* m0 */
	move.l	64(%sp),%d5		/* m1 */
	move.l	68(%sp),%d0		/* r0 */
	move.l	72(%sp),%d1		/* r1 */
	move.l	76(%sp),%d7		/* dy */

	/* Compute row count, starting dst row, src row, and row step */
	tst.l	%d7
	jeq	.Ls_done
	jgt	.Ls_down

	/* dy < 0 (scroll up): copy r from r0 .. (r1 + dy - 1), src = r - dy */
	move.l	%d1,%d6
	add.l	%d7,%d6			/* r1 + dy */
	sub.l	%d0,%d6			/* nrows = r1 + dy - r0 */
	jle	.Ls_done
	/* dst_row0 = fb + r0 * stride + b0; src_row0 = fb + (r0 - dy) * stride + b0 */
	move.l	%a6,%a3			/* step = +stride */
	move.l	%d0,%a0			/* save r0 */
	move.l	%d0,%d1
	sub.l	%d7,%d1			/* r0 - dy */
	jra	.Ls_setup

.Ls_down:
	/* dy > 0 (scroll down): copy r from (r1 - 1) down to (r0 + dy), src = r - dy */
	move.l	%d1,%d6
	sub.l	%d0,%d6
	sub.l	%d7,%d6			/* nrows = r1 - r0 - dy */
	jle	.Ls_done
	move.l	%a6,%d0
	neg.l	%d0
	move.l	%d0,%a3			/* step = -stride */
	subq.l	#1,%d1			/* dst_r = r1 - 1 */
	move.l	%d1,%a0
	sub.l	%d7,%d1			/* src_r = r1 - 1 - dy */

.Ls_setup:
	/* a0 = dst_r, d1 = src_r, a6 = stride (fits in 16-bit), a2 = fb, d2 = b0 */
	move.l	%a0,%d0
	move.w	%a6,%d7
	mulu.w	%d7,%d0			/* dst_r * stride */
	add.l	%d2,%d0
	lea	(%a2,%d0.l),%a0		/* dst pointer */

	mulu.w	%d7,%d1			/* src_r * stride */
	add.l	%d2,%d1
	lea	(%a2,%d1.l),%a1		/* src pointer */

	/* Single-byte column case: b0 == b1 */
	cmp.l	%d2,%d3
	jne	.Ls_multi
	and.w	%d5,%d4			/* combined mask m0 & m1 */
	move.w	%d4,%d5
	not.b	%d5			/* ~mask */
	subq.l	#1,%d6
.Ls_1b_lp:
	move.b	(%a0),%d0
	and.b	%d5,%d0
	move.b	(%a1),%d1
	and.b	%d4,%d1
	or.b	%d1,%d0
	move.b	%d0,(%a0)
	add.l	%a3,%a0
	add.l	%a3,%a1
	dbra	%d6,.Ls_1b_lp
	jra	.Ls_done

.Ls_multi:
	/* mid_bytes = b1 - b0 - 1 (in d3) */
	sub.l	%d2,%d3
	subq.l	#1,%d3
	/* Precompute ~m0 in high word of d4, ~m1 in high word of d5 */
	move.w	%d4,%d0
	not.b	%d0
	and.w	#0xff,%d0
	swap	%d0
	move.w	%d4,%d0
	move.l	%d0,%d4			/* d4.low = m0, d4.high = ~m0 */

	move.w	%d5,%d0
	not.b	%d0
	and.w	#0xff,%d0
	swap	%d0
	move.w	%d5,%d0
	move.l	%d0,%d5			/* d5.low = m1, d5.high = ~m1 */

	subq.l	#1,%d6			/* nrows - 1 for dbra */
.Ls_row:
	move.l	%a0,%a2			/* row dst */
	move.l	%a1,%a4			/* row src */

	/* Left edge byte */
	cmp.b	#0xff,%d4
	jeq	.Ls_left_full
	move.l	%d4,%d0
	swap	%d0			/* ~m0 */
	and.b	(%a2),%d0
	move.b	(%a4)+,%d1
	and.b	%d4,%d1
	or.b	%d1,%d0
	move.b	%d0,(%a2)+
	jra	.Ls_mid
.Ls_left_full:
	move.b	(%a4)+,(%a2)+

.Ls_mid:
	move.l	%d3,%d7			/* mid_bytes */
	jle	.Ls_right
	/* Both a2 and a4 have identical parity (stride is even) */
	move.l	%a2,%d0
	btst	#0,%d0
	jeq	.Ls_mid_even
	move.b	(%a4)+,(%a2)+
	subq.l	#1,%d7
	jeq	.Ls_right
.Ls_mid_even:
	move.l	%d7,%d0
	lsr.l	#4,%d0			/* 16 bytes per iteration */
	jra	.Ls_m16_chk
.Ls_m16_lp:
	move.l	(%a4)+,(%a2)+
	move.l	(%a4)+,(%a2)+
	move.l	(%a4)+,(%a2)+
	move.l	(%a4)+,(%a2)+
.Ls_m16_chk:
	dbra	%d0,.Ls_m16_lp
	move.w	%d7,%d0
	lsr.w	#2,%d0
	and.w	#3,%d0
	jra	.Ls_m4_chk
.Ls_m4_lp:
	move.l	(%a4)+,(%a2)+
.Ls_m4_chk:
	dbra	%d0,.Ls_m4_lp
	btst	#1,%d7
	jeq	.Ls_m1
	move.w	(%a4)+,(%a2)+
.Ls_m1:
	btst	#0,%d7
	jeq	.Ls_right
	move.b	(%a4)+,(%a2)+

.Ls_right:
	cmp.b	#0xff,%d5
	jeq	.Ls_right_full
	move.l	%d5,%d0
	swap	%d0			/* ~m1 */
	and.b	(%a2),%d0
	move.b	(%a4),%d1
	and.b	%d5,%d1
	or.b	%d1,%d0
	move.b	%d0,(%a2)
	jra	.Ls_next
.Ls_right_full:
	move.b	(%a4),(%a2)

.Ls_next:
	add.l	%a3,%a0
	add.l	%a3,%a1
	dbra	%d6,.Ls_row

.Ls_done:
	movem.l	(%sp)+,%d2-%d7/%a2-%a4/%a6
	rts
	.size	scroll_fb_rect_asm, . - scroll_fb_rect_asm

	.section .note.GNU-stack,"",@progbits
