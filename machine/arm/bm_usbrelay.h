/* Pi4000: carries the Amiga's USB requests (bm_usbpass.h) to the devices in its
 * sockets. Checks, queues, timeouts, cancelling, unplugging, Amiga resets. Plain
 * C, no hardware: whoever includes it supplies the usbrelay_hw_ functions
 * (frf_usb_relay.c for the Pi 3, tests/test_usbrelay.c). One core only, but for
 * usbrelay_attach() and usbrelay_uses().
 *
 * - Nothing in the shared memory is believed; a request is copied, then checked.
 * - Every request but USBP_CANCEL gets exactly one completion, and only when
 *   nothing can write into its buffer any more.
 * - Requests for one endpoint run one after another, in their order.
 * - A slow device behind a fast hub: after a cancelled or failed control or bulk
 *   transfer the hub is told to forget it (CLEAR_TT_BUFFER) before the endpoint
 *   goes on. Without that the next control request got parts of the cancelled one
 *   for an answer, reported as good: 865 of 2148 on a Pi 3B, with it 0 of 2219.
 * - Bulk transfers have four places. Network and serial adapters always keep a
 *   read waiting; when more want to run, those that move nothing take turns.
 * - An Amiga reset resets the port of every device that was in use, as a real
 *   controller does. "Not configured" alone is not enough: a SanDisk Ultra cut
 *   off while it was read answered everything after that but gave no more data.
 *
 * SPDX-License-Identifier: MIT */
#ifndef BM_USBRELAY_H
#define BM_USBRELAY_H
#include <string.h>
#include "bm_usbpass.h"

#define USBRELAY_BULK      4          /* bulk transfers at a time: a waiting one keeps one of the controller's 8 channels */
#define USBRELAY_TURN_MS   4u         /* so long without a packet, then another one may have its place */
#define USBRELAY_CTL_MS    4500u      /* the longest control request: TinyUSB gives up after 5000 */
#define USBRELAY_CLEAR_MS  500u       /* for the hub to answer */
#define USBRELAY_RESET_MS  12000u     /* for a port to be reset and its device to answer: TinyUSB tries twice, this is long enough for one that says nothing */
#define USBRELAY_TAKE      8          /* requests taken in one round: the keyboard is on this core too */

/* The hardware. dev: the handle given to usbrelay_plug(). A tag comes back with
   usbrelay_done(), also from inside these functions. Starting something:
   1 it runs, 0 not now, -1 not at all. */
static uint32_t usbrelay_hw_now(void);                                  /* ms */
static int  usbrelay_hw_open(uint8_t dev, uint8_t ep, uint8_t type, uint16_t maxpkt, uint8_t interval);      /* 1 good */
static void usbrelay_hw_close(uint8_t dev, uint8_t ep);
static int  usbrelay_hw_data(uint8_t dev, uint8_t ep, void *buf, uint16_t len, uint32_t tag);
static int  usbrelay_hw_control(uint8_t dev, const uint8_t setup[8], void *buf, uint32_t tag);
static uint32_t usbrelay_hw_moved(uint8_t dev, uint8_t ep);             /* bytes moved so far; it runs, and is not a control request */
static int  usbrelay_hw_pause(uint8_t dev, uint8_t ep);                 /* a bulk transfer gives its channel back and loses nothing: 1 it has, 0 not yet (asked again), or it has ended */
static int  usbrelay_hw_resume(uint8_t dev, uint8_t ep);                /* it goes on */
static uint32_t usbrelay_hw_cancel(uint8_t dev, uint8_t ep);            /* bytes that had been moved */
static int  usbrelay_hw_stopped(uint8_t dev, uint8_t ep);               /* after a cancel: is the buffer ours again? */
static void usbrelay_hw_toggle(uint8_t dev, uint8_t ep);                /* its data starts with DATA0 again */
static int  usbrelay_hw_clear(uint8_t dev, uint8_t ep, uint8_t type, uint32_t tag);   /* CLEAR_TT_BUFFER; -1: not needed */
static void usbrelay_hw_clear_cancel(uint8_t dev);
static int  usbrelay_hw_reset(uint8_t dev);                             /* its port; nothing of the device runs. It goes and comes: usbrelay_unplug(), usbrelay_plug() */
static int  usbrelay_hw_resetting(void);                                /* asked in a later round: is that still going on? */
static void usbrelay_hw_irq(void);
static void usbrelay_hw_log(const char *what, uint32_t a, uint32_t b);

enum { USBR_FREE = 0, USBR_QUEUED, USBR_RUNNING,
       USBR_PAUSING, USBR_PAUSED,     /* is to make room for another one, has done so; goes on later */
       USBR_STOPPING,                 /* cancelled, the controller may still be at it */
       USBR_CLEAR, USBR_CLEARING,     /* the hub has to forget it; is being told */
       USBR_DONE };                   /* waits for room among the completions */
struct usbrelay_slot {
    uint8_t state, quiet, waits, clears;  /* quiet: no completion. waits: since is set */
    uint8_t ready;                        /* bulk: could run if there were a place */
    uint8_t dev;                          /* what it runs on, also when the port has another one by now */
    uint16_t gen;
    uint32_t status, actual, since, round;
    uint32_t moved, looked;               /* the most bytes seen so far; when that was looked at */
    uint32_t turn;                        /* bulk: running: the last packet, or when it got its place; else: waits for one since then */
    struct usbp_req q;
};
struct usbrelay_dev {                 /* a port */
    uint8_t dev, speed, socket, used; /* dev 0: empty. used: something was sent to it */
    uint32_t arrival, open;           /* open endpoints: bit number, + 16 for in */
    uint16_t maxpkt[32]; uint8_t type[32], itf[32];     /* itf: interface + 1, from the configuration the Amiga read */
};
struct usbrelay {
    struct usbp_shared *volatile want, *volatile cur;
    volatile uint32_t asked; uint32_t seen;             /* usbrelay_attach() was called; what of it was noticed */
    uint8_t phase, ringbad, full, slow;                 /* phase: 0 works, 1 ends the old session, 2 makes the devices fresh */
    uint8_t resetting; uint32_t todo;                   /* phase 2: a port is being reset; the ports still to do */
    uint32_t req_tail, done_head, changes, round, since, refused;
    int irq, n;
    uint8_t order[USBP_RING + USBP_PORTS];              /* the slots in use, oldest first */
    struct usbrelay_slot slot[USBP_RING + USBP_PORTS];  /* the last ones: our own */
    struct usbrelay_dev port[USBP_PORTS];
};
#define USBR_SLOTS ((int)(USBP_RING + USBP_PORTS))

static inline void usbrelay_barrier(void)
{
#ifdef __aarch64__
    __asm__ volatile("dmb sy" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}
#define USBR_RD(x)     (*(volatile uint32_t *)&(x))
#define USBR_WR(x, v)  (*(volatile uint32_t *)&(x) = (v))

static inline int usbr_bit(uint32_t ep) { return (int)((ep & 15u) | (ep & 0x80u ? 16u : 0u)); }
static inline uint32_t usbr_tag(const struct usbrelay *r, const struct usbrelay_slot *s) { return (uint32_t)s->gen << 8 | (uint32_t)(s - r->slot + 1); }
static inline struct usbrelay_dev *usbr_dev(struct usbrelay *r, const struct usbrelay_slot *s) { return &r->port[s->q.port - 1u]; }
static inline int usbr_open(const struct usbrelay_slot *s) { return s->state != USBR_FREE && s->state != USBR_DONE; }
static inline int usbr_begun(const struct usbrelay_slot *s) { return s->state == USBR_RUNNING || s->state == USBR_PAUSING || s->state == USBR_PAUSED; }

/* Requests that change what the device's endpoints are */
enum { USBR_PLAIN = 0, USBR_SETCONF, USBR_SETITF, USBR_UNHALT };
static inline int usbr_kind(const struct usbrelay_slot *s)
{
    const uint8_t *u = s->q.setup;
    if (s->q.type != USBP_CONTROL) return USBR_PLAIN;
    if (u[0] == 0x00 && u[1] == 9) return USBR_SETCONF;
    if (u[0] == 0x01 && u[1] == 11) return USBR_SETITF;
    if (u[0] == 0x02 && u[1] == 1 && !u[2] && !u[3]) return USBR_UNHALT;
    return USBR_PLAIN;
}
/* Does this set-up request concern that endpoint? An interface the Amiga never read about: all of them. */
static inline int usbr_concerns(const struct usbrelay_dev *d, const struct usbrelay_slot *s, uint32_t ep)
{
    const uint8_t itf = d->itf[usbr_bit(ep)];
    switch (usbr_kind(s)) {
    case USBR_SETCONF: return 1;
    case USBR_SETITF:  return !itf || itf == s->q.setup[4] + 1;
    case USBR_UNHALT:  return usbr_bit(s->q.setup[4]) == usbr_bit(ep);
    }
    return 0;
}

static inline struct usbrelay_slot *usbr_new(struct usbrelay *r, const struct usbp_req *q, int own)
{
    int i = own ? (int)USBP_RING : 0;
    const int end = own ? USBR_SLOTS : (int)USBP_RING;
    while (i < end && r->slot[i].state) i++;
    if (i == end) return 0;
    struct usbrelay_slot *s = &r->slot[i];
    const uint16_t gen = (uint16_t)(s->gen + 1u);
    memset(s, 0, sizeof *s);
    s->gen = gen; s->q = *q; s->quiet = (uint8_t)own; s->state = USBR_QUEUED;
    r->order[r->n++] = (uint8_t)i;
    return s;
}
static inline void usbr_end(struct usbrelay_slot *s, uint32_t status) { s->status = status; s->state = USBR_DONE; }

/* It no longer runs: what the hub kept of it goes first */
static inline void usbr_after(struct usbrelay *r, struct usbrelay_slot *s)
{
    s->state = USBR_DONE;
    if (s->status == USBP_GONE || s->q.type == USBP_INTERRUPT) return;
    s->clears = s->q.type == USBP_CONTROL ? 2 : 1;       /* control: both directions */
    s->state = USBR_CLEAR; s->since = usbrelay_hw_now(); s->round = r->round;
}
static inline void usbr_cancel(struct usbrelay *r, struct usbrelay_slot *s, uint32_t status)
{
    if (s->state == USBR_QUEUED) { usbr_end(s, status); return; }
    if (!usbr_begun(s)) return;                          /* on its way out already */
    s->status = status; s->state = USBR_STOPPING; s->round = r->round;
    s->actual = usbrelay_hw_cancel(s->dev, (uint8_t)s->q.ep);
    if (s->actual > s->q.length) s->actual = s->q.length;
    if (status == USBP_TIMEOUT && s->q.type != USBP_CONTROL && s->q.length && s->actual == s->q.length) s->status = USBP_OK;   /* in the last moment */
}

/* ---- the devices --------------------------------------------------------- */
static inline void usbr_publish(struct usbrelay *r, int p)
{
    struct usbp_shared *m = r->cur;
    const struct usbrelay_dev *d = &r->port[p];
    if (!m || r->phase) return;                          /* all of them when it is ready */
    USBR_WR(m->port[p].connected, 0); usbrelay_barrier();
    USBR_WR(m->port[p].speed, d->speed); USBR_WR(m->port[p].arrival, d->arrival); USBR_WR(m->port[p].socket, d->socket);
    usbrelay_barrier(); USBR_WR(m->port[p].connected, d->dev != 0);
    usbrelay_barrier(); USBR_WR(m->changes, ++r->changes);
    r->irq = 1;
}
/* A device is there. behind: not in the socket itself but behind a hub. The port, 0: no room */
static inline int usbrelay_plug(struct usbrelay *r, uint8_t dev, uint32_t speed, int socket, int behind)
{
    int p = socket - 1;
    if (behind || p < 0 || p > 3 || r->port[p].dev) for (p = 4; p < (int)USBP_PORTS && r->port[p].dev; p++) ;
    if (!dev || p == (int)USBP_PORTS) return 0;
    struct usbrelay_dev *d = &r->port[p];
    const uint32_t arrival = d->arrival + 1u;
    memset(d, 0, sizeof *d);
    d->dev = dev; d->speed = (uint8_t)speed; d->socket = (uint8_t)socket; d->arrival = arrival;
    usbr_publish(r, p);
    return p + 1;
}
/* It is about to go: called while its transfers can still be cancelled */
static inline void usbrelay_unplug(struct usbrelay *r, uint8_t dev)
{
    for (int p = 0; p < (int)USBP_PORTS; p++) {
        struct usbrelay_dev *d = &r->port[p];
        if (!dev || d->dev != dev) continue;
        for (int i = 0; i < r->n; i++) {
            struct usbrelay_slot *s = &r->slot[r->order[i]];
            if (!usbr_open(s) || s->q.port != (uint32_t)p + 1u) continue;
            usbr_cancel(r, s, USBP_GONE);
            if (s->state == USBR_CLEARING) usbrelay_hw_clear_cancel(dev);
            if (s->state == USBR_CLEARING || s->state == USBR_CLEAR) s->state = USBR_DONE;
            s->status = USBP_GONE;
        }
        d->dev = 0; d->open = 0;
        usbr_publish(r, p);
    }
}

/* ---- something has ended ------------------------------------------------- */
/* The interfaces of the endpoints, out of a configuration the Amiga just read */
static inline void usbr_learn(struct usbrelay_dev *d, const volatile uint8_t *c, uint32_t n)
{
    uint8_t itf = 0;
    if (n <= 9u) return;                                 /* only its head */
    for (int i = 0; i < 32; i++) d->itf[i] = 0;          /* no memset(): the kernel has no __memset_chk() */
    for (uint32_t i = 0; i + 2u <= n; ) {
        const uint8_t len = c[i], what = c[i + 1u];
        if (len < 2u || i + len > n) return;
        if (what == 4u && len >= 9u) itf = (uint8_t)(c[i + 2u] + 1u);
        if (what == 5u && len >= 7u) d->itf[usbr_bit(c[i + 2u])] = itf;
        i += len;
    }
}
static inline void usbrelay_done(struct usbrelay *r, uint32_t tag, uint32_t status, uint32_t actual)
{
    const uint32_t i = (tag & 255u) - 1u;
    if (i >= (uint32_t)USBR_SLOTS) return;
    struct usbrelay_slot *s = &r->slot[i];
    if (usbr_tag(r, s) != tag) return;                   /* from a request long gone */
    if (s->state == USBR_CLEARING) {
        if (status) r->refused++;
        s->clears--; s->state = USBR_CLEAR; s->since = usbrelay_hw_now(); s->round = r->round;
        return;
    }
    if (!usbr_begun(s)) return;                          /* cancelled: it does not count any more */
    struct usbrelay_dev *d = usbr_dev(r, s);
    if (actual > s->q.length) { actual = s->q.length; if (!status) status = USBP_OVERFLOW; }
    s->actual = actual; s->status = status;
    if (status == USBP_ERROR || status == USBP_OVERFLOW || status == USBP_TIMEOUT) { usbr_after(r, s); return; }
    if (!status && usbr_kind(s) == USBR_UNHALT && d->open >> usbr_bit(s->q.setup[4]) & 1u) usbrelay_hw_toggle(d->dev, s->q.setup[4]);
    if (!status && !s->quiet && s->q.setup[0] == 0x80 && s->q.setup[1] == 6 && s->q.setup[3] == 2 && s->q.type == USBP_CONTROL && r->cur)
        usbr_learn(d, r->cur->data[s->q.buffer], actual);
    s->state = USBR_DONE;
}

/* ---- one round ------------------------------------------------------------ */
static inline uint32_t usbr_check(const struct usbrelay *r, const struct usbp_req *q)
{
    if (!q->port || q->port > USBP_PORTS) return USBP_BADREQ;
    const struct usbrelay_dev *d = &r->port[q->port - 1u];
    if (!d->dev || d->arrival != q->arrival) return USBP_GONE;
    if (q->op == USBP_FRESH) return USBP_OK;
    if (q->op != USBP_XFER || q->length > USBP_BUF || (q->length && q->buffer >= USBP_BUFS)) return USBP_BADREQ;
    if (q->type == USBP_CONTROL) {
        if (q->ep || q->length > USBP_CTL || (uint32_t)(q->setup[6] | q->setup[7] << 8) != q->length) return USBP_BADREQ;
        return (q->setup[0] & 0x7fu) == 0 && q->setup[1] == 5 ? USBP_BADREQ : USBP_OK;      /* the address is the kernel's */
    }
    if (q->type != USBP_BULK && q->type != USBP_INTERRUPT) return USBP_BADREQ;
    if (q->ep & ~0x8fu || !(q->ep & 15u) || !q->maxpkt) return USBP_BADREQ;
    const uint32_t most = q->type == USBP_BULK ? (d->speed == USBP_HIGH ? 512u : d->speed == USBP_FULL ? 64u : 0u)
                                               : (d->speed == USBP_HIGH ? 1024u : d->speed == USBP_FULL ? 64u : 8u);
    if (q->maxpkt > most || q->length > q->maxpkt * USBP_PACKETS) return USBP_BADREQ;
    if (q->ep & 0x80u && !q->length) return USBP_BADREQ;
    if (q->type == USBP_INTERRUPT && (!q->interval || q->interval > (d->speed == USBP_HIGH ? 16u : 255u))) return USBP_BADREQ;
    return USBP_OK;
}
static inline void usbr_make_fresh(struct usbp_req *q)
{
    static const uint8_t unconfigure[8] = { 0, 9, 0, 0, 0, 0, 0, 0 };
    q->ep = q->length = q->buffer = 0; q->type = USBP_CONTROL;
    memcpy(q->setup, unconfigure, 8);
}
static inline void usbr_take(struct usbrelay *r)
{
    struct usbp_shared *m = r->cur;
    for (int k = 0; k < USBRELAY_TAKE; k++) {
        const uint32_t there = USBR_RD(m->req_head) - r->req_tail;
        if (!there) return;
        if (there > USBP_RING) {
            if (!r->ringbad) usbrelay_hw_log("the Amiga's request counter is wrong", r->req_tail, there);
            r->ringbad = 1; return;
        }
        usbrelay_barrier();
        struct usbp_req q; uint32_t w[16];
        for (int i = 0; i < 16; i++) w[i] = ((volatile uint32_t *)&m->req[r->req_tail % USBP_RING])[i];
        memcpy(&q, w, sizeof q);
        if (q.op == USBP_CANCEL) {
            for (int i = 0; i < r->n; i++) {
                struct usbrelay_slot *s = &r->slot[r->order[i]];
                if (usbr_open(s) && !s->quiet && s->q.id == q.id && s->q.port == q.port) { usbr_cancel(r, s, USBP_CANCELLED); break; }
            }
        } else {
            struct usbrelay_slot *s = usbr_new(r, &q, 0);
            if (!s) return;                              /* more than allowed: it waits in the ring */
            const uint32_t bad = usbr_check(r, &q);
            if (bad) usbr_end(s, bad);
            else if (q.op == USBP_FRESH) {
                int idle = !r->port[q.port - 1u].used;   /* nothing was ever sent to it, nor waits */
                for (int i = 0; i < r->n - 1; i++) if (usbr_open(&r->slot[r->order[i]]) && r->slot[r->order[i]].q.port == q.port) idle = 0;
                if (idle) usbr_end(s, USBP_OK); else usbr_make_fresh(&s->q);
            }
        }
        usbrelay_barrier();
        USBR_WR(m->req_tail, ++r->req_tail);
    }
}

/* May this one, at place i, start now? */
static inline int usbr_may(struct usbrelay *r, int i, int ctl)
{
    struct usbrelay_slot *s = &r->slot[r->order[i]];
    struct usbrelay_dev *d = usbr_dev(r, s);
    const int kind = usbr_kind(s);
    int wait = 0;
    for (int k = 0; k < i; k++) {
        struct usbrelay_slot *t = &r->slot[r->order[k]];
        if (!usbr_open(t) || t->q.port != s->q.port) continue;
        if (t->q.type == USBP_CONTROL && s->q.type == USBP_CONTROL) return 0;
        if (t->q.type == USBP_CONTROL) { if (usbr_concerns(d, t, s->q.ep)) return 0; continue; }
        if (s->q.type != USBP_CONTROL) { if (t->q.ep == s->q.ep) return 0; continue; }
        if ((kind == USBR_SETCONF || kind == USBR_SETITF) && usbr_concerns(d, s, t->q.ep)) {
            usbr_cancel(r, t, USBP_CANCELLED);           /* TinyUSB would end them too, but tell nobody */
            if (usbr_open(t)) wait = 1;
        }
    }
    if (wait) return 0;
    if (!s->waits) { s->waits = 1; s->since = s->turn = usbrelay_hw_now(); }      /* from here on only the bus is waited for */
    return s->q.type != USBP_CONTROL || !ctl;
}
static inline void usbr_start(struct usbrelay *r, struct usbrelay_slot *s)
{
    struct usbrelay_dev *d = usbr_dev(r, s);
    void *buf = s->q.length ? r->cur->data[s->q.buffer] : 0;
    const uint32_t tag = usbr_tag(r, s);
    const int b = usbr_bit(s->q.ep);
    int ok;
    if (s->q.type == USBP_CONTROL) {
        const int kind = usbr_kind(s);
        if (kind == USBR_SETCONF || kind == USBR_SETITF)
            for (uint32_t e = 1; e < 32; e++) {
                const uint32_t ep = (e & 15u) | (e & 16u ? 0x80u : 0u);
                if (d->open >> e & 1u && usbr_concerns(d, s, ep)) { usbrelay_hw_close(d->dev, (uint8_t)ep); d->open &= ~(1u << e); }
            }
    } else if (!(d->open >> b & 1u)) {
        if (!usbrelay_hw_open(d->dev, (uint8_t)s->q.ep, (uint8_t)s->q.type, (uint16_t)s->q.maxpkt, (uint8_t)(s->q.interval > 255u ? 255u : s->q.interval)))
        { usbrelay_hw_log("an endpoint cannot be opened; port, endpoint", s->q.port, s->q.ep); usbr_end(s, USBP_ERROR); return; }
        d->open |= 1u << b; d->maxpkt[b] = (uint16_t)s->q.maxpkt; d->type[b] = (uint8_t)s->q.type;
    } else if (d->maxpkt[b] != s->q.maxpkt || d->type[b] != s->q.type) { usbr_end(s, USBP_BADREQ); return; }     /* only a new setting changes that */
    d->used = 1; s->dev = d->dev;
    s->state = USBR_RUNNING;                             /* first: it may end in there */
    ok = s->q.type == USBP_CONTROL ? usbrelay_hw_control(d->dev, s->q.setup, buf, tag) : usbrelay_hw_data(d->dev, (uint8_t)s->q.ep, buf, (uint16_t)s->q.length, tag);
    if (s->state != USBR_RUNNING) return;
    if (ok < 0) usbr_end(s, USBP_ERROR);
    else if (!ok) s->state = USBR_QUEUED;
    else s->since = s->turn = usbrelay_hw_now();
}
/* While it is paused, since holds how much of its time limit was used: only the time in which its device is asked counts */
static inline void usbr_pause(struct usbrelay_slot *s)
{
    s->state = USBR_PAUSING;
    if (!usbrelay_hw_pause(s->dev, (uint8_t)s->q.ep)) return;
    s->state = USBR_PAUSED; s->turn = usbrelay_hw_now(); s->since = s->turn - s->since;
}
static inline void usbr_resume(struct usbrelay_slot *s)
{
    const uint32_t used = s->since, now = usbrelay_hw_now();
    s->state = USBR_RUNNING; s->since = now - used;
    const int ok = usbrelay_hw_resume(s->dev, (uint8_t)s->q.ep);
    if (s->state != USBR_RUNNING) return;
    if (ok > 0) s->turn = now;
    else if (!ok) { s->state = USBR_PAUSED; s->since = used; }
    else usbr_end(s, USBP_ERROR);
}
/* The places for bulk transfers: who waits longest is next. All taken: the ones without a packet for longest make room */
static inline void usbr_places(struct usbrelay *r)
{
    int taken = 0, leaving = 0, waiting;
    for (int i = 0; i < r->n; i++) {
        const struct usbrelay_slot *s = &r->slot[r->order[i]];
        if (s->q.type != USBP_BULK) continue;
        taken += s->state == USBR_RUNNING || s->state == USBR_STOPPING || s->state == USBR_PAUSING;
        leaving += s->state == USBR_PAUSING;
    }
    for (;;) {
        struct usbrelay_slot *next = 0;
        waiting = 0;
        for (int i = 0; i < r->n; i++) {
            struct usbrelay_slot *s = &r->slot[r->order[i]];
            if (!s->ready || (s->state != USBR_QUEUED && s->state != USBR_PAUSED)) continue;
            waiting++;
            if (!next || (int32_t)(s->turn - next->turn) < 0) next = s;
        }
        if (!next || taken >= USBRELAY_BULK) break;
        next->ready = 0;                                 /* once a round: there may be no channel */
        if (next->state == USBR_QUEUED) usbr_start(r, next); else usbr_resume(next);
        taken += next->state == USBR_RUNNING;
    }
    if (waiting && !r->full) { usbrelay_hw_log("more bulk transfers than places, they take turns; waiting, places", (uint32_t)waiting, USBRELAY_BULK); r->full = 1; }
    for (; leaving < waiting; leaving++) {
        struct usbrelay_slot *idle = 0;
        for (int i = 0; i < r->n; i++) {
            struct usbrelay_slot *s = &r->slot[r->order[i]];
            if (s->q.type != USBP_BULK || s->state != USBR_RUNNING || usbrelay_hw_now() - s->turn < USBRELAY_TURN_MS) continue;
            if (!idle || (int32_t)(s->turn - idle->turn) < 0) idle = s;
        }
        if (!idle) break;
        usbr_pause(idle);
    }
}
static inline void usbr_step(struct usbrelay *r, struct usbrelay_slot *s, int ctl)
{
    const uint32_t now = usbrelay_hw_now();
    uint32_t t = now - s->since;
    uint32_t most = s->q.timeout_ms;
    if (s->q.type == USBP_CONTROL && (!most || most > USBRELAY_CTL_MS)) most = USBRELAY_CTL_MS;
    switch (s->state) {
    case USBR_QUEUED:                                    /* control requests wait their turn: each of them ends in time */
        if (s->waits && most && t >= most && s->q.type != USBP_CONTROL) usbr_end(s, USBP_TIMEOUT);
        break;
    case USBR_RUNNING: case USBR_PAUSING:                /* the limit is for a device that says nothing: every packet starts it anew. Not for control requests, TinyUSB ends those anyway */
        if ((most || s->q.type == USBP_BULK) && s->q.type != USBP_CONTROL && s->looked != now) {
            const uint32_t moved = usbrelay_hw_moved(s->dev, (uint8_t)s->q.ep);
            s->looked = now;
            if (moved > s->moved) { s->moved = moved; s->since = s->turn = now; t = 0; }
        }
        if (most && t >= most) usbr_cancel(r, s, USBP_TIMEOUT);
        else if (s->state == USBR_PAUSING) usbr_pause(s);
        break;
    case USBR_STOPPING:                                  /* a round later: a completion may still have been in TinyUSB's queue */
        if (s->round != r->round && usbrelay_hw_stopped(s->dev, (uint8_t)s->q.ep)) usbr_after(r, s);
        break;
    case USBR_CLEAR:
        if (!s->clears) { s->state = USBR_DONE; break; }
        if (ctl || s->round == r->round) break;
        {   const uint8_t ep = s->q.type != USBP_CONTROL ? (uint8_t)s->q.ep : s->clears == 2 ? 0x00 : 0x80;
            s->state = USBR_CLEARING;
            const int ok = usbrelay_hw_clear(s->dev, ep, (uint8_t)s->q.type, usbr_tag(r, s));
            if (s->state != USBR_CLEARING) break;        /* it ended in there */
            if (ok > 0) s->since = now;
            else if (ok < 0) s->state = USBR_DONE;
            else {
                s->state = USBR_CLEAR;
                if (t >= 6000u) { usbrelay_hw_log("the hub cannot be told; port, endpoint", s->q.port, s->q.ep); r->refused++; s->state = USBR_DONE; }
            }
        }
        break;
    case USBR_CLEARING:
        if (t < USBRELAY_CLEAR_MS) break;
        s->clears--; s->state = USBR_CLEAR; s->since = now; s->round = r->round; r->refused++;
        usbrelay_hw_clear_cancel(s->dev);
        break;
    }
}
static inline int usbr_ctl_busy(const struct usbrelay *r)
{
    for (int i = 0; i < r->n; i++) {
        const struct usbrelay_slot *s = &r->slot[r->order[i]];
        if (s->state == USBR_CLEARING || (s->q.type == USBP_CONTROL && (s->state == USBR_RUNNING || s->state == USBR_STOPPING))) return 1;
    }
    return 0;
}
static inline void usbr_report(struct usbrelay *r)
{
    int n = 0;
    for (int i = 0; i < r->n; i++) {
        struct usbrelay_slot *s = &r->slot[r->order[i]];
        int keep = s->state != USBR_DONE;
        if (!keep && !s->quiet) {
            struct usbp_shared *m = r->cur;
            if ((uint32_t)(r->done_head - USBR_RD(m->done_tail)) >= USBP_RING) keep = 1;
            else {
                struct usbp_done *o = &m->done[r->done_head % USBP_RING];
                USBR_WR(o->id, s->q.id); USBR_WR(o->status, s->status); USBR_WR(o->actual, s->actual);
                usbrelay_barrier(); USBR_WR(m->done_head, ++r->done_head);
                r->irq = 1;
            }
        }
        if (keep) r->order[n++] = r->order[i]; else s->state = USBR_FREE;
    }
    r->n = n;
}
/* One port after the other: TinyUSB asks one device at a time. 1: nothing is left to do */
static inline int usbr_ports_fresh(struct usbrelay *r)
{
    const uint32_t t = usbrelay_hw_now() - r->since;
    if (r->resetting) {
        if (usbrelay_hw_resetting() && t < USBRELAY_RESET_MS) return 0;
        r->resetting = 0; r->since = usbrelay_hw_now();
        return 0;
    }
    for (uint32_t p = 0; p < USBP_PORTS; p++) {
        struct usbp_req q;
        if (!(r->todo >> p & 1u)) continue;
        if (r->port[p].dev && r->port[p].used) {         /* else it was unplugged meanwhile */
            const int ok = usbrelay_hw_reset(r->port[p].dev);
            if (!ok && t < USBRELAY_RESET_MS) return 0;
            if (ok > 0) { r->todo &= ~(1u << p); r->resetting = 1; r->since = usbrelay_hw_now(); return 0; }
            usbrelay_hw_log("Amiga reset: this port cannot be reset", p + 1u, (uint32_t)ok);
            memset(&q, 0, sizeof q); q.port = p + 1u; q.timeout_ms = 1000u;
            usbr_make_fresh(&q);                         /* the next best thing */
            (void)usbr_new(r, &q, 1);
        }
        r->todo &= ~(1u << p);
    }
    return 1;
}
/* After an Amiga reset: end everything, then every device as after plugging in, then the new memory */
static inline void usbr_session(struct usbrelay *r)
{
    struct usbp_shared *want = r->want;
    if (r->asked != r->seen) {
        r->seen = r->asked; usbrelay_barrier(); want = r->want;
        r->phase = 1; r->slow = 0; r->since = usbrelay_hw_now();
    }
    if (r->phase == 1) {
        for (int i = 0; i < r->n; i++) { struct usbrelay_slot *s = &r->slot[r->order[i]]; s->quiet = 1; usbr_cancel(r, s, USBP_CANCELLED); }
        usbr_report(r);
        if (r->n) {
            if (!r->slow && usbrelay_hw_now() - r->since > 3000u) { r->slow = 1; usbrelay_hw_log("Amiga reset: transfers do not end", (uint32_t)r->n, 0); }
            return;
        }
        r->cur = 0;                                      /* from here on the old memory is not touched */
        if (!want) return;
        usbrelay_barrier();
        r->cur = want; r->phase = 2;
        r->req_tail = r->done_head = r->changes = 0; r->ringbad = r->full = 0;
        for (uint32_t p = 0; p < USBP_PORTS; p++) if (r->port[p].dev && r->port[p].used) r->todo |= 1u << p;
        r->since = usbrelay_hw_now();
    }
    if (r->phase == 2 && !usbr_ports_fresh(r)) return;
    if (r->phase == 2 && !r->n) {
        for (uint32_t p = 0; p < USBP_PORTS; p++) { memset(r->port[p].itf, 0, 32); r->port[p].used = 0; }
        r->phase = 0;
        for (int p = 0; p < (int)USBP_PORTS; p++) usbr_publish(r, p);
        usbrelay_barrier(); USBR_WR(want->ready, USBR_RD(want->session));
    }
}

/* From the loop that serves USB, after the USB stack has emptied its queue. Never waits. */
static inline void usbrelay_service(struct usbrelay *r)
{
    r->round++;
    if (r->phase || r->asked != r->seen) usbr_session(r);
    if (!r->phase && r->cur) usbr_take(r);
    if (r->n) {
        for (int i = 0; i < r->n; i++) usbr_step(r, &r->slot[r->order[i]], usbr_ctl_busy(r));
        for (int i = 0; i < r->n; i++) {
            struct usbrelay_slot *s = &r->slot[r->order[i]];
            int clear = 0;
            s->ready = s->state == USBR_PAUSED;
            if (s->state != USBR_QUEUED) continue;
            for (int k = 0; k < r->n; k++) clear |= r->slot[r->order[k]].state == USBR_CLEAR;       /* the hub first */
            if (!usbr_may(r, i, usbr_ctl_busy(r) || clear)) continue;
            if (s->q.type == USBP_BULK) s->ready = 1; else usbr_start(r, s);
        }
        usbr_places(r);
        usbr_report(r);
    }
    if (r->irq && r->cur && !r->phase) { r->irq = 0; if (USBR_RD(r->cur->irq)) usbrelay_hw_irq(); }
}

/* Any core, at an Amiga reset: from now on this memory, zeroed before; 0: none.
   The old one is free when usbrelay_uses() says no. */
static inline void usbrelay_attach(struct usbrelay *r, struct usbp_shared *m, uint32_t session)
{
    if (m) {
        USBR_WR(m->version, USBP_VERSION); USBR_WR(m->session, session); USBR_WR(m->ready, 0);
        usbrelay_barrier(); USBR_WR(m->magic, USBP_MAGIC); usbrelay_barrier();
    }
    r->want = m; usbrelay_barrier();
    r->asked++; usbrelay_barrier();
}
static inline int usbrelay_uses(const struct usbrelay *r, const struct usbp_shared *m) { return m && (r->cur == m || r->want == m); }

#endif
