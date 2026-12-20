/* pi500_hvs.h - display lists for the Pi 500's HVS (generation 6, chip
 * stepping D0). Included by aga_hvs.c in the Pi 500 kernel only; the planes are
 * the same ones a Pi 4 shows, in this chip's words. Word layout and registers:
 * docs/PI500.md, "Stage 2".
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef PI500_HVS_H
#define PI500_HVS_H
#include "pi500.h"

/* The registers of the output that shows the picture, where the Pi 4 has
   DISPLIST1, DISPSTAT1 and DISPLACT1 */
#define P5_CHANNEL        (HVS_BASE + 0x100 + (uintptr_t)pi500_screen.channel * 0x40)
#undef  REG_DISPLIST1
#undef  REG_DISPSTAT1
#undef  REG_DISPLACT1
#define REG_DISPLIST1     (P5_CHANNEL + 0x10)
#define REG_DISPSTAT1     (P5_CHANNEL + 0x18)
#ifdef PI500_QEMU   /* plain memory there: a list asked for counts as taken at once */
#define REG_DISPLACT1     REG_DISPLIST1
#else
#define REG_DISPLACT1     (P5_CHANNEL + 0x1c)
#endif

#define P5_UNITY          (1u << 15)
#define P5_ACROSS_ONLY    (4u << 8 | 4u << 5)     /* scaling: PPF across, none down */
#define P5_OPAQUE         (3u << 18)              /* else: alpha per pixel */
#define P5_CONTEXT        0xc0c0c0c0u             /* words the HVS keeps for itself */
#define P5_MAX_WORDS      20

/* Each kind of plane has its own piece of the line memory (UPM, 1024 units of
   256 bytes) and its own handle, large enough for the widest line it can have.
   The firmware's plane uses the beginning. */
enum { P5_PICTURE, P5_SCANLINES, P5_GRILLE, P5_MENU, P5_POINTER };
static const struct { uint16_t at, units; } p5_upm[] = {
    [P5_PICTURE] = { 256, 160 }, [P5_SCANLINES] = { 416, 8 }, [P5_GRILLE] = { 424, 136 },
    [P5_MENU]    = { 560, 136 }, [P5_POINTER]   = { 696, 24 },
};

struct p5_plane {
    int       kind;
    uint32_t  format;                     /* pixel format and byte order, opaque or not */
    uint32_t  x, y, w, h;                 /* on the display */
    uint32_t  src_w, src_h, pitch;
    uintptr_t phys;
    uint32_t  step_x, step_y;             /* 16.16; 0: not scaled that way */
};

static uint32_t p5_ppf(uint32_t step) { return (step > 0x1ffffu ? 0x1ffffu : step) << 8 | PPF_SCALER; }

/* The words of one plane. `own`: 0 for those that change while it is shown. */
static uint32_t p5_words(const struct p5_plane *p, uint32_t *d, uint8_t *own)
{
    uint32_t n = 1;
#define W(v, mine) do { own[n] = (mine); d[n++] = (v); } while (0)
    W(p->y << 16 | p->x, 1);
    W(0xfff0u, 1);                                          /* alpha of the whole plane: full */
    if (p->step_x) W((p->h - 1) << 16 | (p->w - 1), 1);
    W((p->src_h - 1) << 16 | (p->src_w - 1), 1);
    W(P5_CONTEXT, 0);
    W((uint32_t)p5_upm[p->kind].at << 16 | (uint32_t)(8 + p->kind) << 10 | (uint32_t)(p->phys >> 32 & 0xffu), 0);
    W((uint32_t)p->phys, 0);
    W(p->pitch & 0x1ffffu, 1);
    if (p->step_x) {
        if (p->step_y) W(0, 1);                             /* LBM: only one plane scales down the screen */
        W(p5_ppf(p->step_x), 1);
        if (p->step_y) { W(p5_ppf(p->step_y), 1); W(P5_CONTEXT, 0); }
        for (int i = 0; i < 2; i++) { W(KERNEL_WORD, 1); W(KERNEL_WORD + KERNEL_WORDS, 1); }
    }
#undef W
    own[0] = 1;
    d[0] = CTL_VALID | CTL_WORDS(n) | p->format | (!p->step_x ? P5_UNITY : !p->step_y ? P5_ACROSS_ONLY : 0);
    return n;
}

static uint32_t p5_plane(uint32_t o, const struct p5_plane *p)
{
    uint32_t d[P5_MAX_WORDS];
    uint8_t own[P5_MAX_WORDS];
    uint32_t n = p5_words(p, d, own);
    for (uint32_t i = 1; i < n; i++) dl_wr(o + i, d[i]);
    dl_wr(o, d[0]);
    return o + n;
}

/* a plane shown as it is, its transparency in the pixels: grille, menu, pointer */
static uint32_t p5_overlay(uint32_t o, int kind, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                           uintptr_t phys, uint32_t pitch)
{
    struct p5_plane p = { kind, CTL_FORMAT(FMT_RGBA8888) | CTL_PIXEL_ORDER(ORDER_BGRA),
                          x, y, w, h, w, h, pitch, phys, 0, 0 };
    return p5_plane(o, &p);
}

/* black round the picture: without this the HVS shows nothing defined where no
   plane is */
static void p5_background(void)
{
    reg_wr(P5_CHANNEL + 0x08, 0);
    reg_wr(P5_CHANNEL + 0x0c, 0);
    reg_wr(P5_CHANNEL + 0x04, reg_rd(P5_CHANNEL + 0x04) | 1u << 8);
}
#endif
