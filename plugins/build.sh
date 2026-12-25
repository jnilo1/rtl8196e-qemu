#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
#
# build.sh — the TCG plugins and the offline replay, into $OUT (default out/):
# icache.so, dcache.so, cost.so, icache-replay. Needs a C and a C++17 compiler,
# glib and zlib.
#
#   QEMU_SRC=<dir>  where QEMU's plugin header is (default qemu-src/)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
src=${QEMU_SRC:-$here/../qemu-src}
out=${OUT:-$here/../out}
mkdir -p "$out"
test -f "$src/include/plugins/qemu-plugin.h" || { echo "Run build.sh first or set QEMU_SRC" >&2; exit 1; }
for p in icache dcache cost; do
    # shellcheck disable=SC2046  # pkg-config prints several words
    "${CC:-cc}" -O3 -Wall -shared -fPIC -I "$src/include/plugins" "$here/$p.c" \
        $(pkg-config --cflags --libs glib-2.0 zlib) -o "$out/$p.so"
done
# shellcheck disable=SC2046
"${CXX:-c++}" -std=c++17 -O3 -Wall -Wextra "$here/replay.cpp" \
    $(pkg-config --cflags --libs zlib) -o "$out/icache-replay"
