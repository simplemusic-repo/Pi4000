/* bm_fat.c — Pi4000: small FAT32 / exFAT reader and writer (see bm_fat.h).
 *
 * One sector cache, one mounted partition at a time. All on-disk fields are
 * little-endian and are read byte by byte, so this works the same on the
 * big-endian Emu68 kernel and in host tests (tools/tests/run_fat_test.sh).
 *
 * The two formats share everything but their directory entries:
 *   FAT32  long-name pieces + an 8.3 short entry; clusters chained in the FAT
 *   exFAT  entry sets (file, stream extension, names) with a checksum;
 *          free clusters in an allocation bitmap; a file's clusters either
 *          chained in the FAT or one contiguous run (NoFatChain)
 * New clusters are always chained in the FAT (also on exFAT); a contiguous
 * exFAT file that has to grow is turned into a chain first.
 *
 * Names: the Amiga writes Latin-1, stored as UTF-16 code points 0-255.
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
static int      f_ok, f_exfat;
static uint32_t bmp_clus[1024], bmp_n;    /* exFAT allocation bitmap, cluster by cluster */

static uint8_t  sec[512] __attribute__((aligned(8)));
static uint32_t sec_lba = 0xffffffffu;
static int      sec_dirty;

static inline uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static inline uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline uint64_t le64(const uint8_t *p) { return (uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32; }
static inline void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static inline void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); }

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

/* Where the last access to a FAT-linked file ended: cluster number idx of the
   chain that begins at `first` is `clus`. Without it every piece of a file is
   looked for from the first cluster again: a download got slower and slower
   (1.6 to 0.95 MB/s over 100 MB). One entry per file, four files at once; the
   links up to an entry never change unnoticed, see fat_set(). */
static struct { uint32_t first, idx, clus; } pos[4];
static int pos_next;
static void pos_drop(void) { memset(pos, 0, sizeof pos); }

static void fat_invalidate_nl(void) { sec_lba = 0xffffffffu; sec_dirty = 0; pos_drop(); }

static uint32_t cbytes(void) { return f_spc * 512u; }
static uint32_t clus_lba(uint32_t c) { return f_data + (c - 2) * f_spc; }

#define EOC 0xffffffffu
static int is_eoc(uint32_t c) { return c < 2 || c >= (f_exfat ? 0xfffffff7u : 0x0ffffff8u); }

static uint32_t fat_get(uint32_t c)
{
    uint8_t *s = load(f_fat + c / 128u);
    if (!s) return EOC;
    uint32_t v = le32(s + (c % 128u) * 4u);
    if (f_exfat) return v;
    v &= 0x0fffffffu;
    return v >= 0x0ffffff8u ? EOC : v;
}

static int fat_set(uint32_t c, uint32_t v)
{
    uint32_t n_fats = f_exfat ? 1u : f_nfats;    /* exFAT: only the active (first) FAT */
    for (uint32_t n = 0; n < n_fats; n++) {
        uint8_t *s = load(f_fat + n * f_fatsz + c / 128u);
        if (!s) return -1;
        uint8_t *p = s + (c % 128u) * 4u;
        /* a new cluster or one more at a chain's end leaves the positions kept
           above as they are; any other change may cut a chain before them */
        uint32_t old = f_exfat ? le32(p) : le32(p) & 0x0fffffffu;
        if (!v || (old && old < (f_exfat ? 0xfffffff7u : 0x0ffffff8u))) pos_drop();
        if (f_exfat) put32(p, v);
        else put32(p, (le32(p) & 0xf0000000u) | (v & 0x0fffffffu));
        sec_dirty = 1;
    }
    return 0;
}

/* ---- a cluster chain: FAT-linked, or (exFAT) one contiguous run ----------- */

typedef struct { uint32_t first, nclus; uint8_t contig; } chain_t;

static uint32_t chain_next(const chain_t *ch, uint32_t c)
{
    if (ch->contig) return c + 1 - ch->first < ch->nclus ? c + 1 : EOC;
    return fat_get(c);
}

static uint32_t nclus_of(uint64_t bytes) { return (uint32_t)((bytes + cbytes() - 1) / cbytes()); }

static chain_t chain_of_file(const bm_file_t *f)
{
    chain_t ch = { f->clus, f->contig ? nclus_of(f->size) : 0, f->contig };
    return ch;
}
/* the file's cluster number *idx, or the last one known before it: *idx is
   then where the caller has to go on from */
static uint32_t pos_find(const bm_file_t *f, uint32_t *idx)
{
    uint32_t want = *idx;
    *idx = 0;
    if (f->contig || f->clus < 2) return f->clus;
    for (int i = 0; i < 4; i++)
        if (pos[i].first == f->clus && pos[i].idx <= want) { *idx = pos[i].idx; return pos[i].clus; }
    return f->clus;
}
static void pos_keep(const bm_file_t *f, uint32_t idx, uint32_t c)
{
    if (f->contig || f->clus < 2 || is_eoc(c)) return;
    int k = -1;
    for (int i = 0; i < 4; i++) if (pos[i].first == f->clus) k = i;
    if (k < 0) { k = pos_next; pos_next = (pos_next + 1) % 4; }
    pos[k].first = f->clus; pos[k].idx = idx; pos[k].clus = c;
}
static chain_t chain_of_dir(const bm_file_t *d)
{
    chain_t ch = { d->clus ? d->clus : f_root, d->clus && d->contig ? nclus_of(d->size) : 0,
                   (uint8_t)(d->clus && d->contig) };
    return ch;
}

/* ---- the exFAT allocation bitmap ---------------------------------------- */

static int bmp_bit(uint32_t c, uint32_t *lba, uint32_t *byte, uint8_t *mask)
{
    uint32_t b = c - 2, by = b / 8u, s = by / 512u;
    uint32_t k = s / f_spc;
    if (c < 2 || k >= bmp_n) return -1;
    *lba = clus_lba(bmp_clus[k]) + s % f_spc;
    *byte = by % 512u;
    *mask = (uint8_t)(1u << (b % 8u));
    return 0;
}
static int bmp_set(uint32_t c, int used)
{
    uint32_t lba, by; uint8_t m;
    if (bmp_bit(c, &lba, &by, &m)) return -1;
    uint8_t *s = load(lba);
    if (!s) return -1;
    if (used) s[by] |= m; else s[by] &= (uint8_t)~m;
    sec_dirty = 1;
    return 0;
}

/* ---- mounting ------------------------------------------------------------ */

static int mount_exfat(uint32_t lba, const uint8_t *s)
{
    if (s[108] != 9) { kprintf("[BM-FAT] exFAT without 512-byte sectors not supported\n"); return -5; }
    f_part  = lba;
    f_spc   = 1u << s[109];
    f_fat   = lba + le32(s + 80);
    f_fatsz = le32(s + 84);
    f_nfats = s[110];
    f_data  = lba + le32(s + 88);
    f_nclus = le32(s + 92) + 2u;
    f_root  = le32(s + 96);
    f_exfat = 1;
    /* the allocation bitmap: entry 0x81 in the root directory */
    bmp_n = 0;
    chain_t rc = { f_root, 0, 0 };
    for (uint32_t c = f_root; !is_eoc(c) && !bmp_n; c = chain_next(&rc, c))
        for (uint32_t si = 0; si < f_spc && !bmp_n; si++) {
            for (int off = 0; off < 512; off += 32) {
                uint8_t *d = load(clus_lba(c) + si);
                if (!d) return -6;
                if (d[off] == 0) break;
                if (d[off] == 0x81) {
                    uint32_t b = le32(d + off + 20);
                    chain_t bc = { b, 0, 0 };
                    for (uint32_t x = b; !is_eoc(x) && bmp_n < 1024u; x = chain_next(&bc, x)) bmp_clus[bmp_n++] = x;
                    break;
                }
            }
        }
    if (!bmp_n) { kprintf("[BM-FAT] exFAT without allocation bitmap\n"); return -7; }
    f_ok = 1;
    kprintf("[BM-FAT] partition at LBA %u: exFAT, %u sectors/cluster\n", lba, f_spc);
    return 0;
}

static int64_t f_free;
static int fat_mount_nl(int nth)
{
    f_ok = 0; f_exfat = 0; f_free = -1; pos_drop();
    sec_lba = 0xffffffffu;
    sec_dirty = 0;
    uint8_t *s = load(0);
    if (!s || s[510] != 0x55 || s[511] != 0xaa) return -1;
    int seen = 0;
    uint32_t lba = 0;
    /* v1.57, nth 0 (a USB stick): the file system may begin at sector 0 -
       a stick without a partition table ("superfloppy"); else its first
       FAT32 / exFAT partition */
    int whole = nth == 0 && (!memcmp(s + 3, "EXFAT   ", 8) || !memcmp(s + 82, "FAT32   ", 8));
    if (nth == 0 && !whole) nth = 1;
    for (int i = 0; i < 4 && !whole; i++) {
        const uint8_t *e = s + 446 + i * 16;
        if (e[4] == 0x0b || e[4] == 0x0c || e[4] == 0x07) {
            if (++seen == nth) { lba = le32(e + 8); break; }
        }
    }
    if (!lba && !whole) return -2;
    s = load(lba);
    if (!s || s[510] != 0x55 || s[511] != 0xaa) return -3;
    if (!memcmp(s + 3, "EXFAT   ", 8)) return mount_exfat(lba, s);
    if (le16(s + 11) != 512) return -3;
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
    kprintf("[BM-FAT] partition %d at LBA %u: FAT32, %u sectors/cluster\n", nth, lba, f_spc);
    return 0;
}

/* ---- directory slots ----------------------------------------------------- */

/* a position in a directory: cluster, sector in it, byte in the sector, and
   the slot number (32-byte entries counted from the start) */
struct dpos { chain_t ch; uint32_t clus, si, off, slot; };
static void dpos_init(struct dpos *p, const chain_t *ch)
{
    p->ch = *ch; p->clus = ch->first; p->si = 0; p->off = 0; p->slot = 0;
}
static uint32_t dpos_lba(const struct dpos *p) { return clus_lba(p->clus) + p->si; }
/* 0 = moved on, 1 = the directory ended (clus stays the last one) */
static int dpos_next(struct dpos *p)
{
    p->slot++;
    p->off += 32;
    if (p->off < 512) return 0;
    p->off = 0;
    if (++p->si < f_spc) return 0;
    p->si = 0;
    uint32_t n = chain_next(&p->ch, p->clus);
    if (is_eoc(n)) return 1;
    p->clus = n;
    return 0;
}
static int dpos_seek(struct dpos *p, const chain_t *ch, uint32_t slot)
{
    dpos_init(p, ch);
    while (p->slot < slot) if (dpos_next(p)) return -1;
    return 0;
}
static uint8_t *dpos_ent(const struct dpos *p)
{
    uint8_t *s = load(dpos_lba(p));
    return s ? s + p->off : NULL;
}

static void dir_chain_of(const bm_file_t *f, chain_t *ch)
{
    ch->first = f->dir_clus ? f->dir_clus : f_root;
    ch->contig = (uint8_t)(f->dir_clus && f->dir_contig);
    ch->nclus = ch->contig ? f->dir_nclus : 0;
}

static void fill_parent(bm_file_t *f, const chain_t *dch, uint32_t dclus)
{
    f->dir_clus = dclus;
    f->dir_contig = dclus ? dch->contig : 0;
    f->dir_nclus = dch->contig ? dch->nclus : 0;
}

/* ---- walking a directory ------------------------------------------------- */

typedef int (*walk_fn)(const bm_file_t *f, void *ctx);

static uint8_t sfn_sum(const uint8_t *n)
{
    uint8_t s = 0;
    for (int i = 0; i < 11; i++) s = (uint8_t)(((s & 1) ? 0x80 : 0) + (s >> 1) + n[i]);
    return s;
}

static int walk_fat32(const bm_file_t *dir, walk_fn cb, void *ctx, int all)
{
    char lfn[96];
    int  lfn_ok = 0, count = 0;
    uint32_t lfn_first = 0;
    uint8_t lfn_sum = 0;
    chain_t ch = chain_of_dir(dir);
    struct dpos p;
    dpos_init(&p, &ch);
    for (;;) {
        uint8_t *d = dpos_ent(&p);
        if (!d) return -1;
        if (d[0] == 0) return count;
        if (d[0] == 0xe5) lfn_ok = 0;
        else if (d[11] == 0x0f) {                       /* long name piece */
            int ord = (d[0] & 0x1f) - 1;
            if (d[0] & 0x40) { memset(lfn, 0, sizeof lfn); lfn_ok = 1; lfn_first = p.slot; lfn_sum = d[13]; }
            static const uint8_t pos[13] = {1,3,5,7,9,14,16,18,20,22,24,28,30};
            for (int k = 0; ord >= 0 && k < 13; k++) {
                int i = ord * 13 + k;
                uint16_t ch16 = le16(d + pos[k]);
                if (i < (int)sizeof lfn - 1 && ch16 && ch16 != 0xffff)
                    lfn[i] = ch16 < 256 ? (char)ch16 : '_';
            }
        } else if (d[11] & 0x08) lfn_ok = 0;            /* volume label */
        else {
            bm_file_t f;
            memset(&f, 0, sizeof f);
            if (lfn_ok && lfn[0] && lfn_sum == sfn_sum(d)) {
                strncpy(f.name, lfn, sizeof f.name - 1);
                f.slot_first = lfn_first;
            } else {
                int n = 0;
                for (int k = 0; k < 8 && d[k] != ' '; k++)
                    f.name[n++] = (char)((d[12] & 0x08) && d[k] >= 'A' && d[k] <= 'Z' ? d[k] + 32 : d[k]);
                if (d[8] != ' ') {
                    f.name[n++] = '.';
                    for (int k = 8; k < 11 && d[k] != ' '; k++)
                        f.name[n++] = (char)((d[12] & 0x10) && d[k] >= 'A' && d[k] <= 'Z' ? d[k] + 32 : d[k]);
                }
                if ((uint8_t)f.name[0] == 0x05) f.name[0] = (char)0xe5;
                f.slot_first = p.slot;
            }
            lfn_ok = 0;
            f.clus = (uint32_t)le16(d + 20) << 16 | le16(d + 26);
            f.size = le32(d + 28);
            f.is_dir = (d[11] & 0x10) != 0;
            f.attr = d[11];
            f.mtime = (uint32_t)le16(d + 24) << 16 | le16(d + 22);
            memcpy(f.sfn, d, 11);
            f.dirent_lba = dpos_lba(&p);
            f.dirent_off = (uint16_t)p.off;
            fill_parent(&f, &ch, dir->clus);
            f.slot_short = p.slot;
            int dots = !strcmp(f.name, ".") || !strcmp(f.name, "..");
            if (!dots && (all || f.name[0] != '.')) {   /* lists hide ._junk; finding sees it */
                count++;
                if (cb(&f, ctx)) return count;
            }
        }
        if (dpos_next(&p)) return count;
    }
}

static int walk_exfat(const bm_file_t *dir, walk_fn cb, void *ctx, int all)
{
    int count = 0;
    chain_t ch = chain_of_dir(dir);
    struct dpos p;
    dpos_init(&p, &ch);
    for (;;) {
        uint8_t *d = dpos_ent(&p);
        if (!d) return -1;
        if (d[0] == 0) return count;
        if (d[0] == 0x85) {
            bm_file_t f;
            memset(&f, 0, sizeof f);
            int nsec = d[1];
            f.attr = (uint8_t)le16(d + 4);
            f.mtime = le32(d + 12);
            f.is_dir = (f.attr & 0x10) != 0;
            f.dirent_lba = dpos_lba(&p);
            f.dirent_off = (uint16_t)p.off;
            f.slot_first = p.slot;
            fill_parent(&f, &ch, dir->clus);
            int namelen = 0, got = 0, ok = 1, end = 0;
            for (int i = 1; i <= nsec; i++) {
                if (dpos_next(&p)) { end = 1; ok = 0; break; }
                uint8_t *e = dpos_ent(&p);
                if (!e) return -1;
                if (i == 1) {
                    if (e[0] != 0xc0) { ok = 0; break; }
                    f.contig = (e[1] & 2) != 0;
                    namelen = e[3];
                    f.clus = le32(e + 20);
                    f.size = le64(e + 24);
                } else if (e[0] == 0xc1) {
                    for (int k = 0; k < 15 && got < namelen; k++, got++) {
                        uint16_t c = le16(e + 2 + 2 * k);
                        if (got < (int)sizeof f.name - 1) f.name[got] = c < 256 ? (char)c : '_';
                    }
                }
            }
            f.slot_short = p.slot;
            if (end) return count;
            if (ok && (all || f.name[0] != '.')) {
                count++;
                if (cb(&f, ctx)) return count;
            }
        }
        if (dpos_next(&p)) return count;
    }
}

static int walk_all(const bm_file_t *dir, walk_fn cb, void *ctx, int all)
{
    return f_exfat ? walk_exfat(dir, cb, ctx, all) : walk_fat32(dir, cb, ctx, all);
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

static void root_of(bm_file_t *r)
{
    memset(r, 0, sizeof *r);
    r->is_dir = 1;
    r->attr = 0x10;
}

static int fat_find_nl(const char *path, bm_file_t *out)
{
    if (!f_ok) return -1;
    bm_file_t cur;
    root_of(&cur);
    while (*path == '/') path++;
    while (*path) {
        const char *e = path;
        while (*e && *e != '/') e++;
        if (!cur.is_dir) return -2;
        bm_file_t dir = cur;
        struct find_ctx c = { path, (int)(e - path), &cur, 0 };
        if (walk_all(&dir, find_cb, &c, 1) < 0 || !c.hit) return -3;
        path = *e ? e + 1 : e;
        while (*path == '/') path++;
    }
    *out = cur;
    return 0;
}

static int fat_list_nl(const char *dir, walk_fn cb, void *ctx)
{
    bm_file_t d;
    if (fat_find_nl(dir, &d) || !d.is_dir) return -1;
    return walk_all(&d, cb, ctx, 0);
}

/* ---- reading -------------------------------------------------------------- */

static int fat_read_at_nl(const bm_file_t *f, uint64_t off, void *buf, uint32_t len)
{
    if (!f_ok || f->is_dir) return -1;
    if (off >= f->size) return 0;
    if (len > f->size - off) len = (uint32_t)(f->size - off);
    uint32_t cb = cbytes(), got = 0;
    uint8_t *out = buf;
    chain_t ch = chain_of_file(f);
    uint32_t to = (uint32_t)(off / cb), at = to;
    uint32_t c = pos_find(f, &at);
    for (; at < to && !is_eoc(c); at++) c = chain_next(&ch, c);
    pos_keep(f, at, c);
    uint32_t o = (uint32_t)(off % cb);
    if (flush()) return -1;
    while (got < len && !is_eoc(c)) {
        uint32_t lba = clus_lba(c) + o / 512u, so = o % 512u, n;
        if (so == 0 && len - got >= 512u) {
            uint32_t k = (cb - o) / 512u;
            if (k > (len - got) / 512u) k = (len - got) / 512u;
            if (bm_sd_read(lba, k, out + got)) return -2;
            n = k * 512u;
        } else {
            uint8_t *s = load(lba);
            if (!s) return -3;
            n = 512u - so;
            if (n > len - got) n = len - got;
            memcpy(out + got, s + so, n);
        }
        got += n; o += n;
        if (o >= cb) { c = chain_next(&ch, c); o = 0; at++; }
    }
    pos_keep(f, at, c);
    return (int)got;
}

static int fat_read_nl(const bm_file_t *f, void *buf, uint32_t max)
{
    return fat_read_at_nl(f, 0, buf, max);
}

static int fat_runs_nl(const bm_file_t *f, uint32_t *start, uint32_t *count, int max)
{
    if (!f_ok || !f->clus) return -1;
    int n = 0;
    uint64_t need = (f->size + 511u) / 512u, have = 0;
    uint32_t prev_end = 0;
    chain_t ch = chain_of_file(f);
    for (uint32_t c = f->clus; have < need && !is_eoc(c); c = chain_next(&ch, c)) {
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
    if (start) count[n - 1] -= (uint32_t)(have - need);   /* the file ends inside its last cluster */
    return n;
}

/* ---- clusters: allocating, freeing ---------------------------------------- */

static uint32_t f_hint = 2;          /* where to look for a free cluster next */

static uint32_t alloc_fat32(uint32_t hint)
{
    for (uint32_t i = 0; i < f_nclus - 2; i++) {
        uint32_t c = 2 + (hint - 2 + i) % (f_nclus - 2);
        uint8_t *s = load(f_fat + c / 128u);
        if (!s) return 0;
        if ((le32(s + (c % 128u) * 4u) & 0x0fffffffu) == 0) {
            if (fat_set(c, 0x0fffffffu)) return 0;
            return c;
        }
    }
    return 0;
}

static uint32_t alloc_exfat(uint32_t hint)
{
    uint32_t total = f_nclus - 2;
    for (uint32_t i = 0; i < total; ) {
        uint32_t c = 2 + (hint - 2 + i) % total;
        uint32_t lba, by; uint8_t m;
        if (bmp_bit(c, &lba, &by, &m)) return 0;
        uint8_t *s = load(lba);
        if (!s) return 0;
        if (s[by] == 0xff && m == 1 && i + 8 <= total) { i += 8; continue; }   /* a whole byte in use */
        if (!(s[by] & m)) {
            s[by] |= m; sec_dirty = 1;
            if (fat_set(c, EOC)) return 0;
            return c;
        }
        i++;
    }
    return 0;
}

static int64_t f_free = -1;          /* free clusters, -1 = not counted yet */

static uint32_t alloc_one(void)
{
    uint32_t h = f_hint < 2 || f_hint >= f_nclus ? 2 : f_hint;
    uint32_t c = f_exfat ? alloc_exfat(h) : alloc_fat32(h);
    if (c) { f_hint = c + 1; if (f_free > 0) f_free--; }
    return c;
}

static void free_one(uint32_t c)
{
    if (f_exfat) { bmp_set(c, 0); fat_set(c, 0); }
    else fat_set(c, 0);
    if (c < f_hint) f_hint = c;
    if (f_free >= 0) f_free++;
}

static int fat_space_nl(uint64_t *total, uint64_t *freeb)
{
    if (!f_ok) return -1;
    uint32_t n = f_nclus - 2;
    if (f_free < 0) {
        uint64_t used = 0;
        if (f_exfat) {                           /* bits set in the allocation bitmap */
            uint32_t bytes = (n + 7) / 8;
            for (uint32_t o = 0; o < bytes; o += 512) {
                uint32_t lba, by; uint8_t m;
                if (bmp_bit(2 + o * 8, &lba, &by, &m)) return -2;
                uint8_t *s = load(lba);
                if (!s) return -3;
                uint32_t k = bytes - o < 512 ? bytes - o : 512;
                for (uint32_t i = 0; i < k; i++) used += (uint64_t)__builtin_popcount(s[i]);
            }
        } else {                                 /* entries that are not 0 in the FAT */
            for (uint32_t c = 2; c < f_nclus; c++) {
                uint8_t *s = load(f_fat + c / 128u);
                if (!s) return -3;
                if (le32(s + (c % 128u) * 4u) & 0x0fffffffu) used++;
            }
        }
        f_free = used > n ? 0 : (int64_t)(n - used);
    }
    *total = (uint64_t)n * cbytes();
    *freeb = (uint64_t)f_free * cbytes();
    return 0;
}

static void free_chain(const chain_t *ch)
{
    uint32_t c = ch->first, i = 0;
    while (!is_eoc(c) && (!ch->contig || i < ch->nclus)) {
        uint32_t nx = chain_next(ch, c);
        free_one(c);
        c = nx; i++;
    }
}

/* an exFAT run becomes a FAT chain (before it can grow) */
static int unrun(bm_file_t *f)
{
    if (!f->contig) return 0;
    uint32_t n = nclus_of(f->size);
    if (!n) n = 1;
    for (uint32_t i = 0; i < n; i++)
        if (fat_set(f->clus + i, i + 1 < n ? f->clus + i + 1 : EOC)) return -1;
    f->contig = 0;
    return 0;
}

/* zeros in pieces of 64 KB, many sectors per card command. Before, every
   sector went to the card on its own: a new 2 GB hard disk took hours. */
static uint8_t zeros64k[65536] __attribute__((aligned(64)));
static int zero_sectors(uint32_t lba, uint32_t n)
{
    if (flush()) return -1;
    if (sec_lba >= lba && sec_lba - lba < n) sec_lba = 0xffffffffu;   /* the cache must not keep old data */
    while (n) {
        uint32_t k = n > 128u ? 128u : n;
        if (bm_sd_write(lba, k, zeros64k)) return -1;
        lba += k; n -= k;
    }
    return 0;
}
static int zero_cluster(uint32_t c) { return zero_sectors(clus_lba(c), f_spc); }

/* the next cluster of a FAT chain, a new one when it ends there */
static uint32_t next_or_grow(uint32_t c)
{
    uint32_t nx = fat_get(c);
    if (!is_eoc(nx)) return nx;
    nx = alloc_one();
    if (!nx || fat_set(c, nx)) return 0;
    return nx;
}

static void fsinfo_unknown(void)
{
    if (f_exfat) return;
    uint8_t *fi = load(f_part + 1);
    if (fi && le32(fi) == 0x41615252u && le32(fi + 488) != 0xffffffffu) {
        put32(fi + 488, 0xffffffffu); put32(fi + 492, 0xffffffffu); sec_dirty = 1;
    }
}

/* ---- names ------------------------------------------------------------------ */

/* new and changed entries get the Amiga's clock (bm_rtc.c), or 6 Dec 2026 */
uint32_t bm_rtc_dos(void) __attribute__((weak));
static uint32_t now_dos(void)
{
    if (bm_rtc_dos) return bm_rtc_dos();
    return ((uint32_t)(((2026 - 1980) << 9) | (12 << 5) | 6) << 16) | (12u << 11);
}
#define FAT_DATE ((uint16_t)(now_dos() >> 16))
#define FAT_TIME ((uint16_t)now_dos())

static int name_ok(const char *n)
{
    int len = (int)strlen(n);
    if (!len || len > 95) return 0;
    if (!strcmp(n, ".") || !strcmp(n, "..")) return 0;
    for (const char *p = n; *p; p++) {
        unsigned char u = (unsigned char)*p;
        if (u < 0x20 || strchr("\"*/:<>?\\|", *p)) return 0;
    }
    return 1;
}

static char sn_char(char c)
{
    unsigned char u = (unsigned char)c;
    if (c == ' ' || c == '.') return 0;
    if (c >= 'a' && c <= 'z') return (char)(c - 32);
    if (u <= 0x20 || u >= 0x7f) return '_';
    if (strchr("\"*+,/:;<=>?[\\]|", c)) return '_';
    return c;
}

static int short_exists(const chain_t *dch, const uint8_t *n11)
{
    struct dpos p;
    dpos_init(&p, dch);
    for (;;) {
        uint8_t *d = dpos_ent(&p);
        if (!d) return 1;
        if (d[0] == 0) return 0;
        if (d[0] != 0xe5 && d[11] != 0x0f && !memcmp(d, n11, 11)) return 1;
        if (dpos_next(&p)) return 0;
    }
}

/* a unique 8.3 name for `name` in the directory: BASIS~N.EXT */
static int make_short(const chain_t *dch, const char *name, uint8_t out[11])
{
    uint8_t b[11];
    memset(b, ' ', 11);
    const char *dot = strrchr(name, '.');
    if (dot == name) dot = NULL;
    int n = 0;
    for (const char *p = name; *p && (!dot || p < dot) && n < 8; p++) { char c = sn_char(*p); if (c) b[n++] = (uint8_t)c; }
    if (!n) b[n++] = '_';
    if (dot) { int e = 0; for (const char *p = dot + 1; *p && e < 3; p++) { char c = sn_char(*p); if (c) b[8 + e++] = (uint8_t)c; } }
    for (uint32_t k = 1; k < 1000000u; k++) {
        char t[8]; int tl = 0;
        uint32_t v = k; char dg[7]; int dn = 0;
        do { dg[dn++] = (char)('0' + v % 10u); v /= 10u; } while (v);
        t[tl++] = '~';
        while (dn) t[tl++] = dg[--dn];
        memcpy(out, b, 11);
        int at = n < 8 - tl ? n : 8 - tl;
        for (int i = 0; i < 8; i++) if (i >= at) out[i] = i - at < tl ? (uint8_t)t[i - at] : ' ';
        if (!short_exists(dch, out)) return 0;
    }
    return -1;
}

/* exFAT's up-case table, for the code points the Amiga can write (Latin-1) */
static uint16_t up16(uint16_t c)
{
    if (c >= 'a' && c <= 'z') return (uint16_t)(c - 32);
    if (c >= 0xe0 && c <= 0xfe && c != 0xf7) return (uint16_t)(c - 32);
    if (c == 0xff) return 0x178;
    if (c == 0xb5) return 0x39c;
    return c;
}
static uint16_t name_hash(const char *name)
{
    uint16_t h = 0;
    for (const char *p = name; *p; p++) {
        uint16_t u = up16((uint8_t)*p);
        h = (uint16_t)(((h & 1) ? 0x8000 : 0) + (h >> 1) + (u & 0xff));
        h = (uint16_t)(((h & 1) ? 0x8000 : 0) + (h >> 1) + (u >> 8));
    }
    return h;
}

/* ---- directory entries -------------------------------------------------------- */

static uint16_t set_sum(const uint8_t *e, int n)
{
    uint16_t s = 0;
    for (int i = 0; i < n * 32; i++) {
        if (i == 2 || i == 3) continue;
        s = (uint16_t)(((s & 1) ? 0x8000 : 0) + (s >> 1) + e[i]);
    }
    return s;
}

/* exFAT: read / write a whole entry set at slot_first .. slot_short */
static int set_io(const bm_file_t *f, uint8_t *buf, int n, int wr)
{
    chain_t ch;
    dir_chain_of(f, &ch);
    struct dpos p;
    if (dpos_seek(&p, &ch, f->slot_first)) return -1;
    for (int i = 0; i < n; i++) {
        uint8_t *e = dpos_ent(&p);
        if (!e) return -1;
        if (wr) { memcpy(e, buf + i * 32, 32); sec_dirty = 1; }
        else memcpy(buf + i * 32, e, 32);
        if (i + 1 < n && dpos_next(&p)) return -1;
    }
    return 0;
}

/* f's first cluster, size and chain kind into its directory entry */
static int set_entry(bm_file_t *f)
{
    if (!f->dirent_lba) return 0;                 /* the root has no entry */
    if (!f_exfat) {
        uint8_t *d = load(f->dirent_lba);
        if (!d) return BM_FAT_E_IO;
        d += f->dirent_off;
        put16(d + 20, (uint16_t)(f->clus >> 16));
        put16(d + 26, (uint16_t)f->clus);
        put32(d + 28, f->is_dir ? 0 : (uint32_t)f->size);
        put16(d + 22, FAT_TIME); put16(d + 24, FAT_DATE);
        sec_dirty = 1;
        return 0;
    }
    uint8_t buf[19 * 32];
    int n = (int)(f->slot_short - f->slot_first) + 1;
    if (n < 2 || n > 19 || set_io(f, buf, n, 0) || buf[0] != 0x85 || buf[32] != 0xc0) return BM_FAT_E_IO;
    uint8_t *st = buf + 32;
    st[1] = (uint8_t)(1 | (f->contig ? 2 : 0));
    put64(st + 8, f->size);
    put32(st + 20, f->clus);
    put64(st + 24, f->size);
    put32(buf + 12, ((uint32_t)FAT_DATE << 16) | FAT_TIME);
    put16(buf + 2, set_sum(buf, n));
    return set_io(f, buf, n, 1) ? BM_FAT_E_IO : 0;
}

/* v1.69: before a file is changed: is its entry still there, and where is the
   file now? Somebody else may have it open and have emptied, replaced or
   deleted it meanwhile (a PC over the share while the Amiga or log.txt writes
   it). Writing on with the old place went into clusters that were free again,
   and pointed the entry at them: the next file on the card got the same ones. */
static int entry_now(bm_file_t *f)
{
    uint32_t clus; uint64_t size; uint8_t contig = 0;
    if (!f->dirent_lba) return BM_FAT_E_TYPE;
    if (!f_exfat) {
        uint8_t *d = load(f->dirent_lba);
        if (!d) return BM_FAT_E_IO;
        d += f->dirent_off;
        if (memcmp(d, f->sfn, 11) || (d[11] & 0x18)) return BM_FAT_E_NOTFOUND;
        clus = (uint32_t)le16(d + 20) << 16 | le16(d + 26);
        size = le32(d + 28);
    } else {
        uint8_t buf[19 * 32];
        int n = (int)(f->slot_short - f->slot_first) + 1;
        if (n < 3 || n > 19) return BM_FAT_E_NOTFOUND;
        if (set_io(f, buf, n, 0)) return BM_FAT_E_IO;
        uint8_t *st = buf + 32;
        if (buf[0] != 0x85 || buf[1] != n - 1 || (buf[4] & 0x10) || st[0] != 0xc0) return BM_FAT_E_NOTFOUND;
        char nm[sizeof f->name];
        int len = st[3], got = 0;
        memset(nm, 0, sizeof nm);
        for (int i = 2; i < n && buf[i * 32] == 0xc1; i++)
            for (int k = 0; k < 15 && got < len; k++, got++) {
                uint16_t c = le16(buf + i * 32 + 2 + 2 * k);
                if (got < (int)sizeof nm - 1) nm[got] = c < 256 ? (char)c : '_';
            }
        if (!ieq(nm, f->name, (int)sizeof nm)) return BM_FAT_E_NOTFOUND;
        contig = (st[1] & 2) != 0;
        clus = le32(st + 20);
        size = le64(st + 24);
    }
    f->clus = clus; f->size = size; f->contig = contig;
    return 0;
}

/* v1.69: a file that an older version left on clusters which count as free
   (exFAT): they are marked again; if its chain is broken the file starts
   anew, empty, and nothing is freed. 1: something was wrong. */
static int fat_mend_nl(bm_file_t *f)
{
    if (!f_ok || !f_exfat || f->is_dir) return 0;
    int r = entry_now(f);
    if (r) return r;
    if (f->clus < 2) return 0;
    uint32_t want = nclus_of(f->size), n = 0, bad = 0, c = f->clus;
    chain_t ch = chain_of_file(f);
    for (; !is_eoc(c) && c < f_nclus && n <= want; c = chain_next(&ch, c), n++) {
        uint32_t lba, by; uint8_t m;
        if (bmp_bit(c, &lba, &by, &m)) break;
        uint8_t *s = load(lba);
        if (!s) return BM_FAT_E_IO;
        if (!(s[by] & m)) { s[by] |= m; sec_dirty = 1; bad++; if (f_free > 0) f_free--; }
    }
    if (n != want) {
        f->clus = 0; f->size = 0; f->contig = 0; bad++;
        if (set_entry(f)) return BM_FAT_E_IO;
    }
    return flush() ? BM_FAT_E_IO : bad != 0;
}

/* the directory (root: clus 0) gets one more cluster; p stands at its end */
static int grow_dir(bm_file_t *dir, struct dpos *p)
{
    if (f_exfat && dir->clus && dir->contig) {
        if (unrun(dir)) return BM_FAT_E_IO;
        p->ch.contig = 0; p->ch.nclus = 0;
    }
    uint32_t last = p->clus, nc = alloc_one();
    if (!nc) return BM_FAT_E_FULL;
    if (fat_set(last, nc) || zero_cluster(nc)) return BM_FAT_E_IO;
    p->clus = nc; p->si = 0; p->off = 0;
    if (f_exfat && dir->clus) {                   /* its length lives in its own entry */
        dir->size += cbytes();
        if (set_entry(dir)) return BM_FAT_E_IO;
    }
    return 0;
}

/* n free slots in a row (growing the directory when needed): the first one */
static int find_slots(bm_file_t *dir, uint32_t need, uint32_t *first)
{
    chain_t ch = chain_of_dir(dir);
    struct dpos p;
    dpos_init(&p, &ch);
    uint32_t run = 0, start = 0;
    for (;;) {
        uint8_t *d = dpos_ent(&p);
        if (!d) return BM_FAT_E_IO;
        int free = f_exfat ? d[0] < 0x80 : (d[0] == 0 || d[0] == 0xe5);
        if (free) {
            if (!run) start = p.slot;
            if (++run == need) { *first = start; return 0; }
        } else run = 0;
        if (dpos_next(&p)) {
            int r = grow_dir(dir, &p);
            if (r) return r;
        }
    }
}

/* a new entry for name in dir; *out describes it */
static int add_entry(bm_file_t *dir, const char *name, uint8_t attr, uint32_t clus, uint64_t size,
                     uint8_t contig, bm_file_t *out)
{
    int L = (int)strlen(name);
    uint32_t first;
    if (f_exfat) {
        int nnames = (L + 14) / 15, n = 2 + nnames;
        int r = find_slots(dir, (uint32_t)n, &first);
        if (r) return r;
        uint8_t buf[19 * 32];
        memset(buf, 0, sizeof buf);
        buf[0] = 0x85; buf[1] = (uint8_t)(n - 1);
        put16(buf + 4, attr);
        uint32_t ts = ((uint32_t)FAT_DATE << 16) | FAT_TIME;
        put32(buf + 8, ts); put32(buf + 12, ts); put32(buf + 16, ts);
        uint8_t *st = buf + 32;
        st[0] = 0xc0; st[1] = (uint8_t)(1 | (contig ? 2 : 0)); st[3] = (uint8_t)L;
        put16(st + 4, name_hash(name));
        put64(st + 8, size); put32(st + 20, clus); put64(st + 24, size);
        for (int k = 0; k < nnames; k++) {
            uint8_t *e = buf + 64 + k * 32;
            e[0] = 0xc1;
            for (int j = 0; j < 15; j++) {
                int i = k * 15 + j;
                put16(e + 2 + 2 * j, i < L ? (uint8_t)name[i] : 0);
            }
        }
        put16(buf + 2, set_sum(buf, n));
        bm_file_t f;
        memset(&f, 0, sizeof f);
        strncpy(f.name, name, sizeof f.name - 1);
        chain_t dch = chain_of_dir(dir);
        fill_parent(&f, &dch, dir->clus);
        f.slot_first = first; f.slot_short = first + (uint32_t)n - 1;
        struct dpos p;
        if (dpos_seek(&p, &dch, first)) return BM_FAT_E_IO;
        f.dirent_lba = dpos_lba(&p); f.dirent_off = (uint16_t)p.off;
        if (set_io(&f, buf, n, 1)) return BM_FAT_E_IO;
        f.clus = clus; f.size = size; f.contig = contig;
        f.is_dir = (attr & 0x10) != 0; f.attr = attr;
        f.mtime = ts;
        if (out) *out = f;
        return 0;
    }
    /* FAT32: long name pieces, then the 8.3 entry */
    uint8_t n11[11];
    chain_t dch = chain_of_dir(dir);
    if (make_short(&dch, name, n11)) return BM_FAT_E_EXISTS;
    int nlfn = (L + 12) / 13;
    int r = find_slots(dir, (uint32_t)nlfn + 1, &first);
    if (r) return r;
    dch = chain_of_dir(dir);
    struct dpos p;
    if (dpos_seek(&p, &dch, first)) return BM_FAT_E_IO;
    uint8_t sum = sfn_sum(n11);
    static const uint8_t pos[13] = {1,3,5,7,9,14,16,18,20,22,24,28,30};
    for (int ord = nlfn; ord >= 1; ord--) {
        uint8_t *d = dpos_ent(&p);
        if (!d) return BM_FAT_E_IO;
        memset(d, 0, 32);
        d[0] = (uint8_t)(ord | (ord == nlfn ? 0x40 : 0));
        d[11] = 0x0f; d[13] = sum;
        for (int k = 0; k < 13; k++) {
            int i = (ord - 1) * 13 + k;
            uint16_t c = i < L ? (uint8_t)name[i] : i == L ? 0 : 0xffff;
            put16(d + pos[k], c);
        }
        sec_dirty = 1;
        if (dpos_next(&p)) return BM_FAT_E_IO;
    }
    uint8_t *d = dpos_ent(&p);
    if (!d) return BM_FAT_E_IO;
    memset(d, 0, 32);
    memcpy(d, n11, 11);
    if (d[0] == 0xe5) d[0] = 0x05;
    d[11] = attr;
    put16(d + 14, FAT_TIME); put16(d + 16, FAT_DATE); put16(d + 18, FAT_DATE);
    put16(d + 20, (uint16_t)(clus >> 16));
    put16(d + 22, FAT_TIME); put16(d + 24, FAT_DATE);
    put16(d + 26, (uint16_t)clus);
    put32(d + 28, (attr & 0x10) ? 0 : (uint32_t)size);
    sec_dirty = 1;
    if (out) {
        memset(out, 0, sizeof *out);
        strncpy(out->name, name, sizeof out->name - 1);
        out->clus = clus; out->size = (attr & 0x10) ? 0 : size;
        out->dirent_lba = dpos_lba(&p); out->dirent_off = (uint16_t)p.off;
        out->is_dir = (attr & 0x10) != 0; out->attr = attr;
        out->mtime = now_dos();
        memcpy(out->sfn, d, 11);
        fill_parent(out, &dch, dir->clus);
        out->slot_first = first; out->slot_short = p.slot;
    }
    return 0;
}

static int mark_deleted(const bm_file_t *f)
{
    chain_t ch;
    dir_chain_of(f, &ch);
    struct dpos p;
    if (dpos_seek(&p, &ch, f->slot_first)) return BM_FAT_E_IO;
    for (;;) {
        uint8_t *d = dpos_ent(&p);
        if (!d) return BM_FAT_E_IO;
        if (f_exfat) d[0] &= 0x7f; else d[0] = 0xe5;
        sec_dirty = 1;
        if (p.slot >= f->slot_short) return 0;
        if (dpos_next(&p)) return BM_FAT_E_IO;
    }
}

static int dir_empty(const bm_file_t *dir)
{
    chain_t ch = chain_of_dir(dir);
    struct dpos p;
    dpos_init(&p, &ch);
    for (;;) {
        uint8_t *d = dpos_ent(&p);
        if (!d) return 0;
        if (d[0] == 0) return 1;
        if (f_exfat) { if (d[0] == 0x85) return 0; }
        else if (d[0] != 0xe5 && d[11] != 0x0f && !(d[11] & 0x08)) {
            int dots = d[0] == '.' && (d[1] == ' ' || (d[1] == '.' && d[2] == ' '));
            if (!dots) return 0;
        }
        if (dpos_next(&p)) return 1;
    }
}

static int lookup_in(const bm_file_t *dir, const char *name, bm_file_t *out)
{
    struct find_ctx c = { name, (int)strlen(name), out, 0 };
    if (walk_all(dir, find_cb, &c, 1) < 0) return BM_FAT_E_IO;
    return c.hit ? 0 : BM_FAT_E_NOTFOUND;
}

/* ---- the writing operations ------------------------------------------------------ */

static int fat_create_nl(const char *dir, const char *name, int is_dir, bm_file_t *out)
{
    if (!f_ok) return BM_FAT_E_IO;
    if (!name_ok(name)) return BM_FAT_E_NAME;
    bm_file_t d, x;
    if (fat_find_nl(dir, &d)) return BM_FAT_E_NOTFOUND;
    if (!d.is_dir) return BM_FAT_E_TYPE;
    int r = lookup_in(&d, name, &x);
    if (r == 0) return BM_FAT_E_EXISTS;
    if (r != BM_FAT_E_NOTFOUND) return r;
    uint32_t c = 0;
    uint64_t size = 0;
    if (is_dir) {
        c = alloc_one();
        if (!c) return BM_FAT_E_FULL;
        if (zero_cluster(c)) return BM_FAT_E_IO;
        if (f_exfat) size = cbytes();             /* exFAT directories: no dot entries, a length */
        else {
            uint8_t *s = load(clus_lba(c));
            if (!s) return BM_FAT_E_IO;
            for (int k = 0; k < 2; k++) {
                uint8_t *e = s + k * 32;
                memset(e, ' ', 11);
                e[0] = '.'; if (k) e[1] = '.';
                e[11] = 0x10;
                uint32_t cl = k ? d.clus : c;
                put16(e + 20, (uint16_t)(cl >> 16)); put16(e + 26, (uint16_t)cl);
                put16(e + 14, FAT_TIME); put16(e + 16, FAT_DATE); put16(e + 22, FAT_TIME); put16(e + 24, FAT_DATE);
            }
            sec_dirty = 1;
        }
    }
    r = add_entry(&d, name, is_dir ? 0x10 : 0x20, c, size, 0, out);
    if (r) { if (c) { chain_t ch = { c, 0, 0 }; free_chain(&ch); } flush(); return r; }
    fsinfo_unknown();
    return flush() ? BM_FAT_E_IO : 0;
}

/* data (NULL = zeros) at off .. off+len of the file, its chain grown as needed */
static int write_range(bm_file_t *f, uint64_t off, const uint8_t *data, uint32_t len)
{
    if (!len) return 0;
    uint32_t cb = cbytes();
    if (f->clus < 2) {
        uint32_t c = alloc_one();
        if (!c) return BM_FAT_E_FULL;
        f->clus = c; f->contig = 0;
    }
    /* a contiguous exFAT file that has to grow past its run becomes a chain */
    if (f->contig && off + len > (uint64_t)nclus_of(f->size) * cb && unrun(f)) return BM_FAT_E_IO;
    chain_t ch = chain_of_file(f);
    uint32_t to = (uint32_t)(off / cb), at = to;
    uint32_t c = pos_find(f, &at);
    for (; at < to; at++) {
        c = f->contig ? chain_next(&ch, c) : next_or_grow(c);
        if (!c || is_eoc(c)) return BM_FAT_E_FULL;
    }
    uint32_t o = (uint32_t)(off % cb);
    while (len) {
        uint32_t lba = clus_lba(c) + o / 512u, so = o % 512u;
        if (so == 0 && len >= 512u) {
            uint32_t k = (cb - o) / 512u;
            if (k > len / 512u) k = len / 512u;
            if (flush()) return BM_FAT_E_IO;
            if (sec_lba >= lba && sec_lba < lba + k) sec_lba = 0xffffffffu;
            if (data) { if (bm_sd_write(lba, k, data)) return BM_FAT_E_IO; data += k * 512u; }
            else if (zero_sectors(lba, k)) return BM_FAT_E_IO;
            len -= k * 512u; o += k * 512u;
        } else {
            uint32_t n = 512u - so;
            if (n > len) n = len;
            uint8_t *b = load(lba);
            if (!b) return BM_FAT_E_IO;
            if (data) { memcpy(b + so, data, n); data += n; }
            else memset(b + so, 0, n);
            sec_dirty = 1;
            len -= n; o += n;
        }
        if (len && o >= cb) {
            c = f->contig ? chain_next(&ch, c) : next_or_grow(c);
            if (!c || is_eoc(c)) return BM_FAT_E_FULL;
            o = 0; at++;
        }
    }
    pos_keep(f, at, c);
    return 0;
}

static int fat_write_at_nl(bm_file_t *f, uint64_t off, const void *data, uint32_t len)
{
    if (!f_ok || f->is_dir) return BM_FAT_E_TYPE;
    {   int e = entry_now(f); if (e) return e; }
    uint64_t end = off + len;
    if (!f_exfat && end > 0xffffffffull) return BM_FAT_E_FULL;   /* FAT32: 4 GB a file */
    int r = 0;
    while (!r && off > f->size) {                   /* a gap: zeros, in pieces */
        uint64_t gap = off - f->size;
        uint32_t n = gap > 0x40000000u ? 0x40000000u : (uint32_t)gap;
        r = write_range(f, f->size, NULL, n);
        if (!r) f->size += n;
    }
    if (!r) r = write_range(f, off, data, len);
    if (r) { set_entry(f); flush(); return r; }
    if (end > f->size) f->size = end;
    if (set_entry(f)) return BM_FAT_E_IO;
    fsinfo_unknown();
    return flush() ? BM_FAT_E_IO : 0;
}

/* v1.32: a new, empty exFAT file gets `size` bytes as one contiguous run
   (NoFatChain) - only bits in the allocation bitmap, no FAT chain and no data
   written. For a new hard disk: before, every cluster was chained and every
   sector zeroed one by one (hours for 2 GB, and the file system stayed locked
   meanwhile). The first `zero_bytes` are zeroed (RDB and partition start must
   not hold old data). Returns BM_FAT_E_FULL if there is no free run that long:
   then the caller grows the file the old way. */
static int fat_alloc_run_nl(bm_file_t *f, uint64_t size, uint32_t zero_bytes)
{
    if (!f_ok || f->is_dir || !f_exfat) return BM_FAT_E_TYPE;
    {   int e = entry_now(f); if (e) return e; }
    if (f->clus >= 2 || f->size) return BM_FAT_E_TYPE;
    uint32_t need = nclus_of(size);
    if (!need) return 0;
    uint32_t run = 0, start = 0;
    for (uint32_t c = 2; c < f_nclus; ) {
        uint32_t lba, by; uint8_t m;
        if (bmp_bit(c, &lba, &by, &m)) return BM_FAT_E_IO;
        uint8_t *sp = load(lba);
        if (!sp) return BM_FAT_E_IO;
        if (m == 1 && sp[by] == 0xff) { run = 0; c += 8; continue; }          /* a whole byte in use */
        if (m == 1 && sp[by] == 0 && c + 8 <= f_nclus) {                       /* a whole byte free */
            if (!run) start = c;
            run += 8; c += 8;
        } else if (sp[by] & m) { run = 0; c++; }
        else { if (!run) start = c; run++; c++; }
        if (run >= need) break;
    }
    if (run < need) return BM_FAT_E_FULL;
    for (uint32_t i = 0; i < need; i++)
        if (bmp_set(start + i, 1)) return BM_FAT_E_IO;
    if (f_free >= 0) f_free = f_free > need ? f_free - need : 0;
    f->clus = start; f->contig = 1; f->size = size;
    if (set_entry(f)) return BM_FAT_E_IO;
    if (flush()) return BM_FAT_E_IO;
    uint64_t z = zero_bytes < size ? zero_bytes : size;
    if (z && zero_sectors(clus_lba(start), (uint32_t)((z + 511u) / 512u))) return BM_FAT_E_IO;
    fsinfo_unknown();
    return 0;
}

static int fat_truncate_nl(bm_file_t *f, uint64_t size)
{
    if (!f_ok || f->is_dir) return BM_FAT_E_TYPE;
    {   int e = entry_now(f); if (e) return e; }
    if (size > f->size) return fat_write_at_nl(f, size, "", 0);
    uint32_t keep = nclus_of(size);
    if (f->contig) {
        uint32_t had = nclus_of(f->size);
        for (uint32_t i = keep; i < had; i++) free_one(f->clus + i);
        if (!keep) { f->clus = 0; f->contig = 0; }
    } else if (!keep) {
        chain_t ch = chain_of_file(f);
        if (f->clus >= 2) free_chain(&ch);
        f->clus = 0;
    } else {
        uint32_t c = f->clus;
        for (uint32_t i = 1; i < keep && !is_eoc(c); i++) c = fat_get(c);
        if (!is_eoc(c)) {
            uint32_t tail = fat_get(c);
            fat_set(c, f_exfat ? EOC : 0x0fffffffu);
            chain_t ch = { tail, 0, 0 };
            free_chain(&ch);
        }
    }
    f->size = size;
    if (set_entry(f)) return BM_FAT_E_IO;
    fsinfo_unknown();
    return flush() ? BM_FAT_E_IO : 0;
}

static int fat_rewrite_nl(bm_file_t *f, const void *data, uint32_t len)
{
    if (!f_ok || f->is_dir) return -1;
    int r = fat_truncate_nl(f, 0);
    if (!r && len) r = fat_write_at_nl(f, 0, data, len);
    return r;
}

static int fat_delete_nl(const char *path)
{
    bm_file_t f;
    if (!f_ok) return BM_FAT_E_IO;
    if (fat_find_nl(path, &f)) return BM_FAT_E_NOTFOUND;
    if (!f.dirent_lba) return BM_FAT_E_TYPE;           /* the root */
    if (f.is_dir && !dir_empty(&f)) return BM_FAT_E_NOTEMPTY;
    int r = mark_deleted(&f);
    if (r) return r;
    if (f.clus >= 2) {
        chain_t ch = f.is_dir ? chain_of_dir(&f) : chain_of_file(&f);
        free_chain(&ch);
    }
    fsinfo_unknown();
    return flush() ? BM_FAT_E_IO : 0;
}

static int fat_rename_nl(const char *from, const char *todir, const char *name)
{
    bm_file_t f, d, x, nf;
    if (!f_ok) return BM_FAT_E_IO;
    if (!name_ok(name)) return BM_FAT_E_NAME;
    if (fat_find_nl(from, &f)) return BM_FAT_E_NOTFOUND;
    if (!f.dirent_lba) return BM_FAT_E_TYPE;
    if (fat_find_nl(todir, &d)) return BM_FAT_E_NOTFOUND;
    if (!d.is_dir) return BM_FAT_E_TYPE;
    int r = lookup_in(&d, name, &x);
    if (r == 0 && !(x.dirent_lba == f.dirent_lba && x.dirent_off == f.dirent_off)) return BM_FAT_E_EXISTS;
    if (r && r != BM_FAT_E_NOTFOUND) return r;
    /* the new entry only takes free slots (or grows the directory):
       f's own slots stay where they are */
    r = add_entry(&d, name, f.attr, f.clus, f.is_dir && !f_exfat ? 0 : f.size, f.contig, &nf);
    if (r) { flush(); return r; }
    if (f_exfat && d.clus == f.dir_clus) {        /* the directory may have changed shape */
        chain_t dch = chain_of_dir(&d);
        fill_parent(&f, &dch, d.clus);
    }
    r = mark_deleted(&f);
    if (r) return r;
    if (!f_exfat && f.is_dir && d.clus != f.dir_clus && f.clus >= 2) {   /* its ".." points to the new parent */
        uint8_t *s = load(clus_lba(f.clus));
        if (s && s[32] == '.' && s[33] == '.') {
            put16(s + 32 + 20, (uint16_t)(d.clus >> 16)); put16(s + 32 + 26, (uint16_t)d.clus);
            sec_dirty = 1;
        }
    }
    return flush() ? BM_FAT_E_IO : 0;
}

/* v1.57: the volume's name - exFAT's label entry (0x83), FAT32's label
   entry in the root (attribute 0x08), else the boot sector's. Latin-1. */
static int fat_label_nl(char *out, int max)
{
    out[0] = 0;
    if (!f_ok || max < 2) return -1;
    chain_t rc = { f_root, 0, 0 };
    int n = 0;
    for (uint32_t c = f_root, k = 0; !is_eoc(c) && k < 4 && !n; c = chain_next(&rc, c), k++)
        for (uint32_t si = 0; si < f_spc && !n; si++) {
            uint8_t *d = load(clus_lba(c) + si);
            if (!d) return -1;
            for (int off = 0; off < 512 && !n; off += 32) {
                const uint8_t *e = d + off;
                if (e[0] == 0) { si = f_spc; k = 4; break; }
                if (f_exfat && e[0] == 0x83) {
                    int len = e[1] > 11 ? 11 : e[1];
                    for (int i = 0; i < len && n < max - 1; i++) { uint16_t u = le16(e + 2 + 2 * i); out[n++] = u < 256 ? (char)u : '_'; }
                } else if (!f_exfat && e[0] != 0xe5 && e[11] != 0x0f && (e[11] & 0x08)) {
                    for (int i = 0; i < 11 && n < max - 1; i++) out[n++] = (char)e[i];
                }
            }
        }
    if (!n && !f_exfat) {                         /* the boot sector's label */
        uint8_t *b = load(f_part);
        if (b) for (int i = 0; i < 11 && n < max - 1; i++) out[n++] = (char)b[71 + i];
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
    if (n == 11 && !memcmp(out, "NO NAME    ", 11)) out[0] = 0;
    if (!strcmp(out, "NO NAME")) out[0] = 0;
    return 0;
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
int bm_fat_is_exfat(void) { return f_ok && f_exfat; }
int bm_fat_find(const char *path, bm_file_t *out) { fat_lock(); int r = fat_find_nl(path, out); fat_unlock(); return r; }
int bm_fat_list(const char *dir, int (*cb)(const bm_file_t *f, void *ctx), void *ctx)
{ fat_lock(); int r = fat_list_nl(dir, cb, ctx); fat_unlock(); return r; }
int bm_fat_list_dir(const bm_file_t *d, int (*cb)(const bm_file_t *f, void *ctx), void *ctx)
{
    if (!d->is_dir) return -1;
    fat_lock(); int r = f_ok ? walk_all(d, cb, ctx, 0) : -1; fat_unlock(); return r;
}
int bm_fat_read(const bm_file_t *f, void *buf, uint32_t max) { fat_lock(); int r = fat_read_nl(f, buf, max); fat_unlock(); return r; }
int bm_fat_read_at(const bm_file_t *f, uint64_t off, void *buf, uint32_t len)
{ fat_lock(); int r = fat_read_at_nl(f, off, buf, len); fat_unlock(); return r; }
int bm_fat_runs(const bm_file_t *f, uint32_t *start, uint32_t *count, int max)
{ fat_lock(); int r = fat_runs_nl(f, start, count, max); fat_unlock(); return r; }
int bm_fat_rewrite(bm_file_t *f, const void *data, uint32_t len) { fat_lock(); int r = fat_rewrite_nl(f, data, len); fat_unlock(); return r; }
void bm_fat_invalidate(void) { fat_lock(); fat_invalidate_nl(); fat_unlock(); }
int bm_fat_create(const char *dir, const char *name, int is_dir, bm_file_t *out)
{ fat_lock(); int r = fat_create_nl(dir, name, is_dir, out); fat_unlock(); return r; }
int bm_fat_write_at(bm_file_t *f, uint64_t off, const void *data, uint32_t len)
{ fat_lock(); int r = fat_write_at_nl(f, off, data, len); fat_unlock(); return r; }
int bm_fat_truncate(bm_file_t *f, uint64_t size) { fat_lock(); int r = fat_truncate_nl(f, size); fat_unlock(); return r; }
int bm_fat_alloc_run(bm_file_t *f, uint64_t size, uint32_t zero_bytes) { fat_lock(); int r = fat_alloc_run_nl(f, size, zero_bytes); fat_unlock(); return r; }
int bm_fat_mend(bm_file_t *f) { fat_lock(); int r = fat_mend_nl(f); fat_unlock(); return r; }
int bm_fat_delete(const char *path) { fat_lock(); int r = fat_delete_nl(path); fat_unlock(); return r; }
int bm_fat_rename(const char *from, const char *todir, const char *name)
{ fat_lock(); int r = fat_rename_nl(from, todir, name); fat_unlock(); return r; }
int bm_fat_space(uint64_t *total, uint64_t *freeb)
{ fat_lock(); int r = fat_space_nl(total, freeb); fat_unlock(); return r; }
int bm_fat_label(char *out, int max) { fat_lock(); int r = fat_label_nl(out, max); fat_unlock(); return r; }
