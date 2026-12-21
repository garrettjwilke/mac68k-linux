/*
 * agcopy.S: Super Action Guy's view copy (actionguy.c's view_copy) -- a
 * row of the level's picture onto two of the screen's (its rows drawn
 * twice their height): read once, written twice. 32 bytes at a time with
 * movem (registers saved only then: most runs are short -- a platform, a
 * coin -- and the saving cost more than their copying), then longs two at
 * a time, then a word.
 *
 *   void ag_copy2(unsigned char *d, const unsigned char *s, long n)
 *     n bytes, even (d and s even): to d, and to d + 64 (the next row)
 */
	.text
	.even
	.globl	ag_copy2
ag_copy2:
	move.l	4(%sp),%a1		/* d */
	move.l	8(%sp),%a0		/* s */
	move.l	12(%sp),%d0		/* n */
	moveq	#32,%d1
	cmp.l	%d1,%d0
	jlt	2f
	movem.l	%d2-%d7/%a2,-(%sp)	/* (32 or more: movem) */
1:	movem.l	(%a0)+,%d1-%d7/%a2	/* 8 longs */
	movem.l	%d1-%d7/%a2,(%a1)
	movem.l	%d1-%d7/%a2,64(%a1)
	lea	32(%a1),%a1
	moveq	#32,%d1
	sub.l	%d1,%d0
	cmp.l	%d1,%d0
	jge	1b
	movem.l	(%sp)+,%d2-%d7/%a2
2:	moveq	#8,%d1			/* (two longs at a time) */
	cmp.l	%d1,%d0
	jlt	3f
	move.l	(%a0)+,%d1
	move.l	%d1,64(%a1)
	move.l	%d1,(%a1)+
	move.l	(%a0)+,%d1
	move.l	%d1,64(%a1)
	move.l	%d1,(%a1)+
	subq.l	#8,%d0
	jra	2b
3:	subq.l	#4,%d0			/* (a long) */
	jlt	4f
	move.l	(%a0)+,%d1
	move.l	%d1,64(%a1)
	move.l	%d1,(%a1)+
	jra	3b
4:	addq.l	#4,%d0			/* (a word) */
	jeq	5f
	move.w	(%a0),%d1
	move.w	%d1,(%a1)
	move.w	%d1,64(%a1)
5:	rts

/*
 * The view's rows, a band of them (a tile's rows of the level), from the
 * ring onto the page: each ring row onto two of the screen's, and only
 * where there's something -- its 16 cells (4 bytes each, a 32-pixel tile's
 * width) copied if they have white in them now (nm), made black if the
 * page had white there before (in pm) and hasn't now; nothing else written.
 * A row with 7 cells or more to draw: copied whole with movem (the cells
 * between as the ring has them -- black, as the page has them already;
 * about as quick as six cells one by one).
 *
 *   void ag_rows(u8 *d, const u8 *s, long sb, long n, const u16 *nmr,
 *                long tr, u16 *pm, long all)
 *     d: the page's first row of them (even); s: the ring's row (its rows
 *     RS = 84 bytes: 80 and, again, the first 4 -- a cell's long read
 *     across the end in one); sb: the view's first byte in it (even, under
 *     80); n: row pairs; nmr: each of the tile's 16 rows' cells with white;
 *     tr: the first of those; pm: the page's cells as drawn (n of them,
 *     made nm's); all: every cell drawn
 */
	.even
	.globl	ag_rows
ag_rows:
	movem.l	%d2-%d7/%a2-%a6,-(%sp)	/* (11: 44 bytes) */
	move.l	48(%sp),%a1		/* d */
	move.l	52(%sp),%a0		/* s */
	move.l	56(%sp),%d7		/* sb */
	move.l	60(%sp),%d6		/* n */
	move.l	64(%sp),%a2		/* nmr */
	move.l	68(%sp),%d5		/* tr */
	move.l	72(%sp),%a3		/* pm */
	move.l	76(%sp),%a5		/* all */
	tst.l	%d6
	jle	9f
1:	move.w	%d5,%d0			/* nm: this tile row's cells */
	and.w	#15,%d0
	add.w	%d0,%d0
	move.w	0(%a2,%d0.w),%d3
	move.w	%d3,%d2			/* need: now's, and the page's before */
	or.w	(%a3),%d2
	cmp.w	#0,%a5
	jeq	2f
	moveq	#-1,%d2
2:	move.w	%d3,(%a3)+
	tst.w	%d2
	jeq	8f			/* (sky: nothing) */
	moveq	#0,%d0			/* (its cells to draw: counted) */
	move.b	%d2,%d0
	lea	popc(%pc),%a4
	move.b	0(%a4,%d0.w),%d1
	move.w	%d2,%d0
	lsr.w	#8,%d0
	add.b	0(%a4,%d0.w),%d1
	cmp.b	#7,%d1
	jcs	5f
	/* all of it: the ring's bytes sb to 80, then from 0 -- movem */
	movem.l	%d4-%d7/%a2-%a3,-(%sp)
	move.l	%a1,%a4
	lea	0(%a0,%d7.w),%a6
	moveq	#80,%d1
	sub.w	%d7,%d1			/* (the first part's length) */
	cmp.w	#64,%d1
	jle	3f
	moveq	#64,%d1
3:	move.w	%d1,-(%sp)
	jbsr	20f
	move.w	(%sp)+,%d1
	move.l	%a0,%a6
	neg.w	%d1
	add.w	#64,%d1			/* (what's left, from the ring's start) */
	jbsr	20f
	movem.l	(%sp)+,%d4-%d7/%a2-%a3
	jra	8f
	/* some of it: cell by cell */
5:	move.l	%a1,%a4
	move.w	%d7,%d1
6:	btst	#0,%d2
	jeq	7f
	btst	#0,%d3
	jeq	61f
	move.l	0(%a0,%d1.w),%d0
	jra	62f
61:	moveq	#-1,%d0			/* (black) */
62:	move.l	%d0,(%a4)
	move.l	%d0,64(%a4)
7:	addq.l	#4,%a4
	addq.w	#4,%d1
	cmp.w	#80,%d1
	jlt	71f
	sub.w	#80,%d1
71:	lsr.w	#1,%d3
	lsr.w	#1,%d2
	jne	6b
8:	lea	128(%a1),%a1		/* the next row pair */
	lea	84(%a0),%a0
	addq.l	#1,%d5
	subq.l	#1,%d6
	jne	1b
9:	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts

/* (each byte's bits set) */
popc:	.irp	h,0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4
	.irp	l,0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4
	.byte	\h+\l
	.endr
	.endr
	.even

/* (d1 bytes, even, from a6 to a4 and a4 + 64: movem, longs, a word) */
20:	cmp.w	#32,%d1
	jlt	21f
	movem.l	(%a6)+,%d0/%d2-%d7/%a2
	movem.l	%d0/%d2-%d7/%a2,(%a4)
	movem.l	%d0/%d2-%d7/%a2,64(%a4)
	lea	32(%a4),%a4
	sub.w	#32,%d1
	jra	20b
21:	cmp.w	#4,%d1
	jlt	22f
	move.l	(%a6)+,%d0
	move.l	%d0,64(%a4)
	move.l	%d0,(%a4)+
	subq.w	#4,%d1
	jra	21b
22:	tst.w	%d1
	jeq	23f
	move.w	(%a6)+,%d0		/* (a4 past it too: the wrap's second part */
	move.w	%d0,64(%a4)		/* goes on from there) */
	move.w	%d0,(%a4)+
23:	rts

/*
 * long ag_plan_row(const unsigned short *lv, long sub, unsigned char *pl,
 *                  unsigned char *ph, long vlo, long vhi, const unsigned char *rlo,
 *                  const unsigned char *rhi, unsigned char *out)
 *   actionguy.c's view_plan, a row of 16 cells by hand (most of a frame's
 *   planning in C): lv the level's row from the view's first cell, each
 *   tile's rows (none past the level's end: 17 read); sub, the view's
 *   between tiles -- each cell's the two's. pl, ph the rows drawn there on
 *   this page last (each cell's span), made the new ones; the span drawn
 *   now -- the new and the old together, within vlo..vhi -- out as (cell,
 *   lo, hi) bytes for each that has one; their number back. rlo, rhi: a
 *   byte's lowest set bit, and past its highest. Sky that was sky: two
 *   tests.
 */
	.macro	PLAN	sub
1:	move.w	(%a0)+,%d0		/* (the cell's tiles' rows) */
	.if	\sub
	or.w	(%a0),%d0		/* (and the next's) */
	.endif
	jne	3f
	tst.b	(%a2)			/* (none: drawn there before?) */
	jne	2f
	addq.l	#1,%a1			/* (sky, and sky before) */
	addq.l	#1,%a2
	dbra	%d7,1b
	jra	9f
2:	moveq	#0,%d1			/* (none now: its old span made black) */
	moveq	#0,%d2
	jra	5f
3:	moveq	#0,%d1
	move.b	%d0,%d1			/* (the low tile's rows) */
	move.w	%d0,%d2
	lsr.w	#8,%d2			/* (the high's) */
	jeq	4f
	tst.b	%d1
	jeq	31f
	move.b	0(%a3,%d1.w),%d1	/* nlo: the low's lowest */
	jra	32f
31:	move.b	0(%a3,%d2.w),%d1	/* nlo: 8 + the high's lowest */
	addq.b	#8,%d1
32:	move.b	0(%a4,%d2.w),%d2	/* nhi: 8 + past the high's highest */
	addq.b	#8,%d2
	jra	5f
4:	move.b	0(%a4,%d1.w),%d2	/* (the high's none) nhi: past the low's highest */
	move.b	0(%a3,%d1.w),%d1	/* nlo: the low's lowest */
5:	moveq	#0,%d3
	move.b	(%a1),%d3		/* a: the old span */
	moveq	#0,%d6
	move.b	(%a2),%d6		/* b */
	move.b	%d1,(%a1)+		/* (the new one, for next time) */
	move.b	%d2,(%a2)+
	cmp.w	%d6,%d3
	jcs	6f
	move.w	%d1,%d3			/* (no old one: the new) */
	move.w	%d2,%d6
	jra	7f
6:	cmp.w	%d2,%d1			/* (an old one: and the new, if any) */
	jcc	7f
	cmp.w	%d1,%d3
	jls	61f
	move.w	%d1,%d3
61:	cmp.w	%d2,%d6
	jcc	7f
	move.w	%d2,%d6
7:	cmp.w	%d4,%d3			/* (within vlo..vhi) */
	jcc	71f
	move.w	%d4,%d3
71:	cmp.w	%d5,%d6
	jls	72f
	move.w	%d5,%d6
72:	cmp.w	%d6,%d3
	jcc	8f
	moveq	#15,%d0			/* (out: the cell, lo, hi) */
	sub.w	%d7,%d0
	move.b	%d0,(%a6)+
	move.b	%d3,(%a6)+
	move.b	%d6,(%a6)+
8:	dbra	%d7,1b
9:
	.endm

	.globl	ag_plan_row
ag_plan_row:
	movem.l	%d2-%d7/%a2-%a4/%a6,-(%sp)	/* (10: the arguments from 44(sp)) */
	move.l	44(%sp),%a0		/* lv */
	move.l	52(%sp),%a1		/* pl */
	move.l	56(%sp),%a2		/* ph */
	move.l	60(%sp),%d4		/* vlo */
	move.l	64(%sp),%d5		/* vhi */
	move.l	68(%sp),%a3		/* rlo */
	move.l	72(%sp),%a4		/* rhi */
	move.l	76(%sp),%a6		/* out */
	moveq	#15,%d7
	tst.l	48(%sp)			/* sub */
	jne	20f
	PLAN	0
	jra	30f
20:	PLAN	1
30:	move.l	%a6,%d0
	sub.l	76(%sp),%d0		/* (bytes out: 3 each) */
	divu.w	#3,%d0
	and.l	#0xffff,%d0
	movem.l	(%sp)+,%d2-%d7/%a2-%a4/%a6
	rts
