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

#define RUN_MAX 1024

struct unit {
    char      file[96];       /* "amiga/hdf/work.hdf" */
    uint32_t  blocks;
    int       readonly;
    int       nrun;
    uint32_t *start, *count;
    struct bmhd_unit info;
};

static struct unit units[BMHD_UNITS];
static int nunits;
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
    if (bm_fat_find(u->file, &f) || f.is_dir || f.size < 512u * 64u) {
        kprintf("[BM-HD] %s: not found in amiga/hdf (or too small)\n", name);
        return -3;
    }
    u->start = tlsf_malloc(tlsf, RUN_MAX * sizeof(uint32_t));
    u->count = tlsf_malloc(tlsf, RUN_MAX * sizeof(uint32_t));
    if (!u->start || !u->count) return -4;
    u->nrun = bm_fat_runs(&f, u->start, u->count, RUN_MAX);
    if (u->nrun <= 0) {
        kprintf("[BM-HD] %s: cannot map its sectors (%d)\n", name, u->nrun);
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
    nunits = 0;
    if (!t) return;
    for (const char *p = t; *p; ) {
        const char *le = p;
        while (*le && *le != '\n') le++;
        const char *q = p;
        while (q < le && (*q == ' ' || *q == '\t')) q++;
        int old = 0, k = 0;
        if (ieqn(q, "hardfile2=", 10)) k = 10;
        else if (ieqn(q, "hardfile=", 9)) { k = 9; old = 1; }
        if (k) {
            const char *v = q + k, *e = le;
            while (e > v && (e[-1] == '\r' || e[-1] == ' ')) e--;
            parse_line(v, (int)(e - v), old);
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

void bm_hd_service(void)
{
    volatile struct bmhd_shared *s = __atomic_load_n(&page, __ATOMIC_ACQUIRE);
    if (!s || s->state != BMHD_REQ) return;
    __asm__ volatile("dmb ish" ::: "memory");
    s->state = BMHD_BUSY;
    uint32_t seq = s->seq, cmd = s->cmd, un = s->unit, lba = s->lba, n = s->count;
    int32_t res;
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
