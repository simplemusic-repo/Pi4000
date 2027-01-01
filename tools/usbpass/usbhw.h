/* usbhw.h - the interface between a USB stack for AmigaOS (Poseidon 4, Neptune)
 * and a driver in DEVS:USBHardware, as usbhardware.doc describes it.
 * SPDX-License-Identifier: MIT */
#ifndef USBHW_H
#define USBHW_H
#ifndef USBHW_ONLY_NUMBERS            /* a test on the PC */
#include "../bmhd/amiga.h"

struct UsbIO {                        /* its first version: older stacks end here */
    struct IORequest req;
    UWORD flags, state, dir, address, endpoint, maxpkt;
    ULONG actual, length;
    UBYTE *data;
    UWORD interval;
    ULONG naktimeout;                 /* ms, with UF_NAKTIMEOUT */
    UBYTE setup[8];                   /* as on the bus */
    APTR user;
    UWORD exterror;
};
_Static_assert(__builtin_offsetof(struct UsbIO, flags) == 32 && __builtin_offsetof(struct UsbIO, actual) == 44, "UsbIO");
_Static_assert(__builtin_offsetof(struct UsbIO, setup) == 62 && sizeof(struct UsbIO) == 76, "UsbIO");

#define CMD_RESET 1
enum { UH_SUSPEND = CMD_STOP, UH_OPER = CMD_START,
       UH_QUERY = 9, UH_BUSRESET, UH_RESUME, UH_CONTROL, UH_ISO, UH_INT, UH_BULK };
#endif
enum { UD_SETUP, UD_OUT, UD_IN };
enum { UF_LOWSPEED = 1, UF_HIGHSPEED = 2, UF_NOSHORTPKT = 4, UF_NAKTIMEOUT = 8, UF_ALLOWRUNT = 16 };
enum { US_OPERATIONAL = 1, US_RESUMING = 2, US_SUSPENDED = 4, US_RESET = 8 };
enum { UE_OK, UE_OFFLINE, UE_NAK, UE_HOST, UE_STALL, UE_TOOLARGE, UE_GONE, UE_OVERFLOW,
       UE_CRC, UE_RUNT, UE_NAKTIMEOUT, UE_BADPARAMS };          /* UE_GONE: UHIOERR_TIMEOUT, "device gone" */
#define IOERR_ABORTED  (-2)
#define IOERR_UNITBUSY (-6)

#define UA(n) (0x80000000u + 0x4711u + (n))
enum { UA_STATE = 0x01, UA_MAKER = 0x10, UA_PRODUCT, UA_VERSION, UA_REVISION, UA_ABOUT, UA_COPYRIGHT,
       UA_INTERFACE = 0x20, UA_CAPS = 0x21 };
#define UC_USB20 1u

#endif
