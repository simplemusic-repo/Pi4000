/* bm_floppysnd.h - Pi4000 v1.67: the sound of the floppy drives.
 *
 * The rattle and the disk going in and out are a real Amiga 600's (CC0, see
 * bm_floppysnd_tab.h), the single "clack" is built on it and the motor is made
 * here.
 *   step    the head moves one cylinder (disk.c reports it; pulses against
 *           the stop at track 0 move nothing and are silent, as "NoClick"
 *           programs expect). Every step is a light tick, so a seek rattles in
 *           its own time, and when the head comes to rest it is a full "clack"
 *   motor   the disk turns: a quiet hum and a rub, five turns a second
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
#include "bm_floppysnd_tab.h"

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

#define FS_VOICES 24                                /* a click lasts 46 ms, steps come every 3 */
static struct {
    struct { const int16_t *p; uint32_t left; int32_t g; uint32_t cut; } v[FS_VOICES];   /* g: Q15; cut: fades out */
    int32_t n1, n2;                                 /* the rub's band, Q8 */
    int32_t motor;                                  /* 0..65536: how fast it turns */
    uint32_t hum[6], turn, rnd, last;
    uint32_t step, rest, single;                    /* the last step's time, the head still has to come to rest, voice + 1 of the "clack" */
    uint32_t frac, inc;                             /* 16.16 of one 24 kHz step */
    int32_t a, b;                                   /* the two values between which the output lies */
    uint32_t pos;                                   /* 24 kHz steps made */
    uint32_t at[FS_EV], n, kind[FS_EV];             /* what comes in this block, and when */
    uint64_t t;
} fs = { .rnd = 0x1234567u };

static uint32_t fs_rnd(void) { fs.rnd ^= fs.rnd << 13; fs.rnd ^= fs.rnd >> 17; fs.rnd ^= fs.rnd << 5; return fs.rnd; }
static int32_t fs_sine(uint32_t p)                  /* a parabola's idea of a sine, +-32767 */
{
    int32_t x = (int32_t)p >> 16;
    int32_t y = (x * (32768 - (x < 0 ? -x : x))) >> 13;
    return y > 32767 ? 32767 : y < -32767 ? -32767 : y;
}
#define FS_REST (FS_RATE * 7u / 1000u)              /* no step for so long: it rests */
static uint32_t fs_play(const int16_t *p, uint32_t len)
{
    uint32_t w = 0;                                 /* a free voice, else the one nearest its end */
    for (uint32_t k = 1; k < FS_VOICES; k++) if (fs.v[k].left < fs.v[w].left) w = k;
    fs.v[w].p = p; fs.v[w].left = len; fs.v[w].g = 32768; fs.v[w].cut = 0;
    if (fs.single == w + 1) fs.single = 0;
    return w;
}
static int32_t fs_make(void)
{
    for (uint32_t i = 0; i < fs.n; ) {
        if ((int32_t)(fs.pos - fs.at[i]) < 0) { i++; continue; }
        if (fs.kind[i] == FS_IN) fs_play(fs_disk_in, sizeof fs_disk_in / 2);
        else if (fs.kind[i] == FS_OUT) fs_play(fs_disk_out, sizeof fs_disk_out / 2);
        else {                                      /* mostly the same tick again: a seek is even, not a crackle */
            if (!(fs_rnd() & 3u)) fs.last = (fs.last + 1 + fs_rnd() % (FS_CLICKS - 1)) % FS_CLICKS;
            fs_play(fs_click[fs.last], FS_CLICK_LEN);
            if (fs.single && fs.pos - fs.step < FS_REST + FS_RATE / 100) fs.v[fs.single - 1].cut = 1;    /* it goes on after all */
            fs.step = fs.pos; fs.rest = 1;
        }
        fs.n--;
        fs.at[i] = fs.at[fs.n]; fs.kind[i] = fs.kind[fs.n];
    }
    if (fs.rest && fs.pos - fs.step >= FS_REST) {
        fs.rest = 0;
        fs.single = fs_play(fs_single[fs_rnd() % FS_SINGLES], FS_SINGLE_LEN) + 1;
    }
    fs.pos++;
    int32_t out = 0;
    for (int k = 0; k < FS_VOICES; k++) if (fs.v[k].left) {
        fs.v[k].left--;
        out += (*fs.v[k].p++ * fs.v[k].g) >> 15;
        if (fs.v[k].cut && (fs.v[k].g -= 300) <= 0) fs.v[k].left = 0;       /* 4.5 ms */
    }
    uint32_t d = __atomic_load_n(&fs_disks, __ATOMIC_RELAXED);
    int32_t want = d == ~0u ? 0 : (d & (d >> 4) & 15u) ? 65536 : 0;      /* a motor with a disk on it */
    if (want > fs.motor) { fs.motor += ((want - fs.motor) >> 12) + 1; if (fs.motor > want) fs.motor = want; }
    else if (want < fs.motor) { fs.motor -= (fs.motor >> 13) + 1; if (fs.motor < 0) fs.motor = 0; }
    if (fs.motor) {
        /* 79, 398, 564, 1094, 1159 and 1225 Hz at full speed */
        static const uint32_t f[6] = { 216u, 1087u, 1540u, 2987u, 3165u, 3345u };
        static const int32_t lv[6] = { 5, 5, 8, 8, 13, 8 };
        uint32_t v = (uint32_t)fs.motor;
        int32_t s = 0;
        for (int k = 0; k < 6; k++) { fs.hum[k] += v * f[k]; s += lv[k] * (fs_sine(fs.hum[k]) >> 1); }
        fs.turn += (v * 14u) - (v >> 5);                                /* 5 Hz */
        int32_t x = (int32_t)fs_rnd() >> 19;                            /* +-4096 */
        int32_t y = (int32_t)(((int64_t)986747595 * fs.n1 * 2 - (int64_t)953230974 * fs.n2) >> 30) + x * 26;
        fs.n2 = fs.n1; fs.n1 = y;
        s += (int32_t)(((int64_t)y * (20000 + (fs_sine(fs.turn) * 3 >> 3))) >> 16);   /* the rub: louder once a turn */
        out += (int32_t)(((int64_t)s * fs.motor) >> 26);                /* s is Q8 */
    } else fs.n1 = fs.n2 = 0;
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
