# Board probe: I-MEM, D-MEM and the D-cache

`window-probe.bin` asks a real RTL8196E what no source says: which copy a fetch,
a load or a store reaches in the windows, whether the top registers and a moved
base count, and what a fill sees of the D-cache. It also tells whether a store
that misses the D-cache allocates a line, and times loads and stores with clean
and dirty evictions, for the cost model of `plugins/cost.c`. It runs from RAM
and never touches the flash. It ends with a watchdog reset into the normal boot.

You need a serial console (38400 8N1), Ethernet to the board, and a bootloader
that gives a `<RealTek>` prompt and has `LOADADDR` and `J`.

```bash
probe/build.sh           # out/window-probe.bin, with the Lexra toolchain
```

1. Record the console to a file, for instance
   `picocom -b 38400 --logfile board.log /dev/ttyUSB0`.
2. Hold ESC while the board powers on, until the `<RealTek>` prompt.
3. Keep an upload from being flashed, then choose where it goes:

   ```
   AUTOBURN 0
   LOADADDR 80100000
   ```

4. From a computer on the board's network (the bootloader of a Lidl gateway is
   at 192.168.1.6), in the directory of the file:

   ```bash
   tftp -m binary 192.168.1.6 -c put window-probe.bin
   ```

   The bootloader answers `Success!` and the size, in hexadecimal.
5. At the prompt, `J 80100000`. It takes a few seconds.
6. `probe/test_probe.py --log board.log` shows the lines that differ from the
   model.

Each letter names the copy that answered, at one sampled offset; the header of
`window-probe.c` explains the method. A `?` is an answer that matches no copy.

If the output stops in the middle, the board hung on the last line printed; the
watchdog resets it, and that line is the finding. If no reset follows, cycle
the power.

A Lidl gateway was measured on 2026-12-26: `boards/lidl-gateway-2026-12-26.log`.
`docs/MODEL.md` and the patches follow it. A board like it differs from the model
on two lines, because QEMU has no cache: `i14` (a fill misses what is dirty in the
D-cache) and `c05` (a line dropped from the D-cache never reached memory). Logs
of other boards are welcome.

The `t` lines are nanoseconds per loop turn; only their differences count. The CPU
ran near 380 MHz, not 400, in that log: the kernel booted right after printed the
strap 0x00904218 and 370 BogoMIPS.


- a load miss costs t02 - t01 (far line) or t03 - t01 (following line);
- writing back the evicted line costs (t08 - t07) - (t02 - t01), or
  (t09 - t07) - (t03 - t01);
- t05 - t04 and t06 - t04 are the cost of a store miss, which includes a
  write-back if c01 says that it allocates.

## dma-probe: what the Ethernet DMA sees

`dma-probe.bin` answers what `window-probe` cannot: whether the DMA of the switch
reads and writes the SDRAM or the on-chip memory where a window lies (`m` lines),
what a window does with a base that is not a multiple of the memory's size (`a`
lines), and what happens when the two windows overlap (`o` lines).

Same steps, with two differences:

- before step 5, start `probe/echo.py` on the computer that sent the file. The
  probe answers at 192.168.1.6, whatever `IPCONFIG` says. It waits one minute at
  most, and skips the `m` lines without an answer;
- step 6 is `probe/test_probe.py dma-probe --log board.log`.

The overlap comes last because a kernel that overlapped the windows once hung. If
the output stops on an `o` line, run the probe again and type the digit of the next
step when it asks: it goes on from there.

The `m` lines count functions over eight frames each, short ones then long ones, and
the `s` lines look for a way to send long ones whole.

A Lidl gateway went through it on 2026-12-26:
`boards/lidl-gateway-dma-2026-12-26.log`. It answers as the model does, except for
`s00`, `s01` and the way chosen. There a 298-byte frame is handed over right after the
DMA engines are started, and after its first 128 bytes it leaves with remains of older
frames. Started 5 ms before, the engines send every frame whole, and the `m` lines are
then those of the model for every byte. A quiet bus alone (`s01`) does not help. The
model has no such delay.

## core-probe: straps, clocks, interrupts, ll/sc

`core-probe.bin` answers the rest: the order of the eight Lexra vectored
interrupts (`l` lines), `ll`/`sc` in kernel mode and against a DMA write (`s`), which
status and enable bits say that receive buffers ran out (`r`), and the clocks of the
CPU and of the SPI flash (`k05` to `k07`). It reads the flash and never writes it.

Same steps, with two differences:

- before step 5, start `probe/echo.py`: its frames are what the `r` lines need;
- step 6 is `probe/test_probe.py core-probe --log board.log`.

`k07` times reads of 1 to 4 bytes with the flash clock divided by 16: one more byte is
128 periods of the clock that the controller divides, 640 ns at 200 MHz, 819 at
156.25.

`k01` gives the strap register, third word. For its value after a power-on, start the
board by its power supply with ESC held, not by a reboot.

A Lidl gateway answered on 2026-12-26, `boards/lidl-gateway-core-2026-12-26.log`. The
model has followed it since; the clocks and the registers of `k01` to `k04` are not
modelled.

## cctl-probe: bit 7 of CCTL

`cctl-probe.bin` asks whether bit 7 of `CCTL`, alone or with bit 6, turns I-MEM or
D-MEM on or off (`m` lines), drops or locks the I-cache (`f`), drops or writes back the
D-cache (`d`). Each question has its control, the same steps without the bit: on a
board, compare the lines with their control and not with the model, which has no cache.

Same steps as `window-probe`; step 6 is `probe/test_probe.py cctl-probe --log board.log`.

A Lidl gateway answered on 2026-12-26, `boards/lidl-gateway-cctl-2026-12-26.log`: every
line with the bit is that of its control, so the bit does nothing. It differs from the
model on `f01` to `f03` and `d04` to `d06`, where a cache shows.
