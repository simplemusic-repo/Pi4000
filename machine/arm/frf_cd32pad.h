/* frf_cd32pad.h - Pi4000 v1.68: the controller of the CD32, seven buttons on
 * the two button lines of a joystick port.
 *
 * Pin 5 of the port decides. High or left open: an ordinary two button pad,
 * red on the fire line, blue on pin 9. Driven low by the Amiga (POTGO): the
 * pad's shift register is on pin 9, and every falling edge the Amiga gives
 * out on the fire line (CIA-A port A as an output) moves it on by one:
 *   blue, red, yellow, green, right shoulder, left shoulder, play,
 * each low while it is held, then a one, then zeros - which is how a program
 * tells the pad from a joystick (one/one) or a mouse. Bit order and edges as
 * in WinUAE (inputdevice.cpp).
 *
 * Written only by the 68k's core (POTGO and CIA writes).
 * SPDX-License-Identifier: MIT
 */
#ifndef FRF_CD32PAD_H
#define FRF_CD32PAD_H
#include <stdint.h>

/* buttons of a port as bm_pad_map() gives them: fire, fire 2, (fire 3), and from bit 3 on */
enum { CD32_RED = 1, CD32_BLUE = 2, CD32_GREEN = 8, CD32_YELLOW = 16, CD32_FORWARD = 32, CD32_REVERSE = 64, CD32_PLAY = 128,
       CD32_EXTRA = 0xf8 };

struct frf_cd32pad { uint8_t left[2], clk[2]; };   /* bits to come (8 buttons first, 1 the one, 0 zeros); the clock line */

static inline int frf_cd32_serial(uint16_t pg, int port)          /* pin 5: an output, and low */
{
    unsigned s = (unsigned)port * 4u;
    return (pg & (0x0200u << s)) && !(pg & (0x0100u << s));
}
static inline void frf_cd32_reset(struct frf_cd32pad *p)
{
    p->left[0] = p->left[1] = 8; p->clk[0] = p->clk[1] = 0;
}
static inline void frf_cd32_potgo(struct frf_cd32pad *p, uint16_t pg)
{
    for (int i = 0; i < 2; i++) if (!frf_cd32_serial(pg, i)) p->left[i] = 8;      /* takes the buttons over again */
}
static inline void frf_cd32_cia(struct frf_cd32pad *p, uint16_t pg, uint8_t pra, uint8_t ddra)
{
    for (int i = 0; i < 2; i++) {
        uint8_t b = (uint8_t)(0x40u << i), now = pra & ddra & b;
        if (frf_cd32_serial(pg, i) && (ddra & b) && !now && p->clk[i] && p->left[i]) p->left[i]--;
        p->clk[i] = now;
    }
}
/* pin 9 in the serial mode: 1 high */
static inline int frf_cd32_bit(const struct frf_cd32pad *p, int port, uint32_t held)
{
    static const uint8_t order[7] = { CD32_BLUE, CD32_RED, CD32_YELLOW, CD32_GREEN, CD32_FORWARD, CD32_REVERSE, CD32_PLAY };
    unsigned n = p->left[port];
    if (n == 0) return 0;
    return n == 1 || n > 8 || !(held & order[8 - n]);
}
/* POTGOR (v, as the joystick model has it) and CIA-A port A (fire lines, 1 =
   up) for a port with the pad in it */
static inline uint16_t frf_cd32_potgor(const struct frf_cd32pad *p, uint16_t v, uint16_t pg, int port, uint32_t held)
{
    unsigned s = (unsigned)port * 4u;
    uint16_t p9 = (uint16_t)(0x0400u << s), p9out = (uint16_t)(0x0800u << s);
    if (!frf_cd32_serial(pg, port)) return (held & CD32_BLUE) ? (uint16_t)(v & ~p9) : v;
    int low = !frf_cd32_bit(p, port, held) || ((pg & p9out) && !(pg & p9));
    return low ? (uint16_t)(v & ~p9) : (uint16_t)(v | p9);
}
static inline uint8_t frf_cd32_fire(uint8_t v, uint16_t pg, int port)
{
    return frf_cd32_serial(pg, port) ? (uint8_t)(v | (0x40u << port)) : v;       /* the clock now, no button */
}
#endif
