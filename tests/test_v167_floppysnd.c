/* v1.67: the floppy drives' sound (machine/arm/bm_floppysnd.h) and what disk.c reports for it */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "../machine/arm/bm_floppysnd.h"
#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); return 1; } } while (0)
#define HZ 54000000ull
void aga_logf(aga_t *a, const char *f, ...) { (void)a; (void)f; }
int aga_dma_enabled(const aga_t *a, uint16_t b) { (void)a; (void)b; return 0; }
void aga_intreq_set(aga_t *a, uint16_t b) { (void)a; (void)b; }

static int moved, with_disk;
static void hook(int drive, int inserted) { if (drive == 0) { moved++; with_disk += inserted; } }
static void pulse(aga_t *a, int out) { uint8_t b = (uint8_t)(0xf7 & ~(out ? 0 : 2)); aga_disk_cia_prb(a, b); aga_disk_cia_prb(a, b & ~1); aga_disk_cia_prb(a, b); }

static uint64_t t = HZ;
static int peak; static long loud;
static void play(uint32_t rate, double sec)
{
    peak = 0; loud = 0;
    for (long n = (long)(sec * rate); n > 0; n -= rate / 430) {
        t += (uint64_t)(rate / 430) * HZ / rate;
        fs_begin(t, HZ, rate);
        for (uint32_t i = 0; i < rate / 430; i++) { int v = fs_next(); if (abs(v) > peak) peak = abs(v); loud += v != 0; }
    }
}
int main(void)
{
    static aga_t a;
    dsk_create(&a);
    aga_disk_step_hook = hook;
    aga_disk_cia_prb(&a, 0xff);
    pulse(&a, 1); CHECK(moved == 0);                      /* against the stop: nothing moves */
    pulse(&a, 0); CHECK(moved == 1 && with_disk == 0);
    pulse(&a, 1); pulse(&a, 1); CHECK(moved == 2);
    CHECK(aga_disk_drives(&a) == 0);
    static uint8_t adf[901120];
    CHECK(aga_disk_insert(&a, 0, adf, sizeof adf, 0) == 0 && aga_disk_drives(&a) == 0x10);
    aga_disk_cia_prb(&a, 0xff); aga_disk_cia_prb(&a, 0x77);
    CHECK(aga_disk_drives(&a) == 0x11);
    pulse(&a, 0); CHECK(moved == 3 && with_disk == 1);

    static const uint32_t rates[] = { 27928, 44100, 48000, 96000, 192000 };
    for (int k = 0; k < 5; k++) {
        uint32_t r = rates[k];
        fs_drives(0, t); play(r, .5); play(r, .2);
        CHECK(peak == 0);                                 /* nothing going on: really nothing */
        fs_note(FS_STEP, t); play(r, .2); CHECK(peak > 3000 && peak < 16000);       /* one step: the "clack" */
        play(r, .2); play(r, .1); CHECK(peak == 0);       /* a click ends */
        for (int i = 0; i < 80; i++) { fs_note(FS_STEP, t); play(r, .003); CHECK(peak <= 32768); }
        fs_drives(0x10, t); play(r, .3); CHECK(peak > 3000);      /* disk in */
        play(r, .3); CHECK(peak == 0);
        fs_drives(0x11, t); play(r, 1); play(r, .5); CHECK(peak > 30 && peak < 4000 && loud > 0);
        fs_drives(0x10, t); play(r, 4); play(r, .2); CHECK(peak == 0);    /* the motor runs down and is off */
        fs_drives(1, t); play(r, .5); play(r, .5); CHECK(peak == 0);      /* a motor without a disk is not heard */
    }
    /* a seek: ticks, and one "clack" when the head has come to rest */
    for (int i = 0; i < 20; i++) { fs_note(FS_STEP, t); play(48000, .003); CHECK(fs.rest); }
    play(48000, .008); CHECK(fs.single && !fs.rest && !fs.v[fs.single - 1].cut);
    fs_note(FS_STEP, t); play(48000, .004); CHECK(!fs.single || fs.v[fs.single - 1].cut);      /* it goes on: the "clack" gives way */
    play(48000, .5); CHECK(fs.single && !fs.rest); play(48000, .1); CHECK(peak == 0);          /* once, not again */
    for (int i = 0; i < 500; i++) fs_note(FS_STEP, t);    /* nobody listens: full, not over the end */
    CHECK(fs_wr - fs_rd == FS_EV);
    t += 5 * HZ; play(48000, .3); CHECK(peak == 0 && fs_wr == fs_rd);      /* and old noise is not played later */
    for (int i = 0; i < 60; i++) fs_note(FS_STEP, t + (uint64_t)i);
    play(48000, .1); CHECK(peak > 3000 && peak <= 32768);        /* all at once: held at the limit */
    puts("ok");
    return 0;
}
