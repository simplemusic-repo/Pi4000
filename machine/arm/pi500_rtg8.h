/* pi500_rtg8.h - 8-bit Picasso96 screens on the Pi 500.
 * The palette word of this chip's HVS is not known (docs/PI500.md), so core 3
 * turns the screen into 32 bit once a display frame, into the one of two
 * buffers the HVS is not reading. The kernel is big endian: a word
 * 0xAARRGGBB lies in memory as A,R,G,B, the RTG format A8R8G8B8.
 *
 * The card memory is mapped write-through for the 68k, which a Cortex-A76
 * reads like uncached memory: a byte at a time that took so long that the
 * pointer stuttered. `src` is therefore the kernel's cached view of it, and
 * the screen is thrown out of the cache before it is read (P5_RTG8_FRESH). Only
 * lines whose pixels or colours changed since this buffer was last filled are
 * converted: a checksum a line and buffer says so.
 * Also compiled by the test, without the rest of the kernel.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef PI500_RTG8_H
#define PI500_RTG8_H
#include <stdint.h>

#define P5_RTG8_LINES 2304u               /* 9 MB / (1024 wide): more lines than any screen fits */
struct p5_rtg8_buf { uint32_t w, h; uint64_t sum[P5_RTG8_LINES]; };

static inline uint32_t p5_rtg8_pitch(uint32_t w) { return (w * 4u + 31u) & ~31u; }
static inline int p5_rtg8_fits(uint32_t w, uint32_t h, uint32_t room)
{
    return w && h && h <= P5_RTG8_LINES && (uint64_t)p5_rtg8_pitch(w) * h <= room;
}
/* the whole picture in the card memory as the KERNEL knows it (vid_base), not as
   the page shared with the 68k says: what is read is thrown out of the cache
   first, which must never hit anything else (after Fox' patch, issue #80) */
static inline int p5_rtg8_inside(uint32_t w, uint32_t h, uint32_t bpr, uint32_t addr, uintptr_t base, uint64_t bytes)
{
    if (!base || base >= 0x40000000u || bytes > 0x40000000u - base || !w || !h || bpr < w || addr < base) return 0;
    return (uint64_t)(addr - base) + (uint64_t)(h - 1u) * bpr + w <= bytes;
}
/* the 256 colours; once more if the Amiga changed them meanwhile, but never
   waiting for it (after Fox' patch, issue #80) */
static inline void p5_rtg8_palette(uint32_t *pal, const volatile uint32_t *clut, const volatile uint32_t *seq)
{
    for (int go = 0; go < 2; go++) {
        uint32_t was = __atomic_load_n(seq, __ATOMIC_ACQUIRE);
        for (uint32_t i = 0; i < 256; i++) pal[i] = 0xff000000u | (clut[i] & 0xffffffu);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (*seq == was) break;
    }
}
static inline uint64_t p5_rtg8_mix(uint64_t s, uint64_t v)
{
    return ((s << 35 | s >> 29) ^ v) * 0x9E3779B97F4A7C15ull;
}
typedef uint64_t __attribute__((aligned(1), may_alias)) p5_u64u;
typedef uint32_t __attribute__((may_alias)) p5_u32;
typedef uint64_t __attribute__((may_alias)) p5_u64;
/* nothing to do in the kernel; the PC test is little endian */
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define P5_BE64(v) (v)
#define P5_BE32(v) (v)
#else
#define P5_BE64(v) __builtin_bswap64(v)
#define P5_BE32(v) __builtin_bswap32(v)
#endif

/* returns the number of lines converted */
static uint32_t p5_rtg8_convert(struct p5_rtg8_buf *b, uint8_t *dst, const uint8_t *src, uint32_t w, uint32_t h,
                                uint32_t bpr, const uint32_t *pal)
{
    uint32_t dp = p5_rtg8_pitch(w), n = 0;
    uint64_t seed = 1;
    for (uint32_t i = 0; i < 256; i++) seed = p5_rtg8_mix(seed, pal[i]);
    if (b->w != w || b->h != h) {
        for (uint32_t y = 0; y < P5_RTG8_LINES; y++) b->sum[y] = 0;
        b->w = w; b->h = h;
    }
    P5_RTG8_FRESH(src, bpr * (h - 1u) + w);
    for (uint32_t y = 0; y < h; y++, dst += dp, src += bpr) {
        uint64_t s = seed;
        uint32_t x = 0;
        for (; x + 8 <= w; x += 8) s = p5_rtg8_mix(s, *(const p5_u64u *)(src + x));
        for (; x < w; x++) s = p5_rtg8_mix(s, src[x]);
        s |= 1u;                                             /* 0: never filled */
        if (s == b->sum[y]) continue;
        b->sum[y] = s;
        n++;
        p5_u64 *d = (p5_u64 *)dst;
        for (x = 0; x + 8 <= w; x += 8, d += 4) {
            uint64_t v = P5_BE64(*(const p5_u64u *)(src + x));       /* the first pixel on top */
            d[0] = P5_BE64((uint64_t)pal[v >> 56] << 32 | pal[v >> 48 & 255]);
            d[1] = P5_BE64((uint64_t)pal[v >> 40 & 255] << 32 | pal[v >> 32 & 255]);
            d[2] = P5_BE64((uint64_t)pal[v >> 24 & 255] << 32 | pal[v >> 16 & 255]);
            d[3] = P5_BE64((uint64_t)pal[v >> 8 & 255] << 32 | pal[v & 255]);
        }
        p5_u32 *q = (p5_u32 *)d;
        for (; x < w; x++) *q++ = P5_BE32(pal[src[x]]);
    }
    return n;
}
#endif
