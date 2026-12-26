# Changelog

Versions follow README.md, "Versions".

## [Unreleased]

First release as a repository of its own, split from rtl8196e-linux v1.5.1
(`tests/qemu/`) with the history of the files.

- QEMU v11.1.4, `rlx4181` CPU and `rtl8196e` machine, as in rtl8196e-linux
  v1.5.1.
- I-MEM is modelled: a fill copies the SDRAM under the instruction window, and
  the code of the window runs from that copy. Until now it ran from SDRAM.
  `docs/MODEL.md` says what is assumed.
- `patches-wire/` and `WIRE=1`: the variant with links of finite rate, until now
  part of the throughput bench of rtl8196e-linux.
- I-cache, D-cache and cost plugins, trace replay, D-MEM, I-MEM and D-cache self-tests.
- Container with QEMU, the plugins and a demonstration kernel, for each release.
