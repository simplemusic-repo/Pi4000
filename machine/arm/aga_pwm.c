/* aga_pwm.c — BM-Amiga: the Amiga's sound on the Pi 3's headphone jack.
 *
 * The jack is the SoC's PWM block on GPIO 40 (left) and 41 (right), filtered
 * on the board. The same mix that goes to HDMI (aga_audio_stream, Paula's
 * rate, 16-bit stereo) is turned into PWM duty values here and played by a
 * DMA channel that loops over a ring. The writer keeps a lead over the DMA's
 * read position; the PWM clock is not the Paula crystal, so the lead drifts
 * slowly and is kept in its window by dropping or repeating one frame.
 *
 * Output: jack or HDMI (bm-amiga.ini audio=jack|hdmi); the other one is
 * silent. Pi 3 only - a Pi 4's PWM clock and pins differ.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include "aga_glue.h"
#include "devicetree.h"

extern void kprintf(const char *fmt, ...);
extern int32_t aga_hdmi_gain16(void);
extern uint32_t aga_audio_rate(void);
extern void aga_hdmi_mute(int on);

#define LE32(x)  __builtin_bswap32(x)
#define PERI(b)  ((volatile uint32_t *)(0xF2000000UL + ((uint32_t)(b) - 0x7E000000UL)))
static inline uint32_t rd(uint32_t b)             { return LE32(*PERI(b)); }
static inline void     wr(uint32_t b, uint32_t v) { *PERI(b) = LE32(v); }
static inline uint64_t cntvct(void) { uint64_t v; __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(v)); return v; }
static inline uint64_t cntfrq(void) { uint64_t v; __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(v)); return v; }

#define GPFSEL4     0x7E200010u
#define CM_PWMCTL   0x7E1010A0u
#define CM_PWMDIV   0x7E1010A4u
#define CM_PASSWD   0x5A000000u
#define PWM_CTL     0x7E20C000u
#define PWM_STA     0x7E20C004u
#define PWM_DMAC    0x7E20C008u
#define PWM_RNG1    0x7E20C010u
#define PWM_RNG2    0x7E20C020u
#define PWM_FIF1    0x7E20C018u
#define DMA_BASE    0x7E007000u
#define DMA_CS(c)   (DMA_BASE + (c) * 0x100u + 0x00)
#define DMA_CB(c)   (DMA_BASE + (c) * 0x100u + 0x04)
#define DMA_SRC(c)  (DMA_BASE + (c) * 0x100u + 0x0C)
#define DMA_DEBUG(c) (DMA_BASE + (c) * 0x100u + 0x20)
#define DMA_ENABLE  (DMA_BASE + 0xFF0)
#define TI_WAIT_RESP (1u << 3)
#define TI_DEST_DREQ (1u << 6)
#define TI_SRC_INC   (1u << 8)
#define TI_PERMAP(n) ((uint32_t)(n) << 16)
#define DREQ_PWM     5u

#define PWM_CLK_HZ  125000000u              /* PLLD 500 MHz / 4 */
#define RING        4096u                   /* frames: ~147 ms at Paula's rate */
#define LEAD        1100u                   /* ~40 ms ahead of the DMA */
#define LEAD_SLACK  250u                    /* drift window before a frame is dropped/repeated */
#define HORIZON     1200u                   /* silence written beyond the sound */

static volatile uint32_t *ring;             /* RING frames of two words (L, R) */
static uint32_t ring_bus, cb_bus;
static int dma_ch = -1;
static uint32_t range, mid;
static uint32_t wp;                         /* next frame to write */
static int synced;
static volatile int jack_on = 1;            /* output on the jack (else HDMI) */
static volatile uint64_t last_feed;
static volatile int ready;

static uint32_t dma_pos(void)
{
    uint32_t a = rd(DMA_SRC(dma_ch));
    if (a < ring_bus || a >= ring_bus + RING * 8u) return 0;
    return (a - ring_bus) / 8u;
}

static void fill_silence(uint32_t from, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint32_t k = (from + i) % RING;
        ring[2 * k] = LE32(mid);
        ring[2 * k + 1] = LE32(mid);
    }
}

static int dma_free(int c)
{
    uint32_t cb = rd(DMA_CB(c));
    return cb == cb_bus || (cb == 0 && !(rd(DMA_CS(c)) & 1u));
}

/* core 0, at boot, after aga_hdmi_boot (which picks its own channel first) */
void aga_pwm_boot(uint8_t *fb_va, uintptr_t fb_phys, uint32_t off)
{
    if (!aga_pi3_mode()) return;
    ring = (volatile uint32_t *)(fb_va + off);
    ring_bus = 0xC0000000u | (uint32_t)(fb_phys + off);
    cb_bus = ring_bus + RING * 8u;
    uint32_t rate = aga_audio_rate();
    if (!rate) rate = 27928;
    range = (PWM_CLK_HZ + rate / 2) / rate;
    mid = range / 2;
    fill_silence(0, RING);

    /* a DMA channel the firmware leaves to the ARM and nobody runs */
    uint32_t mask = 0x7f35u;
    of_node_t *n = dt_find_node("/soc/dma@7e007000");
    if (!n) n = dt_find_node("/soc/dma-controller@7e007000");
    if (n) mask = dt_get_property_value_u32(n, "brcm,dma-channel-mask", mask, 0);
    static const int pref[] = { 12, 13, 11, 10, 9, 8 };
    for (unsigned i = 0; i < sizeof pref / sizeof pref[0] && dma_ch < 0; i++)
        if ((mask & (1u << pref[i])) && dma_free(pref[i])) dma_ch = pref[i];
    if (dma_ch < 0) { kprintf("[BM-PWM] no free DMA channel: no sound on the jack\n"); return; }

    /* GPIO 40, 41: ALT0 = PWM0, PWM1 */
    uint32_t f = rd(GPFSEL4);
    f &= ~0x3fu;
    f |= 4u | (4u << 3);
    wr(GPFSEL4, f);

    /* PWM clock: PLLD / 4 */
    wr(CM_PWMCTL, CM_PASSWD | (rd(CM_PWMCTL) & 0xffu & ~0x10u));     /* off */
    uint64_t end = cntvct() + cntfrq() / 1000;
    while ((rd(CM_PWMCTL) & 0x80u) && cntvct() < end) ;              /* BUSY */
    wr(CM_PWMDIV, CM_PASSWD | (4u << 12));
    wr(CM_PWMCTL, CM_PASSWD | 6u);                                  /* source PLLD */
    wr(CM_PWMCTL, CM_PASSWD | 6u | 0x10u);                          /* enable */
    end = cntvct() + cntfrq() / 1000;
    while (!(rd(CM_PWMCTL) & 0x80u) && cntvct() < end) ;

    /* PWM: both channels from the FIFO, balanced mode */
    wr(PWM_CTL, 0);
    wr(PWM_RNG1, range);
    wr(PWM_RNG2, range);
    wr(PWM_CTL, (1u << 6));                                         /* CLRF */
    wr(PWM_DMAC, (1u << 31) | (7u << 8) | 3u);                      /* DMA on, panic 7, dreq 3 */
    wr(PWM_CTL, 1u | (1u << 5) | (1u << 8) | (1u << 13));           /* PWEN1 USEF1 PWEN2 USEF2 */

    /* one control block that loops on itself */
    volatile uint32_t *cb = ring + 2 * RING;
    cb[0] = LE32(TI_PERMAP(DREQ_PWM) | TI_DEST_DREQ | TI_SRC_INC | TI_WAIT_RESP);
    cb[1] = LE32(ring_bus);
    cb[2] = LE32(PWM_FIF1);
    cb[3] = LE32(RING * 8u);
    cb[4] = 0;
    cb[5] = LE32(cb_bus);
    cb[6] = cb[7] = 0;
    __asm__ volatile("dsb sy" ::: "memory");
    int c = dma_ch;
    wr(DMA_ENABLE, rd(DMA_ENABLE) | (1u << c));
    wr(DMA_CS(c), 1u << 31);                                        /* reset */
    end = cntvct() + cntfrq() / 10000;
    while ((rd(DMA_CS(c)) & (1u << 31)) && cntvct() < end) ;
    wr(DMA_DEBUG(c), 7u);
    wr(DMA_CB(c), cb_bus);
    wr(DMA_CS(c), 1u | (8u << 16) | (15u << 20));
    ready = 1;
    kprintf("[BM-PWM] headphone jack: %u Hz, range %u, DMA channel %d\n", rate, range, dma_ch);
}

/* jack (1) or HDMI (0); any core */
void aga_pwm_select(int jack)
{
    __atomic_store_n(&jack_on, jack ? 1 : 0, __ATOMIC_RELEASE);
    aga_hdmi_mute(jack);
}
int aga_pwm_selected(void) { return __atomic_load_n(&jack_on, __ATOMIC_ACQUIRE); }

/* core 3, with every block of the mix (aga_audio_stream) */
void aga_pwm_feed(const int16_t *lr, int frames)
{
    if (!ready || frames <= 0) return;
    uint32_t pos = dma_pos();
    uint32_t lead = (wp + RING - pos) % RING;
    if (!synced || lead > LEAD + 3 * LEAD_SLACK || lead < LEAD / 4) {
        wp = (pos + LEAD) % RING;                     /* (re)start: lead from here */
        synced = 1;
    }
    int on = __atomic_load_n(&jack_on, __ATOMIC_ACQUIRE);
    int32_t g = on ? aga_hdmi_gain16() : 0;           /* the menu's volume, 0 when HDMI */
    extern int32_t bm_floppysnd_begin(uint32_t rate), bm_floppysnd_next(void);
    int32_t fg = on ? bm_floppysnd_begin(aga_audio_rate()) : 0;   /* v1.67: the floppy drives (aga_hdmi.c) */
    extern int bm_cdda_begin(uint32_t rate, int32_t master, int32_t *gain);
    extern void bm_cdda_next(int32_t *l, int32_t *r);
    int32_t cg = 0;
    int cd = on ? bm_cdda_begin(aga_audio_rate(), g, &cg) : 0;     /* v1.68: CD0's music (bm_cdda.h) */
    int drop = lead > LEAD + LEAD_SLACK, dup = lead < LEAD - LEAD_SLACK;
    for (int i = 0; i < frames; i++) {
        if (drop && i == frames - 1) break;           /* one frame less */
        int reps = (dup && i == 0) ? 2 : 1;           /* or one more */
        for (int r = 0; r < reps; r++) {
            int64_t l = ((int64_t)lr[2 * i] * g) >> 16, rr = ((int64_t)lr[2 * i + 1] * g) >> 16;
            if (cd) { int32_t cl, cr; bm_cdda_next(&cl, &cr); l += ((int64_t)cl * cg) >> 16; rr += ((int64_t)cr * cg) >> 16; }
            if (fg) { int64_t d = ((int64_t)bm_floppysnd_next() * fg) >> 16; l += d; rr += d; }
            int64_t vl = (int64_t)mid + ((l * (int64_t)range) >> 16);
            int64_t vr = (int64_t)mid + ((rr * (int64_t)range) >> 16);
            if (vl < 0) vl = 0;
            if (vl > (int64_t)range) vl = range;
            if (vr < 0) vr = 0;
            if (vr > (int64_t)range) vr = range;
            ring[2 * wp] = LE32((uint32_t)vl);
            ring[2 * wp + 1] = LE32((uint32_t)vr);
            wp = (wp + 1) % RING;
        }
    }
    fill_silence(wp, HORIZON);                        /* if the mix stops, silence follows */
    last_feed = cntvct();
}

/* core 2: no mix for a while (chipset parked, Amiga reset) - the ring
   would loop old sound, so make all of it silence once */
void aga_pwm_service(void)
{
    if (!ready || !last_feed) return;
    if (cntvct() - last_feed > cntfrq() / 20) {
        fill_silence(0, RING);
        last_feed = 0;
        synced = 0;
    }
}
