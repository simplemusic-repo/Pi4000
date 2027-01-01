/* Pi4000: USB sockets for the Amiga on a Pi 3 (usbamiga= in bm-amiga.ini).
 *
 * What is plugged into such a socket gets its USB address and is asked who it
 * is, no more: no driver of Pi4000 sees it, and it is not configured. That is
 * how a USB stack on the Amiga wants to find it. Hubs are Pi4000's in every
 * socket - what hangs behind one is held device by device.
 *
 * All of this runs on core 1, in the TinyUSB task. The choice is read once,
 * when USB starts. tests/test_pi3_usbown.c runs it with the real usbh.c.
 *
 * SPDX-License-Identifier: MIT */
#include "tusb.h"
#include "bm_usbown.h"
#include "frf_usb_own.h"
#include "frf_usb_relay.h"

extern void kprintf(const char *format, ...);
extern volatile uint32_t bm_usb_own_want;            /* bm_cfg.c */

#define HELD_MAX 8                                   /* of TinyUSB's 16 addresses: the others stay Pi4000's */

/* Pi 3 Model B: the hub on the board is the only thing on the controller. Its
   port 1 is the Ethernet chip, 2 to 5 are the sockets. */
static const struct usbown_socket pi3b[4] = { { 1, 2, 0 }, { 1, 3, 0 }, { 1, 4, 0 }, { 1, 5, 0 } };
static const struct usbown_socket pi3b_eth = { 1, 1, 0 };

static const struct usbown_socket *sockets;
static int nsockets;
static const struct usbown_socket *ethernet;         /* 0: this board has none on USB */
static uint32_t amiga;                               /* the Amiga's, as in bm_usbown.h */
static uint8_t held[HELD_MAX];                       /* USB addresses, 0: free */
static uint32_t found;

void frf_usb_own_start(uint32_t revision)
{
    const uint32_t want = bm_usb_own_want;
    const int new_style = (revision >> 23) & 1u;
    sockets = 0; nsockets = 0; ethernet = 0;
    if (new_style && ((revision >> 4) & 0xffu) == 0x08u) { sockets = pi3b; nsockets = 4; ethernet = &pi3b_eth; }
    amiga = usbown_limit(want, nsockets, 1) | (ethernet ? want & USBOWN_ETH_BIT : 0);
    if (want && !nsockets) kprintf("[USB-OWN] usbamiga=: not on this board (%08x)\n", revision);
    else if (want) {
        char t[USBOWN_TEXT];
        usbown_text(amiga, t);
        kprintf("[USB-OWN] sockets for the Amiga: %s%s\n", t, amiga != want ? " (not all that were asked for)" : "");
    }
}

/* From the device up to the hub on the board. The route as in usbown_socket(). */
static int route_of(uint8_t daddr, uint32_t *route, int *root)
{
    tuh_bus_info_t b;
    int depth = 0;
    *route = 0;
    while (tuh_bus_info_get(daddr, &b) && b.hub_addr) {
        if (++depth > CFG_TUH_HUB) return -1;        /* more hubs in a row than there can be */
        *route = *route << 4 | (b.hub_port & 15u);
        daddr = b.hub_addr;
    }
    *root = b.rhport + 1;
    return depth;
}

int frf_usb_hold(uint8_t daddr, uint8_t device_class)
{
    uint32_t route;
    int root = 0, depth, s, i;
    uint16_t vid, pid;
    if (device_class == TUSB_CLASS_HUB) return FRF_USB_OURS;
    depth = route_of(daddr, &route, &root);
    if (depth < 0) return FRF_USB_OURS;
    s = usbown_socket(sockets, nsockets, root, route, depth);
    if (!s && ethernet && usbown_socket(ethernet, 1, root, route, depth)) s = USBOWN_ETH;
    (void)tuh_vid_pid_get(daddr, &vid, &pid);
    if (!s || !(amiga >> (s - 1) & 1u)) {
        kprintf("[USB-OWN] %04x:%04x addr=%u route=%x socket=%u: Pi4000\n", vid, pid, daddr, route, s);
        return FRF_USB_OURS;
    }
    for (i = 0; i < HELD_MAX && held[i]; i++) ;
    if (i == HELD_MAX) {
        kprintf("[USB-OWN] %04x:%04x route=%x socket=%u: too many devices for the Amiga\n", vid, pid, route, s);
        return FRF_USB_REFUSE;
    }
    held[i] = daddr;
    found++;
    frf_usb_relay_plug(daddr, s, depth > 1);
    kprintf("[USB-OWN] %04x:%04x addr=%u route=%x socket=%u: held for the Amiga\n", vid, pid, daddr, route, s);
    return FRF_USB_HOLD;
}

void frf_usb_own_gone(uint8_t daddr)
{
    for (int i = 0; i < HELD_MAX; i++) if (daddr && held[i] == daddr) { frf_usb_relay_unplug(daddr); held[i] = 0; }
}

int frf_usb_own_is_held(uint8_t daddr)
{
    for (int i = 0; i < HELD_MAX; i++) if (daddr && held[i] == daddr) return 1;
    return 0;
}

uint32_t frf_usb_own_found(void) { return found; }
