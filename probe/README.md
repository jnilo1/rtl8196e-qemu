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

The `t` lines are nanoseconds per loop turn; only their differences count:

- a load miss costs t02 - t01 (far line) or t03 - t01 (following line);
- writing back the evicted line costs (t08 - t07) - (t02 - t01), or
  (t09 - t07) - (t03 - t01);
- t05 - t04 and t06 - t04 are the cost of a store miss, which includes a
  write-back if c01 says that it allocates.

Not covered: overlapping windows, which hung a kernel, and what DMA sees.
