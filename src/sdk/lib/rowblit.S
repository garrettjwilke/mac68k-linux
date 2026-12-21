/*
 * rowblit.S: copies of a picture's rows, for the games that draw in a
 * picture of their own and copy it to the screen (doubles.c, solitaire.c)
 * -- in C each word cost some 60 cycles (its count kept on the stack),
 * here 15 (a long at a time), or 28 where it's masked.
 *
 *   void db_rows(unsigned short *d, long dstride, const unsigned short *s,
 *                long sstride, long words, long rows)
 *     rows of words each, s to d (strides in bytes; d and s even)
 *
 *   void db_tile(unsigned short *d, long dstride, const unsigned short *s,
 *                const unsigned short *nm, long rows)
 *     a kept tile's rows (5 words each, one after another) into d: each
 *     word d = (d & nm[k]) | s (nm: where the tile isn't)
 */
	.text
	.even
	.globl	db_rows
db_rows:
	movem.l	%d2-%d4/%a2-%a3,-(%sp)
	move.l	24(%sp),%a2		/* d */
	move.l	28(%sp),%d2		/* dstride */
	move.l	32(%sp),%a3		/* s */
	move.l	36(%sp),%d3		/* sstride */
	move.l	40(%sp),%d4		/* words */
	move.l	44(%sp),%d1		/* rows */
	subq.l	#1,%d1
	jlt	9f
1:	move.l	%a2,%a1
	move.l	%a3,%a0
	move.l	%d4,%d0
	lsr.l	#1,%d0			/* (longs) */
	jeq	3f
	subq.l	#1,%d0
2:	move.l	(%a0)+,(%a1)+
	dbra	%d0,2b
3:	btst	#0,%d4			/* (a word over) */
	jeq	4f
	move.w	(%a0),(%a1)
4:	add.l	%d2,%a2
	add.l	%d3,%a3
	dbra	%d1,1b
9:	movem.l	(%sp)+,%d2-%d4/%a2-%a3
	rts

	.even
	.globl	db_tile
db_tile:
	movem.l	%d2-%d7/%a2,-(%sp)
	move.l	44(%sp),%a1		/* nm: the five in registers */
	move.w	(%a1)+,%d2
	move.w	(%a1)+,%d3
	move.w	(%a1)+,%d4
	move.w	(%a1)+,%d5
	move.w	(%a1)+,%d6
	move.l	32(%sp),%a1		/* d */
	move.l	36(%sp),%a2		/* dstride, less the row's 10 */
	lea	-10(%a2),%a2
	move.l	40(%sp),%a0		/* s */
	move.l	48(%sp),%d7		/* rows */
	subq.l	#1,%d7
	jlt	9f
1:	move.w	(%a1),%d0
	and.w	%d2,%d0
	or.w	(%a0)+,%d0
	move.w	%d0,(%a1)+
	move.w	(%a1),%d0
	and.w	%d3,%d0
	or.w	(%a0)+,%d0
	move.w	%d0,(%a1)+
	move.w	(%a1),%d0
	and.w	%d4,%d0
	or.w	(%a0)+,%d0
	move.w	%d0,(%a1)+
	move.w	(%a1),%d0
	and.w	%d5,%d0
	or.w	(%a0)+,%d0
	move.w	%d0,(%a1)+
	move.w	(%a1),%d0
	and.w	%d6,%d0
	or.w	(%a0)+,%d0
	move.w	%d0,(%a1)+
	add.l	%a2,%a1
	dbra	%d7,1b
9:	movem.l	(%sp)+,%d2-%d7/%a2
	rts

	.section .note.GNU-stack,"",@progbits	/* (no executable stack: the linker asks) */
