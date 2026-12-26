# rtl8196e-qemu

> ⭐ **Is this project useful to you? Please consider
> [giving it a GitHub star](https://github.com/jnilo1/rtl8196e-qemu).** It
> helps others discover the project and motivates continued development.

A QEMU model of the **Realtek RTL8196E**, the SoC of many small routers and
smart-home gateways, with its Lexra RLX4181 core. It boots a Linux kernel
directly, or a whole flash image through its own bootloader, without hardware.
It is built on the emulator written by **Leon Weber**; see [Origin and credits](#origin-and-credits).

What is here:

| Path | Content |
|---|---|
| `patches/` | the `rlx4181` CPU and the `rtl8196e` machine, on QEMU v11.1.4 |
| `patches-wire/` | optional: Ethernet links of finite rate and a peer in the guest's time, for throughput estimates |
| `plugins/` | TCG plugins: instruction cache, data cache, cost model; offline replay of an instruction trace |
| `selftest/` | bare-metal programs that check the model, no kernel needed |
| `probe/` | programs to run on a board, from RAM: what I-MEM, D-MEM, `ll`/`sc`, the interrupts and the clocks do there, compared with the model |
| `docs/MODEL.md` | what is modelled, what is faked, what was measured on a board |

It contains no vendor firmware: no bootloader, no flash dump. Never attach one
to an issue or a pull request.

## Run it in a container

Each release has a container with QEMU, the plugins and a small demonstration
kernel (x86-64):

```bash
docker run --rm -it ghcr.io/jnilo1/rtl8196e-qemu:1.0.0      # boots it; Ctrl-A x quits
docker run --rm -it -v "$PWD:/work" ghcr.io/jnilo1/rtl8196e-qemu:1.0.0 \
  qemu-system-mips -M rtl8196e,flash=copy-of-flash.bin -m 32 -nographic -nic user
```

The plugins are in `/opt/rtl8196e/lib`, and `qemu-system-mips-wire` is the
variant with `patches-wire/`. The sources of everything in the container are
attached to the GitHub release.

## Build

Linux or macOS. Debian and Ubuntu packages:

```bash
sudo apt-get install build-essential git ninja-build pkg-config python3-venv flex bison \
    libglib2.0-dev libslirp-dev zlib1g-dev
./build.sh            # qemu-src/build/qemu-system-mips, a few minutes
plugins/build.sh      # out/{icache,dcache,cost}.so and out/icache-replay
```

macOS with Homebrew: `ninja pkg-config glib libslirp`. The plugins are built on
Linux only so far.

`build.sh` clones QEMU, checks the commit the tag names, applies the patches and
checks the git tree they produce. `WIRE=1 ./build.sh` builds the variant with
`patches-wire/` in `qemu-src-wire/`.

## Boot a kernel

```bash
qemu-src/build/qemu-system-mips -M rtl8196e,lanport=4 -m 32 -display none -serial stdio \
  -kernel vmlinux -dtb board.dtb -initrd initramfs.cpio \
  -append "console=ttyS0,38400 rdinit=/init" -nic user
```

`vmlinux` is an ELF built for this SoC, for instance by
[rtl8196e-linux](https://github.com/jnilo1/rtl8196e-linux), whose
`tests/qemu/build.sh` builds a kernel, a devicetree and an initramfs that boot
this way. A stock MIPS kernel does not run: the core lacks part of MIPS32.

## Boot a flash image

```bash
qemu-src/build/qemu-system-mips -M rtl8196e,flash=copy-of-flash.bin -m 32 \
  -display none -serial stdio -nic user
```

The CPU starts at the reset vector, in the image's bootloader. The file must be
4, 8 or 16 MiB, and **the guest writes to it**: work on a copy. Give `jedec=`
the ID of the board's flash chip, because the guest picks the driver
parameters from it.

## Machine options

| Option | Default | Meaning |
|---|---|---|
| `flash=FILE` | none | SPI NOR image, 4, 8 or 16 MiB, written in place. Required without `-kernel` |
| `jedec=ID` | `0x1c3016` | JEDEC ID of the flash chip (default EN25Q32A, 4 MiB; the Lidl gateway study uses `0xc84018`, 16 MiB) |
| `lanport=N` | `4` | switch port the `-nic` cable is in |
| `strap=VALUE` | `0x00100218` | strap pins at power-on, `0x18000008`. `0x00104218` is a board that starts at 380 MHz; the cost model does not follow it, give `cost.so` `insn=2630` too |
| `pN=ID` | none | `-netdev ID` is another cable, in port N (0 to 4) |
| `gpio-in=MASK` | `0xffffffff` | input levels of GPIO ports A to D. `(qemu) qom-set /machine gpio-in ...` changes them at run time |
| `gpio-trace=FILE` | none | logs GPIO and pin mux register changes |

The first `-serial` is UART0, the console. The second is UART1, which faces the radio
of a gateway: `-serial mon:stdio -serial unix:radio,server=on,wait=off` puts it on a
socket. Without a second one, what the guest sends there is lost.

RAM is 32 MiB unless `-m` says otherwise. `-d unimp,guest_errors` logs every
access to something that is not modelled.

With `patches-wire/`, `-global rtl8196e-nic.wire=SOCKET` hands each frame to a
peer process with its arrival time (`wire-ports=MASK`, `wire-mbps=100`,
`wire-buf=8` frames per egress port). Without `wire=`, nothing changes.

## Plugins

Arguments and output formats are in the header of each file. In short:

- `icache.so` counts instruction-cache misses between two triggers and can
  record the fetch trace, which `icache-replay` replays with code moved to I-MEM.
- `dcache.so` counts data-cache misses, those of stores apart, by line, instruction and set, and
  classifies them.
- `cost.so` prices instructions, pipeline stalls and memory accesses as measured on a
  board, and moves the guest clock accordingly. It needs a QEMU built with `WIRE=1` and `-icount`.

The first two model the caches only: use them to compare placements, not to
predict a speed. The scripts that drive them on a kernel are in rtl8196e-linux
(`tests/qemu/`).

## Self-tests

```bash
export PATH=/path/to/mips-lexra-linux-musl/bin:$PATH
selftest/build.sh           # out/{dmem,imem,dcache-pattern}.elf
selftest/test_windows.py    # D-MEM and I-MEM
selftest/test_dcache.py
selftest/test_strap.py      # chip id and straps; no toolchain needed
selftest/test_uart1.py      # UART1; no toolchain needed
```

They need the Lexra toolchain of rtl8196e-linux. Never replace it with a stock
`mips-linux-gnu-gcc`, which emits instructions the core does not have. On the
QEMU of each change, CI also runs the Ethernet tests of rtl8196e-linux, at the
commit in `ci/platform.pin`, and boots a kernel with part of its code in I-MEM.

## Contributing

Reports from other RTL8196E boards are welcome, above all a behaviour measured
on hardware that the model gets wrong. Say which board, and how it was measured.

A change to the model regenerates the patch concerned and updates the tree hash
in `build.sh`. State in the commit what the hardware does and how it is known:
measured, documented or assumed.

## Versions

`vMAJOR.MINOR.PATCH` describes what a user relies on: the machine options, the
plugin arguments, and the format of their output.

- **MAJOR**: an option or a format changes incompatibly.
- **MINOR**: a new block, a new option, a new QEMU release.
- **PATCH**: the model gets closer to the chip, the interface does not change.

To pin it from another project, name the commit, as well as the tag.

## Origin and credits

**Leon Weber** wrote the emulator this repository is built on, for
[openwrt-totolink-n302r](https://github.com/leon-wbr/openwrt-totolink-n302r), a port of
OpenWrt to the TOTOLINK N302R Plus. His work, patches `0001` to `0006`, is:

- the Lexra RLX4181 CPU: R3000 exceptions and TLB, Lexra registers, vectored interrupts;
- the `rtl8196e` machine: SPI flash, UART, interrupt controller, timers, watchdog;
- the Ethernet model: the CPU side of the switch, with a cable per port;
- the direct boot of a kernel, without a flash image.

His commit is in the history of this repository.

What came after, in rtl8196e-linux and then here, is by Jacques Nilo and contributors:
I-MEM and D-MEM, the corrections measured on a board, the links of finite rate, the
plugins, the board probes and the container. This repository was split from
rtl8196e-linux v1.5.1, with the history of these files.

AI coding agents were used to write part of this code. QEMU's own policy
currently declines such contributions, so these patches are not proposed
upstream.

## Licence

Each file keeps the licence its header names. The files the patches add to QEMU
are GPL-2.0-or-later, and QEMU as a whole is distributed under GPL-2.0. The
plugins, tests and scripts are GPL-2.0-only (`LICENSE`).
