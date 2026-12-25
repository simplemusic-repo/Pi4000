/* v1.68: two real threads - core 3 plays while core 2 starts, pauses, stops,
 * reads data and changes the disc at random. For the sanitizers.
 * SPDX-License-Identifier: MIT */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include "bm_fat.h"
#include "bm_hd.h"
extern FILE *sd_img;
void *tlsf;
static volatile int stop;
static struct bmhd_cd pg_;
uint64_t cdda_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000; }
uint64_t cdda_hz(void) { return 1000000; }
static void *core3(void *x)
{
    int32_t g, l, r;
    while (!stop) { if (bm_cdda_begin(48000, 65536, &g)) for (int i = 0; i < 110; i++) bm_cdda_next(&l, &r); usleep(5); }
    return x;
}
int main(int argc, char **argv)
{
    unsigned s = 1; long ends = 0; pthread_t t; uint8_t *b = malloc(1 << 17);
    if (argc < 2 || !(sd_img = fopen(argv[1], "r+b")) || bm_fat_mount(1)) return 2;
    bm_cd_attach(&pg_); bm_cd_insert("amiga/iso/Music/music.cue"); bm_cd_poll();
    pthread_create(&t, 0, core3, 0);
    for (int i = 0; i < 4000; i++) {
        int k = rand_r(&s) % 8; uint32_t a = 207 + rand_r(&s) % 575;
        if (k < 4) bm_cd_play(BMHD_CD_PLAY, a, 1 + rand_r(&s) % 40);
        else if (k == 4) bm_cd_play(BMHD_CD_PAUSE, rand_r(&s) & 1, 0);
        else if (k == 5) bm_cd_play(BMHD_CD_STOP, 0, 0);
        else if (k == 6) bm_cd_read(rand_r(&s) % 190, 8, b);
        else { bm_cd_insert(i & 8 ? "amiga/iso/Music/music.cue" : "amiga/iso/Mixed/mixed.cue"); bm_cd_poll(); }
        for (int j = rand_r(&s) % 60; j > 0; j--) { bm_cdda_service(); if (!(j % 8)) usleep(300); }
        ends += pg_.play_state == BMHD_PLAY_DONE;
        if (pg_.play_state == BMHD_PLAY_ON && pg_.play_lba > pg_.blocks) { puts("FAIL: position behind the end"); return 1; }
    }
    stop = 1; pthread_join(t, 0); free(b);
    printf("%s: two cores, 4000 commands, %ld pieces heard to the end\n", ends ? "PASS" : "FAIL", ends);
    return !ends;
}
