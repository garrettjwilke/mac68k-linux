/*
 * memcpy, memmove and memset for programs on the 68000, by hand (Nugget
 * Linux): linked into the desktop and the apps ahead of uClibc's, which
 * are generic C (memcpy saved eleven registers each call, and both lined
 * up to 4 bytes, where the 68000 needs 2). The same ways as the kernel's
 * (src/linux/arch/m68k/lib/lib68000.S):
 *
 * - 32 bytes a turn with move.l (An)+,(An)+ (or -(An),-(An) backward);
 * - when the two addresses differ in parity (no word moves: the 68000
 *   faults on odd ones), 4 bytes a turn with move.b;
 * - memset: the byte made a long, 32 bytes a turn with move.l.
 *
 * Branches only to local labels (a global name's is an absolute jump,
 * not relocated in a program's code). Only d0, d1, a0 and a1 are used (GCC's scratch registers; a5, the
 * program's data with -msep-data, untouched). The result is in d0 and a0.
 * FN(x): lisa/test/asmtest2.S builds them as umemcpy..., to check them.
 */
#ifndef FN
#define FN(x) x
#endif

	.text

/* void *memcpy(void *to, const void *from, size_t n) */
	.globl	FN(memcpy)
	.type	FN(memcpy), @function
FN(memcpy):
.Lmemcpy:				/* (memmove's way in: a local label, so a
					 * branch relative to the pc -- to the
					 * global name, the assembler made an
					 * absolute jump the loader doesn't
					 * relocate in the code: Calculator died
					 * at 0x140, memcpy's place unmoved) */
	move.l	4(%sp),%a0
	move.l	8(%sp),%a1
	move.l	12(%sp),%d1
	cmp.l	#8,%d1
	jcs	8f			/* (short: bytes) */
#ifdef __mc68020__
	/* 68020 allows misaligned accesses: align dest to 4-byte boundary */
	move.l	%a0,%d0
	btst	#0,%d0
	jeq	0f
	move.b	(%a1)+,(%a0)+
	subq.l	#1,%d1
0:	move.l	%a0,%d0
	btst	#1,%d0
	jeq	1f
	move.w	(%a1)+,(%a0)+
	subq.l	#2,%d1
#else
	move.l	%a1,%d0
	add.l	%a0,%d0
	btst	#0,%d0
	jne	8f			/* (parities differ: bytes) */
	move.l	%a1,%d0
	btst	#0,%d0
	jeq	1f
	move.b	(%a1)+,(%a0)+		/* (both odd: one byte, then even) */
	subq.l	#1,%d1
#endif
1:	move.l	%d1,%d0
	lsr.l	#5,%d0			/* 32 bytes a turn */
	jeq	3f
2:	move.l	(%a1)+,(%a0)+
	move.l	(%a1)+,(%a0)+
	move.l	(%a1)+,(%a0)+
	move.l	(%a1)+,(%a0)+
	move.l	(%a1)+,(%a0)+
	move.l	(%a1)+,(%a0)+
	move.l	(%a1)+,(%a0)+
	move.l	(%a1)+,(%a0)+
	subq.l	#1,%d0
	jne	2b
3:	move.w	%d1,%d0			/* then up to 7 longs */
	lsr.w	#2,%d0
	and.w	#7,%d0
	jra	5f
4:	move.l	(%a1)+,(%a0)+
5:	dbra	%d0,4b
	btst	#1,%d1
	jeq	6f
	move.w	(%a1)+,(%a0)+
6:	btst	#0,%d1
	jeq	7f
	move.b	(%a1),(%a0)
7:	move.l	4(%sp),%d0
	move.l	%d0,%a0
	rts
8:	move.l	%d1,%d0			/* bytes: 4 a turn */
	lsr.l	#2,%d0
	jeq	10f
9:	move.b	(%a1)+,(%a0)+
	move.b	(%a1)+,(%a0)+
	move.b	(%a1)+,(%a0)+
	move.b	(%a1)+,(%a0)+
	subq.l	#1,%d0
	jne	9b
10:	and.w	#3,%d1
	jra	12f
11:	move.b	(%a1)+,(%a0)+
12:	dbra	%d1,11b
	jra	7b
	.size	FN(memcpy), . - FN(memcpy)

/*
 * void *memmove(void *to, const void *from, size_t n): memcpy's when to
 * is below from or past its end; else from the ends, backward.
 */
	.globl	FN(memmove)
	.type	FN(memmove), @function
FN(memmove):
	move.l	4(%sp),%a0
	move.l	8(%sp),%a1
	move.l	12(%sp),%d1
	cmp.l	%a1,%a0
	bls.w	.Lmemcpy		/* (to at or below from: forward is safe) */
	move.l	%a1,%d0
	add.l	%d1,%d0
	cmp.l	%a0,%d0
	bls.w	.Lmemcpy		/* (to past from's end: no overlap) */
	add.l	%d1,%a0			/* backward, from the ends */
	add.l	%d1,%a1
	cmp.l	#8,%d1
	jcs	8f
#ifdef __mc68020__
	move.l	%a0,%d0
	btst	#0,%d0
	jeq	0f
	move.b	-(%a1),-(%a0)
	subq.l	#1,%d1
0:	move.l	%a0,%d0
	btst	#1,%d0
	jeq	1f
	move.w	-(%a1),-(%a0)
	subq.l	#2,%d1
#else
	move.l	%a1,%d0
	add.l	%a0,%d0
	btst	#0,%d0
	jne	8f
	move.l	%a1,%d0
	btst	#0,%d0
	jeq	1f
	move.b	-(%a1),-(%a0)
	subq.l	#1,%d1
#endif
1:	move.l	%d1,%d0
	lsr.l	#5,%d0
	jeq	3f
2:	move.l	-(%a1),-(%a0)
	move.l	-(%a1),-(%a0)
	move.l	-(%a1),-(%a0)
	move.l	-(%a1),-(%a0)
	move.l	-(%a1),-(%a0)
	move.l	-(%a1),-(%a0)
	move.l	-(%a1),-(%a0)
	move.l	-(%a1),-(%a0)
	subq.l	#1,%d0
	jne	2b
3:	move.w	%d1,%d0
	lsr.w	#2,%d0
	and.w	#7,%d0
	jra	5f
4:	move.l	-(%a1),-(%a0)
5:	dbra	%d0,4b
	btst	#1,%d1
	jeq	6f
	move.w	-(%a1),-(%a0)
6:	btst	#0,%d1
	jeq	7f
	move.b	-(%a1),-(%a0)
7:	move.l	4(%sp),%d0
	move.l	%d0,%a0
	rts
8:	move.l	%d1,%d0
	lsr.l	#2,%d0
	jeq	10f
9:	move.b	-(%a1),-(%a0)
	move.b	-(%a1),-(%a0)
	move.b	-(%a1),-(%a0)
	move.b	-(%a1),-(%a0)
	subq.l	#1,%d0
	jne	9b
10:	and.w	#3,%d1
	jra	12f
11:	move.b	-(%a1),-(%a0)
12:	dbra	%d1,11b
	jra	7b
	.size	FN(memmove), . - FN(memmove)

/* void *memset(void *s, int c, size_t n): n kept in a1, d1 the tests and
 * the turns */
	.globl	FN(memset)
	.type	FN(memset), @function
FN(memset):
	move.l	4(%sp),%a0
	move.b	11(%sp),%d0		/* c, in all four bytes */
	lsl.w	#8,%d0
	move.b	11(%sp),%d0
	move.w	%d0,%a1
	swap	%d0
	move.w	%a1,%d0
	move.l	12(%sp),%a1
	move.l	%a1,%d1
	cmp.l	#8,%d1
	jcs	8f			/* (short: bytes) */
	move.l	%a0,%d1
	btst	#0,%d1
	jeq	1f
	move.b	%d0,(%a0)+		/* (odd: one byte, then even) */
	subq.l	#1,%a1
1:	move.l	%a1,%d1
	lsr.l	#5,%d1			/* 32 bytes a turn */
	jeq	3f
2:	move.l	%d0,(%a0)+
	move.l	%d0,(%a0)+
	move.l	%d0,(%a0)+
	move.l	%d0,(%a0)+
	move.l	%d0,(%a0)+
	move.l	%d0,(%a0)+
	move.l	%d0,(%a0)+
	move.l	%d0,(%a0)+
	subq.l	#1,%d1
	jne	2b
3:	move.l	%a1,%d1			/* then up to 7 longs */
	lsr.w	#2,%d1
	and.w	#7,%d1
	jra	5f
4:	move.l	%d0,(%a0)+
5:	dbra	%d1,4b
	move.l	%a1,%d1
	btst	#1,%d1
	jeq	6f
	move.w	%d0,(%a0)+
6:	btst	#0,%d1
	jeq	7f
	move.b	%d0,(%a0)
7:	move.l	4(%sp),%d0
	move.l	%d0,%a0
	rts
8:	jra	10f			/* bytes (n < 8) */
9:	move.b	%d0,(%a0)+
10:	dbra	%d1,9b
	jra	7b
	.size	FN(memset), . - FN(memset)

	.section .note.GNU-stack,"",@progbits	/* (no executable stack: the linker asks) */
