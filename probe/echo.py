#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""The computer's side of dma-probe: say hello to the board until it sends
datagrams, then send each one back. No privilege needed. A datagram that is not
32 whole functions of dma-probe is printed in hexadecimal: it left the board so.

  echo.py [BOARD]        default 192.168.1.6, where the probe answers

Start it before the probe, stop it with Ctrl-C.
"""
import socket
import struct
import sys

PORT = 4096
SIZE = 256
HELLO = 64


def whole(data):
    """32 times jr $31; ori $2, $0, tag | index, with one tag."""
    words = struct.unpack(f">{SIZE // 4}I", data)
    tag = words[1] & ~0x7ff
    return tag >> 16 == 0x3402 and all(words[2 * i] == 0x03e00008 and words[2 * i + 1] == tag | i
                                       for i in range(SIZE // 8))


def main():
    board = (sys.argv[1] if len(sys.argv) > 1 else "192.168.1.6", PORT)
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("", PORT))
    s.settimeout(0.2)
    count = 0
    while True:
        try:
            data, sender = s.recvfrom(2048)
        except socket.timeout:
            data = None
        except OSError as e:        # ICMP errors while the board is not there
            print(e, file=sys.stderr)
            continue
        try:
            if data is None:
                s.sendto(b"\0" * HELLO, board)
            elif sender == board and len(data) == SIZE:
                s.sendto(data, board)
                count += 1
                print(f"{count} datagrams sent back" + ("" if whole(data) else f", not whole: {data.hex()}"),
                      flush=True)
        except OSError as e:        # no route yet, or no answer to ARP
            print(e, file=sys.stderr)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
