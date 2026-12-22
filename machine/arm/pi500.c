/* pi500.c - Pi4000 on the Raspberry Pi 500: what the board needs and a Pi 4
 * does not (docs/PI500.md).
 *
 * The kernel keeps the Pi 4's virtual addresses. The devices the Pi 500 has
 * with the same registers are mapped there; everything else in that range is
 * one plain piece of memory that reads as 0, so a leftover access to a device
 * the Pi 500 does not have is harmless.
 *
 * Addresses: device tree bcm2712-rpi-500, confirmed by the start-up test
 * (machine/pi500) unless noted there.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include <stddef.h>
#include "support.h"
#include "mmu.h"
#include "tlsf.h"
#include "devicetree.h"
#include "config.h"
#include "A64.h"
#include "pi500.h"


#define PHYS(x)     (0xffffff9000000000ul + (x))
#ifdef PI500_QEMU
#define BLOCKS      2                           /* of memory: 2 GB in all */
#else
#define BLOCKS      3
#endif
#define LOW_END     0x40000000ul

#define PIN_LED     9                           /* lit when high */
#define PIN_SD_PWR  4                           /* card power, on when high */
#define PIN_SD_18V  3                           /* card signals: 1 = 1.8 V, 0 = 3.3 V */
#define SD_CFG_CTRL 0xf2340400ul                /* the SD controller's settings, behind its registers */

struct pi500_screen pi500_screen;
static struct pi500_screen found[4];
static unsigned nfound;
static volatile int phase;                      /* how far the start got: pi500_exception */
static uint64_t dummy;                          /* 2 MB, stands for all missing devices */

static inline uint32_t rd(uintptr_t a)             { return LE32(*(volatile uint32_t *)a); }
static inline void     wr(uintptr_t a, uint32_t v) { *(volatile uint32_t *)a = LE32(v); __asm__ volatile("dsb sy" ::: "memory"); }

static void delay_ms(uint32_t ms)
{
    uint64_t f, t0, t;
    __asm__ volatile("mrs %0, CNTFRQ_EL0; mrs %1, CNTPCT_EL0" : "=r"(f), "=r"(t0));
    do __asm__ volatile("isb; mrs %0, CNTPCT_EL0" : "=r"(t)); while (t - t0 < f * ms / 1000u);
}

#include "pi500_hdmi.h"

/* ---- messages on the screen ---------------------------------------------------- */

#if PI500_BOOT_TEXT
/* The firmware's picture through the map of all memory, so it works from the
   device tree on. It is cached there: what is drawn gets written out. */
static volatile uint8_t *text;
static uint32_t text_x, text_y, text_cols, text_rows, text_scale;

static void glyph(uint32_t col, uint32_t row, char c)
{
    extern const uint8_t topaz8_chardata[];
    extern const uint32_t topaz8_charloc[];
    const uint8_t *g = &topaz8_chardata[(topaz8_charloc[c - 32] >> 16) >> 3];
    const uint32_t s = text_scale, b = found[0].bytes;
    for (uint32_t y = 0; y < 9 * s; y++) {
        volatile uint8_t *to = text + (row * 9 * s + y) * found[0].pitch + col * 8 * s * b;
        uint8_t bits = y < 8 * s ? g[y / s * 192] : 0;
        for (uint32_t x = 0; x < 8 * s; x++)
            for (uint32_t i = 0; i < b; i++) to[x * b + i] = bits & (0x80u >> x / s) ? 0xff : 0;
        arm_flush_cache((uintptr_t)to, 8 * s * b);
    }
}
static void text_clear(void)
{
    for (uint32_t i = 0; i < found[0].pitch * found[0].h / 4; i++) ((volatile uint32_t *)text)[i] = 0;
    arm_flush_cache((uintptr_t)text, found[0].pitch * found[0].h);
    text_x = text_y = 0;
}
void pi500_putc(char c)
{
    if (!text) return;
    if (c == '\n' || text_x >= text_cols) { text_x = 0; text_y++; }
    if (c < 32 || c > 126) return;
    if (text_y >= text_rows) text_clear();
    glyph(text_x++, text_y, c);
}
static void text_on(void)
{
    extern char bm_klog_head[];
    extern volatile uint32_t bm_klog_head_n;
    if (!nfound) return;
    text_scale = found[0].w >= 1600 ? 2 : 1;
    text_cols = found[0].w / (8 * text_scale);
    text_rows = found[0].h / (9 * text_scale);
    text = (volatile uint8_t *)PHYS(found[0].base);
    text_clear();
    for (uint32_t i = 0; i < bm_klog_head_n; i++) pi500_putc(bm_klog_head[i]);  /* what came before */
    kprintf("[PI500] screen %dx%d at %p\n", found[0].w, found[0].h, found[0].base);
}
static void text_off(void) { text = 0; }
void pi500_hold(void)
{
    phase = 8;
#if PI500_BOOT_PAUSE
    delay_ms(5000);                                 /* the messages so far; they are in log.txt too */
    if (text) text_clear();
#endif
    pi500_usb_start();
    phase = 9;
#if PI500_BOOT_PAUSE
    kprintf("[PI500] *** 20 seconds: press some keys, move the mouse, take a photo of this screen ***\n");
    for (int i = 0; i < 20; i++) {                  /* ends with: LED on */
        pi500_led(i & 1);
        for (int k = 0; k < 100; k++) { pi500_usb_show(); delay_ms(10); }
    }
#endif
    pi500_hdmi_start();
    pi500_led(1);
}
#else
void pi500_putc(char c) { (void)c; }
/* USB starts here as with the messages: this order is the one tested */
void pi500_hold(void)
{
    phase = 8;
    pi500_usb_start();
    phase = 9;
    pi500_hdmi_start();
}
static void text_on(void)                       /* black, whatever the firmware left there */
{
    if (!nfound) return;
    volatile uint32_t *p = (volatile uint32_t *)PHYS(found[0].base);
    for (uint32_t i = 0; i < found[0].pitch * found[0].h / 4; i++) p[i] = 0;
    arm_flush_cache((uintptr_t)p, found[0].pitch * found[0].h);
}
static void text_off(void) {}
#endif

/* ---- device tree ------------------------------------------------------------- */

static int begins(const char *s, const char *with)
{
    while (*with) if (*s++ != *with++) return 0;
    return 1;
}
static uint64_t cells(const uint32_t *p, int n)
{
    uint64_t v = 0;
    while (n-- > 0) v = v << 32 | BE32(*p++);
    return v;
}
static uint32_t num(of_node_t *n, const char *name)
{
    of_property_t *p = dt_find_property(n, name);
    return p && p->op_length == 4 ? BE32(*(uint32_t *)p->op_value) : 0;
}

#include "pi500_wlan.h"

/* The firmware's picture: /chosen/framebuffer@..., 16 bit (config.txt); 32 bit
   is taken as well */
static void find_screens(void)
{
    of_node_t *c = dt_find_node("/chosen");
    for (of_node_t *n = c ? c->on_children : NULL; n; n = n->on_next) {
        of_property_t *reg = dt_find_property(n, "reg"), *f = dt_find_property(n, "format");
        if (!begins(n->on_name, "framebuffer") || !reg || !f || !f->op_length) continue;
        int bytes = begins(f->op_value, "r5g6b5") ? 2 : 4;          /* else x8r8g8b8 and the like */
        kprintf("[PI500] tree: %s, %s\n", n->on_name, f->op_value);
        struct pi500_screen v = { cells(reg->op_value, reg->op_length >= 12 ? 2 : 1),
                                  num(n, "width"), num(n, "height"), num(n, "stride"), bytes, 0 };
        if (v.base < 0x01000000u || v.base + (uint64_t)v.pitch * v.h > LOW_END ||
            v.w < 320 || v.h < 200 || v.w > 4096 || v.h > 4096 || v.pitch < v.w * (uint32_t)bytes) continue;
        if (nfound < 4) found[nfound++] = v;
    }
}

/* Which HDMI port shows it: the display chip's channel whose running list
   points at the picture, the first port first. */
static void choose_screen(void)
{
    const uintptr_t hvs = PI500_IO + 0x400000;
    if (!nfound) pi500_fail(2);
    pi500_screen = found[0];
    for (int ch = 1; ch >= 0; ch--) {
        uint32_t ctrl = rd(hvs + 0x100 + ch * 0x40), d[8];
        uint32_t head = rd(hvs + 0x11c + ch * 0x40) & 0xfffu;
        if (!(ctrl & 0x80000000u) || head > 4096 - 8) continue;
        for (unsigned i = 0; i < 8; i++) d[i] = rd(hvs + 0x4000 + (head + i) * 4);
        unsigned k = d[0] & 1u << 15 ? 5 : 6;                       /* scaled: one word more */
        uint64_t at = (uint64_t)(d[k] & 0xffu) << 32 | d[k + 1];
        kprintf("[PI500] HVS channel %d: control %08x, list %d, shows %p\n", ch, ctrl, head, at);
        for (unsigned i = 0; i < nfound; i++)
            if (found[i].base == at) { pi500_screen = found[i]; pi500_screen.channel = ch; }
    }
    kprintf("[PI500] picture %dx%d at %p, HVS channel %d\n", pi500_screen.w, pi500_screen.h,
            pi500_screen.base, pi500_screen.channel);
}

/* /memory in the blocks a Pi 4 has: below 1 GB (here it ends before the
   picture and whatever else the firmware keeps there), up to 0xfc000000, and
   from 4 GB on. */
static void sort_memory(int ac, int sc)
{
    uint64_t low = 0, top = LOW_END;
    of_node_t *root = dt_find_node("/");
    for (of_node_t *n = root->on_children; n; n = n->on_next) {
        of_property_t *reg = dt_find_property(n, "reg");
        if (!begins(n->on_name, "memory") || !reg) continue;
        const uint32_t *p = reg->op_value;
        for (uint32_t i = 0; i + (ac + sc) <= reg->op_length / 4u; i += ac + sc) {
            uint64_t at = cells(p + i, ac), end = at + cells(p + i + ac, sc);
            if (at < LOW_END && end > low) low = end < LOW_END ? end : LOW_END;
            if (end > top) top = end;
        }
    }
    of_node_t *c = dt_find_node("/chosen"), *r = dt_find_node("/reserved-memory");
    for (of_node_t *n = c ? c->on_children : NULL; n; n = n->on_next) {
        of_property_t *reg = begins(n->on_name, "framebuffer") ? dt_find_property(n, "reg") : NULL;
        if (!reg) continue;
        uint64_t at = cells(reg->op_value, reg->op_length >= 12 ? 2 : 1);
        if (at >= LOW_END / 2 && at < low) low = at;
    }
    for (of_node_t *n = r ? r->on_children : NULL; n; n = n->on_next) {
        of_property_t *reg = dt_find_property(n, "reg");
        if (!reg || reg->op_length < 4u * ac) continue;
        uint64_t at = cells(reg->op_value, ac);
        if (at >= LOW_END / 2 && at < low) low = at;
    }
    low &= ~0x1ffffful;
    top &= ~0x1ffffful;
    dummy = low -= 0x200000;
    kprintf("[PI500] memory below 1 GB ends at %p, all of it at %p\n", low, top);
#ifdef PI500_QEMU
    top = 0x80000000ul;
    const uint64_t v[2 * BLOCKS] = { 0, low, LOW_END, top - LOW_END };
#else
    if (low < LOW_END / 2 || top <= 1ul << 32 || top > 16ul << 30) pi500_fail(3);
    const uint64_t v[2 * BLOCKS] = { 0, low, LOW_END, 0xfc000000ul - LOW_END, 1ul << 32, top - (1ul << 32) };
#endif

    of_property_t *reg = dt_find_property(dt_find_node("/memory"), "reg");
    uint32_t words = BLOCKS * (ac + sc), *q = tlsf_malloc(tlsf, words * 4);
    for (int k = 0, i = 0; k < 2 * BLOCKS; k++)
        for (int n = k & 1 ? sc : ac; n-- > 0; ) q[i++] = n > 1 ? 0 : BE32((uint32_t)(v[k] >> (32 * n)));
    reg->op_value = q;
    reg->op_length = words * 4;
}

/* Emu68 offers the Amiga its own SD card drivers; on the Pi 500 there is no
   device behind them. The nodes exist already: boot() leaves them alone. */
static void no_card_drivers(void)
{
    static const char *const name[] = { "brcm-emmc", "brcm-sdhc" };
    static const uint32_t speed = 50, access = 1, verbose = 0;
    for (unsigned i = 0; i < 2; i++) {
        of_node_t *e = dt_make_node(name[i]);
        dt_add_node(dt_find_node("/emu68"), e);
        dt_add_property(e, "status", "disabled", 9);
        dt_add_property(e, "hs-clock-mhz", &speed, 4);
        dt_add_property(e, "whole-drive-access", &access, 4);
        dt_add_property(e, "verbose", &verbose, 4);
    }
}

/* boot() reads the initramfs' place as one cell; the Pi 500's firmware may give
   two. Below 4 GB either way. */
static void one_cell(const char *name)
{
    of_property_t *p = dt_find_property(dt_find_node("/chosen"), name);
    if (p && p->op_length == 8) { p->op_value = (uint32_t *)p->op_value + 1; p->op_length = 4; }
}

void *pi500_tree_at(void *dtree)
{
    phase = 1;
    pi500_led(1);
    return (void *)PHYS((uintptr_t)dtree);
}

void pi500_tree(void)
{
    if (!dt_find_node("/")) pi500_fail(6);
    phase = 2;
    one_cell("linux,initrd-start");
    one_cell("linux,initrd-end");
    of_node_t *root = dt_find_node("/");
    int ac = dt_get_property_value_u32(root, "#address-cells", 2, FALSE);
    int sc = dt_get_property_value_u32(root, "#size-cells", 2, FALSE);
    if (!dt_find_node("/memory")) pi500_fail(3);
    find_screens();
    pi500_wlan_tree();
    phase = 3;
    text_on();
    phase = 4;
    kprintf("[PI500] device tree was at %p\n", LE64(*(uint64_t *)PHYS(PI500_TREE + 0x100000)));
    sort_memory(ac, sc);
    phase = 5;
    no_card_drivers();
}

/* ---- addresses ----------------------------------------------------------------- */

#define DEV (MMU_ACCESS | MMU_ALLOW_EL0 | MMU_ATTR_DEVICE)

void pi500_platform_init(void)
{
    static const struct { uint32_t at, len; uint64_t phys; } dev[] = {
        { 0x0003000, 0x01000, PI500_P_TIMER },      /* system timer */
        { 0x000b000, 0x01000, PI500_P_MBOX },      /* mailbox */
        { 0x0100000, 0x01000, PI500_P_PM },      /* watchdog: restart, switch off */
        { 0x0340000, 0x01000, PI500_P_SD },      /* SD card controller and its settings */
        { 0x0400000, 0x1a000, PI500_P_HVS },      /* HVS: the picture */
        { 0x17ff000, 0x01000, PI500_P_GPIO },      /* GPIO of the LED and the card's power */
    };
    /* first the memory that stands for everything missing, over all a Pi 4
       has there */
    arm_flush_cache(PHYS(dummy), 0x200000);
    for (uintptr_t v = PI500_IO; v < PI500_IO + 0x4000000; v += 0x200000)
        mmu_map(dummy, v, 0x200000, DEV, 0);
    for (unsigned i = 0; i < 0x200000 / 8; i++) ((volatile uint64_t *)PI500_IO)[i] = 0;
    for (unsigned i = 0; i < sizeof dev / sizeof dev[0]; i++)
        mmu_map(dev[i].phys, PI500_IO + dev[i].at, dev[i].len, DEV, 0);

    phase = 6;
    kprintf("[PI500] device addresses ready\n");

#ifdef PI500_QEMU                                   /* what the firmware leaves in the HVS */
    for (uint32_t a = 0; a < 0x1a000; a += 4) wr(PI500_IO + 0x400000 + a, 0);
    wr(PI500_IO + 0x400140, 0x80000000u);
    wr(PI500_IO + 0x40015c, 8);
    wr(PI500_IO + 0x404020, 0x4900c004u);
    wr(PI500_IO + 0x404038, (uint32_t)found[0].base);
    wr(PI500_IO + 0x404040, 0x80000000u);
#endif
    choose_screen();
    pi500_usb_map();
    pi500_hdmi_map();
    pi500_wlan_map();
    phase = 7;
}

void pi500_screen_map(void)
{
    text_off();                                     /* the logo, then the Amiga */
    if (!pi500_screen.base) return;
    uintptr_t at = pi500_screen.base & ~4095ul;
    mmu_map(at, at, (pi500_screen.base - at + pi500_screen.pitch * pi500_screen.h + 4095) & ~4095ul,
            MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_ATTR_WRITETHROUGH, 0);
}

/* ---- cores ----------------------------------------------------------------------- */

/* PSCI CPU_ON, a call to the firmware. The new core begins with its caches
   off: everything it reads until then must be in memory. */
void pi500_start_core(unsigned core, uintptr_t entry_phys)
{
    extern void _boot(void);
    arm_flush_cache((uintptr_t)_boot & ~0x1ffffful, KERNEL_SYS_PAGES << 21);
#ifdef PI500_QEMU                                   /* no firmware: the Pi 4's way */
    mmu_map(0, PHYS(0), 4096, MMU_ACCESS | MMU_ISHARE | MMU_ATTR_CACHED, 0);
    *(volatile uint64_t *)PHYS(0xd8 + 8 * core) = LE64(entry_phys);
    arm_flush_cache(PHYS(0xd8 + 8 * core), 8);
    __asm__ volatile("dsb sy; sev");
#else
    register uint64_t x0 __asm__("x0") = 0xc4000003u;
    register uint64_t x1 __asm__("x1") = (uint64_t)core << 8;       /* Cortex-A76: the number is in Aff1 */
    register uint64_t x2 __asm__("x2") = entry_phys;
    register uint64_t x3 __asm__("x3") = core;
    __asm__ volatile("dsb sy; smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
                     :: "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
    if (x0) { kprintf("[PI500] core %d does not start: %d\n", core, (int)x0); pi500_fail(4); }
#endif
}

/* ---- SD card and LED ------------------------------------------------------------- */

static void pin(unsigned n, int high)
{
    wr(PI500_AON_GPIO + 4, high ? rd(PI500_AON_GPIO + 4) | 1u << n : rd(PI500_AON_GPIO + 4) & ~(1u << n));
    wr(PI500_AON_GPIO + 8, rd(PI500_AON_GPIO + 8) & ~(1u << n));
}

/* The bootloader may leave the card in a fast mode with 1.8 V signals, and
   only power off takes it out of that. */
void pi500_sd_power(void)
{
    wr(0xf234002cul, rd(0xf234002cul) & ~4u);                       /* controller: card clock off */
    pin(PIN_SD_PWR, 0);
    delay_ms(100);
    pin(PIN_SD_18V, 0);
    pin(PIN_SD_PWR, 1);
    delay_ms(50);
    /* the card switch is on a GPIO; tell the controller there is a card */
#ifndef PI500_QEMU
    wr(SD_CFG_CTRL, (rd(SD_CFG_CTRL) & ~(1u << 30)) | 1u << 31);
#endif
}

/* The LED works from the first line of boot() on: start.c maps the devices'
   gigabyte at its own address. */
void pi500_led(int on)
{
    uintptr_t io = PHYS(PI500_P_GPIO + 0xc00);
    wr(io + 4, on ? rd(io + 4) | 1u << PIN_LED : rd(io + 4) & ~(1u << PIN_LED));
    wr(io + 8, rd(io + 8) & ~(1u << PIN_LED));
}

/* Faults before the kernel's own handlers are in place */
void __attribute__((used)) pi500_exception(uint64_t n, uint64_t esr, uint64_t elr, uint64_t far)
{
    extern volatile unsigned char print_lock;
    print_lock = 0;
    static int again;
    if (!again++) kprintf("\n[PI500] EXCEPTION %d: ESR %p ELR %p FAR %p, phase %d\n", (int)n, esr, elr, far, phase);

    /* The same for the LED, the text may not be visible. First 3 seconds on,
       then 13 groups, each one flash more than its number: phase, kind of
       fault (ESR.EC, two octal digits), details (ESR bits 5-0, two), place in the program (ELR / 4, seven
       octal digits), what was accessed. tools/pi500_led.py reads them. */
    uint32_t at = far < 0x100000 ? 0 : far < 1ul << 32 ? 1 : far < 1ul << 48 ? 2 : far < 0xffffff8000000000ul ? 3 :
             far < PHYS(0) ? 4 : far < PHYS(LOW_END) ? 5 : 6;
    uint32_t ec = (esr >> 26 & 63) << 6 | (esr & 63), pc = elr >> 2 & 07777777;
    for (;;) {
        pi500_led(1); delay_ms(3000); pi500_led(0); delay_ms(2000);
        for (int i = 0; i < 13; i++) {
            uint32_t d = i == 0 ? (uint32_t)phase : i < 5 ? ec >> 3 * (4 - i) & 7 : i == 12 ? at : pc >> 3 * (11 - i) & 7;
            for (uint32_t k = 0; k <= d; k++) { pi500_led(1); delay_ms(250); pi500_led(0); delay_ms(350); }
            delay_ms(2000);
        }
    }
}
__asm__(
"       .pushsection .text.pi500, \"ax\" \n"
"       .balign 2048                \n"
"       .globl  pi500_vectors       \n"
"pi500_vectors:                     \n"
"       .set    n, 0                \n"
"       .rept   16                  \n"
"       .balign 128                 \n"
"       mov     x0, #n              \n"
"       b       1f                  \n"
"       .set    n, n + 1            \n"
"       .endr                       \n"
"1:     mrs     x1, ESR_EL1         \n"
"       mrs     x2, ELR_EL1         \n"
"       mrs     x3, FAR_EL1         \n"
"       b       pi500_exception     \n"
/* EL2: the processor does not let the kernel do something. No MMU there, big
   endian. The LED blinks fast, five times a second. */
"       .balign 2048                \n"
"       .globl  pi500_el2_vectors   \n"
"pi500_el2_vectors:                 \n"
"       .rept   16                  \n"
"       .balign 128                 \n"
"       b       1f                  \n"
"       .endr                       \n"
"1:     movz    x1, #0x7c00         \n"
"       movk    x1, #0x7d51, lsl #16 \n"
"       movk    x1, #0x10, lsl #32  \n"
"       mov     x4, #10             \n"
"       mrs     x3, CNTFRQ_EL0      \n"
"       udiv    x3, x3, x4          \n"
"2:     ldr     w2, [x1, #4]        \n"
"       eor     w2, w2, #(1 << 17)  \n"         /* bit 9, the bytes swapped */
"       str     w2, [x1, #4]        \n"
"       mrs     x5, CNTPCT_EL0      \n"
"3:     isb                         \n"
"       mrs     x6, CNTPCT_EL0      \n"
"       sub     x6, x6, x5          \n"
"       cmp     x6, x3              \n"
"       b.lo    3b                  \n"
"       b       2b                  \n"
"       .popsection                 \n");

void pi500_fail(unsigned code)
{
    for (;;) {
        for (unsigned i = 0; i < code; i++) {
            pi500_led(1); delay_ms(300);
            pi500_led(0); delay_ms(300);
        }
        delay_ms(2000);
    }
}
