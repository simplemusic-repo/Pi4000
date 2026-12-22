/* pi500_wlan.h - the Pi 500's side of the WLAN (docs/PI500.md, "Stage 5").
 * Included by pi500.c in the Pi 500 kernel only. The driver is the Pi 4's,
 * bm_wlan.c; here is what lies elsewhere: the SD controller the WLAN chip
 * hangs on, its pins, and the chip's power switch, which is a pin of the
 * processor and not one of the firmware's.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef PI500_WLAN_H
#define PI500_WLAN_H

#define WLAN_SDIO   (PI500_IO + 0x0300000ul)    /* where the Pi 4 has it; settings at +0x400 */
#define WLAN_PINS   (PI500_IO + 0x17fd100ul)    /* what each pin does, and its pull */
#define WLAN_GPIO   (PI500_IO + 0x17fe500ul)    /* +4 data, +8 direction (1 = input) */
#define PIN_WL_ON   28

static void pi500_wlan_map(void)
{
#ifndef PI500_QEMU                                       /* there: empty memory, reads as 0 */
    static const struct { uint32_t at; uint64_t phys; } dev[] = {
        { 0x0300000, 0x1001100000ul },
        { 0x17fd000, 0x107d504000ul },
        { 0x17fe000, 0x107d508000ul },
    };
    for (unsigned i = 0; i < sizeof dev / sizeof dev[0]; i++)
        mmu_map(dev[i].phys, PI500_IO + dev[i].at, 0x1000,
                MMU_ACCESS | MMU_ALLOW_EL0 | MMU_ATTR_DEVICE, 0);
#endif
}

/* This machine's own WLAN address, from the firmware through the device tree.
   Without it the chip takes the one in amiga/wlan/43455.txt, the same on
   every Pi 500. Read early: the tree does not stay. */
static uint8_t wlan_mac[6];

static void pi500_wlan_tree(void)
{
    static const char *const path[] = { "/soc", "/mmc@1100000", "/wifi" };
    of_node_t *n = dt_find_node("/");
    for (unsigned i = 0; n && i < sizeof path / sizeof path[0]; i++) {
        n = n->on_children;
        while (n && !begins(n->on_name, path[i] + 1)) n = n->on_next;
    }
    of_property_t *p = n ? dt_find_property(n, "local-mac-address") : NULL;
    if (p && p->op_length == 6) for (int i = 0; i < 6; i++) wlan_mac[i] = ((const uint8_t *)p->op_value)[i];
}

/* 0: none, or no address of a single device */
const uint8_t *pi500_wlan_mac(void)
{
    uint8_t any = 0;
    for (int i = 0; i < 6; i++) any |= wlan_mac[i];
    return any && !(wlan_mac[0] & 1) ? wlan_mac : 0;
}

static void field(uintptr_t reg, unsigned shift, uint32_t mask, uint32_t v)
{
    wr(reg, (rd(reg) & ~(mask << shift)) | v << shift);
}

/* The chip's power, bm_wlan.c: wl_on() */
void pi500_wlan_power(int on)
{
    field(WLAN_GPIO + 4, PIN_WL_ON, 1, !!on);            /* the level first, then output */
    field(WLAN_GPIO + 8, PIN_WL_ON, 1, 0);
    field(WLAN_PINS + 0x08, 16, 0xf, 0);                 /* a plain pin */
}

/* Pins 30 (clock), 31 (command), 32 to 35 (data) to the controller, pull-ups
   on all but the clock. The places are those of stepping D0, the only one in
   a Pi 500. Then the controller's own settings, as Linux does. */
void pi500_wlan_pins(void)
{
    kprintf("[WLAN] Pi 500: pins %08x %08x, pulls %08x %08x, settings %08x, pin select %08x\n",
            rd(WLAN_PINS + 0x08), rd(WLAN_PINS + 0x0c), rd(WLAN_PINS + 0x14), rd(WLAN_PINS + 0x18),
            rd(WLAN_SDIO + 0x400), rd(WLAN_SDIO + 0x444));
    field(WLAN_PINS + 0x14, 24, 0x3f, 0x28);             /* 30 none, 31 and 32 up */
    field(WLAN_PINS + 0x18, 0, 0x3f, 0x2a);              /* 33 to 35 up */
    field(WLAN_PINS + 0x08, 24, 0xff, 0x11);             /* 30, 31: function 1, "sd2" */
    field(WLAN_PINS + 0x0c, 0, 0xffff, 0x1111);          /* 32 to 35 */
    field(WLAN_SDIO + 0x444, 0, 3, 2);                   /* SD, not eMMC */
    field(WLAN_SDIO + 0x400, 30, 3, 2);                  /* a card is always there */
    kprintf("[WLAN] Pi 500: now pins %08x %08x, pulls %08x %08x, settings %08x, controller status %08x, caps %08x\n",
            rd(WLAN_PINS + 0x08), rd(WLAN_PINS + 0x0c), rd(WLAN_PINS + 0x14), rd(WLAN_PINS + 0x18),
            rd(WLAN_SDIO + 0x400), rd(WLAN_SDIO + 0x24), rd(WLAN_SDIO + 0x40));
}
#endif
