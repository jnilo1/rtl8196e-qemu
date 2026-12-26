#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""The computer's side of dma-probe: say hello to the board until it sends
datagrams, then send each one back. No privilege needed.

  echo.py [BOARD]        default 192.168.1.6, the bootloader of a Lidl gateway

Start it before the probe, stop it with Ctrl-C.
"""
import socket
import sys

PORT = 4096
SIZE = 256
HELLO = 64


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
                print(f"{count} datagrams sent back", flush=True)
        except OSError as e:        # no route yet, or no answer to ARP
            print(e, file=sys.stderr)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
