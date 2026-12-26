#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""UART1, driven register by register through QEMU's qtest protocol: the MCR values
read on a Lidl gateway, a byte each way on the second -serial, and interrupt
source 13. No guest code.

  test_uart1.py [--qemu PATH]
"""
import argparse
import os
from pathlib import Path
import select
import socket
import subprocess
import sys
import tempfile
import time

KIT = Path(__file__).resolve().parent.parent
UART0, UART1 = 0x18002000, 0x18002100
DATA, IER, MCR = 0x00, 0x04, 0x10
GISR = 0x18003004
TIMEOUT = 20


class Machine:
    """The machine with its CPU stopped, and a socket on each UART."""

    def __init__(self, qemu, tmp):
        flash = Path(tmp, "flash")
        flash.touch()
        os.truncate(flash, 4 << 20)
        listener = socket.socket(socket.AF_UNIX)
        listener.settimeout(TIMEOUT)
        listener.bind(f"{tmp}/uart")
        listener.listen(2)
        serial = ["-serial", f"unix:{tmp}/uart"]
        self.proc = subprocess.Popen([str(qemu), "-M", f"rtl8196e,flash={flash}", "-m", "32", "-display", "none",
                                      "-monitor", "none", "-nic", "none", *serial, *serial,
                                      "-accel", "qtest", "-qtest", "stdio", "-qtest-log", "none"],
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        # QEMU opens them in the order of the command line.
        self.uart = [listener.accept()[0] for _ in range(2)]

    def ask(self, *words):
        print(*words, file=self.proc.stdin)
        answer = self.proc.stdout.readline().split()
        if not answer or answer[0] != "OK":
            sys.exit(f"qtest: {words}: {answer}")
        return int(answer[1], 0) if len(answer) > 1 else None

    def received(self, n):
        return self.uart[n].recv(1) if select.select([self.uart[n]], [], [], TIMEOUT)[0] else b""

    def silent(self, n):
        return not select.select([self.uart[n]], [], [], 0.2)[0]


def pending(m, want):
    """Whether source 13 comes to the wanted level: a byte from the socket takes a moment."""
    end = time.monotonic() + TIMEOUT
    while (m.ask("readl", GISR) >> 13 & 1) != want:
        if time.monotonic() > end:
            return False
        time.sleep(0.05)
    return True


def checks(m):
    # What the driver writes and what the board then reads: CRTSCTS, -CRTSCTS, B0.
    for value in (0x2b000000, 0x0b000000, 0x28000000):
        m.ask("writel", UART1 + MCR, value)
        got = m.ask("readl", UART1 + MCR)
        yield f"MCR written {value:08x}, read {got:08x}", got == value
    m.ask("writeb", UART1 + MCR, 0x2b)
    got = m.ask("readb", UART1 + MCR), m.ask("readl", UART1 + MCR)
    yield "MCR written as a byte, read {:02x} and {:08x}".format(*got), got == (0x2b, 0x2b000000)
    m.ask("writeb", UART0 + MCR, 0x2b)
    got = m.ask("readb", UART0 + MCR)
    yield f"UART0 has no flow control bit: MCR written 2b, read {got:02x}", got == 0x0b

    m.ask("writeb", UART1 + DATA, ord("t"))
    yield "a byte sent reaches the second -serial, not the first", m.received(1) == b"t" and m.silent(0)

    m.ask("writeb", UART1 + IER, 1)
    yield "source 13 idle before a byte arrives", pending(m, 0)
    m.uart[1].sendall(b"r")
    yield "source 13 raised by a received byte", pending(m, 1)
    got = m.ask("readb", UART1 + DATA)
    yield f"the byte received is {got:02x}", got == ord("r")
    yield "source 13 idle once it is read", pending(m, 0)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--qemu", default=os.environ.get("QEMU", KIT / "qemu-src/build/qemu-system-mips"), type=Path)
    args = ap.parse_args()
    good = True
    with tempfile.TemporaryDirectory() as tmp:
        m = Machine(args.qemu, tmp)
        try:
            for name, ok in checks(m):
                good = good and ok
                print("PASS" if ok else "FAIL", f"uart1: {name}")
        finally:
            m.proc.kill()
            m.proc.wait()
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
