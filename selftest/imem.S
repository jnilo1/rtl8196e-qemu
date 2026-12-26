/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * imem.S — bare-metal check of the QEMU model's I-MEM instruction window.
 *
 * Fills SDRAM with small functions, turns the window on over them as
 * arch/mips/realtek/imem.S does, changes the SDRAM behind it, and calls the
 * functions to see which copy runs. No kernel is involved.
 *
 * Scratch area (KSEG0, SDRAM), two blocks of 16 KiB:
 *
 *   W  WIN             under the window at first
 *   V  WIN + 16 KiB    outside it, then under it once the window has moved
 *
 * A block filled with tag T holds 2048 functions of two instructions; number
 * i returns T | i:
 *
 *	jr	$31
 *	ori	$2, $0, T | i
 *
 * Result on UART0, then the program loops:
 *
 *   imem: PASS
 *   imem: FAIL <n>     n = the check that failed (1-9, A-F, see below)
 *
 * A Lidl gateway behaves as every check says (docs/MODEL.md).
 */

#define UART0		0xb8002000
#define UART_LSR	0x14
#define UART_LSR_THRE	0x20

#define WIN		0x80200000
#define IMEM_SIZE	0x4000
#define BLK_W		(WIN)
#define BLK_V		(WIN + IMEM_SIZE)
#define KSEG1(a)	((a) + 0x20000000)

#define TAG_A		0x0800
#define TAG_B		0x1000
#define TAG_C		0x1800
#define TAG_D		0x2000
#define TAG_E		0x2800

#define INSN_JR_RA	0x03e00008
#define INSN_ORI_V0	0x34020000

#define CCTL_CACHES	0x00000202	/* write back D-cache, invalidate both */
#define CCTL_IMEM_FILL	0x00000010	/* CCTL bit 4, on a 0 -> 1 edge */
#define CCTL_IMEM_OFF	0x00000020	/* CCTL bit 5, on a 0 -> 1 edge */

	.set	mips1

	/* IW base/top = the 16 KiB block at KSEG0 address \addr */
	.macro	set_iw addr
	li	$8, ((\addr) & 0x0fffc000)
	mtc3	$8, $0
	nop
	nop
	li	$8, (((\addr) & 0x0fffc000) + IMEM_SIZE - 1)
	mtc3	$8, $1
	nop
	nop
	.endm

	.macro	cctl val
	li	$8, \val
	mtc0	$8, $20
	nop
	nop
	.endm

	.macro	cctl_edge bit
	cctl	0
	cctl	\bit
	.endm

	/* new code in \blk, visible to instruction fetches from SDRAM */
	.macro	fill blk, tag
	li	$4, \blk
	li	$5, \tag
	jal	fill_block
	cctl_edge CCTL_CACHES
	.endm

	/* check \n: the functions of \blk return tag \tag */
	.macro	expect_run n, blk, tag
	li	$4, \blk
	li	$5, \tag
	li	$6, \n
	jal	run_block
	.endm

	/* check \n: \blk reads as the functions of tag \tag */
	.macro	expect_load n, blk, tag
	li	$4, \blk
	li	$5, \tag
	li	$6, \n
	jal	load_block
	.endm

	.text
	.globl	_start
	.ent	_start
_start:
	/* COP3 usable, as _imem_dmem_init does */
	mfc0	$8, $12
	li	$9, 0x80000000
	or	$8, $8, $9
	mtc0	$8, $12
	nop
	nop

	cctl_edge CCTL_IMEM_OFF
	fill	BLK_W, TAG_A
	fill	BLK_V, TAG_B

	/* 1: window off, code runs from SDRAM */
	expect_run '1', BLK_W, TAG_A

	set_iw	BLK_W
	cctl_edge CCTL_IMEM_FILL
	cctl	0

	/* 2: the fill copied the SDRAM; 3: writing the SDRAM does not reach it */
	expect_run '2', BLK_W, TAG_A
	fill	BLK_W, TAG_C
	expect_run '3', BLK_W, TAG_A

	/* 4: loads in the window read the SDRAM */
	expect_load '4', BLK_W, TAG_C

	/* 5: fetches through KSEG1 do not go through the window */
	expect_run '5', KSEG1(BLK_W), TAG_C

	/* 6: code outside the window is not affected */
	expect_run '6', BLK_V, TAG_B

	/* 7: a new 0 -> 1 edge fills again */
	cctl_edge CCTL_IMEM_FILL
	expect_run '7', BLK_W, TAG_C

	/* 8: without an edge there is no fill (bit 4 stays set all along) */
	li	$4, BLK_W
	li	$5, TAG_D
	jal	fill_block
	cctl	(CCTL_IMEM_FILL | CCTL_CACHES)
	cctl	CCTL_IMEM_FILL
	expect_run '8', BLK_W, TAG_C

	/* 9: the window off, the new code runs from SDRAM */
	cctl_edge CCTL_IMEM_OFF
	expect_run '9', BLK_W, TAG_D

	/* A, B, C: the window over V, with W back to SDRAM */
	set_iw	BLK_V
	cctl_edge CCTL_IMEM_FILL
	expect_run 'A', BLK_V, TAG_B
	fill	BLK_V, TAG_E
	expect_run 'B', BLK_V, TAG_B
	expect_run 'C', BLK_W, TAG_D

	/* D: a block that starts in SDRAM and falls into the window */
	li	$8, (BLK_V - 8)
	sw	$0, 0($8)
	sw	$0, 4($8)
	cctl_edge CCTL_CACHES
	li	$6, 'D'
	li	$25, (BLK_V - 8)
	jalr	$25
	li	$9, TAG_B
	bne	$2, $9, fail

	/*
	 * E: IW top ends the window, here after 9 KiB. The page of 4 KiB it ends
	 * in runs I-MEM (B) below that address and SDRAM (E) from it on.
	 */
	li	$8, ((BLK_V & 0x0fffc000) + 0x23ff)
	mtc3	$8, $1
	nop
	nop
	li	$6, 'E'
	li	$25, (BLK_V + 0x23f8)
	jalr	$25
	li	$9, (TAG_B | (0x23f8 / 8))
	bne	$2, $9, fail
	li	$25, (BLK_V + 0x2400)
	jalr	$25
	li	$9, (TAG_E | (0x2400 / 8))
	bne	$2, $9, fail

	/* F: a fill copies the window only, the rest of I-MEM keeps B */
	cctl_edge CCTL_IMEM_FILL
	set_iw	BLK_V
	li	$6, 'F'
	li	$25, (BLK_V + 0x23f8)
	jalr	$25
	li	$9, (TAG_E | (0x23f8 / 8))
	bne	$2, $9, fail
	li	$25, (BLK_V + 0x2400)
	jalr	$25
	li	$9, (TAG_B | (0x2400 / 8))
	bne	$2, $9, fail

	cctl_edge CCTL_IMEM_OFF
	cctl	0
	la	$4, msg_pass
	jal	puts
hang:
	b	hang
	.end	_start

/* fill_block($4 = block, $5 = tag) */
	.ent	fill_block
fill_block:
	li	$9, INSN_JR_RA
	li	$10, INSN_ORI_V0
	or	$10, $10, $5
	li	$11, (IMEM_SIZE / 8)
1:
	sw	$9, 0($4)
	sw	$10, 4($4)
	addiu	$4, $4, 8
	addiu	$10, $10, 1
	addiu	$11, $11, -1
	bnez	$11, 1b
	jr	$31
	.end	fill_block

/* run_block($4 = block, $5 = tag, $6 = check name, one ASCII character) */
	.ent	run_block
run_block:
	move	$16, $31
	li	$11, (IMEM_SIZE / 8)
1:
	move	$25, $4
	jalr	$25
	bne	$2, $5, fail
	addiu	$4, $4, 8
	addiu	$5, $5, 1
	addiu	$11, $11, -1
	bnez	$11, 1b
	jr	$16
	.end	run_block

/* load_block($4 = block, $5 = tag, $6 = check name, one ASCII character) */
	.ent	load_block
load_block:
	li	$9, INSN_JR_RA
	li	$10, INSN_ORI_V0
	or	$10, $10, $5
	li	$11, (IMEM_SIZE / 8)
1:
	lw	$12, 0($4)
	bne	$12, $9, fail
	lw	$12, 4($4)
	bne	$12, $10, fail
	addiu	$4, $4, 8
	addiu	$10, $10, 1
	addiu	$11, $11, -1
	bnez	$11, 1b
	jr	$31
	.end	load_block

/* fail($6 = check name): leave the window off, report, loop */
	.ent	fail
fail:
	cctl_edge CCTL_IMEM_OFF
	la	$4, msg_fail
	jal	puts
	move	$4, $6
	jal	putc
	li	$4, '\n'
	jal	putc
	b	hang
	.end	fail

/* putc($4 = character) */
	.ent	putc
putc:
	li	$8, UART0
1:
	lbu	$9, UART_LSR($8)
	andi	$9, $9, UART_LSR_THRE
	beqz	$9, 1b
	sb	$4, 0($8)
	jr	$31
	.end	putc

/* puts($4 = NUL-terminated string) */
	.ent	puts
puts:
	li	$8, UART0
1:
	lbu	$10, 0($4)
	beqz	$10, 3f
2:
	lbu	$9, UART_LSR($8)
	andi	$9, $9, UART_LSR_THRE
	beqz	$9, 2b
	sb	$10, 0($8)
	addiu	$4, $4, 1
	b	1b
3:
	jr	$31
	.end	puts

	.section .rodata
msg_pass:
	.asciz	"imem: PASS\n"
msg_fail:
	.asciz	"imem: FAIL "
