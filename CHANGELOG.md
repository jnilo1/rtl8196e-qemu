# Changelog

Versions follow README.md, "Versions".

## [Unreleased]

- UART1 is modelled, on the second `-serial`: it read as 0 until now, and the driver of
  rtl8196e-linux reported `MCR pattern incomplete: 0x00000000`. The enable of its
  hardware flow control reads back as on a board, but the flow control is not modelled.

## [1.0.0] - 2026-12-26

First release as a repository of its own, split from rtl8196e-linux v1.5.1
(`tests/qemu/`) with the history of the files.

- QEMU v11.1.4, `rlx4181` CPU and `rtl8196e` machine, as in rtl8196e-linux
  v1.5.1: the work of Leon Weber, now named as the author in the headers of patches
  `0001` to `0006`.
- I-MEM is modelled: a fill copies the SDRAM under the instruction window, and
  the code of the window runs from that copy. In rtl8196e-linux v1.5.1 it
  ran from SDRAM.
- D-MEM no longer serves instruction fetches, and its window ends where its top
  register says.
- An I-MEM or D-MEM window whose base is not a multiple of the memory's size serves
  nothing, as measured on a board, instead of being rounded down.
- `sc` succeeds unless an exception or another `sc` came since `ll`, whatever was
  written in between. `INTVEC` and `CPUIIMR` keep only the bits they have on the chip.
- `probe/`: four programs that measure a board from RAM: I-MEM, D-MEM, the caches, what
  the Ethernet DMA sees, `ll`/`sc`, the vectored interrupts, the clocks and `CCTL`. The
  four changes above follow what they found on a Lidl gateway.
- The machine shows the chip id, the revision and the straps of a Lidl gateway, not
  placeholders: a kernel prints `BOOTSTRAP = 8196e001 2 100218`, then `900218` after a
  reset. `strap=` gives other straps, for instance those of a board at 380 MHz.
- `patches-wire/` and `WIRE=1`: the variant with links of finite rate, formerly
  part of the throughput bench of rtl8196e-linux.
- I-cache, D-cache and cost plugins, trace replay, D-MEM, I-MEM and D-cache self-tests.
- The D-cache plugin no longer loads a line on a store miss, as measured on a board:
  `k_miss` and `u_miss` count lines loaded, the new `k_smiss` and `u_smiss` the
  stores that missed.
- Container with QEMU, the plugins and a demonstration kernel, for each release.
- The cost plugin prices memory and pipeline as measured on a board on 2026-12-26. Its
  arguments are not those of the plugin of rtl8196e-linux v1.5.1.

[Unreleased]: https://github.com/jnilo1/rtl8196e-qemu/compare/v1.0.0...HEAD
[1.0.0]: https://github.com/jnilo1/rtl8196e-qemu/releases/tag/v1.0.0
