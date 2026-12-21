| Mac Plus floppy boot blocks: load stage 2 with the ROM's .Sony driver.
|
| The ROM reads blocks 0-1 into RAM (at 0x200000 on a 4 MB Plus) and, since
| byte 6 of the header is 0x44, calls the code at offset 2, which branches
| here (offset 0x8A). Position independent: we don't rely on the load address.
|
| mkfloppy.py patches PAYL/LEN with the byte offset and length of the "Linux"
| file's data on the disk.

#include "layout.h"
#include "boot_msg.inc"

	.text
	.globl	_start
_start:
	bra.s	1f
payload_off:
	.ascii	"PAYL"			| patched: byte offset of the payload
payload_len:
	.long	0			| patched: payload length
1:
	| Everything is laid out for MIN_MEMTOP (4 MB).
	| With less, say so on screen and stop (no System, so no alerts).
	cmpi.l	#MIN_MEMTOP,0x108	| MemTop
	bhs.s	2f
	movea.l	0x824,%a1		| ScrnBase
	adda.w	#(240*64 + (64 - MSG_BYTES) / 2),%a1
	lea	msg_bitmap(%pc),%a0
	move.w	#MSG_ROWS-1,%d1
6:	move.w	#MSG_BYTES-1,%d2
7:	move.b	(%a0)+,(%a1)+
	dbra	%d2,7b
	adda.w	#(64 - MSG_BYTES),%a1
	dbra	%d1,6b
3:	bra.s	3b
2:
	moveq	#3,%d6			| four tries
retry:
	lea	pb(%pc),%a0
	move.w	0x210,22(%a0)		| ioVRefNum = BootDrive
	move.w	0xB34,24(%a0)		| ioRefNum = BtDskRfn (.Sony, or SCSI)
	move.l	#STAGE2_ADDR,32(%a0)	| ioBuffer
	move.l	#STAGE2_SIZE,36(%a0)	| ioReqCount
	move.w	#1,44(%a0)		| ioPosMode = fsFromStart
	move.l	payload_off(%pc),46(%a0) | ioPosOffset
	.short	0xA002			| _Read
	tst.w	%d0
	beq.s	ok
	dbra	%d6,retry
	bra.s	fail
ok:

	movea.l	#STAGE2_ADDR,%a1
	move.l	payload_off(%pc),S2_INFO_OFF(%a1)
	move.l	payload_len(%pc),S2_INFO_LEN(%a1)
	move.w	0x210,S2_INFO_DRIVE(%a1)
	move.w	0xB34,S2_INFO_REFNUM(%a1)
	jmp	S2_ENTRY(%a1)

| Read failed: invert the top of the screen, show the .Sony error code
| (d0, as 4 hex digits in a white box below that), and stop.
fail:
	move.w	%d0,%d3
	movea.l	0x824,%a0		| ScrnBase
	move.w	#(64*16/4)-1,%d1
4:	not.l	(%a0)+
	dbra	%d1,4b
	movea.l	0x824,%a1
	adda.w	#(22*64 + 28),%a1	| even: long writes
	moveq	#11,%d1			| white box: 12 rows of 8 bytes
10:	clr.l	(%a1)
	clr.l	4(%a1)
	adda.w	#64,%a1
	dbra	%d1,10b
	movea.l	0x824,%a1
	adda.w	#(24*64 + 30),%a1
	moveq	#3,%d2			| 4 digits, most significant first
8:	rol.w	#4,%d3
	move.w	%d3,%d1
	andi.w	#15,%d1
	lsl.w	#3,%d1
	lea	hex_glyphs(%pc),%a0
	adda.w	%d1,%a0
	moveq	#7,%d4
9:	move.b	(%a0)+,(%a1)
	adda.w	#64,%a1
	dbra	%d4,9b
	suba.w	#(8*64 - 1),%a1		| next column
	dbra	%d2,8b
5:	bra.s	5b

	.even
pb:	.space	50			| IOParam block

#define MSG_DATA
#include "boot_msg.inc"
