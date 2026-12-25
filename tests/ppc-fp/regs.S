/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * lmw/stmw against single-word loads and stores, for every first register.
 * r3 = 27 source words, r4 = destination.  Old values of r14-r31 are kept on
 * the stack with stw/lwz only.
 */
    .macro save
    stwu    %r1, -96(%r1)
    .irp    n,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    stw     %r\n, (\n-12)*4(%r1)
    .endr
    .endm
    .macro restore
    .irp    n,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    lwz     %r\n, (\n-12)*4(%r1)
    .endr
    addi    %r1, %r1, 96
    blr
    .endm

    .text
    .irp    d,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    /* lmw, then each register stored on its own */
    .globl  lmw_\d
lmw_\d:
    save
    lmw     %r\d, 0(%r3)
    .irp    n,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    .if     \n >= \d
    stw     %r\n, (\n-\d)*4(%r4)
    .endif
    .endr
    restore
    /* each register loaded on its own, then stmw */
    .globl  stmw_\d
stmw_\d:
    save
    .irp    n,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    .if     \n >= \d
    lwz     %r\n, (\n-\d)*4(%r3)
    .endif
    .endr
    stmw    %r\d, 0(%r4)
    restore
    .endr

/*
 * The program interrupt, for exceptions() in fp_test.c: count it in SPRG1 and
 * go on after the instruction.
 */
    .globl  skip_insn
skip_insn:
    mtsprg  0, %r3
    mfsprg  %r3, 1
    addi    %r3, %r3, 1
    mtsprg  1, %r3
    mfsrr0  %r3
    addi    %r3, %r3, 4
    mtsrr0  %r3
    mfsprg  %r3, 0
    rfi

    .section .rodata
    .globl  lmw_tab
lmw_tab:
    .irp    d,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    .long   lmw_\d, stmw_\d
    .endr
