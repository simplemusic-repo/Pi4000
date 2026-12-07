/* bm_fat.c — BM-Amiga: small FAT32 reader/rewriter (see bm_fat.h).
 *
 * All on-disk fields are little-endian and are read byte by byte, so this
 * works the same on the big-endian Emu68 kernel and in host tests.
 *
 * SPDX-License-Identifier: MIT
 */
#include "bm_fat.h"
#include "bm_sd.h"
#include <stddef.h>
#include <string.h>

#ifdef BM_FAT_HOST_TEST
#include <stdio.h>
#define kprintf printf
#else
#include <support.h>
#endif

static uint32_t f_part, f_fat, f_fatsz, f_nfats, f_spc, f_data, f_root, f_nclus;
static int      f_ok;

static uint8_t  sec[512] __attribute__((aligned(8)));
static uint32_t sec_lba = 0xffffffffu;
static int      sec_dirty;

static inline uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static inline uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static int flush(void)
{
    if (sec_dirty) {
        if (bm_sd_write(sec_lba, 1, sec)) return -1;
        sec_dirty = 0;
    }
    return 0;
}

static uint8_t *load(uint32_t lba)
{
    if (lba == sec_lba) return sec;
    if (flush()) return NULL;
    if (bm_sd_read(lba, 1, sec)) { sec_lba = 0xffffffffu; return NULL; }
    sec_lba = lba;
    return sec;
}

static void fat_invalidate_nl(void) { sec_lba = 0xffffffffu; sec_dirty = 0; }

static uint32_t clus_lba(uint32_t c) { return f_data + (c - 2) * f_spc; }

static uint32_t fat_get(uint32_t c)
{
    uint8_t *s = load(f_fat + c / 128u);
    return s ? (le32(s + (c % 128u) * 4u) & 0x0fffffffu) : 0x0fffffffu;
}

static int fat_set(uint32_t c, uint32_t v)
{
    for (uint32_t n = 0; n < f_nfats; n++) {
        uint8_t *s = load(f_fat + n * f_fatsz + c / 128u);
        if (!s) return -1;
        uint8_t *p = s + (c % 128u) * 4u;
        put32(p, (le32(p) & 0xf0000000u) | (v & 0x0fffffffu));
        sec_dirty = 1;
    }
    return 0;
}

static int is_eoc(uint32_t c) { return c < 2 || c >= 0x0ffffff8u; }

static int fat_mount_nl(int nth)
{
    f_ok = 0;
    sec_lba = 0xffffffffu;
    sec_dirty = 0;
    uint8_t *s = load(0);
    if (!s || s[510] != 0x55 || s[511] != 0xaa) return -1;
    int seen = 0;
    uint32_t lba = 0;
    for (int i = 0; i < 4; i++) {
        const uint8_t *e = s + 446 + i * 16;
        if (e[4] == 0x0b || e[4] == 0x0c) {
            if (++seen == nth) { lba = le32(e + 8); break; }
        }
    }
    if (!lba) return -2;
    s = load(lba);
    if (!s || le16(s + 11) != 512 || s[510] != 0x55) return -3;
    f_part  = lba;
    f_spc   = s[13];
    f_fat   = lba + le16(s + 14);
    f_nfats = s[16];
    f_fatsz = le16(s + 22) ? le16(s + 22) : le32(s + 36);
    f_root  = le32(s + 44);
    uint32_t total = le16(s + 19) ? le16(s + 19) : le32(s + 32);
    f_data  = f_fat + f_nfats * f_fatsz;
    if (!f_spc || !f_fatsz || le16(s + 22)) return -4;     /* FAT32 only */
    f_nclus = (total - (f_data - lba)) / f_spc + 2;
    f_ok = 1;
    kprintf("[BM-FAT] partition %d at LBA %u, %u sectors/cluster\n", nth, lba, f_spc);
    return 0;
}

/* ---- directory walking -------------------------------------------------- */

typedef int (*walk_fn)(const bm_file_t *f, void *ctx);

static int walk(uint32_t dclus, walk_fn cb, void *ctx)
{
    char lfn[96];
    int  lfn_ok = 0, count = 0;
    lfn[0] = 0;
    for (uint32_t c = dclus ? dclus : f_root; !is_eoc(c); c = fat_get(c)) {
        for (uint32_t si = 0; si < f_spc; si++) {
            uint32_t lba = clus_lba(c) + si;
            for (int off = 0; off < 512; off += 32) {
                uint8_t *s = load(lba);
                if (!s) return -1;
                uint8_t *d = s + off;
                if (d[0] == 0) return count;
                if (d[0] == 0xe5) { lfn_ok = 0; continue; }
                if (d[11] == 0x0f) {                       /* long name piece */
                    int ord = (d[0] & 0x1f) - 1;
                    if (d[0] & 0x40) { memset(lfn, 0, sizeof lfn); lfn_ok = 1; }
                    static const uint8_t pos[13] = {1,3,5,7,9,14,16,18,20,22,24,28,30};
                    for (int k = 0; k < 13; k++) {
                        int i = ord * 13 + k;
                        uint16_t ch = le16(d + pos[k]);
                        if (i < (int)sizeof lfn - 1 && ch && ch != 0xffff)
                            lfn[i] = ch < 128 ? (char)ch : '_';
                    }
                    continue;
                }
                if (d[11] & 0x08) { lfn_ok = 0; continue; }   /* volume label */
                bm_file_t f;
                memset(&f, 0, sizeof f);
                if (lfn_ok && lfn[0]) {
                    strncpy(f.name, lfn, sizeof f.name - 1);
                } else {
                    int n = 0;
                    for (int k = 0; k < 8 && d[k] != ' '; k++)
                        f.name[n++] = (char)((d[12] & 0x08) && d[k] >= 'A' && d[k] <= 'Z' ? d[k] + 32 : d[k]);
                    if (d[8] != ' ') {
                        f.name[n++] = '.';
                        for (int k = 8; k < 11 && d[k] != ' '; k++)
                            f.name[n++] = (char)((d[12] & 0x10) && d[k] >= 'A' && d[k] <= 'Z' ? d[k] + 32 : d[k]);
                    }
                }
                lfn_ok = 0;
                f.clus = (uint32_t)le16(d + 20) << 16 | le16(d + 26);
                f.size = le32(d + 28);
                f.is_dir = (d[11] & 0x10) != 0;
                f.dirent_lba = lba;
                f.dirent_off = (uint16_t)off;
                if (f.name[0] == '.') continue;
                count++;
                if (cb(&f, ctx)) return count;
            }
        }
    }
    return count;
}

static int ieq(const char *a, const char *b, int n)
{
    for (int i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
        if (!x) return 1;
    }
    return 1;
}

struct find_ctx { const char *name; int len; bm_file_t *out; int hit; };
static int find_cb(const bm_file_t *f, void *v)
{
    struct find_ctx *c = v;
    if ((int)strlen(f->name) == c->len && ieq(f->name, c->name, c->len)) {
        *c->out = *f;
        c->hit = 1;
        return 1;
    }
    return 0;
}

static int fat_find_nl(const char *path, bm_file_t *out)
{
    if (!f_ok) return -1;
    bm_file_t cur;
    memset(&cur, 0, sizeof cur);
    cur.is_dir = 1;
    cur.clus = 0;
    while (*path == '/') path++;
    if (!*path) { *out = cur; return 0; }
    while (*path) {
        const char *e = path;
        while (*e && *e != '/') e++;
        if (!cur.is_dir) return -2;
        struct find_ctx c = { path, (int)(e - path), &cur, 0 };
        if (walk(cur.clus, find_cb, &c) < 0 || !c.hit) return -3;
        path = *e ? e + 1 : e;
    }
    *out = cur;
    return 0;
}

static int fat_list_nl(const char *dir, int (*cb)(const bm_file_t *f, void *ctx), void *ctx)
{
    bm_file_t d;
    if (fat_find_nl(dir, &d) || !d.is_dir) return -1;
    return walk(d.clus, cb, ctx);
}

static int fat_read_nl(const bm_file_t *f, void *buf, uint32_t max)
{
    if (!f_ok) return -1;
    uint32_t want = f->size < max ? f->size : max, got = 0;
    uint32_t cbytes = f_spc * 512u;
    uint8_t *out = buf;
    if (flush()) return -1;
    for (uint32_t c = f->clus; got < want && !is_eoc(c); c = fat_get(c)) {
        uint32_t n = want - got;
        if (n >= cbytes) {
            if (bm_sd_read(clus_lba(c), f_spc, out + got)) return -2;
            got += cbytes;
        } else {
            uint32_t secs = (n + 511u) / 512u;
            for (uint32_t i = 0; i < secs; i++) {
                uint8_t *s = load(clus_lba(c) + i);
                if (!s) return -3;
                uint32_t k = want - got < 512u ? want - got : 512u;
                memcpy(out + got, s, k);
                got += k;
            }
        }
    }
    return (int)got;
}

static int fat_runs_nl(const bm_file_t *f, uint32_t *start, uint32_t *count, int max)
{
    if (!f_ok || !f->clus) return -1;
    int n = 0;
    uint32_t need = (f->size + 511u) / 512u, have = 0, prev_end = 0;
    for (uint32_t c = f->clus; have < need && !is_eoc(c); c = fat_get(c)) {
        uint32_t lba = clus_lba(c), k = f_spc;
        if (!start) {                               /* counting only */
            if (!n || lba != prev_end) n++;
            prev_end = lba + k;
        } else if (n && start[n - 1] + count[n - 1] == lba) count[n - 1] += k;
        else {
            if (n == max) return -2;
            start[n] = lba; count[n] = k; n++;
        }
        have += k;
    }
    if (have < need) return -3;                     /* chain shorter than the file */
    if (start) count[n - 1] -= have - need;         /* the file ends inside its last cluster */
    return n;
}

static uint32_t alloc_cluster(uint32_t hint)
{
    for (uint32_t i = 0; i < f_nclus - 2; i++) {
        uint32_t c = 2 + (hint - 2 + i) % (f_nclus - 2);
        if (fat_get(c) == 0) {
            if (fat_set(c, 0x0fffffffu)) return 0;
            return c;
        }
    }
    return 0;
}

static int fat_rewrite_nl(bm_file_t *f, const void *data, uint32_t len)
{
    if (!f_ok || f->is_dir) return -1;
    uint32_t cbytes = f_spc * 512u;
    uint32_t need = (len + cbytes - 1) / cbytes;
    const uint8_t *in = data;

    /* walk / extend the chain while writing */
    uint32_t c = f->clus, prev = 0;
    if (need && (c < 2 || is_eoc(c))) {
        c = alloc_cluster(f_root + 1);
        if (!c) return -2;
        f->clus = c;
    }
    for (uint32_t i = 0; i < need; i++) {
        uint32_t off = i * cbytes;
        for (uint32_t s = 0; s < f_spc; s++) {
            uint32_t o = off + s * 512u;
            uint8_t *b = load(clus_lba(c) + s);
            if (!b) return -3;
            memset(b, 0, 512);
            if (o < len) memcpy(b, in + o, len - o < 512u ? len - o : 512u);
            sec_dirty = 1;
        }
        prev = c;
        if (i + 1 < need) {
            uint32_t nx = fat_get(c);
            if (is_eoc(nx)) {
                nx = alloc_cluster(c + 1);
                if (!nx || fat_set(c, nx)) return -4;
            }
            c = nx;
        }
    }
    /* cut off what is no longer needed */
    uint32_t tail = need ? fat_get(prev) : f->clus;
    if (need) fat_set(prev, 0x0fffffffu);
    else f->clus = 0;
    while (!is_eoc(tail)) {
        uint32_t nx = fat_get(tail);
        fat_set(tail, 0);
        tail = nx;
    }
    /* directory entry */
    uint8_t *d = load(f->dirent_lba);
    if (!d) return -5;
    d += f->dirent_off;
    put16(d + 20, (uint16_t)(f->clus >> 16));
    put16(d + 26, (uint16_t)f->clus);
    put32(d + 28, len);
    sec_dirty = 1;
    f->size = len;
    /* FSInfo free count is now unknown */
    uint8_t *fi = load(f_part + 1);
    if (fi && le32(fi) == 0x41615252u) { put32(fi + 488, 0xffffffffu); put32(fi + 492, 0xffffffffu); sec_dirty = 1; }
    return flush();
}

/* ---- locked entry points ---------------------------------------------------
   Several cores use the card's FAT: core 0 at boot, the OSD (floppies,
   saving) and core 2 for the Amiga's folders. One at a time - the sector
   cache above is shared. Recursive per core: a directory walk's callback may read a file. */
static volatile uint32_t fat_owner;          /* core + 1, 0 = free */
static uint32_t fat_depth;
static uint32_t core_id(void)
{
#ifdef BM_FAT_HOST_TEST
    return 0;
#else
    uint64_t m;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(m));
    return (uint32_t)(m & 3u);
#endif
}
static void fat_lock(void)
{
    uint32_t me = core_id() + 1u, z;
    if (__atomic_load_n(&fat_owner, __ATOMIC_ACQUIRE) == me) { fat_depth++; return; }
    for (;;) {
        z = 0;
        if (__atomic_compare_exchange_n(&fat_owner, &z, me, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) break;
#ifndef BM_FAT_HOST_TEST
        __asm__ volatile("yield");
#endif
    }
    fat_depth = 1;
}
static void fat_unlock(void)
{
    if (--fat_depth == 0) __atomic_store_n(&fat_owner, 0u, __ATOMIC_RELEASE);
}

int bm_fat_mount(int nth) { fat_lock(); int r = fat_mount_nl(nth); fat_unlock(); return r; }
int bm_fat_find(const char *path, bm_file_t *out) { fat_lock(); int r = fat_find_nl(path, out); fat_unlock(); return r; }
int bm_fat_list(const char *dir, int (*cb)(const bm_file_t *f, void *ctx), void *ctx)
{ fat_lock(); int r = fat_list_nl(dir, cb, ctx); fat_unlock(); return r; }
int bm_fat_list_dir(const bm_file_t *d, int (*cb)(const bm_file_t *f, void *ctx), void *ctx)
{
    if (!d->is_dir) return -1;
    fat_lock(); int r = f_ok ? walk(d->clus, cb, ctx) : -1; fat_unlock(); return r;
}
int bm_fat_read(const bm_file_t *f, void *buf, uint32_t max) { fat_lock(); int r = fat_read_nl(f, buf, max); fat_unlock(); return r; }
int bm_fat_runs(const bm_file_t *f, uint32_t *start, uint32_t *count, int max)
{ fat_lock(); int r = fat_runs_nl(f, start, count, max); fat_unlock(); return r; }
int bm_fat_rewrite(bm_file_t *f, const void *data, uint32_t len) { fat_lock(); int r = fat_rewrite_nl(f, data, len); fat_unlock(); return r; }
void bm_fat_invalidate(void) { fat_lock(); fat_invalidate_nl(); fat_unlock(); }
