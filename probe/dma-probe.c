/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * dma-probe.c — which memory the Ethernet DMA reaches behind the I-MEM and
 * D-MEM windows, what a base that is not a multiple of the memory's size does,
 * and what happens when the two windows overlap.
 *
 * Bare-metal, loaded and started like window-probe (README.md), RAM only. It
 * needs echo.py on a computer of the board's network: the switch is the one
 * DMA engine at hand, and a frame shows what it read and where it wrote.
 *
 * A datagram carries 32 functions "jr $31; ori $2, $0, tag | index". The tag
 * says which copy they come from: S the SDRAM behind the window, M the on-chip
 * memory, R a frame echoed by the computer. The echo of a frame sent from a
 * window says what the DMA read; R in a window says what it wrote.
 *
 * The bootloader left the switch, its VLAN and the PHYs ready: only the rings
 * are replaced. Descriptors and ordinary buffers are uncached, away from the
 * windows.
 *
 * The overlap comes last, because a kernel that overlapped the windows hung.
 * Each line is printed before its step, and the watchdog ends a hang. A digit
 * typed on the console when the probe asks skips the steps before it.
 */

#include "probe.h"

#define CPUICR		0xb8010000u
#define CPURPDCR0	0xb8010004u
#define CPURMDCR0	0xb801001cu
#define CPUTPDCR0	0xb8010020u
#define CPUIIMR		0xb8010028u
#define CPUIISR		0xb801002cu
#define SIRR		0xbb804204u
#define ICR_RUN		0xc4010000u	/* TXCMD, RXCMD, 2 KiB mbufs, no CRC */
#define TXFD		0x00800000u
#define OWN		1u		/* the switch holds the entry */
#define WRAP		2u

#define DESC		0xa0220000u	/* rings and descriptors */
#define PLAIN		0x80230000u	/* buffers outside the windows */
#define SLOTS		4
#define SLOT		0x800u
/* a frame starts there in its slot, so its payload is on 8 bytes */
#define PAD		6u
#define HEADERS		42u
#define COUNT		32u		/* functions in a datagram */
#define PAYLOAD		(8 * COUNT)
#define FRAME		(HEADERS + PAYLOAD)
#define HELLO		(HEADERS + 64)	/* what echo.py sends to be found */
#define PORT		4096u		/* UDP, on both sides */

#define REG16(a)	(*(volatile unsigned short *)(a))
#define REG8(a)		(*(volatile unsigned char *)(a))

/* Who and where the computer is, after hello(). At a fixed place: the linker
 * script has no .bss. */
struct net {
	unsigned char mac[6], host_mac[6];
	u32 ip, host_ip, host_vlan, host_port;
};
#define net		((struct net *)(PLAIN + 0x6000))

static u32 now(void)
{
	return REG32(TC1CNT) >> 4;
}

static u32 per_ms(void)
{
	u32 div = REG32(CDBR) >> 16;

	return 200000 / (div ? div : 1);
}

/* For waiting loops: the watchdog, about 1.2 s, must only end a hang. */
static int within(u32 start, u32 ms)
{
	kick();
	return ((now() - start) & 0x0fffffff) < ms * per_ms();
}

static void pause(u32 ms)
{
	u32 start = now();

	while (within(start, ms))
		;
}

/* The payload of the frame at buf, 32 functions tagged c. */
static void payload(u32 buf, char c)
{
	u32 i;

	for (i = 0; i < COUNT; i++) {
		REG32(buf + HEADERS + 8 * i) = 0x03e00008;
		REG32(buf + HEADERS + 8 * i + 4) = 0x34020000 | tag(c) | i;
	}
}

static void put32(u32 at, u32 v)
{
	REG16(at) = v >> 16;
	REG16(at + 2) = v;
}

static u32 get32(u32 at)
{
	return (u32)REG16(at) << 16 | REG16(at + 2);
}

/* A whole frame to the computer, its payload tagged c. */
static void frame(u32 buf, char c)
{
	u32 i, sum = 0, h = buf + 14;

	for (i = 0; i < 6; i++) {
		REG8(buf + i) = net->host_mac[i];
		REG8(buf + 6 + i) = net->mac[i];
	}
	REG16(buf + 12) = 0x0800;
	REG16(h) = 0x4500;
	REG16(h + 2) = FRAME - 14;
	REG16(h + 4) = 0;
	REG16(h + 6) = 0;
	REG16(h + 8) = 0x4011;			/* TTL 64, UDP */
	REG16(h + 10) = 0;
	put32(h + 12, net->ip);
	put32(h + 16, net->host_ip);
	for (i = 0; i < 20; i += 2)
		sum += REG16(h + i);
	sum = (sum & 0xffff) + (sum >> 16);
	REG16(h + 10) = ~(sum + (sum >> 16));
	REG16(h + 20) = PORT;
	REG16(h + 22) = PORT;
	REG16(h + 24) = PAYLOAD + 8;
	REG16(h + 26) = 0;			/* no UDP checksum */
	payload(buf, c);
}

/* Descriptor n: ring entry, packet header and mbuf for the buffer buf. */
static u32 descriptor(u32 n, u32 buf, u32 len, u32 flags)
{
	u32 ph = DESC + 0x100 + 0x40 * n, mb = ph + 0x20, i;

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

#define TX_RING		(DESC + 0x00)
#define RX_RING		(DESC + 0x20)
#define MB_RING		(DESC + 0x40)

/* Both engines stopped, then restarted on fresh rings: a frame goes to one of
 * the slots at rx, and the one at tx leaves if there is one. */
static void restart(u32 tx, u32 rx)
{
	u32 i, ph;

	REG32(CPUICR) &= ~0xc0000000u;
	REG32(SIRR) = 0;
	pause(1);
	REG32(CPUIIMR) = 0;
	for (i = 0; i < SLOTS; i++) {
		u32 wrap = i == SLOTS - 1 ? WRAP : 0;

		ph = descriptor(i, rx + i * SLOT + PAD, 0, 0x9000);
		REG32(RX_RING + 4 * i) = ph | wrap | OWN;
		REG32(MB_RING + 4 * i) = (ph + 0x20) | wrap | OWN;
		ph = descriptor(SLOTS + i, tx, tx ? FRAME : 0, 0x8800);
		REG8(ph + 15) = net->host_port;
		REG16(ph + 16) = net->host_vlan;
		REG32(TX_RING + 4 * i) = ph | wrap | (tx && !i ? OWN : 0);
	}
	REG32(CPUTPDCR0) = TX_RING;
	for (i = 0; i < 6; i++)
		REG32(CPURPDCR0 + 4 * i) = RX_RING;
	REG32(CPURMDCR0) = MB_RING;
	REG32(CPUIISR) = REG32(CPUIISR);
	REG32(CPUICR) = ICR_RUN;
	REG32(SIRR) = 1;
	if (tx) {
		REG32(CPUICR) = ICR_RUN | TXFD;
		(void)REG32(CPUICR);
		REG32(CPUICR) = ICR_RUN;
	}
}

static void stop(void)
{
	REG32(CPUICR) &= ~0xc0000000u;
	REG32(SIRR) = 0;
	pause(1);
}

/* The slot that took a frame of len bytes, -1 after ms without any. The length
 * is read from the packet header, never from a window. */
static int wait_slot(u32 len, u32 ms)
{
	u32 start = now(), i;

	do {
		for (i = 0; i < SLOTS; i++) {
			if (REG32(RX_RING + 4 * i) & OWN)
				break;
			if (REG16(DESC + 0x100 + 0x40 * i + 4) == len)
				return i;
		}
	} while (within(start, ms) && i < SLOTS);
	return -1;
}

static u32 slot(u32 base, int n)
{
	return base + n * SLOT + PAD;
}

/* Answer an ARP request for our address; it sits in a slot of PLAIN. */
static void arp(void)
{
	u32 out = K1(PLAIN) + 0x4000 + PAD, i, j;

	for (i = 0; i < SLOTS; i++) {
		u32 in = K1(slot(PLAIN, i));

		if (REG32(RX_RING + 4 * i) & OWN)
			return;
		if (REG16(in + 12) != 0x0806 || REG16(in + 20) != 1 || get32(in + 38) != net->ip)
			continue;
		for (j = 0; j < FRAME; j++)
			REG8(out + j) = 0;
		for (j = 0; j < 6; j++) {
			REG8(out + j) = REG8(in + 6 + j);
			REG8(out + 6 + j) = net->mac[j];
			REG8(out + 22 + j) = net->mac[j];
			REG8(out + 32 + j) = REG8(in + 22 + j);
		}
		REG16(out + 12) = 0x0806;
		for (j = 14; j < 20; j += 2)
			REG16(out + j) = REG16(in + j);
		REG16(out + 20) = 2;
		put32(out + 28, net->ip);
		put32(out + 38, get32(in + 28));
		restart(out, PLAIN);
		pause(20);
		return;
	}
}

/* Until the computer says hello, 60 s at most: who and where it is. */
static int hello(void)
{
	u32 tries, i, in, ph;
	int n;

	for (tries = 0; tries < 300; tries++) {
		kick();
		restart(0, PLAIN);
		n = wait_slot(HELLO, 200);
		stop();
		if (n < 0)
			continue;
		in = K1(slot(PLAIN, n));
		ph = DESC + 0x100 + 0x40 * n;
		if (REG16(in + 12) != 0x0800 || REG16(in + 36) != PORT)
			continue;
		for (i = 0; i < 6; i++) {
			net->mac[i] = REG8(in + i);
			net->host_mac[i] = REG8(in + 6 + i);
		}
		if (net->mac[0] & 1) {
			net->mac[0] = 2;
			net->mac[1] = net->mac[2] = net->mac[3] = net->mac[4] = 0;
			net->mac[5] = 6;
		}
		net->host_ip = get32(in + 26);
		net->ip = get32(in + 30);
		net->host_port = 1 << (REG8(ph + 15) & 7);
		net->host_vlan = REG16(ph + 16) & 0xfff;
		return 1;
	}
	return 0;
}

static void letter(u32 v, u32 index)
{
	put(' ');
	if ((v & 0x7ff) == index && v >> 11 >= 1 && v >> 11 <= 26)
		put('A' - 1 + (v >> 11));
	else
		put('?');
}

static const unsigned char some[] = { 0, 9, 22, 31 };

static void loads(u32 buf)
{
	u32 i, v;

	for (i = 0; i < sizeof(some); i++) {
		v = REG32(buf + HEADERS + 8 * some[i] + 4);
		letter(v >> 16 == 0x3402 ? v & 0xffff : 0, some[i]);
	}
}

static void runs(u32 buf)
{
	u32 i;

	for (i = 0; i < sizeof(some); i++)
		letter(((u32 (*)(void))(buf + HEADERS + 8 * some[i]))(), some[i]);
}

/* Send the frame at tx until its echo is in a slot at rx. prepare() sets the
 * windows and what they hide again before each try. */
static int exchange(u32 tx, u32 rx, void (*prepare)(void))
{
	int n, tries;

	for (tries = 0; tries < 20; tries++) {
		kick();
		if (prepare)
			prepare();
		restart(tx, rx);
		n = wait_slot(FRAME, 300);
		stop();
		if (n >= 0)
			return n;
		if (rx == PLAIN)
			arp();
		else
			exchange(K1(PLAIN) + 0x4800 + PAD, PLAIN, 0);
	}
	return -1;
}

static void windows_off(void)
{
	edge(CACHES);
	edge(IMEM_OFF);
	edge(DMEM_OFF);
	edge(CACHES);
}

/* A frame (all slots) tagged M on chip and S in SDRAM */
static void each(char c)
{
	int n;

	for (n = 0; n < SLOTS; n++)
		frame(slot(W, n), c);
	edge(CACHES);
}

static void over_dmem(void)
{
	windows_off();
	each('S');
	dw(W, DMEM_SIZE);
	edge(DMEM_ON);
	each('M');
}

static void over_imem(void)
{
	windows_off();
	each('M');
	iw(W, IMEM_SIZE);
	edge(IMEM_FILL);
	each('S');
}

static void nothing(void)
{
	puts_(" no echo\n");
}

static int sent(const char *s, u32 tx, void (*prepare)(void))
{
	int n;

	name(s);
	n = exchange(tx, PLAIN, prepare);
	windows_off();
	if (n < 0) {
		nothing();
		return 0;
	}
	loads(K1(slot(PLAIN, n)));
	puts_("\n");
	return 1;
}

static void dma_probes(void)
{
	u32 r = K1(PLAIN) + 0x4800 + PAD;
	int n;

	frame(r, 'R');
	if (!sent("m01 sent from SDRAM (R):               ", r, 0))
		return;
	sent("m02 sent from D-MEM M, SDRAM S:        ", slot(W, 0), over_dmem);
	sent("m03 sent from I-MEM M, SDRAM S:        ", slot(W, 0), over_imem);

	name("m04 R received in D-MEM M, SDRAM S:    ");
	n = exchange(r, W, over_dmem);
	if (n < 0) {
		windows_off();
		nothing();
	} else {
		edge(CACHES);
		loads(slot(W, n));
		name("\nm05 the same, D-MEM off:               ");
		windows_off();
		loads(slot(W, n));
		puts_("\n");
	}

	name("m06 R received in I-MEM M, SDRAM S:    ");
	n = exchange(r, W, over_imem);
	if (n < 0) {
		windows_off();
		nothing();
	} else {
		edge(CACHES);
		loads(slot(W, n));
		name("\nm07 the same, run:                     ");
		runs(slot(W, n));
		puts_("\n");
	}
	windows_off();
}

/* From W on, 32 KiB: V follows, with the same numbering */
static const unsigned short spots[] = { 0x0, 0x808, 0x1010, 0x1818, 0x2020, 0x2828, 0x3030, 0x3ff8,
					0x4000, 0x4808, 0x5010, 0x7ff8 };

static void spots_run(void)
{
	unsigned int i;

	for (i = 0; i < 12; i++)
		letter(((u32 (*)(void))(W + spots[i]))(), (spots[i] & 0x3fff) / 8);
	puts_("\n");
}

static void spots_load(u32 base)
{
	unsigned int i;
	u32 v;

	for (i = 0; i < 12; i++) {
		v = REG32(base + spots[i] + 4);
		letter(v >> 16 == 0x3402 ? v & 0xffff : 0, (spots[i] & 0x3fff) / 8);
	}
	puts_("\n");
}

static void both(char c)
{
	fill(W, IMEM_SIZE, c);
	fill(V, IMEM_SIZE, c);
}

static void base_probes(void)
{
	name("a01 I-MEM base + 4 KiB, run:           ");
	windows_off();
	both('A');
	iw(W + 0x1000, IMEM_SIZE);
	edge(IMEM_FILL);
	both('C');
	spots_run();
	name("a02 D-MEM base + 4 KiB, load:          ");
	windows_off();
	both('A');
	dw(W + 0x1000, DMEM_SIZE);
	edge(DMEM_ON);
	both('C');
	spots_load(W);
	name("a03 the same, D-MEM off:               ");
	windows_off();
	spots_load(W);
	name("a04 I-MEM base + 1 KiB, run:           ");
	both('A');
	iw(W + 0x400, IMEM_SIZE);
	edge(IMEM_FILL);
	both('C');
	spots_run();
	windows_off();
}

/* The first step to take: a digit typed within three seconds, else the first */
static int from(void)
{
	u32 start;

	name("overlap: type 1 to 6 to start at that step\n");
	start = now();
	while (within(start, 3000))
		if (REG8(UART0 + 0x14) & 1) {
			char c = REG8(UART0);

			if (c >= '1' && c <= '6')
				return c - '0';
		}
	return 1;
}

static void overlap_probes(void)
{
	int first = from();

	/* I-MEM on, holding A; SDRAM C */
	name("overlap: both windows at the same base\n");
	windows_off();
	both('A');
	iw(W, IMEM_SIZE);
	edge(IMEM_FILL);
	both('C');
	dw(W, DMEM_SIZE);
	if (first <= 1) {
		name("o01 D-MEM turned on, run:              ");
		edge(DMEM_ON);
		edge(CACHES);
		spots_run();
	}
	if (first <= 2) {
		name("o02 D stored in 8 KiB, load:           ");
		edge(DMEM_ON);
		fill(W, DMEM_SIZE, 'D');
		spots_load(W);
	}
	if (first <= 3) {
		name("o03 run:                               ");
		edge(DMEM_ON);
		edge(CACHES);
		spots_run();
	}
	if (first <= 4) {
		name("o04 I-MEM filled with D-MEM on, run:   ");
		edge(DMEM_ON);
		fill(W, DMEM_SIZE, 'D');
		edge(IMEM_FILL);
		edge(CACHES);
		spots_run();
	}
	if (first <= 5) {
		name("o05 D-MEM off, load:                   ");
		edge(CACHES);
		edge(DMEM_OFF);
		edge(CACHES);
		spots_load(W);
	}
	name("o06 D-MEM on first, then I-MEM, run:   ");
	windows_off();
	both('C');
	dw(W, DMEM_SIZE);
	edge(DMEM_ON);
	fill(W, DMEM_SIZE, 'D');
	iw(W, IMEM_SIZE);
	edge(IMEM_FILL);
	edge(CACHES);
	spots_run();
	windows_off();
}

void probe(void)
{
	/* the divider of a gateway's bootloader, where nothing has set one */
	if (!(REG32(CDBR) >> 16))
		REG32(CDBR) = 0x000e0000;
	kick();
	REG32(CPUIIMR) = 0;
	edge(CACHES);
	edge(IMEM_OFF);
	edge(DMEM_OFF);
	REG32(TC1DATA) = 0xfffffff0;
	REG32(TCCNR) = REG32(TCCNR) | TC1_ON;
	puts_("\ndma-probe 1\n");
	base_probes();
	puts_("waiting for echo.py\n");
	if (hello()) {
		puts_("found ");
		hex(net->host_ip);
		puts_(" on port mask ");
		hex(net->host_port);
		puts_(", VLAN ");
		hex(net->host_vlan);
		puts_("\n");
		dma_probes();
	} else
		puts_("nobody: no m lines\n");
	stop();
	overlap_probes();
	puts_("dma-probe: end, watchdog reset\n");
	REG32(WDTCNR) = 0;
}
