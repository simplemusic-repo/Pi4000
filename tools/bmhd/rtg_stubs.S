/* rtg_stubs.S — uaegfx.card (rtg.c): register entry points.
 * rtg.library calls the library vectors with a6 = card base, the BoardInfo
 * hooks with a6 unset. C takes stack arguments; d2-d7/a2-a6 survive it.
 * SPDX-License-Identifier: MIT
 */
        .text
        .globl  rtgs_open, rtgs_close, rtgs_expunge, rtgs_null, rtgs_findcard, rtgs_initcard
        .globl  rtgs_setswitch, rtgs_setcolorarray, rtgs_setdac, rtgs_setgc, rtgs_setpanning
        .globl  rtgs_bytesperrow, rtgs_calcmemory, rtgs_compatformats, rtgs_setdisplay
        .globl  rtgs_resolveclock, rtgs_getclock, rtgs_nop

rtgs_open:
        move.l  %a6,-(%sp)
        jsr     rtgc_open
        addq.l  #4,%sp
        rts
rtgs_close:
        move.l  %a6,-(%sp)
        jsr     rtgc_close
        addq.l  #4,%sp
        rts
rtgs_expunge:
rtgs_null:
        moveq   #0,%d0
        rts
| FindCard(bi a0), a6 = base
rtgs_findcard:
        move.l  %a6,-(%sp)
        move.l  %a0,-(%sp)
        jsr     rtgc_findcard
        addq.l  #8,%sp
        rts
| InitCard(bi a0, tooltypes a1)
rtgs_initcard:
        move.l  %a0,-(%sp)
        jsr     rtgc_initcard
        addq.l  #4,%sp
        rts
| SetSwitch(bi a0, state d0) -> old
rtgs_setswitch:
        move.l  %d0,-(%sp)
        move.l  %a0,-(%sp)
        jsr     rtgc_setswitch
        addq.l  #8,%sp
        rts
| SetDisplay(bi a0, state d0) -> old
rtgs_setdisplay:
        move.l  %d0,-(%sp)
        move.l  %a0,-(%sp)
        jsr     rtgc_setdisplay
        addq.l  #8,%sp
        rts
| SetGC(bi a0, modeinfo a1, border d0)
rtgs_setgc:
        move.l  %d0,-(%sp)
        move.l  %a1,-(%sp)
        move.l  %a0,-(%sp)
        jsr     rtgc_setgc
        lea     12(%sp),%sp
        rts
| SetPanning(bi a0, addr a1, width d0, x d1, y d2, format d7)
rtgs_setpanning:
        move.l  %d7,-(%sp)
        move.l  %d2,-(%sp)
        move.l  %d1,-(%sp)
        move.l  %d0,-(%sp)
        move.l  %a1,-(%sp)
        move.l  %a0,-(%sp)
        jsr     rtgc_setpanning
        lea     24(%sp),%sp
        rts
| CalculateBytesPerRow(bi a0, width d0, format d7) -> d0
rtgs_bytesperrow:
        move.l  %d7,-(%sp)
        move.l  %d0,-(%sp)
        move.l  %a0,-(%sp)
        jsr     rtgc_bytesperrow
        lea     12(%sp),%sp
        rts
| CalculateMemory(bi a0, addr a1, format d7) -> addr: no planar, no aperture
rtgs_calcmemory:
        move.l  %a1,%d0
        rts
| GetCompatibleFormats: every chunky format lives next to every other
rtgs_compatformats:
        move.l  #0x3ffe,%d0
        rts
| ResolvePixelClock(bi a0, modeinfo a1, clock d0, format d7) -> index 0
rtgs_resolveclock:
        move.l  %d0,44(%a1)
        move.b  #98,42(%a1)
        move.b  #14,43(%a1)
        moveq   #0,%d0
        rts
| GetPixelClock(bi a0, modeinfo a1, index d0, format d7): the mode's own
rtgs_getclock:
        move.l  44(%a1),%d0
        rts
| SetColorArray(bi a0, start d0, count d1)
rtgs_setcolorarray:
        move.l  %d1,-(%sp)
        move.l  %d0,-(%sp)
        move.l  %a0,-(%sp)
        jsr     rtgc_setcolorarray
        lea     12(%sp),%sp
        rts
| SetDAC, SetClock & co, WaitVerticalSync
rtgs_setdac:
rtgs_nop:
        rts
