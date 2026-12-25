/* SPDX-License-Identifier: GPL-2.0-only */
/* one segment in KSEG0, clear of the scratch areas from 0x80200000 */
ENTRY(_start)
SECTIONS
{
	. = 0x80100000;
	.text : { *(.text) *(.rodata*) }
	/DISCARD/ : { *(*) }
}
