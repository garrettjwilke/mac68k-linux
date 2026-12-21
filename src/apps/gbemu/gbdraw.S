/*
 * gbdraw.S: a line of the Game Boy's background (or window) by hand, for
 * the 68000 (gbcore.c's map_line, there in C for the machine that builds
 * it): 20 tiles' rows -- each from the decoded tiles (gb_t's tdec), the map
 * row's numbers -- shifted by the scroll's fine part, into raw (their color
 * numbers, for the sprites' priority) and through the palette into the
 * picture's row. a5 not touched (-msep-data's).
 *
 * Copyright (C) 2026 the Nugget Linux port. GPL-2.0-or-later.
 */
	.text
	.even

/*
 * void gb_map_line(uint16_t *raw, uint8_t *dst, const uint8_t *maprow,
 *                  const uint16_t *tdec_row, int x0, int xorv, const uint8_t *pal)
 *   maprow: the map's 32 tile numbers for the line's row; tdec_row: the
 *   decoded tiles' row (tile t's at t * 8 words), the 8800 tiles' already
 *   offset by 128 tiles; xorv: 0x80 for them (t ^ 0x80), else 0. x0: the
 *   line's first pixel (0..255). dst NULL: raw only.
 */
	.globl	gb_map_line
	.type	gb_map_line, @function
gb_map_line:
	movem.l	%d2-%d7/%a2-%a4/%a6,-(%sp)	/* (10: 40 bytes) */
	move.l	44(%sp),%a0			/* raw */
	move.l	48(%sp),%a4			/* dst */
	move.l	52(%sp),%a1			/* maprow */
	move.l	56(%sp),%a2			/* tdec_row */
	move.l	60(%sp),%d1			/* x0 */
	move.l	64(%sp),%d5			/* xorv */
	move.l	68(%sp),%a3			/* pal */
	move.w	%d1,%d2
	lsr.w	#3,%d2				/* (the first tile's column) */
	and.w	#7,%d1
	add.w	%d1,%d1				/* (the fine part: bits, 2 a pixel) */
	moveq	#0,%d0				/* (its upper bytes: 0, for indexing) */
	moveq	#0,%d6
	/* the first tile, into d4's top half */
	move.b	0(%a1,%d2.w),%d0
	eor.b	%d5,%d0
	move.w	%d0,%d3
	lsl.w	#4,%d3
	move.w	0(%a2,%d3.w),%d4
	swap	%d4
	addq.w	#1,%d2
	and.w	#31,%d2
	moveq	#19,%d7
1:	move.b	0(%a1,%d2.w),%d0
	eor.b	%d5,%d0
	move.w	%d0,%d3
	lsl.w	#4,%d3
	move.w	0(%a2,%d3.w),%d4		/* (d4: the last tile, this one) */
	move.l	%d4,%d3
	lsl.l	%d1,%d3
	swap	%d3				/* (8 pixels from the fine part on) */
	move.w	%d3,(%a0)+
	cmp.w	#0,%a4
	beq.s	2f
	move.w	%d3,%d6
	lsr.w	#8,%d6
	move.b	0(%a3,%d6.w),(%a4)+
	and.w	#0xff,%d3
	move.b	0(%a3,%d3.w),(%a4)+
2:	swap	%d4
	addq.w	#1,%d2
	and.w	#31,%d2
	dbra	%d7,1b
	movem.l	(%sp)+,%d2-%d7/%a2-%a4/%a6
	rts

/*
 * void gb_map_line_scr(uint8_t *top, const uint8_t *maprow,
 *                      const uint32_t *stile_row, int x0, int xorv, int stride)
 *   the background's line straight onto the screen: each tile row's screen
 *   words (gb_t's stile: its top row's 16 bits, then its bottom's -- tile
 *   t's at t * 32 bytes), shifted by the scroll's fine part; top: the
 *   line's top screen row, its bottom one stride after. The 8800 tiles'
 *   row already offset by 128 tiles, xorv 0x80 for them.
 */
	.globl	gb_map_line_scr
	.type	gb_map_line_scr, @function
gb_map_line_scr:
	movem.l	%d2-%d7/%a2-%a3,-(%sp)		/* (8: 32 bytes) */
	move.l	36(%sp),%a0			/* top */
	move.l	40(%sp),%a1			/* maprow */
	move.l	44(%sp),%a2			/* stile_row */
	move.l	48(%sp),%d1			/* x0 */
	move.l	52(%sp),%d5			/* xorv */
	move.l	56(%sp),%a3			/* stride */
	lea	0(%a0,%a3.l),%a3		/* (the bottom row) */
	move.w	%d1,%d2
	lsr.w	#3,%d2
	and.w	#0xff,%d2
	and.w	#7,%d1
	add.w	%d1,%d1				/* (the fine part, in screen bits: 2 a pixel) */
	moveq	#0,%d0
	moveq	#19,%d7
	tst.w	%d1
	bne.s	5f
	/* no fine part: each tile's words, as they are */
1:	move.b	0(%a1,%d2.w),%d0
	eor.b	%d5,%d0
	move.w	%d0,%d3
	lsl.w	#5,%d3
	move.l	0(%a2,%d3.w),%d3
	move.w	%d3,(%a3)+
	swap	%d3
	move.w	%d3,(%a0)+
	addq.w	#1,%d2
	and.w	#31,%d2
	dbra	%d7,1b
	bra.s	9f
	/* a fine part: two windows of 32 bits, top (d4) and bottom (d6) */
5:	move.b	0(%a1,%d2.w),%d0
	eor.b	%d5,%d0
	move.w	%d0,%d3
	lsl.w	#5,%d3
	move.l	0(%a2,%d3.w),%d3
	move.w	%d3,%d6
	swap	%d6
	swap	%d3
	move.w	%d3,%d4
	swap	%d4
	addq.w	#1,%d2
	and.w	#31,%d2
6:	move.b	0(%a1,%d2.w),%d0
	eor.b	%d5,%d0
	move.w	%d0,%d3
	lsl.w	#5,%d3
	move.l	0(%a2,%d3.w),%d3
	move.w	%d3,%d6				/* (bottom: the last tile's, this one's) */
	swap	%d3
	move.w	%d3,%d4				/* (top) */
	move.l	%d4,%d3
	lsl.l	%d1,%d3
	swap	%d3
	move.w	%d3,(%a0)+
	move.l	%d6,%d3
	lsl.l	%d1,%d3
	swap	%d3
	move.w	%d3,(%a3)+
	swap	%d4
	swap	%d6
	addq.w	#1,%d2
	and.w	#31,%d2
	dbra	%d7,6b
9:	movem.l	(%sp)+,%d2-%d7/%a2-%a3
	rts

/*
 * void gb_map_line_scr1(uint8_t *dst, const uint8_t *maprow,
 *                       const uint8_t *stile_byte, int x0, int xorv)
 *   the same at scale 1: each tile row's screen byte (one of its stile's
 *   four, the dither's: tile t's at t * 32 bytes), shifted by the fine part
 */
	.globl	gb_map_line_scr1
	.type	gb_map_line_scr1, @function
gb_map_line_scr1:
	movem.l	%d2-%d5/%d7/%a2,-(%sp)		/* (6: 24 bytes) */
	move.l	28(%sp),%a0			/* dst */
	move.l	32(%sp),%a1			/* maprow */
	move.l	36(%sp),%a2			/* stile_byte */
	move.l	40(%sp),%d1			/* x0 */
	move.l	44(%sp),%d5			/* xorv */
	move.w	%d1,%d2
	lsr.w	#3,%d2
	and.w	#31,%d2
	and.w	#7,%d1
	moveq	#0,%d0
	moveq	#19,%d7
	tst.w	%d1
	bne.s	5f
1:	move.b	0(%a1,%d2.w),%d0
	eor.b	%d5,%d0
	move.w	%d0,%d3
	lsl.w	#5,%d3
	move.b	0(%a2,%d3.w),(%a0)+
	addq.w	#1,%d2
	and.w	#31,%d2
	dbra	%d7,1b
	bra.s	9f
	/* a fine part: the last tile's byte and this one's, a window of 16 */
5:	move.b	0(%a1,%d2.w),%d0
	eor.b	%d5,%d0
	move.w	%d0,%d3
	lsl.w	#5,%d3
	moveq	#0,%d4
	move.b	0(%a2,%d3.w),%d4
	addq.w	#1,%d2
	and.w	#31,%d2
6:	move.b	0(%a1,%d2.w),%d0
	eor.b	%d5,%d0
	move.w	%d0,%d3
	lsl.w	#5,%d3
	lsl.w	#8,%d4
	move.b	0(%a2,%d3.w),%d4
	move.w	%d4,%d3
	lsl.w	%d1,%d3
	lsr.w	#8,%d3
	move.b	%d3,(%a0)+
	addq.w	#1,%d2
	and.w	#31,%d2
	dbra	%d7,6b
9:	movem.l	(%sp)+,%d2-%d5/%d7/%a2
	rts
