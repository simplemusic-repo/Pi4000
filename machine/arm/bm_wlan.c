/* bm_wlan.c — Pi4000: WLAN on the Raspberry Pi's own radio (v1.28).
 *
 * The Pi's WLAN chip (Broadcom/Cypress BCM43430 on the Pi 3B, BCM4345 on the
 * Pi 3B+, Pi 4 and Pi 400) hangs off the SoC's second SD controller, the
 * Arasan "EMMC" at 0x7e300000, on GPIO 34-39. The SD card itself uses SDHOST
 * (Pi 3) or EMMC2 (Pi 4), so this controller is ours alone.
 *
 * What happens here, all polled, on core 2 between its other services:
 *   1. SDIO: the controller, the card (CMD5/3/7), 4-bit bus, functions 1+2.
 *   2. The chip: its cores from the enumeration ROM, the ARM held, firmware
 *      and NVRAM (amiga/wlan/<chip>.bin/.txt) into its RAM - in slices, so
 *      core 2's other work (HDMI sound, the Amiga's disks) goes on - and the
 *      ARM started. CLM blob afterwards for the radio's channel rules.
 *   3. The FullMAC protocol: SDPCM frames on function 2, BCDC commands
 *      (ioctl/iovar) on channel 0, events on 1, Ethernet frames on 2.
 *   4. Scanning (escan) for the menu's list, joining with the firmware's own
 *      WPA2-PSK supplicant, and Ethernet frames to and from lwIP (bm_net.c).
 *
 * Written for Pi4000 from the public interface descriptions, register names
 * and constants as in Linux brcmfmac (ISC licence) and the SD Host Controller
 * and SDIO Simplified Specifications. No code from GPL-3 projects.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <support.h>
#include <tlsf.h>
#include "bm_fat.h"
#include "bm_wlan.h"
#include "bm_crypto.h"
#ifdef AGA_PI5
#include "pi500.h"
#endif

extern void kprintf(const char *fmt, ...);
extern int aga_fw_gpio_set(uint32_t gpio, uint32_t state);
extern int aga_fw_gpio_out(uint32_t gpio, uint32_t state);
extern uint32_t get_clock_rate(uint32_t clock_id);

#define PERI        0xf2000000ul             /* Emu68 mapping of the peripherals */
#define EMMC        (PERI + 0x300000ul)      /* Arasan SDHCI, 0x7e300000 */
#define GPIO_BASE   (PERI + 0x200000ul)
#define WL_ON_GPIO  129u                     /* firmware GPIO expander line 1 */

/* ---- small helpers ---------------------------------------------------------- */

static inline uint32_t sw32(uint32_t v)
{
#ifdef __AARCH64EB__
    v = __builtin_bswap32(v);
#endif
    return v;
}
static inline uint32_t erd(uint32_t off) { return sw32(*(volatile uint32_t *)(EMMC + off)); }
static uint32_t sd_hz = 400000;
static inline void ewr(uint32_t off, uint32_t v)
{
    *(volatile uint32_t *)(EMMC + off) = sw32(v);
    __asm__ volatile("dsb sy" ::: "memory");
}
static inline uint32_t gr(uint32_t off) { return sw32(*(volatile uint32_t *)(GPIO_BASE + off)); }
static inline void gw(uint32_t off, uint32_t v) { *(volatile uint32_t *)(GPIO_BASE + off) = sw32(v); __asm__ volatile("dsb sy" ::: "memory"); }

static uint64_t us_now(void)
{
    uint64_t c, f;
    __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(c));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return f ? c * 1000000ull / f : c;
}
static void us_wait(uint32_t us) { uint64_t e = us_now() + us; while (us_now() < e) {} }
uint32_t bm_wlan_ms(void) { return (uint32_t)(us_now() / 1000u); }

static inline void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static inline uint32_t get16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static inline uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static inline uint32_t be16(const uint8_t *p) { return ((uint32_t)p[0] << 8) | p[1]; }

/* ---- the state the menu sees ------------------------------------------------- */

static volatile int w_state = BM_WLAN_OFF;
static char w_err[64];
static char w_chip[16];
static uint8_t w_mac[6];
static volatile int w_want_on, w_want_scan, w_want_join, w_want_off;
static char w_join_ssid[33], w_join_pw[65];
static int w_join_secure;
static char w_cur_ssid[33];

static bm_wlan_net_t w_nets[BM_WLAN_MAXNETS];
static volatile int w_nnets;
static bm_wlan_net_t w_scan_tmp[BM_WLAN_MAXNETS];
static int w_ntmp;

int  bm_wlan_state(void) { return w_state; }
const char *bm_wlan_error(void) { return w_err; }
const char *bm_wlan_chip(void) { return w_chip; }
const char *bm_wlan_ssid(void) { return w_cur_ssid; }
int  bm_wlan_count(void) { return w_nnets; }
const bm_wlan_net_t *bm_wlan_net(int i) { return (i >= 0 && i < w_nnets) ? &w_nets[i] : 0; }
const uint8_t *bm_wlan_mac(void) { return w_mac; }

extern int bm_osd_lang_en(void);
/* a message for the menu in the menu's language */
static const char *L(const char *en, const char *de) { return bm_osd_lang_en() ? en : de; }
static void set_err(const char *s)
{
    int i = 0;
    while (s[i] && i < (int)sizeof w_err - 1) { w_err[i] = s[i]; i++; }
    w_err[i] = 0;
}
static void scpy(char *d, const char *s, int max)
{
    int i = 0;
    while (s && s[i] && i < max - 1) { d[i] = s[i]; i++; }
    d[i] = 0;
}

/* ============================================================================
   1. SDIO host (Arasan, polled PIO)
   ============================================================================ */

#define E_BLKSIZECNT 0x04
#define E_ARG1      0x08
#define E_CMDTM     0x0c
#define E_RESP0     0x10
#define E_DATA      0x20
#define E_STATUS    0x24
#define E_CONTROL0  0x28
#define E_CONTROL1  0x2c
#define E_INTERRUPT 0x30
#define E_IRPT_MASK 0x34
#define E_IRPT_EN   0x38
#define E_CAPS      0x40

#define INT_CMD_DONE  (1u << 0)
#define INT_DATA_DONE (1u << 1)
#define INT_WRITE_RDY (1u << 4)
#define INT_READ_RDY  (1u << 5)
#define INT_ERROR     (1u << 15)

#define R_NONE  0x0u
#define R_48    0x2u
#define R_48B   0x3u
#define F_CRC   (1u << 3)
#define F_INDEX (1u << 4)
#define F_DATA  (1u << 5)

static uint32_t base_hz;
static uint32_t sd_errs;                  /* SDIO command errors (log) */

/* the BCM2835 Arasan wants a few SD clocks between two register writes at
   slow clocks (Linux iproc: 4 / f) */
static inline void ewr_slow(uint32_t off, uint32_t v)
{
    ewr(off, v);
    if (sd_hz <= 400000) us_wait(12);
}

static int set_clock(uint32_t hz)
{
    uint32_t c1 = erd(E_CONTROL1);
    c1 &= ~0x4u;
    ewr_slow(E_CONTROL1, c1);
    uint32_t div = 0;
    if (base_hz > hz) {
        div = (base_hz + 2 * hz - 1) / (2 * hz);
        if (div > 0x3ff) div = 0x3ff;
    }
    c1 &= ~0xfffffu;
    c1 |= ((div & 0xff) << 8) | ((div >> 8) << 6) | (0xeu << 16) | 0x1u;
    ewr_slow(E_CONTROL1, c1);
    uint64_t t0 = us_now();
    while (!(erd(E_CONTROL1) & 0x2u))
        if (us_now() - t0 > 100000) return -1;
    ewr_slow(E_CONTROL1, erd(E_CONTROL1) | 0x4u);
    sd_hz = div ? base_hz / (2 * div) : base_hz;
    us_wait(2000);
    return 0;
}

static void line_reset(void)
{
    ewr(E_INTERRUPT, 0xffffffffu);
    ewr(E_CONTROL1, erd(E_CONTROL1) | (1u << 25) | (1u << 26));   /* CMD and DAT lines */
    uint64_t t0 = us_now();
    while (erd(E_CONTROL1) & ((1u << 25) | (1u << 26)))
        if (us_now() - t0 > 10000) break;
}

/* One command. data: 0 none, 1 read, 2 write - nblk blocks of blksz bytes
   through the data port (buf, little-endian bytes as on the wire). */
static int sd_cmd(uint32_t idx, uint32_t arg, uint32_t flags, int data, uint8_t *buf, uint32_t blksz, uint32_t nblk, uint32_t *resp)
{
    uint64_t t0 = us_now();
    uint32_t inhibit = 1u | ((data || (flags & 3) == R_48B) ? 2u : 0u);
    while (erd(E_STATUS) & inhibit)
        if (us_now() - t0 > 200000) { sd_errs++; line_reset(); return -1; }
    ewr(E_INTERRUPT, 0xffffffffu);
    uint32_t tm = 0;
    if (data) {
        ewr_slow(E_BLKSIZECNT, (nblk << 16) | (blksz & 0x3ff));
        tm = (1u << 1) | (data == 1 ? 1u << 4 : 0) | (nblk > 1 ? 1u << 5 : 0);
        flags |= F_DATA;
    }
    ewr_slow(E_ARG1, arg);
    ewr_slow(E_CMDTM, (idx << 24) | (flags << 16) | tm);
    t0 = us_now();
    for (;;) {
        uint32_t i = erd(E_INTERRUPT);
        if (i & INT_ERROR) { sd_errs++; line_reset(); return (i & (1u << 16)) ? -3 : -4; }
        if (i & INT_CMD_DONE) { ewr(E_INTERRUPT, INT_CMD_DONE); break; }
        if (us_now() - t0 > 100000) { sd_errs++; line_reset(); return -2; }
    }
    if (resp) *resp = erd(E_RESP0);
    if (data) {
        for (uint32_t b = 0; b < nblk; b++) {
            uint32_t want = data == 1 ? INT_READ_RDY : INT_WRITE_RDY;
            t0 = us_now();
            for (;;) {
                uint32_t i = erd(E_INTERRUPT);
                if (i & INT_ERROR) { sd_errs++; line_reset(); return -6; }
                if (i & want) { ewr(E_INTERRUPT, want); break; }
                if (us_now() - t0 > 200000) { sd_errs++; line_reset(); return -7; }
            }
            uint8_t *p = buf + b * blksz;
            for (uint32_t k = 0; k < blksz; k += 4, p += 4) {
                if (data == 1) {
                    uint32_t w = erd(E_DATA);
                    p[0] = (uint8_t)w; p[1] = (uint8_t)(w >> 8); p[2] = (uint8_t)(w >> 16); p[3] = (uint8_t)(w >> 24);
                } else {
                    ewr(E_DATA, (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
                }
            }
        }
        t0 = us_now();
        for (;;) {
            uint32_t i = erd(E_INTERRUPT);
            if (i & INT_ERROR) { sd_errs++; line_reset(); return -8; }
            if (i & INT_DATA_DONE) { ewr(E_INTERRUPT, INT_DATA_DONE); break; }
            if (us_now() - t0 > 200000) { sd_errs++; line_reset(); return -9; }
        }
    } else if ((flags & 3) == R_48B) {
        t0 = us_now();
        while (!(erd(E_INTERRUPT) & (INT_DATA_DONE | INT_ERROR)))
            if (us_now() - t0 > 200000) break;
        ewr(E_INTERRUPT, INT_DATA_DONE);
    }
    return 0;
}

/* CMD52: one byte of function fn's register space */
static int cmd52(int fn, int write, uint32_t addr, uint8_t in, uint8_t *out)
{
    uint32_t arg = (write ? 1u << 31 : 0) | ((uint32_t)fn << 28) | (write && out ? 1u << 27 : 0) |
                   ((addr & 0x1ffff) << 9) | in;
    uint32_t r = 0;
    int rc = sd_cmd(52, arg, R_48 | F_CRC | F_INDEX, 0, 0, 0, 0, &r);
    if (rc) return rc;
    if (r & 0xcb00) { sd_errs++; return -20; }   /* R5: CRC, illegal, error, function, range */
    if (out) *out = (uint8_t)r;
    return 0;
}
static uint8_t rb(int fn, uint32_t addr) { uint8_t v = 0; cmd52(fn, 0, addr, 0, &v); return v; }
static int wb(int fn, uint32_t addr, uint8_t v) { return cmd52(fn, 1, addr, v, 0); }

static const uint32_t fn_blk[3] = { 64, 64, 512 };

/* CMD53: len bytes (a multiple of 4), incrementing or fixed address. Block
   mode for whole blocks, byte mode for the rest. */
static int cmd53(int fn, int write, uint32_t addr, int incr, uint8_t *buf, uint32_t len)
{
    uint32_t bs = fn_blk[fn];
    while (len) {
        uint32_t arg = (write ? 1u << 31 : 0) | ((uint32_t)fn << 28) | (incr ? 1u << 26 : 0) | ((addr & 0x1ffff) << 9);
        int rc;
        uint32_t r = 0;
        if (len >= bs) {
            uint32_t nb = len / bs;
            if (nb > 511) nb = 511;
            rc = sd_cmd(53, arg | (1u << 27) | nb, R_48 | F_CRC | F_INDEX, write ? 2 : 1, buf, bs, nb, &r);
            if (rc) return rc;
            uint32_t n = nb * bs;
            buf += n; len -= n;
            if (incr) addr += n;
        } else {
            rc = sd_cmd(53, arg | (len & 0x1ff), R_48 | F_CRC | F_INDEX, write ? 2 : 1, buf, len, 1, &r);
            if (rc) return rc;
            len = 0;
        }
        if (r & 0xcb00) { sd_errs++; return -21; }
    }
    return 0;
}

static void pins_to_wlan(void)
{
#ifdef AGA_PI5
    pi500_wlan_pins();
    return;
#endif
    /* GPIO 34-39 ALT3 (EMMC): function select 3 = 34-39 in 0x0c bits 12-29 */
    uint32_t f3 = gr(0x0c);
    for (int p = 34; p <= 39; p++) { int s = (p - 30) * 3; f3 &= ~(7u << s); f3 |= 7u << s; }
    gw(0x0c, f3);
#ifdef AGA_PI3
    /* pull-ups on 35-39 (CMD, DAT0-3), none on CLK 34 */
    gw(0x94, 2); us_wait(5);
    gw(0x9c, 0x1fu << 3); us_wait(5);                  /* bank 1: pins 35-39 */
    gw(0x94, 0); gw(0x9c, 0);
    gw(0x94, 0); us_wait(5);
    gw(0x9c, 1u << 2); us_wait(5);                     /* 34: none */
    gw(0x94, 0); gw(0x9c, 0);
#else
    /* BCM2711: two bits per pin, pins 32-47 in 0xec; 01 = up */
    uint32_t p2 = gr(0xec);
    for (int p = 34; p <= 39; p++) { int s = (p - 32) * 2; p2 &= ~(3u << s); if (p != 34) p2 |= 1u << s; }
    gw(0xec, p2);
#endif
}

static int sdio_card_init(void)
{
#ifdef AGA_PI5                       /* a fixed clock, not one of the firmware's */
    base_hz = 200000000u;
#endif
    if (!base_hz) {
        base_hz = get_clock_rate(1);                    /* EMMC */
        if (!base_hz) {
            extern uint32_t set_clock_rate(uint32_t clock_id, uint32_t speed);
            set_clock_rate(1, 200000000u);
            base_hz = get_clock_rate(1);
        }
        uint32_t caps = erd(E_CAPS);
        if (base_hz < 10000000u || base_hz > 400000000u) base_hz = ((caps >> 8) & 0xff) * 1000000u;
        if (base_hz < 10000000u || base_hz > 400000000u) base_hz = 200000000u;
    }
    kprintf("[WLAN] SDIO: controller clock %u Hz, version %08x\n", base_hz, erd(0xfc));
    ewr(E_CONTROL1, erd(E_CONTROL1) | (1u << 24));    /* reset the host */
    uint64_t t0 = us_now();
    while (erd(E_CONTROL1) & (1u << 24))
        if (us_now() - t0 > 100000) return -1;
    sd_hz = 400000;
    ewr_slow(E_CONTROL0, 0x0f00u | (1u << 6) | (1u << 7));   /* power 3.3 V, card always "inserted" */
    us_wait(5000);
    ewr_slow(E_IRPT_EN, 0);
    ewr_slow(E_IRPT_MASK, 0xffffffffu & ~(1u << 8));       /* status bits, no card interrupt */
    ewr(E_INTERRUPT, 0xffffffffu);
    if (set_clock(400000)) return -2;

    sd_cmd(0, 0, R_NONE, 0, 0, 0, 0, 0);
    us_wait(2000);
    uint32_t ocr = 0;
    if (sd_cmd(5, 0, R_48, 0, 0, 0, 0, &ocr)) return -3;          /* no SDIO card: no answer */
    kprintf("[WLAN] SDIO: OCR %08x, %u function(s)\n", ocr, (ocr >> 28) & 7);
    t0 = us_now();
    for (;;) {
        uint32_t r = 0;
        if (sd_cmd(5, ocr & 0x00ffff00u, R_48, 0, 0, 0, 0, &r) == 0 && (r & 0x80000000u)) break;
        if (us_now() - t0 > 1000000) return -4;
        us_wait(10000);
    }
    uint32_t r6 = 0;
    if (sd_cmd(3, 0, R_48 | F_CRC | F_INDEX, 0, 0, 0, 0, &r6)) return -5;
    uint32_t rca = r6 >> 16;
    if (sd_cmd(7, rca << 16, R_48B | F_CRC | F_INDEX, 0, 0, 0, 0, 0)) return -6;
    /* 4-bit bus, then 25 MHz */
    uint8_t ifc = rb(0, 0x07);
    if (wb(0, 0x07, (uint8_t)((ifc & ~3u) | 2u))) return -7;
    ewr_slow(E_CONTROL0, erd(E_CONTROL0) | 2u);
    if (set_clock(25000000)) return -8;
    /* function 1 on, block sizes 64 (F1) and 512 (F2) */
    if (wb(0, 0x02, 0x02)) return -9;
    t0 = us_now();
    while (!(rb(0, 0x03) & 0x02))
        if (us_now() - t0 > 500000) return -10;
    wb(0, 0x110, 64); wb(0, 0x111, 0);
    wb(0, 0x210, 0); wb(0, 0x211, 2);
    kprintf("[WLAN] SDIO: card ready, 4 bit, %u Hz, function 1 on\n", sd_hz);
    return 0;
}

/* ============================================================================
   2. The chip: backplane, cores, firmware
   ============================================================================ */

#define SB_SBADDRLOW   0x1000a
#define SB_CHIPCLKCSR  0x1000e
#define SB_SDIOPULLUP  0x1000f
#define SB_DEVICE_CTL  0x10009
#define SB_WATERMARK   0x10008
#define SB_MESBUSYCTRL 0x1001d
#define SB_WAKEUPCTRL  0x1001e
#define SB_SLEEPCSR    0x1001f

#define CLK_FORCE_ALP  0x01
#define CLK_FORCE_HT   0x02
#define CLK_ALP_REQ    0x08
#define CLK_HT_REQ     0x10
#define CLK_HWREQ_OFF  0x20
#define CLK_ALP_AV     0x40
#define CLK_HT_AV      0x80

#define BCMA_IOCTL     0x408
#define BCMA_RESET_CTL 0x800

#define CORE_CC     0x800
#define CORE_80211  0x812
#define CORE_SOCRAM 0x80e
#define CORE_SDIO   0x829
#define CORE_CM3    0x82a
#define CORE_CR4    0x83e
#define CORE_PMU    0x827

typedef struct { uint16_t id; uint8_t rev; uint32_t base, wrap; } core_t;
static core_t cores[24];
static int ncores;
static uint32_t sbwin = 0xffffffffu;
static uint32_t chip_id, chip_rev, ram_base, ram_size;
static core_t *c_sdio, *c_arm, *c_cc;
static int arm_cr4;

static int set_window(uint32_t addr)
{
    uint32_t w = addr & 0xffff8000u;
    if (w == sbwin) return 0;
    if (wb(1, SB_SBADDRLOW, (uint8_t)(w >> 8)) || wb(1, SB_SBADDRLOW + 1, (uint8_t)(w >> 16)) ||
        wb(1, SB_SBADDRLOW + 2, (uint8_t)(w >> 24))) { sbwin = 0xffffffffu; return -1; }
    sbwin = w;
    return 0;
}
static uint32_t bp_rd(uint32_t addr)
{
    uint8_t b[4] = { 0xff, 0xff, 0xff, 0xff };
    if (set_window(addr)) return 0xffffffffu;
    if (cmd53(1, 0, (addr & 0x7fff) | 0x8000, 1, b, 4)) return 0xffffffffu;
    return get32(b);
}
static int bp_wr(uint32_t addr, uint32_t v)
{
    uint8_t b[4];
    put32(b, v);
    if (set_window(addr)) return -1;
    return cmd53(1, 1, (addr & 0x7fff) | 0x8000, 1, b, 4);
}
/* RAM of the chip: up to the end of the 32 KB window per transfer */
static int bp_mem(int write, uint32_t addr, uint8_t *buf, uint32_t len)
{
    while (len) {
        uint32_t off = addr & 0x7fff, n = 0x8000 - off;
        if (n > len) n = len;
        if (n > 2048) n = 2048;
        if (set_window(addr)) return -1;
        int rc = cmd53(1, write, off | 0x8000, 1, buf, (n + 3) & ~3u);
        if (rc) return rc;
        addr += n; buf += n; len -= n;
    }
    return 0;
}

static core_t *core_get(uint16_t id)
{
    for (int i = 0; i < ncores; i++) if (cores[i].id == id) return &cores[i];
    return 0;
}

static int core_isup(core_t *c)
{
    uint32_t io = bp_rd(c->wrap + BCMA_IOCTL);
    if ((io & 3u) != 1u) return 0;                       /* FGC off, CLK on */
    return (bp_rd(c->wrap + BCMA_RESET_CTL) & 1u) == 0;
}
static void core_disable(core_t *c, uint32_t prereset, uint32_t reset)
{
    if (!(bp_rd(c->wrap + BCMA_RESET_CTL) & 1u)) {
        bp_wr(c->wrap + BCMA_IOCTL, prereset | 3u);
        bp_rd(c->wrap + BCMA_IOCTL);
        bp_wr(c->wrap + BCMA_RESET_CTL, 1u);
        us_wait(20);
        uint64_t t0 = us_now();
        while (bp_rd(c->wrap + BCMA_RESET_CTL) != 1u && us_now() - t0 < 300) {}
    }
    bp_wr(c->wrap + BCMA_IOCTL, reset | 3u);
    bp_rd(c->wrap + BCMA_IOCTL);
}
static void core_reset(core_t *c, uint32_t prereset, uint32_t reset, uint32_t postreset)
{
    core_disable(c, prereset, reset);
    for (int n = 0; n < 50 && (bp_rd(c->wrap + BCMA_RESET_CTL) & 1u); n++) {
        bp_wr(c->wrap + BCMA_RESET_CTL, 0);
        us_wait(50);
    }
    bp_wr(c->wrap + BCMA_IOCTL, postreset | 1u);
    bp_rd(c->wrap + BCMA_IOCTL);
}

static int erom_scan(void)
{
    uint32_t a = bp_rd(0x18000000u + 0xfc);
    ncores = 0;
    for (int guard = 0; guard < 512 && ncores < (int)(sizeof cores / sizeof cores[0]); guard++) {
        uint32_t v = bp_rd(a); a += 4;
        uint32_t t = v & 0xf;
        if (t == 0xf) break;                                  /* end of table */
        if (!(v & 1) || t != 1) continue;                     /* a component descriptor */
        uint16_t id = (uint16_t)((v >> 8) & 0xfff);
        uint32_t v2 = bp_rd(a); a += 4;
        if ((v2 & 0xf) != 1) return -1;
        uint32_t nmw = (v2 >> 14) & 0x1f, nsw = (v2 >> 19) & 0x1f;
        uint8_t rev = (uint8_t)(v2 >> 24);
        if (nmw + nsw == 0 && id != CORE_PMU && id != 0x84a) continue;
        /* its address descriptors: the first 4K/8K slave = registers, the wrapper */
        uint32_t base = 0, wrap = 0;
        uint32_t d = bp_rd(a);
        uint32_t wtype = 2;                                   /* slave wrapper */
        if ((d & 0xf) == 3) { wtype = 3; a += 4; }             /* master port: master wrapper */
        else if ((d & 0xf) != 5 && (d & 0xf) != 0xd) continue;
        while (!base || !wrap) {
            uint32_t x;
            do { x = bp_rd(a); a += 4; } while ((x & 0xf) != 5 && (x & 0xf) != 0xd && (x & 0xf) != 1 && (x & 0xf) != 0xf);
            if ((x & 0xf) == 1 || (x & 0xf) == 0xf) { a -= 4; break; }
            if (x & 8) a += 4;                                /* upper 32 bits */
            uint32_t szt = (x >> 4) & 3;
            if (szt == 3) { uint32_t sz = bp_rd(a); a += 4; if (sz & 8) a += 4; }
            if (szt != 0 && szt != 1) continue;
            uint32_t st = (x >> 6) & 3;
            if (!base && st == 0) base = x & 0xfffff000u;
            if (!wrap && st == wtype) wrap = x & 0xfffff000u;
        }
        cores[ncores].id = id; cores[ncores].rev = rev; cores[ncores].base = base; cores[ncores].wrap = wrap;
        ncores++;
    }
    return ncores ? 0 : -1;
}

static void set_passive(void)
{
    core_t *d11 = core_get(CORE_80211);
    if (arm_cr4) {
        uint32_t v = bp_rd(c_arm->wrap + BCMA_IOCTL) & 0x20u;
        core_reset(c_arm, v, 0x20u, 0x20u);                   /* CPUHALT */
        if (d11) core_disable(d11, 0x0cu, 0x04u);             /* PHYRESET|PHYCLKEN, PHYCLKEN */
    } else {
        core_disable(c_arm, 0, 0);
        if (d11) core_reset(d11, 0x0cu, 0x04u, 0x04u);
        core_t *sr = core_get(CORE_SOCRAM);
        if (sr) {
            core_reset(sr, 0, 0, 0);
            if (chip_id == 43430) {                            /* no bank 3 remap */
                bp_wr(sr->base + 0x10, 3);
                bp_wr(sr->base + 0x44, 0);
            }
        }
    }
}

static int ram_info(void)
{
    if (arm_cr4) {
        uint32_t cap = bp_rd(c_arm->base + 0x04);
        uint32_t nb = (cap & 0xf) + ((cap >> 4) & 0xf);
        ram_size = 0;
        for (uint32_t i = 0; i < nb; i++) {
            bp_wr(c_arm->base + 0x40, i);
            uint32_t info = bp_rd(c_arm->base + 0x44);
            uint32_t bs = (info & 0x200u) ? 1024u : 8192u;
            ram_size += ((info & 0x7f) + 1) * bs;
        }
        ram_base = (chip_id == 0x4345) ? 0x198000u : 0x180000u;
    } else {
        core_t *sr = core_get(CORE_SOCRAM);
        if (!sr) return -1;
        if (!core_isup(sr)) core_reset(sr, 0, 0, 0);
        uint32_t ci = bp_rd(sr->base + 0x00);
        uint32_t nb = (ci >> 4) & 0xf;
        ram_size = 0;
        for (uint32_t i = 0; i < nb; i++) {
            bp_wr(sr->base + 0x10, i);
            uint32_t info = bp_rd(sr->base + 0x40);
            ram_size += ((info & 0x7f) + 1) * 8192u;
        }
        ram_base = 0;
    }
    return (ram_size && ram_size <= 4u * 1024 * 1024) ? 0 : -1;
}

static int chip_attach(void)
{
    sbwin = 0xffffffffu;
    /* PLL off until the chip is known, ALP requested */
    wb(1, SB_CHIPCLKCSR, CLK_HWREQ_OFF | CLK_ALP_REQ);
    uint8_t c = rb(1, SB_CHIPCLKCSR);
    if ((c & ~(CLK_ALP_AV | CLK_HT_AV)) != (CLK_HWREQ_OFF | CLK_ALP_REQ)) {
        kprintf("[WLAN] chip: clock register wrote 28, read %02x\n", c);
        return -1;
    }
    uint64_t t0 = us_now();
    while (!((c = rb(1, SB_CHIPCLKCSR)) & CLK_ALP_AV))
        if (us_now() - t0 > 100000) { kprintf("[WLAN] chip: no ALP clock (%02x)\n", c); return -2; }
    wb(1, SB_CHIPCLKCSR, CLK_HWREQ_OFF | CLK_FORCE_ALP);
    us_wait(65);
    wb(1, SB_SDIOPULLUP, 0);
    uint32_t id = bp_rd(0x18000000u);
    chip_id = id & 0xffff;
    chip_rev = (id >> 16) & 0xf;
    kprintf("[WLAN] chip: id %08x -> %u (0x%x) rev %u, type %u\n", id, chip_id, chip_id, chip_rev, (id >> 28) & 0xf);
    if (((id >> 28) & 0xf) != 1) return -3;                    /* AXI backplane only */
    if (erom_scan()) return -4;
    for (int i = 0; i < ncores; i++)
        kprintf("[WLAN]   core %03x rev %u at %08x wrapper %08x\n", cores[i].id, cores[i].rev, cores[i].base, cores[i].wrap);
    c_cc = core_get(CORE_CC);
    c_sdio = core_get(CORE_SDIO);
    c_arm = core_get(CORE_CR4);
    arm_cr4 = c_arm != 0;
    if (!c_arm) c_arm = core_get(CORE_CM3);
    if (!c_cc || !c_sdio || !c_arm) return -5;
    set_passive();
    if (ram_info()) return -6;
    kprintf("[WLAN] chip: ARM %s, RAM %u KB at %06x\n", arm_cr4 ? "CR4" : "CM3", ram_size >> 10, ram_base);
    /* keep the SDIO core awake (rev >= 12), backplane reset with the card,
       PMU state reload with it */
    if (c_sdio->rev >= 12) {
        uint8_t s = rb(1, SB_SLEEPCSR);
        if (!(s & 1)) wb(1, SB_SLEEPCSR, (uint8_t)(s | 1));
    }
    wb(0, 0xf1, (uint8_t)(rb(0, 0xf1) | 2));
    bp_wr(c_cc->base + 0x600, bp_rd(c_cc->base + 0x600) | (2u << 13));
    return 0;
}

/* which files: amiga/wlan/<name>.bin/.txt/.clm_blob */
static const char *fw_name(void)
{
    if (chip_id == 43430) return chip_rev >= 2 ? "43436" : "43430";
    if (chip_id == 0x4345) return chip_rev == 9 ? "43456" : "43455";
    if (chip_id == 43436) return "43436";
    return 0;
}

static uint8_t *fw_load(const char *name, const char *ext, uint32_t *len, uint32_t extra)
{
    char path[48] = "amiga/wlan/";
    int j = 11;
    for (int k = 0; name[k]; k++) path[j++] = name[k];
    path[j++] = '.';
    for (int k = 0; ext[k]; k++) path[j++] = ext[k];
    path[j] = 0;
    bm_file_t f;
    if (bm_fat_find(path, &f) || f.is_dir || !f.size || f.size > 1024 * 1024) return 0;
    uint8_t *b = tlsf_malloc(tlsf, (uint32_t)f.size + extra + 8);
    if (!b) return 0;
    int n = bm_fat_read(&f, b, (uint32_t)f.size);
    if (n != (int)f.size) { tlsf_free(tlsf, b); return 0; }
    *len = (uint32_t)n;
    return b;
}

/* text NVRAM -> "key=value\0...", padded, with the length token */
static uint32_t nvram_pack(uint8_t *t, uint32_t n)
{
    uint32_t o = 0, i = 0;
    while (i < n) {
        while (i < n && (t[i] == ' ' || t[i] == '\t' || t[i] == '\r' || t[i] == '\n')) i++;
        if (i >= n) break;
        if (t[i] == '#') { while (i < n && t[i] != '\n') i++; continue; }
        uint32_t s = o;
        int eq = 0;
        while (i < n && t[i] != '\n' && t[i] != '\r') { if (t[i] == '=') eq = 1; t[o++] = t[i++]; }
        while (o > s && (t[o - 1] == ' ' || t[o - 1] == '\t')) o--;
        if (!eq) { o = s; continue; }
        t[o++] = 0;
    }
    /* boardrev default as Linux does */
    int have = 0;
    for (uint32_t k = 0; k + 9 <= o; k++) if (!memcmp(t + k, "boardrev=", 9) && (k == 0 || t[k - 1] == 0)) have = 1;
    if (!have) { memcpy(t + o, "boardrev=0xff", 13); o += 13; t[o++] = 0; }
    uint32_t len = (o + 1 + 3) & ~3u;
    while (o < len) t[o++] = 0;
    uint32_t w = len / 4;
    put32(t + len, (~w << 16) | (w & 0xffff));
    return len + 4;
}

/* ============================================================================
   3. SDPCM / BCDC
   ============================================================================ */

#define SD_INTSTATUS   0x20
#define SD_HOSTINTMASK 0x24
#define SD_TOSBMAILBOX 0x40
#define SD_TOSBMBDATA  0x48
#define SD_TOHOSTMBDATA 0x4c
#define I_HMB_FRAME    (1u << 6)
#define I_HMB_HOST     (1u << 7)

static uint8_t tx_seq = 255, tx_max, rx_seq;   /* as Linux: one frame until the chip tells its window */
static uint16_t ioc_id;
static uint8_t rxb[2048 + 64] __attribute__((aligned(8)));
static uint8_t txb[2048 + 512] __attribute__((aligned(8)));
static uint8_t ioc_resp[1600];
static int ioc_resp_len, ioc_resp_status, ioc_waiting;
static uint16_t ioc_want, ioc_want_min;   /* v1.43: retries of one setting take any of their answers */
static int ioc_retry;                     /* inside iovar_set3/ioctl_set3 after the first try */
static uint32_t rx_frames, tx_frames, rx_drops, tx_drops, ev_count, rx_bcast, rx_mcast, rx_data;

static void handle_frame(uint8_t *f, uint32_t len);
static void hs_rx(const uint8_t *e, uint32_t n);

static int f2_write(uint8_t *buf, uint32_t len)
{
    uint32_t n = (len + 3) & ~3u;
    if (n > 512) n = (n + 511) & ~511u;                   /* whole blocks */
    for (uint32_t k = len; k < n; k++) buf[k] = 0;
    return cmd53(2, 1, 0x8000, 1, buf, n);
}

static int credit(void) { uint8_t d = (uint8_t)(tx_max - tx_seq); return d != 0 && !(d & 0x80); }

/* Of two frames given to it right after each other the chip can overlook the
   second: it keeps it until something else happens (a frame by radio, the next
   one from us). The answer to a write on the share left 230 ms late that way,
   when the PC asked again, and commands went unanswered for 2 s. Measured on
   the Pi 500, 2026-12-22, single writes later than 100 ms: without a pause
   nearly all, with 100 us before every frame about one in seven, with wake_chip()
   as well none of 120. */
#define TX_GAP_US  100
#define TX_WAKE_US 3000
static uint64_t tx_end, wake_t;            /* the last frame's end; the last one that wake_chip() looks after */
static int wake_due, wake_own;

static int send_frame(int chan, uint8_t *buf, uint32_t len)
{
    while (us_now() - tx_end < TX_GAP_US) {}
    if (!wake_own) { wake_due = 1; wake_t = us_now(); }
    /* buf: 12 bytes room in front already used by the caller */
    put16(buf, len); put16(buf + 2, ~len & 0xffff);
    put32(buf + 4, tx_seq | ((uint32_t)chan << 8) | (12u << 24));
    put32(buf + 8, 0);
    tx_seq++;
    int rc = f2_write(buf, len);
    tx_end = us_now();
    if (rc) kprintf("[WLAN] send on channel %d: error %d\n", chan, rc);
    else tx_frames++;
    return rc;
}

/* a small command after the last of some frames: with it the chip also finds one
   it had overlooked */
static void wake_chip(void)
{
    static uint8_t b[64] __attribute__((aligned(8)));
    if (!wake_due || us_now() - wake_t < TX_WAKE_US || !credit()) return;
    wake_due = 0;
    memset(b, 0, sizeof b);                                    /* "which version?" - nobody waits for the answer */
    /* its number: one before those handle_frame() takes, so that its answer never
       counts as the one to a setting that is being repeated */
    put32(b + 12, 1); put32(b + 16, 4); put32(b + 20, (uint32_t)(uint16_t)(ioc_want_min - 1) << 16);
    wake_own = 1; send_frame(0, b, 12 + 16 + 4); wake_own = 0;
}

/* frames from the chip: as long as it says there are */
static int rx_big;
static int read_frames(int max)
{
    int got = 0;
    for (; got < max; got++) {
        if (cmd53(2, 0, 0x8000, 0, rxb, 64)) return -1;
        uint32_t len = get16(rxb), chk = get16(rxb + 2);
        if (!(len | chk)) break;                              /* no more */
        if (((len ^ chk) & 0xffff) != 0xffff || len < 12 || len > 2048) {
            kprintf("[WLAN] bad frame header %04x/%04x\n", len, chk);
            /* abort the frame: tell the chip (terminate read) */
            wb(0, 0x06, 2);                                   /* abort function 2 */
            bp_wr(c_sdio->base + SD_TOSBMAILBOX, 1u);          /* NAK */
            break;
        }
        if (len > 64) {
            /* like brcmfmac: read the rest in ONE transfer; above the F2
               block size pad it to whole blocks so no byte-mode tail
               follows a block read (that desyncs the F2 FIFO) */
            uint32_t rest = (len - 64 + 3) & ~3u;
            if (rest > fn_blk[2]) rest = (rest + fn_blk[2] - 1) & ~(fn_blk[2] - 1);
            if (cmd53(2, 0, 0x8000, 0, rxb + 64, rest)) {
                kprintf("[WLAN] rx read error, frame %u bytes\n", len);
                return -1;
            }
            if (len > 600 && rx_big < 5) {
                rx_big++;
                kprintf("[WLAN] big frame %u bytes (read %u)\n", len, rest + 64);
            }
        }
        uint32_t sw2 = get32(rxb + 8);
        uint8_t mx = (uint8_t)(sw2 >> 8);
        if ((uint8_t)(mx - tx_seq) <= 0x40) tx_max = mx;
        rx_seq = rxb[4] + 1;
        handle_frame(rxb, len);
        rx_frames++;
    }
    return got;
}

static uint32_t last_poll_us;
static int rx_more;                 /* 16 frames read and maybe more waiting */
static uint64_t rx_check_us;
static void poll(void)
{
    uint32_t is = bp_rd(c_sdio->base + SD_INTSTATUS);
    if (is == 0xffffffffu) return;
    if (is) bp_wr(c_sdio->base + SD_INTSTATUS, is);
    if (is & I_HMB_HOST) {
        uint32_t d = bp_rd(c_sdio->base + SD_TOHOSTMBDATA);
        bp_wr(c_sdio->base + SD_TOSBMAILBOX, 2u);              /* INT_ACK */
        if (d & 0x10) kprintf("[WLAN] the chip's firmware halted (%08x)\n", d);
    }
    /* the chip raises "frame" once; frames left over after a round of 16
       raise nothing more - read on until it says there are none (as Linux
       does with rxpending), and look once every 100 ms anyway. Before, the
       first burst of network traffic after connecting stopped all receiving. */
    uint64_t now = us_now();
    if ((is & I_HMB_FRAME) || rx_more || now - rx_check_us > 100000) {
        rx_check_us = now;
        int got = read_frames(16);
        rx_more = got >= 16;
    }
}

/* ---- ioctl / iovar ---- */

static int ioctl_x(int set, uint32_t cmd, const void *in, uint32_t inlen, void *out, uint32_t outlen)
{
    uint32_t plen = inlen > outlen ? inlen : outlen;
    if (plen > 1500) plen = 1500;
    uint64_t t0 = us_now();
    while (!credit()) {
        poll();
        if (us_now() - t0 > 500000) { kprintf("[WLAN] ioctl %u: no credit\n", cmd); return -1; }
    }
    uint8_t *p = txb;
    memset(p, 0, 12 + 16 + plen + 4);
    ioc_id++;
    put32(p + 12, cmd);
    put32(p + 16, plen);
    put32(p + 20, ((uint32_t)ioc_id << 16) | (set ? 2u : 0u));
    put32(p + 24, 0);
    if (in && inlen) memcpy(p + 28, in, inlen);
    ioc_want = ioc_id;
    if (!ioc_retry) ioc_want_min = ioc_id;
    ioc_waiting = 1;
    ioc_resp_len = -1;
    if (send_frame(0, p, 12 + 16 + plen)) { ioc_waiting = 0; return -2; }
    t0 = us_now();
    while (ioc_resp_len < 0) {
        poll();
        wake_chip();
        if (us_now() - t0 > 2000000) { ioc_waiting = 0; kprintf("[WLAN] ioctl %u: no answer\n", cmd); return -3; }
    }
    ioc_waiting = 0;
    if (out && outlen) {
        uint32_t n = (uint32_t)ioc_resp_len < outlen ? (uint32_t)ioc_resp_len : outlen;
        memcpy(out, ioc_resp, n);
    }
    return ioc_resp_status;
}
static int __attribute__((unused)) ioctl_set_int(uint32_t cmd, uint32_t v) { uint8_t b[4]; put32(b, v); return ioctl_x(1, cmd, b, 4, 0, 0); }

static int iovar_set(const char *name, const void *data, uint32_t len)
{
    uint8_t b[1500];
    uint32_t n = (uint32_t)strlen(name) + 1;
    if (n + len > sizeof b) return -1;
    memcpy(b, name, n);
    if (len) memcpy(b + n, data, len);
    return ioctl_x(1, 263, b, n + len, 0, 0);
}
static int iovar_set_int(const char *name, uint32_t v) { uint8_t b[4]; put32(b, v); return iovar_set(name, b, 4); }
/* settings the chip must take: up to three tries (right after the start the
   firmware is busy now and then and lets a command go unanswered) */
static int iovar_set3(const char *name, const void *data, uint32_t len)
{
    int rc = 0;
    /* the same setting again: a late answer to an earlier try counts too
       (the Pi 400's chip takes over 2 s for some, e.g. after the CLM) */
    for (int k = 0; k < 3; k++) { ioc_retry = k > 0; rc = iovar_set(name, data, len); if (!rc) break; }
    ioc_retry = 0;
    return rc;
}
static int ioctl_set3(uint32_t cmd, uint32_t v)
{
    int rc = 0;
    for (int k = 0; k < 3; k++) { uint8_t b[4]; put32(b, v); ioc_retry = k > 0; rc = ioctl_x(1, cmd, b, 4, 0, 0); if (!rc) break; }
    ioc_retry = 0;
    return rc;
}
static int iovar_get(const char *name, void *out, uint32_t len)
{
    uint8_t b[1500];
    uint32_t n = (uint32_t)strlen(name) + 1;
    if (n > len) { if (n > sizeof b) return -1; }
    memset(b, 0, sizeof b);
    memcpy(b, name, n);
    uint32_t q = len > n ? len : n;
    int rc = ioctl_x(0, 262, b, q, b, q);
    if (rc == 0) memcpy(out, b, len);
    return rc;
}

/* ---- events, scan results, Ethernet frames ---- */

static void (*eth_rx)(const uint8_t *, uint32_t);
void bm_wlan_set_rx(void (*cb)(const uint8_t *, uint32_t)) { eth_rx = cb; }

#define EV_SET_SSID 0
#define EV_DEAUTH 5
#define EV_DEAUTH_IND 6
#define EV_DISASSOC 11
#define EV_DISASSOC_IND 12
#define EV_LINK 16
#define EV_PSK_SUP 46
#define EV_ESCAN 69

static volatile int link_up, keyed, join_done, join_fail;
static int joining;                                             /* a join under way: deauth = failed */
static int scanning, scan_tries, join_scanned;
static uint64_t scan_again_at;
static uint16_t scan_sync;
static uint64_t scan_t;

/* every access point seen in this search (one name can come from several:
   a repeater sends the same name and password as the router) */
static uint8_t seen_ap[32][6];
static int n_seen_ap;

static void scan_rsn(bm_wlan_net_t *n, const uint8_t *bi, uint32_t blen)
{
    n->rsn_len = 0;
    /* the RSN element among the beacon's elements (wl_bss_info: ie_offset 116, ie_length 120) */
    uint32_t io = get16(bi + 116), il = get32(bi + 120);
    if (io >= 128 && io + il <= blen)
        for (uint32_t i = 0; i + 2 <= il; i += 2u + bi[io + i + 1]) {
            const uint8_t *e = bi + io + i;
            if (i + 2u + e[1] > il) break;
            if (e[0] == 0x30 && e[1] + 2u <= sizeof n->rsn) { memcpy(n->rsn, e, e[1] + 2u); n->rsn_len = e[1] + 2; break; }
        }
}

static void scan_add(const uint8_t *bi, uint32_t avail)
{
    if (avail < 128) return;
    uint32_t blen = get32(bi + 4);
    if (blen < 80 || blen > avail) return;
    uint32_t sl = bi[18];
    if (!sl || sl > 32) return;                               /* hidden networks: not listed */
    char ssid[33];
    memcpy(ssid, bi + 19, sl); ssid[sl] = 0;
    for (uint32_t k = 0; k < sl; k++) if (!ssid[k]) return;
    int rssi = (int16_t)get16(bi + 78);
    int secure = (get16(bi + 16) & 0x10) != 0;
    uint32_t cs = get16(bi + 72);
    int ch = (int)(cs & 0xff);
    const uint8_t *bs = bi + 8;
    int fresh = 1;
    for (int i = 0; i < n_seen_ap; i++) if (!memcmp(seen_ap[i], bs, 6)) fresh = 0;
    if (fresh && n_seen_ap < 32) memcpy(seen_ap[n_seen_ap++], bs, 6);
    for (int i = 0; i < w_ntmp; i++)
        if (!strcmp(w_scan_tmp[i].ssid, ssid)) {
            bm_wlan_net_t *o = &w_scan_tmp[i];
            if (fresh) {
                o->aps++;
                kprintf("[WLAN] \"%s\" from %d access points: %02x:%02x:%02x:%02x:%02x:%02x %d dBm channel %d, "
                        "%02x:%02x:%02x:%02x:%02x:%02x %d dBm channel %d\n", ssid, o->aps,
                        o->bssid[0], o->bssid[1], o->bssid[2], o->bssid[3], o->bssid[4], o->bssid[5], o->rssi, o->channel,
                        bs[0], bs[1], bs[2], bs[3], bs[4], bs[5], rssi, ch);
            }
            if (rssi > o->rssi) {                          /* the stronger one wins */
                o->rssi = rssi; o->channel = ch; o->secure = secure;
                memcpy(o->bssid, bs, 6);
                scan_rsn(o, bi, blen);
            }
            return;
        }
    if (w_ntmp >= BM_WLAN_MAXNETS) return;
    bm_wlan_net_t *n = &w_scan_tmp[w_ntmp++];
    scpy(n->ssid, ssid, sizeof n->ssid);
    memcpy(n->bssid, bs, 6);
    n->aps = 1;
    scan_rsn(n, bi, blen);
    n->rssi = rssi;
    n->secure = secure;
    n->channel = ch;
}

static void scan_finish(void)
{
    /* strongest first */
    for (int i = 1; i < w_ntmp; i++)
        for (int j = i; j > 0 && w_scan_tmp[j].rssi > w_scan_tmp[j - 1].rssi; j--) {
            bm_wlan_net_t t = w_scan_tmp[j]; w_scan_tmp[j] = w_scan_tmp[j - 1]; w_scan_tmp[j - 1] = t;
        }
    for (int i = 0; i < w_ntmp; i++) w_nets[i] = w_scan_tmp[i];
    w_nnets = w_ntmp;
    scanning = 0;
    kprintf("[WLAN] scan: %d network(s) (%u ms)\n", w_ntmp, (uint32_t)(us_now() / 1000));
}

static void handle_event(const uint8_t *e, uint32_t n)
{
    /* e: Ethernet header (14), Broadcom header (10), message (48), data */
    if (n < 72) return;
    const uint8_t *m = e + 24;
    uint32_t type = be32(m + 4), status = be32(m + 8), reason = be32(m + 12), dlen = be32(m + 20);
    uint16_t flags = (uint16_t)be16(m + 2);
    const uint8_t *d = m + 48;
    if (dlen > n - 72) dlen = n - 72;
    ev_count++;
    switch (type) {
    case EV_ESCAN:
        if (!scanning) break;
        if (dlen >= 10 && get16(d + 8) != scan_sync) break;        /* an older, aborted scan */
        if (status == 8 && dlen >= 12) {                       /* partial: results */
            uint32_t cnt = get16(d + 10);
            const uint8_t *bi = d + 12;
            uint32_t left = dlen - 12;
            for (uint32_t i = 0; i < cnt && left >= 128; i++) {
                uint32_t bl = get32(bi + 4);
                scan_add(bi, left);
                if (bl < 128 || bl > left) break;
                bi += bl; left -= bl;
            }
        } else if (status != 8) {
            kprintf("[WLAN] scan ended: status %u, %d network(s) so far\n", status, w_ntmp);
            if (w_ntmp == 0 && scan_tries < 2) {               /* aborted (the chip was busy): once more */
                scan_tries++;
                scanning = 0;
                scan_again_at = us_now() + 500000;
                break;
            }
            scan_finish();
        }
        break;
    case EV_SET_SSID:
        kprintf("[WLAN] event: join %s (status %u)\n", status == 0 ? "ok" : "failed", status);
        if (status == 0) join_done = 1; else join_fail = (int)(status + 1);
        break;
    case EV_PSK_SUP:
        kprintf("[WLAN] event: key exchange status %u reason %u\n", status, reason);
        if (status == 6) keyed = 1;                           /* FWSUP completed */
        else if (status == 7 || status >= 8 || (status == 0 && join_done)) join_fail = 100 + (int)status;   /* timeout: wrong password */
        break;
    case EV_LINK:
        kprintf("[WLAN] event: link %s (reason %u)\n", (flags & 1) ? "up" : "down", reason);
        link_up = flags & 1;
        break;
    case EV_DEAUTH: case EV_DEAUTH_IND: case EV_DISASSOC: case EV_DISASSOC_IND:
        kprintf("[WLAN] event: %u (reason %u)\n", type, reason);
        link_up = 0;
        /* thrown out while joining: reason 15 / 2 = the key exchange failed */
        if (joining && !keyed) join_fail = 200 + (int)reason;
        break;
    default:
        break;
    }
}

static void handle_frame(uint8_t *f, uint32_t len)
{
    uint32_t sw = get32(f + 4);
    uint32_t chan = (sw >> 8) & 0xf, doff = (sw >> 24) & 0xff;
    if (doff < 12 || doff > len) return;
    uint8_t *p = f + doff;
    uint32_t n = len - doff;
    if (chan == 0) {                                            /* command answer */
        if (n < 16) return;
        uint32_t fl = get32(p + 8);
        uint16_t id = (uint16_t)(fl >> 16);
        if (!ioc_waiting || (uint16_t)(id - ioc_want_min) > (uint16_t)(ioc_want - ioc_want_min)) return;
        uint32_t st = get32(p + 12);
        int len2 = (int)n - 16;
        if (len2 > (int)sizeof ioc_resp) len2 = sizeof ioc_resp;
        memcpy(ioc_resp, p + 16, (uint32_t)len2);
        ioc_resp_status = (fl & 1) ? (int)(st ? st : 1) : 0;
        if (ioc_resp_status > 0) ioc_resp_status = -100 - ioc_resp_status;
        ioc_resp_len = len2;
        return;
    }
    if (chan == 1 || chan == 2) {                               /* BDC header, then Ethernet */
        if (n < 4) return;
        uint32_t bdc = 4 + (uint32_t)p[3] * 4;
        if (bdc > n) return;
        p += bdc; n -= bdc;
        if (n < 14) return;
        if (p[12] == 0x88 && p[13] == 0x6c) { handle_event(p, n); return; }
        if (p[12] == 0x88 && p[13] == 0x8e) { hs_rx(p, n); return; }   /* EAPOL: the key exchange */
        if (chan == 2) rx_data++;
        if (chan == 2 && (p[0] & 1)) { if (p[0] == 0xff) rx_bcast++; else rx_mcast++; }
        if (chan == 2 && eth_rx && link_up) eth_rx(p, n);
        else rx_drops++;
    }
}

/* ---- Ethernet out (lwIP) ---- */

#define TXQ 64          /* more than one connection's window (16 packets, lwipopts.h): with 16 a
                           download filled it and the answers of all others, pings too, were lost */
static uint8_t txq_buf[TXQ][1536];
static uint16_t txq_len[TXQ];
static volatile uint32_t txq_wr, txq_rd;

int bm_wlan_tx(const uint8_t *eth, uint32_t len)
{
    if (w_state != BM_WLAN_CONNECTED || len > 1514) { tx_drops++; return -1; }
    if (txq_wr - txq_rd >= TXQ) { tx_drops++; return -1; }
    uint32_t k = txq_wr % TXQ;
    memcpy(txq_buf[k], eth, len);
    txq_len[k] = (uint16_t)len;
    txq_wr++;
    return 0;
}

static void tx_drain(void)
{
    while (txq_rd != txq_wr && credit()) {
        uint32_t k = txq_rd % TXQ;
        uint32_t n = txq_len[k];
        uint8_t *p = txb;
        memset(p, 0, 16);
        p[12] = 2u << 4;                                       /* BDC version 2 */
        memcpy(p + 16, txq_buf[k], n);
        send_frame(2, p, 16 + n);
        txq_rd++;
    }
}

/* ============================================================================
   4. Start, scan, join - a state machine on core 2
   ============================================================================ */

enum { S_IDLE, S_PWR_CFG, S_PWR_LOW, S_PWR_HIGH, S_SDIO, S_CHIP, S_FW, S_NV, S_BOOT, S_F2, S_PROTO, S_RUN, S_FAIL };
static int st = S_IDLE;
static uint64_t st_t;
static uint8_t *fwb, *nvb;
static uint32_t fwn, nvn, fwpos;
static const char *fwname;

static void go(int s) { st = s; st_t = us_now(); }
static void fail(const char *why)
{
    set_err(why);
    kprintf("[WLAN] off: %s\n", why);
    if (fwb) { tlsf_free(tlsf, fwb); fwb = 0; }
    if (nvb) { tlsf_free(tlsf, nvb); nvb = 0; }
    w_state = BM_WLAN_FAILED;
    go(S_FAIL);
}

static int clm_load(void)
{
    uint32_t n = 0;
    uint8_t *b = fw_load(fwname, "clm_blob", &n, 0);
    if (!b) { kprintf("[WLAN] no CLM file - the firmware's built-in channel rules\n"); return 0; }
    uint8_t chunk[12 + 1400];
    uint32_t pos = 0;
    int rc = 0;
    uint16_t flag = 2;                                          /* DL_BEGIN */
    while (pos < n && !rc) {
        uint32_t c = n - pos > 1400 ? 1400 : n - pos;
        if (pos + c >= n) flag |= 4;                           /* DL_END */
        put16(chunk, flag | (1u << 12));
        put16(chunk + 2, 2);                                   /* CLM */
        put32(chunk + 4, c);
        put32(chunk + 8, 0);
        memcpy(chunk + 12, b + pos, c);
        rc = iovar_set("clmload", chunk, 12 + c);
        flag &= (uint16_t)~2u;
        pos += c;
    }
    tlsf_free(tlsf, b);
    kprintf("[WLAN] CLM %u bytes: %s\n", n, rc ? "refused" : "loaded");
    return rc;
}

/* the events we need: without them no scan results and no key exchange */
static int events_ok;
static int events_set(void)
{
    uint8_t ev[16];
    memset(ev, 0, sizeof ev);
    const int evs[] = { EV_SET_SSID, EV_DEAUTH, EV_DEAUTH_IND, EV_DISASSOC, EV_DISASSOC_IND, EV_LINK, EV_PSK_SUP, EV_ESCAN };
    for (unsigned i = 0; i < sizeof evs / sizeof evs[0]; i++) ev[evs[i] / 8] |= (uint8_t)(1u << (evs[i] % 8));
    int rc = iovar_set3("event_msgs", ev, sizeof ev);
    events_ok = rc == 0;
    return rc;
}

static int proto_init(void)
{
    char ver[128];
    memset(ver, 0, sizeof ver);
    if (iovar_get("ver", ver, sizeof ver - 1) == 0) {
        for (int i = 0; ver[i]; i++) if (ver[i] == '\n' || ver[i] == '\r') ver[i] = ' ';
        kprintf("[WLAN] firmware: %s\n", ver);
    }
    iovar_set_int("bus:txglom", 0);                            /* no superframes to us */
    uint8_t mac[8];
#ifdef AGA_PI5
    const uint8_t *own = pi500_wlan_mac();
    int ro = own ? iovar_set3("cur_etheraddr", own, 6) : 0;
    kprintf("[WLAN] Pi 500: own address %s (%d)\n", own ? "from the device tree" : "not in the device tree", ro);
#endif
    if (iovar_get("cur_etheraddr", mac, 6) == 0) memcpy(w_mac, mac, 6);
    kprintf("[WLAN] MAC %02x:%02x:%02x:%02x:%02x:%02x\n", w_mac[0], w_mac[1], w_mac[2], w_mac[3], w_mac[4], w_mac[5]);
    clm_load();
    /* country: Germany (channels 1-13) */
    {
        uint8_t cc[12];
        memset(cc, 0, sizeof cc);
        cc[0] = 'D'; cc[1] = 'E';
        put32(cc + 4, 0xffffffffu);
        cc[8] = 'D'; cc[9] = 'E';
        int rc = iovar_set3("country", cc, 12);
        if (rc) kprintf("[WLAN] country DE: %d\n", rc);
    }
    /* events: join, link, deauth/disassoc, key exchange, scan results */
    uint8_t ev[16];
    memset(ev, 0, sizeof ev);
    if (events_set()) kprintf("[WLAN] event mask refused - again before the next scan\n");
    /* every multicast frame to us: mDNS (Mac Finder, pi4000.local),
       WS-Discovery (Windows "Netzwerk"), NetBIOS broadcasts */
    { uint8_t one[4]; put32(one, 1); if (iovar_set3("allmulti", one, 4)) kprintf("[WLAN] allmulti refused\n"); }

    ioctl_set3(86, 0);                                          /* PM off: answers at once */
    if (ioctl_set3(2, 1)) { kprintf("[WLAN] UP refused\n"); return -1; }
    return 0;
}

static int start_scan(void)
{
    uint8_t p[8 + 64];
    memset(p, 0, sizeof p);
    put32(p, 1);                                                /* version */
    put16(p + 4, 1);                                            /* start */
    put16(p + 6, ++scan_sync);
    uint8_t *s = p + 8;
    memset(s + 36, 0xff, 6);                                     /* any BSSID */
    s[42] = 2;                                                   /* any BSS type */
    s[43] = 0;                                                   /* active */
    put32(s + 44, 0xffffffffu); put32(s + 48, 0xffffffffu);
    put32(s + 52, 0xffffffffu); put32(s + 56, 0xffffffffu);
    put32(s + 60, 0);
    if (!events_ok) events_set();
    w_ntmp = 0;
    n_seen_ap = 0;
    scanning = 1;
    scan_t = us_now();
    int rc = iovar_set("escan", p, sizeof p);
    if (rc) { scanning = 0; kprintf("[WLAN] scan refused (%d)\n", rc); }
    return rc;
}

/* ---- WPA2-PSK key exchange on our side (as wpa_supplicant does it for Linux):
   for firmware that does not take the passphrase itself. IEEE 802.11-2016
   12.7.6. The frames come in on core 2's poll (maybe inside an ioctl wait),
   so they are only stored there and answered from the service loop. ---- */

static int hs_on;                          /* this join: the exchange is ours */
static uint8_t hs_pmk[32], hs_ptk[48], hs_anonce[32], hs_snonce[32], hs_aa[6];
static int hs_have_ptk;
static uint8_t hs_rsnie[64];
static int hs_rsnie_len;
static uint8_t hs_in[600];
static volatile int hs_in_len;             /* a frame waiting for the service loop */
static uint8_t hs_tk_install[48];
static uint64_t hs_install_at;             /* 0 = nothing to install */
static uint8_t hs_gtk[32], hs_gtk_rsc[8];
static int hs_gtk_len, hs_gtk_id;
static int hs_gtk_pending;

static void hs_rx(const uint8_t *e, uint32_t n)
{
    if (!hs_on || n < 14 + 99 || n > sizeof hs_in || hs_in_len) return;
    memcpy(hs_in, e, n);
    hs_in_len = (int)n;
}
static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static void pbe16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

static void hs_random(uint8_t *out, int n)
{
    static uint32_t ctr;
    uint8_t m[32], h[20];
    while (n > 0) {
        uint64_t c; __asm__ volatile("mrs %0, cntpct_el0" : "=r"(c));
        put32(m, (uint32_t)c); put32(m + 4, (uint32_t)(c >> 32)); put32(m + 8, ++ctr);
        memcpy(m + 12, w_mac, 6); memcpy(m + 18, hs_anonce, 14);
        bm_hmac_sha1(hs_pmk, 32, m, 32, h);
        int k = n < 20 ? n : 20;
        memcpy(out, h, (size_t)k);
        out += k; n -= k;
    }
}
static int ge(const uint8_t *a, const uint8_t *b, int n) { return memcmp(a, b, (size_t)n) > 0; }

static void hs_make_ptk(void)
{
    uint8_t b[76];
    const uint8_t *m1 = ge(hs_aa, w_mac, 6) ? w_mac : hs_aa, *m2 = m1 == w_mac ? hs_aa : w_mac;
    memcpy(b, m1, 6); memcpy(b + 6, m2, 6);
    const uint8_t *n1 = ge(hs_anonce, hs_snonce, 32) ? hs_snonce : hs_anonce, *n2 = n1 == hs_snonce ? hs_anonce : hs_snonce;
    memcpy(b + 12, n1, 32); memcpy(b + 44, n2, 32);
    bm_wpa_prf(hs_pmk, 32, "Pairwise key expansion", b, 76, hs_ptk, 48);
    hs_have_ptk = 1;
}

/* an EAPOL-Key frame to the access point (not through lwIP: before the keys) */
static void hs_send(uint8_t ver, uint16_t info, const uint8_t *replay, const uint8_t *nonce, const uint8_t *data, int dlen)
{
    uint8_t f[16 + 14 + 99 + 64];
    uint8_t *e = f + 16;
    memset(f, 0, sizeof f);
    f[12] = 2u << 4;                                           /* BDC version 2 */
    memcpy(e, hs_aa, 6); memcpy(e + 6, w_mac, 6);
    e[12] = 0x88; e[13] = 0x8e;
    uint8_t *k = e + 14;
    int blen = 95 + dlen;
    k[0] = ver ? ver : 1; k[1] = 3; pbe16(k + 2, (uint32_t)blen);
    k[4] = 2;                                                  /* RSN descriptor */
    pbe16(k + 5, info);
    pbe16(k + 7, 0);
    memcpy(k + 9, replay, 8);
    if (nonce) memcpy(k + 17, nonce, 32);
    pbe16(k + 97, (uint32_t)dlen);
    if (dlen) memcpy(k + 99, data, (size_t)dlen);
    uint8_t mic[20];
    bm_hmac_sha1(hs_ptk, 16, k, (size_t)(99 + dlen), mic);       /* KCK, MIC field still 0 */
    memcpy(k + 81, mic, 16);
    uint64_t t0 = us_now();
    while (!credit()) { poll(); if (us_now() - t0 > 300000) { kprintf("[WLAN] key exchange: no credit\n"); return; } }
    send_frame(2, f, (uint32_t)(16 + 14 + 99 + dlen));
}

/* the key into the chip: pairwise (ea = the AP) or group (index = key id) */
static int hs_set_key(int pairwise, int idx, const uint8_t *key, const uint8_t *rsc)
{
    uint8_t k[164];
    memset(k, 0, sizeof k);
    put32(k + 0, (uint32_t)idx);
    put32(k + 4, 16);
    memcpy(k + 8, key, 16);
    put32(k + 112, 4);                                         /* CRYPTO_ALGO_AES_CCM */
    put32(k + 116, pairwise ? 0 : 2);                          /* group: primary key */
    if (rsc) {
        put32(k + 132, 1);                                     /* rx IV known */
        put32(k + 140, ((uint32_t)rsc[5] << 24) | ((uint32_t)rsc[4] << 16) | ((uint32_t)rsc[3] << 8) | rsc[2]);
        put16(k + 144, ((uint32_t)rsc[1] << 8) | rsc[0]);
    }
    if (pairwise) memcpy(k + 156, hs_aa, 6);
    return iovar_set3("wsec_key", k, sizeof k);
}

/* our RSN element: CCMP pairwise, PSK, the AP's group cipher. It goes into
   the association request ("wpaie", as Linux does) and into message 2 -
   the two must be the same, or the access point throws us out. */
static void hs_make_rsnie(void)
{
    uint8_t grp[4] = { 0x00, 0x0f, 0xac, 4 };
    for (int i = 0; i < w_nnets; i++)
        if (!strcmp(w_nets[i].ssid, w_join_ssid) && w_nets[i].rsn_len >= 8) {
            memcpy(grp, w_nets[i].rsn + 4, 4);
            int capoff = 8 + 2 + 4 * get16(w_nets[i].rsn + 8);
            if (capoff + 2 + 4 <= w_nets[i].rsn_len) capoff += 2 + 4 * get16(w_nets[i].rsn + capoff);
            uint32_t cap = capoff + 2 <= w_nets[i].rsn_len ? get16(w_nets[i].rsn + capoff) : 0;
            kprintf("[WLAN] access point: group cipher %u, capabilities %04x%s\n", grp[3], cap,
                    (cap & 0x40) ? " (needs protected management frames - not supported)" : "");
            break;
        }
    static const uint8_t t[] = { 0x30, 0x14, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 4,
                                 1, 0, 0x00, 0x0f, 0xac, 2, 0, 0 };
    memcpy(hs_rsnie, t, sizeof t);
    memcpy(hs_rsnie + 4, grp, 4);
    hs_rsnie_len = sizeof t;
}
static void __attribute__((unused)) hs_fetch_rsnie(void)
{
    uint8_t b[512];
    hs_rsnie_len = 0;
    memset(b, 0, sizeof b);
    uint32_t req = 0;
    if (iovar_get("assoc_info", b, 12) == 0) req = get32(b);
    if (req && req <= sizeof b && iovar_get("assoc_req_ies", b, sizeof b) == 0) {
        for (uint32_t i = 0; i + 2 <= req; i += 2u + b[i + 1])
            if (b[i] == 0x30 && b[i + 1] + 2u <= sizeof hs_rsnie && i + 2u + b[i + 1] <= req) {
                hs_rsnie_len = b[i + 1] + 2;
                memcpy(hs_rsnie, b + i, (size_t)hs_rsnie_len);
                break;
            }
    }
    if (!hs_rsnie_len) {                                       /* the usual one: CCMP, PSK */
        static const uint8_t d[] = { 0x30, 0x14, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 4,
                                     1, 0, 0x00, 0x0f, 0xac, 2, 0, 0 };
        memcpy(hs_rsnie, d, sizeof d);
        hs_rsnie_len = sizeof d;
        kprintf("[WLAN] key exchange: own RSN element (the chip gave none)\n");
    }
}

/* GTK out of the (unwrapped) key data */
static int hs_find_gtk(const uint8_t *d, int n)
{
    for (int i = 0; i + 2 <= n; i += 2 + d[i + 1]) {
        if (d[i] == 0xdd && d[i + 1] >= 6 && i + 2 + d[i + 1] <= n &&
            d[i + 2] == 0x00 && d[i + 3] == 0x0f && d[i + 4] == 0xac && d[i + 5] == 1) {
            int gl = d[i + 1] - 6;
            if (gl < 16 || gl > 32) return -1;
            hs_gtk_id = d[i + 6] & 3;
            hs_gtk_len = gl;
            memcpy(hs_gtk, d + i + 8, (size_t)gl);
            return 0;
        }
        if (d[i] == 0xdd && d[i + 1] == 0) break;              /* padding */
    }
    return -1;
}

static void hs_service(void)
{
    if (hs_install_at && us_now() >= hs_install_at) {
        /* message 4 is out: now the keys (afterwards the chip encrypts) */
        hs_install_at = 0;
        int r1 = hs_set_key(1, 0, hs_tk_install, 0);
        int r2 = hs_gtk_pending ? hs_set_key(0, hs_gtk_id, hs_gtk, hs_gtk_rsc) : 0;
        hs_gtk_pending = 0;
        kprintf("[WLAN] key exchange: keys in the chip (%d/%d)\n", r1, r2);
        if (!r1) keyed = 1;
        else join_fail = 300;
    }
    if (!hs_in_len) return;
    uint8_t *e = hs_in;
    int n = hs_in_len;
    uint8_t *k = e + 14;
    int klen = n - 14;
    if (k[1] != 3 || k[4] != 2 || klen < 99) { hs_in_len = 0; return; }
    uint16_t info = (uint16_t)be16(k + 5);
    int dlen = (int)be16(k + 97);
    if (99 + dlen > klen) { hs_in_len = 0; return; }
    int ver = info & 7;
    if (ver != 2 && ver != 1) { kprintf("[WLAN] key exchange: descriptor %d not supported\n", ver); hs_in_len = 0; return; }
    if ((info & 0x0008) && (info & 0x0080) && !(info & 0x0100)) {
        /* message 1: ANonce */
        memcpy(hs_aa, e + 6, 6);
        memcpy(hs_anonce, k + 17, 32);
        if (!hs_rsnie_len) hs_make_rsnie();
        hs_random(hs_snonce, 32);
        hs_make_ptk();
        hs_send(k[0], 0x0108 | (uint16_t)ver, k + 9, hs_snonce, hs_rsnie, hs_rsnie_len);
        kprintf("[WLAN] key exchange: 1 of 4 in, 2 of 4 out\n");
    } else if ((info & 0x0008) && (info & 0x0100) && hs_have_ptk) {
        /* message 3: check, GTK, answer, keys */
        uint8_t mic[16], h[20];
        memcpy(mic, k + 81, 16);
        memset(k + 81, 0, 16);
        bm_hmac_sha1(hs_ptk, 16, k, (size_t)(99 + dlen), h);
        if (memcmp(h, mic, 16)) { kprintf("[WLAN] key exchange: 3 of 4 with a wrong MIC\n"); hs_in_len = 0; return; }
        hs_gtk_pending = 0;
        if ((info & 0x1000) && dlen >= 24 && dlen <= 256 && !(dlen & 7)) {
            uint8_t plain[256];
            if (bm_aes_unwrap(hs_ptk + 16, k + 99, (size_t)(dlen / 8 - 1), plain) == 0 &&
                hs_find_gtk(plain, dlen - 8) == 0) {
                memcpy(hs_gtk_rsc, k + 65, 8);
                hs_gtk_pending = 1;
            } else kprintf("[WLAN] key exchange: no group key in 3 of 4\n");
        }
        uint8_t zero[32];
        memset(zero, 0, sizeof zero);
        hs_send(k[0], (uint16_t)(0x0308 | ver), k + 9, zero, 0, 0);
        memcpy(hs_tk_install, hs_ptk + 32, 16);
        hs_install_at = us_now() + 30000;                       /* after message 4 has left */
        kprintf("[WLAN] key exchange: 3 of 4 in, 4 of 4 out\n");
    } else if (!(info & 0x0008) && (info & 0x0100) && hs_have_ptk) {
        /* group key renewal */
        uint8_t mic[16], h[20];
        memcpy(mic, k + 81, 16);
        memset(k + 81, 0, 16);
        bm_hmac_sha1(hs_ptk, 16, k, (size_t)(99 + dlen), h);
        if (!memcmp(h, mic, 16) && (info & 0x1000) && dlen >= 24 && dlen <= 256 && !(dlen & 7)) {
            uint8_t plain[256];
            if (bm_aes_unwrap(hs_ptk + 16, k + 99, (size_t)(dlen / 8 - 1), plain) == 0 && hs_find_gtk(plain, dlen - 8) == 0) {
                uint8_t zero[32];
                memset(zero, 0, sizeof zero);
                hs_send(k[0], (uint16_t)(0x0300 | ver), k + 9, zero, 0, 0);
                hs_set_key(0, hs_gtk_id, hs_gtk, k + 65);
                kprintf("[WLAN] key exchange: new group key\n");
            }
        }
    }
    hs_in_len = 0;
}

static void disassoc(void)
{
    uint8_t sv[12];                                             /* scb_val: reason, address */
    memset(sv, 0, sizeof sv);
    put32(sv, 3);                                               /* leaving */
    memcpy(sv + 4, hs_aa, 6);
    if (ioctl_x(1, 52, sv, sizeof sv, 0, 0) == -3) {
        /* no answer (the chip is busy joining again): down and up stops everything */
        ioctl_x(1, 3, 0, 0, 0, 0);
        ioctl_set3(2, 1);
    }
}

static uint64_t join_t;
static uint64_t join_retry_at;             /* v1.43: 0 = no second try planned */
static uint32_t join_retries;
static void power_off(void);
static int join_restarts;                  /* chip restarts since the last connection */
/* The chip stops taking commands when it changes from one network to another
   (seen on the Pi 500's 43455 both times it was tried, before TX_GAP_US): the
   settings before the join go unanswered here and there, the join itself always
   does, and no try after that connects. Only a new start of the chip helps,
   what switching WLAN off and on in the menu did. At most twice in a row, then
   as before. */
static int join_hung(const char *what)
{
    if (join_restarts >= 2) return 0;
    join_restarts++;
    kprintf("[WLAN] no answer to %s - starting the chip again for this network\n", what);
    power_off();
    joining = 0; join_fail = 0; join_scanned = 0; join_retry_at = 0;
    hs_on = 0; hs_in_len = 0; hs_install_at = 0;
    scanning = 0; scan_again_at = 0; rx_more = 0; ioc_waiting = 0;
    w_state = BM_WLAN_STARTING;
    if (!w_want_off) w_want_on = 1;        /* switched off meanwhile: that counts */
    w_want_join = 1;                       /* it searches first, then joins */
    go(S_IDLE);
    return 1;
}
static int start_join(void)
{
    if (!events_ok) events_set();
    link_up = keyed = join_done = join_fail = 0;
    { uint8_t sv[12]; memset(sv, 0, sizeof sv); put32(sv, 3); ioctl_x(1, 52, sv, sizeof sv, 0, 0); }   /* away from any old one */
    /* the order the chip makers' own host driver uses */
    hs_on = 0; hs_have_ptk = 0; hs_rsnie_len = 0; hs_in_len = 0; hs_install_at = 0; hs_gtk_pending = 0;
    uint8_t v[4];
    /* the order of Linux's brcmfmac: wpa_auth, auth, wsec, then the key */
    {   /* infrastructure; unanswered at once: see join_hung() */
        uint8_t b[4]; put32(b, 1);
        if (ioctl_x(1, 20, b, 4, 0, 0) == -3 && join_hung("a setting")) return -1;
        ioctl_set3(20, 1);
    }
    ioctl_set3(165, w_join_secure ? 0x80 : 0);                  /* WPA2-PSK / none */
    ioctl_set3(22, 0);                                          /* open system auth */
    ioctl_set3(134, w_join_secure ? 4 | 2 : 0);                 /* wsec: AES (+ TKIP for an old group key) */
    if (w_join_secure) {
        uint32_t pl = (uint32_t)strlen(w_join_pw);
        if (pl > 64) pl = 64;
        /* the key from the passphrase, here: needed if the exchange is ours */
        if (pl == 64) {
            for (int i = 0; i < 32; i++) {
                int a = hexv(w_join_pw[2 * i]), b = hexv(w_join_pw[2 * i + 1]);
                hs_pmk[i] = (uint8_t)((a < 0 ? 0 : a) << 4 | (b < 0 ? 0 : b));
            }
        } else bm_wpa_psk(w_join_pw, (const uint8_t *)w_join_ssid, strlen(w_join_ssid), hs_pmk);
        /* first the firmware's own supplicant; if it does not take the
           passphrase, the exchange is done here */
        put32(v, 1);
        int r1 = iovar_set3("sup_wpa", v, 4);
        int rc = -1;
        if (!r1) {
            put32(v, 0xffffffffu); iovar_set3("sup_wpa2_eapver", v, 4);
            put32(v, 2500); iovar_set3("sup_wpa_tmo", v, 4);
            us_wait(2000);
            uint8_t pmk[68];                                    /* wsec_pmk_t: length, flags, 64 bytes */
            memset(pmk, 0, sizeof pmk);
            put16(pmk, pl);
            put16(pmk + 2, pl == 64 ? 0 : 1);                   /* 64 hex digits: the key; else a passphrase */
            memcpy(pmk + 4, w_join_pw, pl);
            for (int k = 0; k < 3; k++) { rc = ioctl_x(1, 268, pmk, sizeof pmk, 0, 0); if (rc != -3) break; }
        }
        if (rc) {
            put32(v, 0); iovar_set3("sup_wpa", v, 4);
            hs_on = 1;
            hs_make_rsnie();
            int rw = iovar_set3("wpaie", hs_rsnie, (uint32_t)hs_rsnie_len);
            kprintf("[WLAN] key exchange by Pi4000 (firmware supplicant: %d/%d, element %d, password %u characters)\n",
                    r1, rc, rw, pl);
        } else kprintf("[WLAN] key exchange by the firmware\n");
    } else {
        put32(v, 0); iovar_set3("sup_wpa", v, 4);
    }
    /* join parameters (as Linux): the name, then the access point - the
       strongest one with this name, picked by us; the firmware alone took
       any of them (once a neighbour's repeater with its own address server) */
    uint8_t ss[36 + 12];
    memset(ss, 0, sizeof ss);
    uint32_t sl = (uint32_t)strlen(w_join_ssid);
    put32(ss, sl);
    memcpy(ss + 4, w_join_ssid, sl);
    uint32_t jl = 36;
    for (int i = 0; i < w_nnets; i++)
        if (!strcmp(w_nets[i].ssid, w_join_ssid) && (w_nets[i].bssid[0] | w_nets[i].bssid[1] | w_nets[i].bssid[2] |
                                                    w_nets[i].bssid[3] | w_nets[i].bssid[4] | w_nets[i].bssid[5])) {
            const uint8_t *b = w_nets[i].bssid;
            memcpy(ss + 36, b, 6);                                /* chanspec_num (ss+44) stays 0 */
            jl = 36 + 12;
            kprintf("[WLAN] access point %02x:%02x:%02x:%02x:%02x:%02x (%d dBm, channel %d, %d with this name)\n",
                    b[0], b[1], b[2], b[3], b[4], b[5], w_nets[i].rssi, w_nets[i].channel, w_nets[i].aps);
            break;
        }
    int rc = ioctl_x(1, 26, ss, jl, 0, 0);
    if (rc == -3 && !link_up && join_hung("the join")) return -1;
    join_t = us_now();
    joining = 1;
    kprintf("[WLAN] joining \"%s\" (%s): %d\n", w_join_ssid, w_join_secure ? "WPA2" : "open", rc);
    return rc;
}

void bm_wlan_request_on(int on)
{
    if (on) { w_want_off = 0; w_want_on = 1; }
    else { w_want_on = 0; w_want_off = 1; }
}
void bm_wlan_request_scan(void) { w_want_scan = 1; }
void bm_wlan_request_join(const char *ssid, const char *pw, int secure)
{
    join_retry_at = 0; join_retries = 0; join_restarts = 0;    /* a new wish: count from the start */
    scpy(w_join_ssid, ssid, sizeof w_join_ssid);
    scpy(w_join_pw, pw ? pw : "", sizeof w_join_pw);
    w_join_secure = secure;
    w_want_join = 1;
}
int bm_wlan_scanning(void) { return scanning || w_want_scan || scan_again_at; }

/* WL_ON through the firmware's mailbox: busy right after the start (the USB
   chip's code is loaded then), so up to three tries */
static int wl_on(int on, int config)
{
#ifdef AGA_PI5
    pi500_wlan_power(on);
    return 0;
#endif
    for (int k = 0; k < 3; k++) {
        int rc = config ? aga_fw_gpio_out(WL_ON_GPIO, (uint32_t)on) : aga_fw_gpio_set(WL_ON_GPIO, (uint32_t)on);
        if (!rc) return 0;
    }
    kprintf("[WLAN] WL_ON %d: the firmware did not answer\n", on);
    return -1;
}
static int start_tries, restarting, pwr_tries;
/* the chip did not come up: once more from the start, with power off first */
static int start_again(const char *why)
{
    if (start_tries++ >= 2) return 0;
    kprintf("[WLAN] %s - starting once more\n", why);
    restarting = 1;
    if (fwb) { tlsf_free(tlsf, fwb); fwb = 0; }
    if (nvb) { tlsf_free(tlsf, nvb); nvb = 0; }
    wl_on(0, 0);
    w_want_on = 1;
    st = S_IDLE;
    st_t = us_now();
    return 1;
}

static void power_off(void)
{
    wl_on(0, 0);
    link_up = keyed = 0;
    txq_rd = txq_wr;
    w_cur_ssid[0] = 0;
}

extern void bm_net_link(int up);

/* core 2, every round */
void bm_wlan_service(void)
{
    uint64_t t = us_now();
    if (w_want_off) {
        w_want_off = 0;
        if (st != S_IDLE) {
            if (st == S_RUN && link_up) bm_net_link(0);
            power_off();
            if (fwb) { tlsf_free(tlsf, fwb); fwb = 0; }
            if (nvb) { tlsf_free(tlsf, nvb); nvb = 0; }
            kprintf("[WLAN] off\n");
        }
        w_state = BM_WLAN_OFF;
        join_retry_at = 0; join_retries = 0;
        go(S_IDLE);
        return;
    }
    switch (st) {
    case S_IDLE:
    case S_FAIL:
        if (!w_want_on) return;
        w_want_on = 0;
        w_err[0] = 0;
        w_nnets = 0;
        w_state = BM_WLAN_STARTING;
        kprintf("[WLAN] starting (%u ms)\n", (uint32_t)(t / 1000));
        if (!restarting) start_tries = 0;
        restarting = 0;
        pwr_tries = 0;
        go(S_PWR_CFG);
        return;
    case S_PWR_CFG:
        /* WL_ON through the firmware: right after the start the firmware is
           busy (the USB chip's code) and does not answer - then again, every
           half second, for up to 30 s, instead of going on with the chip
           unpowered (that was "search only after a restart") */
        if (pwr_tries && t - st_t < 500000) return;
        if (wl_on(0, 1) || wl_on(0, 0)) {
            if (++pwr_tries >= 60) { fail(L("WLAN chip does not power up", "WLAN-Chip laesst sich nicht einschalten")); return; }
            st_t = t;
            return;
        }
        pwr_tries = 0;
        go(S_PWR_LOW);
        return;
    case S_PWR_LOW:
        if (t - st_t < (pwr_tries ? 500000u : 20000u)) return;
        if (wl_on(1, 0)) {
            if (++pwr_tries >= 60) { fail(L("WLAN chip does not power up", "WLAN-Chip laesst sich nicht einschalten")); return; }
            st_t = t;                                           /* again in half a second */
            return;
        }
        if (pwr_tries) kprintf("[WLAN] WL_ON after %d tries\n", pwr_tries);
        go(S_PWR_HIGH);
        return;
    case S_PWR_HIGH:
        if (t - st_t < 150000) return;                          /* the chip comes up */
        pins_to_wlan();
        go(S_SDIO);
        return;
    case S_SDIO: {
        int rc = sdio_card_init();
        if (rc) {
            kprintf("[WLAN] SDIO start: %d\n", rc);
            if (start_again("no answer on SDIO")) return;
            fail(L("No WLAN chip found", "Kein WLAN-Chip gefunden"));
            return;
        }
        go(S_CHIP);
        return;
    }
    case S_CHIP: {
        int rc = chip_attach();
        if (rc) { kprintf("[WLAN] chip: %d\n", rc); if (start_again("chip did not start")) return; fail(L("WLAN chip does not start", "WLAN-Chip startet nicht")); return; }
        fwname = fw_name();
        if (!fwname) { fail(L("Unknown WLAN chip", "Unbekannter WLAN-Chip")); return; }
        scpy(w_chip, fwname, sizeof w_chip);
        fwb = fw_load(fwname, "bin", &fwn, 0);
        if (!fwb) { kprintf("[WLAN] amiga/wlan/%s.bin missing\n", fwname); fail(L("Firmware missing (amiga/wlan)", "Firmware fehlt (amiga/wlan)")); return; }
        nvb = fw_load(fwname, "txt", &nvn, 64);
        if (!nvb) { kprintf("[WLAN] amiga/wlan/%s.txt missing\n", fwname); fail(L("Firmware missing (amiga/wlan)", "Firmware fehlt (amiga/wlan)")); return; }
        nvn = nvram_pack(nvb, nvn);
        if (nvn > ram_size / 4 || fwn + nvn > ram_size) { fail(L("Firmware too large", "Firmware zu gross")); return; }
        kprintf("[WLAN] firmware %s: %u bytes, NVRAM %u bytes\n", fwname, fwn, nvn);
        wb(1, SB_CHIPCLKCSR, CLK_ALP_REQ);                      /* ALP for the download */
        fwpos = 0;
        go(S_FW);
        return;
    }
    case S_FW: {
        /* 32 KB a round: the rest of core 2 keeps going */
        uint32_t n = fwn - fwpos > 32768 ? 32768 : fwn - fwpos;
        uint32_t pad = (n + 3) & ~3u;
        int rc = bp_mem(1, ram_base + fwpos, fwb + fwpos, pad > fwn - fwpos ? pad : n);
        if (rc) { kprintf("[WLAN] firmware write at %u: %d\n", fwpos, rc); fail(L("Loading the firmware failed", "Firmware laden fehlgeschlagen")); return; }
        fwpos += n;
        if (fwpos < fwn) return;
        /* check the first bytes */
        uint8_t chk[64];
        bp_mem(0, ram_base, chk, sizeof chk);
        if (memcmp(chk, fwb, sizeof chk)) { fail(L("Firmware check failed", "Firmware-Pruefung fehlgeschlagen")); return; }
        go(S_NV);
        return;
    }
    case S_NV: {
        uint32_t addr = ram_base + ram_size - nvn;
        if (bp_mem(1, addr, nvb, nvn)) { fail(L("Loading NVRAM failed", "NVRAM laden fehlgeschlagen")); return; }
        uint32_t rstvec = get32(fwb);
        tlsf_free(tlsf, fwb); fwb = 0;
        tlsf_free(tlsf, nvb); nvb = 0;
        /* start the ARM */
        bp_wr(c_sdio->base + SD_INTSTATUS, 0xffffffffu);
        if (arm_cr4) {
            uint8_t v[4];
            put32(v, rstvec);
            bp_mem(1, 0, v, 4);
            core_reset(c_arm, 0x20u, 0, 0);
        } else {
            core_t *sr = core_get(CORE_SOCRAM);
            if (sr && !core_isup(sr)) { fail(L("Chip RAM off", "Chip-RAM aus")); return; }
            core_reset(c_arm, 0, 0, 0);
        }
        kprintf("[WLAN] ARM started\n");
        wb(1, SB_CHIPCLKCSR, CLK_HT_REQ);
        go(S_BOOT);
        return;
    }
    case S_BOOT: {
        uint8_t c = rb(1, SB_CHIPCLKCSR);
        if (!(c & CLK_HT_AV)) {
            if (t - st_t > 3000000) { kprintf("[WLAN] no HT clock (%02x)\n", c); if (!start_again("no HT clock")) fail(L("Firmware does not start", "Firmware startet nicht")); }
            return;
        }
        wb(1, SB_CHIPCLKCSR, (uint8_t)(c | CLK_FORCE_HT));
        bp_wr(c_sdio->base + SD_TOSBMBDATA, 4u << 16);            /* protocol version 4 */
        wb(0, 0x02, 0x06);                                       /* functions 1 and 2 */
        go(S_F2);
        return;
    }
    case S_F2: {
        if (!(rb(0, 0x03) & 0x04)) {
            if (t - st_t > 3000000 && !start_again("function 2 did not come up")) fail(L("Firmware does not start (F2)", "Firmware startet nicht (F2)"));
            return;
        }
        bp_wr(c_sdio->base + SD_HOSTINTMASK, 0xf0u | (1u << 29));
        if (chip_id == 0x4345) {
            wb(1, SB_WATERMARK, 0x60);
            wb(1, SB_DEVICE_CTL, (uint8_t)(rb(1, SB_DEVICE_CTL) | 0x10));
            wb(1, SB_MESBUSYCTRL, 0x50 | 0x80);
        } else {
            wb(1, SB_WATERMARK, 8);
        }
        /* save & restore capable chips: let the hardware manage the clock */
        int sr = 0;
        if (chip_id == 43430) sr = bp_rd(c_cc->base + 0x508) != 0;
        else if (chip_id == 0x4345) { bp_wr(c_cc->base + 0x650, 3); sr = (bp_rd(c_cc->base + 0x654) & 4) != 0; }
        if (sr) {
            wb(1, SB_WAKEUPCTRL, (uint8_t)(rb(1, SB_WAKEUPCTRL) | 2));
            wb(0, 0xf0, 0x06);
            wb(1, SB_CHIPCLKCSR, CLK_FORCE_HT);
        }
        kprintf("[WLAN] function 2 on, firmware running (save/restore %s)\n", sr ? "on" : "off");
        tx_seq = 255; tx_max = 0; rx_seq = 0;
        go(S_PROTO);
        return;
    }
    case S_PROTO:
        if (t - st_t < 100000) { poll(); return; }
        if (proto_init()) { if (start_again("firmware did not answer")) return; fail(L("Firmware does not answer", "Firmware antwortet nicht")); return; }
        w_state = BM_WLAN_READY;
        start_tries = 0;
        kprintf("[WLAN] ready (SDIO errors so far %u, %u ms)\n", sd_errs, (uint32_t)(us_now() / 1000));
        go(S_RUN);
        w_want_scan = w_want_scan || !w_want_join;
        return;
    case S_RUN:
        break;
    default:
        return;
    }

    /* S_RUN: poll every 2 ms (at once when there is something to send) */
    if (txq_rd != txq_wr || (uint32_t)(t - last_poll_us) > 2000 || scanning) {
        last_poll_us = (uint32_t)t;
        poll();
        tx_drain();
    }
    wake_chip();
    hs_service();
    if (w_want_scan && !scanning && w_state == BM_WLAN_JOINING && !w_want_join) {
        /* a search asked for while joining: the search wins */
        kprintf("[WLAN] search asked for - stopping the join\n");
        joining = 0; hs_on = 0;
        disassoc();
        w_state = BM_WLAN_READY;
    }
    if (w_want_scan && !scanning && !scan_again_at && w_state != BM_WLAN_JOINING) {
        w_want_scan = 0;
        scan_tries = 0;
        start_scan();
    }
    if (w_want_scan && (scanning || scan_again_at)) w_want_scan = 0;   /* one is under way already */
    if (scan_again_at && t >= scan_again_at && !scanning) { scan_again_at = 0; start_scan(); }
    if (scanning && t - scan_t > 15000000) scan_finish();
    if (join_retry_at && t >= join_retry_at && w_state == BM_WLAN_READY && !w_want_join && !scanning && !scan_again_at) {
        join_retry_at = 0;
        w_want_join = 1;                                       /* not in the last list: it searches first */
    }
    if (w_want_join && !scanning && !scan_again_at) {
        int known = 0;
        for (int i = 0; i < w_nnets; i++) if (!strcmp(w_nets[i].ssid, w_join_ssid)) known = 1;
        if (!known && !join_scanned) {                          /* first look at the network (its ciphers) */
            join_scanned = 1;
            scan_tries = 0;
            start_scan();
            return;
        }
        join_scanned = 0;
        w_want_join = 0;
        if (link_up) bm_net_link(0);
        w_cur_ssid[0] = 0;
        w_state = BM_WLAN_JOINING;
        w_err[0] = 0;
        start_join();
        if (st != S_RUN) return;                                /* the chip starts again */
    }
    {   /* every 30 s while connected: what comes in */
        static uint64_t st_at;
        if (w_state == BM_WLAN_CONNECTED && t - st_at > 30000000) {
            st_at = t;
            kprintf("[WLAN] %u s: frames in %u (data %u: broadcast %u, multicast %u), out %u, dropped %u/%u, credit %u/%u, SDIO errors %u\n",
                    (uint32_t)(t / 1000000), rx_frames, rx_data, rx_bcast, rx_mcast, tx_frames, rx_drops, tx_drops,
                    (unsigned)tx_seq, (unsigned)tx_max, sd_errs);
        }
    }
    if (w_state == BM_WLAN_JOINING) {
        t = us_now();                                            /* start_join took time: t is from before */
        int ok = link_up && (!w_join_secure || keyed);
        if (ok) {
            scpy(w_cur_ssid, w_join_ssid, sizeof w_cur_ssid);
            w_state = BM_WLAN_CONNECTED;
            kprintf("[WLAN] connected to \"%s\" (%u ms)\n", w_cur_ssid, (uint32_t)(t / 1000));
            join_retries = 0;
            join_restarts = 0;
            joining = 0;
            /* the firmware must not answer ARP itself (it does not know our
               address): every ARP request goes to lwIP */
            { uint8_t z[4]; put32(z, 0); int ra = iovar_set("arpoe", z, 4); if (ra) kprintf("[WLAN] arpoe: %d\n", ra); }
            /* multicast: mDNS (Mac Finder), WS-Discovery/SSDP (Windows "Netzwerk"),
               LLMNR, all hosts - set while up, as Linux does; allmulti alone
               before UP did not let any through (multicast 0 in the counter) */
            {
                static const uint8_t g[5][6] = { { 1, 0, 0x5e, 0, 0, 0xfb }, { 1, 0, 0x5e, 0x7f, 0xff, 0xfa },
                                                 { 1, 0, 0x5e, 0, 0, 0xfc }, { 1, 0, 0x5e, 0, 0, 1 },
                                                 { 1, 0, 0x5e, 0, 0, 0xfb } };
                uint8_t ml[4 + 5 * 6];
                put32(ml, 4);
                for (int i = 0; i < 4; i++) memcpy(ml + 4 + 6 * i, g[i], 6);
                int rm = iovar_set("mcast_list", ml, 4 + 4 * 6);
                uint8_t one[4]; put32(one, 1);
                int rl = iovar_set("allmulti", one, 4);
                kprintf("[WLAN] multicast: list %d, all %d\n", rm, rl);
            }
            /* radio power save off AGAIN after joining: with power save on,
               the access point holds frames for us and they only came in
               right after we had sent something (the log: an answer after
               every own frame, nothing in between, the FritzBox's DHCP
               answer lost) */
            {
                int rp = ioctl_set3(86, 0);
                uint8_t pm[4] = { 0xff, 0xff, 0xff, 0xff };
                int rg = ioctl_x(0, 85, 0, 0, pm, 4);
                uint8_t z2[4]; put32(z2, 0);
                int rc = iovar_set("mpc", z2, 4);
                kprintf("[WLAN] power save: set %d, now %d (read %d), mpc off %d\n", rp, (int)get32(pm), rg, rc);
            }
            bm_net_link(1);
        } else if (join_fail || t - join_t > 20000000) {
            kprintf("[WLAN] join failed (%d)\n", join_fail);
            joining = 0;
            /* the exchange stopped before the access point's first message: that says
               nothing about the password (supplicant state 8, waiting for message 1;
               seen right after the start, the next try connected) */
            int no_m1 = join_fail == 108;
            set_err(join_fail == 4 ? L("Network not found", "Netzwerk nicht gefunden") :
                    w_join_secure && !no_m1 && (join_done || join_fail == 215 || join_fail == 202 || join_fail == 223 || join_fail == 214) && !keyed ? L("Wrong password?", "Passwort falsch?") :
                    L("Connection failed", "Verbindung fehlgeschlagen"));
            w_state = BM_WLAN_READY;
            disassoc();
            hs_on = 0;
            /* v1.43: the network not found or the join failed (not the
               password): look again by itself - 5, 10, 20, then every 30 s.
               Before, only a restart helped (the Pi 400's first search,
               5 GHz and DFS channels, misses an access point now and then) */
            int pw_wrong = w_join_secure && !no_m1 && (join_done || join_fail == 215 || join_fail == 202 || join_fail == 223 || join_fail == 214) && !keyed;
            if (!pw_wrong && w_join_ssid[0]) {
                uint32_t wait = no_m1 && !join_retries ? 1000000u : join_retries < 3 ? 5000000u << join_retries : 30000000u;
                join_retries++;
                join_retry_at = us_now() + wait;
                kprintf("[WLAN] trying again in %u s\n", wait / 1000000);
            }
        }
    } else if (w_state == BM_WLAN_CONNECTED && !link_up) {
        kprintf("[WLAN] connection lost - joining again\n");
        bm_net_link(0);
        w_want_join = 1;
    }
}

void bm_wlan_stats(uint32_t *rx, uint32_t *tx, uint32_t *errs)
{
    if (rx) *rx = rx_frames;
    if (tx) *tx = tx_frames;
    if (errs) *errs = sd_errs + rx_drops + tx_drops;
}
