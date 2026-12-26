# Changelog

Versions follow README.md, "Versions".

## [Unreleased]

First release as a repository of its own, split from rtl8196e-linux v1.5.1
(`tests/qemu/`) with the history of the files.

- QEMU v11.1.4, `rlx4181` CPU and `rtl8196e` machine. The patched source tree is
  identical to the one rtl8196e-linux v1.5.1 builds.
- `patches-wire/` and `WIRE=1`: the variant with links of finite rate, until now
  part of the throughput bench of rtl8196e-linux.
- I-cache, D-cache and cost plugins, trace replay, D-MEM and D-cache self-tests.
- Container with QEMU, the plugins and a demonstration kernel, for each release.
- The cost plugin prices memory and pipeline as measured on a board on 2026-12-26. Its
  arguments are not those of the plugin of rtl8196e-linux v1.5.1.
