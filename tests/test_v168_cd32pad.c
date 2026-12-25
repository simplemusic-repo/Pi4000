/* v1.68: the CD32 pad (frf_cd32pad.h) read the way programs do it, and the
 * button mapping of bm_cfg.c. SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "frf_potgor_model.h"
#include "frf_cd32pad.h"

extern volatile int bm_pad_cd32, bm_pad_fire, bm_pad_fire2, bm_pad_up, bm_pad_auto, bm_pad_menu,
                    bm_pad_green, bm_pad_yellow, bm_pad_rew, bm_pad_ffw, bm_pad_play;
uint32_t bm_pad_map(uint32_t raw, int first, int *up, int *autof);

static struct frf_cd32pad p;
static uint16_t pg;
static uint8_t pra, ddra;
static uint32_t held;
static void potgo(uint16_t v) { pg = v & 0xff00u; frf_cd32_potgo(&p, v); }
static void w_pra(uint8_t v)  { pra = v & 0xc3u; frf_cd32_cia(&p, pg, pra, ddra); }
static void w_ddra(uint8_t v) { ddra = v; frf_cd32_cia(&p, pg, pra, ddra); }
static uint16_t potgor(int port)
{
    uint16_t v = frf_potgor_model(pg, 0, port && (held & 2) ? 0x4000 : 0);
    return frf_cd32_potgor(&p, v, pg, port, held);
}
static unsigned fire(int port) { uint8_t v = held & 1 ? (uint8_t)(0xc0u & ~(0x40u << port)) : 0xc0u; return !!(frf_cd32_fire(v, pg, port) & (0x40u << port)); }

/* as lowlevel.library: fire line out, pin 5 low, nine bits, everything back.
   Bits as they come, the first in bit 8, 1 = pressed */
static unsigned read_pad(int port, uint16_t out)
{
    uint8_t b = (uint8_t)(0x40u << port); unsigned got = 0;
    w_ddra(ddra | b); w_pra(pra & ~b);
    potgo(out);
    for (int i = 0; i < 9; i++) {
        got = got << 1 | !(potgor(port) & (0x0400u << 4 * port));
        w_pra(pra | b); w_pra(pra & ~b);
    }
    w_ddra(ddra & ~b); potgo(0xff00);
    return got;
}
int main(void)
{
    static const uint32_t order[7] = { CD32_BLUE, CD32_RED, CD32_YELLOW, CD32_GREEN, CD32_FORWARD, CD32_REVERSE, CD32_PLAY };
    frf_cd32_reset(&p);
    ddra = 3;
    for (int port = 0; port < 2; port++) {
        uint16_t out = port ? 0x6f00 : 0xf600;                  /* pin 5 of this port low, its pin 9 an input */
        for (unsigned m = 0; m < 128; m++) {
            held = 0;
            unsigned want = 0;
            for (int i = 0; i < 7; i++) { if (m >> i & 1) held |= order[i]; want = want << 1 | (m >> i & 1); }
            want = want << 2 | 1;                               /* a one, then zeros: 0, 1 as "pressed" */
            assert(read_pad(port, out) == want);
            assert(read_pad(port, out) == want);                /* again at once: the register is loaded anew */
            /* the normal mode: red on the fire line, blue on pin 9, nothing of the others */
            assert(fire(port) == !(held & CD32_RED));
            assert(!(potgor(port) & (0x0400u << 4 * port)) == !!(held & CD32_BLUE));
            assert(potgor(port) & (0x0100u << 4 * port));
            potgo(0);
            assert(!(potgor(port) & (0x0400u << 4 * port)) == !!(held & CD32_BLUE));
        }
        /* the first bit is there before any clock; the other port does not move */
        held = CD32_BLUE; potgo(out);
        assert(!(potgor(port) & (0x0400u << 4 * port)) && fire(port));
        ddra |= 0xc0; pra = 0; w_pra(0xc0); w_pra(0);
        assert(p.left[port] == 7 && p.left[!port] == 8);
        /* no clock while the line is an input, none on a rising edge */
        w_ddra(3); w_pra(0xc0); w_pra(0); assert(p.left[port] == 7);
        w_ddra(0xc3); w_pra(0xc0); assert(p.left[port] == 7);
        w_pra(0); assert(p.left[port] == 6);
        for (int i = 0; i < 20; i++) { w_pra(0xc0); w_pra(0); }
        assert(p.left[port] == 0);
        potgo(0xff00); assert(p.left[port] == 8);
        w_ddra(3);
    }

    /* the mapping: off = as it always was, whatever is held */
    int up, au;
    for (unsigned raw = 0; raw < 0x2000; raw++) {
        bm_pad_cd32 = 0;
        uint32_t l = bm_pad_map(raw, 1, &up, &au);
        assert(l == ((raw & 1) | (raw & 2) | (raw & 4)) && !up && !au);
        bm_pad_cd32 = 1;
        l = bm_pad_map(raw, 1, &up, &au);
        uint32_t w = (raw & 3) | (raw & 4 ? CD32_GREEN : 0) | (raw & 8 ? CD32_YELLOW : 0) | (raw & 16 ? CD32_REVERSE : 0)
                   | (raw & 32 ? CD32_FORWARD : 0) | (raw & 128 ? CD32_PLAY : 0);
        assert(l == w);
    }
    bm_pad_up = 3; bm_pad_auto = 5; bm_pad_menu = 8;             /* taken: they stay what they are */
    assert(bm_pad_map(0x9c, 1, &up, &au) == CD32_YELLOW && up && au);
    bm_pad_up = bm_pad_auto = bm_pad_menu = 0;
    bm_pad_fire = 4;
    assert(bm_pad_map(8, 1, &up, &au) == CD32_RED);
    puts("CD32 pad: ok");
    return 0;
}
