/* bm_sock.h — Pi4000: what bsdsocket.library (68k, tools/bmhd/bsdsock.c) and
 * the kernel's sockets (bm_sock.c, core 2) share, in struct bmhd_shared.
 *
 * One request at a time: the 68k fills in op and its arguments and sets state
 * to BSK_REQ last; the kernel answers and sets BSK_DONE last. No request ever
 * waits for the network: what is not there yet is answered with BE_WOULDBLOCK,
 * and the 68k sleeps until st[] of that socket says something else.
 *
 * Waking: the 68k sets want to 1, looks (st, dns, state), then sleeps. After a
 * change the kernel counts seq up and, with want set, clears it, sets pend and
 * raises PORTS. want is set before looking, so nothing is missed.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef BM_SOCK_H
#define BM_SOCK_H
#include <stdint.h>

#define BSK_MAGIC  0x534F4331u           /* "SOC1" */
#define BSK_MAX    64u                   /* sockets of the whole Amiga */
#define BSK_DNS    8u
#define BSK_BUF    16384u
#define BSK_UDPMAX 9216u                 /* the longest datagram */

enum { BSK_IDLE, BSK_REQ, BSK_DONE };

/* op: h = the socket; a = arguments; -> res, or -1 with err; addr and port both ways */
enum {
    BSK_OPEN = 1,       /* a0 = 1 TCP, 2 UDP, 3 ICMP with its IP header (ping) -> socket */
    BSK_CLOSE,
    BSK_CONNECT,        /* addr, port */
    BSK_BIND,           /* addr, port */
    BSK_LISTEN,         /* a0 = backlog */
    BSK_ACCEPT,         /* -> the new socket; addr, port */
    BSK_SEND,           /* a0 = bytes in buf, a1 = 1: to addr, port -> bytes taken */
    BSK_RECV,           /* a0 = room, a1 = 1: leave it there -> bytes in buf; addr, port; a2 = the datagram's whole length */
    BSK_SHUTDOWN,       /* a0 = 0 in, 1 out, 2 both */
    BSK_NAME,           /* a0 = 0 own, 1 the other side's -> addr, port */
    BSK_SETOPT,         /* a0 = BSO_*, a1 = value */
    BSK_GETOPT,         /* a0 = BSO_* -> res */
    BSK_RESOLVE,        /* buf = name -> entry of dns[], or BSK_DNS: it is in addr already */
    BSK_FORGET,         /* a0 = entry of dns[] */
};
enum { BSO_ERROR = 1, BSO_TYPE, BSO_KEEPALIVE, BSO_NODELAY, BSO_REUSE, BSO_AVAIL, BSO_LISTENS, BSO_RCVBUF, BSO_SNDBUF };

/* st[] */
#define BST_READ    1u                   /* recv or accept answers at once (data, end, error) */
#define BST_WRITE   2u                   /* so does send */
#define BST_CONNECTING 4u
#define BST_CONNECTED  8u

/* ev[][]: counts of what happened, by bit number of the Amiga's FD_* */
enum { BEV_ACCEPT, BEV_CONNECT, BEV_OOB, BEV_READ, BEV_WRITE, BEV_ERROR, BEV_CLOSE, BEV_N = 8 };

enum { BDNS_FREE, BDNS_BUSY, BDNS_OK, BDNS_NO };

/* 4.4BSD's numbers, the Amiga's errno */
enum {
    BE_INTR = 4, BE_BADF = 9, BE_NOMEM = 12, BE_FAULT = 14, BE_INVAL = 22, BE_MFILE = 24, BE_PIPE = 32,
    BE_WOULDBLOCK = 35, BE_INPROGRESS, BE_ALREADY, BE_NOTSOCK, BE_DESTADDRREQ, BE_MSGSIZE, BE_PROTOTYPE,
    BE_NOPROTOOPT, BE_PROTONOSUPPORT, BE_SOCKTNOSUPPORT, BE_OPNOTSUPP, BE_PFNOSUPPORT, BE_AFNOSUPPORT,
    BE_ADDRINUSE, BE_ADDRNOTAVAIL, BE_NETDOWN, BE_NETUNREACH, BE_NETRESET, BE_CONNABORTED, BE_CONNRESET,
    BE_NOBUFS, BE_ISCONN, BE_NOTCONN, BE_SHUTDOWN, BE_TOOMANYREFS, BE_TIMEDOUT, BE_CONNREFUSED,
    BE_HOSTUNREACH = 65
};
_Static_assert(BE_ADDRINUSE == 48 && BE_CONNREFUSED == 61, "errno");

struct bmhd_sock {
    uint32_t magic, state, op, h;
    uint32_t a[4];
    uint32_t addr, port;
    int32_t  res;
    uint32_t err;
    uint32_t want, pend, seq, ms;        /* ms: the kernel's clock */
    uint32_t ip;                         /* the Pi's address, 0 = no network */
    uint32_t pad[3];
    uint32_t st[BSK_MAX];
    uint8_t  ev[BSK_MAX][BEV_N];
    struct { uint32_t state, ip; } dns[BSK_DNS];
    uint8_t  buf[BSK_BUF];
};
_Static_assert(sizeof(struct bmhd_sock) == 80 + 256 + 512 + 64 + 16384, "bmhd_sock");

void bm_sock_attach(volatile struct bmhd_sock *s);   /* bm_hd_map: every Amiga start */
void bm_sock_poll(void);                             /* core 2, every round */
#endif
