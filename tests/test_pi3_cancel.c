/* Cancelling a USB transfer on a Pi 3: the real controller driver (hcd_dwc2.c)
 * on a made-up controller. After hcd_edpt_abort_xfer() the buffer belongs to
 * the caller again, the channel (there are only eight) is free, nothing more
 * is reported, and the next transfer goes on with the right data toggle.
 * The made-up controller follows the Programming Guide, not a real Pi.
 * hcd_dwc2_host.c is the driver with its writes to HCINT (write 1 to clear)
 * turned into calls of w1c(), see scripts/run-host-tests.sh.
 * SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "tusb_option.h"
#include "host/hcd.h"
#include "host/usbh.h"
#include "dwc2_common.h"
static dwc2_regs_t regs;
#define DWC2_REG(port) (&regs)
static void w1c(volatile uint32_t *r, uint32_t v);
#include "hcd_dwc2_host.c"

/* ---- Pi4000 around it ---------------------------------------------------- */
volatile uint8_t frf_r26_receiver_addr, frf_r32_receiver_addr;
void frf_pi3_trace_ep(uint32_t a, uint32_t b, uint32_t c) { (void)a; (void)b; (void)c; }
void frf_pi3_trace_xfer(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e) { (void)a; (void)b; (void)c; (void)d; (void)e; }
void arm_flush_cache(uintptr_t a, uint32_t n) { (void)a; (void)n; }
void arm_dcache_invalidate(uintptr_t a, uint32_t n) { (void)a; (void)n; }
bool dwc2_core_is_highspeed_phy(dwc2_regs_t *d, bool p) { (void)d; (void)p; return true; }
bool dwc2_core_init(uint8_t r, bool h, bool d) { (void)r; (void)h; (void)d; return true; }
void dwc2_core_deinit(uint8_t r) { (void)r; }
static uint8_t *seen[64]; static unsigned nseen;  /* bus address: 1 MB for every pointer asked for */
void *tusb_app_virt_to_phys(void *p)
{ unsigned i = 0; while (i < nseen && seen[i] != p) i++; if (i == nseen) { assert(nseen < 64); seen[nseen++] = p; } return (void *)(uintptr_t)(0xc0000000u + (i << 20)); }

/* ---- the devices --------------------------------------------------------- */
enum { BULK = 2, INTR = 3 };
static struct dev { int split, data, room, toggle_in, toggle_out[16], bytes, broken, hub, kept, count, pos, last; } dev[8];     /* data, room: packets it has, takes; broken: that many tries go wrong; hub: it fetches a packet by itself and keeps it; count: numbered bytes; last: size of its last packet */
static uint8_t sent[4096]; static int nsent;      /* what the devices got, setup packets aside */
bool tuh_bus_info_get(uint8_t a, tuh_bus_info_t *b)
{ memset(b, 0, sizeof *b); b->speed = dev[a].split ? TUSB_SPEED_FULL : TUSB_SPEED_HIGH; b->hub_addr = 1; b->hub_port = a; return true; }

/* ---- the controller ------------------------------------------------------ */
static uint32_t ms; static int halt_after = 3, late, wait_for_halt[16];    /* late: a packet still comes in after the halt was asked for */
static void lines(void)
{
    regs.haint = 0;
    for (int i = 0; i < 8; i++) if (regs.channel[i].hcint & regs.channel[i].hcintmsk) regs.haint |= 1u << i;
    regs.gintsts = (regs.gintsts & ~GINTSTS_HCINT) | (regs.haint & regs.haintmsk ? GINTSTS_HCINT : 0);
}
static void w1c(volatile uint32_t *r, uint32_t v) { *r &= ~v; lines(); }
static void halted(dwc2_channel_t *c, uint32_t why) { c->hcchar &= ~HCCHAR_CHENA; c->hcint |= HCINT_HALTED | why; }
static void packet(dwc2_channel_t *c)             /* one try of a channel that is on */
{
    dwc2_channel_char_t cc = { .value = c->hcchar }; dwc2_channel_tsize_t t = { .value = c->hctsiz }; dwc2_channel_split_t s = { .value = c->hcsplt };
    struct dev *d = &dev[cc.dev_addr]; const int intr = cc.ep_type == INTR, setup = t.pid == HCTSIZ_PID_SETUP;
    if (d->broken) { d->broken--; halted(c, HCINT_XACT_ERR); return; }
    if (s.split_en && !s.split_compl) { if (d->hub && cc.ep_dir) { assert(!d->kept && "the hub's packet is lost"); d->kept = d->data > 0; } halted(c, HCINT_ACK); return; }
    if (s.split_en && d->hub && cc.ep_dir && !d->kept) { halted(c, HCINT_NAK); return; }
    d->kept = 0;
    if (!setup && !(cc.ep_dir ? d->data : d->room)) { if (s.split_en || intr) halted(c, HCINT_NAK); return; }  /* else it asks again by itself */
    uint8_t *b = seen[(c->hcdma - 0xc0000000u) >> 20] + (c->hcdma & 0xfffff);
    unsigned n = t.xfer_size < cc.ep_size ? t.xfer_size : cc.ep_size;
    if (cc.ep_dir) { if (cc.ep_num) assert((t.pid == HCTSIZ_PID_DATA1) == d->toggle_in); if (d->count && d->data == 1 && (unsigned)d->last < n) n = (unsigned)d->last; if (d->count) for (unsigned i = 0; i < n; i++, d->pos++) b[i] = (uint8_t)(d->pos * 7 + (d->pos >> 8)); else memset(b, 0xda, n); d->data--; d->toggle_in ^= 1; t.xfer_size -= n; }
    else if (!setup) { if (cc.ep_num) assert((t.pid == HCTSIZ_PID_DATA1) == d->toggle_out[cc.ep_num]); if (nsent + n <= sizeof sent) memcpy(sent + nsent, b, n); nsent += (int)n; d->room--; d->toggle_out[cc.ep_num] ^= 1; t.xfer_size -= n; }
    d->bytes += (int)n; c->hcdma += n; t.packet_count--;
    if (!setup) t.pid ^= 2;
    c->hctsiz = t.value;
    if (!t.packet_count || s.split_en || (cc.ep_dir && n < cc.ep_size)) halted(c, HCINT_XFER_COMPLETE | HCINT_ACK);
}
static void step(void)
{
    regs.hfnum = (regs.hfnum + 1) & 0x3fff; regs.gintsts |= GINTSTS_SOF;
    for (int i = 0; i < 8; i++) {
        dwc2_channel_t *c = &regs.channel[i];
        if (!(c->hcchar & HCCHAR_CHENA)) { wait_for_halt[i] = 0; continue; }
        if (!(c->hcchar & HCCHAR_CHDIS)) { packet(c); continue; }
        if (late) { late = 0; packet(c); continue; }
        if (++wait_for_halt[i] >= halt_after) { halted(c, 0); wait_for_halt[i] = 0; }
    }
    lines();
}
uint32_t tusb_time_millis_api(void) { static int n; if (++n % 8 == 0) ms++; step(); return ms; }
static void run(int n) { while (n--) { step(); hcd_int_handler(0, false); lines(); } }

/* ---- what is reported ---------------------------------------------------- */
static int events; static hcd_event_t last;
void hcd_event_handler(hcd_event_t const *e, bool i) { (void)i; events++; last = *e; }
static int done(int n) { int r = events == 1 && last.xfer_complete.result == XFER_RESULT_SUCCESS && (int)last.xfer_complete.len == n; events = 0; return r; }

static uint8_t buf[2048], other[2048];
static int used(void) { int n = 0; for (int i = 0; i < 16; i++) n += _hcd_data.xfer[i].allocated; return n; }
static int clean(const uint8_t *b) { for (int i = 0; i < 2048; i++) if (b[i] != 0x11) return 0; return 1; }
static void wipe(void) { memset(buf, 0x11, sizeof buf); memset(other, 0x11, sizeof other); }
static void open_ep(int a, int ep, int type, int size)
{ tusb_desc_endpoint_t e = { .bLength = 7, .bDescriptorType = 5, .bEndpointAddress = (uint8_t)ep, .bInterval = 4 }; e.bmAttributes.xfer = (uint8_t)type; e.wMaxPacketSize = tu_htole16((uint16_t)size); assert(hcd_edpt_open(0, (uint8_t)a, &e)); }
static void set_up(int split)
{
    dwc2_ghwcfg2_t h = { .value = 0 }; h.num_host_ch = 7; h.arch = GHWCFG2_ARCH_INTERNAL_DMA; regs.ghwcfg2 = h.value;
    regs.hnptxsts = regs.hptxsts = 0x00080400; regs.gintmsk = GINTSTS_HCINT;       /* the port: high speed is 0 */
    for (int a = 1; a < 8; a++) { dev[a].split = split; open_ep(a, 0, 0, 64); open_ep(a, 0x81, BULK, split ? 64 : 512); open_ep(a, 0x02, BULK, split ? 64 : 512); }
    wipe();
}
#define IN(a, n)   hcd_edpt_xfer(0, a, 0x81, buf, n)
#define OUT(a, n)  hcd_edpt_xfer(0, a, 0x02, buf, n)
#define CANCEL(a, ep) do { assert(hcd_edpt_abort_xfer(0, a, ep)); wipe(); } while (0)

/* ---- the cases, each in a process of its own ----------------------------- */
static void bulk_in(void)                         /* nothing to read; then there is something, for the next one */
{
    set_up(0); assert(IN(1, 512)); run(9); assert(used() == 1 && !events);
    CANCEL(1, 0x81); dev[1].data = 1; run(50); assert(clean(buf) && "written into a buffer that was given back");
    assert(!events && !used() && dev[1].data == 1);
    assert(IN(1, 512)); run(9); assert(done(512) && buf[0] == 0xda && buf[511] == 0xda);
}
static void bulk_out(void)                        /* more often than there are channels */
{
    set_up(0);
    for (int i = 0; i < 20; i++) { assert(OUT(1, 512)); run(9); CANCEL(1, 2); run(9); assert(!events && !used() && "channel lost"); }
    dev[1].room = 1; assert(OUT(1, 512)); run(9); assert(done(512));
}
static void at_once(void)                         /* the next one straight after, without a round of the loop */
{
    set_up(0); assert(IN(1, 512)); run(9); CANCEL(1, 0x81); assert(IN(1, 1024)); assert(used() == 1);
    dev[1].data = 2; run(9); assert(done(1024) && !used());
}
static void control(void)                         /* what a control transfer does that ran out of time */
{
    static const uint8_t ask[8] = { 0x80, 6, 0, 1, 0, 0, 64, 0 };
    for (int stage = 0; stage < 2; stage++) {
        memset(&_hcd_data, 0, sizeof _hcd_data); set_up(0);
        assert(hcd_setup_send(0, 1, ask)); run(9); assert(done(8));
        assert(hcd_edpt_xfer(0, 1, stage ? 0x00 : 0x80, buf, stage ? 0 : 64)); run(9); assert(!events && used() == 1);
        CANCEL(1, stage ? 0x00 : 0x80);
        assert(hcd_setup_send(0, 1, ask) && used() == 1); run(9); assert(done(8));
        dev[1].data = 1; assert(hcd_edpt_xfer(0, 1, 0x80, buf, 64)); run(9); assert(done(64) && !used());
        dev[1].room = 1; assert(hcd_edpt_xfer(0, 1, 0x00, NULL, 0)); run(9); assert(done(0) && !used()); dev[1].room = dev[1].data = 0;
    }
}
static void split(void)                           /* behind a hub, at any moment: start, complete, NAK, switched off for a moment */
{
    set_up(1);
    for (int ep = 0; ep < 2; ep++) for (int t = 0; t < 40; t++) {
        dev[1].data = dev[1].room = 0;
        assert(ep ? OUT(1, 64) : IN(1, 64)); run(t); if (t & 1) step();                 /* odd: its interrupt is still waiting */
        CANCEL(1, ep ? 2 : 0x81); dev[1].data = dev[1].room = 1; run(30);
        assert(clean(buf) && !events && !used() && dev[1].data == 1 && dev[1].room == 1);
        assert(ep ? OUT(1, 64) : IN(1, 64)); run(30); assert(done(64) && !used());
    }
}
static void just_done(void)                       /* it was through, only not reported yet */
{
    set_up(0); dev[1].data = 1; assert(IN(1, 512)); step(); assert(regs.haint);
    CANCEL(1, 0x81); run(9); assert(!events && !used() && clean(buf));
    dev[1].data = 1; assert(IN(1, 512)); run(9); assert(done(512));
    dev[1].room = 1; assert(OUT(1, 512)); step(); CANCEL(1, 2); run(9); assert(!events && !used());
    dev[1].room = 1; assert(OUT(1, 512)); run(9); assert(done(512));
}
static void part(void)                            /* some packets were through: the toggle goes on from there */
{
    set_up(0);
    for (int n = 0; n < 4; n++) {
        dev[1].data = dev[1].room = n; assert(IN(1, 2048)); assert(OUT(1, 2048)); run(9); assert(used() == 2);
        assert(frf_hcd_moved(1, 0x81) == 512u * (unsigned)n && frf_hcd_moved(1, 2) == 512u * (unsigned)n && !frf_hcd_moved(2, 2));
        CANCEL(1, 0x81); assert(frf_hcd_cancelled == 512u * (unsigned)n); CANCEL(1, 2); assert(frf_hcd_cancelled == 512u * (unsigned)n); run(9); assert(!events && !used());
        CANCEL(1, 2); assert(!frf_hcd_cancelled);
        dev[1].data = 1; assert(IN(1, 512)); run(9); assert(done(512));
        dev[1].room = 1; assert(OUT(1, 512)); run(9); assert(done(512));
    }
}
static void progress(void)                        /* how far one under way is, looked at in every state, only goes up and changes nothing */
{
    for (int s = 0; s < 2; s++) for (int ep = 0; ep < 2; ep++) {
        memset(&_hcd_data, 0, sizeof _hcd_data); memset(regs.channel, 0, sizeof regs.channel); memset(dev, 0, sizeof dev); set_up(s);
        const uint32_t size = s ? 64 : 512, all = 2048; uint32_t last_ = 0; const uint8_t e = ep ? 2 : 0x81;
        assert(ep ? OUT(1, (uint16_t)all) : IN(1, 2048));
        for (uint32_t n = 1; n <= all / size; n++) {
            *(ep ? &dev[1].room : &dev[1].data) = 1;
            for (int t = 0; t < 40 && used(); t++) { const uint32_t m = frf_hcd_moved(1, e); assert(m <= n * size && (!used() || m >= last_)); last_ = m; if (t & 1) step(); run(1); }
            if (n < all / size) assert(frf_hcd_moved(1, e) == n * size);
        }
        run(9); assert(done((int)all) && !used() && !frf_hcd_moved(1, e));
    }
}
static void long_writes(void)                     /* every packet arrives, once and in order: with refusals, bad ones, and after a cancel */
{
    static const int size[] = { 0, 1, 63, 64, 65, 128, 200, 512, 1000, 2048 };
    static const uint8_t ask[8] = { 0x21, 9, 0, 0, 0, 0, 200, 0 };
    for (int s = 0; s < 2; s++) {
        memset(&_hcd_data, 0, sizeof _hcd_data); memset(regs.channel, 0, sizeof regs.channel); memset(dev, 0, sizeof dev); set_up(s); open_ep(1, 0x04, INTR, 64);
        for (int i = 0; i < 2048; i++) buf[i] = (uint8_t)(i * 7 + (i >> 8));
        for (int kind = 0; kind < 3; kind++) for (unsigned k = 0; k < sizeof size / sizeof *size; k++) for (int trouble = 0; trouble < 3; trouble++) {
            const int n = size[k]; nsent = 0; dev[1].room = trouble ? 0 : 99;
            if (kind == 1 && n > 200) continue;
            if (kind == 2 && (trouble == 2 || (trouble && !s))) continue;         /* only what a hub translates */
            if (kind == 1) { assert(hcd_setup_send(0, 1, ask)); run(9); assert(done(8)); assert(hcd_edpt_xfer(0, 1, 0, buf, (uint16_t)n)); }
            else assert(hcd_edpt_xfer(0, 1, kind ? 4 : 2, buf, (uint16_t)n));
            for (int t = 0; t < 3000 && !events; t++) { if (trouble && t % 7 == 0) dev[1].room = 1; if (trouble == 2 && t % 11 == 0) dev[1].broken = 1; run(1); }
            assert(done(n) && !used() && nsent == n && !memcmp(sent, buf, (size_t)n)); dev[1].broken = 0;
        }
        const int m = s ? 64 : 512;
        for (int got = 0; got < 4; got++) for (int t = 0; t < 12; t++) {       /* cancelled in between: what is said to have gone has gone */
            nsent = 0; dev[1].room = got; assert(OUT(1, 2000)); run(40 + t); assert(hcd_edpt_abort_xfer(0, 1, 2)); assert(frf_hcd_cancelled == (unsigned)(got * m > 2000 ? 2000 : got * m) && nsent == (int)frf_hcd_cancelled);
            run(9); assert(!events && !used()); nsent = 0; dev[1].room = 99; assert(OUT(1, 300)); run(60); assert(done(300) && nsent == 300 && !memcmp(sent, buf, 300)); dev[1].room = 0;
        }
    }
}
static void pauses(void)                          /* one that waits gives its channel back, at any moment, and goes on later: no byte lost, none twice */
{
    static const int size[] = { 0, 1, 64, 200, 512, 1024, 2000, 2048 };
    for (int s = 0; s < 2; s++) for (int ep = 0; ep < 2; ep++) for (unsigned k = 0; k < sizeof size / sizeof *size; k++) for (int t = 0; t < 60; t++) {
        const int n = size[k], m = s ? 64 : 512; int taken = 0, still = 0;
        if (ep == 0 && !n) continue;
        memset(&_hcd_data, 0, sizeof _hcd_data); memset(regs.channel, 0, sizeof regs.channel); memset(dev, 0, sizeof dev); set_up(s); events = nsent = 0;
        if (ep) for (int i = 0; i < 2048; i++) buf[i] = (uint8_t)(i * 7 + (i >> 8));
        dev[1].hub = dev[1].count = 1; halt_after = 1 + t % 4;
        int left = n / m + (ep ? n % m || !n : n < 2048 || n % m); dev[1].last = n == 2048 ? m : n % m;       /* its packets; a read asks for all there is room for */
        assert(ep ? OUT(1, (uint16_t)n) : IN(1, 2048)); run(t / 4);
        for (int r = 0; r < 4000 && !events; r++) {
            if (left && r % 9 == t % 9) { left--; if (ep) dev[1].room++; else { dev[1].data++; dev[1].last = left || n == 2048 ? m : n % m; } }
            if (r % 13 == t % 13 && frf_hcd_pause(1, ep ? 2 : 0x81)) {
                assert(!used() && !frf_hcd_pause(2, 2)); taken++; const uint32_t was = frf_hcd_moved(1, ep ? 2 : 0x81); const int b = dev[1].bytes;
                assert((int)was == b && !hcd_edpt_xfer(0, 1, ep ? 2 : 0x81, other, 64)); run(5); assert(!events && !used() && dev[1].bytes == b && !dev[1].kept);
                assert(frf_hcd_resume(1, ep ? 2 : 0x81) == 1 && used() == 1 && frf_hcd_moved(1, ep ? 2 : 0x81) == was); still++;
            }
            run(1);
        }
        run(5); assert(done(n) && !used() && dev[1].bytes == n && !left && (taken || n < 2 * m || t % 13 > 9)); (void)still;
        for (int i = 0; i < n; i++) assert((ep ? sent : buf)[i] == (uint8_t)(i * 7 + (i >> 8)));
        dev[1].count = dev[1].hub = 0; dev[1].data = dev[1].room = 1; assert(ep ? OUT(1, (uint16_t)m) : IN(1, (uint16_t)m)); run(30); assert(done(m));      /* the toggle is right */
    }
    halt_after = 3;
    for (int s = 0; s < 2; s++) for (int how = 0; how < 3; how++) for (int t = 0; t < 30; t++) {       /* cancelled, closed, while it is paused or about to be */
        memset(&_hcd_data, 0, sizeof _hcd_data); memset(regs.channel, 0, sizeof regs.channel); memset(dev, 0, sizeof dev); set_up(s); events = 0;
        const int m = s ? 64 : 512; dev[1].data = 2; assert(IN(1, 2048)); run(40); assert(used() == 1); int p = 0;
        for (int i = 0; i <= t && !p; i++) { p = frf_hcd_pause(1, 0x81); if (!p && how != 1) run(1); }
        if (how < 2) { CANCEL(1, 0x81); assert(frf_hcd_cancelled == 2u * (unsigned)m); assert(frf_hcd_resume(1, 0x81) < 0); } else hcd_device_close(0, 1);
        run(30); assert(!events && !used()); dev[1].data = 1;
        if (how == 2) { open_ep(1, 0x81, BULK, m); dev[1].toggle_in = 0; }
        assert(IN(1, (uint16_t)m)); run(30); assert(done(m) && !used());
    }
    memset(&_hcd_data, 0, sizeof _hcd_data); memset(regs.channel, 0, sizeof regs.channel); memset(dev, 0, sizeof dev); set_up(0); events = 0;      /* no channel is free */
    assert(IN(1, 512)); while (!frf_hcd_pause(1, 0x81)) run(1); for (int a = 0; a < 4; a++) { assert(hcd_edpt_xfer(0, (uint8_t)(2 + a), 0x81, other, 512)); assert(hcd_edpt_xfer(0, (uint8_t)(2 + a), 2, other, 512)); }
    assert(frf_hcd_resume(1, 0x81) == 0); assert(hcd_edpt_abort_xfer(0, 2, 2)); assert(frf_hcd_resume(1, 0x81) == 1); dev[1].data = 1; run(9); assert(done(512));
}
static void last_moment(void)                     /* a packet comes while the channel is being switched off */
{
    set_up(0);
    for (int size = 512; size <= 1024; size += 512) {
        assert(IN(1, (uint16_t)size)); run(9); dev[1].data = late = 1; CANCEL(1, 0x81); assert(!late);
        run(9); assert(clean(buf) && !events && !used());
        dev[1].data = 1; assert(IN(1, 512)); run(9); assert(done(512));
    }
}
static void slow_halt(void)                       /* a channel that takes long to stop must not stop the USB core of Pi4000 */
{
    set_up(0); halt_after = 400; assert(IN(1, 512)); assert(OUT(1, 512)); run(9); uint32_t t = ms;
    CANCEL(1, 0x81); CANCEL(1, 2); assert(ms - t < 10);
    assert(!IN(1, 512) && !OUT(1, 512)); run(500); assert(!events && !used()); halt_after = 3;
    dev[1].data = 1; assert(IN(1, 512)); run(9); assert(done(512));
    dev[1].room = 1; assert(OUT(1, 512)); run(9); assert(done(512));
}
static void others(void)                          /* what else is under way stays under way */
{
    set_up(0); for (int a = 1; a < 8; a++) assert(hcd_edpt_xfer(0, (uint8_t)a, 0x81, a == 3 ? buf : other, 512));
    run(9); CANCEL(3, 0x81); run(9); assert(used() == 6 && !events);
    dev[6].data = 1; run(9); assert(last.dev_addr == 6 && done(512) && used() == 5 && clean(buf) && other[0] == 0xda);
    dev[3].data = 1; run(9); assert(dev[3].data == 1 && clean(buf) && "a halt left over started it again");
    assert(hcd_edpt_abort_xfer(0, 6, 0x81)); run(9); assert(used() == 5 && !events);     /* nothing to cancel */
}
static void close_it(void)                        /* the device goes: closed while under way, or right after */
{
    for (int first = 0; first < 2; first++) for (int i = 0; i < 20; i++) {
        memset(&_hcd_data, 0, i ? 0 : sizeof _hcd_data); if (!i) set_up(0);
        else { open_ep(1, 0, 0, 64); open_ep(1, 0x81, BULK, 512); open_ep(1, 2, BULK, 512); }
        assert(IN(1, 512)); assert(OUT(1, 512)); run(9);
        if (first) { CANCEL(1, 0x81); CANCEL(1, 2); }
        hcd_device_close(0, 1); run(30); assert(!events && !used());
        int n = 0; for (int e = 0; e < CFG_TUH_DWC2_ENDPOINT_MAX; e++) n += _hcd_data.edpt[e].hcchar_bm.enable;
        assert(n == 18 && "endpoint lost"); dev[1].toggle_in = dev[1].toggle_out[2] = 0;
    }
}
static void keyboard(void)                        /* interrupt endpoints stop by themselves, as before */
{
    for (int s = 0; s < 2; s++) for (int t = 0; t < 200; t++) {
        memset(&_hcd_data, 0, sizeof _hcd_data); memset(regs.channel, 0, sizeof regs.channel); memset(dev, 0, sizeof dev); set_up(s);
        open_ep(1, 0x83, INTR, 8); assert(hcd_edpt_xfer(0, 1, 0x83, buf, 8)); run(t); if (t & 1) step();
        CANCEL(1, 0x83); run(20); assert(!events && !used());
        dev[1].data = 1; assert(hcd_edpt_xfer(0, 1, 0x83, buf, 8)); run(200); assert(done(8) && buf[7] == 0xda && !used());
    }
}

int main(void)
{
    static const struct { const char *name; void (*f)(void); } t[] = {
        { "bulk in", bulk_in }, { "bulk out", bulk_out }, { "at once", at_once }, { "control", control }, { "split", split }, { "just done", just_done },
        { "part", part }, { "progress", progress }, { "long writes", long_writes }, { "pauses", pauses }, { "last moment", last_moment }, { "slow halt", slow_halt }, { "others", others }, { "close", close_it }, { "keyboard", keyboard } };
    int bad = 0;
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        int st; fflush(stdout); pid_t p = fork();
        if (!p) { alarm(10); t[i].f(); _exit(0); }
        if (p < 0 || waitpid(p, &st, 0) != p || st) { printf("FAILED: %s\n", t[i].name); bad = 1; }
    }
    if (!bad) puts("cancelling USB transfers on a Pi 3: ok");
    return bad;
}
