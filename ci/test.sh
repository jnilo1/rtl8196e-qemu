#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
#
# test.sh <platform checkout> — build everything and run every test. Run it in
# the build image of rtl8196e-linux (Lexra toolchain, QEMU's dependencies),
# from the root of this repository: .github/workflows/ci.yml does.
set -euo pipefail
platform=$(cd "$1" && pwd)
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
# The image sets QEMU and QEMU_KIT to its own copies: test ours.
unset QEMU_KIT QEMU_SRC
./build.sh
plugins/build.sh
selftest/build.sh
probe/build.sh
export QEMU=$root/qemu-src/build/qemu-system-mips
selftest/test_windows.py
selftest/test_dcache.py
selftest/test_strap.py
selftest/test_uart1.py
probe/test_probe.py
probe/test_probe.py dma-probe
probe/test_probe.py core-probe
probe/test_probe.py cctl-probe
echo "=== rtl8196e-linux tests/qemu, standard build"
"$platform/tests/qemu/build.sh"
"$platform/tests/qemu/run_tests.py"
echo "=== the single-interface kernel again, with code in I-MEM"
# The kernel tree of the build above, relinked with a policy. Its vmlinux goes
# to a directory of its own: ci/package.sh ships the one without.
imem=$(mktemp -d)
cp "$platform"/tests/qemu/out/{vmlinux-on,n302r.dtb,lidl.dtb,initramfs.cpio,dmem.elf} "$imem/"
line=$(sed -n 's/^LINE=${KERNEL:-\(.*\)}$/\1/p' "$platform/tests/qemu/build.sh")
KERNEL=$line BOARD=lidl BUILD_TAG=qemu-off KCONFIG_FILE=$platform/tests/qemu/out/kernel-off.config \
  IMEM_POLICY=$root/ci/imem-policy.tsv "$platform/kernel/build_kernel.sh" vmlinux
cp "$platform/kernel/linux-$line-qemu-off-rtl8196e/vmlinux" "$imem/vmlinux-off"
"$platform/tests/qemu/run_tests.py" --out "$imem" single
# Our trace plugin and replay against the platform's checks
cp out/icache.so out/icache-replay "$platform/tests/qemu/out/"
PYTHONDONTWRITEBYTECODE=1 "$platform/tests/qemu/icache/test_replay.py"
work=$(mktemp -d)
"$platform/tests/qemu/icache/capture.py" "$work/reference" --trace
"$platform/tests/qemu/icache/replay.py" "$work/reference" | tee "$work/replay.json"
echo "=== the same with WIRE=1"
WIRE=1 ./build.sh
QEMU=$root/qemu-src-wire/build/qemu-system-mips "$platform/tests/qemu/run_tests.py"
