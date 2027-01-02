/* bsdsock_stubs.S — bsdsocket.library (bsdsock.c): the library's vectors.
 * Each puts the registers a call may have its arguments in on the stack and
 * hands over their address (struct Regs); C returns d0, and d2-d7/a2-a6 survive it.
 * SPDX-License-Identifier: MIT
 */
        .text
        .macro  V name
        .globl  bs_\name
bs_\name:
        movem.l %d0-%d3/%a0-%a3/%a6,-(%sp)
        move.l  %sp,-(%sp)
        jsr     bsd_\name
        lea     40(%sp),%sp
        rts
        .endm

        V open
        V close
        V null
        V socket
        V bind
        V listen
        V accept
        V connect
        V sendto
        V send
        V recvfrom
        V recv
        V shutdown
        V setsockopt
        V getsockopt
        V getsockname
        V getpeername
        V ioctl
        V closesocket
        V waitselect
        V setsignals
        V getdtablesize
        V obtain
        V release
        V releasecopy
        V errno
        V seterrnoptr
        V ntoa
        V inetaddr
        V lnaof
        V netof
        V makeaddr
        V inetnetwork
        V hostbyname
        V hostbyaddr
        V netbyname
        V netbyaddr
        V servbyname
        V servbyport
        V protobyname
        V protobynumber
        V syslog
        V dup2
        V sendmsg
        V recvmsg
        V gethostname
        V gethostid
        V taglist
        V getevents

        .globl  bs_irq, bs_vbl, bs_fdcall
| interrupt servers: a1 = is_Data; d0 = 0, Z set: the next server runs too
bs_irq:
        move.l  %a1,-(%sp)
        jsr     bsd_irq
        addq.l  #4,%sp
        moveq   #0,%d0
        rts
bs_vbl:
        move.l  %a1,-(%sp)
        jsr     bsd_vbl
        addq.l  #4,%sp
        moveq   #0,%d0
        rts
| bs_fdcall(fn, fd, action): the program's own table of descriptors (SBTC_FDCALLBACK)
| d0 = fd, d1 = action -> d0 = 0 or an error
bs_fdcall:
        movem.l %d2-%d7/%a2-%a6,-(%sp)
        move.l  48(%sp),%a0
        move.l  52(%sp),%d0
        move.l  56(%sp),%d1
        jsr     (%a0)
        movem.l (%sp)+,%d2-%d7/%a2-%a6
        rts
