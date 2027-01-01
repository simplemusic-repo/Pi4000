/* The Amiga's USB driver (tools/usbpass/core.h) and the kernel's relay
 * (bm_usbrelay.h) with the memory between them, both the real code; made up are
 * the USB stack above and the devices below. Setting up a device, errors,
 * lengths, bulk and interrupt transfers in pieces, cancelling, more requests than there is room for, a driver that is
 * closed and opened again - and all of it at random: every request must come
 * back once, and never with something from another device or request.
 * SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bm_usbrelay.h"

/* ---- exec ---------------------------------------------------------------- */
struct Node { struct Node *ln_Succ, *ln_Pred; };
struct List { struct Node *lh_Head, *lh_Tail, *lh_TailPred; };
struct UsbIO {
    struct Node node; struct { uint16_t io_Command; } req;
    uint16_t maxpkt, interval, flags, dir, address, endpoint; uint32_t actual, length, naktimeout; uint8_t *data, setup[8];
    int busy, slow, replies, error, at; uint32_t dev, value; uint8_t *mem;      /* the test's own */
};
enum { UH_CONTROL = 12, UH_INT = 14, UH_BULK };
#define USBHW_ONLY_NUMBERS
#include "../tools/usbpass/usbhw.h"
static void insert(struct Node *n, struct Node *after) { n->ln_Pred = after; n->ln_Succ = after->ln_Succ; after->ln_Succ->ln_Pred = n; after->ln_Succ = n; }
static void AddTail(struct List *l, struct Node *n) { insert(n, l->lh_TailPred); }
static void AddHead(struct List *l, struct Node *n) { insert(n, (struct Node *)&l->lh_Head); }
static void Remove(struct Node *n) { n->ln_Pred->ln_Succ = n->ln_Succ; n->ln_Succ->ln_Pred = n->ln_Pred; n->ln_Succ = n->ln_Pred = 0; }
static void passed(struct UsbIO *io, int error);
static void core_reply(struct UsbIO *io, int32_t error) { assert(io->busy && "back twice"); static int n; if (io->req.io_Command != UH_CONTROL) passed(io, (int)error); io->busy = 0; io->replies++; io->at = ++n; io->error = (int)error; }
static void core_slow(struct UsbIO *io) { io->slow = 1; }
static void core_barrier(void) { }
#include "../tools/usbpass/core.h"

/* ---- the controller and its devices -------------------------------------- */
static struct usbrelay R;
static struct usbp_shared *M;
static struct core C;
static uint32_t ms = 1000;
static struct { int on, dying; uint8_t dev, *buf, s[8]; uint32_t tag, left; } X;       /* the one control request on the bus */
static struct { uint8_t conf; uint32_t asked, unconfigured; } dv[256];
static int slow, says, extra, outs; static uint8_t got[USBP_CTL];                      /* rounds until the answer; the status; bytes too many */
static uint8_t byte_of(uint32_t dev, uint32_t value, uint32_t i) { return (uint8_t)(dev * 31u + value * 7u + i); }

static uint32_t usbrelay_hw_now(void) { return ms; }
static void usbrelay_hw_log(const char *w, uint32_t a, uint32_t b) { (void)w; (void)a; (void)b; }
static int irqs; static void usbrelay_hw_irq(void) { irqs++; }
/* Bulk and interrupt endpoints. What passes one is written down until the stack
   gets a request for it back: then it must be just what is in there. */
struct ep { int open, hold, zero, closed; uint32_t type, maxpkt, interval, msg, n, pos, ends, runs; uint8_t *log; };      /* msg: bytes the device still has to send; hold: it says NAK */
static struct ep ep[256][32]; static uint8_t lost[256];                                /* lost: the driver was closed meanwhile */
static struct { int on, dying, paused; uint8_t dev, e, *buf; uint32_t len, moved, tag, left; } B[40];
static int speed = 1, bulksays;                                                        /* packets in a round */
#define LOG 300000u
static int bit(uint32_t e) { return (int)((e & 15u) | (e & 0x80u ? 16u : 0u)); }
static void forget(uint32_t d) { for (int e = 0; e < 32; e++) ep[d][e].n = 0; lost[d] = 0; }
static void passed(struct UsbIO *io, int error)
{
    struct ep *p = &ep[io->dev][bit(io->endpoint | (io->dir == UD_IN ? 0x80u : 0u))];
    if (lost[io->dev] || (error && !io->actual)) return;                               /* nothing of it, then nothing must be in the log for the next one either */
    assert(p->n == io->actual && !memcmp(p->log, io->data, p->n) && "not what was on the bus");
    p->n = 0;
}
static int usbrelay_hw_open(uint8_t d, uint8_t e, uint8_t t, uint16_t m, uint8_t i) { struct ep *p = &ep[d][bit(e)]; assert(!p->open); p->open = 1; p->type = t; p->maxpkt = m; p->interval = i; return 1; }
static void usbrelay_hw_close(uint8_t d, uint8_t e) { assert(ep[d][bit(e)].open); ep[d][bit(e)].open = 0; ep[d][bit(e)].closed++; for (int i = 0; i < 40; i++) assert(!B[i].on || B[i].dev != d || B[i].e != e); }
static void usbrelay_hw_toggle(uint8_t d, uint8_t e) { (void)d; (void)e; }
static int usbrelay_hw_data(uint8_t d, uint8_t e, void *b, uint16_t n, uint32_t t)
{
    int f = -1; for (int i = 0; i < 40; i++) { if (!B[i].on) f = i; else assert(B[i].dev != d || B[i].e != e); }
    assert(f >= 0 && ep[d][bit(e)].open); B[f].on = 1; B[f].dying = B[f].paused = 0; B[f].dev = d; B[f].e = e; B[f].buf = b; B[f].len = n; B[f].moved = 0; B[f].tag = t; B[f].left = (uint32_t)(rand() % 3); ep[d][bit(e)].runs++; return 1;
}
static void unplugged(uint32_t d) { usbrelay_unplug(&R, (uint8_t)d); if (X.on && X.dev == d) X.on = 0; for (int i = 0; i < 40; i++) if (B[i].dev == d) B[i].on = 0; lost[d] = 1; }
static void bus(void)
{
    for (int i = 0; i < 40; i++) {
        if (!B[i].on) continue;
        struct ep *p = &ep[B[i].dev][bit(B[i].e)];
        const int in = B[i].e & 0x80;
        if (B[i].dying) { if (in && B[i].moved < B[i].len) B[i].buf[B[i].moved] ^= 0x55; if (!--B[i].dying) B[i].on = 0; continue; }
        if (B[i].paused) continue;
        if (B[i].left) { B[i].left--; continue; }
        int over = 0;
        for (int k = 0; k < speed && !over; k++) {
            const uint32_t room = B[i].len - B[i].moved, m = p->maxpkt;
            uint32_t n;
            if (p->hold) break;
            if (in) {
                if (!p->msg && !p->zero) break;                                        /* nothing to say: NAK */
                n = p->msg < m ? p->msg : m;
                if (n > room) { bulksays = USBP_OVERFLOW; n = room; }                  /* babble */
            } else n = room < m ? room : m;
            assert(p->n + n <= LOG); if (!p->log) p->log = malloc(LOG);
            for (uint32_t j = 0; j < n; j++) { if (in) B[i].buf[B[i].moved + j] = (uint8_t)(p->pos * 13 + (p->pos >> 8)), p->pos++; p->log[p->n++] = B[i].buf[B[i].moved + j]; }
            B[i].moved += n;
            if (in) { p->msg -= n; p->zero = !p->msg && n == m; }                      /* a full last packet: an empty one follows */
            else if (n < m) p->ends++;
            over = n < m || B[i].moved == B[i].len || bulksays;
        }
        if (!over) continue;
        const int st = bulksays; bulksays = 0; B[i].on = 0; usbrelay_done(&R, B[i].tag, (uint32_t)st, B[i].moved);
    }
}
static int usbrelay_hw_control(uint8_t d, const uint8_t s[8], void *b, uint32_t tag)
{ assert(!X.on); X.on = 1; X.dying = 0; X.dev = d; X.buf = b; X.tag = tag; X.left = (uint32_t)slow; memcpy(X.s, s, 8); dv[d].asked++; return 1; }
static uint32_t usbrelay_hw_cancel(uint8_t d, uint8_t e) {
    if (e) { for (int i = 0; i < 40; i++) if (B[i].on && B[i].dev == d && B[i].e == e) { B[i].dying = 1 + rand() % 3; return B[i].moved; } abort(); }
    assert(X.on && X.dev == d); X.dying = 3; return 0;
}
static uint32_t usbrelay_hw_moved(uint8_t d, uint8_t e) { for (int i = 0; i < 40; i++) if (B[i].on && !B[i].dying && B[i].dev == d && B[i].e == e) return B[i].moved; abort(); }
static int usbrelay_hw_pause(uint8_t d, uint8_t e) { for (int i = 0; i < 40; i++) if (B[i].on && B[i].dev == d && B[i].e == e) { assert(!B[i].dying); if (rand() % 3 == 0) B[i].paused = 1; return B[i].paused; } abort(); }
static int usbrelay_hw_resume(uint8_t d, uint8_t e) { for (int i = 0; i < 40; i++) if (B[i].on && B[i].dev == d && B[i].e == e) { assert(!B[i].dying && B[i].paused); if (rand() % 5 == 0) return 0; B[i].paused = 0; return 1; } abort(); }
static int usbrelay_hw_stopped(uint8_t d, uint8_t e) { if (!e) return !X.on; for (int i = 0; i < 40; i++) if (B[i].on && B[i].dev == d && B[i].e == e) return 0; return 1; }
static int usbrelay_hw_clear(uint8_t d, uint8_t e, uint8_t t, uint32_t tag) { (void)d; (void)e; (void)t; usbrelay_done(&R, tag, 0, 0); return 1; }
static void usbrelay_hw_clear_cancel(uint8_t d) { (void)d; }
static int usbrelay_hw_reset(uint8_t d) { (void)d; return -1; }
static int usbrelay_hw_resetting(void) { return 0; }

static void kernel(void)                          /* one round on the Pi */
{
    ms++; bus();
    if (X.on && X.dying) { if (X.buf && X.s[0] & 0x80) X.buf[0] ^= 0x55; if (!--X.dying) X.on = 0; }     /* still writing */
    else if (X.on && X.left) X.left--;
    else if (X.on) {
        const uint32_t want = X.s[6] | (uint32_t)X.s[7] << 8, value = X.s[2] | (uint32_t)X.s[3] << 8;
        uint32_t n = want;
        if (X.s[0] & 0x80) { if (value < n) n = value; if (want) n += (uint32_t)extra; for (uint32_t i = 0; i < n; i++) X.buf[i] = byte_of(X.dev, value, i); }     /* it has as many bytes as "value" */
        else { if (want) memcpy(got, X.buf, want); outs++; }
        if (X.s[0] == 0 && X.s[1] == 9) { dv[X.dev].conf = X.s[2]; if (!X.s[2]) { dv[X.dev].unconfigured++; if (lost[X.dev]) forget(X.dev); } }
        X.on = 0; usbrelay_done(&R, X.tag, (uint32_t)says, says ? 0 : n);
    }
    usbrelay_service(&R);
}
static int held = -1, lazy, copies;               /* the driver's task: what it copies now, and how often it does not get to run */
static void task(void)
{
    if (lazy && rand() % lazy) return;
    if (held >= 0) { core_copy(&C, held); if (lazy && !(rand() % 4)) return; const int i = held; held = -1; copies++; core_worked(&C, i); if (lazy) return; }
    while ((held = core_work(&C)) >= 0 && !lazy) { core_copy(&C, held); copies++; core_worked(&C, held); }
}
static void run(int n) { while (n--) { kernel(); core_service(&C); task(); } }
static void close_it(void) { if (held >= 0) { core_copy(&C, held); core_worked(&C, held); held = -1; } for (int i = 0; i < 12; i++) if (R.port[i].dev && R.port[i].used) lost[R.port[i].dev] = 1; core_close(&C); }

/* ---- the stack ----------------------------------------------------------- */
static struct UsbIO *fresh_io(void) { struct UsbIO *io = calloc(1, sizeof *io); assert(io); return io; }
static uint32_t H(int port) { return R.port[port - 1].dev; }
static void prepare(struct UsbIO *io, int address, int type, int req, int value, int index, int want, uint32_t length)
{
    assert(!io->busy); free(io->mem); io->mem = malloc(length + 9); assert(io->mem); memset(io->mem, 0xee, length + 9);
    io->data = io->mem + 1 + (rand() & 3); io->length = length; io->address = (uint16_t)address; io->actual = 99; io->busy = 1; io->slow = 0; io->error = 77; io->flags = 0; io->replies = 0; io->req.io_Command = UH_CONTROL; io->dev = 0;
    const uint8_t s[8] = { (uint8_t)type, (uint8_t)req, (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)index, (uint8_t)(index >> 8), (uint8_t)want, (uint8_t)(want >> 8) };
    memcpy(io->setup, s, 8); io->value = (uint32_t)value;
}
static void tidy(const struct UsbIO *io) { for (uint8_t *b = io->mem; b < io->data; b++) assert(*b == 0xee); for (uint8_t *b = io->data + io->length; b < io->mem + io->length + 9; b++) assert(*b == 0xee); assert(io->actual <= io->length); }
static struct UsbIO *io1;
static int ctl(int address, int type, int req, int value, int index, int want)
{ prepare(io1, address, type, req, value, index, want, (uint32_t)want); core_control(&C, io1); for (int i = 0; i < 9000 && io1->busy; i++) run(1); assert(!io1->busy); tidy(io1); return io1->error; }
static uint32_t port_status(int port) { assert(!ctl(1, 0xa3, 0, 0, port, 4)); return io1->data[0] | io1->data[1] << 8 | io1->data[2] << 16 | (uint32_t)io1->data[3] << 24; }
static void hub_up(void) { assert(!ctl(0, 0, 5, 1, 0, 0) && !ctl(1, 0, 9, 1, 0, 0)); for (int p = 1; p <= 12; p++) assert(!ctl(1, 0x23, 3, 8, p, 0)); }
static int reset(int port) { assert(!ctl(1, 0x23, 3, 4, port, 0)); int i = 0; while (port_status(port) & 0x10) { assert(i++ < 3000); run(1); } for (int f = 16; f <= 20; f++) assert(!ctl(1, 0x23, 1, f, port, 0)); return i; }
static int setup(int port, int address) { reset(port); const int e = ctl(0, 0x80, 6, 8, 0, 8); return e ? e : ctl(0, 0, 5, address, 0, 0); }
static void good(const struct UsbIO *io, uint32_t dev) { assert(!io->error && io->actual); for (uint32_t i = 0; i < io->actual; i++) assert(io->data[i] == byte_of(dev, io->value, i)); }
static void bus_reset(void) { prepare(io1, 0, 0, 0, 0, 0, 0, 0); core_flush(&C, io1, 1); for (int i = 0; i < 99 && io1->busy; i++) run(1); assert(!io1->busy && !io1->error); }
static void begin(void)
{
    static uint32_t s;
    free(M); M = calloc(1, sizeof *M); assert(M); memset(&R, 0, sizeof R); memset(&C, 0, sizeof C); memset(&X, 0, sizeof X); memset(dv, 0, sizeof dv);
    for (int d = 0; d < 256; d++) for (int e = 0; e < 32; e++) { uint8_t *l = ep[d][e].log; memset(&ep[d][e], 0, sizeof ep[0][0]); ep[d][e].log = l; }
    memset(lost, 0, sizeof lost); memset(B, 0, sizeof B); held = -1; lazy = bulksays = 0; speed = 4;
    slow = says = extra = outs = 0; usbrelay_attach(&R, M, ++s); core_open(&C, M); M->irq = 1;
}
static void both(void) { begin(); usbrelay_plug(&R, 11, USBP_FULL, 1, 0); usbrelay_plug(&R, 33, USBP_LOW, 3, 0); bus_reset(); run(3); hub_up(); }

static void plain(void)
{
    both();
    assert(ctl(5, 0x80, 6, 18, 0, 18) == UE_GONE && ctl(0, 0x80, 6, 18, 0, 18) == UE_GONE);
    assert(!setup(3, 5) && !dv[33].unconfigured && "nothing had been sent to it");
}
static void normal(void)
{
    both();
    reset(3); assert(!dv[33].asked); assert(!ctl(0, 0x80, 6, 8, 0, 8)); good(io1, 33);
    assert(!ctl(0, 0, 5, 5, 0, 0) && dv[33].asked == 1 && "the address is not sent"); assert(ctl(0, 0x80, 6, 8, 0, 8) == UE_GONE);
    assert(!setup(1, 6)); assert(!ctl(5, 0x80, 6, 0x200, 0, 0x200)); good(io1, 33); assert(!ctl(6, 0x80, 6, 18, 0, 18)); good(io1, 11); assert(!ctl(5, 0, 9, 1, 0, 0) && dv[33].conf == 1 && !dv[11].conf);
    assert(ctl(5, 0x80, 6, 10, 0, 18) == UE_RUNT && io1->actual == 10);
    prepare(io1, 5, 0x80, 6, 10, 0, 18, 18); io1->flags = UF_ALLOWRUNT; core_control(&C, io1); run(9); assert(!io1->busy && io1->actual == 10 && io1->slow); good(io1, 33);
    prepare(io1, 5, 0x80, 6, 18, 0, 18, 7); core_control(&C, io1); run(9); assert(!io1->busy && io1->error == UE_OVERFLOW && io1->actual == 7); tidy(io1);      /* the stack has room for less */
    prepare(io1, 5, 0x21, 9, 0, 0, 301, 301); for (int i = 0; i < 301; i++) io1->data[i] = (uint8_t)(i * 3); core_control(&C, io1); run(9); assert(!io1->busy && !io1->error && io1->actual == 301); for (int i = 0; i < 301; i++) assert(got[i] == (uint8_t)(i * 3));
    const int o = outs; prepare(io1, 5, 0x21, 9, 0, 0, 20, 19); core_control(&C, io1); assert(!io1->busy && io1->error == UE_BADPARAMS && outs == o);
    assert(ctl(5, 0x80, 6, 5000, 0, 5000) == UE_BADPARAMS); assert(!ctl(5, 0x80, 6, 4096, 0, 4096)); good(io1, 33);
    says = USBP_STALL; assert(ctl(5, 0x80, 6, 18, 0, 18) == UE_STALL && !io1->actual); says = USBP_ERROR; assert(ctl(5, 0x80, 6, 18, 0, 18) == UE_CRC); says = 0; extra = 3; assert(ctl(5, 0x80, 6, 18, 0, 18) == UE_OVERFLOW); extra = 0;
    slow = 900; prepare(io1, 5, 0x80, 6, 18, 0, 18, 18); io1->flags = UF_NAKTIMEOUT; io1->naktimeout = 100; core_control(&C, io1); run(90); assert(io1->busy); run(30); assert(!io1->busy && io1->error == UE_NAKTIMEOUT); slow = 0;
    assert(!ctl(5, 0x80, 6, 18, 0, 18)); good(io1, 33);
    assert(dv[33].conf == 1); slow = 40; const int waited = reset(3); slow = 0; assert(waited > 20 && !dv[33].conf && dv[33].unconfigured == 1 && ctl(5, 0x80, 6, 18, 0, 18) == UE_GONE);      /* a used one goes back */
    assert(!ctl(0, 0x80, 6, 8, 0, 8) && !ctl(0, 0, 5, 5, 0, 0)); says = USBP_STALL; reset(3); says = 0; assert(!ctl(0, 0x80, 6, 8, 0, 8) && !ctl(0, 0, 5, 5, 0, 0));
    core_control(&C, (prepare(io1, 5, 0x80, 6, 18, 0, 18, 18), io1)); usbrelay_unplug(&R, 33); X.on = 0; usbrelay_plug(&R, 44, USBP_FULL, 3, 0); run(3); assert(!io1->busy && io1->error == UE_GONE);
    assert(ctl(5, 0x80, 6, 18, 0, 18) == UE_GONE); for (int k = 0; k < 2; k++) { port_status(3); ctl(1, 0x23, 1, 16, 3, 0); } assert(!setup(3, 5) && !ctl(5, 0x80, 6, 18, 0, 18)); good(io1, 44);
    assert(ctl(5, 0, 5, 1, 0, 0) == UE_STALL && "that is the hub's");
    prepare(io1, 5, 0x80, 6, 18, 0, 18, 18); core_control(&C, io1); const uint32_t id = C.count << 8;
    core_done(&C, id + 256, 0, 18); core_done(&C, id - 256, 0, 18); core_done(&C, id | 255, 0, 18); core_done(&C, id | 9, 0, 18); assert(io1->busy);      /* never asked for */
    run(9); assert(!io1->busy); good(io1, 44);
    usbrelay_unplug(&R, 44); usbrelay_plug(&R, 55, USBP_FULL, 3, 0); prepare(io1, 5, 0x80, 6, 18, 0, 18, 18); assert(core_start(&C, io1)); run(9); assert(!io1->busy && io1->error == UE_GONE && !dv[55].asked);       /* the driver does not know yet */
    C.state = US_SUSPENDED; assert(ctl(5, 0x80, 6, 18, 0, 18) == UE_OFFLINE);
}
static void twice_reset(int close)                /* the bus is reset, or the driver opened anew, while the kernel still resets the port */
{
    both(); assert(!setup(3, 5) && !ctl(5, 0, 9, 1, 0, 0)); slow = 60;
    assert(!ctl(1, 0x23, 3, 4, 3, 0)); run(5); assert(dv[33].asked == 3); if (close) { close_it(); core_open(&C, M); C.hub.port[2].resets = (uint8_t)(close - 1); } bus_reset(); slow = 0; hub_up();
    assert(!ctl(1, 0x23, 3, 4, 3, 0)); while (port_status(3) & 0x10) run(1);
    const uint32_t u = dv[33].unconfigured; assert(u == (close ? 1 : 2)); assert(!ctl(0, 0x80, 6, 8, 0, 8) && !ctl(0, 0, 5, 5, 0, 0) && !ctl(5, 0, 9, 1, 0, 0)); run(200); assert(dv[33].conf == 1 && dv[33].unconfigured == u);
}
static struct UsbIO *io[100];
static void full(void)                            /* more than there is room for; aborting each kind */
{
    both(); assert(!setup(3, 5)); slow = 5;
    for (int i = 0; i < 100; i++) { if (!io[i]) io[i] = fresh_io(); prepare(io[i], 5, 0x80, 6, 20 + i, 0, 20 + i, 20 + (uint32_t)i); core_control(&C, io[i]); assert(io[i]->slow); }
    assert(!core_abort(&C, io[99]) && !io[99]->busy && io[99]->error == IOERR_ABORTED && core_abort(&C, io[99]) == -1);
    assert(!core_abort(&C, io[0]) && !core_abort(&C, io[1]) && !core_abort(&C, io[1]) && io[0]->busy); run(20); assert(!io[0]->busy && io[0]->error == IOERR_ABORTED && io[1]->error == IOERR_ABORTED);
    run(1500); for (int i = 2; i < 99; i++) { assert(!io[i]->busy); good(io[i], 33); tidy(io[i]); assert(i == 2 || io[i]->at > io[i - 1]->at); }
    prepare(io[0], 5, 0x80, 6, 20, 0, 20, 20); core_control(&C, io[0]); const uint32_t heads = M->req_head; for (int i = 0; i < 9; i++) core_abort(&C, io[0]); assert(M->req_head == heads + 1); run(20);
    assert(!setup(1, 6)); for (int i = 0; i < 40; i++) { prepare(io[i], 6, 0x80, 6, 20, 0, 20, 20); core_control(&C, io[i]); }       /* the bus is busy with another one */
    prepare(io[40], 5, 0x80, 6, 20, 0, 20, 20); core_control(&C, io[40]); usbrelay_unplug(&R, 33); core_service(&C); assert(!io[40]->busy && io[40]->error == UE_GONE && io[39]->busy);
    run(700); for (int i = 0; i < 40; i++) good(io[i], 11);
    usbrelay_plug(&R, 33, USBP_LOW, 3, 0); run(2); for (int k = 0; k < 2; k++) { port_status(3); ctl(1, 0x23, 1, 16, 3, 0); } assert(!setup(3, 5));
    for (int i = 0; i < 60; i++) { prepare(io[i], 5, 0x80, 6, 20, 0, 20, 20); core_control(&C, io[i]); }
    usbrelay_unplug(&R, 33); X.on = 0; run(20); for (int i = 0; i < 60; i++) assert(!io[i]->busy && io[i]->error == UE_GONE);
    prepare(io[0], 1, 0, 0, 0, 0, 0, 2); io[0]->endpoint = 1; io[0]->dir = UD_IN; bus_reset(); hub_up(); io[0]->address = 1; core_transfer(&C, io[0]); assert(io[0]->busy == 0 || io[0]->slow);
    if (io[0]->busy) { prepare(io[1], 0, 0, 0, 0, 0, 0, 0); core_flush(&C, io[1], 0); assert(!io[1]->busy && !io[0]->busy && io[0]->error == IOERR_ABORTED); }
}
static void closing(void)                         /* closed with requests at the kernel; the memory must stay until they are over */
{
    both(); assert(!core_busy(&C) && !setup(3, 5)); slow = 50;
    for (int i = 0; i < 40; i++) { prepare(io[i], 5, 0x80, 6, 20, 0, 20, 20); core_control(&C, io[i]); } run(3);
    close_it(); for (int i = 0; i < 40; i++) assert(!io[i]->busy && io[i]->error == IOERR_ABORTED);
    assert(core_busy(&C)); core_open(&C, M); slow = 0; bus_reset(); hub_up(); assert(!setup(3, 5) && !ctl(5, 0x80, 6, 18, 0, 18)); good(io1, 33); run(20);
    for (int i = 0; i < 40; i++) assert(io[i]->replies == 1);
    close_it(); run(2); assert(!core_busy(&C));
    memset(&C, 0, sizeof C); core_open(&C, M); bus_reset(); hub_up(); assert(!setup(3, 5) && !ctl(5, 0x80, 6, 18, 0, 18)); good(io1, 33);      /* the driver was loaded again */
}
/* A bulk (or interrupt) request, sent */
static struct UsbIO *data(struct UsbIO *q, int address, uint32_t dev, int e, int type, uint32_t maxpkt, uint32_t n, int flags)
{
    prepare(q, address, 0, 0, 0, 0, 0, n); q->req.io_Command = (uint16_t)type; q->dev = dev; q->endpoint = e & 15; q->dir = e & 0x80 ? UD_IN : UD_OUT; q->maxpkt = (uint16_t)maxpkt; q->interval = 8; q->flags = (uint16_t)flags;
    if (q->dir == UD_OUT) for (uint32_t i = 0; i < n; i++) q->data[i] = (uint8_t)rand();
    core_transfer(&C, q); return q;
}
static int wait_for(struct UsbIO *q) { for (int i = 0; i < 20000 && q->busy; i++) run(1); assert(!q->busy && q->replies == 1); tidy(q); return q->error; }
static void pieces(void)
{
    static const uint32_t size[] = { 1, 63, 64, 65, 512, 513, 4096, 16383, 16384, 16385, 32768, 40000, 65536, 131072, 200001 };
    both(); assert(!setup(3, 5)); assert(!setup(1, 6)); struct ep *in = &ep[11][16 + 1], *out = &ep[11][2], *irq = &ep[33][16 + 3];
    for (lazy = 0; lazy < 4; lazy += 3) for (unsigned k = 0; k < sizeof size / sizeof *size; k++) {
        const uint32_t n = size[k], runs = (n + 16383) / 16384; uint32_t was = out->runs, ends = out->ends;
        assert(!wait_for(data(io1, 6, 11, 2, UH_BULK, 64, n, 0)) && io1->actual == n && io1->slow);
        assert(out->ends == ends + 1 && out->runs == was + runs + !(n % 64)); was = out->runs;                 /* its end can be seen, once */
        assert(!wait_for(data(io1, 6, 11, 2, UH_BULK, 64, n, UF_NOSHORTPKT)) && out->ends == ends + 1 + !!(n % 64) && out->runs == was + runs);
        in->msg = n; assert(!wait_for(data(io1, 6, 11, 0x81, UH_BULK, 64, n, 0)) && io1->actual == n);          /* just as much as asked for */
        if (in->zero) { assert(wait_for(data(io1, 6, 11, 0x81, UH_BULK, 64, 64, 0)) == UE_RUNT && !io1->actual); }
        in->msg = n; assert(wait_for(data(io1, 6, 11, 0x81, UH_BULK, 64, n + 64, 0)) == UE_RUNT && io1->actual == n && !in->zero);     /* less */
        in->msg = n; assert(!wait_for(data(io1, 6, 11, 0x81, UH_BULK, 64, n + 20000, UF_ALLOWRUNT)) && io1->actual == n);
    }
    lazy = 0; assert(copies > 50);
    const uint32_t ends = out->ends; assert(!wait_for(data(io1, 6, 11, 2, UH_BULK, 64, 0, 0)) && out->ends == ends + 1 && !io1->actual);       /* only the empty packet */
    assert(!wait_for(data(io1, 6, 11, 2, UH_BULK, 64, 0, 0)) && out->ends == ends + 2);
    ep[11][16 + 2].hold = 1; data(io[5], 6, 11, 0x82, UH_BULK, 64, 64, 0); run(3); assert(!wait_for(data(io1, 6, 11, 2, UH_BULK, 64, 64, 0)) && io[5]->busy && "the other direction is another endpoint"); core_abort(&C, io[5]); run(9); assert(!io[5]->busy); ep[11][16 + 2].hold = 0;
    in->msg = 100; assert(wait_for(data(io1, 6, 11, 0x81, UH_BULK, 64, 70, 0)) == UE_OVERFLOW && io1->actual == 70); in->msg = in->zero = 0;
    in->msg = 20000; bulksays = USBP_STALL; assert(wait_for(data(io1, 6, 11, 0x81, UH_BULK, 64, 20000, 0)) == UE_STALL); in->msg = in->zero = 0;
    in->msg = 17000; data(io1, 6, 11, 0x81, UH_BULK, 64, 40000, 0); while (in->runs && io1->actual < 16384) run(1); in->hold = 1; run(3); bulksays = USBP_ERROR; in->hold = 0; assert(wait_for(io1) == UE_CRC && io1->actual > 16384); in->msg = in->zero = 0;       /* in the second piece */
    /* what cannot be sent */
    assert(wait_for(data(io1, 6, 11, 0x80, UH_BULK, 64, 5, 0)) == UE_BADPARAMS && wait_for(data(io1, 6, 11, 0x81, UH_BULK, 0, 5, 0)) == UE_BADPARAMS && wait_for(data(io1, 6, 11, 0x81, UH_BULK, 64, 0, 0)) == UE_BADPARAMS && wait_for(data(io1, 6, 11, 0x81, UH_BULK, 1025, 5, 0)) == UE_BADPARAMS);
    assert(wait_for(data(io1, 9, 0, 0x81, UH_BULK, 64, 5, 0)) == UE_GONE); C.state = US_SUSPENDED; assert(wait_for(data(io1, 6, 11, 0x81, UH_BULK, 64, 5, 0)) == UE_OFFLINE); C.state = US_OPERATIONAL;
    /* interrupt: odd packet sizes, waiting, its time */
    irq->msg = 5; data(io1, 5, 33, 0x83, UH_INT, 5, 5, 0); assert(!wait_for(io1) && irq->interval == 8 && irq->type == USBP_INTERRUPT); irq->zero = 0;
    data(io1, 5, 33, 0x83, UH_INT, 5, 5, 0); run(5000); assert(io1->busy); irq->msg = 3; assert(wait_for(io1) == UE_RUNT && io1->actual == 3);
    irq->msg = 3; const uint32_t runs = irq->runs; assert(wait_for(data(io1, 5, 33, 0x83, UH_INT, 5, 3000, 0)) == UE_RUNT && irq->runs == runs + 1);
    /* a time limit, before anything and in the middle */
    data(io1, 6, 11, 0x81, UH_BULK, 64, 50000, UF_NAKTIMEOUT); assert(io1->busy); core_abort(&C, io1); run(9); assert(io1->error == IOERR_ABORTED);
    for (int k = 0; k < 2; k++) { in->msg = k ? 90000 : 0; in->zero = 0; io1->naktimeout = 100; data(io1, 6, 11, 0x81, UH_BULK, 64, 50000, UF_NAKTIMEOUT); run(75); in->hold = 1; run(20); assert(io1->busy); run(k ? 90 : 15); in->hold = 0; assert(!io1->busy && io1->error == UE_NAKTIMEOUT && (k ? io1->actual > 16384 && io1->actual < 32768 : !io1->actual)); tidy(io1); } in->msg = 0;
    /* a fast device's interval is a power of 2 */
    usbrelay_plug(&R, 44, USBP_HIGH, 4, 0); run(2); assert(!setup(4, 7));
    static const uint16_t t[][2] = { { 0, 1 }, { 1, 1 }, { 2, 2 }, { 8, 4 }, { 128, 8 }, { 32768, 16 } };
    for (int k = 0; k < 6; k++) { const int e = 0x81 + k; ep[44][16 + 1 + k].msg = 4; prepare(io1, 7, 0, 0, 0, 0, 0, 8); io1->req.io_Command = UH_INT; io1->dev = 44; io1->endpoint = e & 15; io1->dir = UD_IN; io1->maxpkt = 8; io1->interval = t[k][0]; io1->flags = UF_ALLOWRUNT; core_transfer(&C, io1); assert(!wait_for(io1) && ep[44][16 + 1 + k].interval == t[k][1]); }
    ep[44][16 + 9].msg = 40000; assert(!wait_for(data(io1, 7, 44, 0x89, UH_INT, 1000, 40000, 0)) && io1->actual == 40000);      /* 16384 is no multiple of that */
    assert(!wait_for(data(io1, 7, 44, 2, UH_BULK, 512, 100000, 0)) && ep[44][2].runs == 7);
}
static void silent_reset(void)                    /* a device that hangs is not "reset": the port does not get enabled, and the stack can try again */
{
    for (int k = 0; k < 2; k++) {
        both(); assert(!setup(3, 5) && !ctl(5, 0, 9, 1, 0, 0) && !ctl(5, 0x80, 6, 18, 0, 18));
        if (k) says = USBP_ERROR; else slow = 100000;
        for (int t = 0; t < 3; t++) {
            const uint32_t asked = dv[33].asked;
            assert(!ctl(1, 0x23, 3, 4, 3, 0)); run(20); assert(dv[33].asked == asked + 1 && "each try reaches the device");
            run(3000); assert(port_status(3) == 0x311 && ctl(0, 0x80, 6, 8, 0, 8) == UE_GONE && ctl(5, 0x80, 6, 18, 0, 18) == UE_GONE);
            if (t == 1) { assert(!ctl(1, 0x23, 1, 1, 3, 0)); for (int f = 16; f <= 20; f++) assert(!ctl(1, 0x23, 1, f, 3, 0)); assert(port_status(3) == 0x301); }       /* the stack gives up: quiet, and off */
        }
        says = slow = 0; assert(!setup(1, 6) && !ctl(6, 0x80, 6, 18, 0, 18) && "the others go on");
        assert(!setup(3, 5) && !dv[33].conf && !ctl(5, 0x80, 6, 18, 0, 18)); good(io1, 33);      /* it has come to itself */
    }
}
static void slow_device(void)                     /* a serial adapter: much longer than the time limit, but never silent for that long */
{
    both(); assert(!setup(1, 6)); struct ep *in = &ep[11][16 + 1], *out = &ep[11][2]; speed = 1;
    for (int k = 0; k < 2; k++) {
        prepare(io1, 6, 0, 0, 0, 0, 0, 40000); io1->busy = 0; io1->naktimeout = 100; const uint32_t from = ms; if (k) in->msg = 40000;
        data(io1, 6, 11, k ? 0x81 : 2, UH_BULK, 64, 40000, UF_NAKTIMEOUT);
        for (int i = 0; io1->busy; i++) { assert(i < 200000); out->hold = in->hold = i % 50 != 0; run(1); }       /* 64 bytes in 50 ms */
        assert(!io1->error && io1->actual == 40000 && ms - from > 20000);
    }
    out->hold = in->hold = 0;
}
static void many_wait(void)                       /* six reads that wait, as of network and serial adapters: the others go on, and a waiting one gets what comes */
{
    static struct UsbIO *q[6]; both(); usbrelay_plug(&R, 44, USBP_HIGH, 4, 0); run(2); assert(!setup(1, 6) && !setup(4, 7));
    for (int k = 0; k < 6; k++) { if (!q[k]) q[k] = fresh_io(); data(q[k], k & 1 ? 7 : 6, k & 1 ? 44 : 11, 0x84 + k, UH_BULK, k & 1 ? 512 : 64, 3000, UF_ALLOWRUNT); }
    run(300);
    for (int k = 0; k < 6; k++) assert(q[k]->busy);
    for (int t = 0; t < 30; t++) {
        const uint32_t from = ms; assert(!wait_for(data(io1, 7, 44, 2, UH_BULK, 512, 20000, 0)) && io1->actual == 20000 && ms - from < 200);
        const int k = t % 6; ep[k & 1 ? 44 : 11][16 + 4 + k].msg = 1000 + (uint32_t)t; assert(!wait_for(q[k]) && q[k]->actual == 1000 + (uint32_t)t);
        data(q[k], k & 1 ? 7 : 6, k & 1 ? 44 : 11, 0x84 + k, UH_BULK, k & 1 ? 512 : 64, 3000, UF_ALLOWRUNT);
    }
    bus_reset(); run(50); for (int k = 0; k < 6; k++) assert(!q[k]->busy);
}
static void wrong_size(void)                      /* a full-speed device that says 512 bytes in a packet: they are 64 */
{
    static const uint32_t size[] = { 1, 63, 64, 65, 448, 512, 513, 1024, 16384, 16385, 40000 };
    both(); assert(!setup(1, 6)); struct ep *in = &ep[11][16 + 1], *out = &ep[11][2];
    for (unsigned k = 0; k < sizeof size / sizeof *size; k++) {
        const uint32_t n = size[k], ends = out->ends;
        assert(!wait_for(data(io1, 6, 11, 2, UH_BULK, 512, n, 0)) && io1->actual == n && io1->maxpkt == 512 && out->maxpkt == 64 && out->ends == ends + 1);
        assert(!wait_for(data(io1, 6, 11, 2, UH_BULK, 512, n, UF_NOSHORTPKT)) && out->ends == ends + 1 + !!(n % 64));
        in->msg = n; assert(!wait_for(data(io1, 6, 11, 0x81, UH_BULK, 512, n, 0)) && io1->actual == n && in->maxpkt == 64); in->zero = 0;
        in->msg = n; assert(!wait_for(data(io1, 6, 11, 0x81, UH_BULK, 512, n + 512, UF_ALLOWRUNT)) && io1->actual == n);
    }
    usbrelay_plug(&R, 44, USBP_HIGH, 4, 0); run(2); assert(!setup(4, 7)); out = &ep[44][2]; assert(!wait_for(data(io1, 7, 44, 2, UH_BULK, 512, 576, 0)) && out->maxpkt == 512 && out->ends == 1);        /* a fast one means it */
}
static void in_order(void)
{
    both(); assert(!setup(3, 5)); assert(!setup(1, 6)); struct ep *in = &ep[11][17], *out = &ep[11][2];
    for (int i = 0; i < 20; i++) data(io[i], 6, 11, i & 1 ? 0x81 : 2, UH_BULK, 64, 40000, 0);      /* passed() compares the order: every one has other bytes */
    in->msg = 400000; for (int i = 0; i < 20; i++) { wait_for(io[i]); assert(!io[i]->error && (i < 2 || io[i]->at > io[i - 2]->at)); } in->msg = in->zero = 0;
    /* cancelled: waiting for the endpoint, on the bus, being copied by the task */
    out->hold = 1; for (int i = 0; i < 3; i++) data(io[i], 6, 11, 2, UH_BULK, 64, 40000, 0); run(3);
    assert(!core_abort(&C, io[1]) && !io[1]->busy && io[1]->error == IOERR_ABORTED && core_abort(&C, io[1]) == -1); assert(!core_abort(&C, io[0]) && io[0]->busy); out->hold = 0; assert(wait_for(io[0]) == IOERR_ABORTED && !wait_for(io[2]));
    data(io[0], 6, 11, 2, UH_BULK, 64, 40000, 0); assert((held = core_work(&C)) >= 0 && core_work(&C) == -1); assert(!core_abort(&C, io[0]) && io[0]->busy && "the task still reads it"); core_service(&C); assert(io[0]->busy); core_copy(&C, held); core_worked(&C, held); held = -1; assert(!io[0]->busy && io[0]->error == IOERR_ABORTED && !io[0]->actual);
    data(io[0], 6, 11, 2, UH_BULK, 64, 40000, 0); assert(!core_abort(&C, io[0]) && !io[0]->busy && "nobody had it yet");
    in->msg = 9000; data(io[0], 6, 11, 0x81, UH_BULK, 64, 9000, 0); while ((held = core_work(&C)) < 0) { kernel(); core_service(&C); } core_abort(&C, io[0]); assert(io[0]->busy); core_copy(&C, held); core_worked(&C, held); held = -1; assert(!io[0]->busy && !io[0]->error && io[0]->actual == 9000 && "it was all there already"); in->zero = 0;
    in->msg = 90000; data(io[0], 6, 11, 0x81, UH_BULK, 64, 90000, 0); while ((held = core_work(&C)) < 0) { kernel(); core_service(&C); } prepare(io[1], 0, 0, 0, 0, 0, 0, 0); core_flush(&C, io[1], 0); assert(io[1]->busy && io[0]->busy); core_copy(&C, held); core_worked(&C, held); held = -1; assert(!io[0]->busy && !io[1]->busy && io[0]->error == IOERR_ABORTED && io[0]->actual == 16384); in->msg = 0;
    /* a request for the device that was there before, waiting for its second piece */
    in->msg = 90000; data(io[0], 6, 11, 0x81, UH_BULK, 64, 90000, 0); data(io[1], 6, 11, 0x81, UH_BULK, 64, 64, 0); while ((held = core_work(&C)) < 0) { kernel(); core_service(&C); }
    unplugged(11); usbrelay_plug(&R, 22, USBP_FULL, 1, 0); core_service(&C); assert(!io[1]->busy && io[1]->error == UE_GONE && io[0]->busy); core_copy(&C, held); core_worked(&C, held); held = -1; assert(!io[0]->busy && io[0]->error == UE_GONE && !ep[22][17].runs);
    /* the port is reset while the task copies: nothing more to this device */
    both(); assert(!setup(1, 6)); data(io[0], 6, 11, 2, UH_BULK, 64, 40000, 0); assert((held = core_work(&C)) >= 0); assert(!ctl(1, 0x23, 3, 4, 1, 0)); run(2);
    assert(!io[0]->busy && io[0]->error == UE_GONE && !out->runs);
    /* devices that keep everything waiting: control requests go on, and what waits gets its turn in order */
    both(); assert(!setup(3, 5)); assert(!setup(1, 6)); usbrelay_plug(&R, 44, USBP_FULL, 4, 0); run(2); assert(!setup(4, 7)); int k = 0;
    for (int e = 1; e < 16; e++) data(io[40 + e], 7, 44, 0x80 + e, UH_INT, 8, 8, UF_ALLOWRUNT);
    for (int e = 1; e < 16; e++) { data(io[k++], 5, 33, 0x80 + e, UH_INT, 8, 8, UF_ALLOWRUNT); data(io[k++], 6, 11, 0x80 + e, UH_INT, 8, 8, UF_ALLOWRUNT); }
    data(io[k++], 6, 11, 0x81, UH_INT, 8, 8, UF_ALLOWRUNT); run(20); for (int i = 0; i < k; i++) assert(io[i]->busy); assert(!ctl(5, 0x80, 6, 18, 0, 18)); good(io1, 33);
    unplugged(33); run(5); for (int i = 0; i < 30; i += 2) assert(!io[i]->busy && io[i]->error == UE_GONE); for (int e = 1; e < 16; e++) { ep[11][16 + e].msg = 4; } for (int i = 1; i < 30; i += 2) assert(!wait_for(io[i])); assert(io[30]->busy); ep[11][17].msg = 4; assert(!wait_for(io[30])); for (int e = 1; e < 16; e++) { ep[44][16 + e].msg = 4; assert(!wait_for(io[40 + e])); }
    /* the driver is closed while it copies, and while the bus is busy */
    assert(!ctl(6, 0, 9, 1, 0, 0) && !in->open); in->zero = 0;       /* its endpoints were interrupt ones so far */
    in->msg = 90000; data(io[0], 6, 11, 0x81, UH_BULK, 64, 90000, 0); data(io[1], 6, 11, 2, UH_BULK, 64, 100, 0); while ((held = core_work(&C)) < 0) { kernel(); core_service(&C); } data(io[2], 6, 11, 2, UH_BULK, 64, 30000, 0); data(io[3], 6, 11, 4, UH_BULK, 64, 30000, 0);
    ep[11][16 + 5].msg = 900; data(io[4], 6, 11, 0x85, UH_BULK, 64, 900, 0); for (int i = 0; i < 60; i++) { kernel(); core_service(&C); }      /* nobody has copied that */
    close_it(); for (int i = 0; i < 5; i++) assert(!io[i]->busy); for (int i = 0; core_busy(&C); i++) { assert(i < 999); kernel(); }
    core_open(&C, M); bus_reset(); hub_up(); assert(!setup(1, 6)); in->msg = 500; assert(!wait_for(data(io[0], 6, 11, 0x81, UH_BULK, 64, 500, 0)));
    data(io[0], 6, 11, 2, UH_BULK, 64, 30000, 0); assert(core_waits(&C)); run(3); assert(!ctl(6, 0, 9, 1, 0, 0) && wait_for(io[0]) == IOERR_ABORTED && "a new configuration ends it"); assert(!wait_for(data(io[0], 6, 11, 2, UH_BULK, 64, 30000, 0)));
}
static void anything(int turns)
{
    static const uint8_t sockets[3] = { 1, 3, 4 };
    uint32_t handle = 1, answered = 0, ended = 0;
    for (int j = 0; j < 100; j++) io[j]->replies = 0;
    uint32_t moved = 0, whole = 0;
    begin(); bus_reset(); run(3); hub_up(); lazy = 3;
    for (int t = 0; t < turns; t++) {
        const int port = sockets[rand() % 3], k = rand() % 100, i = rand() % 100;
        slow = rand() % 8 ? rand() % 4 : 30; says = rand() % 20 ? 0 : 1 + rand() % 3; extra = rand() % 40 ? 0 : 5;
        if (k < 3) { if (H(port)) unplugged(H(port)); if (rand() & 3) { handle = handle % 250 + 1; memset(&dv[handle], 0, sizeof dv[0]); for (int e = 0; e < 32; e++) { uint8_t *l = ep[handle][e].log; memset(&ep[handle][e], 0, sizeof ep[0][0]); ep[handle][e].log = l; } forget(handle); usbrelay_plug(&R, (uint8_t)handle, USBP_FULL, port, 0); } }
        else if (k < 9) { says = extra = 0; for (int z = 0; z < 2; z++) { port_status(port); for (int f = 16; f <= 20; f++) ctl(1, 0x23, 1, f, port, 0); } if (port_status(port) & 1) { reset(port); if (!ctl(0, 0x80, 6, 8, 0, 8)) { good(io1, H(port)); ctl(0, 0, 5, 10 + port, 0, 0); } } }
        else if (k < 45) {
            if (io[i]->busy) continue;
            const int e = 1 + rand() % 3, in = rand() & 1; const uint32_t m = e == 3 ? 7 : 64, n = rand() % 6 ? (uint32_t)(rand() % 700) : (uint32_t)(rand() % 60000);
            struct ep *p = &ep[H(port)][e + 16 * in]; if (rand() % 2 && !p->msg) p->msg = (uint32_t)(rand() % 3 ? rand() % 700 : rand() % 70000); p->hold = !(rand() % 6); speed = 1 + rand() % 60; if (!(rand() % 150)) bulksays = 1 + rand() % 2;
            io[i]->naktimeout = 20 + (uint32_t)rand() % 200;
            data(io[i], 10 + port, H(port), in ? 0x80 + e : e, e == 3 ? UH_INT : UH_BULK, m, n + (uint32_t)in, (rand() & 1 ? UF_ALLOWRUNT : 0) | (rand() & 1 ? UF_NOSHORTPKT : 0) | (rand() & 1 ? UF_NAKTIMEOUT : 0));
        } else if (k < 70) {
            if (io[i]->busy) continue;
            const int in = rand() % 3, n = rand() % 9 ? rand() % 70 : rand() % 4097;
            prepare(io[i], 10 + port, in ? 0x80 : 0x40, 6, n, 0, n, (uint32_t)n); io[i]->flags = rand() & 1 ? UF_ALLOWRUNT : 0; if (!(rand() % 5)) { io[i]->flags |= UF_NAKTIMEOUT; io[i]->naktimeout = 1 + (uint32_t)rand() % 20; }
            io[i]->dev = H(port); core_control(&C, io[i]);
        } else if (k < 76) { if (io[i]->busy) core_abort(&C, io[i]); }
        else if (k == 76 && !(rand() % 10)) { bus_reset(); for (int j = 0; j < 100; j++) assert(!io[j]->busy); hub_up(); }
        else if (k == 77 && !(rand() % 10)) { close_it(); for (int j = 0; j < 100; j++) assert(!io[j]->busy); if (rand() & 1) { while (core_busy(&C)) kernel(); memset(&C, 0, sizeof C); } core_open(&C, M); bus_reset(); hub_up(); }
        else run(1 + rand() % 12);
        for (int j = 0; j < 100; j++) if (!io[j]->busy && io[j]->replies == 1) {
            io[j]->replies = 2; tidy(io[j]); ended++;
            if (io[j]->req.io_Command != UH_CONTROL) { moved += io[j]->actual; whole += !io[j]->error; assert(io[j]->error || io[j]->dir == UD_IN || io[j]->actual == io[j]->length); continue; }
            if (io[j]->error || !(io[j]->setup[0] & 0x80) || !io[j]->length) continue;
            good(io[j], io[j]->dev); assert(io[j]->actual == io[j]->length); answered++;
        }
    }
    slow = says = extra = 0; speed = 100; prepare(io1, 0, 0, 0, 0, 0, 0, 0); run(500); core_flush(&C, io1, 0); run(3000); for (int j = 0; j < 100; j++) assert(!io[j]->busy);
    close_it(); run(3); assert(!core_busy(&C) && !R.n);
    printf("%u requests, %u control ones with data; bulk and interrupt: %u good, %u KB\n", ended, answered, whole, moved >> 10); assert(whole > (uint32_t)turns / 20); assert(answered > (uint32_t)turns / 20);
}

int main(int argc, char **argv)
{
    io1 = fresh_io();
    plain(); normal(); for (int i = 0; i < 4; i++) twice_reset(i); full(); closing(); silent_reset(); slow_device(); many_wait(); pieces(); wrong_size(); in_order();
    srand(argc > 1 ? (unsigned)atoi(argv[1]) : 4000); anything(argc > 2 ? atoi(argv[2]) : argc > 1 ? 1000000 : 300000);
    puts("the Amiga's USB driver and the relay: ok");
    return 0;
}
