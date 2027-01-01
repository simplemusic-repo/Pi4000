/* vhub.h - pi4000usb.device: the hub the Amiga's USB stack sees.
 *
 * It does not exist: a stack wants a root hub, and this one answers like a USB
 * 2.0 hub with one port for each of the kernel's (bm_usbpass.h: 1-4 the
 * sockets, 5-12 what hangs behind a hub in one of them). Plain C, no AmigaOS:
 * tests/test_usb_vhub.c runs it on the PC.
 *
 * A port shows a device only after the stack has acknowledged that the one
 * before is gone. Stacks compare "something is connected" with what they know;
 * a quick change to another device would go unnoticed. And only a change that the
 * stack has read can be acknowledged: with a real hub, one that comes between
 * reading and acknowledging is lost.
 *
 * SPDX-License-Identifier: MIT */
#ifndef VHUB_H
#define VHUB_H
#include "../../machine/arm/bm_usbpass.h"

#define VHUB_STALL (-1)

/* wPortStatus, wPortChange (USB 2.0, 11.24.2.7) */
enum { VHUB_CONNECTION = 1, VHUB_ENABLE = 2, VHUB_SUSPEND = 4, VHUB_RESET = 0x10,
       VHUB_POWER = 0x100, VHUB_LOW = 0x200, VHUB_HIGH = 0x400 };

struct vhub_port {
    uint32_t there, shown;            /* the arrival in this port, and the one the stack sees; 0: none */
    uint32_t speed;
    uint16_t status, change;          /* status: without CONNECTION and the speed */
    uint8_t read;                     /* the stack has read the last change of CONNECTION */
    uint8_t address;                  /* what the stack calls its device, while ENABLE is set; the real one is the kernel's. 0: none yet */
    uint8_t resets;                   /* counts them: which one is over? */
    uint8_t silent;                   /* the device did not answer the last one. RESET stays set; the stack may try again */
};
struct vhub {
    uint8_t address, configured;
    uint8_t reset_port;               /* its device is the one at address 0, until it gets another one. 0: none */
    uint16_t fresh;                   /* bit 0: port 1. Reset asked for, the kernel has to be told */
    struct vhub_port port[USBP_PORTS];
};

static const uint8_t vhub_device[18] = {
    18, 1, 0x00, 0x02, 9, 0, 1, 64,   /* USB 2.0, a hub with one translator, 64 bytes */
    0, 0, 0, 0,                       /* no maker's number: it is never on a real bus */
    0x00, 0x01, 1, 2, 0, 1 };
static const uint8_t vhub_config[25] = {
    9, 2, 25, 0, 1, 1, 0, 0xe0, 0,                     /* powered by itself */
    9, 4, 0, 0, 1, 9, 0, 0, 0,
    7, 5, 0x81, 3, (USBP_PORTS + 8) / 8, 0, 12 };      /* the changed ports */
static const uint8_t vhub_hub[7 + 2 * ((USBP_PORTS + 8) / 8)] = {
    sizeof vhub_hub, 0x29, USBP_PORTS, 0x11, 0x00,     /* power for each port, over-current not seen */
    10, 0, 0, 0, 0xff, 0xff };                         /* 20 ms after power on */
_Static_assert((USBP_PORTS + 8) / 8 == 2, "vhub_hub's last lines");

/* What the stack may see of a port has changed */
static void vhub_show(struct vhub_port *p)
{
    const int on = p->status & VHUB_POWER;
    if (p->shown && (!on || p->shown != p->there)) {
        p->shown = 0;
        p->status &= VHUB_POWER;
        p->change |= VHUB_CONNECTION;
        p->read = 0;
    }
    if (on && !p->shown && p->there && !(p->change & VHUB_CONNECTION)) {
        p->shown = p->there;
        p->change |= VHUB_CONNECTION;
        p->read = 0;
    }
}

/* From the kernel's list. It writes connected last, and counts "changes" after that:
   what is caught half written here comes again. */
static void vhub_sync(struct vhub *h, const volatile struct usbp_port *from)
{
    for (uint32_t i = 0; i < USBP_PORTS; i++) {
        struct vhub_port *p = &h->port[i];
        const uint32_t connected = from[i].connected;
        p->speed = from[i].speed;
        p->there = connected ? from[i].arrival : 0;
        vhub_show(p);
    }
}

/* A bus reset, and at the start: what is plugged in stays known */
static void vhub_reset(struct vhub *h)
{
    h->address = h->configured = h->reset_port = 0; h->fresh = 0;
    for (uint32_t i = 0; i < USBP_PORTS; i++) h->port[i].shown = h->port[i].status = h->port[i].change = 0;
}

/* Is it the hub that has this address? After it has got one, 0 is the device in reset_port. */
static int vhub_is(const struct vhub *h, uint32_t address) { return address == h->address; }
/* The port of the device that has this address, 0: none */
static uint32_t vhub_find(const struct vhub *h, uint32_t address)
{
    for (uint32_t i = 0; i < USBP_PORTS; i++) {
        const struct vhub_port *p = &h->port[i];
        if (p->shown && p->status & VHUB_ENABLE && p->address == address && (address || h->reset_port == i + 1u)) return i + 1u;
    }
    return 0;
}
/* SET_ADDRESS to a device: only noted */
static int vhub_set_address(struct vhub *h, uint32_t port, uint32_t address)
{
    if (!address || address > 127 || address == h->address) return VHUB_STALL;
    for (uint32_t i = 0; i < USBP_PORTS; i++) if (h->port[i].address == address) h->port[i].address = 0;
    h->port[port - 1].address = (uint8_t)address;
    return 0;
}
/* The kernel has made the port's device as fresh as after plugging in, or (good is 0) it did not
   answer. That reset does not end: a stack gives up after a while and turns the port off. A port that
   is only not enabled would make Neptune turn a slow device's power off and on, and that looks like
   a new device here, again and again. */
static void vhub_reset_done(struct vhub *h, uint32_t port, uint32_t resets, int good)
{
    struct vhub_port *p = &h->port[port - 1];
    if (!p->shown || !(p->status & VHUB_RESET) || p->resets != resets) return;
    if (!good) { p->silent = 1; return; }
    p->status = VHUB_POWER | VHUB_ENABLE;
    p->change |= VHUB_RESET;
    p->address = 0;
    h->reset_port = (uint8_t)port;
}

static uint32_t vhub_status(const struct vhub_port *p)          /* change << 16 | status */
{
    uint32_t s = p->status;
    if (p->shown) s |= VHUB_CONNECTION | (p->speed == USBP_LOW ? VHUB_LOW : p->speed == USBP_HIGH ? VHUB_HIGH : 0);
    return (uint32_t)p->change << 16 | s;
}

/* The hub's interrupt endpoint: how many bytes, 0: nothing has changed, wait */
static int vhub_changes(const struct vhub *h, uint8_t *to, uint32_t length)
{
    uint32_t bits = 0;
    const uint32_t n = length < 2 ? length : 2;
    for (uint32_t i = 0; i < USBP_PORTS; i++) if (h->port[i].change) bits |= 2u << i;
    if (!bits || !h->configured) return 0;
    for (uint32_t i = 0; i < n; i++) to[i] = (uint8_t)(bits >> 8 * i);
    return (int)n;
}

static int vhub_port_feature(struct vhub *h, uint32_t port, uint32_t feature, int set)
{
    struct vhub_port *p;
    if (!port || port > USBP_PORTS) return VHUB_STALL;
    p = &h->port[port - 1];
    if (!set && feature >= 16 && feature <= 20) {               /* C_PORT_...: seen */
        if (feature == 16 && !p->read) return 0;
        p->change &= (uint16_t)~(1u << (feature - 16));
        vhub_show(p);
        return 0;
    }
    switch (feature) {
    case 1:                                                     /* PORT_ENABLE: only a reset sets it */
        if (!set) p->status &= (uint16_t)~(VHUB_ENABLE | VHUB_SUSPEND | VHUB_RESET);
        return 0;
    case 2:                                                     /* PORT_SUSPEND: only told, the device goes on */
        if (set && p->status & VHUB_ENABLE) p->status |= VHUB_SUSPEND;
        if (!set && p->status & VHUB_SUSPEND) { p->status &= (uint16_t)~VHUB_SUSPEND; p->change |= VHUB_SUSPEND; }
        return 0;
    case 4:                                                     /* PORT_RESET: vhub_reset_done() ends it */
        if (!set) return VHUB_STALL;
        if (p->shown && (!(p->status & VHUB_RESET) || p->silent)) {
            p->status = VHUB_POWER | VHUB_RESET;
            p->silent = 0;
            p->resets++;
            h->fresh |= (uint16_t)(1u << (port - 1));
        }
        return 0;
    case 8:                                                     /* PORT_POWER */
        p->status = set ? p->status | VHUB_POWER : 0;
        vhub_show(p);
        return 0;
    }
    return VHUB_STALL;
}

/* A control request to the hub: the length of the answer, or VHUB_STALL */
static int vhub_control(struct vhub *h, const uint8_t s[8], uint8_t *to, uint32_t length)
{
    static const uint8_t names[2][22] = { { 14, 3, 'P', 0, 'i', 0, '4', 0, '0', 0, '0', 0, '0', 0 },
                                          { 20, 3, 'A', 0, 'm', 0, 'i', 0, 'g', 0, 'a', 0, ' ', 0, 'U', 0, 'S', 0, 'B', 0 } };
    static const uint8_t english[4] = { 4, 3, 9, 4 };
    const uint32_t value = s[2] | (uint32_t)s[3] << 8, index = s[4] | (uint32_t)s[5] << 8, want = s[6] | (uint32_t)s[7] << 8;
    const uint8_t *a = 0;
    uint8_t b[4] = { 0, 0, 0, 0 };
    uint32_t n = 0, v;
    switch ((uint32_t)s[0] << 8 | s[1]) {
    case 0x8006:                                                /* GET_DESCRIPTOR */
        if (value == 0x100) { a = vhub_device; n = sizeof vhub_device; }
        else if (value == 0x200) { a = vhub_config; n = sizeof vhub_config; }
        else if (value == 0x300) { a = english; n = sizeof english; }
        else if (value == 0x301 || value == 0x302) { a = names[value - 0x301]; n = a[0]; }
        else return VHUB_STALL;
        break;
    case 0xa006:                                                /* the hub's; some leave the type out */
        if (value >> 8 != 0x29 && value) return VHUB_STALL;
        a = vhub_hub; n = sizeof vhub_hub;
        break;
    case 0x8000: b[0] = 1; a = b; n = 2; break;                 /* GET_STATUS: powered by itself */
    case 0x8100: case 0x8200: a = b; n = 2; break;
    case 0xa000: a = b; n = 4; break;                           /* the hub itself is always fine */
    case 0xa300:
        if (!index || index > USBP_PORTS) return VHUB_STALL;
        v = vhub_status(&h->port[index - 1]);
        for (int i = 0; i < 4; i++) b[i] = (uint8_t)(v >> 8 * i);
        a = b; n = 4;
        if (want >= 4 && length >= 4) h->port[index - 1].read = 1;
        break;
    case 0x8008: b[0] = h->configured; a = b; n = 1; break;
    case 0x810a: a = b; n = 1; break;                           /* GET_INTERFACE */
    case 0x0005:                                                /* SET_ADDRESS */
        if (value > 127) return VHUB_STALL;
        h->address = (uint8_t)value;
        return 0;
    case 0x0009:
        if (value > 1) return VHUB_STALL;
        h->configured = (uint8_t)value;
        return 0;
    case 0x010b: return value || index ? VHUB_STALL : 0;        /* SET_INTERFACE */
    case 0x0001: case 0x0003: case 0x0201:                      /* remote wakeup, an endpoint's halt */
    case 0x2001: case 0x2003:                                   /* the hub's own changes: it has none */
    case 0x2308: case 0x2309: case 0x230b: return 0;            /* the translator: the kernel looks after the real one */
    case 0x2301: return vhub_port_feature(h, index & 0xff, value, 0);
    case 0x2303: return vhub_port_feature(h, index & 0xff, value, 1);
    default: return VHUB_STALL;
    }
    if (n > want) n = want;
    if (n > length) n = length;
    for (uint32_t i = 0; i < n; i++) to[i] = a[i];
    return (int)n;
}

#endif
