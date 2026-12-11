/* bm_splash.c — Pi4000: the user's own start picture.
 *
 * If amiga/splash/ (older cards: amiga/startbild/) on the data partition holds start.png / start.jpg
 * (or any other .png/.jpg/.jpeg), that picture is shown at boot instead of
 * the built-in Boing ball. It is scaled to fit the screen without
 * distortion, centred on black. Anything that goes wrong (no file, too big,
 * broken, not enough memory) leaves the built-in picture.
 *
 * Decoding: stb_image (Sean Barrett, public domain / MIT), ext/stb_image.h.
 * Called once from display_logo() (start_rpi64.c), after bm_cfg_boot()
 * has mounted the data partition and before anything is drawn.
 */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "bm_splash.h"

#ifdef BM_HOST_TEST
#include <stdio.h>
#include <stdlib.h>
#define kprintf printf
#define sp_malloc(n)        malloc(n)
#define sp_free(p)          free(p)
#define sp_realloc(p, n)    realloc((p), (n))
#define LE16(x)             ((uint16_t)(x))
#else
#include <support.h>
#include <tlsf.h>
#include "bm_fat.h"
extern int bm_sys_dir(void);
#define sp_malloc(n)        tlsf_malloc(tlsf, (n))
#define sp_free(p)          do { if (p) tlsf_free(tlsf, (p)); } while (0)
#define sp_realloc(p, n)    tlsf_realloc(tlsf, (p), (n))
#endif

/* ---- stb_image, PNG and JPEG only, no stdio, no floats ------------------ */
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_SIMD
#define STBI_NO_THREAD_LOCALS
#define STBI_NO_FAILURE_STRINGS
#define STBI_MAX_DIMENSIONS     8192
#define STBI_ASSERT(x)          ((void)0)
#define STBI_MALLOC(n)          sp_malloc(n)
#define STBI_FREE(p)            sp_free(p)
#define STBI_REALLOC(p, n)      sp_realloc((p), (n))
#include "ext/stb_image.h"

/* biggest picture we take: 16 megapixels (e.g. 4920x3264), file 16 MB */
#define SP_MAX_PIXELS   (16u * 1024u * 1024u)
#define SP_MAX_FILE     (16u * 1024u * 1024u)

static const uint8_t bayer4[16] = {
     0,  8,  2, 10,
    12,  4, 14,  6,
     3, 11,  1,  9,
    15,  7, 13,  5,
};

static inline uint16_t rgb565_dither(uint32_t r, uint32_t g, uint32_t b, uint32_t x, uint32_t y)
{
    /* r,g,b 0..255; ordered dither so gradients don't band in 16 bit */
    uint32_t d = bayer4[((y & 3) << 2) | (x & 3)];          /* 0..15 */
    r += d >> 1;            /* 0..7 : one step of 5 bits = 8   */
    g += d >> 2;            /* 0..3 : one step of 6 bits = 4   */
    b += d >> 1;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

/* Scale rgb (sw x sh, 3 bytes per pixel) into fb so that it fits, keeping
   its shape. par_n/par_d: the screen's pixel shape (1/1 = square). */
static void sp_blit(const uint8_t *rgb, uint32_t sw, uint32_t sh,
                    uint16_t *fb, uint32_t W, uint32_t H, uint32_t pitch,
                    uint64_t par_n, uint64_t par_d)
{
    uint32_t stride = pitch / 2u;

    /* the picture's width in screen pixels for a given height:
       dw = dh * sw/sh * par_n/par_d - par_n/par_d > 1 when the panel
       squeezes the signal (narrow pixels: more of them across), the same
       factor the built-in picture gets (start_rpi64.c, hfp). It was the
       other way round: on a 5:4 monitor fed 1080p the picture came out too
       tall (2026-12-08). */
    uint64_t dh = H;
    uint64_t dw = dh * sw * par_n / ((uint64_t)sh * par_d);
    if (dw > W) {
        dw = W;
        dh = dw * sh * par_d / ((uint64_t)sw * par_n);
        if (dh > H) dh = H;
    }
    if (!dw) dw = 1;
    if (!dh) dh = 1;
    uint32_t ox = (W - (uint32_t)dw) / 2u, oy = (H - (uint32_t)dh) / 2u;

    /* black around it */
    for (uint32_t y = 0; y < H; y++) {
        uint16_t *row = fb + (uint64_t)y * stride;
        for (uint32_t x = 0; x < W; x++) row[x] = 0;
    }

    int down_x = sw > dw, down_y = sh > dh;

    for (uint32_t y = 0; y < (uint32_t)dh; y++) {
        uint16_t *row = fb + (uint64_t)(oy + y) * stride + ox;
        /* source rows: [y0,y1) when shrinking, or y0 + fraction fy when growing */
        uint32_t y0, y1, fy = 0;
        if (down_y) {
            y0 = (uint32_t)((uint64_t)y * sh / dh);
            y1 = (uint32_t)((uint64_t)(y + 1) * sh / dh);
            if (y1 <= y0) y1 = y0 + 1;
        } else {
            /* centre-aligned, 8-bit fraction */
            int64_t p = (((int64_t)y * 2 + 1) * sh * 256) / ((int64_t)dh * 2) - 128;
            if (p < 0) p = 0;
            y0 = (uint32_t)(p >> 8); fy = (uint32_t)(p & 255);
            if (y0 >= sh - 1) { y0 = sh - 1; fy = 0; }
            y1 = y0 + 1 < sh ? y0 + 1 : y0;
        }
        for (uint32_t x = 0; x < (uint32_t)dw; x++) {
            uint32_t x0, x1, fx = 0;
            if (down_x) {
                x0 = (uint32_t)((uint64_t)x * sw / dw);
                x1 = (uint32_t)((uint64_t)(x + 1) * sw / dw);
                if (x1 <= x0) x1 = x0 + 1;
            } else {
                int64_t p = (((int64_t)x * 2 + 1) * sw * 256) / ((int64_t)dw * 2) - 128;
                if (p < 0) p = 0;
                x0 = (uint32_t)(p >> 8); fx = (uint32_t)(p & 255);
                if (x0 >= sw - 1) { x0 = sw - 1; fx = 0; }
                x1 = x0 + 1 < sw ? x0 + 1 : x0;
            }
            uint32_t r = 0, g = 0, b = 0;
            if (down_x || down_y) {
                /* average of the source block (a shrinking axis), or of the
                   one/two rows or columns along a growing axis */
                uint32_t ya = y0, yb = down_y ? y1 : y0 + 1;
                uint32_t xa = x0, xb = down_x ? x1 : x0 + 1;
                uint64_t sr = 0, sg = 0, sb = 0, n = 0;
                for (uint32_t yy = ya; yy < yb; yy++) {
                    const uint8_t *s = rgb + ((uint64_t)yy * sw + xa) * 3u;
                    for (uint32_t xx = xa; xx < xb; xx++, s += 3) {
                        sr += s[0]; sg += s[1]; sb += s[2]; n++;
                    }
                }
                r = (uint32_t)(sr / n); g = (uint32_t)(sg / n); b = (uint32_t)(sb / n);
            } else {
                /* bilinear when growing in both directions */
                const uint8_t *a = rgb + ((uint64_t)y0 * sw + x0) * 3u;
                const uint8_t *bq = rgb + ((uint64_t)y0 * sw + x1) * 3u;
                const uint8_t *c = rgb + ((uint64_t)y1 * sw + x0) * 3u;
                const uint8_t *d = rgb + ((uint64_t)y1 * sw + x1) * 3u;
                uint32_t w00 = (256 - fx) * (256 - fy), w10 = fx * (256 - fy);
                uint32_t w01 = (256 - fx) * fy,         w11 = fx * fy;
                r = (a[0] * w00 + bq[0] * w10 + c[0] * w01 + d[0] * w11 + 32768) >> 16;
                g = (a[1] * w00 + bq[1] * w10 + c[1] * w01 + d[1] * w11 + 32768) >> 16;
                b = (a[2] * w00 + bq[2] * w10 + c[2] * w01 + d[2] * w11 + 32768) >> 16;
            }
            row[x] = LE16(rgb565_dither(r, g, b, ox + x, oy + y));
        }
    }
}

int bm_splash_render(const uint8_t *file, uint32_t len,
                     uint16_t *fb, uint32_t W, uint32_t H, uint32_t pitch,
                     uint64_t par_n, uint64_t par_d)
{
    int w = 0, h = 0, comp = 0;
    if (!file || len < 8 || !fb || !W || !H || pitch < W * 2u) return -1;
    if (!par_n || !par_d) par_n = par_d = 1;
    if (!stbi_info_from_memory(file, (int)len, &w, &h, &comp)) {
        kprintf("[SPLASH] not a PNG/JPEG picture\n");
        return -2;
    }
    if (w <= 0 || h <= 0 || (uint64_t)w * (uint64_t)h > SP_MAX_PIXELS) {
        kprintf("[SPLASH] picture %dx%d too big (max %u pixels)\n", w, h, SP_MAX_PIXELS);
        return -3;
    }
#ifndef BM_HOST_TEST
    {   /* decoding needs about two copies of the picture at most */
        uint64_t need = (uint64_t)w * h * 7u + (1u << 20);
        uint64_t have = tlsf_get_free_size(tlsf);
        if (need > have) {
            kprintf("[SPLASH] %dx%d needs %u KB, only %u KB free\n",
                    w, h, (unsigned)(need >> 10), (unsigned)(have >> 10));
            return -4;
        }
    }
#endif
    int alpha = (comp == 2 || comp == 4);
    uint8_t *rgb = stbi_load_from_memory(file, (int)len, &w, &h, &comp, alpha ? 4 : 3);
    if (rgb && alpha) {
        /* transparent parts over black, packed down to 3 bytes per pixel */
        uint64_t n = (uint64_t)w * h;
        for (uint64_t i = 0; i < n; i++) {
            const uint8_t *s = rgb + i * 4u;
            uint8_t *d = rgb + i * 3u;
            uint32_t a = s[3];
            uint8_t r = (uint8_t)((s[0] * a + 127) / 255);
            uint8_t g = (uint8_t)((s[1] * a + 127) / 255);
            uint8_t b = (uint8_t)((s[2] * a + 127) / 255);
            d[0] = r; d[1] = g; d[2] = b;
        }
    }
    if (!rgb) {
        kprintf("[SPLASH] picture could not be decoded\n");
        return -5;
    }
    sp_blit(rgb, (uint32_t)w, (uint32_t)h, fb, W, H, pitch, par_n, par_d);
    stbi_image_free(rgb);
    kprintf("[SPLASH] own start picture %dx%d shown\n", w, h);
    return 0;
}

#ifndef BM_HOST_TEST
/* ---- finding the file ---------------------------------------------------- */

static int sp_lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

/* 2 = start.png/jpg/jpeg, 1 = another .png/.jpg/.jpeg, 0 = no picture */
static int sp_rank(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name) return 0;
    char ext[6]; int n = 0;
    for (const char *p = dot + 1; *p && n < 5; p++) ext[n++] = (char)sp_lower(*p);
    ext[n] = 0;
    if (dot[1 + n] != 0) return 0;
    if (strcmp(ext, "png") && strcmp(ext, "jpg") && strcmp(ext, "jpeg")) return 0;
    if (name[0] == '.') return 0;           /* ._start.png from macOS */
    static const char st[] = "start";
    if (dot - name == 5) {
        int same = 1;
        for (int i = 0; i < 5; i++) if (sp_lower(name[i]) != st[i]) same = 0;
        if (same) return 2;
    }
    return 1;
}

struct sp_find { bm_file_t best; int rank; };

static int sp_cb(const bm_file_t *f, void *ctx)
{
    struct sp_find *s = ctx;
    if (f->is_dir || f->size == 0) return 0;
    int r = sp_rank(f->name);
    if (r > s->rank) { s->best = *f; s->rank = r; }
    return 0;
}

int bm_splash_user(uint16_t *fb, uint32_t W, uint32_t H, uint32_t pitch,
                   uint64_t par_n, uint64_t par_d)
{
    extern int bm_osd_sd_ok(void);
    if (!bm_osd_sd_ok()) return -1;
    struct sp_find s;
    memset(&s, 0, sizeof s);
    const char *dir = "amiga/splash";                /* v1.28; the German name still works */
    bm_fat_list(dir, sp_cb, &s);
    if (!s.rank) { dir = "amiga/startbild"; bm_fat_list(dir, sp_cb, &s); }
    if (!s.rank) return -1;
    if (s.best.size > SP_MAX_FILE) {
        kprintf("[SPLASH] %s: file too big\n", s.best.name);
        return -3;
    }
    uint8_t *buf = sp_malloc(s.best.size);
    if (!buf) return -4;
    int rc = -5;
    if (bm_fat_read(&s.best, buf, s.best.size) == (int)s.best.size) {
        kprintf("[SPLASH] %s/%s\n", dir, s.best.name);
        rc = bm_splash_render(buf, s.best.size, fb, W, H, pitch, par_n, par_d);
    }
    sp_free(buf);
    return rc;
}

/* ---- the screen's physical size, remembered --------------------------------
   Right after power-on the monitor may not answer its EDID yet (the Dell
   P190S wakes up for seconds), and a restart finds it at once. Without it
   the picture comes out in the signal's shape: too tall on a 5:4 screen fed
   1080p. So the last size the monitor did tell (cm, EDID bytes 21/22) is
   kept in amiga/sys/monitor.txt ("38x30") and used when it stays silent. The
   file is written only when the size changes. */
static uint32_t scr_cm_w, scr_cm_h;

int bm_screen_cm(uint32_t *w, uint32_t *h)
{
    if (!scr_cm_w || !scr_cm_h) return -1;
    *w = scr_cm_w; *h = scr_cm_h;
    return 0;
}

int bm_screen_cm_boot(int edid_ok, uint32_t ew, uint32_t eh)
{
    extern int bm_osd_sd_ok(void);
    uint32_t fw = 0, fh = 0;
    bm_file_t f;
    int have_file = 0;
    char t[24];
    if (bm_osd_sd_ok() && bm_fat_find("amiga/sys/monitor.txt", &f) == 0) {
        have_file = 1;
        int n = bm_fat_read(&f, t, sizeof t - 1);
        if (n > 0) {
            t[n] = 0;
            const char *p = t;
            while (*p >= '0' && *p <= '9') fw = fw * 10 + (uint32_t)(*p++ - '0');
            if (*p == 'x' || *p == 'X') { p++; while (*p >= '0' && *p <= '9') fh = fh * 10 + (uint32_t)(*p++ - '0'); }
            if (fw > 255 || fh > 255) fw = fh = 0;
        }
    }
    if (edid_ok && ew && eh) {
        scr_cm_w = ew; scr_cm_h = eh;
        if (bm_osd_sd_ok() && (fw != ew || fh != eh)) {
            char *q = t;
            char d[4]; int k;
            uint32_t v = ew; k = 0; do { d[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k) *q++ = d[--k];
            *q++ = 'x';
            v = eh; k = 0; do { d[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k) *q++ = d[--k];
            *q++ = '\n';
            if (have_file || (bm_sys_dir(), bm_fat_create("amiga/sys", "monitor.txt", 0, &f)) == 0)
                if (bm_fat_rewrite(&f, t, (uint32_t)(q - t)) == 0)
                    kprintf("[SPLASH] Bildschirm %ux%u cm gemerkt (amiga/monitor.txt)\n", ew, eh);
        }
        return 0;
    }
    if (fw && fh) {
        scr_cm_w = fw; scr_cm_h = fh;
        kprintf("[SPLASH] kein EDID - Bildschirm %ux%u cm aus amiga/monitor.txt\n", fw, fh);
        return 0;
    }
    return -1;
}
#endif
