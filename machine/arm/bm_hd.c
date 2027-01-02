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
#include "bm_chip_speed.h"
#include "bm_hd.h"
#include "bm_native.h"
#include "bm_hdfs.h"
extern uint32_t bm_usb_pass_map(uint32_t map_base, uint32_t off) __attribute__((weak));     /* Pi 3, usbamiga= */
extern void bm_native_reset(void) __attribute__((weak));    /* the tests on the PC have none */
#include "bm_fat.h"
#include "bm_sd.h"
#include "bm_usb.h"
#include "bm_fat_usb.h"
#include "bm_any.h"
#include <stddef.h>
#include <string.h>
#include <support.h>
#include <tlsf.h>
#include <mmu.h>
#include <A64.h>

extern void *tlsf;

#define RUN_MAX 4096            /* folder files; images get exactly what they need */

struct unit {
    char      file[224];      /* "amiga/hdf/work.hdf", "usb:amiga/hdf/work.hdf", or the folder "amiga/hdd/Work" */
    int       usb;            /* v2.05: on the stick */
    uint32_t  usb_gen, usb_id;  /* bm_usb.gen when it was there last; which stick */
    int       folder;
    uint32_t  blocks;
    int       readonly;
    int       nrun;
    uint32_t *start, *count;
    struct hdfs_file *fs;     /* v2.07: a plain image's file system from amiga/fs (bm_hdfs.h), and its type */
    uint32_t  fstype;
    struct bmhd_unit info;
};

static struct unit units[BMHD_UNITS + 1];   /* + v1.57 the USB stick (USBI) */
#define USBI ((int)BMHD_UNITS)
static void usbd_publish(volatile struct bmhd_shared *s);
static int nunits, nfold;              /* of them folders */
static int hd_lines;                 /* drive lines found in the .uae */
static int hd_err, hd_err_unit = -1; /* why the last one could not be used */
enum { HE_NOTFOUND = 1, HE_MAP, HE_MEM, HE_NOFOLDER, HE_SMALL, HE_NOFS };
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

#include "frf_hdgeom.h"
extern uint32_t bm_boot_fakeid;
extern int bm_boot_ntsc;                       /* bm_cfg.c */
static int hdgeom_usb;
static int hdgeom_rd(void *f, uint32_t block, uint8_t *b)
{
    return any_read_at(hdgeom_usb, f, (uint64_t)block * 512u, b, 512) == 512 ? 0 : -1;
}

/* the n of "DHn", else (or without a name) the drive's place */
static int dh_no(const char *dos, int dosn)
{
    int v = 0, i = 2;
    for (; i < dosn && i < 4 && dos[i] >= '0' && dos[i] <= '9'; i++) v = v * 10 + (dos[i] - '0');
    return i > 2 ? v : nunits;
}
static char *put_dh(char *p, int n)                  /* "DHn" */
{
    *p++ = 'D'; *p++ = 'H';
    if (n > 9) *p++ = (char)('0' + n / 10 % 10);
    *p++ = (char)('0' + n % 10);
    *p = 0;
    return p;
}

/* v2.07 (bm_hdfs.h): a file of amiga/fs, read once and kept */
static struct hdfs_file { char name[64]; uint8_t *data; uint32_t size; } fsfile[4];
static int fs_want_kind;
static char fs_found[64];
static int fs_look(const bm_file_t *f, void *c)
{
    (void)c;
    if (f->is_dir || fs_found[0] || hdfs_kind_of_file(f->name) != fs_want_kind) return 0;
    scopy(fs_found, f->name, (int)strlen(f->name), sizeof fs_found);
    return 0;
}
static struct hdfs_file *fs_load(const char *name)
{
    char path[96] = "amiga/fs/";
    bm_file_t f;
    int i = 0;
    for (; i < 4 && fsfile[i].data; i++) if (ieqn(fsfile[i].name, name, (int)sizeof fsfile[i].name)) return &fsfile[i];
    if (i == 4) return NULL;
    scopy(path + 9, name, (int)strlen(name), (int)sizeof path - 9);
    if (any_find(path, &f) || f.is_dir) { kprintf("[BM-HD] %s: not there\n", path); return NULL; }
    if (f.size < 64u || f.size > HDFS_MAX) { kprintf("[BM-HD] %s: not a file system\n", path); return NULL; }
    uint8_t *b = tlsf_malloc(tlsf, (uint32_t)f.size);
    if (!b) return NULL;
    if (any_file(0, &f, b, (uint32_t)f.size) != (int)f.size || hdfs_be(b) != 0x3f3u) {
        kprintf("[BM-HD] %s: cannot be read, or is no Amiga program\n", path);
        tlsf_free(tlsf, b); return NULL;
    }
    fsfile[i].data = b; fsfile[i].size = (uint32_t)f.size;
    scopy(fsfile[i].name, name, (int)strlen(name), sizeof fsfile[i].name);
    return &fsfile[i];
}
/* which file system does this image need? line: the name in the drive's line, may be empty */
static void fs_choose(struct unit *u, const bm_file_t *f, const char *line, int linen, int dn)
{
    static uint8_t first[512];
    uint32_t id;
    int kind, n;
    char name[64];
    for (uint32_t b = 0; b < 16; b++) {
        if (any_read_at(u->usb, f, b * 512ull, first, 512) < 0) return;
        if (hdfs_be(first) == 0x5244534bu) return;       /* an RDB: it brings its own */
    }
    if (any_read_at(u->usb, f, 0, first, 512) < 0) return;
    id = hdfs_be(first); kind = hdfs_kind(id);
    if (!kind && (id >> 8) == 0x444f53u) return;         /* DOS: the Kickstart has it */
    const char *b = base_of(line, linen, &n);
    scopy(name, b, n, sizeof name);
    if (!name[0]) {
        if (!kind) return;
        fs_want_kind = kind; fs_found[0] = 0;
        (void)bm_fat_list("amiga/fs", fs_look, NULL);
        if (!fs_found[0]) {
            kprintf("[BM-HD] %s is a %s disk without a partition table: put its file system into amiga/fs (%s)\n", u->file,
                    kind == HDFS_PFS ? "PFS" : "SFS", kind == HDFS_PFS ? "pfs3aio" : "SmartFilesystem");
            hd_err = HE_NOFS; hd_err_unit = dn;
            return;
        }
        scopy(name, fs_found, (int)strlen(fs_found), sizeof name);
    }
    if (!kind) kind = hdfs_kind_of_file(name);
    if (!kind) { kprintf("[BM-HD] amiga/fs/%s: for which disks is that? Its name has to begin with pfs or sfs\n", name); return; }
    u->fs = fs_load(name);
    if (!u->fs) { hd_err = HE_NOFS; hd_err_unit = dn; }
    u->fstype = hdfs_dostype(id, kind);
    if (u->fs) kprintf("[BM-HD] %s: file system amiga/fs/%s, type %08x\n", u->file, name, u->fstype);
}

static int add_unit(const char *dos, int dosn, const char *path, int pathn, int ro,
                    int secs, int surf, int res, int bootpri, const char *fs, int fsn)
{
    if (nunits >= (int)BMHD_UNITS) return -1;
    struct unit *u = &units[nunits];
    memset(u, 0, sizeof *u);
    int bn;
    const char *b = base_of(path, pathn, &bn);
    char name[96];
    scopy(name, b, bn, sizeof name);
    if (!name[0]) return -2;
    u->usb = pathn > 4 && any_usb(path) != NULL;
    if (u->usb || (pathn > 10 && ieqn(path, "amiga/hdf/", 10))) scopy(u->file, path, pathn, sizeof u->file);
    else {                                   /* any other path: that name in amiga/hdf */
        memcpy(u->file, "amiga/hdf/", 10);
        scopy(u->file + 10, name, (int)strlen(name), (int)sizeof u->file - 10);
    }
    bm_file_t f;
    int dn = dh_no(dos, dosn);
    u->usb_gen = bm_usb.gen;
    if (any_find(u->file, &f) || f.is_dir) {
        kprintf("[BM-HD] %s: not found%s\n", u->file, u->usb && bm_usb.state != BM_USB_READY ? " - no USB stick" : "");
        hd_err = HE_NOTFOUND; hd_err_unit = dn;
        return -3;
    }
    /* the same image twice would be two drives writing over one another: the
       second is left out, as with folders (unless both may only read). More
       than four lines were left out anyway, until there were 16 drives */
    for (int i = 0; i < nunits; i++)
        if (!units[i].folder && !(ro && units[i].readonly) && ieqn(units[i].file, u->file, (int)sizeof u->file)) {
            kprintf("[BM-HD] %s is already %s - left out\n", u->file, units[i].info.dosname);
            return 0;
        }
    if (f.size < 512u * 64u) { hd_err = HE_SMALL; hd_err_unit = dn; return -3; }
    int nr = any_runs(u->usb, &f, NULL, NULL, 0);     /* how many pieces, then room for them */
    if (nr <= 0) { kprintf("[BM-HD] %s: cannot map its sectors (%d)\n", u->file, nr); hd_err = HE_MAP; hd_err_unit = dn; return -5; }
    u->start = tlsf_malloc(tlsf, (uint32_t)nr * sizeof(uint32_t));
    u->count = tlsf_malloc(tlsf, (uint32_t)nr * sizeof(uint32_t));
    if (!u->start || !u->count) { hd_err = HE_MEM; hd_err_unit = dn; return -4; }
    u->nrun = any_runs(u->usb, &f, u->start, u->count, nr);
    u->usb_id = u->usb ? bm_usb_id() : 0;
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
    if (secs <= 0 && surf <= 0) {            /* the menu's line: from 1 GiB on, fewer cylinders */
        hdgeom_usb = u->usb;
        uint32_t k = hdgeom_surfaces(u->blocks, res > 0 ? (uint32_t)res : 2u, hdgeom_rd, &f);
        if (k) { u->info.sectors = HDGEOM_SECS; u->info.surfaces = k; }
        else if (u->blocks / HDGEOM_SECS > 65535u)
            kprintf("[BM-HD] %s: 1 GiB or more, geometry left as it was\n", u->file);
    }
    if (dosn > 0) scopy(u->info.dosname, dos, dosn, sizeof u->info.dosname);
    else put_dh(u->info.dosname, nunits);
    fs_choose(u, &f, fs, fsn, dn);
    kprintf("[BM-HD] unit %d: %s as %s, %u sectors in %d run(s)%s\n", nunits, u->file,
            u->info.dosname, u->blocks, u->nrun, ro ? ", read-only" : "");
    nunits++;
    return 0;
}

/* a folder of amiga/hdd as a drive: filesystem2=rw,DH0:Work:amiga/hdd/Work,0 */
static int add_folder(const char *dos, int dosn, const char *vol, int voln,
                      const char *path, int pathn, int bootpri, int ro)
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
        hd_err_unit = dh_no(dos, dosn);
        return -3;
    }
    /* v1.33: the same folder twice (DH1 and DH2) gave two volumes of one
       name over the same files - the second is left out */
    for (int i = 0; i < nunits; i++)
        if (units[i].folder && ieqn(units[i].file, u->file, (int)sizeof u->file)) {
            kprintf("[BM-HD] %s is already %s - left out\n", u->file, units[i].info.dosname);
            return 0;
        }
    nfold++;
    u->folder = 1;
    u->readonly = ro;                        /* "ro" in the line: the Amiga may only read */
    u->info.present = 1;
    u->info.readonly = (uint32_t)ro;
    u->info.flags = BMHD_UF_FOLDER;
    u->info.bootpri = bootpri;
    if (dosn > 0) scopy(u->info.dosname, dos, dosn, sizeof u->info.dosname);
    else put_dh(u->info.dosname, nunits);
    if (voln > 0) scopy(u->info.volname, vol, voln, sizeof u->info.volname);
    else scopy(u->info.volname, b, bn, sizeof u->info.volname);
    kprintf("[BM-HD] unit %d: folder %s as %s (%s:)%s\n", nunits, u->file, u->info.dosname, u->info.volname, ro ? ", read-only" : "");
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
    int ro = c1 >= 2 && ieqn(v, "ro", 2);
    add_folder(d, a, d + a + 1, b2 - a - 1, d + b2 + 1, dn - b2 - 1, bootpri, ro);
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
                 num(f[1], fl[1]), num(f[2], fl[2]), num(f[3], fl[3]), 0, "", 0);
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
             num(f[last + 2], fl[last + 2]), num(f[last + 4], fl[last + 4]), f[last + 5], fl[last + 5]);
}

void bm_hd_boot(const char *t)
{
    nunits = 0; nfold = 0; hd_lines = 0; hd_err = 0;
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
    /* no drive is added by Pi4000 itself - a real A4000 has only the
       drives it is given */
    bm_cd_boot(t);                       /* v1.42: the disc in the CD drive */
}

/* v2.06 (issue #102): which 32-bit modes uaegfx.card offers: 0 ARGB and BGRA,
   1 only ARGB (AmiQuake takes the wrong one of the two), 2 only BGRA
   (PiStorm3D asks for that). bm-amiga.ini rtg32=argb / bgra; the card reads
   it when the Amiga starts. */
volatile int bm_rtg32;
static uint32_t rtg32_caps(void)
{
    return bm_rtg32 == 1 ? BMHD_RTG_CAP_NO_BGRA : bm_rtg32 == 2 ? BMHD_RTG_CAP_NO_ARGB : 0u;
}
void bm_rtg32_set(int v)
{
    volatile struct bmhd_rtg *r = bm_hd_rtg();
    bm_rtg32 = v;
    if (r) r->caps = (r->caps & ~(BMHD_RTG_CAP_NO_BGRA | BMHD_RTG_CAP_NO_ARGB)) | rtg32_caps();
}
/* RTG: uaegfx.card's wishes (bm_hd.h), for aga_hvs.c; 0 without a page */
volatile struct bmhd_rtg *bm_hd_rtg(void)
{
    volatile struct bmhd_shared *s = __atomic_load_n(&page, __ATOMIC_ACQUIRE);
    return s ? &s->rtg : 0;
}
uint32_t bm_hd_rtg_hz(void)                          /* v2.08 */
{
    volatile struct bmhd_shared *s = __atomic_load_n(&page, __ATOMIC_ACQUIRE);
    return s ? s->cursor.rtg_hz : 0u;
}

/* v1.28 (bm_net.c): the whole path, "amiga/hdf/x.hdf" - not to be overwritten */
const char *bm_hd_unit_path(int u)
{
    if (u < 0 || u >= nunits) return "";
    return units[u].file;
}

const char *bm_hd_unit_file(int u)
{
    if (u < 0 || u >= nunits) return "";
    const char *b = any_usb(units[u].file);
    if (b && !ieqn(b, "amiga/hdf/", 10)) return b;
    return (b ? b : units[u].file) + 10;
}

/* ---- the page ----------------------------------------------------------- */

volatile int bm_cd_auto;                 /* v1.47: bm-amiga.ini cd0auto=on (bm_cfg.c, F11 Drives) */

uint32_t bm_hd_map(uint32_t map_base, uint32_t off)
{
    uint32_t size = (sizeof(struct bmhd_shared) + 4095u) & ~4095u;
    /* Pi4000: at every Amiga reset. Two pages in turn, not a new one each time
       (that memory never came back) and not the same one: core 2 may still be
       working on a request from before the reset, and its answer must not
       land in the new page. One it is still busy with after a whole further
       start (a card that hangs) is given up. */
    static void *mine[2];
    static int turn;
    turn ^= 1;
    if (mine[turn] && ((volatile struct bmhd_shared *)mine[turn])->state == BMHD_BUSY) mine[turn] = NULL;
    int fresh = !mine[turn];
    void *mem = fresh ? tlsf_malloc_aligned(tlsf, size, 4096) : mine[turn];
    if (!mem) { kprintf("[BM-HD] no memory for the page\n"); return 0; }
    uintptr_t phys = mmu_virt2phys((uintptr_t)mem);
    if (phys == (uintptr_t)-1) return 0;
    if (fresh) {
        arm_flush_cache((uintptr_t)mem, size);
        mmu_map(phys, (uintptr_t)mem, size, MMU_ACCESS | MMU_ISHARE | MMU_ATTR_UNCACHED, 0);
        mine[turn] = mem;
    }
    mmu_map(phys, map_base + off, size, MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_ATTR_UNCACHED, 0);
    __asm__ volatile("dsb ish; isb" ::: "memory");
    volatile struct bmhd_shared *s = mem;
    memset((void *)mem, 0, size);
    s->version = BMHD_VERSION;
    s->units = (uint32_t)nunits;
    s->bufbytes = BMHD_BUF;
    for (int i = 0; i < nunits; i++)
        memcpy((void *)bmhd_unit_at(s, (uint32_t)i), &units[i].info, sizeof units[i].info);
    s->state = BMHD_IDLE;
    usbd_publish(s);                     /* v1.57: USB0: (kept over an Amiga reset) */
    bm_cd_attach(&s->cd);                /* v1.42 */
    {   extern volatile int bm_cd_auto;    /* v1.47: the driver mounts CD0 itself */
        s->reserved[0] = (bm_cd_auto ? BMHD_OPT_CD0 : 0u) | (bm_boot_fakeid == 1 ? BMHD_OPT_UAE : 0u) | (bm_boot_ntsc ? BMHD_OPT_NTSC : 0u); }
    bm_anet_attach(&s->net);             /* v1.43 */
    bm_sock_attach(&s->sock);            /* bsdsocket.library */
    if (bm_native_reset) { bm_native_reset(); s->native = BM_NAT_ABI; }
    { extern volatile int bm_caps_on __attribute__((weak)); if (&bm_caps_on) bm_caps_on = 0; }      /* v2.07: an Amiga that starts knows of no Caps Lock */
    if (bm_usb_pass_map) s->usbpass = bm_usb_pass_map(map_base, 0x500000u);
    {   /* RTG: the card memory Emu68 set aside (vc4-mem), for uaegfx.card */
        extern uintptr_t vid_base;
        extern uint32_t vid_memory;
        if (vid_base && vid_memory && vid_base + ((uintptr_t)vid_memory << 20) <= 0x40000000u) {
            s->rtg.vram = (uint32_t)vid_base;
            s->rtg.vram_size = vid_memory << 20;
            /* v1.24: the hardware mouse sprite only on the Pi 4 / 400 (VC6). On
               the Pi 3 (VC4) its clear pixels stayed black (v1.21-1.24) - there
               Picasso96 draws the pointer itself, as before v1.21. */
            uint64_t f;
            __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
            s->rtg.caps = (f > 20000000u ? BMHD_RTG_CAP_SPRITE : 0u) | rtg32_caps();
            s->rtg.magic = BMHD_RTG_MAGIC;
        }
    }
    __asm__ volatile("dmb ish" ::: "memory");
    s->magic = BMHD_MAGIC;
    __atomic_store_n(&page, s, __ATOMIC_RELEASE);
    kprintf("[BM-HD] page at 68k %08x, %d unit(s)\n", map_base + off, nunits);
    return map_base + off;
}

/* ---- v1.57: the USB stick, USB0: ------------------------------------------
   Served like a folder drive (unit USBI here) whose root is the stick's
   file system; its paths begin with "U:" so that the root has a name of its
   own (an object with an empty path counts as deleted). The FAT calls go to
   the stick's own FAT (bm_fat_usb.c), the sectors to the stick. Mounting and
   ejecting happen here on core 2, between requests; the menu only asks. */
#define USB_ROOT "U:"
volatile int bm_usb_auto;                    /* bm-amiga.ini usbauto=on */
static volatile int usbd_req;                /* the menu: 1 mount, 2 eject */
static int usbd_mounted, usbd_nofs;
static uint32_t usbd_mgen = 1, usbd_seen_gen, usbd_mb_v;
static char usbd_vol[32];

static int is_usb(int un) { return un == USBI; }
static const char *upath(const char *p) { return p[0] == 'U' && p[1] == ':' ? p + 2 : p; }
static int x_find(int un, const char *p, bm_file_t *f) { return is_usb(un) ? ufat_find(upath(p), f) : bm_fat_find(p, f); }
static int x_list_dir(int un, const bm_file_t *d, int (*cb)(const bm_file_t *, void *), void *c)
{ return is_usb(un) ? ufat_list_dir(d, cb, c) : bm_fat_list_dir(d, cb, c); }
static int x_runs(int un, const bm_file_t *f, uint32_t *st, uint32_t *ct, int max)
{ return is_usb(un) ? ufat_runs(f, st, ct, max) : bm_fat_runs(f, st, ct, max); }
static int x_rd(int un, uint32_t lba, uint32_t n, void *b) { return is_usb(un) ? ufat_dev_read(lba, n, b) : bm_sd_read(lba, n, b); }
static int x_space(int un, uint64_t *t, uint64_t *f) { return is_usb(un) ? ufat_space(t, f) : bm_fat_space(t, f); }

static void usbd_forget(void);
static void usbd_publish(volatile struct bmhd_shared *s)
{
    struct unit *u = &units[USBI];
    memset(u, 0, sizeof *u);
    memcpy(u->file, USB_ROOT, sizeof USB_ROOT);
    u->folder = 1; u->readonly = 1;
    u->info.present = usbd_mounted; u->info.readonly = 1; u->info.bootpri = -128;
    u->info.flags = BMHD_UF_FOLDER;
    memcpy(u->info.dosname, "USB0", 5);
    scopy(u->info.volname, usbd_vol[0] ? usbd_vol : "USB", (int)strlen(usbd_vol[0] ? usbd_vol : "USB"), sizeof u->info.volname);
    if (!s) return;
    memcpy((void *)&s->usb.ui, &u->info, sizeof u->info);
    s->usb.mgen = usbd_mgen;
    __asm__ volatile("dmb ish" ::: "memory");
    s->usb.mounted = (uint32_t)usbd_mounted;
    s->usb.present = bm_usb_host ? 1u : 0u;
}
/* the stick's label as an AmigaDOS volume name: no ':' or '/', not empty */
static void usbd_name(const char *lab)
{
    int k = 0;
    for (int i = 0; lab[i] && k < 15; i++) {
        char c = lab[i];
        usbd_vol[k++] = (c == ':' || c == '/' || (unsigned char)c < 0x20) ? '_' : c;
    }
    usbd_vol[k] = 0;
    if (!k) memcpy(usbd_vol, "USB", 4);
}
static void usbd_unmount(const char *why)
{
    if (!usbd_mounted) return;
    usbd_mounted = 0;
    usbd_mgen++;
    usbd_forget();
    usbd_publish(page);
    kprintf("[USB] USB0: %s\n", why);
}
static void usbd_mount(void)
{
    if (usbd_mounted || bm_usb.state != BM_USB_READY) return;
    int r = bm_usb_fs();
    if (r) { usbd_nofs = 1; kprintf("[USB] USB0: no FAT32 / exFAT on the stick (%d)\n", r); return; }
    char lab[40];
    ufat_label(lab, sizeof lab);
    usbd_name(lab);
    usbd_nofs = 0;
    usbd_forget();
    usbd_mgen++;
    usbd_mounted = 1;
    usbd_mb_v = bm_usb.blocks / 2048u;
    usbd_publish(page);
    kprintf("[USB] USB0: \"%s\" mounted (%s, read-only)\n", usbd_vol, ufat_is_exfat() ? "exFAT" : "FAT32");
}
/* v2.05: hard disk images on the stick. Written right away; half a second
   after the last write the stick is told to put away what it still holds in
   its own memory, as a PC does */
static int usb_dirty;
static uint64_t usb_wrote;
static uint64_t tick(uint64_t *hz)
{
    uint64_t t = 0, f = 0;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    *hz = f;
    return t;
}
static void usbd_sync(void)
{
    uint64_t f, t;
    if (!usb_dirty) return;
    t = tick(&f);
    if (t - usb_wrote < f / 2) return;
    usb_dirty = 0;
    bm_usb_io(0, 0, 0, NULL, BM_USB_SYNC);
}
/* is this image still where it was? The stick was pulled, or went for a
   moment, and is back: only the same one, with the file in the same place */
static int usb_back(struct unit *u)
{
    uint32_t g = __atomic_load_n(&bm_usb.gen, __ATOMIC_ACQUIRE);
    if (g == u->usb_gen) return 1;
    bm_file_t f;
    if (bm_usb.state != BM_USB_READY || bm_usb_fs() || bm_usb_id() != u->usb_id || any_find(u->file, &f) ||
        f.is_dir || f.size / 512u != u->blocks || any_runs(1, &f, NULL, NULL, 0) != u->nrun) return 0;
    uint32_t *st = tlsf_malloc(tlsf, (uint32_t)u->nrun * 8u), *ct = st + u->nrun;
    int same = 0;
    if (st) {
        same = any_runs(1, &f, st, ct, u->nrun) == u->nrun;
        for (int i = 0; same && i < u->nrun; i++) same = st[i] == u->start[i] && ct[i] == u->count[i];
        tlsf_free(tlsf, st);
    }
    if (!same || g != __atomic_load_n(&bm_usb.gen, __ATOMIC_ACQUIRE)) return 0;
    u->usb_gen = g;
    kprintf("[BM-HD] %s: its USB stick is back\n", u->info.dosname);
    return 1;
}
static int usb_in_use(void)
{
    for (int i = 0; i < nunits; i++) if (units[i].usb && units[i].usb_gen == bm_usb.gen) return 1;
    return any_usb(bm_cd_path(0)) != NULL;
}
/* core 2, between requests */
static void usbd_poll(void)
{
    uint32_t g = __atomic_load_n(&bm_usb.gen, __ATOMIC_ACQUIRE);
    int ready = bm_usb.state == BM_USB_READY;
    if (g != usbd_seen_gen) {
        usbd_seen_gen = g;
        if (usbd_mounted) usbd_unmount(ready ? "the stick changed - ejected" : "the stick was pulled - ejected");
        usbd_nofs = 0;
        if (ready) usbd_mb_v = bm_usb.blocks / 2048u;
        if (ready && bm_usb_auto) usbd_mount();
        {   extern volatile int osd_hd_rescan_req __attribute__((weak));   /* the menu's lists: the stick's files too */
            if (&osd_hd_rescan_req) osd_hd_rescan_req = 1; }
    }
    usbd_sync();
    int rq = usbd_req;
    if (rq) {
        usbd_req = 0;
        if (rq == 1) usbd_mount();
        else if (!usb_in_use()) usbd_unmount("ejected - the stick can be pulled");
    }
}
/* the menu */
int bm_usbd_state(void)
{
    if (bm_usb.state != BM_USB_READY) return BM_USBD_NONE;
    if (usbd_mounted) return usb_in_use() ? BM_USBD_BUSY : BM_USBD_MOUNTED;
    return usbd_nofs ? BM_USBD_NOFS : BM_USBD_IN;
}
const char *bm_usbd_label(void) { return usbd_mounted ? usbd_vol : (const char *)bm_usb.name; }
uint32_t bm_usbd_mb(void) { return bm_usb.state == BM_USB_READY ? bm_usb.blocks / 2048u : 0; }
void bm_usbd_mount(void) { usbd_req = 1; }
void bm_usbd_eject(void) { usbd_req = 2; }

/* image sectors lba .. lba+n-1 to/from the card or the stick, run by run */
static int xfer(struct unit *u, uint32_t lba, uint32_t n, uint8_t *buf, int wr)
{
    uint32_t base = 0;
    if (u->usb && !usb_back(u)) return -31;
    if (u->usb && wr) { uint64_t f; usb_dirty = 1; usb_wrote = tick(&f); }
    for (int r = 0; r < u->nrun && n; r++) {
        uint32_t len = u->count[r];
        if (lba < base + len) {
            uint32_t in = lba - base, k = len - in;
            if (k > n) k = n;
            int rc = u->usb ? bm_usb_io(u->usb_gen, u->start[r] + in, k, buf, wr ? BM_USB_WR : BM_USB_RD) : wr ? bm_sd_write_hold(u->start[r] + in, k, buf) : bm_sd_read(u->start[r] + in, k, buf);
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
struct obj { uint32_t next; uint16_t unit; uint8_t isdir, pad; uint32_t size, mtime; char path[OBJ_PATH]; };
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
static uint32_t obj_scan;           /* where the last free slot was */
/* 1: no slot for another object. v1.98 (issue #65): asked before something is
   made on the card. Every file and folder the Amiga has touched has a key, and
   until v1.97 none went back before a restart: after 8192 of them - a list made
   of a few thousand WHDLoad games - everything else answered "not enough
   memory". Now the Amiga's side says which keys it still holds (fs_keep).
   Each folder does that for its own keys only, so each has its share: one that
   filled the list would leave the others none. What it really holds may be more. */
#define OBJ_SHARE (OBJ_MAX / ((nfold > 4 ? (uint32_t)nfold : 4u) + 1u) - 32u)   /* + 1: the USB stick. Up to four folders as before there were 16 drives */
static uint32_t obj_n[BMHD_UNITS + 1], obj_held[BMHD_UNITS + 1];       /* keys of each drive; held at the last look */
static void obj_free(struct obj *o) { o->path[0] = 0; if (obj_n[o->unit]) obj_n[o->unit]--; }
static int obj_full(int unit)
{
    if (obj_n[unit] >= obj_held[unit] + OBJ_SHARE) return 1;
    if (nobj < OBJ_MAX) return 0;
    for (uint32_t i = 0; i < OBJ_MAX; i++) if (!objs[(obj_scan + i) % OBJ_MAX].path[0]) return 0;
    return 1;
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
    if (strlen(path) >= OBJ_PATH || obj_n[unit] >= obj_held[unit] + OBJ_SHARE) return 0;
    uint32_t k;
    if (nobj < OBJ_MAX) k = ++nobj;
    else {                                       /* full: take the slot of something deleted */
        for (k = 0; k < OBJ_MAX; k++) { obj_scan = obj_scan % OBJ_MAX + 1; if (!objs[obj_scan - 1].path[0]) break; }
        if (k == OBJ_MAX) return 0;
        k = obj_scan;
    }
    struct obj *o = &objs[k - 1];
    obj_n[unit]++;
    o->unit = (uint16_t)unit; o->isdir = (uint8_t)isdir; o->size = size;
    scopy(o->path, path, (int)strlen(path), OBJ_PATH);
    o->next = hash_head[h];
    hash_head[h] = k;
    return k;
}
static struct obj *obj_at(uint32_t key, int unit)
{
    if (!key || key > nobj || objs[key - 1].unit != unit || !objs[key - 1].path[0]) return NULL;
    return &objs[key - 1];
}

/* a DOS date/time (date << 16 | time, as FAT keeps it) as AmigaDOS days
   since 1 Jan 1978, minutes, ticks; 0 = unknown: 6 Dec 2026, 12:00 */
static void dos_to_amiga(uint32_t dos, uint32_t *days, uint32_t *mins, uint32_t *ticks)
{
    uint32_t d = dos >> 16, t = dos & 0xffffu;
    int y = 1980 + (int)(d >> 9), m = (int)((d >> 5) & 15), dd = (int)(d & 31);
    if (!dos || m < 1 || m > 12 || dd < 1) { *days = 17871u; *mins = 12 * 60; *ticks = 0; return; }
    static const uint16_t cum[12] = { 0,31,59,90,120,151,181,212,243,273,304,334 };
    uint32_t n = 0;
    for (int yy = 1978; yy < y; yy++) n += (yy % 4 == 0 && (yy % 100 || yy % 400 == 0)) ? 366 : 365;
    n += cum[m - 1] + (uint32_t)(dd - 1);
    if (m > 2 && y % 4 == 0 && (y % 100 || y % 400 == 0)) n++;
    *days = n;
    *mins = (t >> 11) * 60u + ((t >> 5) & 63u);
    *ticks = (t & 31u) * 2u * 50u;
}

static void info_out(volatile struct bmhd_fsinfo *fi, uint32_t key, int type, uint32_t size, const char *name,
                     uint32_t mtime)
{
    uint32_t days, mins, ticks;
    dos_to_amiga(mtime, &days, &mins, &ticks);
    fi->key = key; fi->type = (uint32_t)type; fi->size = size;
    fi->days = days; fi->mins = mins; fi->ticks = ticks;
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

/* parent key (0 = the unit's root) + an AmigaDOS name ("a/b", "/x", "Vol:c")
   -> the path on the card. 0, or <0 when it would leave the unit. */
static int fs_path(int un, uint32_t parent, const char *name, char *path, int max)
{
    struct unit *u = &units[un];
    int rootlen = (int)strlen(u->file);
    /* v1.38: a prefix ("C:SetPatch", "DH0:x", ":S/startup-sequence") is
       skipped; the rest counts from the lock DOS sent with it. For an
       assign that lock is the assigned directory: DOS sends "C:SetPatch"
       with the lock on C. Before, every colon went to the root, so nothing
       was found through C:, S:, LIBS: ... and a system in a folder could
       not start (issue #4). Only ":x" (nothing before the colon) means the
       root; a volume or device name comes with no lock, also the root. */
    const char *colon = NULL;
    for (const char *q = name; *q; q++) if (*q == ':') { colon = q; break; }
    int at_root = !parent || (colon && colon == name);
    if (colon) name = colon + 1;
    if (at_root) scopy(path, u->file, rootlen, max);
    else {
        struct obj *o = obj_at(parent, un);
        if (!o || !o->path[0]) return -1;
        scopy(path, o->path, (int)strlen(o->path), max);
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
            if (pl + 1 + n >= OBJ_PATH || pl + 1 + n >= max) return -3;
            path[pl] = '/';
            scopy(path + pl + 1, name, n, max - pl - 1);
        }
        name = *e ? e + 1 : e;
    }
    return 0;
}

static int32_t fs_lookup(int un, uint32_t parent, const char *name, volatile struct bmhd_fsinfo *fi)
{
    struct unit *u = &units[un];
    char path[OBJ_PATH + 8];
    int rootlen = (int)strlen(u->file);
    if (fs_path(un, parent, name, path, sizeof path)) return -205;
    if ((int)strlen(path) <= rootlen) {
        uint32_t k = obj_get(un, u->file, 1, 0);
        info_out(fi, k, 3, 0, u->info.volname, 0);
        return k ? (int32_t)k : -103;
    }
    bm_file_t f;
    if (x_find(un, path, &f)) return -205;
    uint32_t size = f.is_dir ? 0 : f.size > 0xffffffffull ? 0xffffffffu : (uint32_t)f.size;
    uint32_t k = obj_get(un, path, f.is_dir, size);
    if (!k) return -103;
    objs[k - 1].mtime = f.mtime;
    info_out(fi, k, f.is_dir ? 1 : 2, size, f.name[0] ? f.name : last_comp(path), f.mtime);
    return (int32_t)k;
}

/* the entries of one directory, kept while it is being listed */
#define DC_MAX 4096
struct dent { char name[96]; uint32_t size, mtime; uint8_t isdir; };
static struct dent *dcache;
static uint32_t dcache_key;
static int dcache_n;
static int dc_cb(const bm_file_t *f, void *v)
{
    (void)v;
    if (dcache_n >= DC_MAX) return 1;
    struct dent *d = &dcache[dcache_n++];
    scopy(d->name, f->name, (int)strlen(f->name), sizeof d->name);
    d->size = f->is_dir ? 0 : f->size > 0xffffffffull ? 0xffffffffu : (uint32_t)f->size;
    d->isdir = f->is_dir;
    d->mtime = f->mtime;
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
        if (x_find(un, o->path, &d) || !d.is_dir) return -3;
        if (x_list_dir(un, &d, dc_cb, NULL) < 0) return -4;
        dcache_key = key;
    }
    if ((int)index >= dcache_n) return -10;     /* no more entries */
    struct dent *e = &dcache[index];
    info_out(fi, 0, e->isdir ? 1 : 2, e->size, e->name, e->mtime);
    return (int32_t)index;
}

/* a file's sectors, for the last few files read */
#define RC_N 8
struct runs { uint32_t key; int n; uint32_t start[RUN_MAX], count[RUN_MAX]; };
static struct runs *rcache;
static int rc_next;
static struct runs *runs_for(int un, struct obj *o, uint32_t key)
{
    if (!rcache) { rcache = tlsf_malloc(tlsf, RC_N * sizeof *rcache); if (!rcache) return NULL; memset(rcache, 0, RC_N * sizeof *rcache); }
    for (int i = 0; i < RC_N; i++) if (rcache[i].key == key) return &rcache[i];
    bm_file_t f;
    if (x_find(un, o->path, &f) || f.is_dir) return NULL;
    struct runs *r = &rcache[rc_next];
    rc_next = (rc_next + 1) % RC_N;
    r->key = 0;
    r->n = f.size ? x_runs(un, &f, r->start, r->count, RUN_MAX) : 0;
    if (r->n < 0) return NULL;
    o->size = f.size > 0xffffffffull ? 0xffffffffu : (uint32_t)f.size;
    r->key = key;
    return r;
}
static int32_t fs_read(int un, uint32_t key, uint32_t off, uint32_t len, volatile uint8_t *out)
{
    struct obj *o = obj_at(key, un);
    if (!o || o->isdir) return -1;
    struct runs *r = runs_for(un, o, key);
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
            if (x_rd(un, r->start[i] + in, k, stage + got * 512u)) return -3;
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
    uint32_t k = obj_get(un, p, 1, 0);
    return k ? (int32_t)k : -103;
}

/* v1.57: everything known of the stick's files: after a mount or an eject
   no key of before means anything any more */
static void usbd_forget(void)
{
    for (uint32_t k = 1; objs && k <= nobj; k++)
        if (objs[k - 1].unit == USBI && objs[k - 1].path[0]) obj_free(&objs[k - 1]);   /* (the hash chains skip them: unit and path no longer match) */
    if (rcache) memset(rcache, 0, RC_N * sizeof *rcache);
    dcache_key = 0; dcache_n = 0;
}

/* ---- folder drives: writing ----------------------------------------------- */

static uint32_t wkey;               /* the file of the last write (wfile_get) */
static bm_file_t wfile;

static void rc_forget(uint32_t key)
{
    if (rcache) for (int i = 0; i < RC_N; i++) if (!key || rcache[i].key == key) rcache[i].key = 0;
}

static void obj_rehash(void)
{
    memset(hash_head, 0, HASH_N * sizeof *hash_head);
    for (uint32_t k = 1; k <= nobj; k++) {
        struct obj *o = &objs[k - 1];
        if (!o->path[0]) continue;
        uint32_t h = phash(o->path);
        o->next = hash_head[h];
        hash_head[h] = k;
    }
}

/* everything at `from` (and below it) is now at `to`, or gone (to = NULL) */
static void obj_moved(int un, const char *from, const char *to)
{
    int fl = (int)strlen(from);
    for (uint32_t k = 1; k <= nobj; k++) {
        struct obj *o = &objs[k - 1];
        if (o->unit != un || !o->path[0]) continue;
        int pl = (int)strlen(o->path);
        if (pl < fl || !ieqn(o->path, from, fl) || (pl > fl && o->path[fl] != '/')) continue;
        if (!to) { obj_free(o); continue; }
        char np[OBJ_PATH + 8];
        scopy(np, to, (int)strlen(to), sizeof np);
        int nl = (int)strlen(np);
        if (nl + pl - fl >= OBJ_PATH) { obj_free(o); continue; }
        scopy(np + nl, o->path + fl, pl - fl, (int)sizeof np - nl);
        scopy(o->path, np, (int)strlen(np), OBJ_PATH);
    }
    obj_rehash();
    rc_forget(0);
}

/* v1.98: the keys the Amiga still holds; after the last of them the unit's
   others are free again */
static uint8_t keep[OBJ_MAX / 8];
static int32_t fs_keep(int un, int first, uint32_t n, int last, const uint32_t *k)
{
    if (first) memset(keep, 0, sizeof keep);
    if (n > BMHD_BUF / 4) return -1;
    for (uint32_t i = 0; i < n; i++) if (k[i] && k[i] <= OBJ_MAX) keep[(k[i] - 1) >> 3] |= (uint8_t)(1u << ((k[i] - 1) & 7));
    if (!last) return 0;
    int32_t gone = 0;
    for (uint32_t i = 0; objs && i < nobj; i++) {
        struct obj *o = &objs[i];
        if (o->unit != un || !o->path[0] || keep[i >> 3] >> (i & 7) & 1 || ieq_str(o->path, units[un].file)) continue;
        obj_free(o); gone++;
        if (dcache_key == i + 1) dcache_key = 0;
        if (wkey == i + 1) wkey = 0;
    }
    obj_held[un] = obj_n[un];
    if (gone) { obj_rehash(); rc_forget(0); }
    if (gone) kprintf("[BM-HD] unit %d: the list of files was full, %d entries are free again\n", un, gone);
    return gone;
}

/* the parent's path and the last name of parent key + AmigaDOS name */
static int fs_split(int un, uint32_t parent, const char *name, char *dir, char *leaf)
{
    char path[OBJ_PATH + 8];
    if (fs_path(un, parent, name, path, sizeof path)) return -205;
    int rootlen = (int)strlen(units[un].file), pl = (int)strlen(path);
    if (pl <= rootlen) return -212;                 /* the root itself */
    char *q = path + pl;
    while (q > path && *q != '/') q--;
    scopy(leaf, q + 1, (int)strlen(q + 1), 100);
    *q = 0;
    scopy(dir, path, (int)strlen(path), OBJ_PATH + 8);
    return leaf[0] ? 0 : -210;
}

static int32_t fs_create(int un, uint32_t parent, const char *name, int keep, int isdir,
                         volatile struct bmhd_fsinfo *fi)
{
    char dir[OBJ_PATH + 8], leaf[100], path[OBJ_PATH + 8];
    int r = fs_split(un, parent, name, dir, leaf);
    if (r) return r;
    scopy(path, dir, (int)strlen(dir), sizeof path);
    int pl = (int)strlen(path);
    if (pl + 1 + (int)strlen(leaf) >= OBJ_PATH) return -210;
    path[pl] = '/';
    scopy(path + pl + 1, leaf, (int)strlen(leaf), (int)sizeof path - pl - 1);
    bm_file_t f;
    wkey = 0;
    if (bm_fat_find(path, &f) == 0) {               /* it is there already */
        if (isdir) return -203;
        if (f.is_dir) return -212;
        if (!keep && f.size) { r = bm_fat_truncate(&f, 0); if (r) return r; }
    } else {
        if (obj_full(un)) return -103;                /* before it is there: the same request comes again */
        r = bm_fat_create(dir, leaf, isdir, &f);
        if (r) return r;
    }
    uint32_t size = f.is_dir ? 0 : (uint32_t)f.size;
    uint32_t k = obj_get(un, path, f.is_dir, size);
    if (!k) return -103;
    rc_forget(k);
    objs[k - 1].mtime = f.mtime;
    info_out(fi, k, f.is_dir ? 1 : 2, size, leaf, f.mtime);
    return (int32_t)k;
}

/* the file a key names, kept for the next write to it */
static int wfile_get(int un, uint32_t key)
{
    struct obj *o = obj_at(key, un);
    if (!o || !o->path[0] || o->isdir) return -212;
    if (wkey == key) return 0;
    if (bm_fat_find(o->path, &wfile) || wfile.is_dir) { wkey = 0; return -205; }
    wkey = key;
    return 0;
}

static int32_t fs_write(int un, uint32_t key, uint32_t off, uint32_t len, const uint8_t *data)
{
    if (len > BMHD_BUF) return -116;
    int r = wfile_get(un, key);
    if (r) return r;
    r = bm_fat_write_at(&wfile, off, data, len);
    if (r) { wkey = 0; return r; }
    struct obj *o = obj_at(key, un);
    o->size = (uint32_t)wfile.size;
    { extern uint32_t bm_rtc_dos(void) __attribute__((weak)); if (bm_rtc_dos) o->mtime = bm_rtc_dos(); }
    rc_forget(key);
    return (int32_t)len;
}

static int32_t fs_setsize(int un, uint32_t key, uint32_t size)
{
    int r = wfile_get(un, key);
    if (r) return r;
    r = bm_fat_truncate(&wfile, size);
    if (r) { wkey = 0; return r; }
    obj_at(key, un)->size = size;
    rc_forget(key);
    return 0;
}

static int32_t fs_delete(int un, uint32_t parent, const char *name)
{
    char path[OBJ_PATH + 8];
    if (fs_path(un, parent, name, path, sizeof path)) return -205;
    if ((int)strlen(path) <= (int)strlen(units[un].file)) return -212;
    wkey = 0;
    int r = bm_fat_delete(path);
    if (r) return r;
    obj_moved(un, path, NULL);
    return 0;
}

static int32_t fs_rename(int un, uint32_t k1, const char *n1, uint32_t k2, const char *n2)
{
    char from[OBJ_PATH + 8], dir[OBJ_PATH + 8], leaf[100], to[OBJ_PATH + 8];
    if (fs_path(un, k1, n1, from, sizeof from)) return -205;
    int rootlen = (int)strlen(units[un].file), fl = (int)strlen(from);
    if (fl <= rootlen) return -212;
    int r = fs_split(un, k2, n2, dir, leaf);
    if (r) return r;
    scopy(to, dir, (int)strlen(dir), sizeof to);
    int tl = (int)strlen(to);
    if (tl + 1 + (int)strlen(leaf) >= OBJ_PATH) return -210;
    to[tl] = '/';
    scopy(to + tl + 1, leaf, (int)strlen(leaf), (int)sizeof to - tl - 1);
    /* never into itself */
    tl = (int)strlen(to);
    if (tl > fl && ieqn(to, from, fl) && to[fl] == '/') return -212;
    wkey = 0;
    r = bm_fat_rename(from, dir, leaf);
    if (r) return r;
    obj_moved(un, from, to);
    return 0;
}

volatile uint64_t bm_hd_last_req;     /* when the Amiga last used a drive (switching off) */
/* v1.52: C:CPUSpeed. A speed set from the Amiga remembers the one before
   (once), RESTORE goes back to it. Changed in the menu in between: the menu
   wins, there is nothing to go back to. */
static int cpu_saved = -1, cpu_set = -1;
static void cpu_service(volatile struct bmhd_shared *s)
{
    {   /* v1.99: where the graphics card's 68k code is (frf_cpu_speed.h) */
        extern uint32_t frf_card_lo, frf_card_size;
        uint32_t lo = s->card_lo, hi = s->card_hi, n = lo && hi > lo && hi - lo < 0x10000u ? hi - lo : 0;
        if (lo != frf_card_lo || n != frf_card_size) {
            __atomic_store_n(&frf_card_size, 0, __ATOMIC_RELEASE);
            __atomic_store_n(&frf_card_lo, lo, __ATOMIC_RELEASE);
            __atomic_store_n(&frf_card_size, n, __ATOMIC_RELEASE);
        }
    }
    extern int bm_cpu_speed_get(int *pending), bm_cpu_speed_set(int i);
    extern void frf_speed_kick(void);
    static uint32_t issued;
    int pending;
    int cur = bm_cpu_speed_get(&pending);
    if (cpu_saved >= 0 && cur != cpu_set) cpu_saved = -1;          /* the menu changed it */
    uint32_t r = s->cpu_req;
    if (!r) issued = 0;
    if (r && r != issued) {
        issued = r;
        __asm__ volatile("dmb ish" ::: "memory");
        uint32_t cpu = r & 0xffffu, chip = r & ~0xffffu;
        if (r == BMHD_CPU_RESTORE) {
            bm_chip_command(1, 0);
            if (cpu_saved >= 0) bm_cpu_speed_set(cpu_saved);
            cpu_saved = -1;
        } else if ((!chip || chip == BMHD_SET_REAL || chip == BMHD_SET_FAST) &&
                   (!cpu || bm_cpu_speed_set((int)cpu - 1) == 0)) {
            if (cpu) {
                if (cpu_saved < 0) cpu_saved = cur;
                cpu_set = (int)cpu - 1;
            }
            if (chip) bm_chip_command(0, chip == BMHD_SET_FAST);
        }
        cur = bm_cpu_speed_get(&pending);
        if (pending) frf_speed_kick();
    }
    /* Never block the disk service or replay a request over a menu edit. */
    if (pending || s->cpu_req != r) return;
    issued = 0;
    uint32_t c = (uint32_t)cur | (cpu_saved >= 0 ? BMHD_CPU_SAVED : 0u);
    unsigned mode = bm_chip_read();
    c |= BMHD_HAS_CHIP;
    if (mode & CHIP_FAST) c |= BMHD_CHIP_FAST;
    if (mode & CHIP_SAVED) c |= BMHD_CHIP_SAVED;
    if (s->cpu_cur != c) s->cpu_cur = c;
    if (r) { __asm__ volatile("dmb ish" ::: "memory"); s->cpu_req = 0; }
}

/* v1.54: C:WaitNet asks whether the Pi's WLAN is up - the Amiga starts in a
   few seconds, the WLAN takes 5 to 15, and an SMB drive mounted in
   User-Startup failed on the first start (issue #21). */
static void net_service(volatile struct bmhd_shared *s)
{
    extern int bm_net_state(void), bm_net_ip(char *out16), bm_net_undecided(void);
    if (!s->net_req) return;
    __asm__ volatile("dmb ish" ::: "memory");
    int w = bm_net_state();                              /* v2.05: the WLAN or the cable */
    char ip[16];
    uint32_t a = 0, st = BMHD_NET_WAIT;
    if (w == 0) st = bm_net_undecided() ? BMHD_NET_WAIT : BMHD_NET_OFF;    /* BM_WLAN_OFF; v1.84: or not switched on yet */
    else if (w == 4 && bm_net_ip(ip) && bm_anet_ready()) {   /* BM_WLAN_CONNECTED, with an address - and the Amiga too (v1.84) */
        st = BMHD_NET_READY;
        uint32_t part = 0; int dots = 0;
        for (const char *p = ip; ; p++) {
            if (*p >= '0' && *p <= '9') part = part * 10 + (uint32_t)(*p - '0');
            else { a = a << 8 | (part & 255); part = 0; dots++; if (!*p) break; }
        }
        if (dots != 4) a = 0;
    }
    s->net_state = st;
    s->net_ip = a;
    __asm__ volatile("dmb ish" ::: "memory");
    s->net_req = 0;
}

/* v1.59: per drive, for amiga/sys/log.txt (bm_log.c, every second): bytes
   read and written, requests, and the time they took (issue #36) */
volatile uint32_t bm_hd_st[BMHD_UNITS + 1][4];   /* read B, written B, requests, us */
_Static_assert(BMHD_UNITS + 1 == 17, "bm_log.c: BMHD_LOG_UNITS");
static void hd_count(int un, uint32_t rd, uint32_t wr)
{
    if (un < 0 || un > (int)BMHD_UNITS) return;
    uint64_t t1 = 0, fq = 0;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t1));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(fq));
    bm_hd_st[un][0] += rd;
    bm_hd_st[un][1] += wr;
    bm_hd_st[un][2]++;
    bm_hd_st[un][3] += fq ? (uint32_t)((t1 - bm_hd_last_req) * 1000000u / fq) : 0;
}
const char *bm_hd_unit_name(int un)               /* "DH1", for the log */
{
    if (un < 0 || un > (int)BMHD_UNITS || (un != USBI && un >= nunits)) return "";
    return units[un].info.dosname;
}

void bm_hd_service(void)
{
    volatile struct bmhd_shared *s = __atomic_load_n(&page, __ATOMIC_ACQUIRE);
    bm_sd_service();                             /* v1.62: writes that waited for more */
    if (!s) return;
    cpu_service(s);
    net_service(s);
    bm_cdda_service();                           /* v1.68: CD0's music, read ahead */
    usbd_poll();                                 /* v1.57: USB0: mount, eject, a stick pulled */
    {   uint32_t o = (bm_cd_auto ? BMHD_OPT_CD0 : 0u) | (bm_boot_fakeid == 1 ? BMHD_OPT_UAE : 0u) | (bm_boot_ntsc ? BMHD_OPT_NTSC : 0u);   /* v1.47: a menu change, for the next Amiga start */
        if (s->reserved[0] != o) s->reserved[0] = o; }
    if (s->state != BMHD_REQ) { bm_cd_poll(); return; }   /* v1.42: a disc change, between requests */
    __asm__ volatile("dmb ish" ::: "memory");
    s->state = BMHD_BUSY;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(bm_hd_last_req));
    uint32_t seq = s->seq, cmd = s->cmd, un = s->unit, lba = s->lba, n = s->count;
    int32_t res;
    volatile struct bmhd_fsinfo *fi = (volatile struct bmhd_fsinfo *)s->data;
    int usb = 0, cd = un == BMHD_CD_UNIT;        /* below un is the drive's place in units[], not its unit number */
    if ((un & 0xffu) == BMHD_USB_UNIT) {          /* v1.57: USB0:, for the mount it names */
        if (!usbd_mounted || (un >> 8) != (usbd_mgen & 0xffffffu)) {
            s->result = (uint32_t)-226;          /* ERROR_NO_DISK */
            s->completed = seq;
            __asm__ volatile("dmb ish" ::: "memory");
            s->state = BMHD_DONE;
            __asm__ volatile("dsb ish; sev" ::: "memory");
            return;
        }
        un = (uint32_t)USBI;
        usb = 1;
    }
    else un = bmhd_unit_index(un);
    if ((un < (uint32_t)nunits || usb) && units[un].folder) {
        char lnm[48];                            /* the name, for the log */
        {
            int i = 0;
            if (cmd == BMHD_FS_LOOKUP || cmd == BMHD_FS_CREATE || cmd == BMHD_FS_MKDIR ||
                cmd == BMHD_FS_DELETE || cmd == BMHD_FS_RENAME)
                for (; i < 47 && s->data[i]; i++) lnm[i] = (char)s->data[i];
            lnm[i] = 0;
        }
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
                     root ? units[un].info.volname : last_comp(o->path), root ? 0 : o->mtime);
            res = (int32_t)lba;
            break;
        }
        case BMHD_FS_NEXT:   res = fs_next((int)un, lba, n, fi); break;
        case BMHD_FS_READ:   res = fs_read((int)un, lba, s->arg, n, s->data); break;
        case BMHD_FS_PARENT: res = fs_parent((int)un, lba); break;
        case BMHD_FS_KEEP:   res = fs_keep((int)un, lba == 1, n, s->arg == 1, (const uint32_t *)(void *)s->data); break;
        case BMHD_FS_INFO: {                     /* the card's data partition, in 512-byte blocks */
            uint64_t tot = 0, fr = 0;
            if (x_space((int)un, &tot, &fr)) { res = -1; break; }
            uint32_t *o = (uint32_t *)(void *)s->data;
            tot /= 512u; fr /= 512u;
            o[0] = tot > 0x7fffffffu ? 0x7fffffffu : (uint32_t)tot;
            o[1] = fr > 0x7fffffffu ? 0x7fffffffu : (uint32_t)fr;
            res = 0;
            break;
        }
        case BMHD_FS_CREATE: case BMHD_FS_MKDIR: case BMHD_FS_WRITE:
        case BMHD_FS_SETSIZE: case BMHD_FS_DELETE: case BMHD_FS_RENAME: {
            if (units[un].readonly) { res = -214; break; }   /* ERROR_DISK_WRITE_PROTECTED */
            char n1[256], n2[256];
            int i = 0, j = 0;
            if (cmd != BMHD_FS_WRITE) {
                for (; i < 255 && s->data[i]; i++) n1[i] = (char)s->data[i];
                n1[i] = 0;
                if (cmd == BMHD_FS_RENAME) {
                    for (; j < 255 && s->data[i + 1 + j]; j++) n2[j] = (char)s->data[i + 1 + j];
                }
                n2[j] = 0;
            }
            switch (cmd) {
            case BMHD_FS_CREATE:  res = fs_create((int)un, lba, n1, s->arg == 1, 0, fi); break;
            case BMHD_FS_MKDIR:   res = fs_create((int)un, lba, n1, 0, 1, fi); break;
            case BMHD_FS_WRITE:   res = fs_write((int)un, lba, s->arg, n, (const uint8_t *)s->data); break;
            case BMHD_FS_SETSIZE: res = fs_setsize((int)un, lba, s->arg); break;
            case BMHD_FS_DELETE:  res = fs_delete((int)un, lba, n1); break;
            default:              res = fs_rename((int)un, lba, n1, s->arg, n2); break;
            }
            break;
        }
        default:             res = -9; break;
        }
        {   /* amiga/log.txt: what the Amiga asked of its folders - the first
               ones, then only slow ones */
            static uint32_t nlog;
            uint64_t t1 = 0, fq = 0;
            __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t1));
            __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(fq));
            uint32_t us = fq ? (uint32_t)((t1 - bm_hd_last_req) * 1000000u / fq) : 0;
            if (nlog < 4000 || us > 20000) {          /* v1.38: OS 3.9 starts twice (SetPatch) */
                nlog++;
                kprintf("[BM-HD] Einheit %u: Befehl %u Schluessel %u Wert %u \"%s\" -> %d (%u us)\n",
                        un, cmd, lba, n, lnm, res, us);
            }
        }
        hd_count((int)un, cmd == BMHD_FS_READ && res > 0 ? (uint32_t)res : 0u,
                 cmd == BMHD_FS_WRITE && res > 0 ? (uint32_t)res : 0u);
        s->result = (uint32_t)res;
        s->completed = seq;
        __asm__ volatile("dmb ish" ::: "memory");
        s->state = BMHD_DONE;                    /* folder results carry their own errors */
        __asm__ volatile("dsb ish; sev" ::: "memory");
        return;
    }
    if (cd) {                                    /* v1.42: the CD drive */
        res = cmd == BMHD_CD_READ ? bm_cd_read(lba, n, s->data)
            : cmd == BMHD_CD_RAW ? bm_cd_raw(lba, n, s->data) : bm_cd_play(cmd, lba, n);
        if (res < 0) {
            static uint32_t nlog;
            if (nlog++ < 50) kprintf("[BM-CD] command %u: %u + %u -> %d\n", cmd, lba, n, res);
        }
    }
    else if (un >= (uint32_t)nunits) res = -1;
    else if (cmd == BMHD_READ && n == 1 && lba >= BMHD_FSV_LBA && units[un].fs)      /* v2.07: its file system */
        res = hdfs_block(units[un].fs->data, units[un].fs->size, units[un].fstype, BMHD_FSV_LBA, lba - BMHD_FSV_LBA, (uint8_t *)s->data) ? 1 : -2;
    else if (n == 0 || n > BMHD_BUF / 512u || lba >= units[un].blocks || n > units[un].blocks - lba) res = -2;
    else if (cmd == BMHD_WRITE && units[un].readonly) res = -3;
    else if (cmd != BMHD_READ && cmd != BMHD_WRITE) res = -4;
    else {
        int rc = xfer(&units[un], lba, n, (uint8_t *)s->data, cmd == BMHD_WRITE);
        res = rc ? -10 + rc : (int32_t)n;
        hd_count((int)un, cmd == BMHD_READ ? n * 512u : 0u, cmd == BMHD_WRITE ? n * 512u : 0u);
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
        static const char *const de[] = { "", "NICHT GEFUNDEN", "NICHT LESBAR", "KEIN SPEICHER", "ORDNER FEHLT", "ZU KLEIN", "DATEISYSTEM FEHLT" };
        static const char *const enm[] = { "", "NOT FOUND", "UNREADABLE", "NO MEMORY", "NO FOLDER", "TOO SMALL", "NO FILE SYSTEM" };
        int k = (int)(put_dh(tmp, hd_err_unit) - tmp);
        tmp[k++] = ':'; tmp[k++] = ' ';
        const char *a = (en ? enm : de)[hd_err < 7 ? hd_err : 0];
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
        if (m > 99) m = 99;
        if (m > 9) tmp[k++] = (char)('0' + m / 10);
        tmp[k++] = (char)('0' + m % 10);
        const char *a = en ? " MOUNTED" : " EINGEBUNDEN";
        while (*a && k < 38) tmp[k++] = *a++;
        tmp[k] = 0;
        t = tmp;
    }
    int i = 0;
    for (; t[i] && i < n - 1; i++) buf[i] = t[i];
    buf[i] = 0;
}

#ifdef BM_FAT_HOST_TEST
volatile struct bmhd_shared *bm_hd_test_page(void) { return page; }
#endif

#ifndef BM_FAT_HOST_TEST
/* Pi4000: start stages for the keyboard and amiga/log.txt. bmhd.device
   writes reserved[1] = 0x8000 | drives once Kickstart ran its init. */
int bm_hd_kick_ready(void)
{
    volatile struct bmhd_shared *s = __atomic_load_n(&page, __ATOMIC_ACQUIRE);
    if (s) return (s->reserved[1] & 0x8000u) != 0;
    /* v2.04 (issue #91): Kickstart 1.x (before version 36) knows no Zorro III
       boards, so it never starts bmhd.device, and the keyboard stayed off for
       the whole 20 s. There is nothing to wait for: four seconds. */
    extern volatile uint64_t bm_m68k_start_tick;
    const volatile uint8_t *v = (const volatile uint8_t *)(0xffffff9000f80000ull + 12u);   /* the ROM's version; 256 KB ROMs are there twice */
    uint32_t ver = (uint32_t)v[0] << 8 | v[1];
    if (ver < 30 || ver >= 36) return 0;
    uint64_t t, f, st = __atomic_load_n(&bm_m68k_start_tick, __ATOMIC_ACQUIRE);
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t)); __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return st && t - st >= 4u * f;
}
/* core 2, every round */
void bm_hd_stage_service(void)
{
    static int stage;
    extern void bm_log_ev(int, int, int, uint32_t);
    extern volatile uint64_t bm_m68k_start_tick;
    volatile struct bmhd_shared *s = __atomic_load_n(&page, __ATOMIC_ACQUIRE);
    uint64_t t, f;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t)); __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    if (stage == 0 && bm_m68k_start_tick) { stage = 1; bm_log_ev(9, 1, 0, 0); }
    if (stage == 1 && s && (s->reserved[1] & 0x8000u)) {
        { extern void bm_time(const char *); bm_time("Amiga: Kickstart has its drives"); }
        stage = 2; bm_log_ev(9, 2, 0, s->reserved[1] & 0xffu);
        kprintf("[PI4000] Kickstart hat %u Laufwerk(e) angemeldet\n", s->reserved[1] & 0xffu);
    }
    if (stage == 2 && bm_hd_last_req) { stage = 3; bm_log_ev(9, 3, 0, 0); kprintf("[PI4000] AmigaOS liest vom Laufwerk\n"); }
    if (stage == 3 && t - bm_hd_last_req > 3u * f) { stage = 4; bm_log_ev(9, 4, 0, 0); kprintf("[PI4000] Start fertig\n"); }
    /* v1.31: after the start bmhd.device may wait with the semaphore (see
       BMHD_MT_OK). bmhd.device clears the word at every Amiga start; then a
       drive request must come and 3 s pass without one before it is set. */
    {
        static int armed, seen;
        static uint64_t since;
        if (s && (s->reserved[1] & 0x8000u) && s->reserved[2] != BMHD_MT_OK) {
            if (!armed) { armed = 1; seen = 0; since = t; }
            if (bm_hd_last_req > since) seen = 1;
            if (seen && t - bm_hd_last_req > 3u * f) {
                s->reserved[2] = BMHD_MT_OK;
                armed = 0;
                kprintf("[PI4000] drives: the Amiga keeps running while they work\n");
            }
        } else armed = 0;
    }
}
#endif
