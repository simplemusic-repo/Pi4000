/* ahi_stubs.S — uae.resource (ahi.c): register entry points.
 * The three entries the Amiga calls are small pieces of code in RAM (ahi.c):
 * they push the address of our data and jump here. C takes stack arguments;
 * d2-d7/a2-a6 survive it.
 * SPDX-License-Identifier: MIT
 */
        .text
        .globl  uahi_get, uahi_trap, uahi_soft, uahi_cfg

| (sp) = data, 4(sp) = return; a0 = name -> d0 = function or 0
uahi_get:
        move.l  %a0,-(%sp)
        move.l  4(%sp),-(%sp)
        jsr     uahi_getfunc
        lea     12(%sp),%sp
        rts
| (sp) = data, 4(sp) = return; d0 = function, a0, d2, d3 = its arguments -> d0.
| As a trap of UAE's: no other register changes.
uahi_trap:
        movem.l %d1-%d7/%a0-%a6,-(%sp)
        move.l  56(%sp),%a1
        move.l  %d3,-(%sp)
        move.l  %d2,-(%sp)
        move.l  %a0,-(%sp)
        move.l  %d0,-(%sp)
        move.l  %a1,-(%sp)
        jsr     uahi_call
        lea     20(%sp),%sp
        movem.l (%sp)+,%d1-%d7/%a0-%a6
        addq.l  #4,%sp
        rts
| (sp) = data, 4(sp) = return, 8(sp) = arguments -> d0
uahi_cfg:
        movem.l %d1-%d7/%a0-%a6,-(%sp)
        pea     64(%sp)
        move.l  60(%sp),-(%sp)
        jsr     uahi_demux
        addq.l  #8,%sp
        movem.l (%sp)+,%d1-%d7/%a0-%a6
        addq.l  #4,%sp
        rts
| software interrupt: a1 = is_Data
uahi_soft:
        move.l  %a1,-(%sp)
        jsr     uahi_tick
        addq.l  #4,%sp
        moveq   #0,%d0
        rts
