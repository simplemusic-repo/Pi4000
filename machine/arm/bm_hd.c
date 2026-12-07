/* bm_hd.c — BM-Amiga: hard disk images for the Amiga (see bm_hd.h).
 *
 * At boot the .uae's hardfile lines are resolved to files in amiga/hdf and
 * each file's place on the card is noted as runs of sectors. From then on
 * the FAT is never touched again for them: a request from the Amiga is a
 * sector number inside the image, which maps straight to card sectors. The
 * image's size never changes, so writing into it is safe for the FAT too.
 *
 * SPDX-License-Identifier: MIT
 */
#include "bm_hd.h"
#include "bm_fat.h"
#include "bm_sd.h"
#include <stddef.h>
#include <string.h>
#include <support.h>
#include <tlsf.h>
#include <mmu.h>
#include <A64.h>

extern void *tlsf;

#define RUN_MAX 4096            /* folder files; images get exactly what they need */

struct unit {
    char      file[96];       /* "amiga/hdf/work.hdf", or the folder "amiga/hdd/Work" */
    int       folder;
    uint32_t  blocks;
    int       readonly;
    int       nrun;
    uint32_t *start, *count;
    struct bmhd_unit info;
};

static struct unit units[BMHD_UNITS];
static int nunits;
static int hd_lines;                 /* drive lines found in the .uae */
static int hd_err, hd_err_unit = -1; /* why the last one could not be used */
enum { HE_NOTFOUND = 1, HE_MAP, HE_MEM, HE_NOFOLDER, HE_SMALL };
static volatile struct bmhd_shared *page;   /* kernel's view, uncached */

/* ---- .uae parsing ------------------------------------------------------- */

static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int ieqn(const char *a, const char *b, int n)
{
    for (int i = 0; i < n; i++) { if (lc(a[i]) != lc(b[i])) return 0; if (!a[i]) return 1; }
    return 1;
}
static int num(const char *s, int n)
{
    int v = 0, neg = 0, i = 0;
    while (i < n && s[i] == ' ') i++;
    if (i < n && s[i] == '-') { neg = 1; i++; }
    for (; i < n && s[i] >= '0' && s[i] <= '9'; i++) v = v * 10 + (s[i] - '0');
    return neg ? -v : v;
}
static void scopy(char *d, const char *s, int n, int max)
{
    int i = 0;
    for (; i < n && s[i] && i < max - 1; i++) d[i] = s[i];
    d[i] = 0;
}

/* the file name a path ends in, any OS notation */
static const char *base_of(const char *p, int n, int *bn)
{
    int b = 0;
    for (int i = 0; i < n; i++) if (p[i] == '/' || p[i] == '\\' || p[i] == ':') b = i + 1;
    *bn = n - b;
    return p + b;
}

static int add_unit(const char *dos, int dosn, const char *path, int pathn, int ro,
                    int secs, int surf, int res, int bootpri)
{
    if (nunits >= (int)BMHD_UNITS) return -1;
    struct unit *u = &units[nunits];
    memset(u, 0, sizeof *u);
    int bn;
    const char *b = base_of(path, pathn, &bn);
    char name[64];
    scopy(name, b, bn, sizeof name);
    if (!name[0]) return -2;
    if (pathn > 10 && ieqn(path, "amiga/hdf/", 10)) scopy(u->file, path, pathn, sizeof u->file);
    else {                                   /* any other path: that name in amiga/hdf */
        memcpy(u->file, "amiga/hdf/", 10);
        scopy(u->file + 10, name, (int)strlen(name), (int)sizeof u->file - 10);
    }
    bm_file_t f;
    int dn = dosn > 2 && (dos[2] >= '0' && dos[2] <= '9') ? dos[2] - '0' : nunits;
    if (bm_fat_find(u->file, &f) || f.is_dir) {
        kprintf("[BM-HD] %s: not found\n", u->file);
        hd_err = HE_NOTFOUND; hd_err_unit = dn;
        return -3;
    }
    if (f.size < 512u * 64u) { hd_err = HE_SMALL; hd_err_unit = dn; return -3; }
    int nr = bm_fat_runs(&f, NULL, NULL, 0);          /* how many pieces, then room for them */
    if (nr <= 0) { kprintf("[BM-HD] %s: cannot map its sectors (%d)\n", u->file, nr); hd_err = HE_MAP; hd_err_unit = dn; return -5; }
    u->start = tlsf_malloc(tlsf, (uint32_t)nr * sizeof(uint32_t));
    u->count = tlsf_malloc(tlsf, (uint32_t)nr * sizeof(uint32_t));
    if (!u->start || !u->count) { hd_err = HE_MEM; hd_err_unit = dn; return -4; }
    u->nrun = bm_fat_runs(&f, u->start, u->count, nr);
    if (u->nrun <= 0) {
        kprintf("[BM-HD] %s: cannot map its sectors (%d)\n", u->file, u->nrun);
        hd_err = HE_MAP; hd_err_unit = dn;
        return -5;
    }
    u->blocks = f.size / 512u;
    u->readonly = ro;
    u->info.present = 1;
    u->info.readonly = (uint32_t)ro;
    u->info.blocks = u->blocks;
    u->info.bootpri = bootpri;
    u->info.sectors = secs > 0 ? (uint32_t)secs : 0;
    u->info.surfaces = surf > 0 ? (uint32_t)surf : 0;
    u->info.reserved = res > 0 ? (uint32_t)res : 0;
    if (dosn > 0) scopy(u->info.dosname, dos, dosn, sizeof u->info.dosname);
    else { memcpy(u->info.dosname, "DH0", 4); u->info.dosname[2] = (char)('0' + nunits); }
    kprintf("[BM-HD] unit %d: %s as %s, %u sectors in %d run(s)%s\n", nunits, u->file,
            u->info.dosname, u->blocks, u->nrun, ro ? ", read-only" : "");
    nunits++;
    return 0;
}

/* a folder of amiga/hdd as a drive: filesystem2=rw,DH0:Work:amiga/hdd/Work,0 */
static int add_folder(const char *dos, int dosn, const char *vol, int voln,
                      const char *path, int pathn, int bootpri)
{
    if (nunits >= (int)BMHD_UNITS) return -1;
    struct unit *u = &units[nunits];
    memset(u, 0, sizeof *u);
    int bn;
    const char *b = base_of(path, pathn, &bn);
    if (pathn > 10 && ieqn(path, "amiga/hdd/", 10)) scopy(u->file, path, pathn, sizeof u->file);
    else {
        memcpy(u->file, "amiga/hdd/", 10);
        scopy(u->file + 10, b, bn, (int)sizeof u->file - 10);
    }
    bm_file_t f;
    if (bm_fat_find(u->file, &f) || !f.is_dir) {
        kprintf("[BM-HD] %s: no such folder\n", u->file);
        hd_err = HE_NOFOLDER;
        hd_err_unit = dosn > 2 && dos[2] >= '0' && dos[2] <= '9' ? dos[2] - '0' : nunits;
        return -3;
    }
    u->folder = 1;
    u->readonly = 1;                         /* for now: folders are read-only */
    u->info.present = 1;
    u->info.readonly = 1;
    u->info.flags = BMHD_UF_FOLDER;
    u->info.bootpri = bootpri;
    if (dosn > 0) scopy(u->info.dosname, dos, dosn, sizeof u->info.dosname);
    else { memcpy(u->info.dosname, "DH0", 4); u->info.dosname[2] = (char)('0' + nunits); }
    if (voln > 0) scopy(u->info.volname, vol, voln, sizeof u->info.volname);
    else scopy(u->info.volname, b, bn, sizeof u->info.volname);
    kprintf("[BM-HD] unit %d: folder %s as %s (%s:)\n", nunits, u->file, u->info.dosname, u->info.volname);
    nunits++;
    return 0;
}

static void parse_fs_line(const char *v, int n)
{
    int c1 = 0;                                  /* access */
    while (c1 < n && v[c1] != ',') c1++;
    if (c1 >= n) return;
    int last = n;                                /* bootpri after the last comma */
    while (last > c1 && v[last - 1] != ',') last--;
    int bootpri = 0, end = n;
    if (last > c1 + 1) { bootpri = num(v + last, n - last); end = last - 1; }
    const char *d = v + c1 + 1;
    int dn = end - (c1 + 1);
    int a = 0;
    while (a < dn && d[a] != ':') a++;           /* DH0 */
    if (a >= dn) return;
    int b2 = a + 1;
    while (b2 < dn && d[b2] != ':') b2++;        /* Volume */
    if (b2 >= dn) return;
    add_folder(d, a, d + a + 1, b2 - a - 1, d + b2 + 1, dn - b2 - 1, bootpri);
}

/* hardfile2=rw,DH0:C:\Amiga\work.hdf,32,1,2,512,0,,uae0     (WinUAE)
   hardfile=rw,32,1,2,512,work.hdf                            (old UAE)  */
static void parse_line(const char *v, int n, int old)
{
    const char *f[16];
    int fl[16], nf = 0, s = 0;
    for (int i = 0; i <= n && nf < 16; i++)
        if (i == n || v[i] == ',') { f[nf] = v + s; fl[nf] = i - s; nf++; s = i + 1; }
    if (nf < 2) return;
    int ro = ieqn(f[0], "ro", 2);
    if (old) {
        if (nf < 6) return;
        add_unit(NULL, 0, f[5], (int)(v + n - f[5]), ro,
                 num(f[1], fl[1]), num(f[2], fl[2]), num(f[3], fl[3]), 0);
        return;
    }
    /* access, then "DEV:path" (the path may itself hold commas), then 7 fields */
    if (nf < 9) return;
    int last = nf - 7;                       /* fields 1 .. last-1 are DEV:path */
    const char *dp = f[1];
    int dpn = (int)(f[last - 1] + fl[last - 1] - dp);
    int c = 0;
    while (c < dpn && dp[c] != ':') c++;
    if (c >= dpn) return;
    add_unit(dp, c, dp + c + 1, dpn - c - 1, ro,
             num(f[last], fl[last]), num(f[last + 1], fl[last + 1]),
             num(f[last + 2], fl[last + 2]), num(f[last + 4], fl[last + 4]));
}

void bm_hd_boot(const char *t)
{
    nunits = 0; hd_lines = 0; hd_err = 0;
    if (!t) return;
    for (const char *p = t; *p; ) {
        const char *le = p;
        while (*le && *le != '\n') le++;
        const char *q = p;
        while (q < le && (*q == ' ' || *q == '\t')) q++;
        int old = 0, k = 0, fs = 0;
        if (ieqn(q, "hardfile2=", 10)) k = 10;
        else if (ieqn(q, "hardfile=", 9)) { k = 9; old = 1; }
        else if (ieqn(q, "filesystem2=", 12)) { k = 12; fs = 1; }
        if (k) {
            const char *v = q + k, *e = le;
            while (e > v && (e[-1] == '\r' || e[-1] == ' ')) e--;
            hd_lines++;
            if (fs) parse_fs_line(v, (int)(e - v));
            else parse_line(v, (int)(e - v), old);
        }
        p = *le ? le + 1 : le;
    }
}

const char *bm_hd_unit_file(int u)
{
    if (u < 0 || u >= nunits) return "";
    return units[u].file + 10;
}

/* ---- the page ----------------------------------------------------------- */

uint32_t bm_hd_map(uint32_t map_base, uint32_t off)
{
    uint32_t size = (sizeof(struct bmhd_shared) + 4095u) & ~4095u;
    void *mem = tlsf_malloc_aligned(tlsf, size, 4096);
    if (!mem) { kprintf("[BM-HD] no memory for the page\n"); return 0; }
    uintptr_t phys = mmu_virt2phys((uintptr_t)mem);
    if (phys == (uintptr_t)-1) return 0;
    arm_flush_cache((uintptr_t)mem, size);
    mmu_map(phys, (uintptr_t)mem, size, MMU_ACCESS | MMU_ISHARE | MMU_ATTR_UNCACHED, 0);
    mmu_map(phys, map_base + off, size, MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_ATTR_UNCACHED, 0);
    __asm__ volatile("dsb ish; isb" ::: "memory");
    volatile struct bmhd_shared *s = mem;
    memset((void *)mem, 0, size);
    s->version = BMHD_VERSION;
    s->units = (uint32_t)nunits;
    s->bufbytes = BMHD_BUF;
    for (int i = 0; i < nunits; i++)
        memcpy((void *)&s->unit_info[i], &units[i].info, sizeof units[i].info);
    s->state = BMHD_IDLE;
    __asm__ volatile("dmb ish" ::: "memory");
    s->magic = BMHD_MAGIC;
    __atomic_store_n(&page, s, __ATOMIC_RELEASE);
    kprintf("[BM-HD] page at 68k %08x, %d unit(s)\n", map_base + off, nunits);
    return map_base + off;
}

/* image sectors lba .. lba+n-1 to/from the card, run by run */
static int xfer(struct unit *u, uint32_t lba, uint32_t n, uint8_t *buf, int wr)
{
    uint32_t base = 0;
    for (int r = 0; r < u->nrun && n; r++) {
        uint32_t len = u->count[r];
        if (lba < base + len) {
            uint32_t in = lba - base, k = len - in;
            if (k > n) k = n;
            int rc = wr ? bm_sd_write(u->start[r] + in, k, buf) : bm_sd_read(u->start[r] + in, k, buf);
            if (rc) return rc;
            buf += k * 512u; lba += k; n -= k;
        }
        base += len;
    }
    return n ? -30 : 0;
}


/* ---- folder drives: objects by path ---------------------------------------
   A key names one file or directory (its path on the card); the Amiga's
   locks and file handles hold keys. Paths compare case-blind, as FAT and
   AmigaDOS both do. */
#define OBJ_MAX   8192
#define OBJ_PATH  232
#define HASH_N    4096
struct obj { uint32_t next; uint16_t unit; uint8_t isdir, pad; uint32_t size; char path[OBJ_PATH]; };
static struct obj *objs;            /* objs[key - 1] */
static uint32_t nobj, *hash_head;
static uint8_t *stage;              /* cached staging for file reads */

static uint32_t phash(const char *p)
{
    uint32_t h = 2166136261u;
    for (; *p; p++) h = (h ^ (uint8_t)lc(*p)) * 16777619u;
    return h % HASH_N;
}
static int ieq_str(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) if (lc(*a) != lc(*b)) return 0;
    return !*a && !*b;
}
static uint32_t obj_get(int unit, const char *path, int isdir, uint32_t size)
{
    if (!objs) {
        objs = tlsf_malloc(tlsf, OBJ_MAX * sizeof *objs);
        hash_head = tlsf_malloc(tlsf, HASH_N * sizeof *hash_head);
        stage = tlsf_malloc(tlsf, BMHD_BUF + 1024);
        if (!objs || !hash_head || !stage) { objs = NULL; return 0; }
        memset(hash_head, 0, HASH_N * sizeof *hash_head);
    }
    uint32_t h = phash(path);
    for (uint32_t k = hash_head[h]; k; k = objs[k - 1].next)
        if (objs[k - 1].unit == unit && ieq_str(objs[k - 1].path, path)) {
            objs[k - 1].size = size; objs[k - 1].isdir = (uint8_t)isdir;
            return k;
        }
    if (nobj >= OBJ_MAX || strlen(path) >= OBJ_PATH) return 0;
    struct obj *o = &objs[nobj++];
    o->unit = (uint16_t)unit; o->isdir = (uint8_t)isdir; o->size = size;
    scopy(o->path, path, (int)strlen(path), OBJ_PATH);
    o->next = hash_head[h];
    hash_head[h] = nobj;
    return nobj;
}
static struct obj *obj_at(uint32_t key, int unit)
{
    if (!key || key > nobj || objs[key - 1].unit != unit) return NULL;
    return &objs[key - 1];
}

/* 6 Dec 2026, as AmigaDOS days since 1 Jan 1978: one date for everything */
#define FS_DAYS 17883u

static void info_out(volatile struct bmhd_fsinfo *fi, uint32_t key, int type, uint32_t size, const char *name)
{
    fi->key = key; fi->type = (uint32_t)type; fi->size = size;
    fi->days = FS_DAYS; fi->mins = 12 * 60; fi->ticks = 0;
    int i = 0;
    for (; name[i] && i < 107; i++) fi->name[i] = name[i];
    fi->name[i] = 0;
}

static const char *last_comp(const char *p)
{
    const char *b = p;
    for (; *p; p++) if (*p == '/') b = p + 1;
    return b;
}

/* parent key (0 = the unit's root) + an AmigaDOS name ("a/b", "/x", "Vol:c") */
static int32_t fs_lookup(int un, uint32_t parent, const char *name, volatile struct bmhd_fsinfo *fi)
{
    struct unit *u = &units[un];
    char path[OBJ_PATH + 8];
    int rootlen = (int)strlen(u->file);
    const char *colon = NULL;
    for (const char *q = name; *q; q++) if (*q == ':') colon = q;
    if (colon || !parent) { scopy(path, u->file, rootlen, sizeof path); if (colon) name = colon + 1; }
    else {
        struct obj *o = obj_at(parent, un);
        if (!o) return -1;
        scopy(path, o->path, (int)strlen(o->path), sizeof path);
    }
    while (*name) {
        const char *e = name;
        while (*e && *e != '/') e++;
        int n = (int)(e - name);
        int pl = (int)strlen(path);
        if (n == 0) {                            /* "/": one up, never above the root */
            if (pl <= rootlen) return -2;
            char *q = path + pl;
            while (q > path && *q != '/') q--;
            *q = 0;
        } else {
            if (pl + 1 + n >= OBJ_PATH) return -3;
            path[pl] = '/';
            scopy(path + pl + 1, name, n, (int)sizeof path - pl - 1);
        }
        name = *e ? e + 1 : e;
    }
    if ((int)strlen(path) <= rootlen) {
        uint32_t k = obj_get(un, u->file, 1, 0);
        info_out(fi, k, 3, 0, u->info.volname);
        return (int32_t)k;
    }
    bm_file_t f;
    if (bm_fat_find(path, &f)) return -4;
    uint32_t k = obj_get(un, path, f.is_dir, f.size);
    if (!k) return -5;
    info_out(fi, k, f.is_dir ? 1 : 2, f.size, f.name[0] ? f.name : last_comp(path));
    return (int32_t)k;
}

/* the entries of one directory, kept while it is being listed */
#define DC_MAX 4096
struct dent { char name[96]; uint32_t size; uint8_t isdir; };
static struct dent *dcache;
static uint32_t dcache_key;
static int dcache_n;
static int dc_cb(const bm_file_t *f, void *v)
{
    (void)v;
    if (dcache_n >= DC_MAX) return 1;
    struct dent *d = &dcache[dcache_n++];
    scopy(d->name, f->name, (int)strlen(f->name), sizeof d->name);
    d->size = f->size;
    d->isdir = f->is_dir;
    return 0;
}
static int32_t fs_next(int un, uint32_t key, uint32_t index, volatile struct bmhd_fsinfo *fi)
{
    struct obj *o = obj_at(key, un);
    if (!o || !o->isdir) return -1;
    if (!dcache) { dcache = tlsf_malloc(tlsf, DC_MAX * sizeof *dcache); if (!dcache) return -2; }
    if (dcache_key != key || index == 0) {
        bm_file_t d;
        dcache_key = 0; dcache_n = 0;
        if (bm_fat_find(o->path, &d) || !d.is_dir) return -3;
        if (bm_fat_list_dir(&d, dc_cb, NULL) < 0) return -4;
        dcache_key = key;
    }
    if ((int)index >= dcache_n) return -10;     /* no more entries */
    struct dent *e = &dcache[index];
    info_out(fi, 0, e->isdir ? 1 : 2, e->size, e->name);
    return (int32_t)index;
}

/* a file's sectors, for the last few files read */
#define RC_N 8
struct runs { uint32_t key; int n; uint32_t start[RUN_MAX], count[RUN_MAX]; };
static struct runs *rcache;
static int rc_next;
static struct runs *runs_for(struct obj *o, uint32_t key)
{
    if (!rcache) { rcache = tlsf_malloc(tlsf, RC_N * sizeof *rcache); if (!rcache) return NULL; memset(rcache, 0, RC_N * sizeof *rcache); }
    for (int i = 0; i < RC_N; i++) if (rcache[i].key == key) return &rcache[i];
    bm_file_t f;
    if (bm_fat_find(o->path, &f) || f.is_dir) return NULL;
    struct runs *r = &rcache[rc_next];
    rc_next = (rc_next + 1) % RC_N;
    r->key = 0;
    r->n = f.size ? bm_fat_runs(&f, r->start, r->count, RUN_MAX) : 0;
    if (r->n < 0) return NULL;
    o->size = f.size;
    r->key = key;
    return r;
}
static int32_t fs_read(int un, uint32_t key, uint32_t off, uint32_t len, volatile uint8_t *out)
{
    struct obj *o = obj_at(key, un);
    if (!o || o->isdir) return -1;
    struct runs *r = runs_for(o, key);
    if (!r) return -2;
    if (off >= o->size) return 0;
    if (len > o->size - off) len = o->size - off;
    if (len > BMHD_BUF - 512) len = BMHD_BUF - 512;
    uint32_t s0 = off / 512u, s1 = (off + len + 511u) / 512u, n = s1 - s0, base = 0, got = 0;
    for (int i = 0; i < r->n && got < n; i++) {
        uint32_t c = r->count[i];
        if (s0 + got < base + c) {
            uint32_t in = s0 + got - base, k = c - in;
            if (k > n - got) k = n - got;
            if (bm_sd_read(r->start[i] + in, k, stage + got * 512u)) return -3;
            got += k;
        }
        base += c;
    }
    if (got < n) return -4;
    memcpy((void *)out, stage + (off % 512u), len);
    return (int32_t)len;
}

static int32_t fs_parent(int un, uint32_t key)
{
    struct obj *o = obj_at(key, un);
    if (!o) return -1;
    int rootlen = (int)strlen(units[un].file);
    if ((int)strlen(o->path) <= rootlen) return 0;   /* the root has none */
    char p[OBJ_PATH];
    scopy(p, o->path, (int)strlen(o->path), sizeof p);
    char *q = p + strlen(p);
    while (q > p && *q != '/') q--;
    *q = 0;
    return (int32_t)obj_get(un, p, 1, 0);
}

void bm_hd_service(void)
{
    volatile struct bmhd_shared *s = __atomic_load_n(&page, __ATOMIC_ACQUIRE);
    if (!s || s->state != BMHD_REQ) return;
    __asm__ volatile("dmb ish" ::: "memory");
    s->state = BMHD_BUSY;
    uint32_t seq = s->seq, cmd = s->cmd, un = s->unit, lba = s->lba, n = s->count;
    int32_t res;
    volatile struct bmhd_fsinfo *fi = (volatile struct bmhd_fsinfo *)s->data;
    if (un < (uint32_t)nunits && units[un].folder) {
        switch (cmd) {
        case BMHD_FS_LOOKUP: {
            char nm[256];
            int i = 0;
            for (; i < 255 && s->data[i]; i++) nm[i] = (char)s->data[i];
            nm[i] = 0;
            res = fs_lookup((int)un, lba, nm, fi);
            break;
        }
        case BMHD_FS_EXAMINE: {
            struct obj *o = obj_at(lba, (int)un);
            if (!o) { res = -1; break; }
            int root = strlen(o->path) <= strlen(units[un].file);
            info_out(fi, lba, root ? 3 : o->isdir ? 1 : 2, o->size,
                     root ? units[un].info.volname : last_comp(o->path));
            res = (int32_t)lba;
            break;
        }
        case BMHD_FS_NEXT:   res = fs_next((int)un, lba, n, fi); break;
        case BMHD_FS_READ:   res = fs_read((int)un, lba, s->arg, n, s->data); break;
        case BMHD_FS_PARENT: res = fs_parent((int)un, lba); break;
        default:             res = -9; break;
        }
        s->result = (uint32_t)res;
        s->completed = seq;
        __asm__ volatile("dmb ish" ::: "memory");
        s->state = BMHD_DONE;                    /* folder results carry their own errors */
        __asm__ volatile("dsb ish; sev" ::: "memory");
        return;
    }
    if (un >= (uint32_t)nunits) res = -1;
    else if (n == 0 || n > BMHD_BUF / 512u || lba >= units[un].blocks || n > units[un].blocks - lba) res = -2;
    else if (cmd == BMHD_WRITE && units[un].readonly) res = -3;
    else if (cmd != BMHD_READ && cmd != BMHD_WRITE) res = -4;
    else {
        int rc = xfer(&units[un], lba, n, (uint8_t *)s->data, cmd == BMHD_WRITE);
        res = rc ? -10 + rc : (int32_t)n;
    }
    s->result = (uint32_t)res;
    s->completed = seq;
    __asm__ volatile("dmb ish" ::: "memory");
    s->state = res < 0 ? BMHD_ERROR : BMHD_DONE;
    __asm__ volatile("dsb ish; sev" ::: "memory");
}

/* F11 -> LAUFWERKE -> TREIBER: what came of the drives at this start.
   bmhd.device writes reserved[1]: 0x8000 | drives mounted, once it ran. */
void bm_hd_status(char *buf, int n, int en)
{
    const char *t;
    char tmp[40];
    volatile struct bmhd_shared *s = page;
    if (hd_err && hd_err_unit >= 0 && (!nunits || 1)) {
        static const char *const de[] = { "", "NICHT GEFUNDEN", "NICHT LESBAR", "KEIN SPEICHER", "ORDNER FEHLT", "ZU KLEIN" };
        static const char *const enm[] = { "", "NOT FOUND", "UNREADABLE", "NO MEMORY", "NO FOLDER", "TOO SMALL" };
        int k = 0;
        tmp[k++] = 'D'; tmp[k++] = 'H'; tmp[k++] = (char)('0' + (hd_err_unit & 7)); tmp[k++] = ':'; tmp[k++] = ' ';
        const char *a = (en ? enm : de)[hd_err < 6 ? hd_err : 0];
        while (*a && k < 38) tmp[k++] = *a++;
        tmp[k] = 0;
        t = tmp;
    }
    else if (!nunits) t = !hd_lines ? (en ? "NO DRIVE IN THE .UAE" : "KEIN LAUFWERK IN .UAE")
                                    : (en ? "NO DRIVES" : "KEINE LAUFWERKE");
    else if (!s) t = en ? "ROM BOARD NOT MAPPED" : "ROM-KARTE FEHLT";
    else if (!(s->reserved[1] & 0x8000u)) t = en ? "DRIVER DID NOT START" : "TREIBER NICHT GESTARTET";
    else {
        unsigned m = s->reserved[1] & 0xffu;
        int k = 0;
        tmp[k++] = (char)('0' + (m > 9 ? 9 : m));
        const char *a = en ? " MOUNTED" : " EINGEBUNDEN";
        while (*a && k < 38) tmp[k++] = *a++;
        tmp[k] = 0;
        t = tmp;
    }
    int i = 0;
    for (; t[i] && i < n - 1; i++) buf[i] = t[i];
    buf[i] = 0;
}
