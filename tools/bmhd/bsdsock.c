/* bsdsock.c — Pi4000: bsdsocket.library, the internet for the Amiga's programs
 * over the Pi's own connection, as WinUAE and Amiberry have it.
 *
 * There with F11 -> System -> Compatibility on UAE, from the start: no TCP/IP
 * stack and no network driver are needed on the Amiga. The sockets are the
 * kernel's (machine/arm/bm_sock.c, lwIP on core 2); the calls, the waiting, the
 * signals and the descriptors are here. Written from the published interface
 * of the library (AmiTCP/IP 4), no code of another one is in it.
 *
 * The library is last in exec's list: a stack that brings its own when it is
 * started (AmiTCP) comes before it. One that lies in LIBS: is not looked for
 * while this one is there.
 *
 * Every OpenLibrary() gets a base of its own, with its descriptors and errno.
 * Nothing here waits in the kernel: a call that has to wait sleeps in Wait(),
 * so Ctrl-C ends it (BE_INTR). See bm_sock.h for how it is woken.
 *
 * Not there yet: raw sockets (ping), names of addresses, multicast groups,
 * out-of-band data.
 *
 * Lives in bmhd.device's ROM module: no writable static data.
 *
 * SPDX-License-Identifier: MIT
 */
#include "amiga.h"
#include "../../machine/arm/bm_hd.h"

static void bdbg(const char *s) { while (*s) dbg_char(*s++); }

#define BSD_VERSION 4
#define BSD_NAME   "bsdsocket.library"
#define BSD_ID     "bsdsocket.library 4.1 (1.1.2027) Pi4000\r\n"
#define NT_LIBRARY 9
#define INTB_PORTS 3
#define SIGF_SINGLE 0x10u
#define SIGF_CTRL_C 0x1000u

#define FDMAX   256                      /* descriptors of one program */
#define FD_FREE (-1)
#define FD_HELD (-2)                     /* Dup2Socket(-1, fd): not to be given away */
#define PARKED  16

enum { FDCB_FREE, FDCB_ALLOC, FDCB_CHECK };

struct Bsd;
struct HostEnt { char *h_name; char **h_aliases; LONG h_addrtype, h_length; char **h_addr_list; };
struct ServEnt { char *s_name; char **s_aliases; LONG s_port; char *s_proto; };
struct ProtoEnt { char *p_name; char **p_aliases; LONG p_proto; };
struct SockAddr { UBYTE len, family; UWORD port; ULONG addr; ULONG zero[2]; };
struct IoVec { UBYTE *base; ULONG len; };
struct MsgHdr { APTR name; ULONG namelen; struct IoVec *iov; ULONG iovlen; APTR control; ULONG controllen; LONG flags; };
struct TagItem { ULONG tag, data; };
struct TimeVal { ULONG sec, usec; };
_Static_assert(sizeof(struct SockAddr) == 16 && sizeof(struct MsgHdr) == 28, "sockets");

struct Base {                            /* what a program has */
    struct Library lib;
    UWORD pad;
    struct Bsd *g;
    APTR  task;
    LONG  err, herr;
    APTR  errp; ULONG errsize;
    LONG *herrp;
    ULONG brk, sigio, sigurg, sigev;
    APTR  fdcb;
    ULONG nfd;
    WORD  fd[FDMAX];                     /* the kernel's socket, or FD_* */
    LONG  logstat, logfac, logmask; ULONG logtag;
    ULONG evnext;
    ULONG rto[BSK_MAX], sto[BSK_MAX];    /* SO_RCVTIMEO, SO_SNDTIMEO in ms, by socket */
    char  ntoa[16];
    struct HostEnt he; struct ServEnt se; struct ProtoEnt pe;
    char *none[1]; char *addrs[2]; ULONG addr;
    char  name[256];
};

struct Waiter { struct Waiter *next; APTR task; ULONG sig, end; UBYTE timed, own; BYTE bit; };

struct Bsd {                             /* the library itself */
    struct Library lib;
    UWORD pad;
    volatile struct bmhd_sock *n;
    struct SignalSemaphore sem;          /* one request at a time */
    UWORD pad2;
    struct Waiter *waiters;
    struct Interrupt ports, vbl;
    ULONG seq, lock;                     /* lock: what barrier() works on */
    ULONG in, out;                       /* bytes */
    LONG  nextid;
    UBYTE refs[BSK_MAX], nb[BSK_MAX], async[BSK_MAX], udp[BSK_MAX];
    ULONG evmask[BSK_MAX];
    struct Base *owner[BSK_MAX];         /* who gets its signals */
    ULONG got[BSK_MAX];                  /* events not asked for yet, FD_* */
    UBYTE seen[BSK_MAX][BEV_N];
    struct { LONG id; WORD h; } parked[PARKED];
};

struct Regs { ULONG d0, d1, d2, d3; APTR a0, a1, a2, a3; struct Base *a6; };

extern void bs_irq(void), bs_vbl(void);
extern LONG bs_fdcall(APTR fn, LONG fd, LONG action);

static inline void Signal(APTR task, ULONG sigs)
{
    register APTR a1 __asm__("a1") = task; register ULONG d0 __asm__("d0") = sigs; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -324(%%a6)\n\tmove.l (%%sp)+,%%a6"
                     : "+r"(a1), "+r"(d0) : [lbase] "a"(a6) : "d1", "a0", "cc", "memory");
}
static inline ULONG SetSignal(ULONG sigs, ULONG mask)
{
    register ULONG d0 __asm__("d0") = sigs; register ULONG d1 __asm__("d1") = mask; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -306(%%a6)\n\tmove.l (%%sp)+,%%a6"
                     : "+r"(d0), "+r"(d1) : [lbase] "a"(a6) : "a0", "a1", "cc", "memory");
    return d0;
}
static inline void AddLibrary(APTR lib) { (void)EXEC_A1(-396, lib); }

/* Emu68 ends a CAS with a barrier: what was written before is there for the other core */
static void barrier(struct Bsd *g)
{
    ULONG old = g->lock;
    __asm__ volatile("cas.l %0,%2,%1" : "+d"(old), "+m"(g->lock) : "d"(old + 1) : "cc", "memory");
}

/* ---- small things ---- */
static void copy(APTR to, const void *from, ULONG n) { if (n) CopyMem(from, to, n); }
static ULONG slen(const char *s) { ULONG n = 0; while (s[n]) n++; return n; }
static int low(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int same(const char *a, const char *b)
{
    while (*a && low(*a) == low(*b)) a++, b++;
    return *a == *b;
}
static const char *item(const char *list, ULONG i)     /* "a\0b\0\0" */
{
    while (i-- && *list) list += slen(list) + 1;
    return list;
}

static LONG fail(struct Base *b, LONG e)
{
    b->err = e;
    if (b->errp) {
        if (b->errsize == 1) *(UBYTE *)b->errp = (UBYTE)e;
        else if (b->errsize == 2) *(UWORD *)b->errp = (UWORD)e;
        else *(LONG *)b->errp = e;
    }
    return -1;
}
static LONG hfail(struct Base *b, LONG e)
{
    b->herr = e;
    if (b->herrp) *b->herrp = e;
    return 0;
}

/* ---- waiting ---- */
static void sleeper(struct Bsd *g, struct Waiter *w, ULONG ms)     /* ms: 0 = for ever */
{
    w->task = FindTask(0);
    w->bit = (BYTE)AllocSignal(-1);
    w->own = w->bit >= 0;
    w->sig = w->own ? 1u << w->bit : SIGF_SINGLE;       /* all 16 taken: the one exec keeps for a moment like this */
    w->timed = ms != 0;
    w->end = g->n->ms + ms;
    SetSignal(0, w->sig);
    Disable();
    w->next = g->waiters;
    g->waiters = w;
    Enable();
}
static void awake(struct Bsd *g, struct Waiter *w)
{
    Disable();
    for (struct Waiter **p = &g->waiters; *p; p = &(*p)->next) if (*p == w) { *p = w->next; break; }
    Enable();
    SetSignal(0, w->sig);
    if (w->own) FreeSignal(w->bit);
}
static void arm(struct Bsd *g) { g->n->want = 1; barrier(g); }     /* before looking */
static int late(struct Bsd *g, const struct Waiter *w) { return w->timed && (LONG)(g->n->ms - w->end) >= 0; }

static void wake_all(struct Bsd *g)                    /* in an interrupt */
{
    for (struct Waiter *w = g->waiters; w; w = w->next) Signal(w->task, w->sig);
}
static void events(struct Bsd *g)
{
    int any = 0;
    for (int h = 0; h < (int)BSK_MAX; h++) {
        struct Base *b = g->owner[h];
        if (!b) continue;
        if (!any) { any = 1; arm(g); }
        ULONG now = 0;
        for (int e = 0; e < (int)BEV_N; e++) {
            UBYTE c = g->n->ev[h][e];
            if (c != g->seen[h][e]) { g->seen[h][e] = c; now |= 1u << e; }
        }
        if (!now) continue;
        if (now & g->evmask[h]) {
            g->got[h] |= now & g->evmask[h];
            if (b->sigev) Signal(b->task, b->sigev);
        }
        if (g->async[h] && b->sigio) Signal(b->task, b->sigio);
    }
}
void bsd_irq(struct Bsd *g)
{
    if (!g->n->pend) return;
    g->n->pend = 0;
    g->seq = g->n->seq;
    events(g);
    wake_all(g);
}
void bsd_vbl(struct Bsd *g)
{
    if (g->seq != g->n->seq) { g->seq = g->n->seq; events(g); wake_all(g); }
    for (struct Waiter *w = g->waiters; w; w = w->next) if (late(g, w)) Signal(w->task, w->sig);
}

/* ---- a request to the kernel ---- */
static void lock(struct Base *b) { ObtainSemaphore(&b->g->sem); }
static void unlock(struct Base *b) { ReleaseSemaphore(&b->g->sem); }
static LONG ask(struct Base *b, ULONG op, LONG h, LONG *err)       /* locked */
{
    struct Bsd *g = b->g;
    volatile struct bmhd_sock *n = g->n;
    n->op = op;
    n->h = (ULONG)h;
    barrier(g);
    n->state = BSK_REQ;
    barrier(g);
    for (int i = 0; i < 2000 && n->state != BSK_DONE; i++) ;       /* most often it is there at once */
    if (n->state != BSK_DONE) {
        struct Waiter w;
        sleeper(g, &w, 0);
        for (;;) {
            arm(g);
            if (n->state == BSK_DONE) break;
            Wait(w.sig);
        }
        awake(g, &w);
    }
    barrier(g);
    LONG r = n->res;
    if (r < 0 && err) *err = (LONG)n->err;
    n->state = BSK_IDLE;
    return r;
}
static LONG ask1(struct Base *b, ULONG op, LONG h, ULONG a0, ULONG a1, LONG *err)
{
    lock(b);
    b->g->n->a[0] = a0;
    b->g->n->a[1] = a1;
    LONG r = ask(b, op, h, err);
    unlock(b);
    return r;
}

/* until st[h] has one of bits: 0, or an errno */
static LONG block(struct Base *b, LONG h, ULONG bits, int gone, ULONG ms)
{
    struct Bsd *g = b->g;
    struct Waiter w;
    LONG e = 0;
    sleeper(g, &w, ms);
    for (;;) {
        arm(g);
        ULONG st = g->n->st[h];
        if (gone ? !(st & bits) : st & bits) break;
        if (late(g, &w)) { e = BE_WOULDBLOCK; break; }
        ULONG s = Wait(w.sig | b->brk);
        if (s & b->brk) { SetSignal(s & b->brk, s & b->brk); e = BE_INTR; break; }   /* the program wants to see it too */
    }
    awake(g, &w);
    return e;
}

/* ---- descriptors ---- */
static LONG sock_of(struct Base *b, ULONG fd)
{
    if (fd >= b->nfd || b->fd[fd] < 0) { fail(b, BE_BADF); return -1; }
    return b->fd[fd];
}
static LONG free_fd(struct Base *b)
{
    for (ULONG i = 0; i < b->nfd; i++)
        if (b->fd[i] == FD_FREE && (!b->fdcb || !bs_fdcall(b->fdcb, (LONG)i, FDCB_CHECK))) return (LONG)i;
    return -1;
}
static LONG give_fd(struct Base *b, LONG h)            /* h has its reference already */
{
    LONG fd = free_fd(b);
    if (fd >= 0 && b->fdcb && bs_fdcall(b->fdcb, fd, FDCB_ALLOC)) fd = -1;
    if (fd < 0) return fail(b, BE_MFILE);
    b->fd[fd] = (WORD)h;
    return fd;
}
static void fresh(struct Base *b, LONG h, int udp)
{
    struct Bsd *g = b->g;
    g->refs[h] = 1;
    g->udp[h] = (UBYTE)udp;
    g->nb[h] = g->async[h] = 0;
    g->evmask[h] = g->got[h] = 0;
    g->owner[h] = 0;
    b->rto[h] = b->sto[h] = 0;
}
static LONG let_go(struct Base *b, LONG h)
{
    struct Bsd *g = b->g;
    Forbid();
    int last = !--g->refs[h];
    if (last || g->owner[h] == b) g->owner[h] = 0;
    Permit();
    return last ? ask1(b, BSK_CLOSE, h, 0, 0, 0) : 0;
}

/* ---- the library's own four ---- */
static void new_base(struct Base *b, struct Bsd *g)
{
    b->lib.lib_Node.ln_Type = NT_LIBRARY;
    b->lib.lib_Node.ln_Name = BSD_NAME;
    b->lib.lib_Version = BSD_VERSION;
    b->lib.lib_Revision = 1;
    b->lib.lib_IdString = BSD_ID;
    b->lib.lib_OpenCnt = 1;
    b->g = g;
    b->task = FindTask(0);
    b->brk = SIGF_CTRL_C;
    b->nfd = 64;
    b->logmask = 255;
    for (int i = 0; i < FDMAX; i++) b->fd[i] = FD_FREE;
}
static void vectors(APTR *v);
#define NVEC 50
ULONG bsd_open(struct Regs *r)
{
    struct Bsd *g = (struct Bsd *)r->a6;
    if (r->a6->lib.lib_Node.ln_Succ == 0) g = r->a6->g;            /* a program's base is in no list */
    APTR v[NVEC + 1];
    vectors(v);
    struct Base *b = (struct Base *)MakeLibrary((const APTR *)v, sizeof *b);
    if (!b) return 0;
    new_base(b, g);
    g->lib.lib_OpenCnt++;
    g->lib.lib_Flags &= (UBYTE)~LIBF_DELEXP;
    return (ULONG)b;
}
ULONG bsd_close(struct Regs *r)
{
    struct Base *b = r->a6;
    if (b->lib.lib_Node.ln_Succ) return 0;             /* not one of ours */
    for (ULONG i = 0; i < FDMAX; i++)
        if (b->fd[i] >= 0) { LONG h = b->fd[i]; b->fd[i] = FD_FREE; let_go(b, h); }
    b->g->lib.lib_OpenCnt--;
    FreeMem((UBYTE *)b - b->lib.lib_NegSize, (ULONG)b->lib.lib_NegSize + b->lib.lib_PosSize);
    return 0;
}
ULONG bsd_null(struct Regs *r) { (void)r; return 0; }

/* ---- sockets ---- */
LONG bsd_socket(struct Regs *r)
{
    struct Base *b = r->a6;
    ULONG type = r->d1, proto = r->d2;
    LONG e = 0;
    if (r->d0 != 2) return fail(b, BE_AFNOSUPPORT);
    if (type < 1 || type > 3) return fail(b, BE_SOCKTNOSUPPORT);
    if (type == 3 ? proto != 1 : proto && proto != (type == 1 ? 6u : 17u)) return fail(b, BE_PROTONOSUPPORT);   /* raw: ICMP, for ping */
    if (free_fd(b) < 0) return fail(b, BE_MFILE);
    LONG h = ask1(b, BSK_OPEN, 0, type, 0, &e);
    if (h < 0) return fail(b, e);
    fresh(b, h, type != 1);
    LONG fd = give_fd(b, h);
    if (fd < 0) let_go(b, h);
    return fd;
}
LONG bsd_closesocket(struct Regs *r)
{
    struct Base *b = r->a6;
    LONG h = sock_of(b, r->d0);
    if (h < 0) return -1;
    b->fd[r->d0] = FD_FREE;
    if (b->fdcb) bs_fdcall(b->fdcb, (LONG)r->d0, FDCB_FREE);
    let_go(b, h);
    return 0;
}
static int address(struct Base *b, const struct SockAddr *a, ULONG len)
{
    if (!a) { fail(b, BE_FAULT); return 0; }
    if (len < 8) { fail(b, BE_INVAL); return 0; }
    if (a->family != 2) { fail(b, BE_AFNOSUPPORT); return 0; }
    return 1;
}
static void answer(struct SockAddr *to, ULONG *len, ULONG addr, ULONG port)
{
    if (!to || !len) return;
    struct SockAddr a;
    a.len = 16; a.family = 2; a.port = (UWORD)port; a.addr = addr; a.zero[0] = a.zero[1] = 0;
    copy(to, &a, *len < 16 ? *len : 16);
    *len = 16;
}
static LONG ask_addr(struct Base *b, ULONG op, LONG h, ULONG addr, ULONG port, LONG *e)
{
    lock(b);
    b->g->n->addr = addr;
    b->g->n->port = port;
    LONG r = ask(b, op, h, e);
    unlock(b);
    return r;
}
LONG bsd_bind(struct Regs *r)
{
    struct Base *b = r->a6;
    struct SockAddr *a = r->a0;
    LONG e = 0, h = sock_of(b, r->d0);
    if (h < 0 || !address(b, a, r->d1)) return -1;
    return ask_addr(b, BSK_BIND, h, a->addr, a->port, &e) < 0 ? fail(b, e) : 0;
}
LONG bsd_connect(struct Regs *r)
{
    struct Base *b = r->a6;
    struct SockAddr *a = r->a0;
    LONG e = 0, h = sock_of(b, r->d0);
    if (h < 0 || !address(b, a, r->d1)) return -1;
    if (ask_addr(b, BSK_CONNECT, h, a->addr, a->port, &e) >= 0) return 0;
    if (e != BE_INPROGRESS || b->g->nb[h]) return fail(b, e);
    e = block(b, h, BST_CONNECTING, 1, b->sto[h]);
    if (!e) e = ask1(b, BSK_GETOPT, h, BSO_ERROR, 0, 0);
    return e ? fail(b, e) : 0;
}
LONG bsd_listen(struct Regs *r)
{
    struct Base *b = r->a6;
    LONG e = 0, h = sock_of(b, r->d0);
    if (h < 0) return -1;
    return ask1(b, BSK_LISTEN, h, r->d1, 0, &e) < 0 ? fail(b, e) : 0;
}
LONG bsd_accept(struct Regs *r)
{
    struct Base *b = r->a6;
    struct Bsd *g = b->g;
    LONG e = 0, h = sock_of(b, r->d0);
    if (h < 0) return -1;
    if (free_fd(b) < 0) return fail(b, BE_MFILE);
    for (;;) {
        lock(b);
        LONG c = ask(b, BSK_ACCEPT, h, &e);
        ULONG addr = g->n->addr, port = g->n->port;
        unlock(b);
        if (c >= 0) {
            fresh(b, c, 0);
            g->nb[c] = g->nb[h];
            LONG fd = give_fd(b, c);
            if (fd < 0) let_go(b, c);
            else answer(r->a0, r->a1, addr, port);
            return fd;
        }
        if (e != BE_WOULDBLOCK || g->nb[h]) return fail(b, e);
        e = block(b, h, BST_READ, 0, b->rto[h]);
        if (e) return fail(b, e);
    }
}
LONG bsd_shutdown(struct Regs *r)
{
    struct Base *b = r->a6;
    LONG e = 0, h = sock_of(b, r->d0);
    if (h < 0) return -1;
    return ask1(b, BSK_SHUTDOWN, h, r->d1, 0, &e) < 0 ? fail(b, e) : 0;
}
static LONG name_of(struct Regs *r, ULONG other)
{
    struct Base *b = r->a6;
    LONG e = 0, h = sock_of(b, r->d0);
    if (h < 0) return -1;
    lock(b);
    b->g->n->a[0] = other;
    LONG k = ask(b, BSK_NAME, h, &e);
    ULONG addr = b->g->n->addr, port = b->g->n->port;
    unlock(b);
    if (k < 0) return fail(b, e);
    answer(r->a0, r->a1, addr, port);
    return 0;
}
LONG bsd_getsockname(struct Regs *r) { return name_of(r, 0); }
LONG bsd_getpeername(struct Regs *r) { return name_of(r, 1); }

/* ---- sending and receiving ---- */
#define MSG_OOB       1u
#define MSG_PEEK      2u
#define MSG_WAITALL   0x40u
#define MSG_DONTWAIT  0x80u
#define MSG_TRUNC     0x10
#define CHUNK         8192u

/* n bytes from place at of the pieces into the kernel's buffer, or (in) the other way */
static void pieces(const struct IoVec *v, ULONG nv, ULONG at, volatile UBYTE *buf, ULONG n, int in)
{
    for (ULONG i = 0; i < nv && n; i++) {
        if (at >= v[i].len) { at -= v[i].len; continue; }
        ULONG k = v[i].len - at;
        if (k > n) k = n;
        if (in) copy(v[i].base + at, (const void *)buf, k); else copy((APTR)buf, v[i].base + at, k);
        buf += k; n -= k; at = 0;
    }
}
static int whole(const struct IoVec *v, ULONG nv, ULONG *n)
{
    ULONG t = 0;
    for (ULONG i = 0; i < nv; i++) { if (v[i].len > 0x7fffffffu - t) return 0; t += v[i].len; }
    *n = t;
    return 1;
}
static LONG do_send(struct Base *b, ULONG fd, const struct IoVec *v, ULONG nv, ULONG flags, const struct SockAddr *to, ULONG tolen)
{
    struct Bsd *g = b->g;
    volatile struct bmhd_sock *n = g->n;
    LONG e = 0, h = sock_of(b, fd);
    ULONG total, done = 0;
    if (h < 0) return -1;
    if (!whole(v, nv, &total)) return fail(b, BE_INVAL);
    if (flags & MSG_OOB) return fail(b, BE_OPNOTSUPP);
    if (to && !address(b, to, tolen)) return -1;
    int udp = g->udp[h], nb = g->nb[h] || (flags & MSG_DONTWAIT);
    if (udp && total > BSK_UDPMAX) return fail(b, BE_MSGSIZE);
    for (;;) {
        ULONG k = total - done;
        if (!udp && k > CHUNK) k = CHUNK;
        lock(b);
        pieces(v, nv, done, n->buf, k, 0);
        n->a[0] = k;
        n->a[1] = udp && to;
        if (to) { n->addr = to->addr; n->port = to->port; }
        LONG r = ask(b, BSK_SEND, h, &e);
        unlock(b);
        if (r >= 0) {
            done += (ULONG)r;
            g->out += (ULONG)r;
            if (udp || done >= total) return (LONG)done;
            continue;
        }
        if (e == BE_WOULDBLOCK && !nb) {
            e = block(b, h, BST_WRITE, 0, b->sto[h]);
            if (!e) continue;
        }
        if (done) return (LONG)done;                   /* the rest's error comes with the next call */
        return fail(b, e);
    }
}
static LONG do_recv(struct Base *b, ULONG fd, const struct IoVec *v, ULONG nv, ULONG flags, struct SockAddr *from, ULONG *fromlen, LONG *out)
{
    struct Bsd *g = b->g;
    volatile struct bmhd_sock *n = g->n;
    LONG e = 0, h = sock_of(b, fd);
    ULONG total, done = 0;
    if (h < 0) return -1;
    if (!whole(v, nv, &total)) return fail(b, BE_INVAL);
    if (flags & MSG_OOB) return fail(b, BE_INVAL);
    if (!total && !g->udp[h]) return 0;
    int nb = g->nb[h] || (flags & MSG_DONTWAIT);
    for (;;) {
        ULONG k = total - done;
        if (k > BSK_BUF) k = BSK_BUF;
        lock(b);
        n->a[0] = k;
        n->a[1] = flags & MSG_PEEK;
        LONG r = ask(b, BSK_RECV, h, &e);
        ULONG addr = n->addr, port = n->port, len = n->a[2];
        if (r > 0) pieces(v, nv, done, n->buf, (ULONG)r, 1);
        unlock(b);
        if (r >= 0) {
            done += (ULONG)r;
            g->in += (ULONG)r;
            if (len || port) answer(from, fromlen, addr, port);
            if (out && len > (ULONG)r) *out |= MSG_TRUNC;
            if (!r || done >= total || (flags & MSG_PEEK)) return (LONG)done;
            /* a full buffer: there may be more; MSG_WAITALL: until it is all there */
            if ((ULONG)r == BSK_BUF && !g->udp[h] && !(flags & MSG_WAITALL)) { if (g->n->st[h] & BST_READ) { nb = 1; continue; } return (LONG)done; }
            if (flags & MSG_WAITALL && !g->udp[h]) continue;
            return (LONG)done;
        }
        if (done && (e != BE_WOULDBLOCK || nb)) return (LONG)done;
        if (e != BE_WOULDBLOCK || nb) return fail(b, e);
        e = block(b, h, BST_READ, 0, b->rto[h]);
        if (e) return done ? (LONG)done : fail(b, e);
    }
}
LONG bsd_send(struct Regs *r)
{
    struct IoVec v = { r->a0, r->d1 };
    return do_send(r->a6, r->d0, &v, 1, r->d2, 0, 0);
}
LONG bsd_sendto(struct Regs *r)
{
    struct IoVec v = { r->a0, r->d1 };
    return do_send(r->a6, r->d0, &v, 1, r->d2, r->a1, r->d3);
}
LONG bsd_recv(struct Regs *r)
{
    struct IoVec v = { r->a0, r->d1 };
    return do_recv(r->a6, r->d0, &v, 1, r->d2, 0, 0, 0);
}
LONG bsd_recvfrom(struct Regs *r)
{
    struct IoVec v = { r->a0, r->d1 };
    return do_recv(r->a6, r->d0, &v, 1, r->d2, r->a1, r->a2, 0);
}
LONG bsd_sendmsg(struct Regs *r)
{
    struct MsgHdr *m = r->a0;
    if (!m || (m->iovlen && !m->iov)) return fail(r->a6, BE_FAULT);
    return do_send(r->a6, r->d0, m->iov, m->iovlen, r->d1, m->name, m->namelen);
}
LONG bsd_recvmsg(struct Regs *r)
{
    struct MsgHdr *m = r->a0;
    if (!m || (m->iovlen && !m->iov)) return fail(r->a6, BE_FAULT);
    m->controllen = 0;
    m->flags = 0;
    return do_recv(r->a6, r->d0, m->iov, m->iovlen, r->d1, m->name, &m->namelen, &m->flags);
}

/* ---- options ---- */
#define SOL_SOCKET    0xffffu
#define SO_EVENTMASK  0x2001u

static void own_events(struct Base *b, LONG h)         /* whose signals: the one who asked last */
{
    struct Bsd *g = b->g;
    Disable();
    if (!g->owner[h]) {
        for (int e = 0; e < (int)BEV_N; e++) g->seen[h][e] = g->n->ev[h][e];
        g->got[h] = 0;
    }
    g->owner[h] = g->evmask[h] || g->async[h] ? b : 0;
    /* what is so already is an event as well */
    ULONG st = g->n->st[h], now = st & BST_WRITE ? 1u << BEV_WRITE : 0;
    if (st & BST_READ) now |= 1u << BEV_READ | (st & BST_CONNECTED ? 0 : 1u << BEV_ACCEPT);
    now &= g->evmask[h];
    if (g->owner[h] && now) {
        g->got[h] |= now;
        if (b->sigev) Signal(b->task, b->sigev);
    }
    Enable();
    arm(g);
}
static ULONG optname(ULONG level, ULONG name)
{
    if (level == SOL_SOCKET)
        switch (name) {
        case 0x0004: return BSO_REUSE;
        case 0x0008: return BSO_KEEPALIVE;
        case 0x0002: return BSO_LISTENS;
        case 0x1001: return BSO_SNDBUF;
        case 0x1002: return BSO_RCVBUF;
        case 0x1007: return BSO_ERROR;
        case 0x1008: return BSO_TYPE;
        }
    if (level == 6 && name == 1) return BSO_NODELAY;
    return 0;
}
LONG bsd_setsockopt(struct Regs *r)
{
    struct Base *b = r->a6;
    struct Bsd *g = b->g;
    LONG e = 0, h = sock_of(b, r->d0);
    ULONG level = r->d1, name = r->d2, *v = r->a0;
    if (h < 0) return -1;
    if (!v || r->d3 < 4) return fail(b, BE_INVAL);
    if (level == SOL_SOCKET)
        switch (name) {
        case SO_EVENTMASK: g->evmask[h] = *v; own_events(b, h); return 0;
        case 0x1005: case 0x1006: {                    /* SO_SNDTIMEO, SO_RCVTIMEO: struct timeval */
            if (r->d3 < 8) return fail(b, BE_INVAL);
            ULONG ms = v[0] > 2000000u ? 2000000000u : v[0] * 1000u + (v[1] + 999u) / 1000u;
            (name == 0x1005 ? b->sto : b->rto)[h] = ms;
            return 0; }
        case 0x0010: case 0x0020: case 0x0080: case 0x0100:        /* DONTROUTE, BROADCAST, LINGER, OOBINLINE */
        case 0x0200: case 0x1001: case 0x1002: case 0x1003: case 0x1004:   /* REUSEPORT, buffers and marks: as they are */
            return 0;
        }
    if (level == 0 && name >= 1 && name <= 8 && name != 2) return 0;   /* IP_TOS, IP_TTL and the like: a wish; not IP_HDRINCL */
    ULONG o = optname(level, name);
    if (o != BSO_REUSE && o != BSO_KEEPALIVE && o != BSO_NODELAY) return fail(b, BE_NOPROTOOPT);
    return ask1(b, BSK_SETOPT, h, o, *v, &e) < 0 ? fail(b, e) : 0;
}
LONG bsd_getsockopt(struct Regs *r)
{
    struct Base *b = r->a6;
    LONG e = 0, h = sock_of(b, r->d0), x;
    ULONG level = r->d1, name = r->d2, *v = r->a0, *len = r->a1;
    if (h < 0) return -1;
    if (!v || !len || *len < 4) return fail(b, BE_INVAL);
    if (level == SOL_SOCKET && (name == 0x0080 || name == 0x1005 || name == 0x1006)) {
        if (*len < 8) return fail(b, BE_INVAL);
        ULONG ms = name == 0x0080 ? 0 : name == 0x1005 ? b->sto[h] : b->rto[h];
        v[0] = ms / 1000u; v[1] = ms % 1000u * 1000u;
        *len = 8;
        return 0;
    }
    if (level == SOL_SOCKET && name == SO_EVENTMASK) x = (LONG)b->g->evmask[h];
    else if (level == SOL_SOCKET && (name == 0x0010 || name == 0x0020 || name == 0x0100)) x = name == 0x0020;
    else {
        ULONG o = optname(level, name);
        if (!o) return fail(b, BE_NOPROTOOPT);
        x = ask1(b, BSK_GETOPT, h, o, 0, &e);
        if (x < 0) return fail(b, e);
    }
    *v = (ULONG)x;
    *len = 4;
    return 0;
}
LONG bsd_ioctl(struct Regs *r)
{
    struct Base *b = r->a6;
    struct Bsd *g = b->g;
    LONG h = sock_of(b, r->d0);
    LONG *p = r->a0;
    if (h < 0) return -1;
    if (!p) return fail(b, BE_FAULT);
    switch (r->d1) {
    case 0x8004667e: g->nb[h] = *p != 0; return 0;                  /* FIONBIO */
    case 0x8004667d: g->async[h] = *p != 0; own_events(b, h); return 0;   /* FIOASYNC */
    case 0x8004667c: case 0x80047308: return 0;                     /* FIOSETOWN, SIOCSPGRP: the opener */
    case 0x4004667b: case 0x40047309: *p = (LONG)b->task; return 0; /* FIOGETOWN, SIOCGPGRP */
    case 0x4004667f: *p = ask1(b, BSK_GETOPT, h, BSO_AVAIL, 0, 0); return 0;   /* FIONREAD */
    case 0x40047307: *p = 0; return 0;                              /* SIOCATMARK */
    }
    return fail(b, BE_INVAL);
}

/* ---- WaitSelect ---- */
#define FDLONGS (FDMAX / 32)
LONG bsd_waitselect(struct Regs *r)
{
    struct Base *b = r->a6;
    struct Bsd *g = b->g;
    ULONG nfds = r->d0, *set[3] = { r->a0, r->a1, r->a2 }, want[3][FDLONGS], is[3][FDLONGS];
    struct TimeVal *tv = r->a3;
    ULONG *sigp = (ULONG *)r->d1, mask = sigp ? *sigp : 0, got = 0, ms = 0;
    if ((LONG)nfds < 0) return fail(b, BE_INVAL);
    if (nfds > b->nfd) nfds = b->nfd;
    ULONG longs = (nfds + 31) / 32;
    for (int k = 0; k < 3; k++)
        for (ULONG i = 0; i < longs; i++) {
            want[k][i] = set[k] ? set[k][i] : 0;
            if (nfds - i * 32 < 32) want[k][i] &= (1u << (nfds & 31)) - 1;
            for (ULONG bit = 0; bit < 32; bit++)
                if (want[k][i] >> bit & 1 && b->fd[i * 32 + bit] < 0) return fail(b, BE_BADF);
        }
    if (tv) ms = tv->sec > 2000000u ? 2000000000u : tv->sec * 1000u + (tv->usec + 999u) / 1000u;
    int look = tv && !ms;                                          /* only looking */
    ULONG brk = b->brk & ~mask;
    LONG n, e = 0;
    struct Waiter w;
    sleeper(g, &w, ms);
    for (;;) {
        arm(g);
        n = 0;
        for (ULONG i = 0; i < longs; i++) {
            is[0][i] = is[1][i] = is[2][i] = 0;
            ULONG any = want[0][i] | want[1][i];
            for (ULONG bit = 0; any >> bit; bit++) {
                if (!(any >> bit & 1)) continue;
                ULONG st = g->n->st[b->fd[i * 32 + bit]], m1 = 1u << bit;
                if (st & BST_READ && want[0][i] & m1) { is[0][i] |= m1; n++; }
                if (st & BST_WRITE && want[1][i] & m1) { is[1][i] |= m1; n++; }
                if (bit == 31) break;
            }
        }
        got |= SetSignal(0, mask) & mask;
        if (n || got || look || late(g, &w)) break;
        ULONG s = Wait(w.sig | mask | brk);
        got |= s & mask;
        if (s & brk) { SetSignal(s & brk, s & brk); e = BE_INTR; break; }
    }
    awake(g, &w);
    if (e) { if (got) SetSignal(got, got); return fail(b, e); }
    if (sigp) *sigp = got;
    for (int k = 0; k < 3; k++)
        if (set[k]) for (ULONG i = 0; i < longs; i++) set[k][i] = is[k][i];
    return n;
}

ULONG bsd_setsignals(struct Regs *r)
{
    r->a6->brk = r->d0;
    r->a6->sigio = r->d1;
    r->a6->sigurg = r->d2;
    return 0;
}
LONG bsd_getdtablesize(struct Regs *r) { return (LONG)r->a6->nfd; }

LONG bsd_getevents(struct Regs *r)
{
    struct Base *b = r->a6;
    struct Bsd *g = b->g;
    for (ULONG k = 0; k < b->nfd; k++) {
        ULONG fd = (b->evnext + k) % b->nfd;
        LONG h = b->fd[fd];
        if (h < 0 || g->owner[h] != b) continue;
        Disable();
        ULONG e = g->got[h];
        g->got[h] = 0;
        Enable();
        if (!e) continue;
        b->evnext = fd + 1;
        if (r->a0) *(ULONG *)r->a0 = e;
        return (LONG)fd;
    }
    return -1;
}

/* ---- from one program to another ---- */
static LONG park(struct Regs *r, int keep)
{
    struct Base *b = r->a6;
    struct Bsd *g = b->g;
    LONG id = (LONG)r->d1, h = sock_of(b, r->d0), at = -1;
    if (h < 0) return -1;
    Forbid();
    int twice = 0;
    if (id == -1) id = 0x10000 + (++g->nextid & 0xffffff);          /* UNIQUE_ID */
    else if (id < 0 || id > 65535) twice = 1;
    for (int i = 0; i < PARKED; i++) {
        if (g->parked[i].h < 0) at = i;
        else if (g->parked[i].id == id) twice = 1;
    }
    if (!twice && at >= 0) {
        g->parked[at].id = id;
        g->parked[at].h = (WORD)h;
        if (keep) g->refs[h]++;
        else if (g->owner[h] == b) g->owner[h] = 0;
    }
    Permit();
    if (twice) return fail(b, BE_INVAL);
    if (at < 0) return fail(b, BE_NOMEM);
    if (!keep) {
        b->fd[r->d0] = FD_FREE;
        if (b->fdcb) bs_fdcall(b->fdcb, (LONG)r->d0, FDCB_FREE);
    }
    return id;
}
LONG bsd_release(struct Regs *r) { return park(r, 0); }
LONG bsd_releasecopy(struct Regs *r) { return park(r, 1); }
LONG bsd_obtain(struct Regs *r)
{
    struct Base *b = r->a6;
    struct Bsd *g = b->g;
    LONG h = -1;
    if (free_fd(b) < 0) return fail(b, BE_MFILE);
    Forbid();
    for (int i = 0; i < PARKED; i++)
        if (g->parked[i].h >= 0 && g->parked[i].id == (LONG)r->d0) { h = g->parked[i].h; g->parked[i].h = -1; break; }
    Permit();
    if (h < 0) return fail(b, BE_WOULDBLOCK);
    b->rto[h] = b->sto[h] = 0;
    LONG fd = give_fd(b, h);
    if (fd < 0) let_go(b, h);
    return fd;
}
LONG bsd_dup2(struct Regs *r)
{
    struct Base *b = r->a6;
    LONG from = (LONG)r->d0, to = (LONG)r->d1, h = FD_HELD;
    if (from != -1 && (h = sock_of(b, r->d0)) < 0) return -1;
    if (to == -1) {
        if (h < 0) return fail(b, BE_BADF);
        Forbid(); b->g->refs[h]++; Permit();
        LONG fd = give_fd(b, h);
        if (fd < 0) let_go(b, h);
        return fd;
    }
    if ((ULONG)to >= b->nfd) return fail(b, BE_BADF);
    if (from == to) return to;
    LONG old = b->fd[to];
    if (h >= 0) { Forbid(); b->g->refs[h]++; Permit(); }
    if (old == FD_FREE && b->fdcb && bs_fdcall(b->fdcb, to, FDCB_ALLOC)) {
        if (h >= 0) let_go(b, h);
        return fail(b, BE_MFILE);
    }
    b->fd[to] = (WORD)h;
    if (old >= 0) let_go(b, old);
    return to;
}

/* ---- errno ---- */
LONG bsd_errno(struct Regs *r) { return r->a6->err; }
ULONG bsd_seterrnoptr(struct Regs *r)
{
    ULONG n = r->d0;
    if (n == 1 || ((n == 2 || n == 4) && !((ULONG)r->a0 & 1))) { r->a6->errp = r->a0; r->a6->errsize = n; }
    return 0;
}

/* ---- addresses ---- */
static int inet_parse(const char *s, ULONG *out)
{
    ULONG part[4], n = 0;
    if (!s) return 0;
    for (;;) {
        ULONG v = 0, base = 10, digits = 0;
        if (*s == '0') { s++; digits = 1; base = 8; if (low(*s) == 'x') { s++; base = 16; digits = 0; } }
        for (;; s++) {
            int c = low(*s);
            ULONG d = c >= '0' && c <= '9' ? (ULONG)(c - '0') : c >= 'a' && c <= 'f' ? (ULONG)(c - 'a' + 10) : 99;
            if (d >= base) break;
            v = v * base + d;
            digits++;
        }
        if (!digits || n == 4) return 0;
        part[n++] = v;
        if (*s != '.') break;
        s++;
    }
    if (*s && *s != ' ' && *s != '\n' && *s != '\r' && *s != '\t') return 0;
    ULONG a = 0;
    for (ULONG i = 0; i + 1 < n; i++) { if (part[i] > 255) return 0; a |= part[i] << (24 - 8 * i); }
    if (n > 1 && part[n - 1] >> (8 * (5 - n))) return 0;
    *out = a | part[n - 1];
    return 1;
}
ULONG bsd_inetaddr(struct Regs *r) { ULONG a; return inet_parse(r->a0, &a) ? a : 0xffffffffu; }
ULONG bsd_inetnetwork(struct Regs *r)                  /* the parts given, one byte each */
{
    const char *s = r->a0;
    ULONG a, dots = 0;
    if (!inet_parse(s, &a)) return 0xffffffffu;
    while (*s) dots += *s++ == '.';
    return dots == 0 || dots == 3 ? a : dots == 1 ? (a >> 24) << 8 | (a & 255) : (a >> 16) << 8 | (a & 255);
}
static ULONG hostbits(ULONG a) { return !(a >> 31) ? 24 : (a >> 30) == 2 ? 16 : 8; }
ULONG bsd_lnaof(struct Regs *r) { return r->d0 & ((1u << hostbits(r->d0)) - 1); }
ULONG bsd_netof(struct Regs *r) { return r->d0 >> hostbits(r->d0); }
ULONG bsd_makeaddr(struct Regs *r)
{
    ULONG net = r->d0;
    return net < 128 ? net << 24 | (r->d1 & 0xffffff) : net < 65536 ? net << 16 | (r->d1 & 0xffff) : net << 8 | (r->d1 & 255);
}
static void ntoa(char *p, ULONG a)
{
    for (int i = 24; i >= 0; i -= 8) {
        ULONG v = a >> i & 255;
        if (v > 99) *p++ = (char)('0' + v / 100);
        if (v > 9) *p++ = (char)('0' + v / 10 % 10);
        *p++ = (char)('0' + v % 10);
        *p++ = i ? '.' : 0;
    }
}
ULONG bsd_ntoa(struct Regs *r) { ntoa(r->a6->ntoa, r->d0); return (ULONG)r->a6->ntoa; }

/* ---- names ---- */
#define HOST_NOT_FOUND 1
#define TRY_AGAIN      2
#define HOSTNAME       "pi4000"

static ULONG host_entry(struct Base *b, ULONG addr)    /* b->name is there */
{
    b->addr = addr;
    b->none[0] = 0;
    b->addrs[0] = (char *)&b->addr;
    b->addrs[1] = 0;
    b->he.h_name = b->name;
    b->he.h_aliases = b->none;
    b->he.h_addrtype = 2;
    b->he.h_length = 4;
    b->he.h_addr_list = b->addrs;
    return (ULONG)&b->he;
}
ULONG bsd_hostbyname(struct Regs *r)
{
    struct Base *b = r->a6;
    struct Bsd *g = b->g;
    volatile struct bmhd_sock *n = g->n;
    const char *name = r->a0;
    ULONG a, len;
    if (!name || !*name || (len = slen(name)) > 254) return (ULONG)hfail(b, HOST_NOT_FOUND);
    copy(b->name, name, len + 1);
    if (inet_parse(name, &a)) return host_entry(b, a);
    if (same(name, "localhost")) return host_entry(b, 0x7f000001);
    if (same(name, HOSTNAME) && n->ip) return host_entry(b, n->ip);
    LONG e = 0;
    lock(b);
    copy((APTR)n->buf, b->name, len + 1);
    LONG i = ask(b, BSK_RESOLVE, 0, &e);
    a = n->addr;
    unlock(b);
    if (i == (LONG)BSK_DNS) return host_entry(b, a);
    if (i < 0) { fail(b, e); return (ULONG)hfail(b, e == BE_INVAL ? HOST_NOT_FOUND : TRY_AGAIN); }
    struct Waiter w;
    ULONG st;
    e = 0;
    sleeper(g, &w, 60000);
    for (;;) {
        arm(g);
        st = n->dns[i].state;
        if (st != BDNS_BUSY) break;
        if (late(g, &w)) { e = BE_TIMEDOUT; break; }
        ULONG s = Wait(w.sig | b->brk);
        if (s & b->brk) { SetSignal(s & b->brk, s & b->brk); e = BE_INTR; break; }
    }
    awake(g, &w);
    barrier(g);
    a = n->dns[i].ip;
    ask1(b, BSK_FORGET, 0, (ULONG)i, 0, 0);
    if (e) { fail(b, e); return (ULONG)hfail(b, TRY_AGAIN); }
    return st == BDNS_OK ? host_entry(b, a) : (ULONG)hfail(b, HOST_NOT_FOUND);
}
ULONG bsd_hostbyaddr(struct Regs *r)
{
    struct Base *b = r->a6;
    ULONG a;
    if (!r->a0 || r->d0 != 4 || r->d1 != 2) return (ULONG)hfail(b, HOST_NOT_FOUND);
    copy(&a, r->a0, 4);
    const char *s = a == 0x7f000001 ? "localhost" : a && a == b->g->n->ip ? HOSTNAME : 0;
    if (!s) return (ULONG)hfail(b, HOST_NOT_FOUND);
    copy(b->name, s, slen(s) + 1);
    return host_entry(b, a);
}
LONG bsd_gethostname(struct Regs *r)
{
    char *to = r->a0;
    ULONG n = r->d0, len = sizeof HOSTNAME;
    if (!to || !n) return fail(r->a6, BE_FAULT);
    copy(to, HOSTNAME, n < len ? n : len);
    if (n < len) to[n - 1] = 0;
    return 0;
}
ULONG bsd_gethostid(struct Regs *r) { return r->a6->g->n->ip; }
ULONG bsd_netbyname(struct Regs *r) { (void)r; return 0; }
ULONG bsd_netbyaddr(struct Regs *r) { (void)r; return 0; }

/* name, then port and protocols: t, u or b */
static const char services[] =
    "echo\0007b\0discard\0009b\0daytime\00013b\0ftp-data\00020t\0ftp\00021t\0ssh\00022t\0telnet\00023t\0smtp\00025t\0"
    "time\00037b\0nicname\00043t\0domain\00053b\0tftp\00069u\0gopher\00070t\0finger\00079t\0http\00080t\0www\00080t\0"
    "pop3\000110t\0sunrpc\000111b\0auth\000113t\0nntp\000119t\0ntp\000123u\0imap\000143t\0snmp\000161u\0irc\000194t\0"
    "https\000443b\0microsoft-ds\000445t\0smtps\000465t\0syslog\000514u\0shell\000514t\0printer\000515t\0rtsp\000554t\0"
    "submission\000587t\0ipp\000631b\0imaps\000993t\0pop3s\000995t\0ircd\0006667t\0";
static ULONG service(struct Base *b, const char *name, ULONG port, const char *proto)
{
    for (const char *p = services; *p; ) {
        const char *nm = p, *q = p + slen(p) + 1;
        ULONG v = 0;
        p = q + slen(q) + 1;
        while (*q >= '0' && *q <= '9') v = v * 10 + (ULONG)(*q++ - '0');
        if (name ? !same(name, nm) : v != port) continue;
        int tcp = proto ? same(proto, "tcp") : *q != 'u';
        if (proto && !tcp && !same(proto, "udp")) return 0;
        if (*q != 'b' && (*q == 't') != tcp) continue;
        b->none[0] = 0;
        b->se.s_name = (char *)nm;
        b->se.s_aliases = b->none;
        b->se.s_port = (LONG)v;
        b->se.s_proto = tcp ? "tcp" : "udp";
        return (ULONG)&b->se;
    }
    return 0;
}
ULONG bsd_servbyname(struct Regs *r) { return r->a0 ? service(r->a6, r->a0, 0, r->a1) : 0; }
ULONG bsd_servbyport(struct Regs *r) { return service(r->a6, 0, r->d0 & 0xffff, r->a0); }

static ULONG protocol(struct Base *b, const char *name, ULONG num)
{
    static const UBYTE no[4] = { 0, 1, 6, 17 };
    for (ULONG i = 0; i < 4; i++) {
        const char *s = item("ip\0icmp\0tcp\0udp\0", i);
        if (name ? !same(name, s) : no[i] != num) continue;
        b->none[0] = 0;
        b->pe.p_name = (char *)s;
        b->pe.p_aliases = b->none;
        b->pe.p_proto = no[i];
        return (ULONG)&b->pe;
    }
    return 0;
}
ULONG bsd_protobyname(struct Regs *r) { return r->a0 ? protocol(r->a6, r->a0, 0) : 0; }
ULONG bsd_protobynumber(struct Regs *r) { return protocol(r->a6, 0, r->d0); }

ULONG bsd_syslog(struct Regs *r) { (void)r; return 0; }

/* ---- SocketBaseTagList ---- */
static const char errors[] =
    "No error\0Operation not permitted\0No such file or directory\0No such process\0Interrupted system call\0"
    "Input/output error\0Device not configured\0Argument list too long\0Exec format error\0Bad file descriptor\0"
    "No child processes\0Resource deadlock avoided\0Cannot allocate memory\0Permission denied\0Bad address\0"
    "Block device required\0Device busy\0File exists\0Cross-device link\0Operation not supported by device\0"
    "Not a directory\0Is a directory\0Invalid argument\0Too many open files in system\0Too many open files\0"
    "Inappropriate ioctl for device\0Text file busy\0File too large\0No space left on device\0Illegal seek\0"
    "Read-only file system\0Too many links\0Broken pipe\0Numerical argument out of domain\0Result too large\0"
    "Resource temporarily unavailable\0Operation now in progress\0Operation already in progress\0"
    "Socket operation on non-socket\0Destination address required\0Message too long\0Protocol wrong type for socket\0"
    "Protocol not available\0Protocol not supported\0Socket type not supported\0Operation not supported\0"
    "Protocol family not supported\0Address family not supported by protocol family\0Address already in use\0"
    "Can't assign requested address\0Network is down\0Network is unreachable\0Network dropped connection on reset\0"
    "Software caused connection abort\0Connection reset by peer\0No buffer space available\0Socket is already connected\0"
    "Socket is not connected\0Can't send after socket shutdown\0Too many references: can't splice\0Connection timed out\0"
    "Connection refused\0Too many levels of symbolic links\0File name too long\0Host is down\0No route to host\0";
static const char herrors[] =
    "Resolver Error 0 (no error)\0Unknown host\0Host name lookup failure\0Unknown server error\0No address associated with name\0";

static ULONG text(const char *list, ULONG i)
{
    const char *s = i < 100 ? item(list, i) : "";
    return (ULONG)(*s ? s : "Unknown error");
}
/* one tag; v: in and out -> 0 = not known */
static int tag(struct Base *b, ULONG code, int set, ULONG *v)
{
    ULONG *p = 0;
    switch (code) {
    case 1: p = &b->brk; break;                        /* BREAKMASK */
    case 2: p = &b->sigio; break;
    case 3: p = &b->sigurg; break;
    case 4: p = &b->sigev; break;                      /* SIGEVENTMASK */
    case 6: if (set) fail(b, (LONG)*v); else *v = (ULONG)b->err; return 1;
    case 7: if (set) hfail(b, (LONG)*v); else *v = (ULONG)b->herr; return 1;
    case 8:                                            /* DTABLESIZE */
        if (!set) { *v = b->nfd; return 1; }
        if (*v > FDMAX) return 0;
        for (ULONG i = *v; i < b->nfd; i++) if (b->fd[i] != FD_FREE) return 0;
        if (*v) b->nfd = *v;
        return 1;
    case 9: p = (ULONG *)&b->fdcb; break;              /* FDCALLBACK */
    case 10: p = (ULONG *)&b->logstat; break;
    case 11: p = &b->logtag; break;
    case 12: p = (ULONG *)&b->logfac; break;
    case 13: p = (ULONG *)&b->logmask; break;
    case 14: if (set) return 0; *v = text(errors, *v); return 1;
    case 15: if (set) return 0; *v = text(herrors, *v); return 1;
    case 16: case 17: case 18: if (set) return 0; *v = text("", 0); return 1;
    case 21: case 22: case 24:                         /* ERRNOBYTEPTR, WORDPTR, LONGPTR */
        if (set) { b->errp = (APTR)*v; b->errsize = code == 21 ? 1 : code == 22 ? 2 : 4; }
        else *v = (ULONG)b->errp;
        return 1;
    case 25: p = (ULONG *)&b->herrp; break;
    case 29: if (set) return 0; *v = (ULONG)BSD_ID; return 1;
    }
    if (!p) return 0;
    if (set) *p = *v; else *v = *p;
    return 1;
}
LONG bsd_taglist(struct Regs *r)
{
    struct Base *b = r->a6;
    LONG i = 1;
    for (struct TagItem *t = r->a0; t; t++, i++) {
        if (!(t->tag >> 31)) {
            if (t->tag == 0) return 0;
            if (t->tag == 1) continue;
            if (t->tag == 2) { t = (struct TagItem *)t->data; if (!t) return 0; t--; continue; }
            if (t->tag == 3) { t += t->data; continue; }
            return i;
        }
        ULONG code = t->tag >> 1 & 0x3fff, *v = t->tag & 0x8000 ? (ULONG *)t->data : &t->data;
        if (!v) return i;
        if ((code == 64 || code == 65) && !(t->tag & 1) && t->tag & 0x8000) {   /* bytes so far: 64 bits */
            v[0] = 0;
            v[1] = code == 64 ? b->g->in : b->g->out;
        } else if (!tag(b, code, t->tag & 1, v)) return i;
    }
    return 0;
}

/* ---- install ---- */
#define VECTORS(X) X(open) X(close) X(null) X(null) X(socket) X(bind) X(listen) X(accept) X(connect) X(sendto) X(send) \
    X(recvfrom) X(recv) X(shutdown) X(setsockopt) X(getsockopt) X(getsockname) X(getpeername) X(ioctl) X(closesocket) \
    X(waitselect) X(setsignals) X(getdtablesize) X(obtain) X(release) X(releasecopy) X(errno) X(seterrnoptr) X(ntoa) \
    X(inetaddr) X(lnaof) X(netof) X(makeaddr) X(inetnetwork) X(hostbyname) X(hostbyaddr) X(netbyname) X(netbyaddr) \
    X(servbyname) X(servbyport) X(protobyname) X(protobynumber) X(syslog) X(dup2) X(sendmsg) X(recvmsg) X(gethostname) \
    X(gethostid) X(taglist) X(getevents)
#define DECLARE(n) extern void bs_##n(void);
VECTORS(DECLARE)
#define PLACE(n) *v++ = (APTR)bs_##n;
#define COUNT(n) + 1
_Static_assert(0 VECTORS(COUNT) == NVEC, "vectors");
static void vectors(APTR *v)
{
    VECTORS(PLACE)
    *v = (APTR)-1;
}

/* bmhd.device's dev_init */
void bsd_install(volatile struct bmhd_shared *m)
{
    if (!m || !(m->reserved[0] & BMHD_OPT_UAE) || m->sock.magic != BSK_MAGIC) return;
    APTR v[NVEC + 1];
    vectors(v);
    struct Bsd *g = (struct Bsd *)MakeLibrary((const APTR *)v, sizeof *g);
    if (!g) return;
    g->lib.lib_Node.ln_Type = NT_LIBRARY;
    g->lib.lib_Node.ln_Pri = -100;
    g->lib.lib_Node.ln_Name = BSD_NAME;
    g->lib.lib_Flags = 6;
    g->lib.lib_Version = BSD_VERSION;
    g->lib.lib_Revision = 1;
    g->lib.lib_IdString = BSD_ID;
    g->n = &m->sock;
    InitSemaphore(&g->sem);
    for (int i = 0; i < PARKED; i++) g->parked[i].h = -1;
    g->ports.is_Node.ln_Type = NT_INTERRUPT; g->ports.is_Node.ln_Pri = -10; g->ports.is_Node.ln_Name = BSD_NAME;
    g->ports.is_Data = g; g->ports.is_Code = bs_irq;
    g->vbl = g->ports;
    g->vbl.is_Node.ln_Pri = -20; g->vbl.is_Code = bs_vbl;
    AddLibrary(g);
    AddIntServer(INTB_PORTS, &g->ports);
    AddIntServer(INTB_VERTB, &g->vbl);
    bdbg("[BSDSOCK] bsdsocket.library: the Pi's network\n");
}
