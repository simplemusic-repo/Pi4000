/* Pi4000: the Amiga's USB requests on a Pi 3: bm_usbrelay.h on TinyUSB.
 *
 * Runs on core 1 after tuh_task_ext(), never waits. Until something calls
 * frf_usb_relay_attach() (frf_usb_relay_map.c, when usbamiga= names a socket)
 * it only keeps a list of the devices. tests/test_pi3_usbown.c runs it with the real usbh.c.
 *
 * SPDX-License-Identifier: MIT */
#include "tusb.h"
#include "host/hcd.h"
#include "bm_usbrelay.h"
#include "frf_usb_relay.h"

extern void kprintf(const char *format, ...);
extern void aga_virtual_cia_irq(uint16_t bit, int active);              /* aga_glue.c: latches it, any core */
extern bool frf_usbh_control_idle(void);                                /* usbh.c */
extern bool frf_usbh_enumerating(void);
extern int frf_usbh_port_reset(uint8_t daddr);
extern uint32_t frf_hcd_cancelled;                                      /* hcd_dwc2.c */
extern uint16_t frf_hcd_babble;
extern uint32_t frf_hcd_moved(uint8_t daddr, uint8_t ep_addr);
extern int frf_hcd_pause(uint8_t daddr, uint8_t ep_addr);
extern int frf_hcd_resume(uint8_t daddr, uint8_t ep_addr);
extern void frf_hcd_ep_probe(uint8_t daddr, uint8_t ep_addr, uint32_t o[4]);

static struct usbrelay relay;

static void ended(tuh_xfer_t *x)
{
    uint32_t status = USBP_ERROR;
    switch (x->result) {
    case XFER_RESULT_SUCCESS: status = USBP_OK; break;
    case XFER_RESULT_STALLED: status = USBP_STALL; break;
    case XFER_RESULT_TIMEOUT: status = USBP_TIMEOUT; break;
    default:
        if (frf_hcd_babble == (uint16_t)(x->daddr << 8 | x->ep_addr | 0x80u)) status = USBP_OVERFLOW;
    }
    frf_hcd_babble = 0;
    /* a request without data: TinyUSB gives the 8 bytes of its setup packet as the length */
    const uint32_t n = !x->ep_addr && !x->setup->wLength ? 0 : x->actual_len;
    usbrelay_done(&relay, (uint32_t)x->user_data, status, n);
}

static uint32_t usbrelay_hw_now(void) { return tusb_time_millis_api(); }
static int usbrelay_hw_open(uint8_t dev, uint8_t ep, uint8_t type, uint16_t maxpkt, uint8_t interval)
{
    tusb_desc_endpoint_t e = { .bLength = 7, .bDescriptorType = TUSB_DESC_ENDPOINT, .bEndpointAddress = ep, .bInterval = interval };
    e.bmAttributes.xfer = type & 3u;
    e.wMaxPacketSize = tu_htole16(maxpkt);
    return tuh_edpt_open(dev, &e);
}
static void usbrelay_hw_close(uint8_t dev, uint8_t ep) { (void)tuh_edpt_close(dev, ep); }
static int usbrelay_hw_data(uint8_t dev, uint8_t ep, void *buf, uint16_t len, uint32_t tag)
{
    tuh_xfer_t x = { .daddr = dev, .ep_addr = ep, .buflen = len, .buffer = buf, .complete_cb = ended, .user_data = tag };
    return tuh_edpt_xfer(&x);                            /* no: no channel is free, it is tried again */
}
/* Only when it runs at once: one in TinyUSB's queue cannot be cancelled */
static int request(uint8_t dev, const uint8_t setup[8], void *buf, uint32_t tag)
{
    tusb_control_request_t r;
    tuh_xfer_t x = { .daddr = dev, .ep_addr = 0, .setup = &r, .buffer = buf, .complete_cb = ended, .user_data = tag };
    if (!tuh_connected(dev)) return -1;
    if (!frf_usbh_control_idle()) return 0;
    memcpy(&r, setup, 8);
    return tuh_control_xfer(&x);
}
static int usbrelay_hw_control(uint8_t dev, const uint8_t setup[8], void *buf, uint32_t tag) { return request(dev, setup, buf, tag); }
static uint32_t usbrelay_hw_moved(uint8_t dev, uint8_t ep) { return frf_hcd_moved(dev, ep); }
static int usbrelay_hw_pause(uint8_t dev, uint8_t ep) { return frf_hcd_pause(dev, ep); }
static int usbrelay_hw_resume(uint8_t dev, uint8_t ep) { return frf_hcd_resume(dev, ep); }
static uint32_t usbrelay_hw_cancel(uint8_t dev, uint8_t ep)
{
    frf_hcd_cancelled = 0;
    (void)tuh_edpt_abort_xfer(dev, ep);
    return tu_edpt_number(ep) ? frf_hcd_cancelled : 0;   /* a control request's: of one of its stages, of no use */
}
static int usbrelay_hw_stopped(uint8_t dev, uint8_t ep)
{
    uint32_t o[4];
    frf_hcd_ep_probe(dev, ep, o);
    return !(o[0] & 4u);
}
static void usbrelay_hw_toggle(uint8_t dev, uint8_t ep) { (void)hcd_edpt_clear_stall(0, dev, ep); }

/* The fast hub that translates for a slow device: the first one on its way up */
static uint8_t translator(uint8_t dev, uint8_t *port)
{
    tuh_bus_info_t b;
    if (!tuh_bus_info_get(dev, &b) || b.speed == TUSB_SPEED_HIGH) return 0;
    for (int i = 0; i < CFG_TUH_HUB && b.hub_addr; i++) {
        const uint8_t hub = b.hub_addr;
        *port = b.hub_port;
        if (!tuh_bus_info_get(hub, &b)) return 0;
        if (b.speed == TUSB_SPEED_HIGH) return hub;
    }
    return 0;
}
/* USB 2.0, 11.24.2.3 */
static int usbrelay_hw_clear(uint8_t dev, uint8_t ep, uint8_t type, uint32_t tag)
{
    tusb_desc_device_t h;
    uint8_t port = 0;
    const uint8_t hub = translator(dev, &port);
    if (!hub) return -1;
    if (!tuh_descriptor_get_device_local(hub, &h) || h.bDeviceProtocol != 2) port = 1;      /* one translator for all its ports */
    const uint32_t v = (ep & 15u) | (uint32_t)dev << 4 | (uint32_t)type << 11 | (ep & 0x80u ? 0x8000u : 0u);
    const uint8_t setup[8] = { 0x23, 8, (uint8_t)v, (uint8_t)(v >> 8), port, 0, 0, 0 };
    return request(hub, setup, 0, tag);
}
static void usbrelay_hw_clear_cancel(uint8_t dev)
{
    uint8_t port, hub = translator(dev, &port);
    if (hub) (void)tuh_edpt_abort_xfer(hub, 0);
}
static int usbrelay_hw_reset(uint8_t dev) { return frf_usbh_port_reset(dev); }
static int usbrelay_hw_resetting(void) { return frf_usbh_enumerating(); }
static void usbrelay_hw_irq(void) { aga_virtual_cia_irq(0x0008u, 1); }                      /* PORTS, level 2 */
static void usbrelay_hw_log(const char *what, uint32_t a, uint32_t b) { kprintf("[USB-RELAY] %s (%x, %x)\n", what, a, b); }

void frf_usb_relay_plug(uint8_t daddr, int socket, int behind_hub)
{
    tuh_bus_info_t b;
    uint32_t speed = USBP_FULL;
    if (tuh_bus_info_get(daddr, &b)) speed = b.speed == TUSB_SPEED_HIGH ? USBP_HIGH : b.speed == TUSB_SPEED_LOW ? USBP_LOW : USBP_FULL;
    if (!usbrelay_plug(&relay, daddr, speed, socket, behind_hub)) kprintf("[USB-RELAY] no port left for addr=%u\n", daddr);
}
void frf_usb_relay_unplug(uint8_t daddr) { usbrelay_unplug(&relay, daddr); }
void frf_usb_relay_service(void) { usbrelay_service(&relay); }

void frf_usb_relay_attach(struct usbp_shared *m)
{
    static uint32_t session;
    usbrelay_attach(&relay, m, ++session);
}
int frf_usb_relay_uses(const struct usbp_shared *m) { return usbrelay_uses(&relay, m); }
