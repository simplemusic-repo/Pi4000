/* Synthetic CAPS image and Paula DMA. No external disk or ROM needed.
 * SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "aga/ipf.h"

void aga_logf(aga_t *a, const char *fmt, ...) { (void)a; (void)fmt; }
void aga_intreq_set(aga_t *a, uint16_t bits) { (void)a; (void)bits; }
int aga_dma_enabled(const aga_t *a, uint16_t mask) { (void)a; (void)mask; return 1; }
extern int aga_disk_turbo;

static void be32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

static void tag(uint8_t *p, const char *id, unsigned size)
{
    memcpy(p,id,4);
    be32(p+4,size);
    be32(p+8,ipf_crc(p,size,1));
}

/* One track with a raw sync word, 64 MFM bytes and a gap. */
static uint8_t image[108 + 108*AGA_LIVE_TRACKS + 103];
static void make_image(void)
{
    tag(image,"CAPS",12);
    be32(image+24,1); be32(image+28,1); be32(image+32,1);
    be32(image+52,83); be32(image+60,1);
    tag(image+12,"INFO",96);
    uint8_t *d = image + 108 + 80*AGA_LIVE_TRACKS;
    for (unsigned t=0; t<AGA_LIVE_TRACKS; ++t) {
        uint8_t *im = image + 108 + 80*t;
        be32(im+12,t/2); be32(im+16,t%2);
        be32(im+20,t ? 1 : 2); be32(im+24,1);
        be32(im+64,t+1); be32(d+24,t+1);
        if (!t) {
            uint8_t *b = d+28;
            be32(im+28,132); be32(im+40,1040); be32(im+44,16);
            be32(im+48,1056); be32(im+52,1);
            be32(b,1040); be32(b+4,16); be32(b+8,130); be32(b+12,2);
            be32(b+16,1); be32(b+28,32);
            b[32]=0x21; b[33]=2; b[34]=0x44; b[35]=0x89;
            b[36]=0x22; b[37]=64;
            be32(d+12,103); be32(d+16,103*8); be32(d+20,ipf_crc(b,103,0));
        }
        tag(im,"IMGE",80);
        tag(d,"DATA",28);
        d += 28 + (t ? 0 : 103);
    }
    assert(d == image + sizeof image);
}

int main(void)
{
    make_image();
    aga_ipf_t *disk = malloc(sizeof *disk);
    assert(disk);
    assert(!ipf_decode(disk,image,sizeof image-1));
    image[108+80*AGA_LIVE_TRACKS+28+40] ^= 1;
    assert(!ipf_decode(disk,image,sizeof image));
    image[108+80*AGA_LIVE_TRACKS+28+40] ^= 1;
    be32(image+108+60,1); tag(image+108,"IMGE",80);
    assert(!ipf_decode(disk,image,sizeof image)); /* weak bits */
    be32(image+108+60,0); tag(image+108,"IMGE",80);
    assert(ipf_decode(disk,image,sizeof image));
    assert(disk->bits[0]==1056 && !disk->bits[1]);
    assert(ipf_be(disk->bytes[0])==0x44892aaau);

    static uint8_t chip[65536], adf[901120];
    aga_t *a = calloc(1,sizeof *a);
    assert(a);
    a->dsk = calloc(1,sizeof *a->dsk);
    assert(a->dsk);
    a->chip = chip; a->chipmask = sizeof chip-1;
    assert(!aga_disk_mount_ipf(a,0,disk) && aga_disk_wprot(a,0));
    for (int mode=0; mode<2; ++mode) {
        dsk_reset(a);
        aga_disk_cia_prb(a,0x77);
        a->dsk->drv[0].bitpos = 0;
        a->dsk->drv[0].bitcnt = 0;
        aga_disk_turbo = mode ? 64 : 1;
        memset(chip,0,sizeof chip);
        dsk_write(a,DSKLEN,0x8040); dsk_write(a,DSKLEN,0x8040);
        int lines = 0;
        while (a->dsk->dma_active && lines<40) { dsk_line_tick(a); ++lines; }
        assert(lines == (mode ? 1 : 32));
        assert(!memcmp(chip,disk->bytes[0],128));
    }
    assert(!aga_disk_swap(a,0,adf,sizeof adf,0));
    assert(!aga_disk_inserted(a,0));
    for (int i=0; i<8601; ++i) dsk_line_tick(a);
    assert(aga_disk_inserted(a,0) && !aga_disk_wprot(a,0));
    aga_disk_eject(a,0);
    dsk_destroy(a);
    free(a);
    puts("PASS: synthetic IPF, CRC, weak bits, turbo DMA and swap to ADF");
}
