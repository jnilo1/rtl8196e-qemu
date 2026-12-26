#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run dmem.elf and imem.elf (dmem.S, imem.S) on the machine: the on-chip data
and instruction RAM, and what the kernel's imem.S relies on. Each program prints
its verdict on the console. Needs what selftest/build.sh writes to OUT and the
QEMU of build.sh.

  test_windows.py [--qemu PATH] [--out DIR] [dmem|imem ...]

Exit code 0 when every program says PASS, 1 otherwise.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import time

KIT = Path(__file__).resolve().parents[1]
PROGRAMS = ("dmem", "imem")
TIMEOUT = 20


def run(qemu, out, name):
    proc = subprocess.Popen([str(qemu), "-M", "rtl8196e", "-m", "32", "-display", "none", "-monitor", "none",
                             "-serial", "stdio", "-kernel", str(out / f"{name}.elf")],
                            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    verdict = re.compile(rf"{name}: (PASS|FAIL .)".encode())
    console, end = b"", time.monotonic() + TIMEOUT
    try:
        os.set_blocking(proc.stdout.fileno(), False)
        while time.monotonic() < end and proc.poll() is None and not verdict.search(console):
            time.sleep(0.1)
            console += proc.stdout.read() or b""
    finally:
        proc.kill()
        proc.wait()
    text = console.decode(errors="replace").replace("\r", "").strip()
    print(text or f"{name}: no verdict on the console")
    return f"{name}: PASS" in text


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--qemu", default=os.environ.get("QEMU", KIT / "qemu-src/build/qemu-system-mips"), type=Path)
    ap.add_argument("--out", default=os.environ.get("OUT", KIT / "out"), type=Path)
    ap.add_argument("programs", nargs="*", metavar="PROGRAM", help="dmem or imem (default: both)")
    args = ap.parse_args()
    for name in args.programs:
        if name not in PROGRAMS:
            ap.error(f"unknown program {name}")
    results = [run(args.qemu, args.out, name) for name in args.programs or PROGRAMS]
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
