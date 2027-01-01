/* The Amiga's USB requests (bm_usbrelay.h) on a made-up controller: bad
 * requests, order, timeouts, cancelling, unplugging, Amiga resets - and a hub
 * that keeps the rest of a cancelled transfer until it is told to forget it,
 * as the one on a Pi 3B does.
 * SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>
#include "bm_usbrelay.h"

static struct usbrelay R;
static struct usbp_shared *M, *mem[2];

/* ---- the controller, its devices and the hub ----------------------------- */
static uint32_t ms = 0xfffff000u;                 /* the clock runs over during the tests */
static struct xf { int on, stopping, dying, asked, paused; uint32_t ran; uint8_t dev, ep, *buf; uint16_t len; uint32_t tag; uint8_t setup[8]; } xf[32];      /* dying: rounds until it has stopped. asked, paused: it is to give its channel back, has done so. ran: when it had one last */
static struct { uint8_t slow, dirty, conf, dead; uint32_t open, toggled, opened; int asked; } dv[32];    /* dirty: the hub still has something of its control requests */
static int linger, tardy, pauses, clears, clear_answer = 1, clear_says, clear_sync, busy, irqs, logs, moved, most_bulk, epfull;
static int can_reset = 2, resets, coming, slow_reset = 5, late_port; static uint8_t gone;     /* ports: bit: its port can be reset. gone: it is being reset, and comes back after that many rounds */
static uint32_t clear_tag; static uint8_t clear_dev, clear_log[256]; static int nclear;
static char order[512]; static int norder;        /* what went out: the first letter of a buffer */

static struct xf *find(uint8_t dev, uint8_t ep) { for (int i = 0; i < 32; i++) if (xf[i].on && xf[i].dev == dev && xf[i].ep == ep) return &xf[i]; return 0; }
static struct xf *put(uint8_t dev, uint8_t ep, void *b, uint16_t n, uint32_t tag)
{ assert(!find(dev, ep) && "two at the same time"); for (int i = 0; i < 32; i++) if (!xf[i].on) { xf[i] = (struct xf){ .on = 1, .dev = dev, .ep = ep, .buf = b, .len = n, .tag = tag }; return &xf[i]; } abort(); }
static int bulks(void) { int n = 0; for (int i = 0; i < 32; i++) n += xf[i].on && !xf[i].paused && xf[i].ep && (xf[i].ep & 15) != 3; return n; }     /* endpoint 3: interrupt */

static uint32_t usbrelay_hw_now(void) { return ms; }
static void usbrelay_hw_log(const char *w, uint32_t a, uint32_t b) { (void)w; (void)a; (void)b; logs++; }
static void usbrelay_hw_irq(void) { irqs++; }
static int usbrelay_hw_reset(uint8_t d)
{
    assert(!gone && !coming); for (int i = 0; i < 32; i++) assert(!(xf[i].on && xf[i].dev == d) && "reset under a transfer");
    if (!(can_reset >> d & 1)) return -1;
    if (busy || late_port) return 0;
    gone = d; coming = slow_reset; resets++; return 1;
}
static int usbrelay_hw_resetting(void) { return coming != 0; }
static int usbrelay_hw_open(uint8_t d, uint8_t ep, uint8_t t, uint16_t m, uint8_t i) { (void)t; (void)m; (void)i; if (epfull) return 0; assert(!(dv[d].open >> usbr_bit(ep) & 1)); dv[d].open |= 1u << usbr_bit(ep); dv[d].opened++; return 1; }
static void usbrelay_hw_close(uint8_t d, uint8_t ep) { assert(dv[d].open >> usbr_bit(ep) & 1 && !find(d, ep)); dv[d].open &= ~(1u << usbr_bit(ep)); }
static void usbrelay_hw_toggle(uint8_t d, uint8_t ep) { assert(dv[d].open >> usbr_bit(ep) & 1); dv[d].toggled |= 1u << usbr_bit(ep); }
static int usbrelay_hw_data(uint8_t d, uint8_t ep, void *b, uint16_t n, uint32_t tag)
{
    assert(dv[d].open >> usbr_bit(ep) & 1);
    if (busy) return 0;
    put(d, ep, b, n, tag); if (!(ep & 0x80) && n && norder < 511) order[norder++] = *(char *)b;
    if (bulks() > most_bulk) most_bulk = bulks();
    return 1;
}
static int usbrelay_hw_control(uint8_t d, const uint8_t s[8], void *b, uint32_t tag)
{
    if (busy) return 0;
    for (int i = 0; i < 32; i++) assert(!(xf[i].on && !xf[i].ep) && "two control requests");
    assert(!clear_tag);
    if (s[0] == 0 && s[1] == 9) for (int i = 0; i < 32; i++) assert(!(xf[i].on && xf[i].dev == d) && "a transfer nobody would hear of again");
    memcpy(put(d, 0, b, (uint16_t)(s[6] | s[7] << 8), tag)->setup, s, 8); dv[d].asked++;
    return 1;
}
static uint32_t usbrelay_hw_cancel(uint8_t d, uint8_t ep)
{
    struct xf *x = find(d, ep); assert(x && !x->stopping);
    x->stopping = 1; x->dying = linger; if (!ep && dv[d].slow) dv[d].dirty = 3;
    usbrelay_done(&R, x->tag, USBP_ERROR, 0);     /* TinyUSB reports a cancelled control request from in there */
    if (!linger) x->on = 0;
    return (uint32_t)moved;
}
static uint32_t usbrelay_hw_moved(uint8_t d, uint8_t ep) { assert(find(d, ep) && !find(d, ep)->stopping && ep & 15); return (uint32_t)moved; }
static int usbrelay_hw_stopped(uint8_t d, uint8_t ep) { return !find(d, ep); }
static int usbrelay_hw_pause(uint8_t d, uint8_t ep)
{
    struct xf *x = find(d, ep); assert(x && !x->stopping && x->ep & 15 && (x->ep & 15) != 3);
    if (!x->asked) x->asked = 1 + tardy;
    if (!x->paused && !--x->asked) { x->paused = 1; pauses++; }
    return x->paused;
}
static int usbrelay_hw_resume(uint8_t d, uint8_t ep)
{
    struct xf *x = find(d, ep); assert(x && x->paused && !x->stopping);
    if (busy) return 0;
    x->paused = x->asked = 0; if (bulks() > most_bulk) most_bulk = bulks();
    return 1;
}
static int usbrelay_hw_clear(uint8_t d, uint8_t ep, uint8_t type, uint32_t tag)
{
    if (!dv[d].slow) return -1;
    if (busy) return 0;
    for (int i = 0; i < 32; i++) assert(!(xf[i].on && !xf[i].ep) && "two control requests");
    assert(!clear_tag);
    if (nclear < 256) clear_log[nclear++] = (uint8_t)(ep | type << 4);
    if (!type && !clear_says) dv[d].dirty &= (uint8_t)~(ep & 0x80 ? 2 : 1);
    clears++; clear_tag = tag; clear_dev = d;
    if (clear_sync) { clear_tag = 0; usbrelay_done(&R, tag, (uint32_t)clear_says, 0); }
    return 1;
}
static void usbrelay_hw_clear_cancel(uint8_t d) { assert(clear_tag && clear_dev == d); uint32_t t = clear_tag; clear_tag = 0; usbrelay_done(&R, t, USBP_ERROR, 0); }

static void done(struct xf *x, uint32_t status, uint32_t n, int c)     /* the device answers; n may be more than asked for */
{
    assert(x && x->on && !x->stopping && !x->paused);
    if (x->ep & 0x80 || (!x->ep && x->setup[0] & 0x80)) memset(x->buf, c, n);
    if (!x->ep && dv[x->dev].dirty && !status && n) { x->buf[0] = 'X'; dv[x->dev].dirty = 0; }       /* the hub's old rest, "good" */
    x->on = 0; usbrelay_done(&R, x->tag, status, n);
}
static void round_(void)
{
    ms++;
    if (gone && coming == slow_reset) { usbrelay_unplug(&R, gone); dv[gone].open = 0; dv[gone].dirty = 0; }
    if (coming && !--coming) { const uint8_t d = gone; gone = 0; assert(usbrelay_plug(&R, d, d == 3 ? USBP_HIGH : USBP_FULL, d, 0) == d); }
    for (int i = 0; i < 32; i++) if (xf[i].on && !xf[i].paused) xf[i].ran = ms;
    for (int i = 0; i < 32; i++) if (xf[i].on && xf[i].stopping) { if (xf[i].buf && xf[i].ep & 0x80) memset(xf[i].buf, 'L', xf[i].len); if (!--xf[i].dying) xf[i].on = 0; }     /* it goes on writing until then */
    if (clear_tag && clear_answer) { uint32_t t = clear_tag; clear_tag = 0; usbrelay_done(&R, t, (uint32_t)clear_says, 0); }
    usbrelay_service(&R);
}
static void run(int n) { while (n--) round_(); }

/* ---- the Amiga's driver -------------------------------------------------- */
static struct xf *ready(uint8_t d, uint8_t ep) { struct xf *x = find(d, ep); for (int i = 0; i < 60 && x->paused; i++) run(1); return x; }      /* its turn has come */
static uint32_t next_id = 1000, answers, heads;
static struct { uint32_t n, status, actual, at; } got[100000];         /* by id */
static void collect(void)
{
    while (M->done_tail != M->done_head) {
        const struct usbp_done *d = &M->done[M->done_tail % USBP_RING];
        assert(d->id < 100000 && !got[d->id].n && "answered twice"); got[d->id].n = 1; got[d->id].status = d->status; got[d->id].actual = d->actual; got[d->id].at = ++answers; M->done_tail++;
    }
}
static uint32_t ask(struct usbp_req q)
{ q.id = q.op == USBP_CANCEL ? q.id : next_id++; if (!q.arrival && q.port - 1u < 12u) q.arrival = M->port[q.port - 1].arrival; assert(heads - M->req_tail < 64); M->req[heads % 64] = q; M->req_head = ++heads; return q.id; }
#define ASK(...) ask((struct usbp_req){ .op = USBP_XFER, __VA_ARGS__ })
static uint32_t in(int port, int buf) { return ASK(.port = port, .ep = 0x81, .type = USBP_BULK, .maxpkt = 64, .buffer = buf, .length = 64); }
static uint32_t intr(int port, int buf) { return ASK(.port = port, .ep = 0x83, .type = USBP_INTERRUPT, .maxpkt = 8, .interval = 4, .buffer = buf, .length = 8); }
static uint32_t out(int port, int buf, char c) { memset(M->data[buf], c, 64); return ASK(.port = port, .ep = 0x02, .type = USBP_BULK, .maxpkt = 64, .buffer = buf, .length = 64); }
static uint32_t control(int port, int buf, uint8_t type, uint8_t req, int val, int idx, int len, uint32_t limit)
{ return ASK(.port = port, .buffer = buf, .length = len, .timeout_ms = limit, .setup = { type, req, (uint8_t)val, (uint8_t)(val >> 8), (uint8_t)idx, (uint8_t)(idx >> 8), (uint8_t)len, (uint8_t)(len >> 8) }); }
static uint32_t who(int port, int buf, uint32_t limit) { return control(port, buf, 0x80, 6, 0x100, 0, 18, limit); }
static void cancel(uint32_t id, int port) { ask((struct usbp_req){ .op = USBP_CANCEL, .id = id, .port = port }); }
static int is(uint32_t id, uint32_t status) { collect(); return got[id].n == 1 && got[id].status == status; }
static int open_(uint32_t id) { collect(); return !got[id].n; }
static int nothing_left(void) { for (int i = 0; i < 32; i++) if (xf[i].on) return 0; return !R.n && !clear_tag; }
static void session(int m) { M = mem[m]; memset(M, 0, sizeof *M); heads = 0; static uint32_t s; usbrelay_attach(&R, M, ++s); M->irq = 1; }
static void set_up(void)                          /* sockets 1 and 2: slow ones, 3: a fast one */
{
    mem[0] = malloc(sizeof *M); mem[1] = malloc(sizeof *M); assert(mem[0] && mem[1]);
    session(0); dv[1].slow = dv[2].slow = 1;
    assert(usbrelay_plug(&R, 1, USBP_FULL, 1, 0) == 1 && usbrelay_plug(&R, 2, USBP_FULL, 2, 0) == 2 && usbrelay_plug(&R, 3, USBP_HIGH, 3, 0) == 3);
    run(3); assert(M->magic == USBP_MAGIC && M->ready == M->session && M->port[0].connected && M->port[2].speed == USBP_HIGH && !M->port[3].connected);
}

/* ---- the cases, each in a process of its own ----------------------------- */
static void plain(void)
{
    set_up(); irqs = 0;
    uint32_t a = who(1, 0, 1000), b = in(1, 1), c = out(1, 2, 'c'), d = ASK(.port = 1, .ep = 0x83, .type = USBP_INTERRUPT, .maxpkt = 8, .interval = 10, .buffer = 3, .length = 8), e = control(1, 4, 0x21, 9, 0, 0, 3, 1000);
    run(2); assert(find(1, 0)->len == 18 && find(1, 0)->buf == M->data[0] && open_(a) && open_(e));
    done(find(1, 0), 0, 18, 'a'); done(find(1, 0x81), 0, 5, 'b'); done(find(1, 2), 0, 64, 0); done(find(1, 0x83), 0, 8, 'd'); run(1);
    assert(is(a, USBP_OK) && got[a].actual == 18 && M->data[0][17] == 'a' && is(b, USBP_OK) && got[b].actual == 5 && is(c, USBP_OK) && is(d, USBP_OK) && irqs == 1);
    run(1); done(find(1, 0), USBP_STALL, 0, 0); run(1); assert(is(e, USBP_STALL) && !clears && nothing_left());
    a = in(1, 0); run(2); uint32_t old = find(1, 0x81)->tag; done(find(1, 0x81), 0, 64, 'x'); run(1); b = in(1, 0); run(2); usbrelay_done(&R, old, 0, 64); usbrelay_done(&R, 0, 0, 64); usbrelay_done(&R, 0xffffffff, 0, 64); run(2);
    assert(is(a, USBP_OK) && open_(b)); done(find(1, 0x81), 0, 64, 'x'); run(1); assert(is(b, USBP_OK)); irqs = 2;       /* a completion of one long gone */
    M->irq = 0; a = in(1, 0); run(2); done(find(1, 0x81), 0, 64, 'x'); run(1); assert(is(a, USBP_OK) && irqs == 2);
    a = in(1, 0); run(2); done(find(1, 0x81), 0, 80, 'x'); run(4); assert(is(a, USBP_OVERFLOW) && got[a].actual == 64);
    a = ASK(.port = 1, .ep = 2, .type = USBP_BULK, .maxpkt = 64, .buffer = 99); run(2); assert(!find(1, 2)->len && !find(1, 2)->buf); done(find(1, 2), 0, 0, 0); run(1); assert(is(a, USBP_OK));       /* the empty packet at the end */
}
static void bad(void)                             /* none of these may reach a device */
{
    set_up();
#define BAD(what, ...) do { uint32_t i = ASK(__VA_ARGS__); run(2); assert(is(i, what) && nothing_left()); } while (0)
#define BULK .ep = 0x81, .type = USBP_BULK, .maxpkt = 64
    BAD(USBP_BADREQ, .port = 0, BULK, .length = 64); BAD(USBP_BADREQ, .port = 13, BULK, .length = 64); BAD(USBP_BADREQ, .port = 0xffffffff, BULK, .length = 64);
    BAD(USBP_GONE, .port = 4, BULK, .length = 64); BAD(USBP_GONE, .port = 1, .arrival = 7, BULK, .length = 64);
    BAD(USBP_BADREQ, .port = 1, BULK, .length = 16385); BAD(USBP_BADREQ, .port = 1, BULK, .length = 0xffffffc0); BAD(USBP_BADREQ, .port = 1, BULK, .length = 64, .buffer = 32); BAD(USBP_BADREQ, .port = 1, BULK, .length = 64, .buffer = 0x80000000); BAD(USBP_BADREQ, .port = 1, BULK);
    BAD(USBP_BADREQ, .port = 1, .ep = 0x181, .type = USBP_BULK, .maxpkt = 64, .length = 64); BAD(USBP_BADREQ, .port = 1, .ep = 0x91, .type = USBP_BULK, .maxpkt = 64, .length = 64); BAD(USBP_BADREQ, .port = 1, .ep = 0x80, .type = USBP_BULK, .maxpkt = 64, .length = 64);
    BAD(USBP_BADREQ, .port = 1, .ep = 0x81, .type = 1, .maxpkt = 64, .length = 64); BAD(USBP_BADREQ, .port = 1, .ep = 0x81, .type = 7, .maxpkt = 64, .length = 64);
    BAD(USBP_BADREQ, .port = 1, .ep = 0x81, .type = USBP_BULK, .length = 64); BAD(USBP_BADREQ, .port = 1, .ep = 0x81, .type = USBP_BULK, .maxpkt = 512, .length = 64); BAD(USBP_BADREQ, .port = 1, .ep = 0x81, .type = USBP_BULK, .maxpkt = 8, .length = 4104);
    BAD(USBP_BADREQ, .port = 1, .ep = 0x81, .type = USBP_INTERRUPT, .maxpkt = 8, .length = 8); BAD(USBP_BADREQ, .port = 3, .ep = 0x81, .type = USBP_INTERRUPT, .maxpkt = 8, .length = 8, .interval = 17);
    BAD(USBP_BADREQ, .port = 1, .length = 18, .setup = { 0x80, 6, 0, 1, 0, 0, 64, 0 }); BAD(USBP_BADREQ, .port = 1, .ep = 0x80, .length = 18, .setup = { 0x80, 6, 0, 1, 0, 0, 18, 0 }); BAD(USBP_BADREQ, .port = 1, .length = 4097, .setup = { 0x80, 6, 0, 1, 0, 0, 1, 16 });
    BAD(USBP_BADREQ, .port = 1, .setup = { 0, 5, 9 });                                                  /* set address */
    uint32_t i = ask((struct usbp_req){ .op = 9, .port = 1 }); run(2); assert(is(i, USBP_BADREQ));
    i = in(1, 0); run(2); done(find(1, 0x81), 0, 64, 'a'); run(1); BAD(USBP_BADREQ, .port = 1, .ep = 0x81, .type = USBP_BULK, .maxpkt = 32, .length = 32);
    epfull = 1; i = out(1, 0, 'a'); run(2); assert(is(i, USBP_ERROR)); epfull = 0;
    cancel(5, 1); cancel(5, 77); run(2); collect(); assert(nothing_left() && !dv[1].asked && answers);
    M->req_head += 1000; logs = 0; run(50); assert(logs == 1 && nothing_left()); M->req_head = heads; i = in(1, 0); run(2); assert(find(1, 0x81));
}
static void in_order(void)
{
    set_up(); uint32_t id[6]; busy = 1; for (int i = 0; i < 6; i++) id[i] = out(1, i, (char)('a' + i)); uint32_t x = out(3, 9, 'z');
    (void)x; run(9); busy = 0;
    for (int i = 0; i < 6; i++) { run(3); assert(is(id[i], 0) == 0); done(find(1, 2), 0, 64, 0); run(1); assert(is(id[i], USBP_OK)); }
    assert(order[0] == 'a' && order[1] == 'z' && order[2] == 'b' && order[6] == 'f');
}
static void hub_forgets(void)                     /* run C: cancelled at any moment, the next answer is right */
{
    set_up();
    for (int t = 1; t < 40; t++) for (int how = 0; how < 3; how++) {
        clear_sync = t & 1; linger = t % 5; nclear = 0;
        uint32_t a = who(1, 0, how ? 0 : (uint32_t)t), b, c;
        run(t + 1); if (how) { if (open_(a)) cancel(a, 1); }
        b = who(1, 1, 1000); c = how == 2 ? who(2, 2, 1000) : 0;
        for (int i = 0; i < 40 && (open_(b) || (c && open_(c))); i++) { run(1); if (find(1, 0) && !find(1, 0)->stopping && find(1, 0)->buf == M->data[1]) done(find(1, 0), 0, 18, 'b'); if (find(2, 0)) done(find(2, 0), 0, 18, 'c'); }
        assert(is(a, how ? USBP_CANCELLED : USBP_TIMEOUT) && is(b, USBP_OK) && M->data[1][0] == 'b' && "an answer with the rest of a cancelled one");
        assert(nclear == 2 && clear_log[0] == 0x00 && clear_log[1] == 0x80 && got[a].at < got[b].at);
    }
    uint32_t a = who(3, 0, 5); clears = 0; run(20); assert(is(a, USBP_TIMEOUT) && !clears);        /* a fast one needs no hub */
    a = in(1, 0); run(3); cancel(a, 1); nclear = 0; run(9); assert(is(a, USBP_CANCELLED) && nclear == 1 && clear_log[0] == (0x81 | 2 << 4));
    a = who(1, 0, 0); run(3); dv[1].dirty = 3; done(find(1, 0), USBP_ERROR, 0, 0); run(9); assert(is(a, USBP_ERROR) && !dv[1].dirty);         /* also after a failure */
    a = ASK(.port = 1, .ep = 0x83, .type = USBP_INTERRUPT, .maxpkt = 8, .interval = 10, .length = 8); run(3); clears = 0; cancel(a, 1); run(9); assert(is(a, USBP_CANCELLED) && !clears);
}
static void hub_silent(void)                      /* a hub that refuses, does not answer, or cannot be asked */
{
    set_up(); clear_says = USBP_STALL; uint32_t a = who(1, 0, 5); run(30); assert(is(a, USBP_TIMEOUT) && R.refused == 2);
    clear_says = 0; clear_answer = 0; a = who(1, 0, 5); uint32_t b = who(2, 1, 100); run(900); assert(open_(a)); run(300); assert(is(a, USBP_TIMEOUT) && R.refused == 4);
    assert(is(b, USBP_TIMEOUT) || open_(b)); run(1500); assert(is(b, USBP_TIMEOUT) && nothing_left()); clear_answer = 1;
    a = who(1, 0, 5); run(3); busy = 1; run(7000); assert(is(a, USBP_TIMEOUT) && logs); busy = 0; b = who(1, 0, 0); run(3); assert(find(1, 0));
}
static void not_yet(void)                         /* no answer while the controller can still write */
{
    set_up(); linger = 50; uint32_t a = in(1, 0), b; run(2); cancel(a, 1); b = in(1, 1); run(40); assert(open_(a) && open_(b) && find(1, 0x81)->tag);
    run(20); assert(is(a, USBP_CANCELLED) && open_(b)); memset(M->data[0], 0, 64); run(100); assert(!M->data[0][0] && find(1, 0x81)->buf == M->data[1]);
    done(find(1, 0x81), 0, 64, 'b'); run(1); assert(is(b, USBP_OK)); linger = 0;
    a = intr(3, 0); b = intr(3, 1); run(2); cancel(a, 3); run(1); assert(open_(a) && !find(3, 0x83) && "its end may still be in TinyUSB's queue"); run(2); assert(is(a, USBP_CANCELLED) && find(3, 0x83)); cancel(b, 3); run(5);
    b = in(1, 1); cancel(b, 1); run(3); assert(is(b, USBP_CANCELLED)); b = in(1, 1); a = in(1, 2); run(2); cancel(a, 1); run(1); assert(is(a, USBP_CANCELLED) && open_(b));       /* one that has not started */
}
static void timeouts(void)
{
    set_up(); uint32_t a = ASK(.port = 1, BULK, .length = 128, .timeout_ms = 100), b = in(2, 1); moved = 64; run(99); assert(open_(a)); run(12);
    assert(is(a, USBP_TIMEOUT) && got[a].actual == 64); a = ASK(.port = 1, BULK, .length = 128, .timeout_ms = 100); moved = 128; run(120); assert(is(a, USBP_OK) && got[a].actual == 128);
    moved = 0; run(20000); assert(open_(b)); a = who(1, 0, 0); run(4400); assert(open_(a)); run(200); assert(is(a, USBP_TIMEOUT));       /* never up to TinyUSB's own */
    a = who(1, 0, 60000); run(4600); assert(is(a, USBP_TIMEOUT)); a = who(1, 0, 1000); uint32_t c = who(2, 0, 100); run(900); assert(open_(a) && open_(c));      /* c waits for its turn first */
    run(120); assert(find(2, 0)); done(find(2, 0), 0, 18, 'c'); run(1); assert(is(a, USBP_TIMEOUT) && is(c, USBP_OK));
}
static void still_moving(void)                    /* the limit is for a device that says nothing, not for a slow one */
{
    set_up(); uint32_t a = ASK(.port = 1, BULK, .length = 16384, .timeout_ms = 100); moved = 0; run(2);
    for (int i = 0; i < 50; i++) { moved += 64; run(90); assert(open_(a)); }
    run(9); assert(open_(a)); run(9); assert(is(a, USBP_TIMEOUT) && got[a].actual == 3200);      /* 100 ms after the last packet */
    moved = 0; a = ASK(.port = 1, .ep = 0x83, .type = USBP_INTERRUPT, .maxpkt = 8, .interval = 1, .buffer = 6, .length = 64, .timeout_ms = 100); run(2); moved = 8; run(90); assert(open_(a)); moved = 16; run(90); assert(open_(a)); run(20); assert(is(a, USBP_TIMEOUT));
    a = ASK(.port = 1, BULK, .length = 16384, .timeout_ms = 100); for (int i = 0; i < 60; i++) { moved = i & 1 ? 64 : 0; run(2); } assert(is(a, USBP_TIMEOUT) && "to and fro is not progress");
    moved = 0; a = ASK(.port = 1, BULK, .length = 16384); run(20000); assert(open_(a));
}
static void channels(void)                        /* the fifth waiting bulk transfer gets its turn; interrupt and control requests go on */
{
    set_up(); assert(usbrelay_plug(&R, 4, USBP_FULL, 1, 1) == 5); run(1); logs = 0;
    uint32_t a[4]; int p[4] = { 1, 2, 3, 5 }; for (int i = 0; i < 4; i++) a[i] = in(p[i], i);
    uint32_t e = out(1, 5, 'e'), f = ASK(.port = 1, .ep = 0x83, .type = USBP_INTERRUPT, .maxpkt = 8, .interval = 1, .buffer = 6, .length = 8), g = who(2, 7, 0), h = ASK(.port = 2, .ep = 2, .type = USBP_BULK, .maxpkt = 64, .buffer = 8, .length = 64, .timeout_ms = 300);
    run(3); assert(bulks() == 4 && find(1, 0x83) && find(2, 0) && !find(1, 2) && logs == 1); (void)f; (void)g;
    run(20); assert(find(1, 2) && find(2, 2)); done(ready(1, 2), 0, 64, 0); done(find(2, 0), 0, 18, 'g'); run(200); assert(open_(h)); run(400); assert(is(e, USBP_OK) && is(h, USBP_TIMEOUT) && logs == 1);
    done(ready(3, 0x81), 0, 64, 'x'); run(2); assert(is(a[2], USBP_OK) && most_bulk == 4); pauses = 0; run(1000); assert(!pauses && bulks() == 3 && "three have a place each");
}
static void turns(void)                           /* twelve that wait: all are asked again and again, no matter which has something */
{
    set_up(); assert(usbrelay_plug(&R, 4, USBP_FULL, 1, 1) == 5); run(1);
    static const int port[4] = { 1, 2, 3, 5 }, ep[3] = { 0x81, 0x82, 0x84 }; uint32_t id[12];
#define READ(i, ...) ASK(.port = port[(i) % 4], .ep = ep[(i) / 4], .type = USBP_BULK, .maxpkt = 64, .buffer = (i), .length = 256, __VA_ARGS__)
#define X(i)  find((uint8_t)(port[(i) % 4] == 5 ? 4 : port[(i) % 4]), (uint8_t)ep[(i) / 4])
    for (tardy = 0; tardy < 4; tardy += 3) {
        for (int i = 0; i < 12; i++) id[i] = READ(i, .timeout_ms = 0);
        run(60); for (int t = 0; t < 2000; t++) { run(1); assert(bulks() <= 4); for (int i = 0; i < 12; i++) assert(open_(id[i]) && X(i) && ms - X(i)->ran < 40 && "not asked for too long"); }
        for (int i = 11; i >= 0; i--) { struct xf *x = X(i); for (int t = 0; t < 40 && x->paused; t++) run(1); done(x, 0, 64, 'a' + i); run(1); assert(is(id[i], USBP_OK) && got[id[i]].actual == 64 && M->data[i][63] == 'a' + i); }
        assert(nothing_left());
        /* in every state: cancelled, unplugged, a new configuration, an Amiga reset */
        for (int t = 0; t < 48; t++) {
            for (int i = 0; i < 12; i++) id[i] = READ(i, .timeout_ms = 0);
            linger = t % 3; run(5 + t);
            if (t % 4 == 0) { for (int i = 0; i < 12; i++) cancel(id[i], port[i % 4]); run(30); for (int i = 0; i < 12; i++) assert(is(id[i], USBP_CANCELLED)); }
            else if (t % 4 == 1) { usbrelay_unplug(&R, 1); dv[1].open = 0; usbrelay_plug(&R, 1, USBP_FULL, 1, 0); run(30); for (int i = 0; i < 12; i++) { assert(i % 4 ? open_(id[i]) : is(id[i], USBP_GONE)); if (i % 4) cancel(id[i], port[i % 4]); } run(30); }
            else if (t % 4 == 2) { uint32_t s = control(1, 30, 0, 9, 1, 0, 0, 0); run(30); for (int i = 0; i < 12; i++) { assert(i % 4 ? open_(id[i]) : is(id[i], USBP_CANCELLED)); if (i % 4) cancel(id[i], port[i % 4]); } done(find(1, 0), 0, 0, 0); run(30); assert(is(s, USBP_OK)); }
            else { session(!(M == mem[1])); memset(got, 0, sizeof got); for (int i = 0; i < 200 && !M->ready; i++) { run(1); for (int d = 1; d < 5; d++) if (find((uint8_t)d, 0) && !find((uint8_t)d, 0)->stopping) done(find((uint8_t)d, 0), 0, 0, 0); } assert(M->ready == M->session); }
            assert(nothing_left());
        }
        linger = 0;
    }
    tardy = 0;
    /* the limit is for the time in which it was asked */
    for (int i = 0; i < 12; i++) id[i] = READ(i, .timeout_ms = i == 5 ? 60 : 0);
    run(100); assert(open_(id[5])); run(200); assert(is(id[5], USBP_TIMEOUT)); for (int i = 0; i < 12; i++) if (i != 5) assert(open_(id[i]));
    /* one that moves keeps its place */
    for (int i = 0; i < 12; i++) if (i != 5) cancel(id[i], port[i % 4]);
    run(9); assert(nothing_left()); moved = 0; for (int i = 0; i < 4; i++) id[i] = READ(i, .timeout_ms = 0);
    run(2); pauses = 0; for (int t = 0; t < 200; t++) { if (t == 9) id[4] = READ(4, .timeout_ms = 0); moved++; run(2); } assert(!pauses && !X(4)); run(9); assert(pauses && X(4));
}
static const uint8_t conf[] = { 9, 2, 39, 0, 2, 1, 0, 0x80, 50, 9, 4, 0, 0, 1, 0xff, 0, 0, 0, 7, 5, 0x81, 2, 64, 0, 0, 9, 4, 1, 0, 1, 0xff, 0, 0, 0, 7, 5, 0x02, 2, 64, 0, 0 };
static void settings(void)                        /* what belongs to the old setting ends, and is heard of */
{
    set_up();
    for (int known = 0; known < 2; known++) {
        if (known) { uint32_t c = control(1, 0, 0x80, 6, 0x200, 0, 255, 0); run(2); struct xf *x = find(1, 0); done(x, 0, 0, 0); (void)c; run(1);
                     c = control(1, 0, 0x80, 6, 0x200, 0, 255, 0); run(2); x = find(1, 0); memcpy(x->buf, conf, sizeof conf); x->on = 0; usbrelay_done(&R, x->tag, 0, sizeof conf); run(1); assert(is(c, USBP_OK)); }
        uint32_t a = in(1, 1), b = out(1, 2, 'b'); run(2); uint32_t s = control(1, 0, 1, 11, 1, 0, 0, 0), c = in(1, 3); run(9);     /* interface 0 */
        assert(is(a, USBP_CANCELLED) && open_(c) && !find(1, 0x81) && !(dv[1].open >> 17 & 1)); if (known) assert(open_(b) && find(1, 2)); else assert(is(b, USBP_CANCELLED) && !dv[1].open);
        done(find(1, 0), 0, 0, 0); run(2); assert(is(s, USBP_OK) && find(1, 0x81) && find(1, 0x81)->buf == M->data[3]);
        s = control(1, 0, 0, 9, 1, 0, 0, 0); run(9); assert(is(c, USBP_CANCELLED) && !dv[1].open && !open_(b) && find(1, 0)); done(find(1, 0), 0, 0, 0); run(1); assert(is(s, USBP_OK) && nothing_left());
    }
    linger = 30; uint32_t a = in(1, 1); run(2); uint32_t s = control(1, 0, 0, 9, 1, 0, 0, 0); run(20); assert(!find(1, 0) && open_(a) && open_(s)); run(30); assert(is(a, USBP_CANCELLED) && find(1, 0)); done(find(1, 0), 0, 0, 0); linger = 0;
    a = in(1, 1); run(2); done(find(1, 0x81), USBP_STALL, 0, 0); s = control(1, 0, 2, 1, 0, 0x81, 0, 0); uint32_t n = in(1, 1); run(5); assert(is(a, USBP_STALL) && !find(1, 0x81)); done(find(1, 0), 0, 0, 0); run(2);
    assert(dv[1].toggled == 1u << 17 && find(1, 0x81) && open_(n) && is(s, USBP_OK));
    s = ask((struct usbp_req){ .op = USBP_FRESH, .port = 1 }); run(9); assert(is(n, USBP_CANCELLED) && !memcmp(find(1, 0)->setup, "\0\x09\0\0\0\0\0\0", 8)); done(find(1, 0), 0, 0, 0); run(1); assert(is(s, USBP_OK) && !dv[1].open);
}
static void broken_conf(void)                     /* a configuration full of nonsense */
{
    set_up(); srand(1);
    for (int i = 0; i < 3000; i++) { uint32_t c = control(3, 31, 0x80, 6, 0x200, 0, 255, 0); run(1); struct xf *x = find(3, 0); int n = rand() % 256; for (int k = 0; k < n; k++) x->buf[k] = (uint8_t)(rand() % (i & 1 ? 256 : 12)); x->on = 0; usbrelay_done(&R, x->tag, 0, (uint32_t)n); run(1); assert(is(c, USBP_OK)); }
}
static void unplugged(void)
{
    set_up();
    for (int t = 0; t < 30; t++) {                  /* in every state, and another one is there at once */
        linger = t % 4; clear_answer = t % 3 != 0; uint32_t a = who(1, 0, 3), b = in(1, 1), c = in(1, 2), d = out(1, 3, 'd'), o = in(2, 4), was = M->port[0].arrival, ch = M->changes;
        run(t); memset(M->data[1], 0, 64); usbrelay_unplug(&R, 1); dv[1].open = 0; usbrelay_plug(&R, 1, USBP_FULL, 1, 0); dv[1].dirty = 0; assert(M->port[0].arrival == was + 1 && M->changes == ch + 2);
        clear_answer = 1; run(12); collect(); assert(got[a].n && got[b].n && got[c].n && got[d].n && got[b].status == USBP_GONE && got[c].status == USBP_GONE && got[d].status == USBP_GONE && open_(o));
        uint32_t e = ASK(.port = 1, .arrival = was, BULK, .length = 64); run(2); assert(is(e, USBP_GONE) && !find(1, 0x81)); linger = 0; cancel(o, 2); run(9); assert(nothing_left());
        a = who(1, 0, 0); run(2); done(find(1, 0), 0, 18, 'a'); run(1); assert(is(a, USBP_OK) && M->data[0][0] == 'a');
    }
    usbrelay_unplug(&R, 1); run(1); assert(!M->port[0].connected && M->port[1].connected); usbrelay_unplug(&R, 99); usbrelay_unplug(&R, 0);
    for (int i = 0; i < 8; i++) assert(usbrelay_plug(&R, (uint8_t)(10 + i), USBP_LOW, 1, 1) == 5 + i); assert(!usbrelay_plug(&R, 20, USBP_LOW, 1, 1));
}
static void amiga_reset(void)
{
    set_up();
    for (int t = 0; t < 60; t++) {
        const int m = !(M == mem[1]); linger = t % 7; clear_answer = t % 5 != 0;
        who(1, 0, 4); in(1, 1); in(2, 2); out(1, 3, 'x'); who(2, 4, 0); in(3, 5); run(t % 12);
        struct usbp_shared *old = M; dv[1].asked = dv[2].asked = dv[3].asked = 0; const int used3 = R.port[2].used; session(m); memset(got, 0, sizeof got);
        int freed = 0;
        for (int i = 0; i < 1200 && !M->ready; i++) {
            run(1); clear_answer = 1; if (!usbrelay_uses(&R, old) && !freed) { freed = 1; for (int k = 0; k < 32; k++) assert(!(xf[k].on && xf[k].buf >= (uint8_t *)old && xf[k].buf < (uint8_t *)(old + 1)) && "still in use"); memset(old, 0x5a, sizeof *old); }
            for (int d = 1; d < 4; d++) if (find((uint8_t)d, 0) && !find((uint8_t)d, 0)->stopping && !memcmp(find((uint8_t)d, 0)->setup, "\0\x09\0\0\0\0\0\0", 8)) { dv[d].conf++; done(find((uint8_t)d, 0), d == 2 ? USBP_STALL : 0, 0, 0); }
        }
        assert(M->ready == M->session && freed && M->port[0].connected && M->port[2].connected && !dv[1].open && !dv[2].open && !dv[3].open && !M->done_head && dv[3].conf >= used3);
        for (size_t i = 0; i < sizeof *old; i++) assert(((uint8_t *)old)[i] == 0x5a);
        uint32_t a = who(1, 0, 0); run(2); done(find(1, 0), 0, 18, 'n'); run(1); assert(is(a, USBP_OK) && M->data[0][0] == 'n');
    }
    /* all of them by their ports; while that goes on another Amiga reset; then it cannot be done, or has no end */
    can_reset = 15;
    for (int t = 0; t < 40; t++) {
        in(1, 1); in(2, 2); in(3, 3); run(3); resets = 0; busy = 0; session(!(M == mem[1])); run(t); if (t & 1) { session(!(M == mem[1])); } if (t % 3 == 0) { busy = 1; run(50); assert(M->ready != M->session || t > 20); busy = 0; }
        run(60); assert(M->ready == M->session && resets == 3 && nothing_left() && M->port[0].connected && M->port[1].connected && M->port[2].connected && !dv[1].open);
    }
    resets = 0; session(!(M == mem[1])); run(9); assert(!resets && M->ready == M->session && "nothing was sent to them");
    in(1, 1); run(3); late_port = 1; logs = 0; session(!(M == mem[1])); run(11900); assert(M->ready != M->session); run(200); assert(logs == 1 && find(1, 0) && !memcmp(find(1, 0)->setup, "\0\x09\0\0\0\0\0\0", 8)); done(find(1, 0), 0, 0, 0); run(2); assert(M->ready == M->session); late_port = 0;
    in(1, 1); run(3); slow_reset = 20000; session(!(M == mem[1])); run(12100); assert(M->ready == M->session && !M->port[0].connected); run(8000); assert(M->port[0].connected && M->ready == M->session); slow_reset = 5; can_reset = 2;
    in(1, 1); run(3); session(!(M == mem[1])); run(1); session(!(M == mem[1])); for (int i = 0; i < 1500; i++) { run(1); }        /* twice in a row; the devices answer nothing */
    assert(M->ready == M->session && nothing_left()); usbrelay_attach(&R, 0, 0); run(5); assert(!usbrelay_uses(&R, M)); usbrelay_unplug(&R, 1); usbrelay_plug(&R, 1, USBP_FULL, 1, 0); run(5); memset(M, 0x5a, sizeof *M); run(5); assert(M->ready == 0x5a5a5a5a);
}
static void full_rings(void)                      /* 64 open, and an Amiga that does not fetch its answers */
{
    set_up(); uint32_t first = next_id; for (int i = 0; i < 64; i++) in(1, i % 32); run(20); assert(M->req_tail == 64 && R.n == 64);
    for (int i = 0; i < 64; i++) { done(find(1, 0x81), 0, 64, 'x'); run(2); } assert(M->done_head == 64 && !R.n);
    for (int i = 0; i < 64; i++) ask((struct usbp_req){ .op = USBP_XFER, .port = 13 }); run(30); assert(M->done_head == 64); collect(); run(30); collect(); run(3); collect();
    for (uint32_t i = first; i < next_id; i++) assert(got[i].n == 1); assert(nothing_left());
}
static void anything(void)                        /* at random, for long: one answer each, nothing hangs */
{
    set_up(); srand(7); static uint32_t mine[64]; static uint8_t port[64]; int n = 0; uint32_t asked = 0;
    for (int t = 0; t < 400000; t++) {
        if (next_id > 99000) break;
        for (int i = 0; i < n; i++) if (!open_(mine[i])) { n--; mine[i] = mine[n]; port[i] = port[n]; i--; }
        if (n < 60 && rand() % 3 == 0) {
            const int p = 1 + rand() % 3, b = n % 32; uint32_t i, lim = rand() % 3 ? (uint32_t)(1 + rand() % 40) : 0;
            const uint32_t most = p == 3 ? 512 : 64;
            switch (rand() % 9) {
            case 0: case 1: i = ASK(.port = p, .ep = 0x81, .type = USBP_BULK, .maxpkt = most, .buffer = b, .length = most, .timeout_ms = lim); break;
            case 2: case 3: i = ASK(.port = p, .ep = 0x02, .type = USBP_BULK, .maxpkt = most, .buffer = b, .length = most, .timeout_ms = lim); break;
            case 4: i = ASK(.port = p, .ep = 0x83, .type = USBP_INTERRUPT, .maxpkt = 8, .interval = 4, .buffer = b, .length = 8, .timeout_ms = lim); break;
            case 5: i = rand() % 4 ? who(p, b, lim) : control(p, b, 0, 9, 1, 0, 0, lim); break;
            case 6: i = rand() % 4 ? who(p, b, lim) : control(p, b, 1, 11, 1, 0, 0, lim); break;
            case 7: i = rand() % 9 ? who(p, b, lim) : ask((struct usbp_req){ .op = USBP_FRESH, .port = p, .timeout_ms = lim }); break;
            default: i = who(p, b, lim);
            }
            mine[n] = i; port[n++] = (uint8_t)p; asked++;
        }
        if (n && rand() % 9 == 0 && heads - M->req_tail < 60) { const int i = rand() % n; cancel(mine[i], port[i]); }
        if (rand() % 500 == 0) { const uint8_t d = (uint8_t)(1 + rand() % 3); usbrelay_unplug(&R, d); dv[d].open = 0; dv[d].dirty = 0; for (int i = 0; i < 32; i++) if (xf[i].dev == d) xf[i].on = 0; usbrelay_plug(&R, d, d == 3 ? USBP_HIGH : USBP_FULL, d, 0); }
        linger = rand() % 4; tardy = rand() % 4; busy = rand() % 6 == 0; clear_sync = rand() % 2; clear_answer = rand() % 4 != 0; clear_says = 0;
        for (int i = 0; i < 32; i++) if (xf[i].on && !xf[i].stopping && !xf[i].paused && rand() % 5 == 0) {
            struct xf *x = &xf[i]; const int bad_ = rand() % 12; const int ctl = !x->ep, dirty = dv[x->dev].dirty; const uint32_t len = x->len;
            done(x, bad_ == 0 ? USBP_ERROR : bad_ == 1 ? USBP_STALL : 0, bad_ < 2 ? 0 : len, 'r'); assert(!(ctl && dirty && len) && "asked while the hub still had something");
        }
        assert(bulks() <= 4 + 3); round_();
    }
    busy = 0; clear_answer = 1; for (int t = 0; t < 20000 && R.n; t++) { for (int i = 0; i < 32; i++) if (xf[i].on && !xf[i].stopping && !xf[i].paused) done(&xf[i], 0, xf[i].len, 'r'); round_(); collect(); }
    run(2); collect(); assert(nothing_left() && asked > 50000 && clears > 1000); for (uint32_t i = 1000; i < next_id; i++) assert(got[i].n == 1);
}

int main(void)
{
    static const struct { const char *name; void (*f)(void); } t[] = {
        { "plain", plain }, { "bad requests", bad }, { "in order", in_order }, { "the hub forgets", hub_forgets }, { "a silent hub", hub_silent }, { "not yet stopped", not_yet },
        { "timeouts", timeouts }, { "still moving", still_moving }, { "channels", channels }, { "turns", turns }, { "settings", settings }, { "broken configuration", broken_conf }, { "unplugged", unplugged }, { "Amiga reset", amiga_reset },
        { "full rings", full_rings }, { "anything", anything } };
    int bad_ = 0;
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        int st; fflush(stdout); pid_t p = fork();
        if (!p) { alarm(60); t[i].f(); _exit(0); }
        if (p < 0 || waitpid(p, &st, 0) != p || st) { printf("FAILED: %s\n", t[i].name); bad_ = 1; }
    }
    if (!bad_) puts("the Amiga's USB requests: ok");
    return bad_;
}
