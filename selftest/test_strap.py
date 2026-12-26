#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""The first registers of the system controller, read from the monitor: chip id, revision
and straps as on a Lidl gateway, bit 23 of the straps clear after the power-on and set
after a reset, and the strap= option. No guest code.

  test_strap.py [--qemu PATH]
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

KIT = Path(__file__).resolve().parent.parent
READ = "xp /3wx 0x18000000\n"


def registers(qemu, option):
    """The three words at power-on, then after a reset."""
    with tempfile.NamedTemporaryFile() as flash:
        flash.truncate(4 << 20)
        out = subprocess.run([str(qemu), "-M", f"rtl8196e,flash={flash.name}{option}", "-m", "32", "-display", "none",
                              "-serial", "none", "-nic", "none", "-S", "-monitor", "stdio"],
                             input=f"{READ}system_reset\n{READ}quit\n", stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, text=True, timeout=30).stdout
    found = re.findall(r"^0*18000000: (\S+) (\S+) (\S+)", out, re.M)
    if len(found) != 2:
        sys.exit(out)
    return [[int(v, 16) for v in words] for words in found]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--qemu", default=os.environ.get("QEMU", KIT / "qemu-src/build/qemu-system-mips"), type=Path)
    args = ap.parse_args()
    good = True
    for option, strap in (("", 0x100218), (",strap=0x104218", 0x104218)):
        want = [[0x8196e001, 2, strap], [0x8196e001, 2, strap | 1 << 23]]
        got = registers(args.qemu, option)
        ok = got == want
        good = good and ok
        print("PASS" if ok else "FAIL", f"strap{option or ' (default)'}:",
              " then ".join(" ".join(f"{v:x}" for v in words) for words in got))
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
