/* bm_sd_emmc2.h — Pi4000: the Pi 4's SD slot (EMMC2, a standard SDHCI
 * controller at 0x7e340000). Included by bm_sd.c in place of the Pi 3's
 * SDHOST code: sd_init() and xfer() with the same meaning.
 *
 * Polled, one 512-byte block per command, 3.3 V default speed (25 MHz,
 * 4 bit), as the Pi 3 driver does. Register layout: SD Host Controller
 * Simplified Specification; BCM2711 specifics as in Linux sdhci-iproc.
 *
 * SPDX-License-Identifier: MIT
 */

#define EMMC2       (0xf2000000ul + 0x340000ul)   /* Emu68 mapping of 0x7e340000 */
#define PM_BASE     (0xf2000000ul + 0x100000ul)

#define E_ARG2      0x00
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

#define ST_CMD_INHIBIT  (1u << 0)
#define ST_DAT_INHIBIT  (1u << 1)

#define INT_CMD_DONE    (1u << 0)
#define INT_DATA_DONE   (1u << 1)
#define INT_WRITE_RDY   (1u << 4)
#define INT_READ_RDY    (1u << 5)
#define INT_ERROR       (1u << 15)
#define INT_CMD_TIMEOUT (1u << 16)

/* response types in the command register */
#define R_NONE   0x0u
#define R_136    0x1u
#define R_48     0x2u
#define R_48B    0x3u
#define F_CRC    (1u << 3)
#define F_INDEX  (1u << 4)
#define F_DATA   (1u << 5)

static uint32_t s_base_hz;

static inline uint32_t erd(uint32_t off)
{
    uint32_t v = *(volatile uint32_t *)(EMMC2 + off);
#ifdef __AARCH64EB__
    v = __builtin_bswap32(v);
#endif
    return v;
}
static inline void ewr(uint32_t off, uint32_t v)
{
#ifdef __AARCH64EB__
    v = __builtin_bswap32(v);
#endif
    *(volatile uint32_t *)(EMMC2 + off) = v;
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

static int set_clock(uint32_t hz)
{
    uint32_t c1 = erd(E_CONTROL1);
    c1 &= ~0x4u;                                 /* SD clock off */
    ewr(E_CONTROL1, c1);
    uint32_t div = 0;                            /* 10-bit divided clock: base / (2 * div) */
    if (s_base_hz > hz) {
        div = (s_base_hz + 2 * hz - 1) / (2 * hz);
        if (div > 0x3ff) div = 0x3ff;
    }
    c1 &= ~0xfffffu;
    c1 |= ((div & 0xff) << 8) | ((div >> 8) << 6) | (0xeu << 16) | 0x1u;   /* timeout, internal clock on */
    ewr(E_CONTROL1, c1);
    uint64_t t0 = now_us();
    while (!(erd(E_CONTROL1) & 0x2u))            /* stable */
        if (now_us() - t0 > 100000) return -1;
    ewr(E_CONTROL1, erd(E_CONTROL1) | 0x4u);     /* SD clock on */
    delay_us(2000);
    return 0;
}

/* one command; data: 1 read / 2 write of one block (handled by the caller) */
static int cmd(uint32_t idx, uint32_t arg, uint32_t flags, int data)
{
    uint64_t t0 = now_us();
    uint32_t inhibit = ST_CMD_INHIBIT | ((data || (flags & 3) == R_48B) ? ST_DAT_INHIBIT : 0);
    while (erd(E_STATUS) & inhibit)
        if (now_us() - t0 > 500000) return -1;
    ewr(E_INTERRUPT, 0xffffffffu);
    uint32_t tm = 0;
    if (data) { ewr(E_BLKSIZECNT, (1u << 16) | 512u); tm = 1u << 1 | (data == 1 ? 1u << 4 : 0); flags |= F_DATA; }
    ewr(E_ARG1, arg);
    ewr(E_CMDTM, (idx << 24) | (flags << 16) | tm);
    t0 = now_us();
    for (;;) {
        uint32_t i = erd(E_INTERRUPT);
        if (i & INT_ERROR) {
            ewr(E_INTERRUPT, 0xffffffffu);
            ewr(E_CONTROL1, erd(E_CONTROL1) | (1u << 25) | (1u << 26));   /* reset CMD and DAT lines */
            delay_us(100);
            return (i & INT_CMD_TIMEOUT) ? -3 : -4;
        }
        if (i & INT_CMD_DONE) { ewr(E_INTERRUPT, INT_CMD_DONE); break; }
        if (now_us() - t0 > 500000) return -2;
    }
    if ((flags & 3) == R_48B && !data) {          /* busy until the card is done */
        t0 = now_us();
        while (!(erd(E_INTERRUPT) & (INT_DATA_DONE | INT_ERROR)))
            if (now_us() - t0 > 1000000) return -5;
        ewr(E_INTERRUPT, INT_DATA_DONE);
    }
    return 0;
}

static int wait_tran(void)
{
    uint64_t t0 = now_us();
    for (;;) {
        if (cmd(13, s_rca << 16, R_48 | F_CRC | F_INDEX, 0) == 0 && ((erd(E_RESP0) >> 9) & 0xf) == 4) return 0;
        if (now_us() - t0 > 1000000) return -1;
        delay_us(100);
    }
}

static int sd_init(void)
{
    s_ready = 0;
    if (!s_base_hz) {
        extern uint32_t get_clock_rate(uint32_t clock_id);
        uint32_t caps = erd(E_CAPS);
        s_base_hz = ((caps >> 8) & 0xff) * 1000000u;
        if (!s_base_hz) s_base_hz = get_clock_rate(12);            /* EMMC2 */
        if (s_base_hz < 10000000u || s_base_hz > 400000000u) s_base_hz = 100000000u;
    }
    /* controller reset, power 3.3 V, 1-bit bus */
    ewr(E_CONTROL1, erd(E_CONTROL1) | (1u << 24));
    uint64_t t0 = now_us();
    while (erd(E_CONTROL1) & (1u << 24))
        if (now_us() - t0 > 100000) return -1;
    ewr(E_CONTROL0, 0x0f00u);                    /* bus power on, 3.3 V */
    delay_us(10000);
    ewr(E_IRPT_EN, 0);
    ewr(E_IRPT_MASK, 0xffffffffu);
    ewr(E_INTERRUPT, 0xffffffffu);
    if (set_clock(400000)) return -2;

    cmd(0, 0, R_NONE, 0);
    delay_us(2000);
    int v2 = cmd(8, 0x1aa, R_48 | F_CRC | F_INDEX, 0) == 0 && (erd(E_RESP0) & 0xfff) == 0x1aa;
    t0 = now_us();
    uint32_t ocr = 0;
    for (;;) {
        if (cmd(55, 0, R_48 | F_CRC | F_INDEX, 0)) return -10;
        if (cmd(41, v2 ? 0x40ff8000u : 0x00ff8000u, R_48, 0)) return -11;
        ocr = erd(E_RESP0);
        if (ocr & 0x80000000u) break;
        if (now_us() - t0 > 1500000) return -12;
        delay_us(10000);
    }
    s_hc = (ocr >> 30) & 1;
    if (cmd(2, 0, R_136 | F_CRC, 0)) return -13;
    if (cmd(3, 0, R_48 | F_CRC | F_INDEX, 0)) return -14;
    s_rca = erd(E_RESP0) >> 16;

    /* size from the CSD: SDHCI drops the CRC byte, the bits come 8 lower */
    if (cmd(9, s_rca << 16, R_136 | F_CRC, 0) == 0) {
        uint32_t r[4] = { erd(E_RESP0), erd(E_RESP0 + 4), erd(E_RESP0 + 8), erd(E_RESP0 + 12) };
        #define CSDB(b) ((r[((b) - 8) / 32] >> (((b) - 8) % 32)) & 1u)
        #define CSDF(hi, lo) ({ uint32_t _v = 0; for (int _b = (hi); _b >= (lo); _b--) _v = (_v << 1) | CSDB(_b); _v; })
        uint32_t st = CSDF(127, 126);
        if (st == 1) s_sectors = (CSDF(69, 48) + 1u) * 1024u;
        else if (st == 0) {
            uint64_t b = (uint64_t)(CSDF(73, 62) + 1u) << (CSDF(49, 47) + 2u + CSDF(83, 80));
            s_sectors = (uint32_t)(b / 512u);
        }
        #undef CSDF
        #undef CSDB
    }

    if (set_clock(25000000)) return -15;
    if (cmd(7, s_rca << 16, R_48B | F_CRC | F_INDEX, 0)) return -16;
    if (wait_tran()) return -17;
    if (!s_hc && cmd(16, 512, R_48 | F_CRC | F_INDEX, 0)) return -18;
    if (cmd(55, s_rca << 16, R_48 | F_CRC | F_INDEX, 0) == 0 && cmd(6, 2, R_48 | F_CRC | F_INDEX, 0) == 0)
        ewr(E_CONTROL0, erd(E_CONTROL0) | 0x2u);                  /* 4-bit bus */
    s_ready = 1;
    kprintf("[BM-SD] EMMC2 card ready: %s, RCA %04x, base %u MHz, %u MB\n",
            s_hc ? "SDHC" : "SDSC", s_rca, s_base_hz / 1000000u, s_sectors / 2048u);
    return 0;
}

static int xfer_block(uint32_t lba, uint8_t *buf, int is_read)
{
    uint32_t addr = s_hc ? lba : lba * 512u;
    if (cmd(is_read ? 17 : 24, addr, R_48 | F_CRC | F_INDEX, is_read ? 1 : 2)) return -1;
    uint32_t want = is_read ? INT_READ_RDY : INT_WRITE_RDY;
    uint64_t t0 = now_us();
    for (;;) {
        uint32_t i = erd(E_INTERRUPT);
        if (i & INT_ERROR) { ewr(E_INTERRUPT, 0xffffffffu); ewr(E_CONTROL1, erd(E_CONTROL1) | (1u << 26)); return -2; }
        if (i & want) { ewr(E_INTERRUPT, want); break; }
        if (now_us() - t0 > 500000) return -3;
    }
    uint32_t *p = (uint32_t *)(void *)buf;
    for (int n = 0; n < 128; n++) {
        if (is_read) *p++ = *(volatile uint32_t *)(EMMC2 + E_DATA);
        else         *(volatile uint32_t *)(EMMC2 + E_DATA) = *p++;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    t0 = now_us();
    for (;;) {
        uint32_t i = erd(E_INTERRUPT);
        if (i & INT_ERROR) { ewr(E_INTERRUPT, 0xffffffffu); ewr(E_CONTROL1, erd(E_CONTROL1) | (1u << 26)); return -4; }
        if (i & INT_DATA_DONE) { ewr(E_INTERRUPT, INT_DATA_DONE); break; }
        if (now_us() - t0 > 1000000) return -5;
    }
    if (!is_read && wait_tran()) return -6;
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
            if (rc) wait_tran();
        }
        if (rc) {
            kprintf("[BM-SD] %s LBA %u failed (%d)\n", is_read ? "read" : "write", lba + i, rc);
            return rc;
        }
        if (!aligned && is_read) memcpy(b, tmp, 512);
    }
    return 0;
}
