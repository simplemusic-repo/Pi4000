/* Pi4000: the memory the Amiga's USB driver (pi4000usb.device,
 * tools/usbpass) and the kernel share. The Amiga puts requests for devices in its sockets
 * (usbamiga=) into one ring, the kernel (bm_usbrelay.h) puts one completion for
 * each into the other. Setup packets are bytes as USB has them; everything else
 * is 32-bit fields, big-endian on both sides.
 *
 * The ring counters only count up; an entry is counter % USBP_RING. A driver has
 * at most USBP_RING requests open, so the completions always have room.
 *
 * SPDX-License-Identifier: MIT */
#ifndef BM_USBPASS_H
#define BM_USBPASS_H
#include <stdint.h>

#define USBP_MAGIC    0x55534250u     /* "USBP" */
#define USBP_VERSION  1u
#define USBP_PORTS    12u             /* 1-4 are the sockets, 5-12 what hangs behind a hub in one, and the Ethernet chip */
#define USBP_RING     64u
#define USBP_BUFS     32u
#define USBP_BUF      16384u          /* the most one request moves; a control request: USBP_CTL */
#define USBP_CTL      4096u
#define USBP_PACKETS  512u            /* ... and the most packets */
#define USBP_SLACK    1024u           /* behind every buffer, for a device that sends too much */

enum { USBP_LOW = 1, USBP_FULL = 2, USBP_HIGH = 3 };
enum { USBP_CONTROL = 0, USBP_BULK = 2, USBP_INTERRUPT = 3 };       /* as in an endpoint descriptor */
enum { USBP_XFER = 1,                 /* move data */
       USBP_CANCEL = 2,               /* the open request with this id and port; has no completion of its own */
       USBP_FRESH = 3 };              /* the port's device as after plugging in: transfers ended, not configured */
enum { USBP_OK = 0,                   /* actual may be less than length */
       USBP_STALL = 1, USBP_ERROR = 2, USBP_OVERFLOW = 3,
       USBP_TIMEOUT = 4,              /* nothing for timeout_ms; actual: what had been moved */
       USBP_CANCELLED = 5,            /* by USBP_CANCEL, or by a new configuration or interface setting */
       USBP_GONE = 6,                 /* unplugged, or another device is there now */
       USBP_BADREQ = 7 };             /* the request makes no sense; nothing was sent */

struct usbp_port { uint32_t connected, speed, arrival, socket; };    /* arrival: counts what is plugged in here */

struct usbp_req {                     /* 64 bytes */
    uint32_t op, id;                  /* id: the driver's, comes back in the completion */
    uint32_t port, arrival;           /* 1 ..., and the arrival the driver means */
    uint32_t ep, type;                /* endpoint address with 0x80 for in; 0: control */
    uint32_t maxpkt, interval;        /* from the endpoint descriptor; interval as there */
    uint32_t timeout_ms;              /* without a packet, while the device is asked; 0: no limit. A control request: for all of it, 0 is the longest there is */
    uint32_t buffer, length;          /* 0 ... USBP_BUFS - 1 */
    uint8_t  setup[8];                /* control: its wLength is length */
    uint32_t pad[3];
};
struct usbp_done { uint32_t id, status, actual, pad; };

struct usbp_shared {
    uint32_t magic, version, session; /* kernel; a new session at every Amiga reset */
    uint32_t ready;                   /* kernel: = session when the driver may start */
    uint32_t req_head, done_tail;     /* the Amiga's: requests written, completions read */
    uint32_t req_tail, done_head;     /* the kernel's */
    uint32_t changes;                 /* kernel: ++ after every change of a port */
    uint32_t irq;                     /* the Amiga's: 1, PORTS interrupt for completions and changes */
    uint32_t pad[54];
    struct usbp_port port[USBP_PORTS];
    struct usbp_req  req[USBP_RING];
    struct usbp_done done[USBP_RING];
    uint8_t pad2[2624];               /* the buffers start on a page */
    uint8_t data[USBP_BUFS][USBP_BUF + USBP_SLACK];
};
_Static_assert(sizeof(struct usbp_req) == 64 && sizeof(struct usbp_done) == 16, "usbpass rings");
_Static_assert(__builtin_offsetof(struct usbp_shared, port) == 256 && __builtin_offsetof(struct usbp_shared, data) == 8192, "usbpass layout");

#endif
