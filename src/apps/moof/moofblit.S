/*
 * moofblit.S: Legend of Moof's drawing (moof.c), by hand for the 68000: a
 * frame's rows onto the screen's picture, and rectangles of it copied.
 * Not a5 touched: -msep-data's.
 *
 *   void lq_rows(unsigned char *d, const unsigned char *v,
 *                const unsigned char *m, long wb, long rows, long stride)
 *     rows of wb bytes: each byte of d, its m bits cleared, v's set
 *     (d's rows stride apart; v's and m's one after another)
 *
 *   void lq_copy(unsigned char *to, const unsigned char *from, long words,
 *                long rows, long tstride, long fstride)
 *     rows of words, from one picture to another (both even; their rows
 *     tstride and fstride apart)
 */
	.text
	.even
	.globl	lq_rows
	.type	lq_rows, @function
lq_rows:
	movem.l	%d2-%d4/%a2,-(%sp)	/* (4: 16 bytes) */
	move.l	20(%sp),%a2		/* d */
	move.l	24(%sp),%a0		/* v */
	move.l	28(%sp),%a1		/* m */
	move.l	32(%sp),%d2		/* wb */
	move.l	36(%sp),%d3		/* rows */
	move.l	40(%sp),%d4		/* stride */
	sub.l	%d2,%d4			/* (from a row's end to the next's start) */
	subq.w	#1,%d2
	jmi	9f
	subq.w	#1,%d3
	jmi	9f
1:	move.w	%d2,%d1
2:	move.b	(%a1)+,%d0
	not.b	%d0
	and.b	%d0,(%a2)
	move.b	(%a0)+,%d0
	or.b	%d0,(%a2)+
	dbra	%d1,2b
	add.l	%d4,%a2
	dbra	%d3,1b
9:	movem.l	(%sp)+,%d2-%d4/%a2
	rts
	.size	lq_rows, . - lq_rows

	.even
	.globl	lq_copy
	.type	lq_copy, @function
lq_copy:
	movem.l	%d2-%d4/%a2,-(%sp)	/* (4: 16 bytes) */
	move.l	20(%sp),%a1		/* to */
	move.l	24(%sp),%a0		/* from */
	move.l	28(%sp),%d2		/* words */
	move.l	32(%sp),%d3		/* rows */
	move.l	36(%sp),%d1		/* to's stride */
	move.l	40(%sp),%d4		/* from's */
	move.l	%d2,%d0
	add.l	%d0,%d0
	sub.l	%d0,%d1			/* (a row's end to the next's start) */
	sub.l	%d0,%d4
	subq.w	#1,%d2
	jmi	9f
	subq.w	#1,%d3
	jmi	9f
1:	move.w	%d2,%d0
2:	move.w	(%a0)+,(%a1)+
	dbra	%d0,2b
	add.l	%d4,%a0
	add.l	%d1,%a1
	dbra	%d3,1b
9:	movem.l	(%sp)+,%d2-%d4/%a2
	rts
	.size	lq_copy, . - lq_copy

.section .note.GNU-stack,"",@progbits	/* (no executable stack: the linker asks) */
