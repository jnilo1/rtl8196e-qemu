/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * window-probe.c — what I-MEM, D-MEM and the D-cache do on a board, where no
 * source says it.
 *
 * Bare-metal, loaded in RAM at 0x80100000 and started from the bootloader's
 * prompt (README.md). It never touches the flash. It reports, it does not
 * judge: window-probe.expected is what the QEMU model answers, and a line that
 * differs on a board corrects the model.
 *
 * Method. A block of memory is filled with functions of two instructions,
 * "jr $31; ori $2, $0, tag | index". Each copy a fetch or a load could reach
 * (SDRAM behind the window, SDRAM elsewhere, on-chip RAM) holds another tag,
 * so the answer names the copy: a letter per sampled offset, or '?' for
 * anything else. Every copy holds valid functions, so a surprise is a wrong
 * letter, not a crash. The c lines use it on the D-cache: an uncached load
 * tells whether a store went to memory or stayed in a line.
 *
 * The t lines are times per loop turn, in ns, from timer 1. Lines of a kind
 * share the same instructions, so differences between them are cache costs.
 * QEMU's own values there mean nothing.
 *
 * The two windows are never on together: a kernel that overlapped them hung.
 * The watchdog is armed all along and kicked before each line, so a hang
 * resets the board; the last line printed names the culprit. The end is a
 * watchdog reset too, into the normal boot.
 */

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

/* No two samples share a D-cache line, no more than two share a set. */
static const unsigned short sample[] = { 0x0, 0x808, 0x1ff8, 0x2010, 0x3ff8 };

static void letter(u32 v, u32 offset)
{
	put(' ');
	if ((v & 0x7ff) == offset / 8 && v >> 11 >= 1 && v >> 11 <= 26)
		put('A' - 1 + (v >> 11));
	else
		put('?');
}

static void run(u32 base, u32 size)
{
	unsigned int i;

	for (i = 0; i < 5; i++)
		if (sample[i] < size)
			letter(((u32 (*)(void))(base + sample[i]))(), sample[i]);
	puts_("\n");
}

static void load(u32 base, u32 size)
{
	unsigned int i;
	u32 v;

	for (i = 0; i < 5; i++)
		if (sample[i] < size) {
			v = REG32(base + sample[i] + 4);
			letter(v >> 16 == 0x3402 ? v & 0xffff : 0, sample[i]);
		}
	puts_("\n");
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

/* I-MEM on over W holding A; SDRAM behind it C, SDRAM of V B. */
static void imem_start(void)
{
	edge(IMEM_OFF);
	fill(W, IMEM_SIZE, 'A');
	fill(V, IMEM_SIZE, 'B');
	iw(W, IMEM_SIZE);
	edge(IMEM_FILL);
	fill(W, IMEM_SIZE, 'C');
}

/* D-MEM on over W holding C; SDRAM behind it A, SDRAM of V B. */
static void dmem_start(void)
{
	edge(DMEM_OFF);
	fill(W, IMEM_SIZE, 'A');
	fill(V, IMEM_SIZE, 'B');
	dw(W, DMEM_SIZE);
	edge(DMEM_ON);
	fill(W, DMEM_SIZE, 'C');
}

static void imem_probes(void)
{
	unsigned int i;

	imem_start();
	name("i01 IW base, top read back:            ");
	hex(mfc3(0));
	put(' ');
	hex(mfc3(1));
	puts_("\n");
	name("i02 run, KSEG0 (I-MEM A, SDRAM C):     ");
	run(W, IMEM_SIZE);
	name("i03 run, KSEG1:                        ");
	run(K1(W), IMEM_SIZE);
	name("i04 load, KSEG0:                       ");
	load(W, IMEM_SIZE);
	name("i05 load, KSEG1:                       ");
	load(K1(W), IMEM_SIZE);
	name("i06 run after the window (SDRAM B):    ");
	run(V, IMEM_SIZE);

	name("i07 run after uncached stores of D:    ");
	fill(K1(W), IMEM_SIZE, 'D');
	run(W, IMEM_SIZE);

	name("i08 top cut to 8 KiB while on:         ");
	imem_start();
	iw(W, IMEM_SIZE / 2);
	edge(CACHES);
	run(W, IMEM_SIZE);

	name("i09 F filled with a top of 8 KiB:      ");
	edge(IMEM_OFF);
	fill(W, IMEM_SIZE, 'F');
	edge(IMEM_FILL);
	fill(W, IMEM_SIZE, 'C');
	run(W, IMEM_SIZE);

	/* the I-MEM held A; what it still holds of it was not copied */
	name("i16 the same, top then back to 16 KiB: ");
	iw(W, IMEM_SIZE);
	edge(CACHES);
	run(W, IMEM_SIZE);

	name("i17 top at 0x8ff:                      ");
	imem_start();
	iw(W, 0x900);
	edge(CACHES);
	run(W, IMEM_SIZE);

	imem_start();
	iw(V, IMEM_SIZE);
	edge(CACHES);
	name("i10 base moved while on, new place:    ");
	run(V, IMEM_SIZE);
	name("i11 base moved while on, old place:    ");
	run(W, IMEM_SIZE);

	name("i12 off (SDRAM C):                     ");
	imem_start();
	edge(IMEM_OFF);
	edge(CACHES);
	run(W, IMEM_SIZE);

	/* the bit stays at 1 while the SDRAM changes from C to D */
	name("i13 fill bit held, SDRAM then D:       ");
	imem_start();
	cctl(IMEM_FILL);
	store(W, IMEM_SIZE, 'D');
	cctl(IMEM_FILL | CACHES);
	cctl(IMEM_FILL);
	run(W, IMEM_SIZE);
	cctl(0);

	/* C is in SDRAM; E only in dirty D-cache lines when the fill starts */
	name("i14 fill with E dirty in the D-cache:  ");
	imem_start();
	for (i = 0; i < 5; i++) {
		(void)REG32(W + sample[i]);
		REG32(W + sample[i] + 4) = 0x34020000 | tag('E') | sample[i] / 8;
	}
	edge(IMEM_FILL);
	edge(CACHES);
	run(W, IMEM_SIZE);
	edge(IMEM_OFF);
	edge(CACHES);
	name("i18 base 00201234 read back:           ");
	mtc3(0, 0x00201234);
	hex(mfc3(0));
	puts_("\n");
}

static void dmem_probes(void)
{
	dmem_start();
	name("d01 DW base, top read back:            ");
	hex(mfc3(4));
	put(' ');
	hex(mfc3(5));
	puts_("\n");
	name("d02 load, KSEG0 (D-MEM C, SDRAM A):    ");
	load(W, DMEM_SIZE);
	name("d03 run, KSEG0:                        ");
	run(W, DMEM_SIZE);
	name("d04 run, KSEG1:                        ");
	run(K1(W), DMEM_SIZE);

	name("d05 top cut to 4 KiB while on:         ");
	dw(W, DMEM_SIZE / 2);
	edge(CACHES);
	load(W, DMEM_SIZE);

	name("d09 top at 0x8ff:                      ");
	dw(W, 0x900);
	edge(CACHES);
	load(W, DMEM_SIZE);

	dw(V, DMEM_SIZE);
	edge(CACHES);
	name("d06 base moved while on, new place:    ");
	load(V, DMEM_SIZE);
	name("d07 base moved while on, old place:    ");
	load(W, DMEM_SIZE);

	name("d08 off, base back (SDRAM A):          ");
	edge(DMEM_OFF);
	dw(W, DMEM_SIZE);
	edge(CACHES);
	load(W, DMEM_SIZE);
	name("d10 base 00201234 read back:           ");
	mtc3(4, 0x00201234);
	hex(mfc3(4));
	puts_("\n");
}

/*
 * Cached stores of E over C, on the five samples. c01: the line was not in the
 * cache; an uncached load then sees E if the store went to memory, C if it
 * allocated a line. c02 is the control: the line was loaded first, so a
 * write-back cache keeps E to itself and memory still says C, unless the
 * uncached load looks in the cache too. c04 and c05 settle it: the line is
 * dropped before memory is read, with and without that load in between.
 */
static void dcache_probes(void)
{
	unsigned int i;

	fill(W, IMEM_SIZE, 'C');
	name("c01 memory after a store miss of E:    ");
	for (i = 0; i < 5; i++)
		REG32(W + sample[i] + 4) = 0x34020000 | tag('E') | sample[i] / 8;
	load(K1(W), IMEM_SIZE);

	fill(W, IMEM_SIZE, 'C');
	name("c02 memory after a store hit of E:     ");
	for (i = 0; i < 5; i++) {
		(void)REG32(W + sample[i]);
		REG32(W + sample[i] + 4) = 0x34020000 | tag('E') | sample[i] / 8;
	}
	load(K1(W), IMEM_SIZE);
	name("c03 the same after a write-back:       ");
	edge(CACHES);
	load(K1(W), IMEM_SIZE);

	fill(W, IMEM_SIZE, 'C');
	name("c04 store hit, uncached load, dropped: ");
	for (i = 0; i < 5; i++) {
		(void)REG32(W + sample[i]);
		REG32(W + sample[i] + 4) = 0x34020000 | tag('E') | sample[i] / 8;
		(void)REG32(K1(W) + sample[i] + 4);
		drop(W + sample[i]);
	}
	load(K1(W), IMEM_SIZE);

	fill(W, IMEM_SIZE, 'C');
	name("c05 store hit, dropped:                ");
	for (i = 0; i < 5; i++) {
		(void)REG32(W + sample[i]);
		REG32(W + sample[i] + 4) = 0x34020000 | tag('E') | sample[i] / 8;
		drop(W + sample[i]);
	}
	load(K1(W), IMEM_SIZE);
}

#define TURNS		65536u
#define HIT		0x0ff0u		/* 4 KiB of lines: all fit */
#define MISS		0x3ff0u		/* 16 KiB, visited in turn: none stays */
#define NEXT		0x10u		/* the following line */
#define FAR		0x1830u		/* another one; odd, so all are visited */

static __attribute__((noinline)) u32 loads(u32 step, u32 mask)
{
	u32 at = 0, n, v;

	for (n = TURNS; n; n--) {
		v = REG32(W + at);
		at = (at + step) & mask;
		/* wait for the load; a sum in C went through the stack */
		__asm__ volatile("addu $0, %0, $0" : : "r"(v));
	}
	return 0;
}

static __attribute__((noinline)) u32 stores(u32 step, u32 mask)
{
	u32 at = 0, n;

	for (n = TURNS; n; n--) {
		REG32(W + at) = n;
		at = (at + step) & mask;
	}
	return 0;
}

static __attribute__((noinline)) u32 updates(u32 step, u32 mask)
{
	u32 at = 0, n;

	for (n = TURNS; n; n--) {
		REG32(W + at) = REG32(W + at) + n;
		at = (at + step) & mask;
	}
	return 0;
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

static void timed(const char *s, u32 (*walk)(u32, u32), u32 step, u32 mask)
{
	u32 div = REG32(CDBR) >> 16, start, ticks, tenths;

	name(s);
	edge(CACHES);
	if (mask == HIT)
		loads(step, mask);	/* a store alone would not load them */
	walk(step, mask);		/* warm: the state each turn leaves */
	start = REG32(TC1CNT) >> 4;
	walk(step, mask);
	ticks = ((REG32(TC1CNT) >> 4) - start) & 0x0fffffff;
	/* a tick is div / 200 MHz */
	tenths = ticks * (div ? div : 1) * 5 / (TURNS / 10);
	decimal(tenths / 10);
	put('.');
	put('0' + tenths % 10);
	puts_("\n");
}

static void time_probes(void)
{
	timed("t01 load hit:                          ", loads, FAR, HIT);
	timed("t02 load miss, far line:               ", loads, FAR, MISS);
	timed("t03 load miss, next line:              ", loads, NEXT, MISS);
	timed("t04 store hit:                         ", stores, FAR, HIT);
	timed("t05 store over 16 KiB, far line:       ", stores, FAR, MISS);
	timed("t06 store over 16 KiB, next line:      ", stores, NEXT, MISS);
	timed("t07 load and store, hit:               ", updates, FAR, HIT);
	timed("t08 load miss and store, far line:     ", updates, FAR, MISS);
	timed("t09 load miss and store, next line:    ", updates, NEXT, MISS);
}

void probe(void)
{
	int round;

	kick();
	edge(IMEM_OFF);
	edge(DMEM_OFF);
	edge(CACHES);
	puts_("\nwindow-probe 3\n");
	name("PRId, CP0 $6 (Wired?):                 ");
	hex(mfc0(15));
	put(' ');
	hex(mfc0(6));
	puts_("\n");
	/* timer 1 free-running; the divider is left alone, the watchdog uses it */
	name("CDBR:                                  ");
	hex(REG32(CDBR));
	puts_("\n");
	REG32(TC1DATA) = 0xfffffff0;
	REG32(TCCNR) = REG32(TCCNR) | TC1_ON;
	for (round = 1; round <= 2; round++) {
		puts_("round ");
		put('0' + round);
		puts_("\n");
		imem_probes();
		dmem_probes();
		dcache_probes();
		time_probes();
	}
	/* Last: the SDK calls bit 6 "I-MEM on"; nothing here has ever set it. */
	name("i15 off, then CCTL bit 6 (I-MEM A):    ");
	imem_start();
	edge(IMEM_OFF);
	edge(IMEM_BIT6);
	edge(CACHES);
	run(W, IMEM_SIZE);
	edge(IMEM_OFF);
	edge(CACHES);
	puts_("window-probe: end, watchdog reset\n");
	REG32(WDTCNR) = 0;
}
