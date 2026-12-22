/* start.S - WaitNet: the entry point and one call helper for library calls.
 * SPDX-License-Identifier: MIT
 */
        .text
        .globl  _start
_start:                                 | a0 = arguments, d0 = their length
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        move.l  %d0,-(%sp)
        move.l  %a0,-(%sp)
        jsr     cmain
        addq.l  #8,%sp
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

| ULONG lib_call(APTR base, LONG lvo, ULONG d0, ULONG d1, ULONG d2, ULONG d3, APTR a0, APTR a1)
        .globl  lib_call
lib_call:
        movem.l %d2-%d7/%a2-%a6,-(%sp)  | 44 bytes
        move.l  48(%sp),%a6
        move.l  52(%sp),%d7
        move.l  56(%sp),%d0
        move.l  60(%sp),%d1
        move.l  64(%sp),%d2
        move.l  68(%sp),%d3
        move.l  72(%sp),%a0
        move.l  76(%sp),%a1
        jsr     0(%a6,%d7.l)
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts

        .section .endskip,"a"
        .long   0
