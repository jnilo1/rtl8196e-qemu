/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * probe.h - what the board probes share: start, console, watchdog, and memory
 * filled with functions that name the copy they were fetched or loaded from.
 */
#ifndef PROBE_H
#define PROBE_H

typedef unsigned int u32;

#define UART0		0xb8002000u
#define WDTCNR		0xb800311cu
#define WDT_HALT	0xa5a40000u	/* the values of the gateway's bootloader */
#define WDT_ARM		0x00a40000u

#define TC1DATA		0xb8003104u
#define TC1CNT		0xb800310cu
#define TCCNR		0xb8003110u
#define CDBR		0xb8003118u
#define TC1_ON		0x30000000u	/* enabled, periodic */

#define W		0x80200000u	/* the block under the window */
#define V		0x80204000u	/* the 16 KiB after it */
#define K1(a)		((a) + 0x20000000u)
#define PHYS(a)		((a) & 0x1fffffffu)
#define IMEM_SIZE	0x4000u
#define DMEM_SIZE	0x2000u

#define CACHES		0x202u		/* write back D-cache, invalidate both */
#define IMEM_FILL	0x010u
#define IMEM_OFF	0x020u
#define IMEM_BIT6	0x040u
#define DMEM_ON		0x400u
#define DMEM_OFF	0x800u

#define REG32(a)	(*(volatile u32 *)(a))
#define str(x)		#x
#define mtc3(reg, v)	__asm__ volatile("mtc3 %0, $" str(reg) "\n\tnop\n\tnop" : : "r"(v))
#define mfc3(reg) ({ u32 v_; \
	__asm__ volatile("mfc3 %0, $" str(reg) "\n\tnop\n\tnop" : "=r"(v_)); v_; })
/* cache 0x11: drop the D-cache line, dirty or not */
#define drop(a)		__asm__ volatile(".set push\n\t.set mips3\n\tcache 0x11, 0(%0)\n\t" \
	".set pop\n\tnop\n\tnop" : : "r"(a))
#define mfc0(reg) ({ u32 v_; \
	__asm__ volatile("mfc0 %0, $" str(reg) "\n\tnop\n\tnop" : "=r"(v_)); v_; })

/* First in .text: J 80100000 lands here. CU3 on, interrupts off. */
__asm__(
"	.text\n"
"	.globl	_start\n"
"	.ent	_start\n"
"_start:\n"
"	mfc0	$8, $12\n"
"	li	$9, 0x80000001\n"
"	or	$8, $8, $9\n"
"	xori	$8, $8, 1\n"
"	mtc0	$8, $12\n"
"	nop\n"
"	nop\n"
"	li	$29, 0x80180000\n"
"	jal	probe\n"
"1:	b	1b\n"
"	.end	_start\n");

static void put(char c)
{
	while (!(*(volatile unsigned char *)(UART0 + 0x14) & 0x20))
		;
	*(volatile unsigned char *)UART0 = c;
}

static void puts_(const char *s)
{
	for (; *s; s++) {
		if (*s == '\n')
			put('\r');
		put(*s);
	}
}

static void hex(u32 v)
{
	int i;

	for (i = 28; i >= 0; i -= 4)
		put("0123456789abcdef"[(v >> i) & 15]);
}

static void kick(void)
{
	REG32(WDTCNR) = WDT_HALT;
	REG32(WDTCNR) = WDT_ARM;
}

static __attribute__((noinline)) void cctl(u32 v)
{
	__asm__ volatile("mtc0 %0, $20\n\tnop\n\tnop\n\tnop\n\tnop" : : "r"(v));
}

/* One command on its 0 -> 1 edge, back to 0 as the kernel leaves it. */
static void edge(u32 bit)
{
	cctl(0);
	cctl(bit);
	cctl(0);
}

static u32 tag(char c)
{
	return (u32)(c - 'A' + 1) << 11;
}

/* Fill size bytes of functions tagged c, without any cache operation. */
static void store(u32 base, u32 size, char c)
{
	u32 i;

	for (i = 0; i < size / 8; i++) {
		REG32(base + 8 * i) = 0x03e00008;
		REG32(base + 8 * i + 4) = 0x34020000 | tag(c) | i;
	}
}

static void fill(u32 base, u32 size, char c)
{
	store(base, size, c);
	edge(CACHES);
}

static void name(const char *s)
{
	kick();
	puts_(s);
}

static void iw(u32 base, u32 size)
{
	mtc3(0, PHYS(base));
	mtc3(1, PHYS(base) + size - 1);
}

static void dw(u32 base, u32 size)
{
	mtc3(4, PHYS(base));
	mtc3(5, PHYS(base) + size - 1);
}

#endif
