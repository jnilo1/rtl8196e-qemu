# What the model does

Each statement about the hardware carries its source: **measured** on a board,
**documented** in a data sheet or taken from a driver, or **assumed**.

## CPU: `rlx4181`

| Feature | Model | Source |
|---|---|---|
| Exceptions | R3000: KU/IE stack in Status, `rfe`, UTLB vector | documented |
| TLB | 32 entries; `tlbwr` replaces 28, 4 are wired | measured (28 replaced); the read-only Wired register is documented, not read |
| PRId | `0x0000cd01` | measured |
| `sync` | Reserved Instruction, so the kernel emulates it | measured |
| `ll`/`sc` | run; `sc` fails after an exception | measured |
| Interrupts | IP2 to IP7, plus Lexra vectored IP8 to IP15, IP15 first | documented |
| `lwl`, `lwr`, `swl`, `swr`, `movn`, `movz`, `mad` | run | measured |
| MIPS32 instructions the core lacks | Reserved Instruction | measured or documented |
| Load delay slot | **not modelled**: the next instruction sees the new value, where the board gives the old one | measured |
| Caches | none in QEMU: memory is always coherent | |
| D-MEM | 8 KiB of data RAM over the CP3 data window, for the CPU only | see below |
| I-MEM | registers stored, code runs from SDRAM | |

D-MEM, where the hardware is not known: a new window base takes effect at once
while the window is on, the window is 8 KiB whatever its top register says,
instruction fetches in it read D-MEM, and it applies to KSEG1.

## SoC

| Block | Model |
|---|---|
| SPI NOR | read windows and controller; programs and erases go to the file; never busy |
| UART0 | 16550 on `-serial` |
| Interrupt controller, timers | modelled |
| Watchdog | modelled; expiry resets the machine, RAM and flash survive |
| GPIO | register file, inputs from `gpio-in` |
| UART1 | **absent**: nothing answers for the Zigbee chip of a gateway |
| PCIe, Wi-Fi | **absent**: reads as 0 |
| Anything else | reads as 0, logged under `-d unimp` |

## Ethernet

Modelled: the CPU side of the switch (packet header and mbuf rings, OWN and
WRAP bits, interrupt source 15), link state per port, and the choice of the
frames that reach the CPU. Those are broadcast and multicast, unicast to a valid
NETIF entry or to an L2 entry marked toCPU, and all unicast when `FFCR` traps
unknown addresses. A received frame carries its port and that port's PVID.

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

- the caches below, except that a store miss does not load the line. The D-cache is
  write-back;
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
