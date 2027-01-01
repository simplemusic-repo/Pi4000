/* The Amiga's USB sockets on a Pi 3 (frf_usb_own.c): the real TinyUSB host
 * stack with its hub, keyboard and stick drivers, on a made-up controller with
 * made-up hubs and devices. What is in the Amiga's sockets must hear no more
 * than its address and "who are you"; the hub must go on telling what comes
 * and goes. Then the Amiga's requests to them (frf_usb_relay.c), with a hub on
 * the board that keeps the rest of a cancelled request until it is told to
 * forget it. Nothing here is the controller of a real Pi.
 * SPDX-License-Identifier: MIT */
#include "tusb.h"
#include "host/hcd.h"
#include "host/usbh_pvt.h"
#include "frf_usb_own.h"
#include "frf_usb_relay.h"
#include "bm_usbpass.h"
#include "bm_usbown.h"
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---- Pi4000 around it ---------------------------------------------------- */
volatile uint32_t bm_usb_own_want;
static char logged[16384]; static size_t nlog;
void kprintf(const char *f, ...)
{ va_list a; if (nlog > sizeof logged / 2) nlog = 0; va_start(a, f); nlog += (size_t)vsnprintf(logged + nlog, sizeof logged - nlog, f, a); va_end(a); assert(nlog < sizeof logged); }
void frf_tinyusb_enum_observe(uint32_t s, uint32_t r) { (void)s; (void)r; }
void frf_pi3_trace_control_length(uint16_t w, uint16_t c) { (void)w; (void)c; }
void tu_hwfifo_write(volatile void *f, const uint8_t *s, uint16_t n, const tu_hwfifo_access_t *m) { (void)f; (void)s; (void)n; (void)m; }
void tu_hwfifo_read(const volatile void *f, uint8_t *d, uint16_t n, const tu_hwfifo_access_t *m) { (void)f; (void)d; (void)n; (void)m; }
static int irqs; void aga_virtual_cia_irq(uint16_t b, int a) { assert(b == 8 && a); irqs++; }
uint32_t frf_hcd_cancelled; uint16_t frf_hcd_babble;
static uint32_t ms;
uint32_t tusb_time_millis_api(void) { return ms; }

/* ---- devices and hubs ---------------------------------------------------- */
enum kind { SERIAL, KEYBOARD, WEBCAM, HUB };      /* webcam: a configuration of 1500 bytes */
struct dev {
    enum kind kind; uint16_t pid;
    struct dev *hub; int port;                    /* where it is plugged in */
    int live, addr, config, asked;                /* after a reset; asked: requests but the two everybody gets */
    struct dev *in[9]; uint16_t status[9], change[9];
    uint8_t *poll; uint8_t polled;                /* the hub's waiting status request */
    int mute, dirty;                              /* does not answer; the hub on the board has a rest of a cancelled request to it, a bit for each direction */
    int resets, stuck;                            /* of its port; was cut off in the middle and does nothing more until the next one: a SanDisk Ultra */
};
static struct dev pool[24]; static int npool;
static struct dev *board;                         /* the hub on the board */
static int mtt;                                   /* it has a translator for every port */
static struct { int ep, type, port, wanted; struct dev *d; } told[64]; static int ntold;     /* CLEAR_TT_BUFFER */
static struct dev *make(enum kind k) { struct dev *d = &pool[npool++]; assert(npool <= 24); d->kind = k; d->pid = (uint16_t)(0x6000 + npool); return d; }
static void plug(struct dev *hub, int port, struct dev *d)
{ assert(!hub->in[port]); d->hub = hub; d->port = port; d->live = d->addr = d->config = 0; hub->in[port] = d; hub->status[port] |= 1; hub->change[port] |= 1; }
static void dead(struct dev *d) { d->live = d->addr = d->config = 0; d->poll = 0; for (int p = 1; p < 9; p++) { d->status[p] = d->change[p] = 0; if (d->in[p]) dead(d->in[p]); } }
static void pull(struct dev *d)
{ struct dev *h = d->hub; int p = d->port; dead(d); h->in[p] = 0; h->status[p] &= (uint16_t)~3u; h->change[p] |= 1; d->hub = 0; }
static struct dev *at(int addr)
{ struct dev *r = 0; for (int i = 0; i < npool; i++) if (pool[i].live && pool[i].addr == addr) { assert(!r); r = &pool[i]; } return r; }

static int answer(struct dev *d, const uint8_t s[8], uint8_t *out)    /* the data of a request; -1: stall */
{
    const int req = s[1], val = s[2] | s[3] << 8, idx = s[4] | s[5] << 8;
    static uint8_t c[1500];
    if (d->kind == HUB && s[0] == 0xa0 && req == 6) { const uint8_t h[9] = { 9, 0x29, 8, 0, 0, 1, 0, 0, 0xff }; memcpy(out, h, 9); return 9; }
    if (d->kind == HUB && s[0] == 0xa3 && req == 0)
    { assert(idx >= 1 && idx <= 8); out[0] = (uint8_t)d->status[idx]; out[1] = (uint8_t)(d->status[idx] >> 8); out[2] = (uint8_t)d->change[idx]; out[3] = 0; return 4; }
    if (s[0] == 0x23 && req == 8) {
        struct dev *t = at(val >> 4 & 127), *u = t; assert(d == board);
        assert(ntold < 64); if (!t) return 0;            /* unplugged just now */
        while (u->hub != board) u = u->hub;
        told[ntold].d = t; told[ntold].ep = (val & 15) | (val >> 15 << 7); told[ntold].type = val >> 11 & 3; told[ntold].port = idx; told[ntold++].wanted = mtt ? u->port : 1;
        if (!(val & 15)) t->dirty &= val >> 15 ? ~2 : ~1;
        return 0;
    }
    if (d->kind == HUB && s[0] == 0x23) {
        if (req == 3 && val == 8) { d->status[idx] |= 0x100; if (d->in[idx]) { d->status[idx] |= 1; d->change[idx] |= 1; } }
        if (req == 3 && val == 4) { d->change[idx] |= 0x10; if (d->in[idx]) { dead(d->in[idx]); d->in[idx]->live = 1; d->in[idx]->resets++; d->in[idx]->stuck = 0; d->status[idx] |= 2; } }
        if (req == 1 && val >= 16) d->change[idx] &= (uint16_t)~(1u << (val - 16));
        return 0;
    }
    if (s[0] == 0x80 && req == 6 && s[3] == 1) {
        const uint8_t v[18] = { 18, 1, 0, 2, d->kind == HUB ? 9 : 0, 0, d == board ? 1 + mtt : 0, 64, 0x34, 0x12, (uint8_t)d->pid, (uint8_t)(d->pid >> 8), 0, 1, 0, 0, 0, 1 };
        memcpy(out, v, 18); return 18;
    }
    if (s[0] == 0x00 && req == 5) return 0;       /* the address: with its status, below */
    d->asked++;
    if (s[0] == 0x00 && req == 9) { d->config = val; return 0; }
    if (s[0] == 0x80 && req == 6 && s[3] == 2) {
        int n = 9 + 9 + 7;
        memset(c, 0, sizeof c);
        const uint8_t itf[9] = { 9, 4, 0, 0, 1, d->kind == HUB ? 9 : d->kind == KEYBOARD ? 3 : 0xff, d->kind == KEYBOARD, d->kind == KEYBOARD, 0 };
        const uint8_t hid[9] = { 9, 0x21, 0x11, 1, 0, 1, 0x22, 4, 0 }, ep[7] = { 7, 5, 0x81, 3, 8, 0, 10 };
        memcpy(c + 9, itf, 9);
        if (d->kind == KEYBOARD) { memcpy(c + 18, hid, 9); memcpy(c + 27, ep, 7); n += 9; } else memcpy(c + 18, ep, 7);
        if (d->kind == WEBCAM) { for (; n + 100 <= 1500; n += 100) { c[n] = 100; c[n + 1] = 0x24; } }
        if (d == board && mtt) { memcpy(c + n, c + 9, 16); c[n + 3] = 1; c[n + 7] = 2; c[9 + 7] = 1; n += 16; }
        const uint8_t head[9] = { 9, 2, (uint8_t)n, (uint8_t)(n >> 8), 1, 1, 0, 0x80, 50 };
        memcpy(c, head, 9); int want = s[6] | s[7] << 8; memcpy(out, c, (size_t)(n < want ? n : want)); return n;
    }
    if (s[0] == 0x81 && req == 6) { memset(out, 0, 4); return 4; }      /* the keyboard's report format: nothing in it */
    if (s[0] == 0x21) return 0;
    return s[0] & 0x80 ? -1 : 0;
}

/* ---- the controller ------------------------------------------------------ */
static uint8_t setup[8]; static int opened[32];
static struct { uint8_t *b; uint16_t n; uint8_t open, late, paused; } io[32][32];     /* transfers of the endpoints but 0; late: goes on for that many ms after a cancel */
static int no_channel, linger, toggled; static int just_done; static uint8_t silent;       /* silent: who does not answer a request just now */
#define IO(a, ep) io[a][((ep) & 15) + ((ep) & 0x80 ? 16 : 0)]
uint32_t frf_hcd_moved(uint8_t a, uint8_t ep) { return IO(a, ep).b ? 3 : 0; }
int frf_hcd_pause(uint8_t a, uint8_t ep) { assert(IO(a, ep).open); if (!IO(a, ep).b) return 0; IO(a, ep).paused = 1; return 1; }
int frf_hcd_resume(uint8_t a, uint8_t ep) { if (!IO(a, ep).paused) return -1; if (no_channel) return 0; IO(a, ep).paused = 0; return 1; }
void frf_hcd_ep_probe(uint8_t a, uint8_t ep, uint32_t o[4]) { o[0] = IO(a, ep).late ? 5 : 1; }
bool hcd_init(uint8_t r, const tusb_rhport_init_t *i) { (void)r; (void)i; return true; }
void hcd_int_enable(uint8_t r) { (void)r; }
void hcd_int_disable(uint8_t r) { (void)r; }
void hcd_int_handler(uint8_t r, bool i) { (void)r; (void)i; }
uint32_t hcd_frame_number(uint8_t r) { (void)r; return ms; }
bool hcd_port_connect_status(uint8_t r) { (void)r; return true; }
void hcd_port_reset(uint8_t r) { (void)r; dead(board); }
void hcd_port_reset_end(uint8_t r) { (void)r; board->live = 1; }
tusb_speed_t hcd_port_speed_get(uint8_t r) { (void)r; return TUSB_SPEED_HIGH; }
void hcd_device_close(uint8_t r, uint8_t a) { (void)r; opened[a] = 0; memset(io[a], 0, sizeof io[a]); }
bool hcd_edpt_open(uint8_t r, uint8_t a, tusb_desc_endpoint_t const *e) { (void)r; opened[a]++; assert(!IO(a, e->bEndpointAddress).open || !(e->bEndpointAddress & 15)); IO(a, e->bEndpointAddress).open = 1; return true; }
bool hcd_edpt_close(uint8_t r, uint8_t a, uint8_t e) { (void)r; assert(IO(a, e).open && !IO(a, e).b); IO(a, e).open = 0; return true; }
bool hcd_edpt_abort_xfer(uint8_t r, uint8_t a, uint8_t e)
{ struct dev *d = at(a); (void)r; if (just_done && e & 15 && IO(a, e).b) hcd_event_xfer_complete(a, e, 64, XFER_RESULT_SUCCESS, false);      /* its end is in TinyUSB's queue already */
  if (!(e & 15) && d && d->kind != HUB) d->dirty = 3; if (!(e & 15) && silent == a) silent = 0; if (e & 15 && IO(a, e).b) { IO(a, e).b = 0; IO(a, e).paused = 0; IO(a, e).late = (uint8_t)linger; frf_hcd_cancelled = 3; } return true; }
bool hcd_edpt_clear_stall(uint8_t r, uint8_t a, uint8_t e) { (void)r; (void)a; toggled = e; return true; }
bool hcd_setup_send(uint8_t r, uint8_t a, uint8_t const s[8])
{ (void)r; memcpy(setup, s, 8); silent = 0; if (at(a) && at(a)->mute) { silent = a; return true; } hcd_event_xfer_complete(a, 0, 8, at(a) ? XFER_RESULT_SUCCESS : XFER_RESULT_FAILED, false); return true; }
bool hcd_edpt_xfer(uint8_t r, uint8_t a, uint8_t ep, uint8_t *b, uint16_t n)
{
    struct dev *d = at(a); static uint8_t out[1500];
    (void)r;
    if (ep & 15) { if (d && d->kind == HUB) { assert(!d->poll); d->poll = b; d->polled = ep; return true; }
        if (no_channel || IO(a, ep).late) return false; assert(IO(a, ep).open && !IO(a, ep).b); IO(a, ep).b = b ? b : out; IO(a, ep).n = n; return true; }
    if (!d) { hcd_event_xfer_complete(a, ep, 0, XFER_RESULT_FAILED, false); return true; }
    const int want = setup[6] | setup[7] << 8, data = want && !!(ep & 0x80) == !!(setup[0] & 0x80);
    int got = data || !want ? answer(d, setup, out) : 0;
    if (got < 0) { hcd_event_xfer_complete(a, ep, 0, XFER_RESULT_STALLED, false); return true; }
    if (got > n) got = n;
    if (data && ep & 0x80) { memcpy(b, out, (size_t)got); if (d->dirty) { *b = 'X'; d->dirty = 0; } } else got = data ? n : 0;
    if (!data && setup[0] == 0 && setup[1] == 5) d->addr = setup[2];
    hcd_event_xfer_complete(a, ep, (uint32_t)got, XFER_RESULT_SUCCESS, false);
    return true;
}
static void run(int t)
{
    while (t--) {
        for (int i = 0; i < npool; i++) if (pool[i].live && pool[i].poll) {
            uint8_t m = 0;
            for (int p = 1; p < 8; p++) if (pool[i].change[p]) m |= (uint8_t)(1u << p);
            if (m) { *pool[i].poll = m; pool[i].poll = 0; hcd_event_xfer_complete((uint8_t)pool[i].addr, pool[i].polled, 1, XFER_RESULT_SUCCESS, false); }
        }
        if (silent && !at(silent)) { int a = silent; silent = 0; hcd_event_xfer_complete((uint8_t)a, 0, 0, XFER_RESULT_FAILED, false); }      /* unplugged */
        tuh_task_ext(0, false); frf_usb_relay_service(); ms++;
        for (int a = 0; a < 32; a++) for (int e = 0; e < 32; e++) if (io[a][e].late) io[a][e].late--;
    }
}

/* ---- what Pi4000 gets to see --------------------------------------------- */
static uint32_t mounted, keyboards;               /* by address */
void tuh_mount_cb(uint8_t a) { mounted |= 1u << a; }
void tuh_umount_cb(uint8_t a) { frf_usb_own_gone(a); mounted &= ~(1u << a); }       /* as in frf_tinyusb_host.c */
void tuh_hid_mount_cb(uint8_t a, uint8_t i, const uint8_t *d, uint16_t n) { (void)i; (void)d; (void)n; keyboards |= 1u << a; }
void tuh_hid_umount_cb(uint8_t a, uint8_t i) { (void)i; keyboards &= ~(1u << a); }

static int ours(const struct dev *d)
{ return d->addr && d->config == 1 && mounted >> d->addr & 1 && !frf_usb_own_is_held((uint8_t)d->addr) && (d->kind != KEYBOARD || keyboards >> d->addr & 1); }
static int amigas(const struct dev *d)
{
    uint16_t v, p;
    return d->live && d->addr && !d->config && !d->asked && opened[d->addr] == 1 && !(mounted >> d->addr & 1) &&
           frf_usb_own_is_held((uint8_t)d->addr) && tuh_connected((uint8_t)d->addr) && tuh_vid_pid_get((uint8_t)d->addr, &v, &p) && v == 0x1234 && p == d->pid;
}

#define PI3B 0xa02082u
static void start(uint32_t want, uint32_t revision)
{
    const tusb_rhport_init_t host = { .role = TUSB_ROLE_HOST, .speed = TUSB_SPEED_HIGH };
    bm_usb_own_want = want;
    frf_usb_own_start(revision);
    assert(tuh_rhport_init(0, &host));
    hcd_event_device_attach(0, false);
    run(4000);
}

/* ---- the cases, each in a process of its own ----------------------------- */
static struct dev *eth, *s1, *s2, *s3, *s4;       /* Ethernet and the four sockets */
static void five(enum kind a, enum kind b, enum kind c, enum kind d)
{ eth = make(SERIAL); s1 = make(a); s2 = make(b); s3 = make(c); s4 = make(d); plug(board, 1, eth); plug(board, 2, s1); plug(board, 3, s2); plug(board, 4, s3); plug(board, 5, s4); }

static void off(void)
{
    five(KEYBOARD, KEYBOARD, SERIAL, SERIAL); start(0, PI3B);
    assert(ours(eth) && ours(s1) && ours(s2) && ours(s3) && ours(s4) && !frf_usb_own_found());
}
static void two(void)
{
    five(KEYBOARD, KEYBOARD, SERIAL, SERIAL); start(1u << 1 | 1u << 3, PI3B);
    assert(ours(eth) && ours(s1) && amigas(s2) && ours(s3) && amigas(s4) && frf_usb_own_found() == 2);
    assert(strstr(logged, "sockets for the Amiga: 2,4\n") && strstr(logged, "route=3 socket=2: held"));
}
static void all(void)                             /* socket 1 stays, and the Ethernet chip is in none */
{
    five(KEYBOARD, KEYBOARD, SERIAL, SERIAL); start(255, PI3B);
    assert(ours(eth) && ours(s1) && amigas(s2) && amigas(s3) && amigas(s4) && strstr(logged, "not all"));
}
static void ethernet(void)                        /* alone, and with sockets: it takes none of them, and none for the keyboard */
{
    five(KEYBOARD, KEYBOARD, SERIAL, SERIAL); start(USBOWN_ETH_BIT, PI3B);
    assert(amigas(eth) && ours(s1) && ours(s2) && ours(s3) && ours(s4) && frf_usb_own_found() == 1);
    assert(strstr(logged, "sockets for the Amiga: eth\n") && strstr(logged, "route=1 socket=9: held"));
}
static void ethernet_all(void)
{
    five(KEYBOARD, KEYBOARD, SERIAL, SERIAL); start(USBOWN_ETH_BIT | 15, PI3B);
    assert(amigas(eth) && ours(s1) && amigas(s2) && amigas(s3) && amigas(s4));
    assert(strstr(logged, "sockets for the Amiga: 2,3,4,eth (not all"));
}
static void ethernet_hub(void)                    /* port 1 of a hub in a socket is not the chip */
{
    struct dev *h = make(HUB), *a = make(SERIAL); eth = make(SERIAL);
    plug(board, 1, eth); plug(board, 3, h); plug(h, 1, a); start(USBOWN_ETH_BIT, PI3B);
    assert(amigas(eth) && ours(a));
}
static void other_board(void)
{
    static const uint32_t rev[] = { 0, 0x0010, 0xa020d3, 0x9020e0, 0x902120, 0xc03111 };       /* unknown, old, 3B+, 3A+, Zero 2 W, 4B */
    for (unsigned i = 0; i < sizeof rev / sizeof rev[0]; i++) { nlog = 0; bm_usb_own_want = 15; frf_usb_own_start(rev[i]); assert(strstr(logged, "not on this board"));
        nlog = 0; bm_usb_own_want = USBOWN_ETH_BIT; frf_usb_own_start(rev[i]); assert(strstr(logged, "not on this board")); }
    five(KEYBOARD, KEYBOARD, SERIAL, SERIAL); start(USBOWN_ETH_BIT | 15, 0xa020d3);
    assert(ours(eth) && ours(s1) && ours(s2) && ours(s3) && ours(s4) && !frf_usb_own_found());
}
static void hubs(void)                            /* one in the Amiga's socket 2 with a second one behind it, one in socket 1 */
{
    struct dev *h1 = make(HUB), *h2 = make(HUB), *h3 = make(HUB), *a = make(KEYBOARD), *b = make(SERIAL), *c = make(KEYBOARD);
    plug(board, 3, h1); plug(h1, 4, h2); plug(h1, 2, a); plug(h2, 3, b); plug(board, 2, h3); plug(h3, 3, c);
    start(1u << 1, PI3B);
    assert(h1->config && h2->config && h3->config);
    assert(amigas(a) && amigas(b) && ours(c));      /* c: port 3 of a hub is not socket 2 */
    assert(strstr(logged, "route=343 socket=2: held"));
    int was = b->addr; pull(b); run(500); assert(!frf_usb_own_is_held((uint8_t)was) && !opened[was] && amigas(a));
    plug(h2, 1, b); run(1000); assert(amigas(b));
    pull(h1); run(500); assert(ours(c));            /* with all that hangs on it */
    int n = 0; for (int i = 1; i < 32; i++) n += frf_usb_own_is_held((uint8_t)i);
    assert(n == 0);
    struct dev *k = make(KEYBOARD); plug(board, 4, k); run(1000); assert(ours(k));
}
static void replug(void)                          /* the hub must go on telling */
{
    five(KEYBOARD, KEYBOARD, SERIAL, SERIAL); start(1u << 1 | 1u << 2, PI3B);
    for (int i = 0; i < 40; i++) {                  /* more often than there are addresses */
        int was = s2->addr; pull(s2); run(300); assert(was && !frf_usb_own_is_held((uint8_t)was) && !opened[was] && ours(s1));
        plug(board, 3, s2); run(1000); assert(amigas(s2) && amigas(s3));
    }
    pull(s1); pull(s2); run(500);                   /* change places */
    plug(board, 2, s2); plug(board, 3, s1); s1->asked = 0; run(1500);
    assert(ours(s2) && amigas(s1));
}
static void early(void)                           /* pulled in the middle of being asked, at any moment */
{
    five(KEYBOARD, KEYBOARD, SERIAL, SERIAL); start(1u << 1, PI3B);
    for (int t = 1; t < 260; t++) {
        pull(s2); run(400); plug(board, 3, s2); run(t); pull(s2); run(400); assert(ours(s1));
        plug(board, 3, s2); run(1200); assert(amigas(s2));
    }
}
static void many(void)                            /* eight, not nine - and the ninth when there is room */
{
    struct dev *h1 = make(HUB), *h2 = make(HUB), *k = make(KEYBOARD), *d[9];
    plug(board, 2, k); plug(board, 3, h1); plug(board, 4, h2);
    for (int i = 0; i < 9; i++) { d[i] = make(SERIAL); plug(i < 5 ? h1 : h2, i % 5 + 1, d[i]); }
    start(1u << 1 | 1u << 2, PI3B);
    int n = 0; struct dev *out = 0;
    for (int i = 0; i < 9; i++) if (amigas(d[i])) n++; else out = d[i];
    assert(n == 8 && out && !opened[out->addr] && !out->asked && ours(k) && strstr(logged, "too many"));
    struct dev *h = out->hub; int p = out->port;
    pull(d[0] == out ? d[1] : d[0]); pull(out); run(500); plug(h, p, out); run(1000);
    assert(amigas(out));
}
static void webcam(void)                          /* a configuration TinyUSB has no room for does not matter here */
{
    five(KEYBOARD, WEBCAM, KEYBOARD, SERIAL); start(1u << 1, PI3B);
    assert(ours(s1) && amigas(s2) && ours(s3) && ours(s4));
}
static void talk(void)                            /* the state step 2 starts from: the Amiga can ask it itself */
{
    five(KEYBOARD, SERIAL, SERIAL, SERIAL); start(1u << 1, PI3B);
    uint8_t b[18]; xfer_result_t r = XFER_RESULT_INVALID;
    assert(tuh_descriptor_get_device((uint8_t)s2->addr, b, 18, NULL, (uintptr_t)&r) && r == XFER_RESULT_SUCCESS && b[8] == 0x34);
}

/* ---- the Amiga's requests ------------------------------------------------ */
static struct usbp_shared mem[2] __attribute__((aligned(4096))), *M; static uint32_t head;
static void attach(int m) { M = &mem[m]; memset(M, 0, sizeof *M); head = 0; frf_usb_relay_attach(M); M->irq = 1; }
static uint32_t ask(struct usbp_req q)
{ static uint32_t id = 100; if (q.op != USBP_CANCEL) q.id = ++id; q.arrival = M->port[q.port - 1].arrival; M->req[head % 64] = q; M->req_head = ++head; return q.id; }
#define ASK(...) ask((struct usbp_req){ .op = USBP_XFER, __VA_ARGS__ })
#define BULK(p, e, b, ...) ASK(.port = p, .ep = e, .type = USBP_BULK, .maxpkt = 64, .buffer = b, .length = 64, __VA_ARGS__)
#define WHO(p, b, ms) ASK(.port = p, .buffer = b, .length = 18, .timeout_ms = ms, .setup = { 0x80, 6, 0, 1, 0, 0, 18, 0 })
static int status(uint32_t id, uint32_t *n)       /* -1: open */
{ int s = -1; for (uint32_t i = 0; i < M->done_head && i < 64; i++) if (M->done[i].id == id) { assert(s < 0); s = (int)M->done[i].status; if (n) *n = M->done[i].actual; } M->done_tail = M->done_head; return s; }
static void moves(struct dev *d, int ep, uint32_t n, int c, xfer_result_t r)
{ uint8_t *b = IO(d->addr, ep).b; assert(b && !IO(d->addr, ep).paused); IO(d->addr, ep).b = 0; if (ep & 0x80) memset(b, c, n); hcd_event_xfer_complete((uint8_t)d->addr, (uint8_t)ep, n, r, false); }
static int own_ended; static void own_done(tuh_xfer_t *x) { (void)x; own_ended++; }
static void amiga(uint32_t sockets) { start(sockets, PI3B); attach(0); run(3); assert(M->ready == M->session); }

static void ethernet_relay(void)                  /* the chip is on port 5 and answers there; socket 1's port stays empty */
{
    uint32_t n; five(KEYBOARD, SERIAL, SERIAL, SERIAL); amiga(USBOWN_ETH_BIT | 1u << 1);
    assert(M->port[4].connected && M->port[4].socket == USBOWN_ETH && M->port[1].connected && !M->port[0].connected && !M->port[5].connected);
    uint32_t a = WHO(5, 0, 100); run(9); assert(!status(a, &n) && n == 18);
    const volatile uint8_t *d = M->data[0]; assert((d[10] | d[11] << 8) == eth->pid);
}
static void relay(void)                           /* who are you, configuration, data both ways */
{
    five(KEYBOARD, SERIAL, SERIAL, KEYBOARD); amiga(1u << 1 | 1u << 2);
    assert(M->port[1].connected && M->port[1].speed == USBP_FULL && M->port[1].socket == 2 && !M->port[0].connected && !M->port[3].connected);
    uint32_t n, a = WHO(2, 0, 1000), b = ASK(.port = 2, .buffer = 1, .length = 255, .setup = { 0x80, 6, 0, 2, 0, 0, 255, 0 }), c = ASK(.port = 2, .setup = { 0, 9, 1 }); run(9);
    assert(!status(a, &n) && n == 18 && M->data[0][10] == (s2->pid & 255) && !status(b, &n) && n == 25 && !status(c, 0) && s2->config == 1 && !s3->asked && irqs);
    a = BULK(2, 0x81, 2); b = BULK(2, 0x02, 3); c = ASK(.port = 3, .ep = 0x83, .type = USBP_INTERRUPT, .maxpkt = 8, .interval = 10, .buffer = 4, .length = 8); run(2);
    assert(IO(s2->addr, 0x81).b == M->data[2] && IO(s2->addr, 2).b == M->data[3]);
    moves(s2, 0x81, 40, 'q', XFER_RESULT_SUCCESS); moves(s2, 2, 64, 0, XFER_RESULT_STALLED); moves(s3, 0x83, 8, 'k', XFER_RESULT_SUCCESS); run(2);
    assert(!status(a, &n) && n == 40 && M->data[2][39] == 'q' && status(b, 0) == USBP_STALL && !status(c, 0) && M->data[4][7] == 'k');
    a = ASK(.port = 2, .setup = { 2, 1, 0, 0, 2 }); run(3); assert(!status(a, 0) && toggled == 2);
    a = BULK(2, 0x81, 2); run(2); frf_hcd_babble = (uint16_t)(s2->addr << 8 | 0x81); moves(s2, 0x81, 64, 'q', XFER_RESULT_FAILED); run(9); assert(status(a, 0) == USBP_OVERFLOW);
    a = BULK(2, 0x81, 2); run(2); moves(s2, 0x81, 0, 0, XFER_RESULT_FAILED); run(9); assert(status(a, 0) == USBP_ERROR);
    a = BULK(2, 0x81, 2); no_channel = 1; run(9); assert(status(a, 0) < 0); no_channel = 0; run(2); assert(IO(s2->addr, 0x81).b);
    b = ASK(.port = 2, .setup = { 0, 9, 1 }); run(9); assert(status(a, 0) == USBP_CANCELLED && !status(b, 0) && !IO(s2->addr, 0x81).open); assert(ours(s1) && ours(s4));
}
static void rest(int with_mtt)                    /* what the hub kept must be gone, whoever hangs where */
{
    struct dev *h = make(HUB), *far = make(SERIAL); mtt = with_mtt;
    s1 = make(KEYBOARD); s2 = make(SERIAL); plug(board, 2, s1); plug(board, 3, s2); plug(board, 4, h); plug(h, 6, far); amiga(1u << 1 | 1u << 2);
    assert(ours(s1) && M->port[4].connected && M->port[4].socket == 3 && !M->port[2].connected);
    for (int i = 0; i < 40; i++) {
        struct dev *d = i & 1 ? far : s2; const uint32_t p = i & 1 ? 5 : 2;
        ntold = 0; d->mute = 1; uint32_t n, a = WHO(p, 0, 20), b; run(i % 20); b = WHO(p, 1, 1000); if (i & 2) ask((struct usbp_req){ .op = USBP_CANCEL, .id = a, .port = p }); run(1 + i % 4); if (i & 2) run(5); else run(30); d->mute = 0; run(1100);
        if (status(b, &n) == USBP_TIMEOUT) { b = WHO(p, 1, 1000); run(20); }     /* it ran while the device was silent */
        assert(status(a, 0) == (i & 2 ? USBP_CANCELLED : USBP_TIMEOUT) && !status(b, &n) && n == 18 && M->data[1][0] == 18 && "the rest of a cancelled one");
        for (int k = 0; k < ntold; k++) assert(told[k].d == d && told[k].port == told[k].wanted && !told[k].type && told[k].ep == (k & 1 ? 0x80 : 0));
        assert(i & 2 && !(i % 20) ? 1 : ntold >= 2);
    }
    ntold = 0; linger = 5; uint32_t n, a = BULK(5, 0x81, 0, .timeout_ms = 30); run(30); assert(status(a, 0) < 0); run(12); assert(status(a, &n) == USBP_TIMEOUT && n == 3 && ntold == 1 && told[0].ep == 0x81 && told[0].type == 2 && told[0].d == far && told[0].port == told[0].wanted);
}
static void one_translator(void) { rest(0); }
static void many_translators(void) { rest(1); }
static void side_by_side(void)                    /* Pi4000 finds a new keyboard while a device of the Amiga does not answer, and the other way round */
{
    five(SERIAL, SERIAL, SERIAL, SERIAL); amiga(1u << 1); pull(s4); run(300);
    for (int t = 0; t < 700; t += 7) {
        struct dev *k = &pool[npool]; npool += !t; if (t) k = &pool[npool - 1]; k->kind = KEYBOARD; k->pid = 0x77;
        ntold = 0; plug(board, 5, k); run(t % 400); s2->mute = 1; uint32_t a = WHO(2, 0, 200); run(100); s2->mute = 0; run(3000);
        assert(ours(k) && status(a, 0) >= 0); a = WHO(2, 0, 200); run(20); assert(!status(a, 0) && M->data[0][0] == 18); pull(k); run(300);
    }
}
static void last_moment(void)                     /* what TinyUSB and the controller are not through with yet */
{
    five(SERIAL, SERIAL, SERIAL, SERIAL); amiga(1u << 1); uint32_t n, a = BULK(2, 0x81, 0, .timeout_ms = 20), b = BULK(2, 0x81, 1);
    just_done = 1; run(40); just_done = 0; assert(status(a, 0) == USBP_TIMEOUT && status(b, 0) < 0 && IO(s2->addr, 0x81).b == M->data[1] && "the end of the one before");
    moves(s2, 0x81, 9, 'b', XFER_RESULT_SUCCESS); run(2); assert(!status(b, &n) && n == 9);
    linger = 40; a = BULK(2, 0x81, 0, .timeout_ms = 20); run(50); assert(status(a, 0) < 0 && "the controller may still write"); run(20); assert(status(a, 0) == USBP_TIMEOUT); linger = 0;
    static uint8_t mine[18]; s1->mute = 1; assert(tuh_descriptor_get_device((uint8_t)s1->addr, mine, 18, own_done, 0));       /* one of Pi4000's hangs */
    a = WHO(2, 3, 100); run(1000); assert(status(a, 0) < 0 && !own_ended); s1->mute = 0; run(4500); assert(own_ended && !status(a, &n) && n == 18 && M->data[3][0] == 18);
}
static void turns(void)                           /* six reads wait: every one is asked, and what comes to it arrives; to TinyUSB they all run */
{
    five(SERIAL, SERIAL, SERIAL, SERIAL); amiga(1u << 1); uint32_t n, id[6], seen = 0;
    for (int i = 0; i < 6; i++) id[i] = BULK(2, 0x81 + i, i);
    for (int t = 0; t < 200; t++) { run(1); int on = 0; for (int i = 0; i < 6; i++) if (IO(s2->addr, 0x81 + i).b && !IO(s2->addr, 0x81 + i).paused) { on++; seen |= 1u << i; } assert(on <= 4); }
    assert(seen == 63);
    for (int i = 5; i >= 0; i--) { for (int t = 0; t < 50 && IO(s2->addr, 0x81 + i).paused; t++) run(1); moves(s2, 0x81 + i, 9, 'a' + i, XFER_RESULT_SUCCESS); run(2); assert(!status(id[i], &n) && n == 9 && M->data[i][8] == 'a' + i); }
    for (int i = 0; i < 6; i++) id[i] = BULK(2, 0x81 + i, i);
    run(20); no_channel = 1; run(50); no_channel = 0; run(50); for (int i = 0; i < 6; i++) assert(status(id[i], 0) < 0);
    pull(s2); run(300); for (int i = 0; i < 6; i++) assert(status(id[i], 0) == USBP_GONE);
}
static void pulled(void)                          /* in the middle of its transfers, the hub it hangs on too */
{
    struct dev *h = make(HUB), *far = make(SERIAL); s1 = make(KEYBOARD); s2 = make(SERIAL); plug(board, 2, s1); plug(board, 3, s2); plug(board, 4, h); plug(h, 6, far); amiga(1u << 1 | 1u << 2);
    for (int i = 0; i < 60; i++) {
        ntold = 0; linger = i % 4; s2->mute = far->mute = 1; uint32_t a = BULK(2, 0x81, 0), b = WHO(2, 1, 10), c = BULK(5, 0x81, 2), d = WHO(5, 3, 0); run(i % 25);
        pull(s2); if (i & 1) pull(far); else pull(h); run(600); assert(!M->port[1].connected && !M->port[4].connected);
        const int sb = status(b, 0); assert(status(a, 0) == USBP_GONE && (sb == USBP_GONE || sb == USBP_TIMEOUT) && status(c, 0) == USBP_GONE && status(d, 0) == USBP_GONE);
        s2->mute = far->mute = 0; plug(board, 3, s2); if (i & 1) plug(h, 6, far); else { plug(board, 4, h); run(500); if (!h->in[6]) plug(h, 6, far); else { h->status[6] |= 1; h->change[6] |= 1; } } run(1500);
        a = WHO(2, 0, 100); b = WHO(5, 1, 100); run(30); assert(!status(a, 0) && !status(b, 0) && M->data[0][10] == (s2->pid & 255) && M->data[1][10] == (far->pid & 255) && ours(s1));
        attach(i & 1 ? 0 : 1); run(900); assert(M->ready == M->session);
    }
}
static void again(void)                           /* Ctrl-Amiga-Amiga: the old memory is given back, the devices are not configured any more */
{
    five(KEYBOARD, SERIAL, SERIAL, SERIAL); amiga(1u << 1 | 1u << 2);
    for (int i = 1; i < 40; i++) {
        ntold = 0; struct usbp_shared *old = M; uint32_t a = ASK(.port = 2, .setup = { 0, 9, 1 }); run(4); assert(!status(a, 0) && s2->config == 1); BULK(2, 0x81, 0); BULK(2, 2, 1); BULK(3, 0x81, 2); if (i & 1) { s3->mute = 1; WHO(3, 3, 0); } run(i % 7);
        const int r1 = s1->resets, r2 = s2->resets, r4 = s4->resets; s2->stuck = 1; s2->asked = 0;
        linger = i % 9; attach(i & 1); assert(frf_usb_relay_uses(old)); run(20); s3->mute = 0; run(1100); assert(s2->resets == r2 + 1 && !s2->stuck && "a stick that was cut off only recovers from a real reset"); assert(s1->resets == r1 && s4->resets == r4 && amigas(s2)); assert(M->ready == M->session && !frf_usb_relay_uses(old) && !s2->config && M->port[1].connected);
        for (int x = 1; x < 32; x++) for (int e = 1; e < 32; e++) assert(!io[x][e].b || !(io[x][e].b >= (uint8_t *)mem && io[x][e].b < (uint8_t *)(mem + 2)));
        a = WHO(2, 0, 100); run(9); assert(!status(a, 0) && ours(s1));
    }
}
static void again_and_more(void)                 /* while ports are reset: one is pulled, another one plugged in, a keyboard of Pi4000's too, a second Amiga reset, one that says nothing */
{
    struct dev *h = make(HUB), *far = make(SERIAL); s1 = make(KEYBOARD); s2 = make(SERIAL); s3 = make(SERIAL); plug(board, 2, s1); plug(board, 3, s2); plug(board, 4, s3); plug(board, 5, h); plug(h, 6, far); amiga(1u << 1 | 1u << 2 | 1u << 3);
    for (int t = 0; t < 700; t += 3) {
        ntold = 0; uint32_t a; BULK(2, 0x81, 0); BULK(3, 0x81, 1); BULK(5, 0x81, 2); run(2 + t % 7); s2->stuck = s3->stuck = far->stuck = 1; const int r1 = s1->resets;
        attach(M == mem); run(t);
        switch (t % 5) {
        case 0: pull(s2); break; case 1: pull(s1); break; case 2: attach(M == mem); break; case 3: pull(far); break; case 4: s3->mute = 1; break; }
        run(t % 4 ? 30 : 700);
        if (t % 5 == 0) plug(board, 3, s2); if (t % 5 == 1) plug(board, 2, s1); if (t % 5 == 3) plug(h, 6, far); if (t % 5 == 4) s3->mute = 0;
        for (int i = 0; i < 20000 && M->ready != M->session; i++) run(1);
        run(1500); if (!s3->addr) { pull(s3); run(300); plug(board, 4, s3); run(1000); }       /* it said nothing for too long */
        assert(M->ready == M->session && !s2->stuck && !s3->stuck && !far->stuck && ours(s1) && (t % 5 == 1 || s1->resets == r1));
        a = WHO(2, 0, 100); uint32_t b = WHO(3, 1, 100), c = WHO(5, 2, 100); run(30); assert(!status(a, 0) && !status(b, 0) && !status(c, 0) && M->data[0][10] == (s2->pid & 255) && M->data[1][10] == (s3->pid & 255) && M->data[2][10] == (far->pid & 255));
    }
}

int main(void)
{
    static const struct { const char *name; void (*f)(void); } t[] = {
        { "off", off }, { "two sockets", two }, { "all sockets", all }, { "Ethernet", ethernet }, { "Ethernet, all sockets", ethernet_all }, { "Ethernet, a hub", ethernet_hub }, { "other boards", other_board }, { "hubs", hubs }, { "replug", replug },
        { "pulled early", early }, { "nine devices", many }, { "webcam", webcam }, { "talk", talk },
        { "Ethernet, asked", ethernet_relay }, { "relay", relay }, { "one translator", one_translator }, { "many translators", many_translators }, { "side by side", side_by_side }, { "last moment", last_moment }, { "turns", turns }, { "pulled", pulled }, { "Amiga reset", again }, { "Amiga reset, and more", again_and_more } };
    int bad = 0;
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        int st; fflush(stdout); pid_t p = fork();
        if (!p) { board = make(HUB); t[i].f(); _exit(0); }
        if (p < 0 || waitpid(p, &st, 0) != p || st) { printf("FAILED: %s\n", t[i].name); bad = 1; }
    }
    if (!bad) puts("USB sockets on a Pi 3: ok");
    return bad;
}
