/* Pi4000: the Pi 500's USB driver (machine/arm/bm_xhci.c + pi500_xhci.h) alone
 * on QEMU's "virt" board with two xHCI controllers on its PCI bus. Started by
 * scripts/test-pi500-usb-qemu.sh. No MMU, big endian like the kernel.
 *
 * Not in here: the RP1, its PCIe port, the DWC3's own settings and the order in
 * which it wants the halves of a 64 bit register (wr64): QEMU wants the other.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include <stdarg.h>
#include <stddef.h>

__asm__(".section .start, \"ax\"; .globl _start; _start:"
        "movz x0, #0x0800; movk x0, #0x33d0, lsl #16; msr SCTLR_EL1, x0; isb;"     /* big endian */
        "movz x0, #0x4400, lsl #16; mov sp, x0; bl test_main; 1: wfe; b 1b; .previous");

static void out(char c)
{
    while (*(volatile uint32_t *)0x09000018ul & __builtin_bswap32(1u << 5)) ;
    *(volatile uint32_t *)0x09000000ul = __builtin_bswap32((uint8_t)c);
}
void kprintf(const char *f, ...)
{
    va_list a; va_start(a, f);
    for (; *f; f++) {
        if (*f != '%') { out(*f); continue; }
        int w = 0; char pad = ' ';
        if (*++f == '0') pad = '0';
        while (*f >= '0' && *f <= '9') w = w * 10 + *f++ - '0';
        if (*f == 's') { for (const char *s = va_arg(a, const char *); *s; s++) out(*s); continue; }
        uint64_t v = *f == 'p' ? (uint64_t)va_arg(a, void *) : va_arg(a, uint32_t);
        char t[24]; int n = 0, b = *f == 'x' || *f == 'p' ? 16 : 10;
        if (*f == 'd' && (int32_t)v < 0) { out('-'); v = (uint32_t)-(int32_t)v; }
        do t[n++] = "0123456789abcdef"[v % b]; while (v /= b);
        while (w-- > n) out(pad);
        while (n) out(t[--n]);
    }
    va_end(a);
}
void *memset(void *d, int c, size_t n) { uint8_t *p = d; while (n--) *p++ = (uint8_t)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { uint8_t *p = d; const uint8_t *q = s; while (n--) *p++ = *q++; return d; }

/* what the rest of the kernel has */
uintptr_t aga_chip_base = 0x45000000; uint32_t aga_chip_size = 0;
volatile uint64_t bm_m68k_start_tick;
volatile int aga_usb_audio_present;
void aga_usb_audio_run(int on) { (void)on; }
uint32_t aga_usb_audio_rate(void) { return 48000; }
uint32_t aga_usb_audio_fill(void) { return 0; }
uint32_t aga_usb_audio_take(int16_t *d, uint32_t n) { (void)d; (void)n; return 0; }
int bm_osd_audio_usb(void) { return 0; }
int frf_vcia_wheel_pair(uint8_t c) { kprintf("WHEEL %02x\n", c); return 1; }
void frf_vcia_keyboard_raw(uint8_t r) { kprintf("RAW %02x\n", r); }
void aga_virtual_mouse_update(int x, int y, unsigned b) { kprintf("MOUSE %d %d %u\n", x, y, b); }
volatile int bm_kbjoy_layout;
volatile int bm_rctrl_ramiga;
void frf_vcia_osd_hotkey(void) { kprintf("MENU\n"); }
void bm_pi_reboot(void) { kprintf("REBOOT\n"); for (;;) ; }

#define AGA_PI5 1
#define PI500_XHCI_BOARD 1
#define DMA_BUS 0
static int board_up(void);
static uintptr_t controller_at(unsigned n);
static int controller_up(uintptr_t b) { (void)b; return 0; }
#include "../../machine/arm/bm_xhci.c"

static int board_up(void)                    /* what a PC's BIOS does: find, place, switch on */
{
    unsigned n = 0;
    for (uint32_t d = 0; d < 32; d++) {
        uintptr_t c = 0x3f000000ul + (d << 15);
        if (rd(c + 8) >> 8 != 0x0c0330u) continue;
        wr(c + 0x10, 0x10000000u + n * 0x10000u); wr(c + 0x14, 0);
        wr(c + 4, 6);
        n++;
    }
    kprintf("%u xHCI controllers\n", n);
    return n == 2 ? 0 : -1;
}
static uintptr_t controller_at(unsigned n) { return 0x10000000ul + n * 0x10000u; }

void test_main(void)
{
    pi500_usb_start();
    kprintf("SHOW\n");
    for (uint64_t e = now() + 4 * hz(); now() < e; ) pi500_usb_show();
    kprintf("RUN\n");
    bm_m68k_start_tick = 1;
    bm_xhci_main();
}
