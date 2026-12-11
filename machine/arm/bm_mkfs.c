/* bm_mkfs.c — Pi4000: the data partition, made on the first start.
 *
 * The SD image holds only the boot partition (FAT32). On the first start the
 * kernel finds no second partition and
 *   1. adds it to the MBR: from behind the boot partition to the card's end
 *   2. formats it exFAT ("PI4000"), the way Windows / mkfs.exfat would
 *   3. copies the starter files from the boot partition's pi4000/daten tree
 *      (amiga/rom, amiga/config, ...) onto it
 *
 * SPDX-License-Identifier: MIT
 */
#include "bm_mkfs.h"
#include "bm_fat.h"
#include "bm_sd.h"
#include "bm_exfat_upcase.h"
#include <stddef.h>
#include <string.h>

#ifdef BM_FAT_HOST_TEST
#include <stdio.h>
#include <stdlib.h>
#define kprintf printf
#define mk_alloc(n) calloc(1, (n))
#define mk_free(p)  free(p)
#else
#include <support.h>
#include <tlsf.h>
extern void *tlsf;
#define mk_alloc(n) ({ void *_p = tlsf_malloc(tlsf, (n)); if (_p) memset(_p, 0, (n)); _p; })
#define mk_free(p)  tlsf_free(tlsf, (p))
#endif

static inline void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static inline void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); }
static inline uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static uint8_t zero_buf[64 * 512] __attribute__((aligned(8)));

static int zero_range(uint32_t lba, uint32_t n)
{
    while (n) {
        uint32_t k = n > 64 ? 64 : n;
        if (bm_sd_write(lba, k, zero_buf)) return -1;
        lba += k; n -= k;
    }
    return 0;
}

/* ---- exFAT ------------------------------------------------------------------ */

static uint32_t boot_sum(const uint8_t *sectors /* 11 x 512 */)
{
    uint32_t s = 0;
    for (uint32_t i = 0; i < 11u * 512u; i++) {
        if (i == 106 || i == 107 || i == 112) continue;     /* VolumeFlags, PercentInUse */
        s = ((s & 1) ? 0x80000000u : 0) + (s >> 1) + sectors[i];
    }
    return s;
}

int bm_mkfs_exfat(uint32_t start, uint32_t len, const char *label, uint32_t serial)
{
    /* cluster size as Windows picks it */
    uint32_t spc_shift = len <= 524288u ? 3 : len <= 67108864u ? 6 : 8;  /* 4K <=256M, 32K <=32G, 128K */
    uint32_t spc = 1u << spc_shift, cb = spc * 512u;
    uint32_t fat_off = 2048;                                /* 1 MB in, aligned */
    uint32_t cc = (len - fat_off) / spc;
    uint32_t fat_len = ((cc + 2) * 4u + 511u) / 512u;
    uint32_t heap = (fat_off + fat_len + spc - 1) / spc * spc;
    if (heap < 4096) heap = 4096;
    if (len <= heap + 16 * spc) return -1;
    cc = (len - heap) / spc;
    fat_len = ((cc + 2) * 4u + 511u) / 512u;                /* recount for the final size */
    uint32_t bmp_bytes = (cc + 7) / 8, bmp_cl = (bmp_bytes + cb - 1) / cb;
    uint32_t up_cl = (BM_EXFAT_UPCASE_LEN + cb - 1) / cb;
    uint32_t c_bmp = 2, c_up = c_bmp + bmp_cl, c_root = c_up + up_cl, used = bmp_cl + up_cl + 1;
    kprintf("[BM-MKFS] exFAT: %u MB, %u KB clusters, %u clusters\n", len / 2048u, cb / 1024u, cc);

    /* boot region: main and backup */
    uint8_t *b = mk_alloc(12 * 512);
    if (!b) return -2;
    uint8_t *bs = b;
    bs[0] = 0xeb; bs[1] = 0x76; bs[2] = 0x90;
    memcpy(bs + 3, "EXFAT   ", 8);
    put64(bs + 64, start);
    put64(bs + 72, len);
    put32(bs + 80, fat_off);
    put32(bs + 84, fat_len);
    put32(bs + 88, heap);
    put32(bs + 92, cc);
    put32(bs + 96, c_root);
    put32(bs + 100, serial);
    put16(bs + 104, 0x0100);
    put16(bs + 106, 0);
    bs[108] = 9; bs[109] = (uint8_t)spc_shift; bs[110] = 1; bs[111] = 0x80; bs[112] = 0;
    for (int i = 120; i < 510; i++) bs[i] = 0xf4;          /* boot code: hlt */
    bs[510] = 0x55; bs[511] = 0xaa;
    for (int k = 1; k <= 8; k++) { b[k * 512 + 510] = 0x55; b[k * 512 + 511] = 0xaa; }   /* extended boot sectors */
    uint32_t sum = boot_sum(b);
    for (int i = 0; i < 128; i++) put32(b + 11 * 512 + i * 4, sum);
    int rc = 0;
    if (bm_sd_write(start, 12, b) || bm_sd_write(start + 12, 12, b)) rc = -3;
    mk_free(b);
    if (rc) return rc;

    /* FAT: media, end; bitmap, up-case table and root chained */
    uint8_t *s = mk_alloc(512);
    if (!s) return -2;
    for (uint32_t sec = 0; sec < fat_len; sec++) {
        memset(s, 0, 512);
        for (uint32_t e = 0; e < 128; e++) {
            uint32_t c = sec * 128 + e, v = 0;
            if (c == 0) v = 0xfffffff8u;
            else if (c == 1) v = 0xffffffffu;
            else if (c >= c_bmp && c < c_up) v = c + 1 < c_up ? c + 1 : 0xffffffffu;
            else if (c >= c_up && c < c_root) v = c + 1 < c_root ? c + 1 : 0xffffffffu;
            else if (c == c_root) v = 0xffffffffu;
            else if (c >= 2 + used) { if (e == 0) break; else continue; }
            put32(s + e * 4, v);
        }
        /* the FAT entries of free clusters mean nothing in exFAT (the bitmap
           says what is free): only the sectors with our chains are written */
        if (sec * 128 >= 2 + used) break;
        if (bm_sd_write(start + fat_off + sec, 1, s)) { rc = -5; break; }
    }
    /* the bitmap: the first `used` clusters taken */
    for (uint32_t sec = 0; !rc && sec < bmp_cl * spc; sec++) {
        memset(s, 0, 512);
        for (uint32_t bit = sec * 4096u; bit < sec * 4096u + 4096u && bit < used; bit++) s[(bit / 8) % 512] |= (uint8_t)(1u << (bit % 8));
        if (bm_sd_write(start + heap + (c_bmp - 2) * spc + sec, 1, s)) rc = -6;
    }
    /* the up-case table */
    for (uint32_t sec = 0; !rc && sec < up_cl * spc; sec++) {
        memset(s, 0, 512);
        uint32_t o = sec * 512u;
        if (o < BM_EXFAT_UPCASE_LEN) memcpy(s, bm_exfat_upcase + o, BM_EXFAT_UPCASE_LEN - o < 512u ? BM_EXFAT_UPCASE_LEN - o : 512u);
        if (bm_sd_write(start + heap + (c_up - 2) * spc + sec, 1, s)) rc = -7;
    }
    /* the root: label, bitmap, up-case table */
    if (!rc) {
        memset(s, 0, 512);
        uint8_t *e = s;
        e[0] = 0x83;
        int n = 0;
        for (; label[n] && n < 11; n++) put16(e + 2 + 2 * n, (uint8_t)label[n]);
        e[1] = (uint8_t)n;
        e = s + 32;
        e[0] = 0x81; put32(e + 20, c_bmp); put64(e + 24, bmp_bytes);
        e = s + 64;
        e[0] = 0x82; put32(e + 4, BM_EXFAT_UPCASE_SUM); put32(e + 20, c_up); put64(e + 24, BM_EXFAT_UPCASE_LEN);
        uint32_t rl = start + heap + (c_root - 2) * spc;
        if (bm_sd_write(rl, 1, s) || zero_range(rl + 1, spc - 1)) rc = -8;
    }
    mk_free(s);
    return rc;
}

/* ---- the MBR --------------------------------------------------------------- */

/* partition 2 behind partition 1, to the card's end (at most 2 TB) */
static int add_partition(uint32_t card, uint32_t *start, uint32_t *len)
{
    uint8_t *m = mk_alloc(512);
    if (!m) return -2;
    int rc = 0;
    if (bm_sd_read(0, 1, m) || m[510] != 0x55 || m[511] != 0xaa) rc = -1;
    uint8_t *p1 = m + 446, *p2 = m + 462;
    if (!rc && (p1[4] == 0 || p2[4] != 0)) rc = -9;          /* no boot partition / slot 2 taken */
    if (!rc) {
        uint32_t end = le32(p1 + 8) + le32(p1 + 12);
        uint32_t s = (end + 8191u) / 8192u * 8192u;            /* 4 MB aligned */
        if (card <= s + 65536u) rc = -10;                      /* less than 32 MB left */
        else {
            *start = s; *len = card - s;
            memset(p2, 0, 16);
            p2[1] = 0xfe; p2[2] = 0xff; p2[3] = 0xff;           /* CHS: beyond reach, use LBA */
            p2[4] = 0x07;                                       /* exFAT / NTFS */
            p2[5] = 0xfe; p2[6] = 0xff; p2[7] = 0xff;
            put32(p2 + 8, s); put32(p2 + 12, card - s);
            if (bm_sd_write(0, 1, m)) rc = -11;
        }
    }
    mk_free(m);
    return rc;
}

/* ---- copying the starter files ------------------------------------------------ */

#define CP_MAX 256
struct cp_ent { char path[160]; uint32_t size; uint8_t dir; };
static struct cp_ent *cp;
static int ncp;
static char cp_base[160];

static int cp_cb(const bm_file_t *f, void *v)
{
    (void)v;
    if (ncp >= CP_MAX) return 1;
    struct cp_ent *e = &cp[ncp];
    size_t bl = strlen(cp_base), nl = strlen(f->name);
    if (bl + nl + 2 > sizeof e->path) return 0;
    memcpy(e->path, cp_base, bl);
    e->path[bl] = '/';
    memcpy(e->path + bl + 1, f->name, nl + 1);
    e->size = f->is_dir ? 0 : (uint32_t)f->size;
    e->dir = f->is_dir;
    ncp++;
    return 0;
}

#define SEED "pi4000/daten"

/* v0.91: the box at the top of the start picture (start_rpi64.c) */
extern void frf_boot_task(const char *text, unsigned pct) __attribute__((weak));
static void prog(const char *t, unsigned pct) { if (frf_boot_task) frf_boot_task(t, pct); }
extern int bm_osd_lang_en(void);
#define LT(en, de) (bm_osd_lang_en() ? (en) : (de))

static int copy_seed(void)
{
    cp = mk_alloc(CP_MAX * sizeof *cp);
    if (!cp) return -2;
    ncp = 0;
    /* everything below pi4000/daten on the boot partition, breadth first */
    if (bm_fat_mount(1)) { mk_free(cp); return -1; }
    strcpy(cp_base, SEED);
    bm_fat_list(SEED, cp_cb, NULL);
    for (int i = 0; i < ncp; i++)
        if (cp[i].dir) { strcpy(cp_base, cp[i].path); bm_fat_list(cp[i].path, cp_cb, NULL); }
    uint32_t big = 0;
    for (int i = 0; i < ncp; i++) if (cp[i].size > big) big = cp[i].size;
    uint64_t all = 0, done = 0;
    for (int i = 0; i < ncp; i++) all += cp[i].size;
    uint8_t *buf = big ? mk_alloc(big) : NULL;
    if (big && !buf) { mk_free(cp); return -2; }
    int rc = 0, files = 0;
    size_t sl = strlen(SEED) + 1;
    for (int i = 0; i < ncp; i++) {
        const char *rel = cp[i].path + sl;              /* amiga/rom/aros-rom.bin */
        char dir[160], name[100];
        strcpy(dir, rel);
        char *q = strrchr(dir, '/');
        strncpy(name, q ? q + 1 : dir, sizeof name - 1);
        name[sizeof name - 1] = 0;
        if (q) *q = 0; else dir[0] = 0;
        bm_file_t f;
        if (cp[i].dir) {
            if (bm_fat_mount(2) || bm_fat_create(dir, name, 1, &f)) rc = -3;
            continue;
        }
        {   char t[72];
            strcpy(t, LT("Pi4000 first start: copying ", "Pi4000 erster Start: kopiere "));
            size_t l = strlen(t), nl = strlen(name);
            if (nl > sizeof t - 1 - l) nl = sizeof t - 1 - l;
            memcpy(t + l, name, nl); t[l + nl] = 0;
            prog(t, 20u + (unsigned)(all ? 78u * done / all : 0u));
        }
        done += cp[i].size;
        if (bm_fat_mount(1) || bm_fat_find(cp[i].path, &f) || bm_fat_read(&f, buf, cp[i].size) != (int)cp[i].size) { rc = -4; continue; }
        if (bm_fat_mount(2) || bm_fat_create(dir, name, 0, &f) ||
            (cp[i].size && bm_fat_write_at(&f, 0, buf, cp[i].size))) { rc = -5; continue; }
        files++;
    }
    kprintf("[BM-MKFS] %d starter file(s) copied%s\n", files, rc ? " (with errors)" : "");
    if (buf) mk_free(buf);
    mk_free(cp);
    return rc;
}

int bm_mkfs_first_start(void)
{
    uint32_t card = bm_sd_sectors(), start = 0, len = 0;
    prog(LT("Pi4000 first start: checking the SD card", "Pi4000 erster Start: pruefe die SD-Karte"), 1);
    if (!card) { kprintf("[BM-MKFS] card size unknown\n"); return -1; }
    /* the card must really be that big: its last sector reads */
    uint8_t *t = mk_alloc(512);
    if (!t) return -2;
    int ok = bm_sd_read(card - 1, 1, t) == 0;
    mk_free(t);
    if (!ok) { kprintf("[BM-MKFS] last sector %u unreadable\n", card - 1); return -1; }
    prog(LT("Pi4000 first start: making the data partition PI4000", "Pi4000 erster Start: lege die Datenpartition PI4000 an"), 5);
    int rc = add_partition(card, &start, &len);
    if (rc) { kprintf("[BM-MKFS] no room for the data partition (%d)\n", rc); return rc; }
    uint64_t cnt;
#ifdef BM_FAT_HOST_TEST
    cnt = 0x12345678;
#else
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(cnt));
#endif
    prog(LT("Pi4000 first start: formatting PI4000 (exFAT)", "Pi4000 erster Start: formatiere PI4000 (exFAT)"), 10);
    rc = bm_mkfs_exfat(start, len, "PI4000", (uint32_t)(cnt ^ (cnt >> 32)));
    if (rc) { kprintf("[BM-MKFS] formatting failed (%d)\n", rc); return rc; }
    bm_fat_invalidate();
    if (bm_fat_mount(2)) { kprintf("[BM-MKFS] new partition does not mount\n"); return -12; }
    prog(LT("Pi4000 first start: copying the starter files", "Pi4000 erster Start: kopiere die Startdateien"), 20);
    copy_seed();
    rc = bm_fat_mount(2);
    prog(rc ? LT("Pi4000 first start: ERROR making the data partition", "Pi4000 erster Start: FEHLER beim Anlegen der Datenpartition") : LT("Pi4000 first start: done - the Amiga starts", "Pi4000 erster Start: fertig - der Amiga startet"), 100);
    return rc;
}
