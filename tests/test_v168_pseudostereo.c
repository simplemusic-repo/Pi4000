/* v1.68: pseudo stereo (aga_mix.h). SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "aga_mix.h"
static int16_t old[1024][2], in[5000][2], out[5000][2];
static struct mix_pseudo p;
static void run(uint32_t d, int32_t x, int n)
{
    for (int i = 0; i < n; i++) {
        out[i][0] = in[i][0]; out[i][1] = in[i][1];
        mix_pseudo_frame(&p, old, 1023, d, x, &out[i][0], &out[i][1]);
    }
}
int main(void)
{
    /* one click on the left: at once on the left, d frames later on the right, nowhere else */
    for (int pct = 10; pct <= 100; pct += 10) for (uint32_t d = 1; d < 700; d += 37) {
        int32_t x = pct * 0x8000 / 100;
        p.live = 0;
        for (int i = 0; i < 2000; i++) in[i][0] = in[i][1] = 0;
        in[5][0] = 20000;
        run(d, x, 2000);
        for (int i = 0; i < 2000; i++) {
            int l = i == 5 ? 20000 * (200 - pct) / 200 : 0, r = i == 5 + (int)d ? 20000 * pct / 200 : 0;
            assert(abs(out[i][0] - l) <= 2 && abs(out[i][1] - r) <= 2);
        }
    }
    /* never louder than the input, no overflow at full scale, across the ring's end */
    p.live = 0; p.pos = 0xfffffff0u; srand(1);
    for (int i = 0; i < 5000; i++) for (int c = 0; c < 2; c++) in[i][c] = rand() & 1 ? 32767 : -32768;
    run(335, 0x8000, 5000);
    for (int i = 400; i < 5000; i++) for (int c = 0; c < 2; c++) {
        int w = (in[i][c] + in[i - 335][!c]) / 2;
        assert(abs(out[i][c] - w) <= 1);
    }
    /* switched on again: nothing of the old sound */
    p.live = 0;
    for (int i = 0; i < 2000; i++) in[i][0] = in[i][1] = 0;
    run(335, 0x8000, 2000);
    for (int i = 0; i < 2000; i++) assert(!out[i][0] && !out[i][1]);
    puts("pseudo stereo: ok");
    return 0;
}
