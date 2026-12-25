# syntax=docker/dockerfile:1
# SPDX-License-Identifier: GPL-2.0-only
#
# The emulator ready to run: ghcr.io/jnilo1/rtl8196e-qemu:<version>. It holds
# the binaries CI tested (dist/image/, from ci/package.sh), built on the same
# Ubuntu release. Their sources are attached to the GitHub release of the
# same version. README.md, "Run it in a container".

FROM ubuntu:24.04@sha256:b70dd3c4c01054b2d52f59986b17a9b070612a0a8eee1bc8a8dde885bd120e18
RUN apt-get update && \
    DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
        libglib2.0-0t64 libslirp0 libpixman-1-0 libpng16-16t64 libncursesw6 \
        libbz2-1.0 libstdc++6 zlib1g && \
    rm -rf /var/lib/apt/lists/*
COPY dist/image/ /opt/rtl8196e/
COPY ci/rtl8196e-demo /opt/rtl8196e/bin/
ENV PATH=/opt/rtl8196e/bin:$PATH
RUN qemu-system-mips -machine help | grep -w rtl8196e && \
    qemu-system-mips-wire -machine help | grep -w rtl8196e
WORKDIR /work
CMD ["rtl8196e-demo"]
