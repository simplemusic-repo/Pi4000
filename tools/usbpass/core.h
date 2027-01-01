/* core.h - pi4000usb.device: what happens to a request of the USB stack. The
 * hub's are answered here (vhub.h), those for a device go through the shared
 * memory to the kernel (bm_usbpass.h) and come back as completions.
 *
 * Plain C: the driver and tests/test_usb_core.c include it. Before that they
 * have struct UsbIO (it begins with a struct Node), struct Node and struct List,
 * AddTail(), Remove(), and:
 *   core_reply(io, error)   it is done
 *   core_slow(io)           it is not done when BeginIO() returns
 *   core_barrier()          memory: what is before it is seen before what follows
 *   core_blocks()           if it knows a faster one than the one below
 * All of it runs under Disable(), but for core_copy(): up to 16 KB are copied by a
 * task, between core_work() and core_worked().
 *
 * A bulk or interrupt transfer goes to the kernel in pieces, one after the
 * other, and has one place for all of them. Only one runs per endpoint: the
 * next one must not get between its pieces.
 *
 * SPDX-License-Identifier: MIT */
#ifndef USBCORE_H
#define USBCORE_H
#include "vhub.h"

#define CORE_FRESH_MS 1000u           /* for a device to go back to its fresh state */

#define CORE_SHORT    1000
#define CORE_SMALL    512u            /* up to here the copy is made at once */
#define CORE_DATA_MAX (USBP_BUFS - 4u)      /* the rest is for control requests: a device may keep a transfer waiting for ever */

enum { CORE_FREE = 0, CORE_XFER, CORE_RESET, CORE_DATA };
enum { CORE_SENT = 0, CORE_FILL, CORE_EMPTY };        /* CORE_DATA: at the kernel; to be copied into the buffer, out of it */
struct core_slot {                    /* a request the kernel has; its place is the buffer it uses */
    struct UsbIO *io;                 /* 0: nobody waits for it any more */
    uint32_t id;
    uint8_t what, port, resets;
    uint8_t cancel;                   /* 1: to be cancelled, 2: the kernel was told */
    uint8_t work, copying, last;      /* CORE_FILL ...; the task is at it; the empty packet at the end was sent */
    uint32_t arrival, n;              /* CORE_DATA: the device it began with; this piece */
    uint32_t maxpkt;                  /* CORE_DATA: bytes in a packet, as they really are */
    int error;                        /* what this piece ended with; CORE_SHORT: good, and nothing follows */
};
struct core {
    volatile struct usbp_shared *m;
    uint32_t seen, state, count;      /* m->changes; US_...; makes ids unique */
    struct List changes;              /* the stack's requests for "a port has changed" */
    struct List later;                /* no room yet, in their order */
    struct List data;                 /* bulk and interrupt transfers that have no place yet */
    struct List ending;               /* CMD_FLUSH, a bus reset: done when what they cancelled has ended */
    struct vhub hub;
    struct core_slot slot[USBP_BUFS];
};

static void core_list(struct List *l) { l->lh_Head = (struct Node *)&l->lh_Tail; l->lh_Tail = 0; l->lh_TailPred = (struct Node *)&l->lh_Head; }
static struct UsbIO *core_first(struct List *l) { struct Node *n = l->lh_Head; return n->ln_Succ ? (struct UsbIO *)n : 0; }

static int core_works(const struct core *c) { return c->m->ready == c->m->session; }

/* The ends of the copy that are the stack's may have any address */
static void core_copy_out(volatile uint8_t *to, const uint8_t *from, uint32_t n)
{
    uint32_t i = 0, w;
    for (; i + 4 <= n; i += 4) { __builtin_memcpy(&w, from + i, 4); *(volatile uint32_t *)(to + i) = w; }
    for (; i < n; i++) to[i] = from[i];
}
/* The shared memory is not cached: every read goes all the way, so as few and as
 * large ones as possible. from is at a multiple of 16, as the buffers are. */
#ifndef core_blocks                   /* (to, from, n): n a multiple of CORE_BLOCK, to has any address */
#define CORE_BLOCK 64u
static void core_blocks(uint8_t *to, const volatile uint8_t *from, uint32_t n)
{
    for (uint32_t i = 0, w; i < n; i += 4) { w = *(const volatile uint32_t *)(from + i); __builtin_memcpy(to + i, &w, 4); }
}
#endif
static void core_copy_in(uint8_t *to, const volatile uint8_t *from, uint32_t n)
{
    uint32_t i = n & ~(CORE_BLOCK - 1u), w;
    if (i) core_blocks(to, from, i);
    for (; i + 4 <= n; i += 4) { w = *(const volatile uint32_t *)(from + i); __builtin_memcpy(to + i, &w, 4); }
    for (; i < n; i++) to[i] = from[i];
}

/* ---- to the kernel ------------------------------------------------------- */

static int core_room(const struct core *c) { return c->m->req_head - c->m->req_tail < USBP_RING; }
static void core_put(struct core *c, const struct usbp_req *q)
{
    const uint32_t head = c->m->req_head;
    const uint32_t *from = (const uint32_t *)q;
    volatile uint32_t *to = (volatile uint32_t *)&c->m->req[head % USBP_RING];
    for (int i = 0; i < 16; i++) to[i] = from[i];
    core_barrier();
    c->m->req_head = head + 1;
}
/* Sends q; its id and buffer are set here. 0: no room */
static struct core_slot *core_send(struct core *c, struct usbp_req *q, const uint8_t *data)
{
    uint32_t i = 0;
    while (i < USBP_BUFS && c->slot[i].what) i++;
    if (i == USBP_BUFS || !core_room(c) || !core_works(c)) return 0;
    struct core_slot *s = &c->slot[i];
    s->id = q->id = ++c->count << 8 | i;
    s->port = (uint8_t)q->port; s->cancel = 0; s->io = 0;
    s->what = q->op == USBP_FRESH ? CORE_RESET : CORE_XFER;
    q->buffer = i;
    if (data) core_copy_out(c->m->data[i], data, q->length);
    core_put(c, q);
    return s;
}
static void core_clear(struct usbp_req *q) { uint32_t *w = (uint32_t *)q; for (int i = 0; i < 16; i++) w[i] = 0; }

/* A control request to a device. 1: sent or answered, 0: no room now */
static int core_start(struct core *c, struct UsbIO *io)
{
    const uint8_t *u = io->setup;
    const uint32_t want = u[6] | (uint32_t)u[7] << 8, port = vhub_find(&c->hub, io->address);
    const int in = u[0] & 0x80;
    struct usbp_req q;
    struct core_slot *s;
    if (!port) { core_reply(io, UE_GONE); return 1; }
    if (u[0] == 0 && u[1] == 5) { core_reply(io, vhub_set_address(&c->hub, port, u[2] | (uint32_t)u[3] << 8) ? UE_STALL : 0); return 1; }
    if (want > USBP_CTL || (!in && want > io->length)) { core_reply(io, UE_BADPARAMS); return 1; }
    core_clear(&q);
    q.op = USBP_XFER; q.type = USBP_CONTROL;
    q.port = port; q.arrival = c->hub.port[port - 1].shown;
    q.length = want;
    q.timeout_ms = io->flags & UF_NAKTIMEOUT ? io->naktimeout : 0;
    for (int i = 0; i < 8; i++) q.setup[i] = u[i];
    if (!(s = core_send(c, &q, !in && want ? io->data : 0))) return 0;
    s->io = io;
    return 1;
}

/* ---- bulk and interrupt -------------------------------------------------- */

static void core_data_end(struct core_slot *s, int error)
{
    struct UsbIO *io = s->io;
    s->io = 0; s->what = CORE_FREE; s->work = CORE_SENT;
    core_reply(io, error);
}
/* The piece is in the buffer, or there is nothing to put there */
static void core_data_send(struct core *c, uint32_t i)
{
    struct core_slot *s = &c->slot[i];
    const struct UsbIO *io = s->io;
    const int in = io->dir == UD_IN;
    struct usbp_req q;
    if (vhub_find(&c->hub, io->address) != s->port) { core_data_end(s, UE_GONE); return; }     /* the port was reset; another device: the kernel knows by arrival */
    core_clear(&q);
    q.op = USBP_XFER; q.type = io->req.io_Command == UH_INT ? USBP_INTERRUPT : USBP_BULK;
    q.port = s->port; q.arrival = s->arrival;
    q.ep = (io->endpoint & 15u) | (in ? 0x80u : 0u);
    q.maxpkt = s->maxpkt; q.length = s->n; q.buffer = i;
    q.timeout_ms = io->flags & UF_NAKTIMEOUT ? io->naktimeout : 0;
    if (q.type == USBP_INTERRUPT) {   /* a time here, there as in the descriptor: for a fast device its power of 2 */
        uint32_t t = io->interval ? io->interval : 1u;
        if (c->hub.port[s->port - 1u].speed == USBP_HIGH) { uint32_t e = 1; while (e < 16u && t >> e) e++; t = e; }
        q.interval = t > 255u ? 255u : t;
    }
    s->id = q.id = ++c->count << 8 | i;
    s->work = CORE_SENT;
    core_put(c, &q);
}
/* The next piece, or the end */
static void core_data_next(struct core *c, uint32_t i)
{
    struct core_slot *s = &c->slot[i];
    struct UsbIO *io = s->io;
    const uint32_t left = io->length - io->actual, whole = s->maxpkt * USBP_PACKETS < USBP_BUF ? s->maxpkt * USBP_PACKETS : USBP_BUF - USBP_BUF % s->maxpkt;
    if (s->error) { core_data_end(s, s->error == CORE_SHORT ? 0 : s->error); return; }
    if (!left && (io->dir == UD_IN || s->last || (io->length && (io->flags & UF_NOSHORTPKT || io->length % s->maxpkt)))) { core_data_end(s, 0); return; }
    if (s->cancel) { core_data_end(s, IOERR_ABORTED); return; }
    s->n = left < whole ? left : whole;
    s->last = !left;                  /* that one is empty: it tells the device that this was all */
    s->work = CORE_FILL;              /* sent by core_service() */
}
/* A copy is made, by whomever. Its result counts even if it has been cancelled meanwhile. */
static void core_copied(struct core *c, uint32_t i)
{
    struct core_slot *s = &c->slot[i];
    if (s->work == CORE_EMPTY) { s->io->actual += s->n; core_data_next(c, i); }
    else if (s->cancel) core_data_end(s, IOERR_ABORTED);
    else core_data_send(c, i);
}
/* For the task: something to copy, and there is room to send it. The place, -1: nothing */
static int core_work(struct core *c)
{
    for (uint32_t i = 0; i < CORE_DATA_MAX; i++) {
        struct core_slot *s = &c->slot[i];
        if (!s->work || s->copying || (s->work == CORE_FILL && !core_room(c))) continue;
        s->copying = 1;
        return (int)i;
    }
    return -1;
}
static int core_waits(const struct core *c)
{
    for (uint32_t i = 0; i < CORE_DATA_MAX; i++) if (c->slot[i].work && !c->slot[i].copying) return 1;
    return 0;
}
/* Not under Disable(): the place and its request are the task's now */
static void core_copy(struct core *c, int i)
{
    const struct core_slot *s = &c->slot[i];
    uint8_t *data = s->io->data + s->io->actual;
    if (s->work == CORE_EMPTY) core_copy_in(data, c->m->data[i], s->n);
    else if (s->io->dir != UD_IN) core_copy_out(c->m->data[i], data, s->n);
}
static int core_service(struct core *c);
static void core_worked(struct core *c, int i)
{
    c->slot[i].copying = 0;
    if (core_room(c) || c->slot[i].work == CORE_EMPTY || c->slot[i].cancel) core_copied(c, (uint32_t)i);      /* no room: it is copied again */
    core_service(c);
}
/* Gives it a place, if there is one and its endpoint has none */
static void core_data_start(struct core *c, struct UsbIO *io)
{
    const uint32_t port = vhub_find(&c->hub, io->address);
    uint32_t i, at = CORE_DATA_MAX;
    if (!port) { Remove((struct Node *)io); core_reply(io, UE_GONE); return; }
    for (i = 0; i < CORE_DATA_MAX; i++) {
        const struct UsbIO *o = c->slot[i].io;
        if (!c->slot[i].what) { if (at == CORE_DATA_MAX) at = i; }
        else if (c->slot[i].what == CORE_DATA && o && o->address == io->address && (o->endpoint & 15) == (io->endpoint & 15) && o->dir == io->dir) return;
    }
    if (at == CORE_DATA_MAX) return;
    struct core_slot *s = &c->slot[at];
    Remove((struct Node *)io);
    s->what = CORE_DATA; s->io = io; s->port = (uint8_t)port; s->arrival = c->hub.port[port - 1].shown;
    s->cancel = s->copying = s->last = 0; s->error = 0;
    s->maxpkt = io->maxpkt;           /* some full-speed devices say 512, as if they were fast; TinyUSB has the same exception */
    if (io->req.io_Command != UH_INT && s->maxpkt > 64u && c->hub.port[port - 1].speed == USBP_FULL) s->maxpkt = 64;
    core_data_next(c, at);
}
static void core_data(struct core *c)
{
    for (uint32_t i = 0; i < CORE_DATA_MAX; i++) {     /* small ones at once; reading needs no copy before */
        struct core_slot *s = &c->slot[i];
        if (s->work == CORE_EMPTY && s->n <= CORE_SMALL) { core_copy(c, (int)i); core_copied(c, i); }
    }
    for (struct Node *n = c->data.lh_Head, *next; (next = n->ln_Succ); n = next) core_data_start(c, (struct UsbIO *)n);      /* in their order */
    for (uint32_t i = 0; i < CORE_DATA_MAX; i++) {
        struct core_slot *s = &c->slot[i];
        if (s->work != CORE_FILL || s->copying) continue;
        if ((s->io->dir == UD_IN || s->n <= CORE_SMALL) && core_room(c)) { core_copy(c, (int)i); core_copied(c, i); }
    }
}

/* ---- from the kernel ----------------------------------------------------- */

static int core_error(uint32_t status)
{
    switch (status) {
    case USBP_OK: return 0;
    case USBP_STALL: return UE_STALL;
    case USBP_OVERFLOW: return UE_OVERFLOW;
    case USBP_TIMEOUT: return UE_NAKTIMEOUT;
    case USBP_CANCELLED: return IOERR_ABORTED;
    case USBP_GONE: return UE_GONE;
    case USBP_BADREQ: return UE_BADPARAMS;
    }
    return UE_CRC;
}
static void core_done(struct core *c, uint32_t id, uint32_t status, uint32_t actual)
{
    const uint32_t i = id & 255;
    struct core_slot *s = &c->slot[i];
    if (i >= USBP_BUFS || !s->what || s->id != id) return;
    if (s->what == CORE_RESET) {      /* one that refuses has answered */
        if (status != USBP_GONE) vhub_reset_done(&c->hub, s->port, s->resets, status == USBP_OK || status == USBP_STALL);
    } else if (s->what == CORE_DATA && s->io) {
        s->error = core_error(status);
        if (!s->error && actual < s->n) s->error = s->io->dir != UD_IN ? UE_HOST : s->io->flags & UF_ALLOWRUNT ? CORE_SHORT : UE_RUNT;
        s->n = actual;
        if (s->io->dir == UD_IN) { s->work = CORE_EMPTY; return; }
        s->io->actual += actual;
        core_data_next(c, i);
        return;
    } else if (s->io) {
        struct UsbIO *io = s->io;
        int error = core_error(status);
        if (actual > io->length) { actual = io->length; if (!error) error = UE_OVERFLOW; }
        if (io->setup[0] & 0x80) {
            core_copy_in(io->data, c->m->data[i], actual);
            if (!error && actual < io->length && !(io->flags & UF_ALLOWRUNT)) error = UE_RUNT;
        }
        io->actual = actual;
        s->io = 0;
        core_reply(io, error);
    }
    s->what = CORE_FREE;
}

/* The hub's changes go to the first one that waits */
static void core_tell(struct core *c)
{
    struct UsbIO *io = core_first(&c->changes);
    uint8_t b[2] = { 0, 0 };
    uint32_t n;
    if (!io || c->state != US_OPERATIONAL || !(n = (uint32_t)vhub_changes(&c->hub, b, 2))) return;
    if (n > io->length) n = io->length;
    for (uint32_t i = 0; i < n; i++) io->data[i] = b[i];
    io->actual = n;
    Remove((struct Node *)io);
    core_reply(io, n < io->length && !(io->flags & UF_ALLOWRUNT) ? UE_RUNT : 0);
}

/* After every request, and from the interrupt: whatever can go on. 1: the ports have changed */
static int core_service(struct core *c)
{
    volatile struct usbp_shared *m = c->m;
    struct UsbIO *io;
    uint32_t now;
    int left = 0, changed = 0;
    if (!core_works(c)) return 0;     /* it still ends what was before the reset */
    while (m->done_tail != m->done_head) {
        const volatile struct usbp_done *d = &m->done[m->done_tail % USBP_RING];
        core_barrier();
        const uint32_t id = d->id, status = d->status, actual = d->actual;
        core_done(c, id, status, actual);
        core_barrier();
        m->done_tail = m->done_tail + 1;
    }
    now = m->changes;
    if (now != c->seen) {
        core_barrier();               /* first "changes", then the ports */
        c->seen = now; changed = 1;
        vhub_sync(&c->hub, m->port);
    }
    for (uint32_t i = 0; i < USBP_BUFS; i++) {
        struct core_slot *s = &c->slot[i];
        if (s->cancel == 1 && s->what && core_room(c)) {
            struct usbp_req q;
            core_clear(&q);
            q.op = USBP_CANCEL; q.id = s->id; q.port = s->port;
            core_put(c, &q);
            s->cancel = 2;
        }
        left |= s->what != CORE_RESET && s->io && s->cancel;
    }
    for (uint32_t i = 0; i < USBP_PORTS && c->hub.fresh; i++) {
        struct vhub_port *p = &c->hub.port[i];
        if (!(c->hub.fresh >> i & 1)) continue;
        if (p->shown && p->status & VHUB_RESET) {
            struct usbp_req q;
            struct core_slot *s;
            core_clear(&q);
            q.op = USBP_FRESH; q.port = i + 1; q.arrival = p->shown; q.timeout_ms = CORE_FRESH_MS;
            if (!(s = core_send(c, &q, 0))) break;
            s->resets = p->resets;
        }
        c->hub.fresh &= (uint16_t)~(1u << i);
    }
    while ((io = core_first(&c->later))) {
        Remove((struct Node *)io);
        if (core_start(c, io)) continue;
        AddHead(&c->later, (struct Node *)io);
        for (struct Node *n = c->later.lh_Head, *next; (next = n->ln_Succ); n = next) {     /* not for the next device with this address */
            io = (struct UsbIO *)n;
            if (!vhub_find(&c->hub, io->address)) { Remove(n); core_reply(io, UE_GONE); }
        }
        break;
    }
    core_data(c);
    core_tell(c);
    while (!left && (io = core_first(&c->ending))) { Remove((struct Node *)io); core_reply(io, 0); }
    return changed;
}

/* ---- from the stack ------------------------------------------------------ */

static void core_control(struct core *c, struct UsbIO *io)
{
    io->actual = 0;
    if (c->state != US_OPERATIONAL) { core_reply(io, UE_OFFLINE); return; }
    if (vhub_is(&c->hub, io->address)) {
        const int n = vhub_control(&c->hub, io->setup, io->data, io->length);
        if (n > 0) io->actual = (uint32_t)n;
        core_reply(io, n < 0 ? UE_STALL : io->setup[0] & 0x80 && (uint32_t)n < io->length && !(io->flags & UF_ALLOWRUNT) ? UE_RUNT : 0);
    } else {
        core_slow(io);
        AddTail(&c->later, (struct Node *)io);
    }
    core_service(c);                  /* sends it, and what the hub was told to do */
}

/* Bulk and interrupt. The hub's one endpoint is answered at once, or when something changes. */
static void core_transfer(struct core *c, struct UsbIO *io)
{
    io->actual = 0;
    if (c->state != US_OPERATIONAL) core_reply(io, UE_OFFLINE);
    else if (!vhub_is(&c->hub, io->address)) {
        if (!(io->endpoint & 15) || !io->maxpkt || io->maxpkt > 1024 || (io->dir != UD_IN && io->dir != UD_OUT) || (io->dir == UD_IN && !io->length)) { core_reply(io, UE_BADPARAMS); return; }
        core_slow(io);
        AddTail(&c->data, (struct Node *)io);
        core_service(c);
    }
    else if ((io->endpoint & 15) != 1 || io->dir != UD_IN || !c->hub.configured) core_reply(io, UE_STALL);
    else { core_slow(io); AddTail(&c->changes, (struct Node *)io); core_tell(c); }
}

static void core_cancel(struct core_slot *s)
{
    if (!s->cancel) s->cancel = 1;
    if (s->work == CORE_FILL && !s->copying) core_data_end(s, IOERR_ABORTED);
}
/* 0: it ends, now or soon. -1: it is not here */
static int core_abort(struct core *c, struct UsbIO *io)
{
    struct List *const lists[3] = { &c->changes, &c->later, &c->data };
    for (int l = 0; l < 3; l++)
        for (struct Node *n = lists[l]->lh_Head; n->ln_Succ; n = n->ln_Succ)
            if (n == (struct Node *)io) { Remove(n); core_reply(io, IOERR_ABORTED); return 0; }
    for (uint32_t i = 0; i < USBP_BUFS; i++)
        if (c->slot[i].what && c->slot[i].io == io) {
            core_cancel(&c->slot[i]);
            core_service(c);
            return 0;
        }
    return -1;
}
static void core_abort_all(struct core *c)
{
    struct UsbIO *io;
    while ((io = core_first(&c->changes)) || (io = core_first(&c->later)) || (io = core_first(&c->data))) { Remove((struct Node *)io); core_reply(io, IOERR_ABORTED); }
    for (uint32_t i = 0; i < USBP_BUFS; i++) if (c->slot[i].what == CORE_XFER || (c->slot[i].what == CORE_DATA && c->slot[i].io)) core_cancel(&c->slot[i]);
}
/* CMD_FLUSH, and with bus: a bus reset */
static void core_flush(struct core *c, struct UsbIO *io, int bus)
{
    core_abort_all(c);
    if (bus) { vhub_reset(&c->hub); c->state = US_OPERATIONAL; }
    core_slow(io);
    AddTail(&c->ending, (struct Node *)io);
    core_service(c);
}

/* c is zero the first time. Later there may still be requests of the last one who had it open. */
static void core_open(struct core *c, volatile struct usbp_shared *m)
{
    if (!c->m) { core_list(&c->changes); core_list(&c->later); core_list(&c->data); core_list(&c->ending); }
    c->m = m;
    for (uint32_t i = 0; i < sizeof c->hub; i++) ((uint8_t *)&c->hub)[i] = 0;
    for (uint32_t i = 0; i < USBP_BUFS; i++) if (c->slot[i].what) c->slot[i].what = CORE_XFER;      /* the hub does not remember its resets */
    c->state = US_OPERATIONAL;
    c->seen = ~m->changes;
}
/* The task has ended before */
static void core_close(struct core *c)
{
    struct UsbIO *io;
    core_abort_all(c);
    for (uint32_t i = 0; i < USBP_BUFS; i++) {
        struct core_slot *s = &c->slot[i];
        if (s->work) core_data_end(s, IOERR_ABORTED);      /* read, not copied yet: the kernel is done with it */
        else if (s->io) { io = s->io; s->io = 0; core_reply(io, IOERR_ABORTED); }
    }
    while ((io = core_first(&c->ending))) { Remove((struct Node *)io); core_reply(io, 0); }
    core_service(c);
}
/* Has the kernel still got something of ours? Then this memory has to stay. */
static int core_busy(struct core *c)
{
    if (!c->m) return 0;
    core_service(c);
    for (uint32_t i = 0; i < USBP_BUFS; i++) if (c->slot[i].what) return 1;
    return 0;
}

#endif
