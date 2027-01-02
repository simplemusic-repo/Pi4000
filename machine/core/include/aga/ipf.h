/* Read-only CAPS encoder 1, fixed density, byte streams and zero-filled gaps.
 * Decode before taking the chipset lock. No file offsets survive insertion.
 * SPDX-License-Identifier: GPL-2.0-only */
#ifndef AGA_IPF_H
#define AGA_IPF_H
#include "chipset.h"

typedef struct {
    uint32_t bits[AGA_LIVE_TRACKS];
    uint8_t bytes[AGA_LIVE_TRACKS][AGA_LIVE_STRIDE];
} aga_ipf_t;

/* Takes ownership on success only. */
int aga_disk_mount_ipf(aga_t *a, int drive, aga_ipf_t *disk);

static inline uint32_t ipf_be(const uint8_t *p)
{
    return (uint32_t)p[0]<<24 | (uint32_t)p[1]<<16 | (uint32_t)p[2]<<8 | p[3];
}

static inline uint32_t ipf_crc(const uint8_t *p, uint32_t n, int header)
{
    uint32_t crc = ~0u;
    for (uint32_t i = 0; i < n; ++i) {
        if (!header || i < 8 || i >= 12) crc ^= p[i];
        for (int j = 0; j < 8; ++j)
            crc = (crc >> 1) ^ ((0u - (crc & 1u)) & 0xedb88320u);
    }
    return ~crc;
}

static inline int ipf_tag(const uint8_t *p, uint32_t id, uint32_t n)
{
    return ipf_be(p) == id && ipf_be(p+4) == n && ipf_be(p+8) == ipf_crc(p,n,1);
}

static inline void ipf_bit(uint8_t *out, uint32_t *pos, uint32_t len, unsigned bit)
{
    if (bit) out[*pos >> 3] |= 128u >> (*pos & 7);
    if (++*pos == len) *pos = 0;
}

static inline int ipf_track(aga_ipf_t *disk, unsigned t, const uint8_t *im,
                            const uint8_t *data, uint32_t size)
{
    uint32_t len = ipf_be(im+48), pos = ipf_be(im+36), blocks = ipf_be(im+52);
    uint8_t *out = disk->bytes[t];
    if (ipf_be(im+24) != 1 || ipf_be(im+56) || ipf_be(im+60)) return 0;
    if (ipf_be(im+20) == 1 && !blocks && !len && !size) return 1;
    if (ipf_be(im+20) != 2 || len < 1000 || len > AGA_LIVE_STRIDE*8u ||
        pos >= len || !blocks || blocks > size/32) return 0;
    disk->bits[t] = len;
    uint32_t total = 0, gaps = 0, prev = 0;
    for (unsigned i = 0; i < blocks; ++i) {
        const uint8_t *h = data + 32*i;
        uint32_t bits = ipf_be(h), gap = ipf_be(h+4), off = ipf_be(h+28);
        if (bits > len-total || gap > len-total-bits || off < blocks*32 ||
            ipf_be(h+16) != 1 || ipf_be(h+20) || ipf_be(h+24)) return 0;
        total += bits + gap;
        gaps += gap;
        while (off < size && data[off]) {
            unsigned cmd = data[off++], width = cmd >> 5, type = cmd & 31;
            if (!width || width > 4 || width > size-off || type < 1 || type > 3) return 0;
            uint32_t n = 0;
            while (width--) n = n*256 + data[off++];
            unsigned stride = type == 1 ? 8 : 16;
            if (!n || n > size-off || n > bits/stride) return 0;
            bits -= n*stride;
            while (n--) {
                unsigned v = data[off++];
                for (int k = 7; k >= 0; --k) {
                    unsigned b = (v >> k) & 1;
                    if (type != 1) ipf_bit(out,&pos,len,!(prev|b));
                    ipf_bit(out,&pos,len,b);
                    prev = b;
                }
            }
        }
        if (bits || off >= size) return 0;
        /* Join the two halves of the final gap at index if it falls
         * inside it, otherwise in the middle. Restore clock phase at
         * the join and mark the three-bit write splice. */
        if (gap && (i+1 != blocks || gap < 8)) return 0;
        unsigned join = pos && len-pos < gap ? len-pos : gap/2;
        unsigned phase = join + (join & 1);
        for (unsigned k = 0; k < gap; ++k) {
            unsigned clock = !((k ^ ((gap & 1) && k >= phase)) & 1);
            ipf_bit(out,&pos,len,(clock && !prev) ^ (k >= join && k < join+3));
            prev = 0;
        }
    }
    return total == len && gaps == ipf_be(im+44) && total-gaps == ipf_be(im+40);
}

/* This experimental reader accepts ordered, two-sided 84-cylinder images. */
static inline int ipf_decode(aga_ipf_t *disk, const uint8_t *p, uint32_t size)
{
    uint32_t off = 108 + 80*AGA_LIVE_TRACKS;
    if (size < off || !ipf_tag(p,0x43415053,12) || !ipf_tag(p+12,0x494e464f,96) ||
        ipf_be(p+24)!=1 || ipf_be(p+28)!=1 || ipf_be(p+32)!=1 ||
        ipf_be(p+48) || ipf_be(p+52)!=83 || ipf_be(p+56) || ipf_be(p+60)!=1) return 0;
    for (unsigned j = 0; j < sizeof *disk; ++j) ((uint8_t *)disk)[j] = 0;
    for (unsigned t = 0; t < AGA_LIVE_TRACKS; ++t) {
        const uint8_t *im = p + 108 + 80*t, *d = p + off;
        if (!ipf_tag(im,0x494d4745,80) || ipf_be(im+12)!=t/2 || ipf_be(im+16)!=t%2 ||
            ipf_be(im+64)!=t+1 || size-off < 28 || !ipf_tag(d,0x44415441,28) ||
            ipf_be(d+24)!=t+1) return 0;
        uint32_t n = ipf_be(d+12);
        off += 28;
        if (n > size-off || n > 65536 || ipf_be(d+16)!=8*n || ipf_crc(p+off,n,0)!=ipf_be(d+20) ||
            !ipf_track(disk,t,im,p+off,n)) return 0;
        off += n;
    }
    return off == size;
}
#endif
