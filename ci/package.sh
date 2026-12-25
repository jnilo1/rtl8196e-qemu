#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
#
# package.sh <platform checkout> <version> — after ci/test.sh, in the same
# image: gather what a release ships, into dist/:
#
#   image/   context files of ci/Dockerfile: both QEMU binaries, stripped, the
#            plugins and the demonstration kernel
#   assets/  the sources of all of it, attached to the GitHub release:
#            the patched QEMU tree, and the demonstration kernel's (kernel.org
#            tarball, BusyBox tarball, rtl8196e-linux at its pin)
set -euo pipefail
platform=$(cd "$1" && pwd)
version=$2
cd "$(dirname "$0")/.."
rm -rf dist
mkdir -p dist/image/{bin,lib,demo} dist/assets
strip -o dist/image/bin/qemu-system-mips qemu-src/build/qemu-system-mips
strip -o dist/image/bin/qemu-system-mips-wire qemu-src-wire/build/qemu-system-mips
cp out/icache-replay dist/image/bin/
cp out/{icache,dcache,cost}.so dist/image/lib/

kit=$platform/tests/qemu/out
line=$(sed -n 's/^LINE=${KERNEL:-\(.*\)}$/\1/p' "$platform/tests/qemu/build.sh")
kernel=$(awk -F '\t' -v l="$line" '!/^#/ && $1 == l {print $2}' "$platform/kernel/lines.tsv")
[ -n "$kernel" ] || { echo "ERROR: no version for kernel line '$line'" >&2; exit 1; }
cp "$kit/vmlinux-off" dist/image/demo/vmlinux
cp "$kit/lidl.dtb" dist/image/demo/board.dtb
cp "$kit/initramfs.cpio" dist/image/demo/
cp LICENSE dist/image/

# The tree with what configure downloaded, less git and the build. patches-wire/
# is the only difference of the other binary, and is in this repository.
tar --exclude=.git --exclude=./build --transform "s|^\.|qemu-rtl8196e-$version|" \
    -C qemu-src -cf - . | xz -T0 -3 > "dist/assets/qemu-rtl8196e-$version-src.tar.xz"
# build_kernel.sh deletes the tarball it extracts: fetch it again, checked
# against kernel.org's sums.
python3 "$platform/ci/bump/kernel_bump.py" fetch --version "$kernel" >/dev/null
cp "$platform/kernel/linux-$kernel.tar.xz" "$kit"/src/busybox-*.tar.bz2 dist/assets/
git -C "$platform" archive --format=tar.gz --prefix=rtl8196e-linux/ \
    -o "$PWD/dist/assets/rtl8196e-linux-$(sed -n 's/^tag=//p' ci/platform.pin).tar.gz" HEAD
(cd dist/assets && sha256sum -- * > SHA256SUMS && cat SHA256SUMS)
