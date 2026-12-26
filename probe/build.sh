#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
#
# build.sh — the board probe, into $OUT (default out/): window-probe.elf for
# QEMU and window-probe.bin to load in a board's RAM at 0x80100000. Needs the
# Lexra toolchain of rtl8196e-linux on PATH.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${OUT:-$here/../out}
X=${CROSS_COMPILE:-mips-lexra-linux-musl-}
mkdir -p "$out"
command -v "${X}gcc" >/dev/null || { echo "ERROR: ${X}gcc not found on PATH" >&2; exit 1; }
"${X}gcc" -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-toplevel-reorder \
    -fno-tree-loop-distribute-patterns -fno-asynchronous-unwind-tables -mno-abicalls -fno-pic -G0 \
    -nostdlib -static -Wl,--build-id=none -T "$here/../selftest/baremetal.ld" \
    -o "$out/window-probe.elf" "$here/window-probe.c"
"${X}objcopy" -O binary "$out/window-probe.elf" "$out/window-probe.bin"
"${X}nm" "$out/window-probe.elf" | grep -q '^80100000 T _start$' ||
    { echo "ERROR: _start is not at 0x80100000, where the bootloader jumps" >&2; exit 1; }
