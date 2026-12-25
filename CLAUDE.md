# rtl8196e-qemu — agent instructions

QEMU model of the Realtek RTL8196E, for every RTL8196E firmware. README.md says what is where.

- Everything here is written in English. Conventional Commits. No `Co-Authored-By` trailer.
- Belongs here: what describes the chip. A test that needs a kernel belongs to rtl8196e-linux (`tests/qemu/`).
- No vendor firmware, flash dump or extract of one, anywhere.
- `qemu-src*/` is generated. Change a patch, then the tree hash in `build.sh` (`TREE`, and the one of `WIRE=1`). Patches apply with no offset and no fuzz.
- A statement about the hardware says how it is known: measured, documented or assumed (`docs/MODEL.md`, updated with the model).
- Without a new option, the existing options behave as before; a change a user can notice goes to `CHANGELOG.md`.
- Never build guest code with a stock `mips-linux-gnu-gcc`: use the Lexra toolchain of rtl8196e-linux.
- The maintainer tags and publishes releases.
