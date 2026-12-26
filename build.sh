#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
#
# build.sh — qemu-system-mips with the rtl8196e machine: the QEMU release named
# below plus patches/, applied in name order. Linux or macOS; it installs
# nothing (README.md lists the host packages).
#
#   QEMU_SRC=<dir>  source and build tree (default qemu-src/; with WIRE=1,
#                   qemu-src-wire/). The binary is $QEMU_SRC/build/qemu-system-mips
#   WIRE=1          add patches-wire/: links of finite rate and a peer in
#                   virtual time, which plugins/cost.c needs
#   PREPARE=1       stop once the patched tree is there and checked
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
TAG=v11.1.4
COMMIT=d82d183997549b1c62836a19621dad1cb48fbaf5   # what TAG named when the patches were tested
# Git tree the patches must produce: a changed patch changes it, with intent.
TREE=e9f4d7c4f2cbda0e103f153efc3c8f83188b978a
patches=("$HERE"/patches/*.patch)
SRC=$HERE/qemu-src
if [ "${WIRE:-0}" = 1 ]; then
  TREE=8726c66f27dd22594044f79812038f1e8037e4ca
  patches+=("$HERE"/patches-wire/*.patch)
  SRC=$HERE/qemu-src-wire
fi
SRC=${QEMU_SRC:-$SRC}
if [ ! -d "$SRC/.git" ]; then
  git -c advice.detachedHead=false clone -q --depth 1 -b $TAG https://gitlab.com/qemu-project/qemu.git "$SRC"
  got=$(git -C "$SRC" rev-parse HEAD)
  if [ "$got" != $COMMIT ]; then
    echo "ERROR: $TAG is $got, not $COMMIT; remove $SRC and check the tag" >&2
    exit 1
  fi
  git -C "$SRC" -c user.name=build -c user.email=build@localhost am -q "${patches[@]}"
fi
cd "$SRC"
# A failed clone or git am can leave .git present on the next invocation.
if [ "$(git rev-parse 'HEAD^{tree}')" != "$TREE" ] || ! git diff --quiet HEAD --; then
  echo "ERROR: expected the clean patched QEMU tree $TREE, got $(git rev-parse 'HEAD^{tree}')." >&2
  echo "  Set QEMU_SRC to a fresh directory." >&2
  exit 1
fi
[ "${PREPARE:-0}" = 0 ] || exit 0
[ -f build/build.ninja ] || ./configure --target-list=mips-softmmu --enable-plugins --enable-slirp --disable-docs \
  --disable-werror --disable-cocoa --disable-sdl --disable-gtk --disable-vnc --disable-tools \
  --disable-guest-agent >/dev/null
jobs=$( (nproc || sysctl -n hw.ncpu) 2>/dev/null)
make -C build -j"$jobs" qemu-system-mips >/dev/null
echo "built $SRC/build/qemu-system-mips"
