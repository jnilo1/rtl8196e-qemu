#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run dmem.elf (dmem.S) on the machine: the SDRAM -> D-MEM copy sequence of the
kernel's imem.S and what it relies on. The program prints its verdict on the
console. Needs what selftest/build.sh writes to OUT and the QEMU of build.sh.

  test_dmem.py [--qemu PATH] [--out DIR]

Exit code 0 on "dmem: PASS", 1 otherwise.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import time

KIT = Path(__file__).resolve().parents[1]
TIMEOUT = 20


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--qemu", default=os.environ.get("QEMU", KIT / "qemu-src/build/qemu-system-mips"), type=Path)
    ap.add_argument("--out", default=os.environ.get("OUT", KIT / "out"), type=Path)
    args = ap.parse_args()
    proc = subprocess.Popen([str(args.qemu), "-M", "rtl8196e", "-m", "32", "-display", "none", "-monitor", "none",
                             "-serial", "stdio", "-kernel", str(args.out / "dmem.elf")],
                            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    console, end = b"", time.monotonic() + TIMEOUT
    try:
        os.set_blocking(proc.stdout.fileno(), False)
        while time.monotonic() < end and proc.poll() is None and not re.search(rb"dmem: (PASS|FAIL .)", console):
            time.sleep(0.1)
            console += proc.stdout.read() or b""
    finally:
        proc.kill()
        proc.wait()
    text = console.decode(errors="replace").replace("\r", "").strip()
    print(text or "no verdict on the console")
    return 0 if "dmem: PASS" in text else 1


if __name__ == "__main__":
    sys.exit(main())
