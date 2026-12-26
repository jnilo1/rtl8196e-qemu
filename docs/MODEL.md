# What the model does

Each statement about the hardware carries its source: **measured** on a board,
**documented** in a data sheet or taken from a driver, or **assumed**.

## CPU: `rlx4181`

| Feature | Model | Source |
|---|---|---|
| Exceptions | R3000: KU/IE stack in Status, `rfe`, UTLB vector | documented |
| TLB | 32 entries; `tlbwr` replaces 28, 4 are wired | measured |
| PRId | `0x0000cd01` | measured |
| `sync` | Reserved Instruction, so the kernel emulates it | measured |
| `ll`/`sc` | `ll` sets a flag, an exception or an `sc` clears it, `sc` stores if it is set. Neither the address nor a store in between counts, by the CPU or by DMA | measured |
| Interrupts | IP2 to IP7, plus Lexra vectored IP8 to IP15, IP15 first, all before IP2 to IP7; `INTVEC` keeps bits 31:6 | measured |
| `lwl`, `lwr`, `swl`, `swr`, `movn`, `movz`, `mad` | run | measured |
| MIPS32 instructions the core lacks | Reserved Instruction | measured or documented |
| Load delay slot | **not modelled**: the next instruction sees the new value, where the board gives the old one | measured |
| Caches | none in QEMU: memory is always coherent. On the chip, an uncached load of a line that is dirty in the D-cache gets the new value, and the line is written back | measured |
| D-MEM | 8 KiB of data RAM over the CP3 data window, for the CPU's loads and stores only | measured, see below |
| I-MEM | 16 KiB of instruction RAM over the CP3 instruction window, for instruction fetches only | measured, see below |

### I-MEM and D-MEM

Two on-chip memories, each laid over a window of physical addresses that CP3
registers place. Unless said otherwise, what follows was measured on a Lidl
gateway with `probe/`, on 2026-12-26.

| | I-MEM | D-MEM |
|---|---|---|
| Size | 16 KiB | 8 KiB |
| Base, top | `$0`, `$1` | `$4`, `$5` |
| On, off (`CCTL`, 0 to 1 edge) | bits 4, 5 | bits 10, 11 |
| Content | bit 4 copies the SDRAM under the window | what the CPU stores there |
| Serves | instruction fetches | loads and stores |
| Through KSEG1 | no: such a fetch reads the SDRAM | yes |

- A fetch in the D-MEM window reads the SDRAM behind it; a load or a store in
  the I-MEM window reaches the SDRAM behind it.
- The I-MEM copy is taken once: code written to the SDRAM later does not run until
  the next fill. A kernel that patches a function of the window at run time
  keeps running the old one.
- The top register ends the window, and a fill copies no more than the window.
  The registers keep no bit below 1 KiB, so a window ends on a multiple of 1 KiB.
- A new base takes effect at once while the window is on. The on-chip content
  stays and follows it.
- A base that is not a multiple of the memory's size (16 KiB, 8 KiB) makes a window
  that serves nothing: tried 1 and 4 KiB off for I-MEM, 4 KiB off for D-MEM.
- Where the two windows overlap, fetches read I-MEM, loads and stores D-MEM, and
  a fill copies the SDRAM behind D-MEM. The board does not hang.
- DMA reads and writes the SDRAM behind either window, never the on-chip memory:
  seen on every byte of frames that the switch sent from a window and received in one.
- Turning D-MEM off keeps its content (measured before, with a kernel).
- `CCTL` bit 6, "I-MEM on" in the SDK, does nothing.
- `CCTL` bit 7 does nothing either, alone or with bit 6: it reads back as written, but
  leaves I-MEM, D-MEM and both caches as they were, and locks no I-cache line.

Assumed: a fetch through the TLB goes through the I-MEM window, even in an uncached
page.

Not modelled:

- **A fill without a cache write-back.** On the chip, a fill misses what is only
  in the D-cache (measured). QEMU has no cache, so a fill sees every store, and a
  boot code that forgets the write-back works here and not there.
- **The speed.** I-MEM is fetched without wait states on the chip. Here it costs
  what SDRAM costs; only the plugins count it apart, from the addresses given to
  them (`imem_lo=`, `imem_hi=`, `imem=`).
- The second windows (`$2`, `$3`, `$6`, `$7`), which this chip is said not to
  have. Writes to them are logged under `-d unimp`.

## SoC

| Block | Model |
|---|---|
| SPI NOR | read windows and controller; programs and erases go to the file; never busy |
| UART0 | 16550 on `-serial` |
| Interrupt controller, timers | modelled |
| Watchdog | modelled; expiry resets the machine, RAM and flash survive |
| Chip id, revision, straps | `0x8196e001`, 2, `0x00100218`: a Lidl gateway at 400 MHz (measured). Bit 23 of the straps is clear after the power-on and set after every later reset (measured). `strap=` gives others: `0x00104218` was read at 380 MHz |
| GPIO | register file, inputs from `gpio-in` |
| UART1 | 16550 on the second `-serial`, interrupt source 13, see below. Nothing answers for the Zigbee chip of a gateway |
| PCIe, Wi-Fi | **absent**: reads as 0 |
| Anything else | reads as 0, logged under `-d unimp` |

### UART1

The UART that faces the radio of a gateway. Registers and interrupt source as in the
driver of rtl8196e-linux (documented).

- `MCR`, `0x18002110`: a 32-bit access has the register in bits 31:24. Written with
  RTS/CTS flow control on, off, and with the lines dropped (`B0`), it reads
  `0x2b000000`, `0x0b000000` and `0x28000000`, as on a Lidl gateway (measured,
  rtl8196e-linux, `AUDIT.md` of the 8250 driver).
- Bit 5 of `MCR` is the enable of the hardware flow control. UART0 has none
  (documented) and drops the bit here (assumed).
- `MCR` after a reset is `0x08`, the value of QEMU's 16550 (assumed).

Not modelled:

- **The flow control itself.** The enable reads back and stops nothing: no RTS
  falls when the FIFO fills, and CTS always reads as asserted. A driver that gets
  RTS/CTS wrong works here.
- **The pin mux.** On a board UART1 needs bits 1, 3 and 6 of `PIN_MUX_SEL`
  (documented); here it works without.
- **The baud rate.** Bytes pass at once. The chip divides by the divisor plus one
  (measured, in the driver); QEMU by the divisor, which matters only if the
  second `-serial` is a real serial port.
- The driver's two workarounds: overruns with a receive trigger above 1, and a
  receive timeout that stays pending with an empty FIFO.

## Ethernet

Modelled: the CPU side of the switch (packet header and mbuf rings, OWN and
WRAP bits, interrupt source 15), link state per port, and the choice of the
frames that reach the CPU. Those are broadcast and multicast, unicast to a valid
NETIF entry or to an L2 entry marked toCPU, and all unicast when `FFCR` traps
unknown addresses. A received frame carries its port and that port's PVID.

Without a buffer descriptor for a frame, bit 16 of the interrupt status rises, without a
packet header bit 17; bit 16 of the mask enables the first (measured).

Not modelled:

- **Switching between ports.** VLAN and L2 tables are stored, not obeyed. A
  frame from the CPU reaches every cable in its port list.
- **Checksums and CRC.** Checksum bits always say "good"; the CRC is not checked.
- **DMA coherency.** A missing cache flush or invalidation does not show. This
  is the most common driver bug on this SoC, so test on a board.
- **PHY timing.** MDIO answers at once, from generic PHYs.

## Time

The guest runs at the speed of the host, while timers and the watchdog follow
the host clock. Nothing measured on this clock says how fast a board is.

`plugins/cost.c`, with `patches-wire/`, replaces that clock with a cost model.
It models, all measured on a Lidl gateway:

- the caches below;
- the SDRAM: rows of 1 KiB, one open in each of four banks of 8 MiB, closed by a write
  for the next read, and a buffer of about seven writes;
- the pipeline: one cycle lost when a loaded register is used two instructions later, two
  for a branch not taken, for `jr` and for a load of the word just stored, three from
  `mult` to `mflo`, nineteen from `divu` to `mflo`;
- the bus time of the Ethernet DMA. That of sent frames is assumed.

The costs and the comparison with the board are in rtl8196e-linux,
`tests/qemu/nat/README.md`.

## Caches in the plugins

| | I-cache | D-cache |
|---|---|---|
| Size, line | 16 KiB, 16 bytes | 8 KiB, 16 bytes |
| Ways, measured | 2, LRU | 2; LRU or FIFO |
| Replacement in the model | LRU | LRU |
| Store hit | | stays in the line: write-back (measured) |
| Store miss | | goes to memory, does not load the line (measured) |
| Indexing | physical (measured) | physical (assumed) |

Measured from user space on a Lidl gateway, 2026-12-26 (rtl8196e-linux,
`tests/qemu/nat/README.md`).
