#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
#
# build.sh — the board probes, into $OUT (default out/): window-probe,
# dma-probe, core-probe and cctl-probe, .elf for QEMU and .bin to load in a board's RAM at
# 0x80100000. Needs the Lexra toolchain of rtl8196e-linux on PATH.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${OUT:-$here/../out}
X=${CROSS_COMPILE:-mips-lexra-linux-musl-}
mkdir -p "$out"
command -v "${X}gcc" >/dev/null || { echo "ERROR: ${X}gcc not found on PATH" >&2; exit 1; }
for p in window-probe dma-probe core-probe cctl-probe; do
    "${X}gcc" -O2 -Wall -Wextra -Werror -Wno-unused-function -ffreestanding -fno-builtin -fno-toplevel-reorder \
        -fno-tree-loop-distribute-patterns -fno-asynchronous-unwind-tables -mno-abicalls -fno-pic -G0 \
        -nostdlib -static -Wl,--build-id=none -T "$here/../selftest/baremetal.ld" \
        -o "$out/$p.elf" "$here/$p.c"
    "${X}objcopy" -O binary "$out/$p.elf" "$out/$p.bin"
    "${X}nm" "$out/$p.elf" | grep -q '^80100000 T _start$' ||
        { echo "ERROR: _start of $p is not at 0x80100000, where the bootloader jumps" >&2; exit 1; }
    # cctl-probe watches I-cache sets from 0x1800 up: its code must end below
    if [ "$p" = cctl-probe ]; then
        end=0
        while read -r at size _; do
            ((16#$at + 16#$size <= end)) || end=$((16#$at + 16#$size))
        done < <("${X}nm" -S "$out/$p.elf" | grep -i ' t ' | grep -E '^[0-9a-f]+ [0-9a-f]+ ')
        ((end > 0x80100000 && end <= 0x80101800)) ||
            { printf 'ERROR: the code of %s ends at %x, past 80101800\n' "$p" "$end" >&2; exit 1; }
    fi
done
