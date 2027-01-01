/* Pi4000: USB sockets for the Amiga on a Pi 3 (frf_usb_own.c). Core 1 only.
 * SPDX-License-Identifier: MIT */
#ifndef FRF_USB_OWN_H
#define FRF_USB_OWN_H
#include <stdint.h>

/* usbh.c asks for every new device, once its device descriptor is there */
enum { FRF_USB_OURS = 0,         /* Pi4000's: on as always */
       FRF_USB_HOLD,             /* the Amiga's: leave it addressed, not configured */
       FRF_USB_REFUSE };         /* the Amiga's, but there are too many: drop it */
int frf_usb_hold(uint8_t daddr, uint8_t device_class);

void frf_usb_own_start(uint32_t board_revision);     /* before the controller starts */
void frf_usb_own_gone(uint8_t daddr);                /* unplugged */
int frf_usb_own_is_held(uint8_t daddr);
uint32_t frf_usb_own_found(void);                    /* devices held since the start, unplugged ones too */

#endif
