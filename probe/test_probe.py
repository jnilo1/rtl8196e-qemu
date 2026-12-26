#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run a probe on the machine, or read the console log of a board, and compare the
answers with PROBE.expected, what the model gives.

  test_probe.py [PROBE] [--qemu PATH] [--out DIR]
  test_probe.py [PROBE] --log FILE        a board's console, saved by the terminal

PROBE is window-probe (default), dma-probe, core-probe or cctl-probe. For dma-probe
and core-probe this program also plays the computer of echo.py, at the other end of
the emulated cable.

Exit code 0 when every line is the expected one, 1 otherwise. On a board a
difference is a result, not a failure: it says what the model gets wrong.
"""
import argparse
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import threading

HERE = Path(__file__).resolve().parent
KIT = HERE.parent
TIMEOUT = 60
STARTS = ("window-probe 3", "dma-probe 5", "core-probe 2", "cctl-probe 1")


HOST, BOARD = bytes.fromhex("020000000002"), b"\xff" * 6
HOST_IP, BOARD_IP = bytes([192, 168, 1, 2]), bytes([192, 168, 1, 6])
PORT, SIZES, HELLO = 4096, (80, 256), 64


def datagram(payload):
    """A frame of the computer. It is broadcast: the switch model hands the CPU
    no unicast before a driver has written its tables."""
    udp = struct.pack(">HHHH", PORT, PORT, 8 + len(payload), 0) + payload
    head = struct.pack(">HHHHHH", 0x4500, 20 + len(udp), 0, 0, 0x4011, 0) + HOST_IP + BOARD_IP
    total = sum(struct.unpack(">10H", head))
    total = (total & 0xffff) + (total >> 16)
    return BOARD + HOST + b"\x08\0" + head[:10] + struct.pack(">H", ~total & 0xffff) + head[12:] + udp


def echo(server):
    """The computer: hello until the board sends, then each datagram sent back.
    The socket netdev carries each frame after its length."""
    link = server.accept()[0]
    link.settimeout(0.2)
    got = b""
    try:
        while True:
            try:
                data = link.recv(65536)
                if not data:
                    return
                got += data
            except socket.timeout:
                frame = datagram(bytes(HELLO))
                link.sendall(struct.pack(">I", len(frame)) + frame)
            while len(got) >= 4 and len(got) >= 4 + struct.unpack(">I", got[:4])[0]:
                size = struct.unpack(">I", got[:4])[0]
                frame, got = got[4:4 + size], got[4 + size:]
                # the payload ends where UDP says: the frame can carry room for a CRC
                data = frame[42:34 + int.from_bytes(frame[38:40], "big")]
                if len(data) in SIZES and frame[12:14] == b"\x08\0":
                    frame = datagram(data)
                    link.sendall(struct.pack(">I", len(frame)) + frame)
    except OSError:
        pass                        # QEMU is gone


def report(text, probe):
    """The lines of the last complete run in a console log."""
    lines = [line.rstrip() for line in text.replace("\r", "").split("\n")]
    starts = [i for i, line in enumerate(lines) if line in STARTS and line.startswith(probe)]
    if not starts:
        return []
    lines = lines[starts[-1]:]
    ends = [i for i, line in enumerate(lines) if line.startswith(f"{probe}: end")]
    return [line for line in (lines[:ends[0] + 1] if ends else lines) if line]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("probe", nargs="?", default="window-probe",
                    choices=["window-probe", "dma-probe", "core-probe", "cctl-probe"])
    ap.add_argument("--qemu", default=os.environ.get("QEMU", KIT / "qemu-src/build/qemu-system-mips"), type=Path)
    ap.add_argument("--out", default=os.environ.get("OUT", KIT / "out"), type=Path)
    ap.add_argument("--log", type=Path)
    args = ap.parse_args()
    if args.log:
        text = args.log.read_text(errors="replace")
    else:
        # the probe ends with a watchdog reset: -no-reboot turns it into an exit
        cmd = [str(args.qemu), "-M", "rtl8196e", "-m", "32", "-display", "none", "-monitor", "none", "-no-reboot",
               "-serial", "stdio", "-kernel", str(args.out / f"{args.probe}.elf")]
        if args.probe in ("dma-probe", "core-probe"):
            server = socket.create_server(("127.0.0.1", 0))
            cmd += ["-nic", f"socket,connect=127.0.0.1:{server.getsockname()[1]}"]
            threading.Thread(target=echo, args=(server,), daemon=True).start()
        try:
            text = subprocess.run(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  timeout=TIMEOUT).stdout.decode(errors="replace")
        except subprocess.TimeoutExpired as e:
            text = (e.stdout or b"").decode(errors="replace")
    got = report(text, args.probe)
    want = (HERE / f"{args.probe}.expected").read_text().split("\n")[:-1]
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
