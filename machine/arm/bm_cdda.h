/* bm_cdda.h - Pi4000 v1.68: the CD drive plays audio tracks. Included by
 * bm_cd.c, whose disc (tracks, files on the card) it plays.
 *
 * Core 2 reads ahead from the card into a ring of CDDA_RING sectors
 * (bm_cdda_service, every round of the drive's work, so also between the
 * requests of a program that loads). Core 3 takes the samples out and adds
 * them to the Amiga's sound, on whichever output plays: aga_hdmi.c for HDMI
 * and USB, aga_pwm.c for the jack. The output's clock is the disc's clock.
 * When there is no sound output at all the disc turns on by the Pi's clock:
 * a program waiting for the end of a track must see it come.
 *
 * As in a real drive there is one head: reading data ends the music.
 * SPDX-License-Identifier: MIT
 */
#ifndef BM_CDDA_H
#define BM_CDDA_H

#define CDDA_SEC    2352u                 /* bytes a sector: 588 frames, 16 bit stereo, little endian */
#define CDDA_FRAMES 588u
#define CDDA_RING   64u                   /* sectors: 0.85 s */
#define CDDA_STEP   8u                    /* read at once */
#define CDDA_TAKE   32u                   /* frames core 3 takes at once */

static struct {
    uint32_t lock;
    uint32_t state;                       /* BMHD_PLAY_* */
    uint32_t rd, frame, fill, end;        /* sectors on the disc: playing (and its frame), read up to, stop before */
    uint32_t seq, late;
    uint8_t *ring;                        /* sector s lies at s % CDDA_RING */
    uint8_t  aud[4];                      /* left: channel, volume; right: channel, volume (SCSI page 0E) */
    volatile uint32_t halt;               /* the Amiga was reset: be quiet */
    uint64_t used, idle;                  /* core 3 was here; the clock without it */
} cp = { .state = BMHD_PLAY_NONE, .aud = { 1, 255, 2, 255 } };
static volatile int cdda_pct = 100;       /* F11 -> Sound -> CD music */

#if defined(CDDA_TEST_CLOCK)
uint64_t cdda_now(void), cdda_hz(void);               /* tools/tests/cd: a clock of its own */
#define CDDA_YIELD() ((void)0)
#elif defined(BM_FAT_HOST_TEST)
static uint64_t cdda_now(void) { return 0; }
static uint64_t cdda_hz(void)  { return 1000000u; }
#define CDDA_YIELD() ((void)0)
#else
#define CDDA_YIELD() __asm__ volatile("yield")
static uint64_t cdda_now(void) { uint64_t t = 0; __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(t)); return t; }
static uint64_t cdda_hz(void)  { uint64_t f = 0; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f)); return f ? f : 1000000u; }
#endif
static void cdda_lock(void)    { while (__atomic_exchange_n(&cp.lock, 1u, __ATOMIC_ACQUIRE)) CDDA_YIELD(); }
static void cdda_unlock(void)  { __atomic_store_n(&cp.lock, 0u, __ATOMIC_RELEASE); }

/* ---- core 2 --------------------------------------------------------------- */

/* n audio sectors from s to dst (any alignment); what the image does not hold
   - a PREGAP - is silence. 0, or < 0 for a card error */
static int cdda_read(uint32_t s, uint32_t n, uint8_t *dst)
{
    while (n) {
        int t = 0;
        while (t + 1 < ntr && tr[t + 1].lba <= s) t++;
        const struct cdtrack *k = &tr[t];
        uint32_t next = t + 1 < ntr ? k[1].lba : leadout, m = next > s ? next - s : 1u;
        uint32_t fs = k->fsec + (s >= k->lba ? s - k->lba : 0), have = (uint32_t)(cf[k->file].size / k->ss);
        if (t + 1 < ntr && k[1].file == k->file && have > k[1].fsec) have = k[1].fsec;     /* a PREGAP before it: not in the file */
        else if (fs >= have && t + 1 < ntr && k[1].fsec + s >= k[1].lba) {   /* the next track's INDEX 00, in its own file */
            fs = k[1].fsec - (k[1].lba - s);
            k++;
            have = (uint32_t)(cf[k->file].size / k->ss);
        }
        if (m > n) m = n;
        if (m > CDDA_STEP) m = CDDA_STEP;
        if (k->ctl || k->ss != CDDA_SEC || fs >= have) memset(dst, 0, m * CDDA_SEC);
        else {
            if (m > have - fs) m = have - fs;
            uint8_t *p = file_read(&cf[k->file], (uint64_t)fs * CDDA_SEC, m * CDDA_SEC, buf);
            if (!p) return -4;
            memcpy(dst, p, m * CDDA_SEC);
        }
        s += m; n -= m; dst += m * CDDA_SEC;
    }
    return 0;
}

static void cdda_publish(void)
{
    volatile struct bmhd_cd *c = pg;
    if (!c) return;
    uint32_t st = __atomic_load_n(&cp.state, __ATOMIC_ACQUIRE);
    if (c->play_lba != cp.rd) c->play_lba = cp.rd;
    if (c->play_seq != cp.seq) c->play_seq = cp.seq;
    if (c->play_state != st) c->play_state = st;
}
static void cdda_stop(void)
{
    cdda_lock();
    cp.state = BMHD_PLAY_NONE;
    cdda_unlock();
    cdda_publish();
}
static int cdda_fill(void)                             /* 1 = read something */
{
    uint32_t rd = __atomic_load_n(&cp.rd, __ATOMIC_ACQUIRE), n = CDDA_STEP;
    if (cp.fill < rd) cp.fill = rd;
    if (cp.fill >= cp.end || cp.fill - rd > CDDA_RING - CDDA_STEP) return 0;
    if (n > cp.end - cp.fill) n = cp.end - cp.fill;
    if (n > CDDA_RING - cp.fill % CDDA_RING) n = CDDA_RING - cp.fill % CDDA_RING;
    int rc = cdda_read(cp.fill, n, cp.ring + cp.fill % CDDA_RING * CDDA_SEC);
    if (rc) {
        kprintf("[BM-CD] audio: cannot read %u + %u (%d)\n", cp.fill, n, rc);
        cdda_lock(); cp.state = BMHD_PLAY_ERROR; cdda_unlock();
        return 0;
    }
    __atomic_store_n(&cp.fill, cp.fill + n, __ATOMIC_RELEASE);
    return 1;
}
/* every round of core 2 */
void bm_cdda_service(void)
{
    if (cp.halt) { cp.halt = 0; cdda_stop(); return; }
    uint32_t st = __atomic_load_n(&cp.state, __ATOMIC_ACQUIRE);
    if (st == BMHD_PLAY_ON) {                          /* no output takes the sound: turn by the clock */
        uint64_t now = cdda_now(), hz = cdda_hz(), u = __atomic_load_n(&cp.used, __ATOMIC_ACQUIRE);
        if (now > u && now - u > hz / 5) {
            if (cp.idle < u || now - cp.idle > hz) cp.idle = now - hz / 75;
            uint32_t n = (uint32_t)((now - cp.idle) * 75u / hz);
            if (n) {
                cp.idle += n * hz / 75u;
                cdda_lock();
                cp.rd = cp.end - cp.rd > n ? cp.rd + n : cp.end;
                if (cp.rd == cp.end) cp.state = BMHD_PLAY_DONE;
                cdda_unlock();
            }
        }
    }
    if (st == BMHD_PLAY_ON || st == BMHD_PLAY_PAUSED) cdda_fill();
    cdda_publish();
}
/* BMHD_CD_PLAY, _PAUSE, _STOP, _VOLUME (bm_hd.h) */
int32_t bm_cd_play(uint32_t cmd, uint32_t lba, uint32_t n)
{
    if (cmd == BMHD_CD_VOLUME) {
        for (int i = 0; i < 4; i++) cp.aud[i] = (uint8_t)(lba >> (24 - 8 * i));
        return 0;
    }
    if (!ki.present) return -1;
    if (cmd == BMHD_CD_STOP) { cdda_stop(); return 0; }
    if (cmd == BMHD_CD_PAUSE) {                        /* lba: 1 pause, 0 go on */
        cdda_lock();
        int ok = cp.state == BMHD_PLAY_ON || cp.state == BMHD_PLAY_PAUSED;
        if (ok) cp.state = lba ? BMHD_PLAY_PAUSED : BMHD_PLAY_ON;
        cdda_unlock();
        cdda_publish();
        return ok ? 0 : -5;
    }
    if (cmd != BMHD_CD_PLAY) return -9;
    if (lba == 0xffffffffu) lba = cp.rd;               /* from where it is */
    if (!n) return 0;
    if (lba >= leadout) return -2;
    if (n > leadout - lba) n = leadout - lba;
    int t = 0;
    while (t + 1 < ntr && tr[t + 1].lba <= lba) t++;
    if (tr[t].ctl) {                                   /* a data track; its last sectors may be the next one's lead */
        if (t + 1 >= ntr || tr[t + 1].ctl || tr[t + 1].lba - lba > 150u) return -3;
        t++;
    }
    for (int i = t + 1; i < ntr; i++) if (tr[i].ctl && tr[i].lba < lba + n) { n = tr[i].lba - lba; break; }
    if (!cp.ring) cp.ring = tlsf_malloc(tlsf, CDDA_RING * CDDA_SEC);
    if (!cp.ring) return -4;
    cdda_lock();
    cp.state = BMHD_PLAY_NONE;
    cp.rd = cp.fill = lba;
    cp.end = lba + n;
    cp.frame = 0;
    cp.seq++;
    cdda_unlock();
    cdda_fill();
    if (cp.state == BMHD_PLAY_ERROR) { cdda_stop(); return -4; }
    cp.used = cp.idle = cdda_now();
    cdda_lock(); cp.state = BMHD_PLAY_ON; cdda_unlock();
    cdda_publish();
    {   static uint32_t nlog;
        if (nlog < 40) { nlog++; kprintf("[BM-CD] play track %d, sector %u + %u\n", t + 1, lba, n); } }
    return 0;
}

/* ---- core 3 --------------------------------------------------------------- */

static int16_t  ct_buf[CDDA_TAKE][2];
static uint32_t ct_at = CDDA_TAKE, ct_frac, ct_inc, ct_seq;
static int32_t  ct_h[4][2];                            /* the four samples around the output */
static int      ct_live;                               /* something is still to be heard */

static void cdda_take(void)
{
    uint32_t n = 0;
    cdda_lock();
    while (n < CDDA_TAKE && cp.state == BMHD_PLAY_ON && !cp.halt) {
        if (cp.rd >= __atomic_load_n(&cp.fill, __ATOMIC_ACQUIRE)) { cp.late++; break; }     /* the card is late: wait */
        const uint8_t *p = cp.ring + cp.rd % CDDA_RING * CDDA_SEC + cp.frame * 4u;
        for (; n < CDDA_TAKE && cp.frame < CDDA_FRAMES; n++, cp.frame++, p += 4) {
            int16_t s[2] = { (int16_t)(p[0] | p[1] << 8), (int16_t)(p[2] | p[3] << 8) };
            for (int c = 0; c < 2; c++) {
                unsigned from = cp.aud[2 * c], v = cp.aud[2 * c + 1];
                int32_t x = from == 3 ? (s[0] + s[1]) / 2 : from == 1 ? s[0] : from == 2 ? s[1] : 0;
                ct_buf[n][c] = (int16_t)(v == 255 ? x : x * (int32_t)v / 255);
            }
        }
        if (cp.frame == CDDA_FRAMES) {
            cp.frame = 0;
            __atomic_store_n(&cp.rd, cp.rd + 1, __ATOMIC_RELEASE);
            if (cp.rd >= cp.end) cp.state = BMHD_PLAY_DONE;
        }
    }
    cdda_unlock();
    ct_live = n || ct_h[3][0] || ct_h[3][1];
    int32_t l = n ? ct_buf[n - 1][0] : ct_h[3][0], r = n ? ct_buf[n - 1][1] : ct_h[3][1];
    for (; n < CDDA_TAKE; n++) {                       /* nothing more: down to silence, without a click */
        l = l * 7 / 8; r = r * 7 / 8;
        ct_buf[n][0] = (int16_t)l; ct_buf[n][1] = (int16_t)r;
    }
    ct_at = 0;
}
/* a block of output begins. 0 = no music: leave the sound alone. gain: 16.16,
   may be 0 - the disc turns all the same, so bm_cdda_next() is still called */
int bm_cdda_begin(uint32_t rate, int32_t master, int32_t *gain)
{
    uint32_t st = __atomic_load_n(&cp.state, __ATOMIC_ACQUIRE);
    if (!rate) return 0;
    __atomic_store_n(&cp.used, cdda_now(), __ATOMIC_RELEASE);
    if (st != BMHD_PLAY_ON && !ct_live) return 0;
    uint32_t q = __atomic_load_n(&cp.seq, __ATOMIC_ACQUIRE);
    if (q != ct_seq) { ct_seq = q; ct_at = CDDA_TAKE; ct_frac = 0; }        /* a new start: nothing of the old piece first */
    ct_inc = (uint32_t)((44100ull << 16) / rate);
    if (master > 0x10000) master = 0x10000;            /* above 100 % it lifts quiet games, not this */
    /* a full CD is as loud as three of Paula's four voices: room for both */
    *gain = master <= 0 ? 0 : (int32_t)((int64_t)master * cdda_pct * 3 / 400);
    return 1;
}
void bm_cdda_next(int32_t *l, int32_t *r)              /* the next output frame, 16 bits */
{
    ct_frac += ct_inc;
    while (ct_frac >= 65536u) {
        ct_frac -= 65536u;
        if (ct_at >= CDDA_TAKE) cdda_take();
        for (int c = 0; c < 2; c++) {
            ct_h[0][c] = ct_h[1][c]; ct_h[1][c] = ct_h[2][c]; ct_h[2][c] = ct_h[3][c];
            ct_h[3][c] = ct_buf[ct_at][c];
        }
        ct_at++;
    }
    int32_t o[2];
    for (int c = 0; c < 2; c++) {                      /* a curve through four samples (Catmull-Rom) */
        int64_t a = ct_h[0][c], b = ct_h[1][c], d = ct_h[2][c], e = ct_h[3][c], t = ct_frac;
        int64_t y = 3 * (b - d) + e - a;
        y = ((y * t) >> 16) + 2 * a - 5 * b + 4 * d - e;
        y = ((y * t) >> 16) + d - a;
        y = ((y * t) >> 17) + b;
        o[c] = y > 32767 ? 32767 : y < -32768 ? -32768 : (int32_t)y;
    }
    *l = o[0]; *r = o[1];
}
void bm_cdda_volume(int pct) { cdda_pct = pct < 0 ? 0 : pct > 100 ? 100 : pct; }
#endif
