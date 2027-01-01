/* ABM-BT: Paula's mix on its way to the Bluetooth speaker. Core 3 copies the
 * frames into a ring (bm_bt_audio_feed); core 2 takes them out at 44.1 kHz.
 * Both sides run on the Pi's own clock, but the Amiga's may follow the display:
 * the ring's level trims the step by at most 0.5 %, so it never runs over or dry.
 * SPDX-License-Identifier: GPL-2.0-only */
enum { PCM_RING = 4096, PCM_TARGET = 448,     /* 16 ms at 27.9 kHz; core 3 brings 64 at a time */
       PCM_MOST = 2560 };
static int16_t pcm_ring[PCM_RING][2];
static volatile uint32_t pcm_w, pcm_r, pcm_rate, pcm_lost;
static volatile int32_t pcm_gain;
static volatile int pcm_on;
static struct {
    int primed; uint32_t ph; int32_t h[4][2];
    int32_t level;                    /* smoothed, .6 */
    uint32_t dry, over, least;        /* least: what was left at worst */
} pcm;

/* core 3, with every block of the mix (aga_audio.c) */
void bm_bt_audio_feed(const int16_t *lr, int frames, uint32_t rate, int32_t gain16)
{
    if (!__atomic_load_n(&pcm_on, __ATOMIC_ACQUIRE) || frames <= 0) return;
    pcm_rate = rate; pcm_gain = gain16;
    uint32_t w = pcm_w, room = PCM_RING - (w - __atomic_load_n(&pcm_r, __ATOMIC_ACQUIRE));
    if ((uint32_t)frames > room) { pcm_lost += (uint32_t)frames - room; frames = (int)room; }
    for (int i = 0; i < frames; i++, w++) {
        pcm_ring[w & (PCM_RING - 1)][0] = lr[2 * i];
        pcm_ring[w & (PCM_RING - 1)][1] = lr[2 * i + 1];
    }
    __atomic_store_n(&pcm_w, w, __ATOMIC_RELEASE);
}
static void pcm_start(void)
{
    __atomic_store_n(&pcm_r, __atomic_load_n(&pcm_w, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
    memset(&pcm, 0, sizeof pcm); pcm_lost = 0; pcm.least = PCM_RING;
    __atomic_store_n(&pcm_on, 1, __ATOMIC_RELEASE);
}
static void pcm_stop(void) { __atomic_store_n(&pcm_on, 0, __ATOMIC_RELEASE); }
static int16_t pcm_cubic(int32_t a, int32_t b, int32_t c, int32_t d, int32_t t, int32_t gain)   /* Catmull-Rom, t .16 */
{
    int64_t x = (int64_t)(3 * (b - c) + d - a) * t >> 16;
    x = (x + 2 * a - 5 * b + 4 * c - d) * t >> 16;
    x = (x + c - a) * t >> 16;
    x = (b + (x >> 1)) * gain >> 16;
    return (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
}
/* n stereo samples at 44.1 kHz; silence while the Amiga gives none */
static void pcm_take(int16_t *o, int n)
{
    uint32_t r = pcm_r, w = __atomic_load_n(&pcm_w, __ATOMIC_ACQUIRE);
    int32_t gain = pcm_gain;
    if (w - r > PCM_MOST) { r = w - PCM_TARGET; pcm.over++; pcm.level = PCM_TARGET << 6; }
    if (!pcm.primed && w - r >= PCM_TARGET) { pcm.primed = 1; pcm.level = (int32_t)(w - r) << 6; }
    uint32_t step = 0;
    if (pcm.primed) {
        if (w - r < pcm.least) pcm.least = w - r;
        pcm.level += (((int32_t)(w - r) << 6) - pcm.level) / 64;
        int32_t ppm = ((pcm.level >> 6) - PCM_TARGET) * 20;
        if (ppm > 5000) ppm = 5000;
        if (ppm < -5000) ppm = -5000;
        uint64_t s = ((uint64_t)pcm_rate << 32) / 44100u;       /* below 1: the Amiga's rate is the lower one */
        s = (uint64_t)((int64_t)s + (int64_t)(s >> 12) * ppm / 1000000 * 4096);
        step = s > 0xffffffffu ? 0xffffffffu : (uint32_t)s;
    }
    for (int i = 0; i < n; i++) {
        if (!pcm.primed) { o[2 * i] = o[2 * i + 1] = 0; continue; }
        for (int c = 0; c < 2; c++)
            o[2 * i + c] = pcm_cubic(pcm.h[0][c], pcm.h[1][c], pcm.h[2][c], pcm.h[3][c], (int32_t)(pcm.ph >> 16), gain);
        uint32_t was = pcm.ph;
        pcm.ph += step;
        if (pcm.ph >= was) continue;                            /* no new input sample needed */
        if (r == w) {                                           /* dry: fall silent, fill up again */
            pcm.primed = 0; pcm.ph = 0; pcm.dry++;
            memset(pcm.h, 0, sizeof pcm.h);
            continue;
        }
        memmove(pcm.h, pcm.h + 1, 3 * sizeof pcm.h[0]);
        pcm.h[3][0] = pcm_ring[r & (PCM_RING - 1)][0]; pcm.h[3][1] = pcm_ring[r & (PCM_RING - 1)][1];
        r++;
    }
    __atomic_store_n(&pcm_r, r, __ATOMIC_RELEASE);
}
