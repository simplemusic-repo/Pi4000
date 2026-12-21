/* frf_hdgeom.h - Pi4000: the geometry of a plain hard disk image (no
 * partition table) from 1 GiB up. No kernel calls: tests/test_v146_hdgeom.c
 * runs it on the PC.
 *
 * bmhd.device makes such an image 1 surface of 32 blocks a track, as WinUAE
 * does. From 65536 cylinders on (1 GiB) Kickstart 3.1's file system keeps only
 * 16 bits of them: a 2 GB disk came out as 1 GB. More surfaces keep the number
 * down. But the size decides where the root block is, so a disk that was
 * formatted with the old numbers must go on getting them.
 * SPDX-License-Identifier: MIT
 */
#ifndef FRF_HDGEOM_H
#define FRF_HDGEOM_H
#include <stdint.h>

#define HDGEOM_SECS 32u
#define HDGEOM_4GIB 8388608u        /* blocks; Kickstart 3.1 cannot address more */

static inline uint32_t hdgeom_be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* an OFS/FFS root block? */
static inline int hdgeom_is_root(const uint8_t *b)
{
    uint32_t sum = 0;
    if (hdgeom_be32(b) != 2 || hdgeom_be32(b + 12) != 72 || hdgeom_be32(b + 508) != 1) return 0;
    for (int i = 0; i < 512; i += 4) sum += hdgeom_be32(b + i);
    return sum == 0;
}

/* The surfaces to report with 32 blocks a track, or 0: leave it all as it was.
 * rd(ctx, block, buf) reads one block, 0 = ok; reserved: usually 2. */
static inline uint32_t hdgeom_surfaces(uint32_t blocks, uint32_t reserved,
                                       int (*rd)(void *, uint32_t, uint8_t *), void *ctx)
{
    uint8_t b[512];
    if (blocks / HDGEOM_SECS <= 65535u || blocks > HDGEOM_4GIB) return 0;
    uint32_t surf = 2;
    while (blocks / (HDGEOM_SECS * surf) > 65535u) surf *= 2;
    uint32_t total = blocks / (HDGEOM_SECS * surf) * (HDGEOM_SECS * surf);

    int empty = 1;
    for (uint32_t i = 0; i < 16; i++) {          /* a partition table brings its own numbers */
        if (rd(ctx, i, b)) return 0;
        if (hdgeom_be32(b) == 0x5244534Bu) return 0;                    /* "RDSK" */
        if (i == 0) {
            if ((hdgeom_be32(b) & 0xffffff00u) == 0x444F5300u) empty = 0;   /* "DOS" */
            else for (int k = 0; k < 512; k++) if (b[k]) return 0;      /* something else */
        }
    }
    if (empty) return surf;                      /* not formatted yet */
    /* formatted: only if its root block is where these numbers put it */
    if (rd(ctx, (reserved + total - 1u) / 2u, b)) return 0;
    return hdgeom_is_root(b) ? surf : 0;
}
#endif
