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
 * A datagram carries 10 or 32 functions "jr $31; ori $2, $0, tag | index". The
 * tag says which copy they come from: S the SDRAM behind the window, M the on-chip
 * memory, R a frame echoed by the computer. The echo of a frame sent from a
 * window says what the DMA read; R in a window says what it wrote. Every line is
 * TRIES exchanges, and gives how many functions of each copy came out, ? for what is
 * none of them.
 *
 * A Lidl gateway sends a long frame whole only if the engines were started some time
 * before (5 ms here). Handed over right after the start, it leaves with its first 128
 * bytes, then what the switch still held of older frames. The s lines send such
 * frames in five ways and the m lines after them use the first that does best.
 *
 * The J command of a gateway's bootloader resets the switch and turns its PHYs
 * off, so the probe sets it up again, as rtl8196e-eth does. It answers at the
 * address of that bootloader, 192.168.1.6. Descriptors and ordinary buffers are
 * uncached, away from the windows.
 *
 * The overlap comes last, because a kernel that overlapped the windows once hung.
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
#define IP		0xc0a80106u

#define OWN		1u		/* the switch holds the entry */
#define WRAP		2u

#define DESC		0xa0220000u	/* rings and descriptors */
#define PLAIN		0x80230000u	/* buffers outside the windows */
#define SLOTS		4
#define SLOT		0x800u
/* a frame starts there in its slot, so its payload is on 8 bytes */
#define PAD		6u
#define HEADERS		42u
#define SHORT		10u		/* functions in a datagram: under 128 bytes */
#define LONG		32u
#define TRIES		8
#define PAYLOAD		(8 * net->count)
#define FRAME		(HEADERS + PAYLOAD)
#define HELLO		(HEADERS + 64)	/* what echo.py sends to be found */
#define PORT		4096u		/* UDP, on both sides */

#define REG16(a)	(*(volatile unsigned short *)(a))
#define REG8(a)		(*(volatile unsigned char *)(a))

/* Who and where both ends are, after hello(). At a fixed place: the linker
 * script has no .bss. */
struct net {
	unsigned char mac[6], host_mac[6];
	u32 ip, host_ip, host_vlan, host_port;
	u32 count;			/* functions in a frame */
	u32 way;			/* how to send it, WAY_ bits */
};
#define WAY_QUIET	1u		/* no bus access while the frame leaves */
#define WAY_LATER	2u		/* engines running for 5 ms before the frame */
#define WAY_CRC		4u		/* lengths with the CRC, as the bootloader */
#define net		((struct net *)(PLAIN + 0x6000))

/* Functions of each copy, [0] for none of them, [27] the exchanges lost */
struct tally {
	u32 n[28];
};
#define tallies		((struct tally *)(PLAIN + 0x7000))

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

/* The payload of the frame at buf, the functions tagged c. */
static void payload(u32 buf, char c)
{
	u32 i;

	for (i = 0; i < net->count; i++) {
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

/* About 20 ms, from the I-cache and the registers alone. */
static void quiet(void)
{
	u32 i;

	for (i = 0; i < 2500000; i++)
		__asm__ volatile("");
}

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
		ph = descriptor(SLOTS + i, tx, tx ? FRAME + (net->way & WAY_CRC) : 0, 0x8800);
		REG8(ph + 15) = net->host_port;
		REG16(ph + 16) = net->host_vlan;
		REG32(TX_RING + 4 * i) = ph | wrap;
	}
	REG32(CPUTPDCR0) = TX_RING;
	for (i = 0; i < 6; i++)
		REG32(CPURPDCR0 + 4 * i) = RX_RING;
	REG32(CPURMDCR0) = MB_RING;
	REG32(CPUIISR) = REG32(CPUIISR);
	REG32(CPUICR) = ICR_RUN;
	REG32(SIRR) = 1;
	if (tx) {
		if (net->way & WAY_LATER)
			pause(5);
		REG32(TX_RING) |= OWN;
		REG32(CPUICR) = ICR_RUN | TXFD;
		(void)REG32(CPUICR);
		REG32(CPUICR) = ICR_RUN;
		if (net->way & WAY_QUIET)
			quiet();
	}
}

static void stop(void)
{
	REG32(CPUICR) &= ~0xc0000000u;
	REG32(SIRR) = 0;
	pause(1);
}

/* The slot that took a frame of len bytes, with or without its CRC, -1 after ms
 * without any. The length is read from the packet header, never from a window. */
static int wait_slot(u32 len, u32 ms)
{
	u32 start = now(), i, got;

	do {
		for (i = 0; i < SLOTS; i++) {
			if (REG32(RX_RING + 4 * i) & OWN)
				break;
			got = REG16(DESC + 0x100 + 0x40 * i + 4);
			if (got == len || got == len + 4)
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

	net->mac[0] = MAC_HIGH >> 8;
	net->mac[1] = MAC_HIGH & 0xff;
	for (i = 0; i < 4; i++)
		net->mac[2 + i] = MAC_LOW >> (24 - 8 * i);
	net->ip = IP;
	net->host_port = PORTS;		/* for ARP, before a frame says which */
	net->host_vlan = VID;
	net->count = SHORT;
	net->way = 0;
	for (tries = 0; tries < 300; tries++) {
		restart(0, PLAIN);
		n = wait_slot(HELLO, 200);
		stop();
		if (n < 0) {
			arp();
			continue;
		}
		in = K1(slot(PLAIN, n));
		ph = DESC + 0x100 + 0x40 * n;
		if (REG16(in + 12) != 0x0800 || REG16(in + 36) != PORT)
			continue;
		for (i = 0; i < 6; i++)
			net->host_mac[i] = REG8(in + 6 + i);
		net->host_ip = get32(in + 26);
		net->host_port = 1 << (REG8(ph + 15) & 7);
		net->host_vlan = REG16(ph + 16) & 0xfff;
		return 1;
	}
	return 0;
}

/* Without an answer: the state of the ports and of the last rings */
static void trouble(void)
{
	u32 i;

	puts_("nobody: no m lines. Ports, status, slots, lengths:");
	for (i = 0; i < 5; i++) {
		put(' ');
		hex(REG32(PSRP(i)));
	}
	put(' ');
	hex(REG32(CPUIISR));
	for (i = 0; i < 2 * SLOTS; i++) {
		put(' ');
		hex(i < SLOTS ? REG32(RX_RING + 4 * i) : REG16(DESC + 0x104 + 0x40 * (i - SLOTS)));
	}
	puts_("\n");
}

static void letter(u32 v, u32 index)
{
	put(' ');
	if ((v & 0x7ff) == index && v >> 11 >= 1 && v >> 11 <= 26)
		put('A' - 1 + (v >> 11));
	else
		put('?');
}

static void clear(struct tally *t)
{
	u32 i;

	for (i = 0; i < 28; i++)
		t->n[i] = 0;
}

/* Count the functions of the frame at buf by copy, loaded or run. */
static void count(struct tally *t, u32 buf, int run)
{
	u32 i, v, at;

	for (i = 0; i < net->count; i++) {
		at = buf + HEADERS + 8 * i;
		if (run)
			v = ((u32 (*)(void))at)();
		else
			v = REG32(at) == 0x03e00008 && REG32(at + 4) >> 16 == 0x3402 ?
				REG32(at + 4) & 0xffff : 0;
		t->n[(v & 0x7ff) == i && v >> 11 <= 26 ? v >> 11 : 0]++;
	}
}

static void decimal(u32 v)
{
	if (v >= 10)
		decimal(v / 10);
	put('0' + v % 10);
}

static void show(const struct tally *t)
{
	u32 i;

	for (i = 1; i <= 27; i++)
		if (t->n[i % 27]) {
			put(' ');
			put(i < 27 ? 'A' - 1 + i : '?');
			put(' ');
			decimal(t->n[i % 27]);
		}
	if (t->n[27]) {
		puts_(" no echo ");
		decimal(t->n[27]);
	}
	puts_("\n");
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

#define ECHO		(K1(PLAIN) + 0x4800 + PAD)	/* the frame R */

/* TRIES frames from tx, their echoes counted in t */
static void sent(struct tally *t, u32 tx, void (*prepare)(void))
{
	int i, n;

	clear(t);
	for (i = 0; i < TRIES; i++) {
		n = exchange(tx, PLAIN, prepare);
		windows_off();
		if (n < 0) {
			t->n[27]++;
			return;
		}
		count(t, K1(slot(PLAIN, n)), 0);
	}
}

/* TRIES echoes of R received at W: what the window gives, then the SDRAM */
static void received(struct tally *on, struct tally *off, int run, void (*prepare)(void))
{
	int i, n;

	clear(on);
	clear(off);
	for (i = 0; i < TRIES; i++) {
		n = exchange(ECHO, W, prepare);
		if (n < 0) {
			windows_off();
			on->n[27]++;
			off->n[27]++;
			return;
		}
		edge(CACHES);
		count(on, slot(W, n), run);
		windows_off();
		count(off, slot(W, n), 0);
	}
}

static void dma_lines(void)
{
	frame(ECHO, 'R');
	name("m01 sent from SDRAM (R):               ");
	sent(tallies, ECHO, 0);
	show(tallies);
	name("m02 sent from D-MEM M, SDRAM S:        ");
	sent(tallies, slot(W, 0), over_dmem);
	show(tallies);
	name("m03 sent from I-MEM M, SDRAM S:        ");
	sent(tallies, slot(W, 0), over_imem);
	show(tallies);
	name("m04 R received in D-MEM M, SDRAM S:    ");
	received(tallies, tallies + 1, 0, over_dmem);
	show(tallies);
	name("m05 the same, D-MEM off:               ");
	show(tallies + 1);
	name("m06 R received in I-MEM M, SDRAM S, run");
	received(tallies, tallies + 1, 1, over_imem);
	show(tallies);
	name("m07 the same, I-MEM off, load:         ");
	show(tallies + 1);
}

static void dma_probes(void)
{
	static const unsigned char ways[] = { 0, WAY_QUIET, WAY_LATER, WAY_QUIET | WAY_LATER,
					      WAY_QUIET | WAY_LATER | WAY_CRC };
	u32 i, best = 0, most = 0;

	puts_("frames of 122 bytes\n");
	dma_lines();
	puts_("frames of 298 bytes: 1 quiet bus, 2 engines started before, 4 length with CRC\n");
	net->count = LONG;
	frame(ECHO, 'R');
	for (i = 0; i < sizeof(ways); i++) {
		net->way = ways[i];
		name("s0");
		put('0' + ways[i]);
		puts_(" sent from SDRAM (R):               ");
		sent(tallies, ECHO, 0);
		show(tallies);
		if (tallies->n['R' - 'A' + 1] > most) {
			most = tallies->n['R' - 'A' + 1];
			best = ways[i];
		}
	}
	net->way = best;
	puts_("frames of 298 bytes, way ");
	put('0' + best);
	puts_("\n");
	dma_lines();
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
	puts_("\ndma-probe 5\n");
	base_probes();
	switch_init();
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
		trouble();
	stop();
	overlap_probes();
	puts_("dma-probe: end, watchdog reset\n");
	REG32(WDTCNR) = 0;
}
