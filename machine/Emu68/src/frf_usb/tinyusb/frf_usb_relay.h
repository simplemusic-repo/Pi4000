/* Pi4000: the Amiga's USB requests on a Pi 3 (frf_usb_relay.c).
 * SPDX-License-Identifier: MIT */
#ifndef FRF_USB_RELAY_H
#define FRF_USB_RELAY_H
#include <stdint.h>

/* core 1 only */
void frf_usb_relay_plug(uint8_t daddr, int socket, int behind_hub);
void frf_usb_relay_unplug(uint8_t daddr);            /* while it can still be cancelled: out of tuh_umount_cb() */
void frf_usb_relay_service(void);                    /* after tuh_task_ext() */

/* any core: the memory shared with the Amiga (struct usbp_shared, zeroed), at every Amiga reset */
struct usbp_shared;
void frf_usb_relay_attach(struct usbp_shared *m);
int frf_usb_relay_uses(const struct usbp_shared *m);

#endif
