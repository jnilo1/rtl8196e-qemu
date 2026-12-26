/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * core-probe.c — the straps and clocks, the order of the eight Lexra vectored
 * interrupts (LOPI), ll/sc in kernel mode and against DMA, and which status bit
 * says that receive buffers ran out.
 *
 * Bare-metal, loaded and started like window-probe (README.md), RAM only. Of
 * the flash it uses the read command (0x03) alone, to time its clock. The r
 * lines need broadcast frames on the board's network (README.md); one frame of
 * 60 bytes leaves the board.
 *
 * k01 to k03 are read before anything is changed. After a power-on they hold
 * what a cold start leaves there, which no kernel log can show once the board
 * has been reset by its watchdog.
 *
 * The J command of a gateway's bootloader resets the switch and turns its PHYs
 * off, so the probe sets it up again, as dma-probe does.
 *
 * A line is printed before its step, so the last one names a hang; the watchdog
 * ends it.
 */

#include "probe.h"

#define TC0DATA		0xb8003100u
#define TCIR		0xb8003114u
#define TC0_ON		0xc0000000u	/* enabled, periodic */
#define TCIR_IE		0xc0000000u
#define TCIR_IP		0x30000000u
#define GIMR		0xb8003000u
#define GISR		0xb8003004u
#define IRR1		0xb800300cu
#define TIMERS		0x300u		/* sources 8 and 9 */

#define SFCR		0xb8001200u
#define SFCSR		0xb8001208u
#define SFDR		0xb800120cu
#define SF_READY	0x08000000u

#define CPUICR		0xb8010000u
#define CPURPDCR0	0xb8010004u
#define CPURMDCR0	0xb801001cu
#define CPUTPDCR0	0xb8010020u
#define CPUIIMR		0xb8010028u
#define CPUIISR		0xb801002cu
#define SIRR		0xbb804204u
#define ICR_RUN		0xc4010000u	/* TXCMD, RXCMD, 2 KiB mbufs, no CRC */
#define TXFD		0x00800000u
#define CLOCKS		0xb8000010u	/* bit 11: the switch runs, 27: may change */
#define TABLES		0xbb000000u	/* type << 16, entry << 5 */
#define PCRP(port)	(0xbb804104u + 4 * (port))
#define PSRP(port)	(0xbb804128u + 4 * (port))
#define MDCIOCR		0xbb804004u
#define MDCIOSR		0xbb804008u
#define CSCR		0xbb804048u
#define MEMCR		0xbb804234u
#define TEACR		0xbb804400u
#define MSCR		0xbb804410u
#define SWTCR0		0xbb804418u
#define PLITIMR		0xbb804420u
#define FFCR		0xbb804428u
#define QNUMCR		0xbb804754u
#define VCR0		0xbb804a00u
#define PVCR(port)	(0xbb804a08u + 4 * ((port) / 2))
#define TBL_CTRL	0xbb804d00u
#define TBL_ADDR	0xbb804d08u
#define TBL_DATA	0xbb804d20u
#define TLU_START	0x00040000u
#define TLU_READY	0x00080000u
#define T_L2		0u
#define T_NETIF		4u
#define T_VLAN		6u
#define PORTS		0x1fu		/* the five jacks */
#define CPU_PORT	0x20u
#define VID		1u

/* MAC and address of the bootloader: the computer may still have them */
#define MAC_HIGH	0x56c0u
#define MAC_LOW		0xa80106e8u

#define OWN		1u		/* the switch holds the entry */
#define WRAP		2u

#define VECTORS		0x80210000u	/* LOPI entries, 8 bytes each */
#define WORD		0x80218000u	/* what ll and sc work on */
#define DESC		0xa0220000u	/* rings and descriptors, uncached */
#define BUFFERS		0xa0230000u
#define TX_RING		(DESC + 0x00)
#define RX_RING		(DESC + 0x20)
#define MB_RING		(DESC + 0x40)
#define SLOTS		4

#define REG16(a)	(*(volatile unsigned short *)(a))
#define REG8(a)		(*(volatile unsigned char *)(a))

#define mtc0(reg, v)	__asm__ volatile("mtc0 %0, $" str(reg) "\n\tnop\n\tnop\n\tnop" : : "r"(v))
#define mtlxc0(reg, v)	__asm__ volatile("mtlxc0 %0, $" str(reg) "\n\tnop\n\tnop\n\tnop" : : "r"(v))
#define mflxc0(reg) ({ u32 v_; \
	__asm__ volatile("mflxc0 %0, $" str(reg) "\n\tnop\n\tnop" : "=r"(v_)); v_; })
#define ST_CU		0x90000000u	/* CU3, CU0; BEV and IEc clear */

/*
 * The vectors, copied to their places by install(). An interrupt leaves its
 * name in $27, IP8 to IP15 as 8 to 15, the general vector as Cause with bit 31
 * set, and returns with interrupts off: the first one taken is the answer.
 */
__asm__(
"	.text\n"
"	.set	push\n"
"	.set	noreorder\n"
"	.set	noat\n"
"	.globl	lopi_stub\n"
"lopi_stub:\n"
"	j	back\n"
"	 li	$27, 8\n"
"	j	back\n"
"	 li	$27, 9\n"
"	j	back\n"
"	 li	$27, 10\n"
"	j	back\n"
"	 li	$27, 11\n"
"	j	back\n"
"	 li	$27, 12\n"
"	j	back\n"
"	 li	$27, 13\n"
"	j	back\n"
"	 li	$27, 14\n"
"	j	back\n"
"	 li	$27, 15\n"
"	.globl	general_stub\n"
"general_stub:\n"
"	mfc0	$27, $13\n"
"	lui	$26, 0x8000\n"
"	nop\n"
"	or	$27, $27, $26\n"
"	j	back\n"
"	 nop\n"
"back:\n"
"	mfc0	$26, $12\n"
"	nop\n"
"	nop\n"
"	ori	$26, $26, 4\n"
"	xori	$26, $26, 4\n"
"	mtc0	$26, $12\n"
"	nop\n"
"	nop\n"
"	nop\n"
"	mfc0	$26, $14\n"
"	nop\n"
"	nop\n"
"	jr	$26\n"
"	 rfe\n"
"	.set	pop\n");

extern const u32 lopi_stub[], general_stub[];

static void install(void)
{
	u32 i;

	edge(CACHES);
	for (i = 0; i < 16; i++)
		REG32(K1(VECTORS) + 4 * i) = lopi_stub[i];
	for (i = 0; i < 6; i++)
		REG32(0xa0000080u + 4 * i) = general_stub[i];
	edge(CACHES);
	mtc0(12, ST_CU);
}

static u32 now(void)
{
	return REG32(TC1CNT) >> 4;
}

static u32 divider(void)
{
	u32 div = REG32(CDBR) >> 16;

	return div ? div : 1;
}

static void free_timer(void)
{
	REG32(TCCNR) = 0;
	REG32(TCIR) = TCIR_IP;
	REG32(TC1DATA) = 0xfffffff0;
	REG32(TCCNR) = TC1_ON;
}

/* For waiting loops: the watchdog, about 1.2 s, must only end a hang. */
static int within(u32 start, u32 ms)
{
	kick();
	return ((now() - start) & 0x0fffffff) < ms * (200000 / divider());
}

static void pause(u32 ms)
{
	u32 start = now();

	while (within(start, ms))
		;
}

static void digit(u32 v)
{
	put("0123456789abcdef"[v & 15]);
}

static void decimal(u32 v)
{
	char s[10];
	int i = 0;

	do {
		s[i++] = '0' + v % 10;
		v /= 10;
	} while (v);
	while (i)
		put(s[--i]);
}

static void words(u32 at, u32 n)
{
	for (; n; n--, at += 4) {
		put(' ');
		hex(REG32(at));
	}
	puts_("\n");
}

static void registers(void)
{
	name("k01 id, revision, straps, status, clock:");
	words(0xb8000000, 5);
	name("k02 b8000048, 88, 8c; WDTCNR first:     ");
	put(' ');
	hex(REG32(DESC - 4));		/* saved by probe() */
	puts_(" ");
	hex(REG32(0xb8000048));
	words(0xb8000088, 2);
	name("k03 memory controller, from b8001000:  ");
	words(0xb8001000, 4);
	name("k04 b8001040, 50; SFCR, SFCSR:         ");
	put(' ');
	hex(REG32(0xb8001040));
	put(' ');
	hex(REG32(0xb8001050));
	put(' ');
	hex(REG32(SFCR));
	words(SFCSR, 1);
}

/* Two instructions a turn, both in the I-cache; the branch is taken */
static __attribute__((noinline)) void turns(u32 n)
{
	__asm__ volatile(
		".set push\n\t.set noreorder\n"
		"1:	bnez	%0, 1b\n"
		"	 addiu	%0, %0, -1\n"
		"	.set pop" : "+r"(n));
}

static void cpu_clock(void)
{
	u32 start, ticks;

	name("k05 CPU, in units of 0.1 MHz:          ");
	turns(1000);
	start = now();
	turns(20000000);
	ticks = (now() - start) & 0x0fffffff;
	/* 40 M cycles in ticks * div / 200 us */
	put(' ');
	decimal(ticks ? 400000000u / (ticks * divider() / 200) : 0);
	puts_("\n");
}

static void sf_ready(void)
{
	while (!(REG32(SFCSR) & SF_READY))
		;
}

/* Tenths of a ns for a read of len bytes, the flash clock divided by 2 * index + 2 */
#define READS		16384u

static u32 spi_time(u32 index, u32 len)
{
	u32 i, start, ticks;

	kick();
	sf_ready();
	REG32(SFCSR) = 0xc0000000u | SF_READY;
	sf_ready();
	REG32(SFCR) = index << 29 | 3u << 27 | 31u << 22;
	sf_ready();
	REG32(SFCSR) = 0x40000000u | 3u << 28 | SF_READY;	/* CS0 low, 4 bytes */
	REG32(SFDR) = 0x03000000;				/* read from 0 */
	sf_ready();
	REG32(SFCSR) = 0x40000000u | (len - 1) << 28 | SF_READY;
	(void)REG32(SFDR);
	start = now();
	for (i = READS; i; i--) {
		sf_ready();
		(void)REG32(SFDR);
	}
	ticks = (now() - start) & 0x0fffffff;
	sf_ready();
	REG32(SFCSR) = 0xc0000000u | SF_READY;
	/* a tick is 5 * div ns */
	return ticks * divider() / (READS / 50);
}

static void tenths(u32 v)
{
	put(' ');
	if (v >> 31) {			/* QEMU's times mean nothing */
		puts_("-");
		return;
	}
	decimal(v / 10);
	put('.');
	digit(v % 10);
}

/*
 * k06: reads of 4 bytes for each divider, 16 down to 4. k07: reads of 1 to 4
 * bytes at 16. A byte is 8 flash clocks, so one more byte at 16 is 128 periods
 * of the parent clock: 640 ns at 200 MHz, 819 at 156.25. The step of k06 is 64
 * periods only if the controller adds no clock of its own; k07 tells.
 */
static void spi_clock(void)
{
	u32 old = REG32(SFCR), i;

	name("k06 ns, 4 bytes, clock / 16 to 4:     ");
	for (i = 7; i; i--)
		tenths(spi_time(i, 4));
	name("\nk07 ns, 1 to 4 bytes, clock / 16:     ");
	for (i = 1; i <= 4; i++)
		tenths(spi_time(7, i));
	puts_("\n");
	sf_ready();
	REG32(SFCR) = old;
}

/* Interrupts on for a few instructions: the first one taken, or 0. */
static u32 taken(void)
{
	u32 id, t;

	__asm__ volatile(
		".set push\n\t.set noreorder\n"
		"	move	$27, $0\n"
		"	mfc0	%1, $12\n"
		"	nop\n	nop\n"
		"	ori	%1, %1, 1\n"
		"	mtc0	%1, $12\n"
		"	nop\n	nop\n	nop\n	nop\n	nop\n	nop\n	nop\n	nop\n"
		"	mfc0	%1, $12\n"
		"	nop\n	nop\n"
		"	ori	%1, %1, 1\n"
		"	xori	%1, %1, 1\n"
		"	mtc0	%1, $12\n"
		"	nop\n	nop\n	nop\n"
		"	move	%0, $27\n"
		"	.set pop"
		: "=r"(id), "=&r"(t) : : "$26", "$27", "memory");
	return id;
}

/* Both timers expired and held: sources 8 and 9 stay up until acknowledged. */
static void timers_pending(void)
{
	REG32(GIMR) = 0;
	REG32(TCCNR) = 0;
	REG32(TC0DATA) = 200000 / divider() << 4;	/* 1 ms */
	REG32(TC1DATA) = 200000 / divider() << 4;	/* 1 ms */
	REG32(TCIR) = TCIR_IE | TCIR_IP;
	REG32(TCCNR) = TC0_ON | TC1_ON;
	while ((REG32(TCIR) & TCIR_IP) != TCIR_IP)
		;
}

/* Timer 0 on line a, timer 1 on line b, unmasked together */
static u32 race(u32 a, u32 b)
{
	u32 id;

	REG32(GIMR) = 0;
	REG32(IRR1) = b << 4 | a;
	REG32(GIMR) = TIMERS;
	(void)REG32(GIMR);
	__asm__ volatile("nop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop");
	id = taken();
	REG32(GIMR) = 0;
	(void)REG32(GIMR);
	return id;
}

/* The line that wins whichever timer is on it, '?' if the timer decides */
static void winner(u32 a, u32 b)
{
	u32 x = race(a, b), y = race(b, a);

	put(' ');
	if (x != y || !x) {
		put('?');
		hex(x);
		put('/');
		hex(y);
	} else if (x >> 31)
		puts_(x & 0x7c ? "exception" : "g");
	else
		digit(x);
}

static void lopi_probes(void)
{
	u32 a, b, irr1 = REG32(IRR1);

	name("l01 INTVEC, ESTATUS, all ones kept:    ");
	mtlxc0(2, 0xffffffffu);
	mtlxc0(0, 0xffffffffu);
	put(' ');
	hex(mflxc0(2));
	put(' ');
	hex(mflxc0(0));
	puts_("\n");
	mtlxc0(0, 0);
	mtlxc0(2, VECTORS);
	timers_pending();
	mtlxc0(0, 0x00ff0000u);
	mtc0(12, ST_CU | 0xfc00u);
	name("l02 IP8 alone, ECAUSE while it waits:  ");
	REG32(IRR1) = 0x88;
	REG32(GIMR) = TIMERS;
	(void)REG32(GIMR);
	put(' ');
	hex(mflxc0(1));
	put(' ');
	digit(taken());
	REG32(GIMR) = 0;
	puts_("\n");
	for (b = 9; b <= 15; b++) {
		name("l03 IP");
		decimal(b);
		puts_(b < 10 ? " " : "");
		puts_(" with each from IP8 up, wins:");
		puts_("  ");
		for (a = 8; a < b; a++)
			winner(a, b);
		puts_("\n");
	}
	/* g: the general vector, that is one of IP2 to IP7 */
	name("l04 IP8 with IP2 to IP7, wins:         ");
	for (a = 2; a <= 7; a++)
		winner(a, 8);
	puts_("\n");
	name("l05 IP15 with IP2 to IP7, wins:        ");
	for (a = 2; a <= 7; a++)
		winner(a, 15);
	puts_("\n");
	mtlxc0(0, 0);
	mtc0(12, ST_CU);
	REG32(TCIR) = TCIR_IP;
	REG32(IRR1) = irr1;
	free_timer();
}

/* ll from a, the instructions of between, sc of v to b: what sc answers */
#define LLSC(a, b, v, between, ...) ({ u32 r_ = (v), t_; \
	__asm__ volatile(".set push\n\t.set noreorder\n" \
		"	ll	%1, 0(%2)\n	nop\n" between \
		"	sc	%0, 0(%3)\n	nop\n	nop\n	.set pop" \
		: "+&r"(r_), "=&r"(t_) : "r"(a), "r"(b), ##__VA_ARGS__ \
		: "$8", "$26", "$27", "memory"); r_; })

static void llsc_line(const char *s, u32 base, u32 r)
{
	name(s);
	put(' ');
	hex(r);
	put(' ');
	hex(REG32(base));
	puts_("\n");
}

/* sc's answer, then the word: 11111111 before, 22222222 what sc writes */
static void llsc_probes(void)
{
	u32 r, u = K1(WORD);

	REG32(u) = 0x11111111;
	edge(CACHES);
	r = LLSC(WORD, WORD, 0x22222222, "");
	llsc_line("s01 ll, sc, cached:                    ", WORD, r);
	edge(CACHES);
	REG32(u) = 0x11111111;
	r = LLSC(u, u, 0x22222222, "");
	llsc_line("s02 the same, uncached:                ", u, r);
	REG32(u) = 0x11111111;
	r = LLSC(u, u, 0x22222222, "	li	$8, 0x3333\n	sw	$8, 0(%2)\n	nop\n");
	llsc_line("s03 a store to the word in between:    ", u, r);
	REG32(u) = 0x11111111;
	r = LLSC(u + 64, u, 0x22222222, "");
	llsc_line("s04 ll of another word, 64 bytes away: ", u, r);

	/* an interrupt between the two, in kernel mode */
	timers_pending();
	REG32(IRR1) = 0x77;
	REG32(GIMR) = TIMERS;
	(void)REG32(GIMR);
	REG32(u) = 0x11111111;
	__asm__ volatile("move $27, $0" : : : "$27");
	r = LLSC(u, u, 0x22222222,
		 "	mtc0	%4, $12\n	nop\n	nop\n	nop\n	nop\n	nop\n	nop\n",
		 "r"(ST_CU | 0x8001u));
	REG32(GIMR) = 0;
	mtc0(12, ST_CU);
	llsc_line("s05 an interrupt in between:           ", u, r);
	REG32(TCIR) = TCIR_IP;
	free_timer();
	REG32(u) = 0x11111111;
	r = LLSC(u, u, 0x22222222,
		 "	mtc0	%4, $12\n	nop\n	nop\n	nop\n	nop\n	nop\n	nop\n",
		 "r"(ST_CU | 0x8001u));
	mtc0(12, ST_CU);
	llsc_line("s06 the same without the interrupt:    ", u, r);
	REG32(u) = 0x11111111;
	r = LLSC(u, u, 0x22222222, "	rfe\n	nop\n	nop\n	nop\n");
	mtc0(12, ST_CU);
	llsc_line("s08 rfe alone in between:              ", u, r);
	REG32(u) = 0x11111111;
	r = LLSC(u, u, 0x22222222, "	li	$8, 0x3333\n	sc	$8, 0(%2)\n	nop\n	nop\n");
	llsc_line("s09 a second sc after one ll:          ", u, r);
}

/* Until the bits of mask read as want; a table engine that never answers shows
 * as no m lines. */
static void until(u32 reg, u32 mask, u32 want)
{
	u32 start = now();

	while ((REG32(reg) & mask) != want && within(start, 20))
		;
}

static void table(u32 type, u32 entry, u32 w0, u32 w1, u32 w2, u32 w3)
{
	u32 swtcr = REG32(SWTCR0), i;

	until(TBL_CTRL, 1, 0);
	REG32(SWTCR0) = swtcr | TLU_START;
	until(SWTCR0, TLU_READY, TLU_READY);
	REG32(TBL_DATA) = w0;
	REG32(TBL_DATA + 4) = w1;
	REG32(TBL_DATA + 8) = w2;
	REG32(TBL_DATA + 12) = w3;
	for (i = 16; i < 32; i += 4)
		REG32(TBL_DATA + i) = 0;
	REG32(TBL_ADDR) = TABLES + (type << 16) + (entry << 5);
	REG32(TBL_CTRL) = 9;
	until(TBL_CTRL, 1, 0);
	REG32(SWTCR0) = swtcr & ~(TLU_START | TLU_READY);
}

/* A static L2 entry to the CPU and to the ports. */
static void l2(u32 high, u32 low, u32 ports)
{
	u32 row = high >> 8 ^ high ^ low >> 24 ^ low >> 16 ^ low >> 8 ^ low;

	table(T_L2, (row & 0xff) << 2, high << 24 | low >> 8,
	      0x025e0000 | ports << 8 | high >> 8, 0, 0);
	/* the last MAC byte is in the row */
}

/* What rtl8196e_hw_init() and rtl8196e_hw_reprogram() do, for one VLAN of all
 * ports. */
static void switch_init(void)
{
	u32 i;

	REG32(CPUICR) = 0;
	REG32(CLOCKS) |= 1u << 27;
	REG32(CLOCKS) &= ~(1u << 11);
	pause(300);
	REG32(CLOCKS) |= 1u << 11;
	REG32(CLOCKS) &= ~(1u << 27);
	pause(50);
	REG32(MEMCR) = 0;
	REG32(MEMCR) = 0x7f;
	REG32(SIRR) = 4;				/* full reset */
	pause(300);
	for (i = 0; i < 3; i++)
		REG32(CPUICR + 0x30 + 4 * i) = 0;	/* every queue to ring 0 */
	for (i = 0; i < 1024; i++)
		table(T_L2, i, 0, 0, 0, 0);
	for (i = 0; i < 5; i++) {
		REG32(PCRP(i)) |= 9;			/* PHY interface, MAC reset */
		pause(1);
		REG32(PCRP(i)) &= ~8u;
		/* PHY i, register 0: negotiate again */
		REG32(MDCIOCR) = 1u << 31 | i << 24 | 0x3300;
		until(MDCIOSR, 1u << 31, 0);
	}
	for (i = 1; i < 16; i++)
		table(T_VLAN, i, 0, 0, 0, 0);
	table(T_VLAN, 0, VID << 20 | PORTS << 9 | PORTS | CPU_PORT, 0, 0, 0);
	for (i = 0; i < 6; i += 2)
		REG32(PVCR(i)) = VID << 16 | VID;
	for (i = 1; i < 8; i++)
		table(T_NETIF, i, 0, 0, 0, 0);
	table(T_NETIF, 0, MAC_LOW << 13 | VID << 1 | 1, MAC_HIGH << 13 | MAC_LOW >> 19,
	      (1500u & 7) << 29, 1500 >> 3);
	REG32(PLITIMR) &= ~0x3ffffu;
	REG32(MSCR) = (REG32(MSCR) & ~6u) | 1;		/* L2 only */
	REG32(TEACR) &= ~3u;
	REG32(SWTCR0) = (REG32(SWTCR0) & ~0x30000u) | 0x4000 | 0x1ff << 5;
	REG32(VCR0) &= ~0x1ffu;
	REG32(FFCR) |= 0xb;				/* what it does not know, to the CPU */
	REG32(CSCR) &= ~7u;
	REG32(QNUMCR) = (REG32(QNUMCR) & ~0x1fffffu) | 0x49249;
	for (i = 0; i < 6; i++)
		REG32(PCRP(i)) |= 0x30;			/* forwarding */
	l2(MAC_HIGH, MAC_LOW, 0);
	l2(0xffff, 0xffffffff, PORTS | CPU_PORT);
}

/* Descriptor n: a packet header and its mbuf, for the buffer n */
static u32 descriptor(u32 n, u32 len, u32 flags)
{
	u32 ph = DESC + 0x100 + 0x40 * n, mb = ph + 0x20, buf = BUFFERS + 0x800 * n, i;

	for (i = 0; i < 0x40; i += 4)
		REG32(ph + i) = 0;
	REG32(ph) = mb;
	REG16(ph + 4) = len;
	REG16(ph + 12) = flags;
	REG32(mb + 4) = ph;
	REG16(mb + 8) = len;
	REG8(mb + 10) = 0x9c;			/* used, external, header, last */
	REG32(mb + 12) = buf;
	REG32(mb + 16) = buf;
	REG16(mb + 20) = len ? len : 0x7f0;
	return ph;
}

static void stop(void)
{
	REG32(CPUICR) &= ~0xc0000000u;
	REG32(SIRR) = 0;
	pause(1);
}

/* Fresh rings; the switch gets the packet headers and the mbufs it is told to */
static void restart(u32 headers, u32 mbufs)
{
	u32 i, ph;

	stop();
	REG32(CPUIIMR) = 0;
	for (i = 0; i < SLOTS; i++) {
		u32 wrap = i == SLOTS - 1 ? WRAP : 0;

		ph = descriptor(i, 0, 0x9000);
		REG32(RX_RING + 4 * i) = ph | wrap | (headers ? OWN : 0);
		REG32(MB_RING + 4 * i) = (ph + 0x20) | wrap | (mbufs ? OWN : 0);
		REG32(TX_RING + 4 * i) = descriptor(SLOTS + i, 60, 0x8800) | wrap;
	}
	REG32(CPUTPDCR0) = TX_RING;
	for (i = 0; i < 6; i++)
		REG32(CPURPDCR0 + 4 * i) = RX_RING;
	REG32(CPURMDCR0) = MB_RING;
	REG32(CPUIISR) = REG32(CPUIISR);
	REG32(CPUICR) = ICR_RUN;
	REG32(SIRR) = 1;
}

static void link_up(void)
{
	u32 start = now(), i;

	name("n01 port status, once a link is up:    ");
	for (i = 0; i < 5; i++)			/* 5 s at most, and one more to settle */
		while (!(REG32(PSRP(i)) & 0x10) && within(start, 1000 * (i + 1)))
			;
	pause(1000);
	words(PSRP(0), 5);
}

/*
 * The switch clears OWN in a ring entry once it has read the frame: a DMA write
 * to a word of our choice. ll reads the entry, the frame leaves, sc follows. The
 * middle word is the entry as a load sees it just before sc.
 */
static void llsc_dma(void)
{
	u32 buf = BUFFERS + 0x800 * SLOTS, i, r, seen, ph;

	REG32(GIMR) = 0;
	switch_init();
	link_up();
	name("s07 a DMA write in between; before sc: ");
	restart(0, 0);
	for (i = 0; i < 60; i++)		/* broadcast, an experimental type */
		REG8(buf + i) = i < 6 ? 0xff : i == 6 ? 2 : 0;
	REG16(buf + 12) = 0x88b5;
	ph = DESC + 0x100 + 0x40 * SLOTS;
	REG8(ph + 15) = 0x3f;			/* every port, as the bootloader */
	pause(5);				/* the engines need it after a start */
	REG32(TX_RING) |= OWN;
	r = LLSC(TX_RING, TX_RING, 0x22222222,
		 "	sw	%5, 0(%4)\n	nop\n"
		 "	li	$8, 40000\n"		/* until OWN is clear, 5 ms at most */
		 "1:	lw	$26, 0(%2)\n	nop\n"
		 "	addiu	$8, $8, -1\n"
		 "	beqz	$8, 2f\n"
		 "	 andi	$27, $26, 1\n"
		 "	bnez	$27, 1b\n"
		 "	 nop\n"
		 "2:\n"
		 "	move	$8, $26\n"
		 "	sw	$8, 0(%6)\n	nop\n",
		 "r"(CPUICR), "r"(ICR_RUN | TXFD), "r"(DESC + 0x80));
	seen = REG32(DESC + 0x80);
	stop();
	put(' ');
	hex(r);
	put(' ');
	hex(seen);
	put(' ');
	hex(REG32(TX_RING));
	puts_("\n");
}

/*
 * Status bits gathered while broadcast frames come in, for three seconds. The
 * second word is the status right after it was cleared, still running.
 */
static void starve(const char *s, u32 headers, u32 mbufs)
{
	u32 seen = 0, again, start;

	name(s);
	restart(headers, mbufs);
	start = now();
	while (within(start, 3000))
		seen |= REG32(CPUIISR);
	REG32(CPUIISR) = 0xffffffff;
	again = REG32(CPUIISR);
	stop();
	put(' ');
	hex(seen);
	put(' ');
	hex(again);
	puts_("\n");
}

/* Buffers have run out: does bit of CPUIIMR raise the switch's interrupt? */
static void enable(u32 bit)
{
	put(' ');
	REG32(CPUIIMR) = 1u << bit;
	(void)REG32(CPUIIMR);
	pause(1);
	digit(REG32(GISR) >> 15 & 1);
	REG32(CPUIIMR) = 0;
	(void)REG32(CPUIIMR);
	pause(1);
	REG32(GISR) = 1u << 15;
}

static void enables(void)
{
	u32 start = now();

	name("r07 no buffer; IE 11, 16, 17, 11, 16:  ");
	restart(1, 0);
	while (within(start, 3000))
		;
	enable(11);
	enable(16);
	enable(17);
	enable(11);
	enable(16);
	put(' ');
	hex(REG32(CPUIISR));
	stop();
	puts_("\n");
}

static void runout_probes(void)
{
	name("r01 CPUIIMR, all ones kept:            ");
	REG32(GIMR) = 0;
	REG32(CPUIIMR) = 0xffffffff;
	put(' ');
	hex(REG32(CPUIIMR));
	REG32(CPUIIMR) = 0;
	puts_("\n");
	starve("r02 headers and buffers, 4 of each:    ", 1, 1);
	starve("r03 headers, no buffer:                ", 1, 0);
	starve("r04 buffers, no header:                ", 0, 1);
	starve("r05 neither:                           ", 0, 0);
	starve("r06 headers and buffers again:         ", 1, 1);
	enables();
}

void probe(void)
{
	REG32(DESC - 4) = REG32(WDTCNR);
	/* the divider of a gateway's bootloader, where nothing has set one */
	if (!(REG32(CDBR) >> 16))
		REG32(CDBR) = 0x000e0000;
	kick();
	REG32(GIMR) = 0;
	REG32(CPUIIMR) = 0;
	edge(CACHES);
	edge(IMEM_OFF);
	edge(DMEM_OFF);
	puts_("\ncore-probe 2\n");
	registers();
	free_timer();
	install();
	cpu_clock();
	spi_clock();
	lopi_probes();
	llsc_probes();
	llsc_dma();
	runout_probes();
	puts_("core-probe: end, watchdog reset\n");
	REG32(WDTCNR) = 0;
}
