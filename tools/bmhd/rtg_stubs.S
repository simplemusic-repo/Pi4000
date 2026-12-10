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
        .globl  rtgs_setsprite, rtgs_setspritepos, rtgs_setspriteimage, rtgs_setspritecolor
        .globl  rtgs_waitvsync, rtgs_getvsync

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
| v1.21: the hardware sprite. SetSprite(bi a0, on d0, format d7) -> d0
rtgs_setsprite:
        movem.l %d1/%a0-%a1,-(%sp)
        move.l  %d0,-(%sp)
        move.l  %a0,-(%sp)
        jsr     rtgc_setsprite
        addq.l  #8,%sp
        movem.l (%sp)+,%d1/%a0-%a1
        rts
| SetSpritePosition(bi a0, format d7) -> d0
rtgs_setspritepos:
        movem.l %d1/%a0-%a1,-(%sp)
        move.l  %a0,-(%sp)
        jsr     rtgc_setspritepos
        addq.l  #4,%sp
        movem.l (%sp)+,%d1/%a0-%a1
        rts
| SetSpriteImage(bi a0, format d7) -> d0
rtgs_setspriteimage:
        movem.l %d1/%a0-%a1,-(%sp)
        move.l  %a0,-(%sp)
        jsr     rtgc_setspriteimage
        addq.l  #4,%sp
        movem.l (%sp)+,%d1/%a0-%a1
        rts
| SetSpriteColor(bi a0, index d0, red d1, green d2, blue d3, format d7) -> d0
rtgs_setspritecolor:
        movem.l %d1/%a0-%a1,-(%sp)
        move.l  %d3,-(%sp)
        move.l  %d2,-(%sp)
        move.l  %d1,-(%sp)
        move.l  %d0,-(%sp)
        move.l  %a0,-(%sp)
        jsr     rtgc_setspritecolor
        lea     20(%sp),%sp
        movem.l (%sp)+,%d1/%a0-%a1
        rts
| v1.22: WaitVerticalSync(bi a0, end d0), GetVSyncState(bi a0, end d0) -> d0
rtgs_waitvsync:
        movem.l %d0-%d1/%a0-%a1,-(%sp)
        move.l  %a0,-(%sp)
        jsr     rtgc_waitvsync
        addq.l  #4,%sp
        movem.l (%sp)+,%d0-%d1/%a0-%a1
        rts
rtgs_getvsync:
        movem.l %d1/%a0-%a1,-(%sp)
        move.l  %a0,-(%sp)
        jsr     rtgc_getvsync
        addq.l  #4,%sp
        movem.l (%sp)+,%d1/%a0-%a1
        rts
| SetDAC, SetClock & co, WaitVerticalSync
rtgs_setdac:
rtgs_nop:
        rts

/* ---- drawing (v0.84): rtgc_* return 1 = done, 0 = let the default do it.
 * The default sits in the slot after the hook (P96: its software routine,
 * AROS: a stub that tells p96gfx to draw itself) and gets the registers
 * exactly as they came. movem to registers leaves the flags alone. */
        .globl  rtgs_fillrect, rtgs_invertrect, rtgs_blitrect, rtgs_blitrectnmc
        .globl  rtgs_blittemplate, rtgs_blitpattern

        .macro  FALLBACK off
        movem.l (%sp)+,%d0-%d1/%a0-%a1
        bne.s   1f
        move.l  \off+4(%a0),-(%sp)
1:      rts
        .endm

| FillRect(bi a0, ri a1, x d0, y d1, w d2, h d3, pen d4, mask d5, fmt d7)
rtgs_fillrect:
        movem.l %d0-%d1/%a0-%a1,-(%sp)
        movem.l %d0-%d5/%d7/%a0-%a1,-(%sp)
        jsr     rtgc_fillrect
        lea     36(%sp),%sp
        tst.l   %d0
        FALLBACK 382
| InvertRect(bi a0, ri a1, x d0, y d1, w d2, h d3, mask d4, fmt d7)
rtgs_invertrect:
        movem.l %d0-%d1/%a0-%a1,-(%sp)
        movem.l %d0-%d4/%d7/%a0-%a1,-(%sp)
        jsr     rtgc_invertrect
        lea     32(%sp),%sp
        tst.l   %d0
        FALLBACK 390
| BlitRect(bi a0, ri a1, sx d0, sy d1, dx d2, dy d3, w d4, h d5, mask d6, fmt d7)
rtgs_blitrect:
        movem.l %d0-%d1/%a0-%a1,-(%sp)
        movem.l %d0-%d7/%a0-%a1,-(%sp)
        jsr     rtgc_blitrect
        lea     40(%sp),%sp
        tst.l   %d0
        FALLBACK 398
| BlitRectNoMaskComplete(bi a0, src a1, dst a2, sx d0, sy d1, dx d2, dy d3,
|                        w d4, h d5, opcode d6, fmt d7)
rtgs_blitrectnmc:
        movem.l %d0-%d1/%a0-%a1,-(%sp)
        movem.l %d0-%d7/%a0-%a2,-(%sp)
        jsr     rtgc_blitrectnmc
        lea     44(%sp),%sp
        tst.l   %d0
        FALLBACK 430
| BlitTemplate(bi a0, ri a1, template a2, x d0, y d1, w d2, h d3, mask d4, fmt d7)
rtgs_blittemplate:
        movem.l %d0-%d1/%a0-%a1,-(%sp)
        movem.l %d0-%d4/%d7/%a0-%a2,-(%sp)
        jsr     rtgc_blittemplate
        lea     36(%sp),%sp
        tst.l   %d0
        FALLBACK 406
| BlitPattern(bi a0, ri a1, pattern a2, x d0, y d1, w d2, h d3, mask d4, fmt d7)
rtgs_blitpattern:
        movem.l %d0-%d1/%a0-%a1,-(%sp)
        movem.l %d0-%d4/%d7/%a0-%a2,-(%sp)
        jsr     rtgc_blitpattern
        lea     36(%sp),%sp
        tst.l   %d0
        FALLBACK 414
