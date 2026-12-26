/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Loaded into RAM by -device loader and entered at 1 MB (run.py). */
ENTRY(_start)
SECTIONS
{
    . = 0x00100000;
    .text : { KEEP(*(.text.start)) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.* .sdata2 .sdata2.*) }
    . = ALIGN(4096);    /* writes next to code would cost retranslation */
    .data : { *(.data .data.* .sdata .sdata.*) }
    .bss : { *(.bss .bss.* .sbss .sbss.*) *(COMMON) }
    /DISCARD/ : { *(.comment) *(.eh_frame) }
}
