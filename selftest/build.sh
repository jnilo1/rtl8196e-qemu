#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
#
# build.sh — the bare-metal programs of the self-tests, into $OUT (default
# out/): dmem.elf, imem.elf and dcache-pattern.elf. Needs the Lexra toolchain of
# rtl8196e-linux on PATH (README.md, "Self-tests").
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${OUT:-$here/../out}
X=${CROSS_COMPILE:-mips-lexra-linux-musl-}
mkdir -p "$out"
command -v "${X}gcc" >/dev/null || { echo "ERROR: ${X}gcc not found on PATH" >&2; exit 1; }
for p in dmem imem dcache-pattern; do
    "${X}gcc" -nostdlib -static -mno-abicalls -fno-pic -G0 -Wl,--build-id=none \
        -T "$here/baremetal.ld" -o "$out/$p.elf" "$here/$p.S"
done
