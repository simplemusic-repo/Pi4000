/* The Pi 500's 8-bit Picasso96 screens (machine/arm/pi500_rtg8.h): the 32-bit
 * picture has the right colours, only changed lines are converted again, and
 * nothing is written beside the picture. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
static unsigned fresh;
static const uint8_t *fresh_at; static uint32_t fresh_n;
#define P5_RTG8_FRESH(a, n) (fresh++, fresh_at = (a), fresh_n = (n))
#include "pi500_rtg8.h"

#define ROOM 0x900000u
static uint8_t *src, *dst;
static volatile uint32_t clut[256], seq;
static uint32_t pal[256];
static struct p5_rtg8_buf done;
static int bad;
#define CHECK(x) do { if (!(x)) { printf("%ux%u: line %d: %s\n", w, h, __LINE__, #x); bad = 1; return; } } while (0)

static int right(uint32_t w, uint32_t h, uint32_t bpr, uint32_t off)
{
    uint32_t p = p5_rtg8_pitch(w);
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            uint32_t c = clut[src[off + y * bpr + x]];
            const uint8_t *d = dst + y * p + 4 * x;                 /* bytes A,R,G,B */
            if (d[0] != 255 || d[1] != (uint8_t)(c >> 16) || d[2] != (uint8_t)(c >> 8) || d[3] != (uint8_t)c) return 0;
        }
        for (uint32_t k = w * 4; k < p; k++) if (dst[y * p + k] != 0xEE) return 0;
    }
    for (uint32_t k = 0; k < 64; k++) if (dst[p * h + k] != 0xEE) return 0;
    return 1;
}

static void screen(uint32_t w, uint32_t h, uint32_t bpr, uint32_t off)
{
#define CONVERT() (p5_rtg8_palette(pal, clut, &seq), p5_rtg8_convert(&done, dst, src + off, w, h, bpr, pal))
    for (uint32_t i = 0; i < 4u << 20; i++) src[i] = (uint8_t)(i * 7u + (i >> 9));
    for (uint32_t i = 0; i < 256; i++) clut[i] = 0x55000000u | i << 16 | (255u - i) << 8 | (i ^ 0x5au);
    memset(dst, 0xEE, ROOM + 64);
    fresh = 0;
    CHECK(p5_rtg8_fits(w, h, ROOM));
    CHECK(CONVERT() == h && right(w, h, bpr, off));
    CHECK(fresh == 1 && fresh_at == src + off && fresh_n == bpr * (h - 1) + w);
    CHECK(CONVERT() == 0);                                          /* nothing changed */
    src[off] ^= 0x80; src[off + (h - 1) * bpr + w - 1] ^= 1;        /* the first and the last pixel */
    CHECK(CONVERT() == 2 && right(w, h, bpr, off));
    for (uint32_t x = 0; x < w; x++) { src[off + 5 * bpr + x] ^= 0x11; CHECK(CONVERT() == 1); }
    CHECK(right(w, h, bpr, off));
    if (bpr > w) { src[off + w] ^= 1; CHECK(CONVERT() == 0); }      /* beside the picture */
    clut[3] ^= 0x10;                                                /* one colour: every line may use it */
    CHECK(CONVERT() == h && right(w, h, bpr, off));
}

int main(void)
{
    src = malloc((4u << 20) + 4096); dst = malloc(ROOM + 64);
    screen(320, 200, 320, 0);
    screen(640, 480, 640, 0);
    screen(321, 33, 350, 3);                                        /* odd sizes and places */
    screen(1366, 768, 1366, 1);
    screen(1920, 1080, 2048, 0);
    screen(1920, 1200, 1920, 0);                                    /* the largest uaegfx offers */
    if (p5_rtg8_fits(4095, 4095, ROOM) || p5_rtg8_fits(16, 4000, ROOM) || p5_rtg8_fits(0, 5, ROOM)) { puts("fits"); bad = 1; }
    /* only inside the kernel's card memory: to its last byte, not one further */
#define BASE 0x38e00000u
#define MB16 (16u << 20)
    if (!p5_rtg8_inside(640, 480, 640, BASE, BASE, 640 * 480) || !p5_rtg8_inside(1920, 1200, 2048, BASE + 5, BASE, MB16) ||
        p5_rtg8_inside(640, 480, 640, BASE + 1, BASE, 640 * 480) || p5_rtg8_inside(640, 480, 640, BASE - 1, BASE, MB16) ||
        p5_rtg8_inside(640, 480, 639, BASE, BASE, MB16) || p5_rtg8_inside(640, 480, 0xffffffffu, BASE, BASE, MB16) ||
        p5_rtg8_inside(640, 480, 640, 0xfffff000u, BASE, MB16) || p5_rtg8_inside(640, 480, 640, 0, 0, MB16) ||
        p5_rtg8_inside(640, 480, 640, BASE, BASE, 0x40000000u) || p5_rtg8_inside(640, 0, 640, BASE, BASE, MB16)) { puts("inside"); bad = 1; }
    puts(bad ? "FAILED" : "PASS");
    return bad;
}
