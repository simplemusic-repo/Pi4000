/* pi500.h - Pi4000 on the Raspberry Pi 500 (docs/PI500.md).
 *
 * Only for the Pi 500 kernel (cmake -DAGA_PI5=ON). The shared files call these
 * few functions behind #ifdef AGA_PI5; everything else is in pi500.c and
 * pi500_hvs.h.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef PI500_H
#define PI500_H
#include <stdint.h>

/* For finding faults: 1 shows the kernel's messages on the screen until
   the start picture, blinks the LED three times when the kernel is reached
   and switches it off once all cores run (docs/PI500.md). The messages are in log.txt either way. */
#ifndef PI500_BOOT_TEXT
#define PI500_BOOT_TEXT     0
#endif
/* 1: wait while they are shown, 5 seconds, then 20 in which keys and mouse
   movements appear as text. For tests only, needs PI500_BOOT_TEXT */
#ifndef PI500_BOOT_PAUSE
#define PI500_BOOT_PAUSE    0
#endif

/* Where the devices are. PI500_QEMU: a variant for QEMU's raspi4b, the Pi 4's
   addresses, plain memory for the HVS and the GPIO (scripts/test-pi500-amiga-qemu.sh) */
#ifdef PI500_QEMU
#define PI500_P_TIMER       0xfe003000ul
#define PI500_P_MBOX        0xfe00b000ul
#define PI500_P_PM          0xfe100000ul
#define PI500_P_SD          0xfe300000ul
#define PI500_P_HVS         0x00a00000ul
#define PI500_P_GPIO        0x00a40000ul
#else
#define PI500_P_TIMER       0x107c003000ul
#define PI500_P_MBOX        0x107c013000ul
#define PI500_P_PM          0x107d200000ul
#define PI500_P_SD          0x1000fff000ul                /* its settings at +0x400 */
#define PI500_P_HVS         0x107c580000ul
#define PI500_P_PCIE        0x1000120000ul                /* the port with the RP1 */
#define PI500_P_GPIO        0x107d517000ul                /* registers at +0xc00 */
#endif

/* What the kernel reaches at 0xf2000000 + x as on a Pi 4 (pi500_platform_init) */
#define PI500_IO            0xf2000000ul
#define PI500_AON_GPIO      (PI500_IO + 0x17ffc00ul)      /* +4 data, +8 direction (1 = input) */

/* Memory of our own at fixed places. From 2 MB on, Emu68 uses the physical
   addresses below 16 MB as the Amiga's: Zorro II, ranger RAM, the Kickstart's
   copies at 0xa80000, 0xb00000, 0xe00000, 0xf00000, 0xf80000. Free are 0x80000
   (end of the firmware's) to 2 MB, once the kernel has moved away. */
#define PI500_TABLES        0x100000            /* two pages, pi500_start.h */
#define PI500_MBOX_PHYS     0x00102000ul
/* 96 MB, right behind the moved kernel: a copy of the device tree, until boot()
   has its own. 1 MB, then the address it came from. */
#define PI500_TREE          0x06000000

struct pi500_screen {                  /* the picture the firmware set up, /chosen in the device tree */
    uintptr_t base;                    /* 0: none */
    uint32_t  w, h, pitch;
    int       bytes;                   /* of a pixel: 2 or 4 */
    int       channel;                 /* of the HVS: 0 or 1, the HDMI port */
};
extern struct pi500_screen pi500_screen;

/* The HDMI output as the shared files address devices (0x7e000000 + x is
   PI500_IO + x): free places in the Pi 4's map, pi500_hdmi_map(). Channel 0 is
   the port next to the power socket. */
#define PI500_B_DMA         0x7e010000u
#define PI500_B_PV          0x7e420000u                   /* pixel valves */
#define PI500_B_HDMI        0x7e700000u                   /* as from 0x10_7c700000 */
#define PI500_B_HD          0x7e720000u                   /* MAI, both ports */
#define PI500_B_PV_PORT     (PI500_B_PV + (uint32_t)pi500_screen.channel * 0x1000u)
#define PI500_B_PORT        (PI500_B_HDMI + (uint32_t)pi500_screen.channel * 0x5000u)
#define PI500_B_CORE        (PI500_B_PORT + 0x1400u)
#define PI500_B_PACKETS     (PI500_B_PORT + 0x3800u)      /* 0x24 for each slot */
#define PI500_B_LINE        (0x7e400118u + (uint32_t)pi500_screen.channel * 0x40u)

void pi500_tree(void);                 /* right after dt_parse: picture, memory blocks */
void *pi500_tree_at(void *dtree);      /* where dt_parse can read it */
void pi500_platform_init(void);        /* the devices' addresses, instead of the Pi 4's maps */
void pi500_screen_map(void);
void pi500_start_core(unsigned core, uintptr_t entry_phys);
void pi500_sd_power(void);             /* before every card start: power off and on, 3.3 V */
void pi500_wlan_power(int on);         /* bm_wlan.c: the WLAN chip on or off */
void pi500_wlan_pins(void);            /* ... and its pins to the controller */
const uint8_t *pi500_wlan_mac(void);   /* ... this machine's address, 0: not known */
void pi500_usb_map(void);              /* bm_xhci.c: finds the RP1 */
void pi500_usb_start(void);            /* ... and starts both USB controllers, once */
void pi500_usb_show(void);             /* ... keys and mouse as text, before the Amiga runs */
void pi500_led(int on);                /* on: started; with PI500_BOOT_TEXT off again: all cores run */
void pi500_putc(char c);               /* the kernel's messages, on the screen */
void pi500_hold(void);                 /* time to read them */
void pi500_fail(unsigned code);        /* LED: groups of `code` flashes, never returns */
#endif
