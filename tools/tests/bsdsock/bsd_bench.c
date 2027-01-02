/* bsd_bench.c — Pi4000: bsdsocket.library (68k, tools/bmhd/bsdsock.c) on
 * Musashi, called as the Amiga's programs call it, against the real bm_sock.c
 * and lwIP (net_host.h). This file plays exec: a task that sleeps in Wait()
 * while core 2 goes round, the PORTS and the VBlank interrupt, Ctrl-C.
 * Everything runs twice: with a kernel that answers while the library still
 * looks, and with one that is slow, so that it sleeps for every answer.
 * Run: ./run.sh      SPDX-License-Identifier: MIT */
#include "net_host.h"
#include <stddef.h>
#include "m68k.h"
#include "bm_hd.h"

#define MEMSZ  (32u << 20)
#define EXEC   0x10000u
#define TASK   0x12000u
#define STOPPC 0x7000u
#define FDCB   0x7100u
#define STACK  0x80000u
#define ISTACK 0x60000u
#define LOADAT 0x100000u
#define PAGE   0x300000u
#define HEAP   0x600000u
#define SOCK   (PAGE + (uint32_t)offsetof(struct bmhd_shared, sock))

static uint8_t *mem;
static uint32_t heap = HEAP, fails, oks, lib, ports_srv, vbl_srv, sigs, sigalloc = 0xffff, waitmask;
static int done, sleeping, disabled, forbid, sem, slow, inter, live_mem, nosig;
static uint32_t slept, break_at, break_sig, vbl_at;
static struct bmhd_sock K;
static uint8_t fdcb_used[256]; static int fdcb_calls;

static uint32_t rd(uint32_t a, int n) { uint32_t v = 0; for (int i = 0; i < n; i++) v = v << 8 | (a + i < MEMSZ ? mem[a + i] : 0); return v; }
static void wr(uint32_t a, uint32_t v, int n)
{
    if (a == 0xdeadbeef) { putchar((int)v); return; }
    if (a + n > MEMSZ || (a < 0x1000 && a != 4)) { printf("!! write to %08x at %08x\n", a, m68k_get_reg(NULL, M68K_REG_PPC)); fails++; return; }
    for (int i = n - 1; i >= 0; i--, v >>= 8) mem[a + i] = (uint8_t)v;
}
unsigned int m68k_read_memory_8(unsigned int a) { return rd(a, 1); }
unsigned int m68k_read_memory_16(unsigned int a) { return rd(a, 2); }
unsigned int m68k_read_memory_32(unsigned int a) { return rd(a, 4); }
unsigned int m68k_read_disassembler_16(unsigned int a) { return rd(a, 2); }
unsigned int m68k_read_disassembler_32(unsigned int a) { return rd(a, 4); }
void m68k_write_memory_8(unsigned int a, unsigned int v) { wr(a, v, 1); }
void m68k_write_memory_16(unsigned int a, unsigned int v) { wr(a, v, 2); }
void m68k_write_memory_32(unsigned int a, unsigned int v) { wr(a, v, 4); }
#define R(r) m68k_get_reg(NULL, r)
#define S_(r, v) m68k_set_reg(r, v)
static int check(int ok, const char *what) { printf("%s %s\n", ok ? "ok " : "!! ", what); if (ok) oks++; else { printf("   (slept %u ms, signals %x)\n", slept, sigs); fails++; } return ok; }

/* the page: words turned round, bytes as they are */
static void sync_words(int to68k, size_t off, size_t n)
{
    for (size_t i = 0; i < n; i += 4) {
        uint32_t *w = (uint32_t *)((uint8_t *)&K + off + i);
        if (to68k) { for (int b = 0; b < 4; b++) mem[SOCK + off + i + b] = (uint8_t)(*w >> (24 - 8 * b)); } else *w = rd(SOCK + (uint32_t)(off + i), 4);
    }
}
static void sync_(int to68k)
{
    sync_words(to68k, 0, offsetof(struct bmhd_sock, ev));
    sync_words(to68k, offsetof(struct bmhd_sock, dns), sizeof K.dns);
    if (to68k) { memcpy(mem + SOCK + offsetof(struct bmhd_sock, ev), K.ev, sizeof K.ev); memcpy(mem + SOCK + offsetof(struct bmhd_sock, buf), K.buf, BSK_BUF); }
    else memcpy(K.buf, mem + SOCK + offsetof(struct bmhd_sock, buf), BSK_BUF);
}
static void kernel(uint32_t ms) { sync_(0); round_(ms); sync_(1); }

static uint32_t alloc(uint32_t n)
{
    uint32_t a = (heap + 15) & ~15u; heap = a + n;
    if (heap > MEMSZ) { printf("!! bench memory\n"); exit(2); }
    memset(mem + a, 0, n); return a;
}
static int illg(int op)
{
    uint32_t pc = R(M68K_REG_PC) - 2;
    if (pc == STOPPC) { done = 1; m68k_end_timeslice(); return 1; }
    if (pc == FDCB) {
        uint32_t fd = R(M68K_REG_D0), act = R(M68K_REG_D1); int r = 0; fdcb_calls++;
        if (act == 2) r = fdcb_used[fd & 255]; else if (act == 1) { if (fdcb_used[fd & 255]) r = 24; fdcb_used[fd & 255] = 1; } else fdcb_used[fd & 255] = 0;
        S_(M68K_REG_D0, r); return 1;
    }
    if (pc > EXEC - 1024 && pc < EXEC) {
        int lvo = (int)pc - (int)EXEC; uint32_t d0 = R(M68K_REG_D0), a1 = R(M68K_REG_A1);
        if (inter && lvo != -324) { printf("!! exec LVO %d in an interrupt\n", lvo); fails++; }
        switch (lvo) {
        case -84: {                                    /* MakeLibrary */
            uint32_t v = R(M68K_REG_A0), n = 0;
            while (rd(v + 4 * n, 4) != 0xffffffffu) n++;
            uint32_t neg = (n * 6 + 3) & ~3u, base = alloc(neg + d0) + neg;
            for (uint32_t i = 0; i < n; i++) { wr(base - 6 * (i + 1), 0x4ef9, 2); wr(base - 6 * (i + 1) + 2, rd(v + 4 * i, 4), 4); }
            wr(base + 16, neg, 2); wr(base + 18, d0, 2);
            if (d0 > 65535) { printf("!! library of %u bytes: lib_PosSize is a word\n", d0); fails++; }
            live_mem += (int)(neg + d0); S_(M68K_REG_D0, base); return 1; }
        case -396: lib = a1; wr(a1, 0x100, 4); return 1;                    /* AddLibrary: in a list, it has a successor */
        case -210: live_mem -= (int)d0; memset(mem + a1, 0xAA, d0); return 1;   /* FreeMem */
        case -624: { uint32_t s = R(M68K_REG_A0); if (d0 > 1 << 20) { printf("!! CopyMem %u\n", d0); fails++; return 1; } for (uint32_t i = 0; i < d0; i++) wr(a1 + i, rd(s + i, 1), 1); return 1; }
        case -168: if (d0 == 3) ports_srv = a1; else if (d0 == 5) vbl_srv = a1; else fails++; return 1;
        case -558: return 1;
        case -564: if (sem++) { printf("!! semaphore taken twice\n"); fails++; } return 1;
        case -570: sem--; return 1;
        case -132: forbid++; return 1;
        case -138: forbid--; return 1;
        case -120: disabled++; return 1;
        case -126: disabled--; return 1;
        case -294: S_(M68K_REG_D0, TASK); return 1;
        case -330: {                                                        /* AllocSignal(-1) */
            int b = 31; while (b >= 16 && (sigalloc >> b & 1)) b--;
            if (nosig || b < 16) { S_(M68K_REG_D0, 0xffffffff); return 1; }
            sigalloc |= 1u << b; sigs &= ~(1u << b); S_(M68K_REG_D0, (uint32_t)b); return 1; }
        case -336: sigalloc &= ~(1u << (d0 & 31)); return 1;
        case -324: if (a1 != TASK) { printf("!! Signal to task %08x\n", a1); fails++; } sigs |= d0; return 1;
        case -306: { uint32_t o = sigs, m = R(M68K_REG_D1); sigs = (sigs & ~m) | (d0 & m); S_(M68K_REG_D0, o); return 1; }
        case -318:                                                          /* Wait */
            if (disabled || forbid) { printf("!! Wait with Disable %d, Forbid %d\n", disabled, forbid); fails++; }
            if (sigs & d0) { uint32_t g = sigs & d0; sigs &= ~g; S_(M68K_REG_D0, g); return 1; }
            waitmask = d0; sleeping = 1; m68k_end_timeslice(); return 1;
        }
        printf("!! exec LVO %d not in the bench\n", lvo); fails++; done = 1; m68k_end_timeslice(); return 1;
    }
    printf("!! illegal %04x at %08x\n", op, pc); fails++; done = 1; m68k_end_timeslice(); return 1;
}
static const int ids[16] = { M68K_REG_D0, M68K_REG_D1, M68K_REG_D2, M68K_REG_D3, M68K_REG_D4, M68K_REG_D5, M68K_REG_D6, M68K_REG_D7,
                             M68K_REG_A0, M68K_REG_A1, M68K_REG_A2, M68K_REG_A3, M68K_REG_A4, M68K_REG_A5, M68K_REG_A6, M68K_REG_A7 };
static uint8_t ctx[4096];
static void interrupt(uint32_t srv)
{
    if (!srv) return;
    if (m68k_context_size() > sizeof ctx) { puts("!! context"); exit(2); }
    m68k_get_context(ctx);
    int sl = sleeping, dn = done; done = 0; inter = 1;
    S_(M68K_REG_A7, ISTACK - 4); wr(ISTACK - 4, STOPPC, 4); S_(M68K_REG_A1, rd(srv + 14, 4)); S_(M68K_REG_PC, rd(srv + 18, 4));
    for (int k = 0; k < 1000 && !done; k++) m68k_execute(10000);
    if (!done || R(M68K_REG_D0)) { printf("!! the interrupt server: %s\n", done ? "D0 is not 0" : "does not end"); fails++; }
    inter = 0; done = dn; sleeping = sl;
    m68k_set_context(ctx);
}
static void irq_now(void)
{
    static int had;
    if (irqs != had) { had = irqs; interrupt(ports_srv); }
    if (T >= vbl_at) { vbl_at = T + 20; interrupt(vbl_srv); }
    if (break_at && T >= break_at) { break_at = 0; sigs |= break_sig; }
}
static uint32_t run_(const char *what, uint32_t pc, const uint32_t *regs)
{
    uint32_t sp = STACK - 4, t0 = T, alloc0 = sigalloc;
    for (int i = 0; i < 15; i++) S_(ids[i], regs[i]);
    wr(sp, STOPPC, 4); S_(M68K_REG_A7, sp); S_(M68K_REG_PC, pc);
    done = sleeping = 0;
    while (!done) {
        if (!sleeping) m68k_execute(3000);             /* asleep in Wait(): only the world goes on */
        if (done) break;
        if (sleeping || !slow) { kernel(sleeping ? 1 : 0); if (!disabled) irq_now(); }
        if (sleeping && (sigs & waitmask)) { uint32_t g = sigs & waitmask; sigs &= ~g; S_(M68K_REG_D0, g); sleeping = 0; }
        if (T - t0 > 400000) { printf("!! %s: sleeps for ever (Wait %08x)\n", what, waitmask); exit(1); }
    }
    slept = T - t0;
    for (int i = 2; i < 15; i++) if (i != 8 && i != 9 && R(ids[i]) != regs[i]) { printf("!! %s: register %d changed\n", what, i); fails++; }
    if (R(M68K_REG_A7) != STACK) { printf("!! %s: stack %08x\n", what, R(M68K_REG_A7)); fails++; }
    if (disabled || forbid || sem) { printf("!! %s: Disable %d Forbid %d semaphore %d\n", what, disabled, forbid, sem); fails++; disabled = forbid = sem = 0; }
    if (sigalloc != alloc0) { printf("!! %s: a signal was kept\n", what); fails++; }
    return R(M68K_REG_D0);
}
/* LVO, then d0 d1 d2 d3 a0 a1 a2 a3 */
static uint32_t BASE;
static uint32_t C_(int lvo, uint32_t d0, uint32_t d1, uint32_t d2, uint32_t d3, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    uint32_t r[16] = { d0, d1, d2, d3, 0xd4d4d4d4, 0xd5d5d5d5, 0xd6d6d6d6, 0xd7d7d7d7, a0, a1, a2, a3, 0xa4a4a4a4, 0xa5a5a5a5, BASE, 0 };
    char nm[16]; snprintf(nm, sizeof nm, "LVO %d", lvo);
    return run_(nm, BASE + lvo, r);
}
#define D(lvo, a, b, c, d) (int32_t)C_(lvo, a, b, c, d, 0, 0, 0, 0)
#define PORT (slow ? 2122u : 2121u)           /* the first one is in TIME_WAIT for a while */
static uint32_t SA, LEN, BUF, SETS, TV, X, STR;
static uint32_t str(const char *s) { strcpy((char *)mem + STR, s); return STR; }
static int is(uint32_t a, const char *s) { return a && a < MEMSZ && !strcmp((char *)mem + a, s); }
static uint32_t sa(uint32_t addr, uint32_t port) { wr(SA, 16, 1); wr(SA + 1, 2, 1); wr(SA + 2, port, 2); wr(SA + 4, addr, 4); return SA; }
static int err(void) { uint32_t was = slept; int e = D(-162, 0, 0, 0, 0); slept = was; return e; }
static int sock(int type) { return D(-30, 2, (uint32_t)type, 0, 0); }
static int conn(int s, uint32_t a, uint32_t port) { return (int32_t)C_(-54, (uint32_t)s, 16, 0, 0, sa(a, port), 0, 0, 0); }
static int snd(int s, uint32_t n, uint32_t fl) { return (int32_t)C_(-66, (uint32_t)s, n, fl, 0, BUF, 0, 0, 0); }
static int rcv(int s, uint32_t n, uint32_t fl) { return (int32_t)C_(-78, (uint32_t)s, n, fl, 0, BUF, 0, 0, 0); }
static int clos(int s) { return D(-120, (uint32_t)s, 0, 0, 0); }
static int ioctl_(int s, uint32_t rq, uint32_t v) { wr(X, v, 4); return (int32_t)C_(-114, (uint32_t)s, rq, 0, 0, X, 0, 0, 0); }
static int tags(uint32_t t, uint32_t v) { wr(X + 16, t, 4); wr(X + 20, v, 4); wr(X + 24, 0, 4); return (int32_t)C_(-294, 0, 0, 0, 0, X + 16, 0, 0, 0); }
#define GETV(c) (0x80000000u | (c) << 1)
#define SETV(c) (GETV(c) | 1)
#define GETR(c) (GETV(c) | 0x8000)
/* r, w: one descriptor or -1; ms < 0: no timeout; sig: 0 = none */
static int wsel(int r, int w, int ms, uint32_t sig)
{
    for (int i = 0; i < 24; i += 4) wr(SETS + i, 0, 4);
    if (r >= 0) wr(SETS + 4 * (r / 32), 1u << (r % 32), 4);
    if (w >= 0) wr(SETS + 8 + 4 * (w / 32), 1u << (w % 32), 4);
    wr(TV, (uint32_t)(ms / 1000), 4); wr(TV + 4, (uint32_t)(ms % 1000) * 1000, 4); wr(X, sig, 4);
    return (int32_t)C_(-126, 64, sig ? X : 0, 0, 0, SETS, SETS + 8, SETS + 16, ms < 0 ? 0 : TV);
}
static uint8_t pat(uint32_t i) { return (uint8_t)(i * 11 + (i >> 8) * 3); }

static uint32_t open_(void) { BASE = lib; uint32_t b = (uint32_t)D(-6, 4, 0, 0, 0); return b; }
static void all(void)
{
    int mem0 = live_mem; uint32_t B1 = open_();
    check(B1 && B1 != lib && rd(lib + 32, 2) == 1, "OpenLibrary: a base of its own");
    BASE = B1;
    check(D(-138, 0, 0, 0, 0) == 64, "getdtablesize");

    /* connect, a megabyte's worth of calls of all sizes */
    int s = sock(1); check(s == 0, "socket: the first descriptor is 0");
    check(!conn(s, ME, 7), "connect");
    uint32_t total = 120000, wrong = 0;
    for (uint32_t i = 0; i < 20000; i++) mem[BUF + i] = pat(i);
    check(snd(s, 20000, 0) == 20000, "send 20000 at once, blocking");
    memset(mem + BUF, 0, 20000); check(rcv(s, 20000, 0x40) == 20000, "recv MSG_WAITALL");
    for (uint32_t i = 0; i < 20000; i++) wrong += mem[BUF + i] != pat(i);
    for (uint32_t at = 0; at < total && !wrong; ) {
        uint32_t n = 1 + (uint32_t)rand() % 7000, got = 0;
        for (uint32_t i = 0; i < n; i++) mem[BUF + i] = pat(at + i);
        if (snd(s, n, 0) != (int)n) { wrong++; break; }
        memset(mem + BUF, 0, n);
        while (got < n) { int r = (int32_t)C_(-78, (uint32_t)s, n - got, 0, 0, BUF + got, 0, 0, 0); if (r <= 0) { wrong++; break; } got += (uint32_t)r; }
        for (uint32_t i = 0; i < n; i++) wrong += mem[BUF + i] != pat(at + i);
        at += n;
    }
    check(!wrong, "sent and received: every byte right");

    /* names */
    wr(LEN, 16, 4); check(!C_(-108, (uint32_t)s, 0, 0, 0, SA + 32, LEN, 0, 0) && rd(SA + 33, 1) == 2 && rd(SA + 34, 2) == 7 && rd(SA + 36, 4) == ME && rd(LEN, 4) == 16, "getpeername");
    wr(LEN, 16, 4); check(!C_(-102, (uint32_t)s, 0, 0, 0, SA + 32, LEN, 0, 0) && rd(SA + 36, 4) == ME, "getsockname");

    /* Ctrl-C, timeouts, not blocking */
    break_at = T + 300; break_sig = 0x1000;
    check(rcv(s, 100, 0) == -1 && err() == 4 && slept >= 290, "Ctrl-C ends recv: EINTR"); check(sigs & 0x1000, "and the program still sees it"); sigs &= ~0x1000u;
    wr(X + 32, 0, 4); wr(X + 36, 250000, 4);
    check(!C_(-90, (uint32_t)s, 0xffff, 0x1006, 8, X + 32, 0, 0, 0) && rcv(s, 100, 0) == -1 && err() == 35 && slept >= 250 && slept < 300, "SO_RCVTIMEO");
    check(rcv(s, 100, 0x80) == -1 && err() == 35, "MSG_DONTWAIT");
    check(!ioctl_(s, 0x8004667e, 1) && rcv(s, 100, 0) == -1 && err() == 35, "FIONBIO");

    /* WaitSelect */
    check(wsel(s, -1, 0, 0) == 0 && !rd(SETS, 4), "WaitSelect: only looking, nothing");
    check(wsel(s, s, -1, 0) == 1 && !rd(SETS, 4) && rd(SETS + 8, 4) == 1, "writable");
    check(wsel(s, -1, 500, 0) == 0 && slept >= 500 && slept < 560, "timeout 0.5 s");
    snd(s, 10, 0); check(wsel(s, -1, -1, 0) == 1 && rd(SETS, 4) == 1 && slept < 50, "readable when it comes");
    check(!ioctl_(s, 0x4004667f, 0) && rd(X, 4) == 10, "FIONREAD"); check(rcv(s, 100, 0) == 10, "not blocking, but there");
    check(wsel(s, -1, 0, 0) == 0, "read: not readable any more");
    break_at = T + 100; break_sig = 0x2000;
    check(wsel(s, -1, -1, 0x2000) == 0 && rd(X, 4) == 0x2000 && !(sigs & 0x2000), "the program's own signal");
    break_at = T + 100; break_sig = 0x1000;
    check(wsel(s, -1, -1, 0x2000) == -1 && err() == 4 && sigs & 0x1000, "Ctrl-C in WaitSelect"); sigs = 0;
    break_at = T + 100; break_sig = 0x1000;
    check(wsel(s, -1, -1, 0x1000) == 0 && rd(X, 4) == 0x1000, "unless the program waits for it itself");
    check(wsel(-1, -1, 100, 0) == 0 && slept >= 100, "without a socket: a pause");
    check(wsel(5, -1, 0, 0) == -1 && err() == 9, "a descriptor nobody has: EBADF");
    nosig = 1; check(wsel(s, -1, 100, 0) == 0 && slept >= 100, "no signal free: works too"); nosig = 0;

    /* signals for events */
    check(!tags(SETV(4), 0x4000), "SIGEVENTMASK");
    wr(X + 32, 0x08 | 0x40 | 0x10, 4); check(!C_(-90, (uint32_t)s, 0xffff, 0x2001, 4, X + 32, 0, 0, 0) && sigs & 0x4000, "SO_EVENTMASK: writable already");
    check(D(-300, 0, 0, 0, 0) == s, "GetSocketEvents"); sigs = 0;
    snd(s, 5, 0); for (int i = 0; i < 50; i++) { kernel(1); irq_now(); }
    check(sigs & 0x4000, "data: the signal"); { uint32_t r = C_(-300, 0, 0, 0, 0, X, 0, 0, 0); check((int)r == s && rd(X, 4) & 8, "FD_READ"); }
    check(D(-300, 0, 0, 0, 0) == -1, "no more"); rcv(s, 100, 0); sigs = 0;

    /* connect without waiting; refused */
    int q = sock(1); check(q == 1, "the next descriptor"); ioctl_(q, 0x8004667e, 1);
    check(conn(q, ME, 7) == -1 && err() == 36, "EINPROGRESS"); check(wsel(-1, q, 2000, 0) == 1, "writable once connected");
    wr(LEN, 4, 4); check(!C_(-96, (uint32_t)q, 0xffff, 0x1007, 0, X, LEN, 0, 0) && rd(X, 4) == 0, "SO_ERROR 0"); clos(q);
    q = sock(1); check(conn(q, ME, 4711) == -1 && err() == 61, "ECONNREFUSED"); clos(q);
    q = sock(1); break_at = T + 200; break_sig = 0x1000; check(conn(q, 0x01020304, 80) == -1 && err() == 4, "Ctrl-C ends connect"); sigs = 0; clos(q);

    /* a server, a second descriptor, over to another program */
    int l = sock(1); check(!C_(-36, (uint32_t)l, 16, 0, 0, sa(0, PORT), 0, 0, 0) && !D(-42, (uint32_t)l, 5, 0, 0), "bind, listen");
    q = sock(1); check(!conn(q, 0x7f000001, PORT), "connect to localhost");
    wr(LEN, 16, 4); int c = (int32_t)C_(-48, (uint32_t)l, 0, 0, 0, SA + 32, LEN, 0, 0); check(c == 3 && rd(SA + 36, 4) == ME, "accept");
    int d = D(-264, (uint32_t)c, 0xffffffff, 0, 0); check(d == 4, "Dup2Socket: a second one"); clos(c);
    strcpy((char *)mem + BUF, "via dup"); check(snd(d, 7, 0) == 7 && rcv(q, 100, 0) == 7 && !memcmp(mem + BUF, "via dup", 7), "it lives on in the second");
    int id = D(-150, (uint32_t)d, 0xffffffff, 0, 0); check(id > 65535, "ReleaseSocket");
    uint32_t B2 = open_(); BASE = B2; int o = D(-144, (uint32_t)id, 2, 1, 0); check(o == 0, "ObtainSocket in another program");
    check(snd(o, 3, 0) == 3, "it sends"); C_(-12, 0, 0, 0, 0, 0, 0, 0, 0); BASE = B1;
    check(rcv(q, 100, 0) == 3 && rcv(q, 100, 0) == 0, "CloseLibrary closes: data, then the end");
    clos(q); clos(l);

    /* UDP, sendmsg, recvmsg */
    int u = sock(2); strcpy((char *)mem + BUF, "datagram");
    check((int32_t)C_(-60, (uint32_t)u, 8, 0, 16, BUF, sa(ME, 7), 0, 0) == 8, "sendto"); memset(mem + BUF, 0, 16); wr(LEN, 16, 4);
    check((int32_t)C_(-72, (uint32_t)u, 100, 0, 0, BUF, SA + 32, LEN, 0) == 8 && is(BUF, "datagram") && rd(SA + 34, 2) == 7 && rd(SA + 36, 4) == ME, "recvfrom");
    strcpy((char *)mem + BUF, "one,two"); wr(X + 32, BUF, 4); wr(X + 36, 4, 4); wr(X + 40, BUF + 4, 4); wr(X + 44, 3, 4);
    uint32_t M = X + 64; wr(M, sa(ME, 7), 4); wr(M + 4, 16, 4); wr(M + 8, X + 32, 4); wr(M + 12, 2, 4); wr(M + 16, 0, 4); wr(M + 20, 0, 4); wr(M + 24, 0, 4);
    check((int32_t)C_(-270, (uint32_t)u, 0, 0, 0, M, 0, 0, 0) == 7, "sendmsg, two pieces"); memset(mem + BUF, 0, 16); wr(X + 44, 1, 4);
    check((int32_t)C_(-276, (uint32_t)u, 0, 0, 0, M, 0, 0, 0) == 5 && is(BUF, "one,t") && rd(M + 24, 4) == 0x10, "recvmsg, cut short: MSG_TRUNC"); clos(u);

    /* ping */
    u = D(-30, 2, 3, 1, 0); check(u >= 0, "socket: raw ICMP");
    wr(X + 32, 1, 4); check(C_(-90, (uint32_t)u, 0, 2, 4, X + 32, 0, 0, 0) == 0xffffffff && err() == 42, "IP_HDRINCL: refused, not promised");
    for (int i = 0; i < 64; i++) mem[BUF + i] = pat((uint32_t)i);
    wr(BUF, 0x08000000, 4); wr(BUF + 4, 0x12340001, 4); { uint16_t c16 = inet_chksum(mem + BUF, 64); memcpy(mem + BUF + 2, &c16, 2); }
    check((int32_t)C_(-60, (uint32_t)u, 64, 0, 16, BUF, sa(ME, 0), 0, 0) == 64 && wsel(u, -1, 2000, 0) == 1, "echo request, WaitSelect"); wr(LEN, 16, 4); memset(mem + BUF, 0, 100);
    check((int32_t)C_(-72, (uint32_t)u, 4096, 0, 0, BUF, SA + 32, LEN, 0) == 84 && rd(BUF, 1) == 0x45 && rd(BUF + 20, 1) == 0 && rd(BUF + 24, 4) == 0x12340001 && mem[BUF + 83] == pat(63) && rd(SA + 36, 4) == ME, "the reply, its IP header first");
    check(wsel(u, -1, 0, 0) == 0, "and nothing else"); clos(u);

    /* gethostbyname and the like */
    uint32_t h = C_(-210, 0, 0, 0, 0, str("pi.test"), 0, 0, 0);
    check(h && is(rd(h, 4), "pi.test") && rd(h + 8, 4) == 2 && rd(h + 12, 4) == 4 && rd(rd(rd(h + 16, 4), 4), 4) == ME && !rd(rd(h + 16, 4) + 4, 4) && !rd(rd(h + 4, 4), 4), "gethostbyname");
    h = C_(-210, 0, 0, 0, 0, str("10.1.2.3"), 0, 0, 0); check(h && rd(rd(rd(h + 16, 4), 4), 4) == 0x0a010203, "a number as a name");
    check(!C_(-210, 0, 0, 0, 0, str("no.test"), 0, 0, 0) && !tags(GETV(7), 0) && rd(X + 20, 4) == 1, "unknown: HOST_NOT_FOUND");
    break_at = T + 300; break_sig = 0x1000; check(!C_(-210, 0, 0, 0, 0, str("slow.test"), 0, 0, 0) && err() == 4 && slept < 350, "Ctrl-C ends it"); sigs = 0;
    h = C_(-234, 0, 0, 0, 0, str("HTTP"), 0, 0, 0); check(h && is(rd(h, 4), "http") && rd(h + 8, 4) == 80 && is(rd(h + 12, 4), "tcp"), "getservbyname");
    check(!C_(-240, 80, 0, 0, 0, str("udp"), 0, 0, 0), "getservbyport: no http over udp");
    h = C_(-240, 53, 0, 0, 0, str("udp"), 0, 0, 0); check(h && is(rd(h, 4), "domain") && is(rd(h + 12, 4), "udp"), "domain is both");
    h = C_(-252, 6, 0, 0, 0, 0, 0, 0, 0); check(h && is(rd(h, 4), "tcp"), "getprotobynumber");
    check(C_(-180, 0, 0, 0, 0, str("192.168.1.50"), 0, 0, 0) == ME && C_(-180, 0, 0, 0, 0, str("0x7f.1"), 0, 0, 0) == 0x7f000001 && C_(-180, 0, 0, 0, 0, str("1.2.3.256"), 0, 0, 0) == 0xffffffff
          && C_(-180, 0, 0, 0, 0, str("aminet.net"), 0, 0, 0) == 0xffffffff && C_(-180, 0, 0, 0, 0, str("255.255.255.255"), 0, 0, 0) == 0xffffffff, "inet_addr");
    check(is(C_(-174, ME, 0, 0, 0, 0, 0, 0, 0), "192.168.1.50") && is(C_(-174, 0x0a000109, 0, 0, 0, 0, 0, 0, 0), "10.0.1.9"), "Inet_NtoA");
    check(C_(-192, ME, 0, 0, 0, 0, 0, 0, 0) == 0xC0A801 && C_(-186, ME, 0, 0, 0, 0, 0, 0, 0) == 50 && C_(-198, 0xC0A801, 50, 0, 0, 0, 0, 0, 0) == ME, "Inet_NetOf, LnaOf, MakeAddr");
    check(!C_(-282, 32, 0, 0, 0, BUF, 0, 0, 0) && is(BUF, "pi4000"), "gethostname");

    /* errno where the program wants it, texts, the table */
    C_(-168, 2, 0, 0, 0, X + 48, 0, 0, 0); check(clos(63) == -1 && rd(X + 48, 2) == 9, "SetErrnoPtr, 2 bytes");
    check(!tags(SETV(24), X + 52) && clos(63) == -1 && rd(X + 52, 4) == 9, "ERRNOLONGPTR"); tags(SETV(24), 0);
    check(!tags(GETV(14), 61) && is(rd(X + 20, 4), "Connection refused"), "the text of an errno");
    wr(X + 56, 65, 4); check(!tags(GETR(14), X + 56) && is(rd(X + 56, 4), "No route to host"), "by reference");
    check(!tags(GETV(1), 0) && rd(X + 20, 4) == 0x1000, "BREAKMASK"); check(tags(GETV(99), 0) == 1, "a tag nobody knows: its number");
    check(!tags(SETV(8), 128) && D(-138, 0, 0, 0, 0) == 128, "DTABLESIZE");
    memset(fdcb_used, 0, sizeof fdcb_used); fdcb_used[1] = fdcb_used[2] = 1; tags(SETV(9), FDCB);
    q = sock(1); check(q == 3 && fdcb_used[3], "FDCALLBACK: past the program's own files"); clos(q); check(!fdcb_used[3], "and given back"); tags(SETV(9), 0);
    check(D(-30, 2, 3, 255, 0) == -1 && err() == 43 && D(-30, 2, 3, 0, 0) == -1 && err() == 43 && D(-30, 1, 1, 0, 0) == -1 && err() == 47, "other raw protocols and families: refused");

    /* the network goes away in the middle */
    int n = 0; while (sock(1) >= 0) n++; check(n >= 60, "all the kernel's sockets"); check(err() == 55 || err() == 24, "then ENOBUFS or EMFILE");
    C_(-12, 0, 0, 0, 0, 0, 0, 0, 0); BASE = lib;
    for (int i = 0; i < 10; i++) kernel(1);
    int used = 0; for (uint32_t k = 0; k < BSK_MAX; k++) used += S[k].used; check(!used, "CloseLibrary: no socket left");
    check(live_mem == mem0 && rd(lib + 32, 2) == 0 && sigalloc == 0xffff, "no memory, no signal left");
}

int main(int argc, char **argv)
{
    (void)argc; setbuf(stdout, 0);
    mem = calloc(1, MEMSZ);
    FILE *f = fopen(argv[1], "rb"); size_t n = fread(mem + LOADAT, 1, 1 << 20, f); fclose(f);
    printf("bmhd.device %zu bytes\n", n);
    uint32_t inst = 0; char line[256]; f = fopen(argv[2], "r");
    while (fgets(line, sizeof line, f)) { unsigned a; char t, nm[200]; if (sscanf(line, "%x %c %199s", &a, &t, nm) == 3 && !strcmp(nm, "bsd_install")) inst = a; }
    fclose(f);
    wr(4, EXEC, 4);
    for (int lvo = 6; lvo < 1024; lvo += 6) wr(EXEC - lvo, 0x4afc, 2), wr(EXEC - lvo + 2, 0x4e75, 2);
    wr(STOPPC, 0x4afc, 2); wr(FDCB, 0x4afc, 2); wr(FDCB + 2, 0x4e75, 2);
    m68k_init(); m68k_set_cpu_type(M68K_CPU_TYPE_68040); m68k_set_illg_instr_callback(illg); m68k_pulse_reset();
    SA = alloc(64); LEN = alloc(8); BUF = alloc(65536); SETS = alloc(32); TV = alloc(8); X = alloc(128); STR = alloc(300);
    net_up(); sink_open = 1; bm_sock_attach(&K); sync_(1); kernel(1);

    uint32_t r[16] = { 0 };
    wr(STACK, PAGE, 4); run_("install, Compatibility off", inst, r); check(!lib, "Compatibility off: no library");
    wr(PAGE + offsetof(struct bmhd_shared, reserved), BMHD_OPT_UAE, 4); run_("install", inst, r);
    check(lib && ports_srv && vbl_srv && is(rd(lib + 10, 4), "bsdsocket.library") && rd(lib + 20, 2) == 4 && (int8_t)rd(lib + 9, 1) == -100, "bsdsocket.library 4, last in the list");
    puts("-- a quick kernel"); all();
    puts("-- a slow kernel"); slow = 1; all();
    printf("%u ok, %u failed\n", oks, fails);
    return fails != 0;
}
