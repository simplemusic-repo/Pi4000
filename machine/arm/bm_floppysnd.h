/* bm_floppysnd.h - Pi4000 v1.67: the sound of the floppy drives.
 *
 * Made here from a few damped oscillations and noise - no recording of a
 * drive is used, so there is nothing to license. What is heard:
 *   step    the head moves one cylinder (disk.c reports it; pulses against
 *           the stop at track 0 move nothing and are silent, as "NoClick"
 *           programs expect)
 *   motor   the disk turns: a hum and a rub, five turns a second
 *   disk    put in / taken out
 * DF0 also clicks when empty, like a real Amiga's. Empty DF1-DF3 stay silent:
 * Pi4000 has four drives by default, and all would click every few seconds.
 *
 * Runs at 24 kHz and is stretched to the output's rate. One consumer at a
 * time, on core 3: aga_hdmi.c (HDMI and USB) or aga_pwm.c (jack). At volume 0
 * neither calls fs_next(): the Amiga's sound stays as it was, bit for bit.
 * Whole numbers only, no kernel calls: tests/test_v167_floppysnd.c runs it
 * on the PC.
 * SPDX-License-Identifier: MIT
 */
#ifndef BM_FLOPPYSND_H
#define BM_FLOPPYSND_H
#include <stdint.h>

#define FS_RATE 24000u
#define FS_EV   64u
enum { FS_STEP, FS_IN, FS_OUT };

/* producer: whoever holds the chipset lock */
static struct { uint64_t t; uint32_t kind; } fs_ev[FS_EV];
static uint32_t fs_wr, fs_rd;
static uint32_t fs_disks = ~0u;                     /* bit 0-3 motor on, 4-7 disk in; ~0: not seen yet */

static void fs_note(int kind, uint64_t t)
{
    uint32_t w = fs_wr;
    if (w - __atomic_load_n(&fs_rd, __ATOMIC_ACQUIRE) >= FS_EV) return;
    fs_ev[w % FS_EV].t = t;
    fs_ev[w % FS_EV].kind = (uint32_t)kind;
    __atomic_store_n(&fs_wr, w + 1, __ATOMIC_RELEASE);
}
static void fs_drives(uint32_t now, uint64_t t)     /* aga_disk_drives(), with every block of sound */
{
    uint32_t was = fs_disks;
    if (was != ~0u && ((was ^ now) & 0xf0u)) fs_note(now & ~was & 0xf0u ? FS_IN : FS_OUT, t);
    __atomic_store_n(&fs_disks, now, __ATOMIC_RELAXED);
}

/* y = c1 y1 - c2 y2 + x; c1 in Q29, c2 in Q30, gain sin(w) in Q15 */
static const struct { int32_t c1, c2, g; } fs_mode[4] = {
    { 1069490829, 1067369488, 1458 },   /* body: 170 Hz, 14.0 ms */
    { 1056721044, 1061034969, 4617 },   /* arm: 540 Hz, 7.0 ms */
    { 985499415, 1048478490, 12142 },   /* rail: 1450 Hz, 3.5 ms */
    { 676891180, 1011693612, 24917 },   /* tick: 3300 Hz, 1.4 ms */
};
static const int16_t fs_amp[3][4] = {               /* how hard each is struck */
    { 5200, 4200, 3000, 1500 },                     /* step */
    { 9000, 5200, 4200, 2600 },                     /* disk in: clunk */
    { 6500, 6000, 3600, 2000 },                     /* disk out */
};
static struct {
    int32_t y1[4], y2[4], n1, n2;                   /* oscillations, the rub's band; Q8 */
    int32_t motor;                                  /* 0..65536: how fast it turns */
    uint32_t hum, turn, rnd, ring, side;
    uint32_t frac, inc;                             /* 16.16 of one 24 kHz step */
    int32_t a, b;                                   /* the two values between which the output lies */
    uint32_t pos;                                   /* 24 kHz steps made */
    uint32_t at[FS_EV], n, kind[FS_EV];             /* what comes in this block, and when */
    uint64_t t;
} fs = { .rnd = 0x1234567u };

static int32_t fs_sine(uint32_t p)                  /* a parabola's idea of a sine, +-32767 */
{
    int32_t x = (int32_t)p >> 16;
    int32_t y = (x * (32768 - (x < 0 ? -x : x))) >> 13;
    return y > 32767 ? 32767 : y < -32767 ? -32767 : y;
}
static int32_t fs_make(void)
{
    for (uint32_t i = 0; i < fs.n; ) {
        if ((int32_t)(fs.pos - fs.at[i]) < 0) { i++; continue; }
        uint32_t k = fs.kind[i];
        int32_t h = k == FS_STEP ? (fs.side ^= 1) ? 256 : 214 : 256;    /* the coils are not quite alike */
        for (int m = 0; m < 4; m++) fs.y1[m] += (int32_t)(((int64_t)fs_amp[k][m] * h * fs_mode[m].g) >> 15);
        fs.ring = FS_RATE / 4;
        fs.n--;
        fs.at[i] = fs.at[fs.n]; fs.kind[i] = fs.kind[fs.n];
    }
    fs.pos++;
    int32_t out = 0;
    if (fs.ring) {
        if (--fs.ring) for (int m = 0; m < 4; m++) {
            int32_t y = (int32_t)(((int64_t)fs_mode[m].c1 * fs.y1[m] * 2 - (int64_t)fs_mode[m].c2 * fs.y2[m]) >> 30);
            fs.y2[m] = fs.y1[m]; fs.y1[m] = y;
            out += y;
        } else for (int m = 0; m < 4; m++) fs.y1[m] = fs.y2[m] = 0;
    }
    uint32_t d = __atomic_load_n(&fs_disks, __ATOMIC_RELAXED);
    int32_t want = d == ~0u ? 0 : (d & (d >> 4) & 15u) ? 65536 : 0;      /* a motor with a disk on it */
    if (want > fs.motor) { fs.motor += ((want - fs.motor) >> 12) + 1; if (fs.motor > want) fs.motor = want; }
    else if (want < fs.motor) { fs.motor -= (fs.motor >> 13) + 1; if (fs.motor < 0) fs.motor = 0; }
    if (fs.motor) {
        uint32_t v = (uint32_t)fs.motor;
        fs.rnd ^= fs.rnd << 13; fs.rnd ^= fs.rnd >> 17; fs.rnd ^= fs.rnd << 5;
        fs.hum += v * 328u;                                             /* 120 Hz at full speed */
        fs.turn += (v * 14u) - (v >> 5);                                /* 5 Hz */
        int32_t x = (int32_t)fs.rnd >> 19;                              /* +-4096 */
        int32_t y = (int32_t)(((int64_t)986747595 * fs.n1 * 2 - (int64_t)953230974 * fs.n2) >> 30) + x * 14;
        fs.n2 = fs.n1; fs.n1 = y;
        int32_t rub = 20000 + (fs_sine(fs.turn) * 3 >> 3);              /* louder once a turn */
        int32_t s = (int32_t)(((int64_t)y * rub) >> 16) + 2 * fs_sine(fs.hum) + fs_sine(fs.hum * 2u + 0x30000000u);
        out += (int32_t)(((int64_t)s * fs.motor) >> 16);
    } else fs.n1 = fs.n2 = 0;
    out >>= 8;
    return out > 32767 ? 32767 : out < -32768 ? -32768 : out;
}

/* a block of output begins: now and hz the clock of fs_note(), rate the output's */
static void fs_begin(uint64_t now, uint64_t hz, uint32_t rate)
{
    fs.inc = (uint32_t)(((uint64_t)FS_RATE << 16) / rate);
    uint64_t from = fs.t;
    if (!from || now - from > hz / 10) from = now;                      /* it stood still: old noise is gone */
    uint32_t w = __atomic_load_n(&fs_wr, __ATOMIC_ACQUIRE), r = fs_rd;
    for (; r != w; r++) {
        uint64_t t = fs_ev[r % FS_EV].t;
        if ((int64_t)(t - from) < 0) { if (from - t > hz / 10) continue; t = from; }
        if (fs.n >= FS_EV) continue;
        uint64_t o = (t - from) * FS_RATE / hz;
        fs.at[fs.n] = fs.pos + (uint32_t)(o > FS_RATE / 10 ? FS_RATE / 10 : o);
        fs.kind[fs.n++] = fs_ev[r % FS_EV].kind;
    }
    __atomic_store_n(&fs_rd, r, __ATOMIC_RELEASE);
    fs.t = now;
}
static inline int32_t fs_next(void)                 /* the next output sample, 16 bits */
{
    fs.frac += fs.inc;
    while (fs.frac >= 65536u) { fs.frac -= 65536u; fs.a = fs.b; fs.b = fs_make(); }
    return fs.a + (int32_t)(((int64_t)(fs.b - fs.a) * fs.frac) >> 16);
}
#endif
