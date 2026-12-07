/* bm_sd.c — Pi4000: minimal polled SD driver: Pi 3 SDHOST, Pi 4 EMMC2 (bm_sd_emmc2.h).
 *
 * On the Pi 3 the SD slot is wired to SDHOST (0x7e202000); the Arasan
 * controller at 0x7e300000 drives the WLAN chip.  Register layout and the
 * FIFO handling follow Linux drivers/mmc/host/bcm2835.c.
 *
 * The kernel runs big-endian: control registers are byte-swapped on access,
 * the data FIFO is not (a raw 32-bit load/store keeps the byte stream in
 * order).
 *
 * SPDX-License-Identifier: MIT
 */
#include "bm_sd.h"
#include <stddef.h>
#include <support.h>

static int      s_ready;
static int      s_shared;       /* see bm_sd_set_shared() */
static int      s_hc;           /* 1 = SDHC/SDXC (block addressing) */
static uint32_t s_rca;
static uint32_t s_sectors;                  /* the card's size (CSD), 0 = unknown */
uint32_t bm_sd_sectors(void) { return s_sectors; }

#ifdef AGA_PI3
/* ---- Pi 3: SDHOST ------------------------------------------------------- */
#define PERI        0xf2000000ul            /* Emu68 mapping of 0x3f000000 */
#define SDHOST      (PERI + 0x202000ul)
#define PM_BASE     (0xf2000000ul + 0x100000ul)
#define GPIO_BASE   (PERI + 0x200000ul)   /* same offset on Pi 3 and Pi 4 */

#define SDCMD   0x00
#define SDARG   0x04
#define SDTOUT  0x08
#define SDCDIV  0x0c
#define SDRSP0  0x10
#define SDRSP1  0x14
#define SDRSP2  0x18
#define SDRSP3  0x1c
#define SDHSTS  0x20
#define SDVDD   0x30
#define SDEDM   0x34
#define SDHCFG  0x38
#define SDHBCT  0x3c
#define SDDATA  0x40
#define SDHBLC  0x50

#define CMD_NEW       0x8000u
#define CMD_FAIL      0x4000u
#define CMD_NO_RESP   0x0400u
#define CMD_LONG_RESP 0x0200u
#define CMD_WRITE     0x0080u
#define CMD_READ      0x0040u

#define HSTS_CMD_TIMEOUT  0x40u
#define HSTS_ERR_MASK     0xf8u     /* REW_TO|CMD_TO|CRC16|CRC7|FIFO */

#define HCFG_SLOW_CARD    (1u << 3)
#define HCFG_WIDE_EXT     (1u << 2)
#define HCFG_WIDE_INT     (1u << 1)

#define EDM_FSM(e)        ((e) & 0xfu)
#define EDM_FILL(e)       (((e) >> 4) & 0x1fu)
#define EDM_FORCE_DATA    (1u << 19)
#define FSM_IDENT 0x0
#define FSM_DATA  0x1
#define FSM_READWAIT 0x4
#define FSM_WRITESTART1 0xa

static uint32_t s_hcfg;
static uint32_t s_core_hz;

static inline uint32_t rd(uint32_t off)
{
    uint32_t v = *(volatile uint32_t *)(SDHOST + off);
#ifdef __AARCH64EB__
    v = __builtin_bswap32(v);
#endif
    return v;
}
static inline void wr(uint32_t off, uint32_t v)
{
#ifdef __AARCH64EB__
    v = __builtin_bswap32(v);
#endif
    *(volatile uint32_t *)(SDHOST + off) = v;
    __asm__ volatile("dsb sy" ::: "memory");
}

static uint64_t now_us(void)
{
    uint64_t c, f;
    __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(c));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return f ? c * 1000000ull / f : c;
}
static void delay_us(uint32_t us)
{
    uint64_t end = now_us() + us;
    while (now_us() < end) {}
}

static inline uint32_t grd(uint32_t off)
{
    uint32_t v = *(volatile uint32_t *)(GPIO_BASE + off);
#ifdef __AARCH64EB__
    v = __builtin_bswap32(v);
#endif
    return v;
}
static inline void gwr(uint32_t off, uint32_t v)
{
#ifdef __AARCH64EB__
    v = __builtin_bswap32(v);
#endif
    *(volatile uint32_t *)(GPIO_BASE + off) = v;
    __asm__ volatile("dsb sy" ::: "memory");
}

/* GPIO 48-53 to SDHOST (ALT0), pull-ups on CMD and DAT0-3 (49-53), none on
   CLK (48) - as Linux' device tree and Plan 9's sdhostinit do. After the
   firmware they may still be routed to the other SD controller (Arasan). */
static void route_pins(void)
{
    uint32_t f4 = grd(0x10), f5 = grd(0x14);
    f4 &= ~((7u << 24) | (7u << 27));                 /* pins 48, 49 */
    f4 |=  (4u << 24) | (4u << 27);                   /* ALT0 */
    f5 &= ~0xfffu;                                    /* pins 50-53 */
    f5 |=  (4u << 0) | (4u << 3) | (4u << 6) | (4u << 9);
    gwr(0x10, f4);
    gwr(0x14, f5);
    /* BCM2837 pull procedure: GPPUD, wait, GPPUDCLK1, wait, release */
    gwr(0x94, 2);                                     /* pull-up */
    delay_us(5);
    gwr(0x9c, (1u << (49 - 32)) | (1u << (50 - 32)) | (1u << (51 - 32)) |
              (1u << (52 - 32)) | (1u << (53 - 32)));
    delay_us(5);
    gwr(0x94, 0);
    gwr(0x9c, 0);
    gwr(0x94, 0);                                     /* pin 48 (CLK): no pull */
    delay_us(5);
    gwr(0x9c, 1u << (48 - 32));
    delay_us(5);
    gwr(0x94, 0);
    gwr(0x9c, 0);
}

static void set_clock(uint32_t hz)
{
    uint32_t div = s_core_hz / hz;
    if (div < 2) div = 2;
    if (s_core_hz / div > hz) div++;
    div -= 2;
    if (div > 0x7ff) div = 0x7ff;
    wr(SDCDIV, div);
    /* timeout counter: ~500 ms of card clocks */
    wr(SDTOUT, (s_core_hz / (div + 2)) / 2);
}

/* Issue a command; flags as CMD_*; returns 0 or <0. */
static int cmd(uint32_t idx, uint32_t arg, uint32_t flags, int ignore_crc)
{
    /* a previous command that failed may still show NEW together with
       FAIL (Plan 9's sdhostcmd treats Start|Failed as finished) */
    uint64_t t0 = now_us();
    uint32_t c;
    while (((c = rd(SDCMD)) & (CMD_NEW | CMD_FAIL)) == CMD_NEW)
        if (now_us() - t0 > 100000) return -1;

    uint32_t hsts = rd(SDHSTS);
    if (hsts & HSTS_ERR_MASK) wr(SDHSTS, hsts);

    wr(SDARG, arg);
    wr(SDCMD, (idx & 0x3fu) | flags | CMD_NEW);

    t0 = now_us();
    while (((c = rd(SDCMD)) & (CMD_NEW | CMD_FAIL)) == CMD_NEW)
        if (now_us() - t0 > 500000) return -2;

    if (c & CMD_FAIL) {
        hsts = rd(SDHSTS);
        wr(SDHSTS, HSTS_ERR_MASK);
        if (hsts & HSTS_CMD_TIMEOUT) return -3;
        if (!(ignore_crc && (hsts & 0x10u) && !(hsts & ~0x10u & HSTS_ERR_MASK)))
            return -4;
    }
    return 0;
}

static int card_status(uint32_t *st)
{
    if (cmd(13, s_rca << 16, 0, 0)) return -1;
    *st = rd(SDRSP0);
    return 0;
}

/* Wait until the card is back in TRAN state and ready for data. */
static int wait_tran(void)
{
    uint64_t t0 = now_us();
    for (;;) {
        uint32_t st;
        if (card_status(&st) == 0 && ((st >> 9) & 0xf) == 4 && (st & (1u << 8)))
            return 0;
        if (now_us() - t0 > 1000000) return -1;
        delay_us(50);
    }
}

static int wait_fsm_idle(int is_read)
{
    uint32_t alt = is_read ? FSM_READWAIT : FSM_WRITESTART1;
    uint64_t t0 = now_us();
    for (;;) {
        uint32_t e = rd(SDEDM), f = EDM_FSM(e);
        if (f == FSM_IDENT || f == FSM_DATA) return 0;
        if (f == alt) { wr(SDEDM, e | EDM_FORCE_DATA); return 0; }
        if (now_us() - t0 > 500000) return -1;
    }
}

static int sd_init(void)
{
    s_ready = 0;
    if (!PERI) return -1;

    if (!s_core_hz) {
        extern uint32_t get_clock_rate(uint32_t clock_id);
        s_core_hz = get_clock_rate(4);          /* CORE clock */
        if (s_core_hz < 100000000u || s_core_hz > 600000000u) s_core_hz = 250000000u;
    }

    route_pins();

    /* controller reset (Linux bcm2835_reset_internal) */
    wr(SDVDD, 0);
    wr(SDCMD, 0);
    wr(SDARG, 0);
    wr(SDTOUT, 0xf00000);
    wr(SDCDIV, 0);
    wr(SDHSTS, 0x7f8);
    wr(SDHCFG, 0);
    wr(SDHBCT, 0);
    wr(SDHBLC, 0);
    uint32_t e = rd(SDEDM);
    e &= ~((0x1fu << 14) | (0x1fu << 9));
    e |= (4u << 14) | (4u << 9);                 /* FIFO thresholds (silicon bug) */
    wr(SDEDM, e);
    delay_us(20000);
    wr(SDVDD, 1);
    delay_us(20000);
    s_hcfg = HCFG_SLOW_CARD | HCFG_WIDE_INT;
    wr(SDHCFG, s_hcfg);
    set_clock(400000);
    delay_us(2000);

    /* card identification */
    cmd(0, 0, CMD_NO_RESP, 0);
    delay_us(2000);
    int v2 = 0;
    if (cmd(8, 0x1aa, 0, 0) == 0 && (rd(SDRSP0) & 0xfff) == 0x1aa) v2 = 1;

    uint64_t t0 = now_us();
    uint32_t ocr = 0;
    for (;;) {
        if (cmd(55, 0, 0, 0)) return -10;
        if (cmd(41, v2 ? 0x40ff8000u : 0x00ff8000u, 0, 1)) return -11;
        ocr = rd(SDRSP0);
        if (ocr & 0x80000000u) break;
        if (now_us() - t0 > 1500000) return -12;
        delay_us(10000);
    }
    s_hc = (ocr >> 30) & 1;

    if (cmd(2, 0, CMD_LONG_RESP, 0)) return -13;
    if (cmd(3, 0, 0, 0)) return -14;
    s_rca = rd(SDRSP0) >> 16;

    /* the card's size from its CSD (Pi4000: for making the data partition) */
    if (cmd(9, s_rca << 16, CMD_LONG_RESP, 0) == 0) {
        uint32_t r[4] = { rd(SDRSP0), rd(SDRSP1), rd(SDRSP2), rd(SDRSP3) };
        #define CSD(hi, lo) ((uint32_t)(((((uint64_t)r[(hi) / 32] << 32) | r[(lo) / 32]) >> ((lo) % 32)) & ((1ull << ((hi) - (lo) + 1)) - 1)))
        uint32_t st = (r[3] >> 30) & 3;
        if (st == 1) s_sectors = (CSD(69, 48) + 1u) * 1024u;                      /* SDHC/SDXC */
        else if (st == 0) {                                                       /* SDSC */
            uint64_t b = (uint64_t)(CSD(73, 62) + 1u) << (CSD(49, 47) + 2u + CSD(83, 80));
            s_sectors = (uint32_t)(b / 512u);
        }
        #undef CSD
    }

    set_clock(25000000);
    if (cmd(7, s_rca << 16, 0, 0)) return -15;
    if (wait_tran()) return -16;
    if (!s_hc && cmd(16, 512, 0, 0)) return -17;

    /* 4-bit bus */
    if (cmd(55, s_rca << 16, 0, 0) == 0 && cmd(6, 2, 0, 0) == 0) {
        s_hcfg |= HCFG_WIDE_EXT;
        wr(SDHCFG, s_hcfg);
    }

    wr(SDHBCT, 512);
    s_ready = 1;
    kprintf("[BM-SD] card ready: %s, RCA %04x, core %u MHz, %u MB\n",
            s_hc ? "SDHC" : "SDSC", s_rca, s_core_hz / 1000000u, s_sectors / 2048u);
    return 0;
}

static int xfer_block(uint32_t lba, uint8_t *buf, int is_read)
{
    uint32_t addr = s_hc ? lba : lba * 512u;
    wr(SDHBCT, 512);
    wr(SDHBLC, 1);
    if (cmd(is_read ? 17 : 24, addr, is_read ? CMD_READ : CMD_WRITE, 0)) return -1;

    uint32_t *p = (uint32_t *)(void *)buf;
    uint32_t left = 128;
    uint64_t t0 = now_us();
    while (left) {
        uint32_t e = rd(SDEDM);
        uint32_t n = is_read ? EDM_FILL(e) : 16u - EDM_FILL(e);
        if (!n) {
            uint32_t h = rd(SDHSTS);
            if (h & HSTS_ERR_MASK) { wr(SDHSTS, h); return -2; }
            if (now_us() - t0 > 500000) return -3;
            continue;
        }
        if (n > left) n = left;
        left -= n;
        while (n--) {
            if (is_read) *p++ = *(volatile uint32_t *)(SDHOST + SDDATA);
            else         *(volatile uint32_t *)(SDHOST + SDDATA) = *p++;
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
    if (wait_fsm_idle(is_read)) return -4;
    uint32_t h = rd(SDHSTS);
    if (h & HSTS_ERR_MASK) { wr(SDHSTS, h); return -5; }
    if (!is_read && !s_shared && wait_tran()) return -6;
    return 0;
}

static int xfer(uint32_t lba, uint32_t count, uint8_t *buf, int is_read)
{
    if (!s_ready) return -1;
    uint32_t tmp[128];
    for (uint32_t i = 0; i < count; i++) {
        uint8_t *b = buf + i * 512u;
        int aligned = ((uintptr_t)b & 3) == 0;
        if (!aligned && !is_read) memcpy(tmp, b, 512);
        int rc = -1;
        for (int tries = 0; tries < 3 && rc; tries++) {
            rc = xfer_block(lba + i, aligned ? b : (uint8_t *)tmp, is_read);
            if (rc && !s_shared) wait_tran();
        }
        if (rc) {
            kprintf("[BM-SD] %s LBA %u failed (%d)\n", is_read ? "read" : "write", lba + i, rc);
            return rc;
        }
        if (!aligned && is_read) memcpy(b, tmp, 512);
    }
    return 0;
}

#else
/* ---- Pi 4: EMMC2 (SDHCI) ------------------------------------------------ */
#include "bm_sd_emmc2.h"
#endif

void bm_sd_set_shared(int on) { s_shared = !!on; }

/* The card has several users on different cores: settings and floppies
   (core 0 at boot, the OSD later) and the hardfiles (core 2, bm_hd.c).
   One command sequence at a time. */
static volatile uint32_t sd_lock_word;
static void sd_lock(void)
{
    while (__atomic_exchange_n(&sd_lock_word, 1u, __ATOMIC_ACQUIRE))
        __asm__ volatile("yield");
}
static void sd_unlock(void) { __atomic_store_n(&sd_lock_word, 0u, __ATOMIC_RELEASE); }

int bm_sd_init(void)
{
    sd_lock();
    int rc = sd_init();
    sd_unlock();
    return rc;
}

int bm_sd_read(uint32_t lba, uint32_t count, void *buf)
{
    sd_lock();
    int rc = xfer(lba, count, (uint8_t *)buf, 1);
    sd_unlock();
    return rc;
}

int bm_sd_write(uint32_t lba, uint32_t count, const void *buf)
{
    sd_lock();
    int rc = xfer(lba, count, (uint8_t *)(uintptr_t)buf, 0);
    sd_unlock();
    return rc;
}

void bm_pi_reboot(void)
{
    {   /* Pi4000: floppies the Amiga wrote to go back to their ADF files first */
        extern void bm_adf_flush_all(void) __attribute__((weak));
        if (bm_adf_flush_all) bm_adf_flush_all();
    }
    volatile uint32_t *rstc = (volatile uint32_t *)(PM_BASE + 0x1c);
    volatile uint32_t *wdog = (volatile uint32_t *)(PM_BASE + 0x24);
#ifdef __AARCH64EB__
#define SW(x) __builtin_bswap32(x)
#else
#define SW(x) (x)
#endif
    uint32_t r = SW(*rstc);
    *wdog = SW(0x5a000000u | 10u);
    *rstc = SW(0x5a000000u | (r & ~0x30u) | 0x20u);
    for (;;) __asm__ volatile("wfi");
}

/* Pi4000: switch off - as Linux's "poweroff" on a Pi (bcm2835_power_off):
   a watchdog restart into partition 63, which the firmware takes as "halt".
   The Pi then stays stopped (HDMI off) until it is unplugged and plugged in,
   or GPIO3 is pulled to ground. Card writes are done before this is called. */
void bm_pi_poweroff(void)
{
    volatile uint32_t *rstc = (volatile uint32_t *)(PM_BASE + 0x1c);
    volatile uint32_t *rsts = (volatile uint32_t *)(PM_BASE + 0x20);
    volatile uint32_t *wdog = (volatile uint32_t *)(PM_BASE + 0x24);
    uint32_t v = SW(*rsts);
    *rsts = SW(0x5a000000u | (v & 0xfffu) | 0x555u);      /* partition 63: halt */
    uint32_t r = SW(*rstc);
    *wdog = SW(0x5a000000u | 10u);
    *rstc = SW(0x5a000000u | (r & ~0x30u) | 0x20u);
    for (;;) __asm__ volatile("wfi");
}
