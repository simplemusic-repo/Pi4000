/* stubs.S - pi4000usb.device: the RomTag and the register entry points.
 * exec passes arguments in registers, the C side takes them on the stack;
 * d2-d7/a2-a6 survive both.
 * SPDX-License-Identifier: MIT */
        .text
        .globl  _start, functab, init_stub, irq_stub, devname, idstring
_start:
        moveq   #-1,%d0                 | started as a program: do nothing
        rts

        .even
romtag:
        .word   0x4AFC                  | rt_MatchWord
        .long   romtag                  | rt_MatchTag
        .long   romtag_end              | rt_EndSkip
        .byte   0x80                    | rt_Flags: RTF_AUTOINIT
        .byte   1                       | rt_Version
        .byte   3                       | rt_Type: NT_DEVICE
        .byte   0                       | rt_Pri
        .long   devname                 | rt_Name
        .long   idstring                | rt_IdString
        .long   inittab                 | rt_Init
romtag_end:

functab:
        .long   open_stub, close_stub, expunge_stub, null_stub, beginio_stub, abort_stub
        .long   -1

| d0 = device base, a0 = seglist, a6 = SysBase -> d0 = device base
init_stub:
        move.l  %a0,-(%sp)
        move.l  %d0,-(%sp)
        jsr     dev_init
        addq.l  #8,%sp
        rts
| a1 = io, d0 = unit, d1 = flags, a6 = device
open_stub:
        move.l  %d0,-(%sp)
        move.l  %a1,-(%sp)
        move.l  %a6,-(%sp)
        jsr     dev_open
        lea     12(%sp),%sp
        rts
close_stub:
        move.l  %a1,-(%sp)
        move.l  %a6,-(%sp)
        jsr     dev_close
        addq.l  #8,%sp
        rts
expunge_stub:
        move.l  %a6,-(%sp)
        jsr     dev_expunge
        addq.l  #4,%sp
        rts
null_stub:
        moveq   #0,%d0
        rts
beginio_stub:
        move.l  %a1,-(%sp)
        move.l  %a6,-(%sp)
        jsr     dev_beginio
        addq.l  #8,%sp
        rts
abort_stub:
        move.l  %a1,-(%sp)
        move.l  %a6,-(%sp)
        jsr     dev_abort
        addq.l  #8,%sp
        rts
| interrupt server: a1 = is_Data; d0 = 0, Z set: the next server runs too
irq_stub:
        move.l  %a1,-(%sp)
        jsr     dev_irq
        addq.l  #4,%sp
        moveq   #0,%d0
        rts

devname:  .asciz "pi4000usb.device"
idstring: .asciz "pi4000usb.device 1.0 (31.12.2026) Pi4000\r\n"
        .even
