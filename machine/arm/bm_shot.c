/* bm_shot.c — Pi4000: screenshots. The Print key (Druck) takes the picture
 * that is on HDMI - the Amiga's (AGA, each line twice, so it keeps its
 * shape) or Picasso96's - and core 2 writes it as a PNG to
 * amiga/scr/ShotNNN.png. The menu and messages are not in it.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include <string.h>
#include "bm_fat.h"
#include <support.h>
#include <tlsf.h>
#include "libdeflate.h"

extern void *tlsf;
extern int aga_shot_grab(uint8_t **rgb, int *w, int *h);    /* aga_hvs.c, core 2 */
extern void aga_osd_toast(const char *a, const char *b);
extern int bm_osd_lang_en(void);

static volatile int shot_req;
void bm_shot_request(void) { __atomic_store_n(&shot_req, 1, __ATOMIC_RELEASE); }

static void put32be(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

/* one PNG chunk: length, type, data, CRC (of type and data) */
static uint8_t *chunk(uint8_t *o, const char *type, const uint8_t *data, uint32_t n)
{
    put32be(o, n);
    memcpy(o + 4, type, 4);
    if (n) memcpy(o + 8, data, n);
    put32be(o + 8 + n, libdeflate_crc32(0, o + 4, 4 + n));
    return o + 12 + n;
}

void bm_shot_service(void)                 /* core 2 */
{
    if (!__atomic_exchange_n(&shot_req, 0, __ATOMIC_ACQ_REL)) return;
    uint8_t *rgb = 0;
    int w = 0, h = 0;
    if (aga_shot_grab(&rgb, &w, &h) || !rgb) { aga_osd_toast(bm_osd_lang_en() ? "Screenshot: no picture" : "Bildschirmfoto: kein Bild", 0); return; }
    /* filter byte 0 before each line */
    /* zlib stream of stored (uncompressed) deflate blocks: no compressor
       in the kernel, and the card has the room */
    uint32_t line = 1u + (uint32_t)w * 3u, raw_n = (uint32_t)h * line;
    uint32_t nblk = (raw_n + 65534u) / 65535u;
    uint32_t idat_n = 2u + raw_n + nblk * 5u + 4u;
    uint32_t total = 8u + 25u + 12u + idat_n + 12u;
    uint8_t *png = tlsf_malloc(tlsf, total);
    int ok = 0;
    char name[24] = "Shot000.png";
    if (png) {
        uint8_t *o = png;
        static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
        memcpy(o, sig, 8); o += 8;
        uint8_t ihdr[13];
        put32be(ihdr, (uint32_t)w); put32be(ihdr + 4, (uint32_t)h);
        ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;   /* 8 bit RGB */
        o = chunk(o, "IHDR", ihdr, 13);
        uint8_t *ch = o;
        put32be(o, idat_n); memcpy(o + 4, "IDAT", 4); o += 8;
        *o++ = 0x78; *o++ = 0x01;                          /* zlib header, no compression */
        uint32_t a = 1, b = 0, left = raw_n, pos = 0;       /* adler32 over the raw lines */
        while (left) {
            uint32_t n = left > 65535u ? 65535u : left;
            *o++ = left == n ? 1 : 0;                      /* BFINAL, stored */
            *o++ = (uint8_t)n; *o++ = (uint8_t)(n >> 8);
            *o++ = (uint8_t)~n; *o++ = (uint8_t)(~n >> 8);
            for (uint32_t i = 0; i < n; i++, pos++) {
                uint32_t y = pos / line, x = pos % line;
                uint8_t v = x ? rgb[y * (uint32_t)w * 3u + (x - 1)] : 0;    /* filter 0 */
                *o++ = v;
                a += v; if (a >= 65521u) a -= 65521u;
                b += a; if (b >= 65521u) b -= 65521u;
            }
            left -= n;
        }
        put32be(o, (b << 16) | a); o += 4;
        put32be(o, libdeflate_crc32(0, ch + 4, 4 + idat_n)); o += 4;
        o = chunk(o, "IEND", 0, 0);
        bm_file_t f, d;
        if (bm_fat_find("amiga/scr", &d)) bm_fat_create("amiga", "scr", 1, &d);
        for (int n = 1; n < 1000; n++) {
            name[4] = (char)('0' + n / 100); name[5] = (char)('0' + n / 10 % 10); name[6] = (char)('0' + n % 10);
            char p[48] = "amiga/scr/";
            memcpy(p + 10, name, 12);
            if (!bm_fat_find(p, &f)) continue;
            if (!bm_fat_create("amiga/scr", name, 0, &f) &&
                !bm_fat_write_at(&f, 0, png, (uint32_t)(o - png))) ok = 1;
            break;
        }
    }
    if (png) tlsf_free(tlsf, png);
    tlsf_free(tlsf, rgb);
    kprintf("[SHOT] %dx%d %s %s\n", w, h, name, ok ? "gespeichert" : "FEHLER");
    aga_osd_toast(bm_osd_lang_en() ? (ok ? "Screenshot: " : "Screenshot: error") : (ok ? "Bildschirmfoto: " : "Bildschirmfoto: Fehler"), ok ? name : 0);
}
