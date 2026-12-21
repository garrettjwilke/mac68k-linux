/*
 * The desktop's innermost drawing, by hand for the 68000 (Nugget Linux):
 * a fill's rows and a line of text's scanline. nugdesk.c works out what
 * doesn't change from row to row (the clip, the masks, the pattern's
 * eight rows, the glyphs and their widths) once, and these do the rows.
 * Only the registers saved here are touched (not a5: -msep-data's).
 * FN(x): lisa/test/drawtest.S builds them as ux..., to check them against
 * the C they replaced.
 */
#ifndef FN
#define FN(x) x
#endif

	.text

/*
 * void fill_rows(u8 *p, long stride, long h, long longs, long m0, long m1,
 *		  const u32 *tab, long how)
 * p: the first row's first byte; each row: its first byte under mask m0,
 * then the middle (flags in how's high bits: 0x100 a byte first, longs
 * longs, 0x200 a word, 0x400 a byte), then, with 0x800, the last byte under
 * m1. The row's byte from tab[i & 7] (i from 0), a long of four of it.
 * how & 3: 0 put (copy), 1 invert (tab's bytes 0xff), 2 dim (tab: the
 * pattern's complement, the bits to keep). The middle's layout is the
 * same each row: stride even.
 */
	.macro	ROWS op
1:	move.l	(%a2,%d2.w),%d0		/* the row's byte, in each of a long's */
	addq.w	#4,%d2
	and.w	#28,%d2
	move.l	%a0,%a1
	.ifc	\op,put
	move.b	%d4,%d1			/* the first byte: (b & ~m0) | (v & m0) */
	not.b	%d1
	and.b	%d1,(%a1)
	move.b	%d0,%d1
	and.b	%d4,%d1
	or.b	%d1,(%a1)+
	.endif
	.ifc	\op,inv
	eor.b	%d4,(%a1)+
	.endif
	.ifc	\op,dim
	move.b	%d4,%d1			/* b & (keep | ~m0) */
	not.b	%d1
	or.b	%d0,%d1
	and.b	%d1,(%a1)+
	.endif
	btst	#8,%d7
	jeq	2f
	.ifc	\op,put
	move.b	%d0,(%a1)+
	.endif
	.ifc	\op,inv
	eor.b	%d0,(%a1)+
	.endif
	.ifc	\op,dim
	and.b	%d0,(%a1)+
	.endif
2:	move.w	%d5,%d1
#ifdef __mc68020__
	lsr.w	#2,%d1
	jra	40f
30:
	.ifc	\op,put
	move.l	%d0,(%a1)+
	move.l	%d0,(%a1)+
	move.l	%d0,(%a1)+
	move.l	%d0,(%a1)+
	.endif
	.ifc	\op,inv
	eor.l	%d0,(%a1)+
	eor.l	%d0,(%a1)+
	eor.l	%d0,(%a1)+
	eor.l	%d0,(%a1)+
	.endif
	.ifc	\op,dim
	and.l	%d0,(%a1)+
	and.l	%d0,(%a1)+
	and.l	%d0,(%a1)+
	and.l	%d0,(%a1)+
	.endif
40:	dbra	%d1,30b
	move.w	%d5,%d1
	and.w	#3,%d1
#endif
	jra	4f
3:
	.ifc	\op,put
	move.l	%d0,(%a1)+
	.endif
	.ifc	\op,inv
	eor.l	%d0,(%a1)+
	.endif
	.ifc	\op,dim
	and.l	%d0,(%a1)+
	.endif
4:	dbra	%d1,3b
	btst	#9,%d7
	jeq	5f
	.ifc	\op,put
	move.w	%d0,(%a1)+
	.endif
	.ifc	\op,inv
	eor.w	%d0,(%a1)+
	.endif
	.ifc	\op,dim
	and.w	%d0,(%a1)+
	.endif
5:	btst	#10,%d7
	jeq	6f
	.ifc	\op,put
	move.b	%d0,(%a1)+
	.endif
	.ifc	\op,inv
	eor.b	%d0,(%a1)+
	.endif
	.ifc	\op,dim
	and.b	%d0,(%a1)+
	.endif
6:	btst	#11,%d7
	jeq	7f
	.ifc	\op,put
	move.b	%d3,%d1			/* the last byte, under m1 */
	not.b	%d1
	and.b	%d1,(%a1)
	move.b	%d0,%d1
	and.b	%d3,%d1
	or.b	%d1,(%a1)
	.endif
	.ifc	\op,inv
	eor.b	%d3,(%a1)
	.endif
	.ifc	\op,dim
	move.b	%d3,%d1
	not.b	%d1
	or.b	%d0,%d1
	and.b	%d1,(%a1)
	.endif
7:	add.l	%a3,%a0
	subq.l	#1,%d6
	jne	1b
	.endm

	.globl	FN(fill_rows)
	.type	FN(fill_rows), @function
FN(fill_rows):
	movem.l	%d2-%d7/%a2-%a3,-(%sp)	/* (the arguments now from 36(sp)) */
	move.l	36(%sp),%a0
	move.l	40(%sp),%a3		/* stride */
	move.l	44(%sp),%d6		/* h */
	move.l	48(%sp),%d5		/* longs */
	move.l	52(%sp),%d4		/* m0 */
	move.l	56(%sp),%d3		/* m1 */
	move.l	60(%sp),%a2		/* tab */
	move.l	64(%sp),%d7		/* how */
	moveq	#0,%d2			/* (the row: tab's index) */
	tst.l	%d6
	jle	9f
	move.w	%d7,%d1
	and.w	#3,%d1
	jeq	10f
	subq.w	#1,%d1
	jeq	11f
	ROWS	dim
	jra	9f
10:	ROWS	put
	jra	9f
11:	ROWS	inv
9:	movem.l	(%sp)+,%d2-%d7/%a2-%a3
	rts
	.size	FN(fill_rows), . - FN(fill_rows)

/*
 * void text_row(u8 *row, const u16 *const *gp, const u8 *wid, long n,
 *		 long nb, long r2, long white)
 * One scanline of n glyphs: glyph k's row from gp[k] (a u16 at byte offset
 * r2), its advance wid[k]; gathered from bit nb of row's first byte on and
 * put a byte at a time, set (black) or, white, cleared -- only the glyphs'
 * own pixels. Then what's left of the last (past its advance), up to 3
 * bytes. As nugdesk.c's text_n did it in C.
 */
	.macro	GLYPHS emit
1:	move.l	(%a1)+,%a3		/* the glyph's row, << 16, >> nb */
	moveq	#0,%d2
	move.w	(%a3,%d4.l),%d2
	swap	%d2
	lsr.l	%d1,%d2
	or.l	%d2,%d0
	moveq	#0,%d2
	move.b	(%a2)+,%d2
	add.w	%d2,%d1
#ifdef __mc68020__
	cmp.w	#16,%d1
	jlt	20f
	swap	%d0			/* 68020: emit 16-bit word in one unaligned write */
	.ifc	\emit,set
	or.w	%d0,(%a0)+
	.else
	move.w	%d0,%d2
	not.w	%d2
	and.w	%d2,(%a0)+
	.endif
	clr.w	%d0
	sub.w	#16,%d1
20:
#endif
	cmp.w	#8,%d1
	jlt	3f
2:	rol.l	#8,%d0			/* a whole byte: put */
	.ifc	\emit,set
	or.b	%d0,(%a0)+
	.else
	move.b	%d0,%d2
	not.b	%d2
	and.b	%d2,(%a0)+
	.endif
	clr.b	%d0
	subq.w	#8,%d1
	cmp.w	#8,%d1
	jge	2b
3:	subq.l	#1,%d3
	jne	1b
	moveq	#2,%d3			/* what's left: up to 3 bytes */
4:	tst.l	%d0
	jeq	5f
	rol.l	#8,%d0
	.ifc	\emit,set
	or.b	%d0,(%a0)+
	.else
	move.b	%d0,%d2
	not.b	%d2
	and.b	%d2,(%a0)+
	.endif
	clr.b	%d0
	dbra	%d3,4b
5:
	.endm

	.globl	FN(text_row)
	.type	FN(text_row), @function
FN(text_row):
	movem.l	%d2-%d5/%a2-%a3,-(%sp)	/* (the arguments now from 28(sp)) */
	move.l	28(%sp),%a0
	move.l	32(%sp),%a1
	move.l	36(%sp),%a2
	move.l	40(%sp),%d3		/* n */
	move.l	44(%sp),%d1		/* nb */
	move.l	48(%sp),%d4		/* r2 */
	move.l	52(%sp),%d5		/* white */
	moveq	#0,%d0			/* acc */
	tst.l	%d3
	jle	9f
	tst.l	%d5
	jne	8f
	GLYPHS	set
	jra	9f
8:	GLYPHS	clear
9:	movem.l	(%sp)+,%d2-%d5/%a2-%a3
	rts
	.size	FN(text_row), . - FN(text_row)

	.section .note.GNU-stack,"",@progbits	/* (no executable stack: the linker asks) */
