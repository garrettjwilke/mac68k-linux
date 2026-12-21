/*
 * Time Guy 3D's innermost work, by hand for the 68000 (Nugget Linux): the
 * rays (cast_cols), the walls' and sprites' columns drawn as they go on
 * the screen (tex_col_w, spr_col_w), a window's view put on the screen
 * (copy_w). Not a5 touched: -msep-data's.
 */
	.text

/*
 * void cast_cols(struct ray_in *in)
 * Each column's ray, all of them (raycast.c's cast, by hand): its
 * direction across the view; the distances between the grid's lines it
 * crosses (2^22 / its x and y); through the map till a block (as
 * ray_walk); the wall's height, top and foot; where on the block it was hit
 * (its texture's column) and the texture's step a row (a table's); its
 * shade. Into in->out, a
 * struct col each (raycast.c's, 20 bytes).
 *
 * in: 0 dx, 2 dy, 4 plx, 6 ply (shorts, 1/16384); 8 px, 12 py (1/256);
 * 16 fx, 18 fy (shorts: px, py & 255); 20 here (the map's square);
 * 24 rh; 28 camtab; 32 the textures (a table: each's 64 x 64); 36 recip;
 * 40 cols; 44 out; 48 its stride.
 * out: 0 top, 2 bot, 4 lvl, 6 shade (shorts); 8 tex; 12 v; 16 dv;
 * 20 side (short); 22 the square hit; 26 h, its wall's height.
 */
	.globl	cast_cols
	.type	cast_cols, @function
cast_cols:
	link	%a6,#-16		/* -2 rx, -4 ry, -8 columns left, -10 fx', -12 fy' */
	movem.l	%d2-%d7/%a2-%a4,-(%sp)
	move.l	8(%a6),%a4		/* in */
	move.l	44(%a4),%a3		/* out */
	move.l	28(%a4),%a2		/* camtab */
	move.l	40(%a4),-8(%a6)
cc_col:
	move.w	(%a2)+,%d0		/* its place across */
	move.w	%d0,%d1
	muls.w	4(%a4),%d0
	moveq	#14,%d2
	asr.l	%d2,%d0
	add.w	(%a4),%d0		/* rx */
	muls.w	6(%a4),%d1
	asr.l	%d2,%d1
	add.w	2(%a4),%d1		/* ry */
	move.w	%d0,-2(%a6)
	move.w	%d1,-4(%a6)
	/*
	 * The grid's lines crossed, x's or y's, whichever's nearer -- each
	 * distance times |rx| |ry| 256: then a step between x lines is
	 * |ry| 256, between y lines |rx| 256, and to the first lines fx' |ry|
	 * and fy' |rx| (fx': how far to the first x line, 1/256; fy' as it):
	 * no divides for them, two a ray before. The distance itself after,
	 * from the lines crossed, one divide.
	 */
	move.w	%d1,%d2			/* ddx' = |ry| 256 */
	jpl	1f
	neg.w	%d2
1:	and.l	#0xffff,%d2
	move.w	%d0,%d3			/* ddy' = |rx| 256 */
	jpl	1f
	neg.w	%d3
1:	and.l	#0xffff,%d3
	move.w	16(%a4),%d4		/* fx' */
	moveq	#-1,%d6			/* sx */
	tst.w	%d0
	jmi	1f
	neg.w	%d4
	add.w	#256,%d4
	moveq	#1,%d6
1:	move.w	%d4,-10(%a6)
	move.w	18(%a4),%d5		/* fy' */
	move.w	#-33,%a1		/* sy (a row: 32 and one more, raycast.c's mapb) */
	tst.w	%d1
	jmi	1f
	neg.w	%d5
	add.w	#256,%d5
	move.w	#33,%a1
1:	move.w	%d5,-12(%a6)
	tst.w	%d3			/* sdx' = fx' |ry| (none across: never) */
	jne	1f
	move.l	#0x7fffffff,%d4
	jra	2f
1:	mulu.w	%d2,%d4
2:	tst.w	%d2			/* sdy' = fy' |rx| */
	jne	1f
	move.l	#0x7fffffff,%d5
	jra	2f
1:	mulu.w	%d3,%d5
2:	lsl.l	#8,%d2
	lsl.l	#8,%d3
	move.l	20(%a4),%a0		/* q */
	moveq	#79,%d0			/* (steps at most: across 32, corner to corner) */
	moveq	#0,%d1			/* (x lines crossed) */
	moveq	#0,%d7			/* (y lines) */
cc_walk:
	cmp.l	%d5,%d4
	jge	2f
	add.l	%d2,%d4
	add.l	%d6,%a0
	addq.w	#1,%d1
	tst.b	(%a0)			/* (0: open; else the block's kind) */
	dbne	%d0,cc_walk
	/* an x side: (fx' + 256 (lines - 1)) * 16384 / |rx| */
	moveq	#0,%d0
	move.w	-10(%a6),%d0
	subq.w	#1,%d1
	lsl.w	#8,%d1
	add.l	%d1,%d0
	moveq	#14,%d1
	lsl.l	%d1,%d0
	move.w	-2(%a6),%d1
	jpl	1f
	neg.w	%d1
1:	divu.w	%d1,%d0
	and.l	#0xffff,%d0
	moveq	#0,%d1
	jra	3f
2:	add.l	%d3,%d5
	add.l	%a1,%a0
	addq.w	#1,%d7
	tst.b	(%a0)
	dbne	%d0,cc_walk
	/* a y side: (fy' + 256 (lines - 1)) * 16384 / |ry| */
	moveq	#0,%d0
	move.w	-12(%a6),%d0
	subq.w	#1,%d7
	lsl.w	#8,%d7
	add.l	%d7,%d0
	moveq	#14,%d1
	lsl.l	%d1,%d0
	move.w	-4(%a6),%d1
	jpl	1f
	neg.w	%d1
1:	divu.w	%d1,%d0
	and.l	#0xffff,%d0
	moveq	#1,%d1
3:	move.w	%d1,20(%a3)		/* (its side and square: a ray between may be
					 * worked out from two that hit the same) */
	move.l	%a0,22(%a3)
	/* d0 the distance (32 to 40960), d1 the side */
	moveq	#32,%d2
	cmp.l	%d2,%d0
	jge	1f
	move.l	%d2,%d0
1:	cmp.l	#40960,%d0
	jle	1f
	move.l	#40960,%d0
1:	move.l	24(%a4),%d2		/* h: rh * 256 / it */
	lsl.l	#8,%d2
	divu.w	%d0,%d2
	and.l	#0xffff,%d2
	move.w	%d2,26(%a3)		/* (h: its nearness, for the sprites' hiding) */
	move.l	24(%a4),%d3		/* top, bot (as yet unclipped) */
	lsr.l	#1,%d3
	move.l	%d2,%d4
	lsr.l	#1,%d4
	sub.l	%d4,%d3
	move.l	%d3,%d4
	add.l	%d2,%d4
	/* its texture's column: where on the block */
	move.l	%d0,%d5
	cmp.l	#32767,%d5
	jle	1f
	move.w	#32767,%d5
1:	tst.l	%d1
	jne	2f
	muls.w	-4(%a6),%d5		/* (an x side: y where it hit) */
	moveq	#14,%d6
	asr.l	%d6,%d5
	add.l	12(%a4),%d5
	and.w	#255,%d5
	lsr.w	#2,%d5
	tst.w	-2(%a6)
	jle	3f
	neg.w	%d5
	add.w	#63,%d5
	jra	3f
2:	muls.w	-2(%a6),%d5		/* (a y side: x) */
	moveq	#14,%d6
	asr.l	%d6,%d5
	add.l	8(%a4),%d5
	and.w	#255,%d5
	lsr.w	#2,%d5
	tst.w	-4(%a6)
	jge	3f
	neg.w	%d5
	add.w	#63,%d5
3:	moveq	#0,%d6			/* its texture: the block's kind */
	move.b	(%a0),%d6
	subq.w	#1,%d6
	jmi	4f
	cmp.w	#12,%d6			/* (TEX_N - 1: raytex.h's 13) */
	jle	5f
4:	moveq	#0,%d6
5:	lsl.w	#2,%d6			/* (the walls' table: each's own piece) */
	move.l	32(%a4),%a1
	move.l	0(%a1,%d6.w),%d6
	lsl.w	#6,%d5
	and.l	#0xffff,%d5
	add.l	%d5,%d6
	move.l	%d6,8(%a3)		/* tex */
	/* dv: 64 * 65536 / h */
	move.l	36(%a4),%a1		/* (a table's: every height, 0-1280) */
	move.w	%d2,%d5
	add.w	%d5,%d5
	add.w	%d5,%d5
	move.l	0(%a1,%d5.w),%d6
	move.l	%d6,16(%a3)		/* dv */
	moveq	#0,%d7			/* v: where the view's top cuts it */
	tst.l	%d3
	jge	1f
	move.l	%d3,%d5
	neg.l	%d5			/* (rows cut, under 65536) */
	move.l	%d6,%d7
	swap	%d7
	mulu.w	%d5,%d7
	swap	%d7
	clr.w	%d7
	move.l	%d6,%a0
	move.w	%d6,%d2
	mulu.w	%d5,%d2
	add.l	%d2,%d7
	moveq	#0,%d3			/* (top, cut) */
1:	move.l	%d7,12(%a3)
	cmp.l	24(%a4),%d4
	jle	1f
	move.l	24(%a4),%d4
1:	move.w	%d3,(%a3)
	move.w	%d4,2(%a3)
	/* shade: nearer, lighter -- a step each two blocks (the middle distance
	 * kept, not gone dark); y sides darker */
	move.l	%d0,%d5
	lsr.l	#8,%d5
	lsr.l	#1,%d5
	add.l	%d1,%d5
	moveq	#8,%d6			/* (SHADES - 1) */
	cmp.l	%d6,%d5
	jle	1f
	move.l	%d6,%d5
1:	move.w	%d5,6(%a3)
	move.l	%d0,%d5			/* lvl (flat walls'): 1 + d / 128 + side * 2 */
	lsr.l	#7,%d5
	addq.l	#1,%d5
	add.l	%d1,%d5
	add.l	%d1,%d5
	moveq	#14,%d6
	cmp.l	%d6,%d5
	jle	1f
	move.l	%d6,%d5
1:	move.w	%d5,4(%a3)
	add.l	48(%a4),%a3		/* (the next: in->stride on) */
	subq.l	#1,-8(%a6)
	jne	cc_col
	movem.l	(%sp)+,%d2-%d7/%a2-%a4
	unlk	%a6
	rts
	.size	cast_cols, . - cast_cols

/*
 * void clear_rows(unsigned char *p, long rows, long stride, long bytes, long v)
 * rows of bytes (a multiple of 8) from p, stride apart, all v (a long: 0 or
 * -1) -- the ceiling's, the floor's: 32 bytes a movem, from each row's end
 */
	.globl	clear_rows
	.type	clear_rows, @function
clear_rows:
	movem.l	%d2-%d7/%a2-%a3,-(%sp)	/* (the arguments now from 36(sp)) */
	move.l	36(%sp),%a1		/* p: the row */
	move.l	40(%sp),%a2		/* rows */
	move.l	44(%sp),%a3		/* stride */
	move.l	52(%sp),%d0		/* v, in all of d0-d7 */
	move.l	%d0,%d1
	move.l	%d0,%d2
	move.l	%d0,%d3
	move.l	%d0,%d4
	move.l	%d0,%d5
	move.l	%d0,%d6
	move.l	%d0,%d7
	bra	5f
1:	move.l	%a1,%a0
	add.l	48(%sp),%a0		/* (its end: movem writes down) */
	move.l	48(%sp),-(%sp)		/* (bytes left, on the stack: no register spare) */
2:	cmp.l	#32,(%sp)
	jlt	3f
	movem.l	%d0-%d7,-(%a0)
	sub.l	#32,(%sp)
	jra	2b
3:	cmp.l	#16,(%sp)
	jlt	4f
	movem.l	%d0-%d3,-(%a0)
	sub.l	#16,(%sp)
4:	tst.l	(%sp)+			/* (8 left) */
	jeq	6f
	move.l	%d0,-(%a0)
	move.l	%d0,-(%a0)
6:	add.l	%a3,%a1
5:	subq.l	#1,%a2
	cmp.w	#0,%a2
	jge	1b
	movem.l	(%sp)+,%d2-%d7/%a2-%a3
	rts
	.size	clear_rows, . - clear_rows

/*
 * void copy_w(unsigned char *dst, const unsigned char *src, long rows,
 *             long stride, long bytes, long sstride)
 * The 2x view's picture onto the screen as it is: rows of bytes (a
 * multiple of 8), 16 at a time with movem, then 8; dst and src even, their
 * rows stride and sstride apart.
 */
	.globl	copy_w
	.type	copy_w, @function
copy_w:
	movem.l	%d2-%d7/%a2-%a3,-(%sp)	/* (the arguments now from 36(sp)) */
	move.l	36(%sp),%a2		/* dst: the row */
	move.l	40(%sp),%a3		/* src: the row */
	move.l	44(%sp),%d6		/* rows */
	move.l	52(%sp),%d7		/* bytes */
	subq.l	#1,%d6
	jmi	9f
1:	move.l	%a2,%a0
	move.l	%a3,%a1
	move.l	%d7,%d5
2:	cmp.l	#16,%d5
	jlt	3f
	movem.l	(%a1)+,%d0-%d3
	movem.l	%d0-%d3,(%a0)
	lea	16(%a0),%a0
	sub.l	#16,%d5
	jra	2b
3:	tst.l	%d5			/* (8 left) */
	jeq	4f
	move.l	(%a1)+,(%a0)+
	move.l	(%a1)+,(%a0)+
4:	add.l	48(%sp),%a2
	add.l	56(%sp),%a3
	dbra	%d6,1b
9:	movem.l	(%sp)+,%d2-%d7/%a2-%a3
	rts
	.size	copy_w, . - copy_w

/*
 * void tex_col_w(unsigned char *p, long n, const unsigned char *t,
 *                const unsigned char *nt, long v, long dv, long ph, long stride)
 * void spr_col_w(... the same)
 * The 2x view, drawn as it goes on the screen: a column's n picture rows
 * down from p, each two screen rows (stride apart), a byte each -- its 8
 * pixels the texel's gray (t at v, 16.16; levels times 4) in the dither's
 * row (nt: [level * 4 + row], a byte); ph: the first screen row's (0, 2).
 * spr_col_w: a sprite's, its texels 255 not there (the view's kept).
 */
	.macro	WROW k
	move.l	%d0,%d6
	swap	%d6
	move.b	0(%a1,%d6.w),%d6
	move.b	\k(%a2,%d6.w),(%a0)
	move.b	\k+1(%a2,%d6.w),0(%a0,%d4.l)
	add.l	%d5,%a0
	add.l	%d1,%d0
	.endm
	.macro	SROW k
	move.l	%d0,%d6
	swap	%d6
	move.b	0(%a1,%d6.w),%d6
	cmp.b	%d7,%d6			/* (not there: the view's kept) */
	jeq	5f
	move.b	\k(%a2,%d6.w),(%a0)
	move.b	\k+1(%a2,%d6.w),0(%a0,%d4.l)
5:	add.l	%d5,%a0
	add.l	%d1,%d0
	.endm
	.macro	COLW name, row
	.globl	\name
	.type	\name, @function
\name:
	movem.l	%d2-%d7/%a2,-(%sp)	/* (the arguments now from 32(sp)) */
	move.l	32(%sp),%a0		/* p */
	move.l	36(%sp),%d2		/* n */
	move.l	40(%sp),%a1		/* t */
	move.l	44(%sp),%a2		/* nt */
	move.l	48(%sp),%d0		/* v */
	move.l	52(%sp),%d1		/* dv */
	move.l	60(%sp),%d4		/* stride */
	move.l	%d4,%d5
	add.l	%d5,%d5			/* (a picture row: two screen rows) */
	moveq	#-1,%d7
	subq.l	#1,%d2
	jmi	9f
	tst.l	56(%sp)			/* (ph: 2, its second half first) */
	jne	3f
1:	\row	0
	dbra	%d2,3f
	jra	9f
3:	\row	2
	dbra	%d2,1b
9:	movem.l	(%sp)+,%d2-%d7/%a2
	rts
	.size	\name, . - \name
	.endm

	COLW	tex_col_w, WROW
	COLW	spr_col_w, SROW

/*
 * void tex_col64(unsigned char *p, long n, const unsigned char *t,
 *                const unsigned char *nt, long v, long dv, long ph)
 * void spr_col64(... the same)
 * As tex_col_w and spr_col_w, on the screen itself (full screen: its rows
 * 64 bytes apart, so each picture row's two at fixed places from p, two
 * picture rows a step); the texture's place an index and its fraction,
 * the fraction's carry into it (addx: no swap, no copy). ph: 0 or 2.
 */
	.macro	ROW64 k, dst, spr
	move.b	0(%a1,%d6.w),%d7
	.if	\spr
	cmp.b	%d4,%d7			/* (not there: the view's kept) */
	jeq	.Lsk\@
	.endif
	move.b	\k(%a2,%d7.w),\dst(%a0)
	move.b	\k+1(%a2,%d7.w),\dst+64(%a0)

.Lsk\@:	add.w	%d1,%d0			/* (on down the texture: its fraction, */
	addx.w	%d5,%d6			/* its place and the carry) */
	.endm
	.macro	COL64 name, spr
	.globl	\name
	.type	\name, @function
\name:
	movem.l	%d2-%d7/%a2,-(%sp)	/* (the arguments now from 32(sp)) */
	move.l	32(%sp),%a0		/* p */
	move.l	36(%sp),%d2		/* n */
	move.l	40(%sp),%a1		/* t */
	move.l	44(%sp),%a2		/* nt */
	move.l	48(%sp),%d0		/* v: its fraction in d0, its place in d6 */
	move.l	%d0,%d6
	swap	%d6
	move.l	52(%sp),%d1		/* dv: its fraction in d1, its whole in d5 */
	move.l	%d1,%d5
	swap	%d5
	moveq	#0,%d7			/* (a texel's byte: the rest 0) */
	moveq	#-1,%d4
	tst.l	%d2
	jle	9f
	tst.l	56(%sp)			/* (ph 2: a row of its second half first) */
	jeq	1f
	ROW64	2, 0, \spr
	lea	128(%a0),%a0
	subq.l	#1,%d2
1:	move.l	%d2,%d3			/* (eight rows a turn, while there are) */
	lsr.l	#3,%d2
	subq.l	#1,%d2
	jmi	4f
6:	ROW64	0, 0, \spr
	ROW64	2, 128, \spr
	ROW64	0, 256, \spr
	ROW64	2, 384, \spr
	ROW64	0, 512, \spr
	ROW64	2, 640, \spr
	ROW64	0, 768, \spr
	ROW64	2, 896, \spr
	lea	1024(%a0),%a0
	dbra	%d2,6b
4:	moveq	#7,%d2
	and.l	%d3,%d2
	move.l	%d2,%d3			/* (an odd row at the end) */
	lsr.l	#1,%d2
	subq.l	#1,%d2
	jmi	3f
2:	ROW64	0, 0, \spr
	ROW64	2, 128, \spr
	lea	256(%a0),%a0
	dbra	%d2,2b
3:	btst	#0,%d3
	jeq	9f
	ROW64	0, 0, \spr
9:	movem.l	(%sp)+,%d2-%d7/%a2
	rts
	.size	\name, . - \name
	.endm

	COL64	tex_col64, 0
	COL64	spr_col64, 1

/*
 * void tex_col64w(unsigned char *p, long n, const unsigned char *t,
 *                 const unsigned short *nt2, long v, long dv, long ph)
 * As tex_col64, two columns at once (p even): each row's byte a word,
 * nt2 ntw's bytes twice ([level * 4 + row], a word) -- the view moving,
 * every other column drawn and doubled (raycast.c's fast).
 */
	.macro	ROW64W k, dst
	move.b	0(%a1,%d6.w),%d7	/* (a texel: under 128, so doubled its high */
	add.w	%d7,%d7			/* byte stays 0) */
	move.w	\k*2(%a2,%d7.w),\dst(%a0)
	move.w	\k*2+2(%a2,%d7.w),\dst+64(%a0)
	add.w	%d1,%d0
	addx.w	%d5,%d6
	.endm
	.globl	tex_col64w
	.type	tex_col64w, @function
tex_col64w:
	movem.l	%d2-%d7/%a2,-(%sp)
	move.l	32(%sp),%a0		/* p */
	move.l	36(%sp),%d2		/* n */
	move.l	40(%sp),%a1		/* t */
	move.l	44(%sp),%a2		/* nt2 */
	move.l	48(%sp),%d0		/* v */
	move.l	%d0,%d6
	swap	%d6
	move.l	52(%sp),%d1		/* dv */
	move.l	%d1,%d5
	swap	%d5
	moveq	#0,%d7
	tst.l	%d2
	jle	9f
	tst.l	56(%sp)
	jeq	1f
	ROW64W	2, 0
	lea	128(%a0),%a0
	subq.l	#1,%d2
1:	move.l	%d2,%d3			/* (eight rows a turn, while there are) */
	lsr.l	#3,%d2
	subq.l	#1,%d2
	jmi	4f
6:	ROW64W	0, 0
	ROW64W	2, 128
	ROW64W	0, 256
	ROW64W	2, 384
	ROW64W	0, 512
	ROW64W	2, 640
	ROW64W	0, 768
	ROW64W	2, 896
	lea	1024(%a0),%a0
	dbra	%d2,6b
4:	moveq	#7,%d2
	and.l	%d3,%d2
	move.l	%d2,%d3
	lsr.l	#1,%d2
	subq.l	#1,%d2
	jmi	3f
2:	ROW64W	0, 0
	ROW64W	2, 128
	lea	256(%a0),%a0
	dbra	%d2,2b
3:	btst	#0,%d3
	jeq	9f
	ROW64W	0, 0
9:	movem.l	(%sp)+,%d2-%d7/%a2
	rts
	.size	tex_col64w, . - tex_col64w

/*
 * void tex_col64q(unsigned char *p, long n, const unsigned char *t,
 *                 const unsigned long *nt4, long v, long dv, long ph)
 * As tex_col64w, four columns at once (p even): a row's byte four times,
 * nt4 ntw's bytes as longs -- a wall so near that four columns across are
 * one of its texture's.
 */
	.macro	ROW64Q k, dst
	move.b	0(%a1,%d6.w),%d7	/* (a texel: under 128, times 4 under 512) */
	add.w	%d7,%d7
	add.w	%d7,%d7
	move.l	\k*4(%a2,%d7.w),\dst(%a0)
	move.l	\k*4+4(%a2,%d7.w),\dst+64(%a0)
	moveq	#0,%d7
	add.w	%d1,%d0
	addx.w	%d5,%d6
	.endm
	.globl	tex_col64q
	.type	tex_col64q, @function
tex_col64q:
	movem.l	%d2-%d7/%a2,-(%sp)
	move.l	32(%sp),%a0		/* p */
	move.l	36(%sp),%d2		/* n */
	move.l	40(%sp),%a1		/* t */
	move.l	44(%sp),%a2		/* nt2 */
	move.l	48(%sp),%d0		/* v */
	move.l	%d0,%d6
	swap	%d6
	move.l	52(%sp),%d1		/* dv */
	move.l	%d1,%d5
	swap	%d5
	moveq	#0,%d7
	tst.l	%d2
	jle	9f
	tst.l	56(%sp)
	jeq	1f
	ROW64Q	2, 0
	lea	128(%a0),%a0
	subq.l	#1,%d2
1:	move.l	%d2,%d3			/* (eight rows a turn, while there are) */
	lsr.l	#3,%d2
	subq.l	#1,%d2
	jmi	4f
6:	ROW64Q	0, 0
	ROW64Q	2, 128
	ROW64Q	0, 256
	ROW64Q	2, 384
	ROW64Q	0, 512
	ROW64Q	2, 640
	ROW64Q	0, 768
	ROW64Q	2, 896
	lea	1024(%a0),%a0
	dbra	%d2,6b
4:	moveq	#7,%d2
	and.l	%d3,%d2
	move.l	%d2,%d3
	lsr.l	#1,%d2
	subq.l	#1,%d2
	jmi	3f
2:	ROW64Q	0, 0
	ROW64Q	2, 128
	lea	256(%a0),%a0
	dbra	%d2,2b
3:	btst	#0,%d3
	jeq	9f
	ROW64Q	0, 0
9:	movem.l	(%sp)+,%d2-%d7/%a2
	rts
	.size	tex_col64q, . - tex_col64q


/*
 * void spr_col64l(unsigned char *p, long n, const unsigned char *t,
 *                 const unsigned char *nt, long v, long dv, long ph)
 * void spr_col64r(... the same)
 * As spr_col64, a sprite's column half a byte wide -- its left 4 pixels
 * (l) or its right (r), the byte's other half kept: a sprite's detail
 * twice the walls' across.
 */
	.macro	ROW64N k, dst, m
	move.b	0(%a1,%d6.w),%d7
	cmp.b	%d4,%d7			/* (not there: the view's kept) */
	jeq	.Lsk\@
	move.b	\k(%a2,%d7.w),%d3
	and.b	#\m,%d3
	and.b	#(~\m)&0xff,\dst(%a0)
	or.b	%d3,\dst(%a0)
	move.b	\k+1(%a2,%d7.w),%d3
	and.b	#\m,%d3
	and.b	#(~\m)&0xff,\dst+64(%a0)
	or.b	%d3,\dst+64(%a0)
.Lsk\@:	add.w	%d1,%d0
	addx.w	%d5,%d6
	.endm
	.macro	COL64N name, m
	.globl	\name
	.type	\name, @function
\name:
	movem.l	%d2-%d7/%a2-%a3,-(%sp)	/* (the arguments now from 36(sp)) */
	move.l	36(%sp),%a0		/* p */
	move.l	40(%sp),%d2		/* n */
	move.l	44(%sp),%a1		/* t */
	move.l	48(%sp),%a2		/* nt */
	move.l	52(%sp),%d0		/* v */
	move.l	%d0,%d6
	swap	%d6
	move.l	56(%sp),%d1		/* dv */
	move.l	%d1,%d5
	swap	%d5
	moveq	#0,%d7
	moveq	#-1,%d4
	tst.l	%d2
	jle	9f
	tst.l	60(%sp)			/* (ph 2: a row of its second half first) */
	jeq	1f
	ROW64N	2, 0, \m
	lea	128(%a0),%a0
	subq.l	#1,%d2
1:	move.l	%d2,%a3			/* (an odd row at the end: d3's the rows' now) */
	lsr.l	#1,%d2
	subq.l	#1,%d2
	jmi	3f
2:	ROW64N	0, 0, \m
	ROW64N	2, 128, \m
	lea	256(%a0),%a0
	dbra	%d2,2b
3:	move.l	%a3,%d3
	btst	#0,%d3
	jeq	9f
	ROW64N	0, 0, \m
9:	movem.l	(%sp)+,%d2-%d7/%a2-%a3
	rts
	.size	\name, . - \name
	.endm

	COL64N	spr_col64l, 0xf0
	COL64N	spr_col64r, 0x0f

/*
 * void spr_col64p(unsigned char *p, long n, const unsigned char *tl,
 *                 const unsigned char *tr, const unsigned char *ntl,
 *                 const unsigned char *ntr, long v, long dv, long ph)
 * A sprite's two columns in one byte: tl's on its left 4 pixels, tr's on
 * its right, both at once (ntl, ntr: the shade's table, its left half and
 * its right) -- the byte written whole where both are there, half of it
 * (the other kept) where one is, nothing where neither: what two half
 * columns cost, much less.
 */
	.macro	ROW64P k, dst
	move.b	0(%a1,%d6.w),%d7	/* (its left texel, its right) */
	move.b	0(%a3,%d6.w),%d3
	cmp.b	#-1,%d7
	jeq	.Lr\@
	move.b	\k(%a2,%d7.w),%d4	/* (the left there) */
	cmp.b	#-1,%d3
	jeq	.Ll\@
	or.b	\k(%a5,%d3.w),%d4	/* (both: the byte whole) */
	move.b	%d4,\dst(%a0)
	move.b	\k+1(%a2,%d7.w),%d4
	or.b	\k+1(%a5,%d3.w),%d4
	move.b	%d4,\dst+64(%a0)
	jra	.Lsk\@
.Ll\@:	and.b	#0x0f,\dst(%a0)		/* (the left alone: its half) */
	or.b	%d4,\dst(%a0)
	move.b	\k+1(%a2,%d7.w),%d4
	and.b	#0x0f,\dst+64(%a0)
	or.b	%d4,\dst+64(%a0)
	jra	.Lsk\@
.Lr\@:	cmp.b	#-1,%d3
	jeq	.Lsk\@
	move.b	\k(%a5,%d3.w),%d4	/* (the right alone) */
	and.b	#0xf0,\dst(%a0)
	or.b	%d4,\dst(%a0)
	move.b	\k+1(%a5,%d3.w),%d4
	and.b	#0xf0,\dst+64(%a0)
	or.b	%d4,\dst+64(%a0)
.Lsk\@:	add.w	%d1,%d0
	addx.w	%d5,%d6
	.endm

	.globl	spr_col64p
	.type	spr_col64p, @function
spr_col64p:
	movem.l	%d2-%d7/%a2-%a5,-(%sp)	/* (the arguments now from 44(sp)) */
	move.l	44(%sp),%a0		/* p */
	move.l	48(%sp),%d2		/* n */
	move.l	52(%sp),%a1		/* tl */
	move.l	56(%sp),%a3		/* tr */
	move.l	60(%sp),%a2		/* ntl */
	move.l	64(%sp),%a5		/* ntr */
	move.l	68(%sp),%d0		/* v */
	move.l	%d0,%d6
	swap	%d6
	move.l	72(%sp),%d1		/* dv */
	move.l	%d1,%d5
	swap	%d5
	moveq	#0,%d7
	moveq	#0,%d3
	tst.l	%d2
	jle	9f
	tst.l	76(%sp)			/* (ph 2: a row of its second half first) */
	jeq	1f
	ROW64P	2, 0
	lea	128(%a0),%a0
	subq.l	#1,%d2
1:	move.l	%d2,%a4			/* (an odd row at the end) */
	lsr.l	#1,%d2
	subq.l	#1,%d2
	jmi	3f
2:	ROW64P	0, 0
	ROW64P	2, 128
	lea	256(%a0),%a0
	dbra	%d2,2b
3:	move.l	%a4,%d2
	btst	#0,%d2
	jeq	9f
	ROW64P	0, 0
9:	movem.l	(%sp)+,%d2-%d7/%a2-%a5
	rts
	.size	spr_col64p, . - spr_col64p

.section .note.GNU-stack,"",@progbits	/* (no executable stack: the linker asks) */
