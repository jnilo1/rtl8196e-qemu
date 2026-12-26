/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * cctl-probe.c - what bit 7 of CCTL does, alone and with bit 6. One header calls
 * the pair an I-cache lock, and bit 7 "IROM off"; no source describes it for
 * this chip, and no code here uses it.
 *
 * Bare-metal, from RAM, like window-probe.c, whose method it takes: a letter
 * names the copy that answered. It never touches the flash. Each question comes
 * with its control, the same steps without the bit. "raised" is 0, 1, 0;
 * "held" leaves the bit at 1 while the answer is taken.
 *
 *   m lines  does it turn I-MEM or D-MEM on or off
 *   f lines  does it drop the I-cache, or keep lines from being replaced
 *   d lines  does it drop the D-cache, or write it back
 *
 * QEMU has no cache: its f and d lines are those of a memory without one.
 */

#include "probe.h"

#define BIT7		0x080u
#define BITS76		0x0c0u
#define SAMPLES		5

static const unsigned short window[SAMPLES] = { 0x0, 0x808, 0xff8, 0x1010, 0x1ff8 };
/*
 * Sets of the I-cache (8 KiB a way) that this program's code does not reach,
 * one line each. build.sh checks the size of the code.
 */
static const unsigned short sets[SAMPLES] = { 0x1808, 0x1a10, 0x1c18, 0x1e00, 0x1ff8 };

/* D-cache lines in sets of their own (4 KiB a way), clear of the stack's. */
static const unsigned short lines[SAMPLES] = { 0x0, 0x208, 0x410, 0x1618, 0x1820 };

static void letter(u32 v, u32 offset)
{
	put(' ');
	if ((v & 0x7ff) == (offset / 8 & 0x7ff) && v >> 11 >= 1 && v >> 11 <= 26)
		put('A' - 1 + (v >> 11));
	else
		put('?');
}

static void show(const u32 *v, const unsigned short *at)
{
	int i;

	for (i = 0; i < SAMPLES; i++)
		letter(v[i], at[i]);
	puts_("\n");
}

static u32 call(u32 at)
{
	return ((u32 (*)(void))at)();
}

static u32 word(u32 at)
{
	u32 v = REG32(at + 4);

	return v >> 16 == 0x3402 ? v & 0xffff : 0;
}

/* All answers are taken before the first one is printed. */
static void run(u32 base, const unsigned short *at)
{
	u32 v[SAMPLES];
	int i;

	for (i = 0; i < SAMPLES; i++)
		v[i] = call(base + at[i]);
	cctl(0);
	show(v, at);
}

static void load(u32 base, const unsigned short *at)
{
	u32 v[SAMPLES];
	int i;

	for (i = 0; i < SAMPLES; i++)
		v[i] = word(base + at[i]);
	cctl(0);
	show(v, at);
}

/* Write back and drop the caches with "bits" at 1 all along. */
static void caches(u32 bits)
{
	cctl(bits);
	cctl(bits | CACHES);
	cctl(bits);
}

/* I-MEM on over W holding A, SDRAM behind it C; or D-MEM, the same letters. */
static void imem_start(void)
{
	edge(IMEM_OFF);
	fill(W, IMEM_SIZE, 'A');
	iw(W, IMEM_SIZE);
	edge(IMEM_FILL);
	fill(W, IMEM_SIZE, 'C');
}

static void dmem_start(void)
{
	edge(DMEM_OFF);
	fill(W, IMEM_SIZE, 'C');
	dw(W, DMEM_SIZE);
	edge(DMEM_ON);
	fill(W, DMEM_SIZE, 'A');
}

static void memories(void)
{
	imem_start();
	name("m01 I-MEM on (I-MEM A, SDRAM C):       ");
	caches(0);
	run(W, window);
	name("m02 the same, bit 7 raised:            ");
	edge(BIT7);
	caches(0);
	run(W, window);
	name("m03 the same, bit 7 held:              ");
	caches(BIT7);
	run(W, window);
	name("m04 the same, bits 7 and 6 raised:     ");
	edge(BITS76);
	caches(0);
	run(W, window);
	name("m05 the same, bits 7 and 6 held:       ");
	caches(BITS76);
	run(W, window);

	imem_start();
	edge(IMEM_OFF);
	name("m06 I-MEM off:                         ");
	caches(0);
	run(W, window);
	name("m07 the same, bit 7 raised:            ");
	edge(BIT7);
	caches(0);
	run(W, window);
	name("m08 the same, bits 7 and 6 raised:     ");
	edge(BITS76);
	caches(0);
	run(W, window);
	edge(IMEM_OFF);

	dmem_start();
	name("m09 D-MEM on (D-MEM A, SDRAM C):       ");
	caches(0);
	load(W, window);
	name("m10 the same, bit 7 raised:            ");
	edge(BIT7);
	caches(0);
	load(W, window);
	edge(DMEM_OFF);
	name("m11 D-MEM off:                         ");
	caches(0);
	load(W, window);
	name("m12 the same, bit 7 raised:            ");
	edge(BIT7);
	caches(0);
	load(W, window);
	edge(DMEM_OFF);
	caches(0);
}

/* B is in the I-cache, D in memory: B if the lines stayed, D if dropped. */
static void dropped(const char *s, u32 bits)
{
	int i;

	name(s);
	fill(W, IMEM_SIZE, 'B');
	for (i = 0; i < SAMPLES; i++)
		call(W + sets[i]);
	store(K1(W), IMEM_SIZE, 'D');
	if (bits)
		edge(bits);
	run(W, sets);
}

/*
 * B loaded in the I-cache with "bits" at 1, then three other lines of each set
 * run with "after" at 1: two ways cannot hold them all. D if B was replaced,
 * as without a lock, B if it stayed.
 */
static void locked(const char *s, u32 bits, u32 after)
{
	int i, n;

	name(s);
	fill(W, 2 * IMEM_SIZE, 'B');
	cctl(bits);
	for (i = 0; i < SAMPLES; i++)
		call(W + sets[i]);
	cctl(after);
	for (n = 1; n < 4; n++)
		for (i = 0; i < SAMPLES; i++)
			call(W + sets[i] + n * 0x2000);
	store(K1(W), IMEM_SIZE, 'D');
	run(W, sets);
}

static void icache(void)
{
	dropped("f01 I-cache B, memory D:               ", 0);
	dropped("f02 the same, bit 7 raised:            ", BIT7);
	dropped("f03 the same, bits 7 and 6 raised:     ", BITS76);
	dropped("f04 the same, I-cache dropped:         ", 2);
	locked("f05 B then 3 lines of the same set:    ", 0, 0);
	locked("f06 bit 7 held while B loads:          ", BIT7, 0);
	locked("f07 bit 7 held all along:              ", BIT7, BIT7);
	locked("f08 bits 7 and 6 held while B loads:   ", BITS76, 0);
	locked("f09 bits 7 and 6 held all along:       ", BITS76, BITS76);
	edge(CACHES);
}

/*
 * E only in dirty lines, C in memory. Read through the cache: E if the lines
 * stayed or were written back, C if they were lost. Read from memory after the
 * lines are dropped: C, or E if they had been written back. The caches are
 * clean before, so losing the D-cache costs this program nothing.
 */
static void dirty(const char *s, u32 bits, int memory)
{
	int i;

	name(s);
	fill(W, IMEM_SIZE, 'C');
	for (i = 0; i < SAMPLES; i++) {
		(void)REG32(W + lines[i]);
		REG32(W + lines[i] + 4) = 0x34020000 | tag('E') | lines[i] / 8;
	}
	if (bits)
		edge(bits);
	if (!memory) {
		load(W, lines);
		return;
	}
	for (i = 0; i < SAMPLES; i++)
		drop(W + lines[i]);
	load(K1(W), lines);
}

static void dcache(void)
{
	dirty("d01 D-cache E, memory C, cached load:  ", 0, 0);
	dirty("d02 the same, bit 7 raised:            ", BIT7, 0);
	dirty("d03 the same, bits 7 and 6 raised:     ", BITS76, 0);
	dirty("d04 lines dropped, memory:             ", 0, 1);
	dirty("d05 the same, bit 7 raised before:     ", BIT7, 1);
	dirty("d06 the same, bits 7 and 6 before:     ", BITS76, 1);
	dirty("d07 the same, written back before:     ", 0x100, 1);
}

void probe(void)
{
	int round;
	u32 a, b;

	kick();
	edge(IMEM_OFF);
	edge(DMEM_OFF);
	edge(CACHES);
	puts_("\ncctl-probe 1\n");
	name("CCTL read back, 80 and c0 written:     ");
	cctl(BIT7);
	a = mfc0(20);
	cctl(BITS76);
	b = mfc0(20);
	cctl(0);
	hex(a);
	put(' ');
	hex(b);
	puts_("\n");
	for (round = 1; round <= 2; round++) {
		puts_("round ");
		put('0' + round);
		puts_("\n");
		memories();
		icache();
		dcache();
	}
	puts_("cctl-probe: end, watchdog reset\n");
	REG32(WDTCNR) = 0;
}
