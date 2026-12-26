/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Reset entry: MSR[VEC] and MSR[FP] on, stack in RAM, call main, spin. */
    .section .text.start, "ax"
    .globl _start
_start:
    lis     %r3, 0x0200         /* MSR_VEC */
    ori     %r3, %r3, 0x2000    /* MSR_FP */
    mtmsr   %r3
    isync
    lis     %r1, 0x0080         /* stack at 8 MB, real mode */
    li      %r0, 0
    stwu    %r0, -64(%r1)
    /*
     * Every exception vector a fault can take says which one it is and goes
     * to fault: otherwise an empty vector faults again and SRR0 and SRR1 of
     * the first fault are lost.
     */
    lis     %r4, fault@h
    ori     %r4, %r4, fault@l
    rlwinm  %r4, %r4, 0, 6, 29  /* the LI field of "ba fault" */
    oris    %r4, %r4, 0x4800
    ori     %r4, %r4, 2
    lis     %r3, 0x3800         /* li r0, vector */
    .irp    vector, 0x200, 0x300, 0x400, 0x500, 0x600, 0x700, 0x800, 0x900, 0xc00, 0xd00, 0xf00, 0xf20, 0x1300, 0x1600
    ori     %r5, %r3, \vector
    stw     %r5, \vector(0)
    stw     %r4, \vector + 4(0)
    .endr
    sync
    isync
    bl      main
1:  b       1b

/*
 * The fault record at 0x3000, which run.py reads: "FAUT", the vector, SRR0,
 * SRR1, LR.
 */
fault:
    li      %r3, 0x3000
    stw     %r0, 4(%r3)
    mfsrr0  %r4
    stw     %r4, 8(%r3)
    mfsrr1  %r4
    stw     %r4, 12(%r3)
    mflr    %r4
    stw     %r4, 16(%r3)
    sync
    lis     %r4, 0x4641
    ori     %r4, %r4, 0x5554
    stw     %r4, 0(%r3)
2:  b       2b
