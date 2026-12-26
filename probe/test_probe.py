#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run window-probe.elf on the machine, or read the console log of a board, and
compare the answers with window-probe.expected, what the model gives.

  test_probe.py [--qemu PATH] [--out DIR]
  test_probe.py --log FILE        a board's console, saved by the terminal

Exit code 0 when every line is the expected one, 1 otherwise. On a board a
difference is a result, not a failure: it says what the model gets wrong.
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
KIT = HERE.parent
TIMEOUT = 60


def report(text):
    """The lines of the last complete run in a console log."""
    lines = [line.rstrip() for line in text.replace("\r", "").split("\n")]
    starts = [i for i, line in enumerate(lines) if line.startswith("window-probe 3")]
    if not starts:
        return []
    lines = lines[starts[-1]:]
    ends = [i for i, line in enumerate(lines) if line.startswith("window-probe: end")]
    return [line for line in (lines[:ends[0] + 1] if ends else lines) if line]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--qemu", default=os.environ.get("QEMU", KIT / "qemu-src/build/qemu-system-mips"), type=Path)
    ap.add_argument("--out", default=os.environ.get("OUT", KIT / "out"), type=Path)
    ap.add_argument("--log", type=Path)
    args = ap.parse_args()
    if args.log:
        text = args.log.read_text(errors="replace")
    else:
        # the probe ends with a watchdog reset: -no-reboot turns it into an exit
        cmd = [str(args.qemu), "-M", "rtl8196e", "-m", "32", "-display", "none", "-monitor", "none", "-no-reboot",
               "-serial", "stdio", "-kernel", str(args.out / "window-probe.elf")]
        try:
            text = subprocess.run(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  timeout=TIMEOUT).stdout.decode(errors="replace")
        except subprocess.TimeoutExpired as e:
            text = (e.stdout or b"").decode(errors="replace")
    got = report(text)
    want = (HERE / "window-probe.expected").read_text().split("\n")[:-1]
    if not got:
        print(text or "nothing on the console")
        return 1
    same = True
    for i in range(max(len(got), len(want))):
        g, w = (x[i] if i < len(x) else "(no line)" for x in (got, want))
        # a line ending in * is a measurement: the model has no value for it
        ok = g.startswith(w[:-1]) if w.endswith("*") else g == w
        print(g if ok else f"{g}\n    model: {w}")
        same = same and ok
    print("as the model" if same else "DIFFERS from the model")
    return 0 if same else 1


if __name__ == "__main__":
    sys.exit(main())
