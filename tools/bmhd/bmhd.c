/* bmhd.c — BM-Amiga: bmhd.device, the Amiga's hard disk images.
 *
 * Lives in the Emu68 ROM board and is started from there at boot. It knows
 * nothing about SD cards: it hands sector numbers to the kernel through one
 * shared page (machine/arm/bm_hd.h) and the kernel reads or writes the
 * image file. At start it mounts every image the kernel offers:
 *   - with a Rigid Disk Block: every partition in it,
 *   - without: the whole image as one partition (UAE's "plain hardfile").
 *
 * SPDX-License-Identifier: MIT
 */
#include "amiga.h"
#include "../../machine/arm/bm_hd.h"

#define NAME    "bmhd.device"
#define VERSION 1
#define REVISION 0
#define IDSTR   "bmhd.device 1.0 (07.12.2026) BM-Amiga"

struct BMHDDev;
struct BMUnit { struct BMHDDev *dev; ULONG num; };
struct BMHDDev {
    struct Library lib;
    UWORD pad;
    BPTR seg;
    volatile struct bmhd_shared *mb;
    struct SignalSemaphore sem;
    ULONG seq;
    struct BMUnit unit[BMHD_UNITS];
    char used[16][32];               /* DOS names mounted so far */
    int nused;
    ULONG mounted;
};

/* RTF_AUTOINIT table, the RomTag (stubs.S) points here. The device lives in
   ROM: no writable static data anywhere, everything is in struct BMHDDev. */
extern void init_stub(void), functab(void);
const APTR inittab[4] = { (APTR)sizeof(struct BMHDDev), (APTR)functab, 0, (APTR)init_stub };

/* the kernel writes the page's address over this when it loads the device */
volatile ULONG bmhd_page = BMHD_PLACEHOLDER;

/* ---- tiny helpers --------------------------------------------------------- */

void *memset(void *d, int c, unsigned long n) { UBYTE *p = d; while (n--) *p++ = (UBYTE)c; return d; }
void *memcpy(void *d, const void *s, unsigned long n) { UBYTE *p = d; const UBYTE *q = s; while (n--) *p++ = *q++; return d; }

static void dbg(const char *s) { while (*s) dbg_char(*s++); }
static void dbg_hex(ULONG v) { for (int i = 28; i >= 0; i -= 4) dbg_char("0123456789abcdef"[(v >> i) & 15]); }

/* ---- talking to the kernel ------------------------------------------------ */

/* one request at a time: the page is shared. During the start under
   Forbid() (a semaphore there once let the folder driver stall); once the
   kernel says AmigaOS is up (BMHD_MT_OK), with the semaphore - then only the
   task using the drive waits, the mouse and everything else keep running. */
static int page_lock(struct BMHDDev *d)
{
    if (d->mb->reserved[2] == BMHD_MT_OK) { ObtainSemaphore(&d->sem); return 1; }
    Forbid();
    return 0;
}
static void page_unlock(struct BMHDDev *d, int sem)
{
    if (sem) ReleaseSemaphore(&d->sem); else Permit();
}

/* n sectors (n <= BMHD_CHUNK/512) at lba, to or from buf; 0 = ok */
static LONG xfer1(struct BMHDDev *d, ULONG unit, ULONG lba, ULONG n, UBYTE *buf, int wr)
{
    volatile struct bmhd_shared *m = d->mb;
    ULONG bytes = n * 512;
    LONG res;
    int sem = page_lock(d);
    if (wr) CopyMem(buf, (void *)m->data, bytes);
    m->cmd = wr ? BMHD_WRITE : BMHD_READ;
    m->unit = unit;
    m->lba = lba;
    m->count = n;
    m->seq = ++d->seq;
    m->state = BMHD_REQ;
    for (;;) {
        ULONG st = m->state;
        if ((st == BMHD_DONE || st == BMHD_ERROR) && m->completed == d->seq) break;
    }
    res = (LONG)m->result;
    if (res > 0 && !wr) CopyMem((void *)m->data, buf, bytes);
    m->state = BMHD_IDLE;
    page_unlock(d, sem);
    return res == (LONG)n ? 0 : (res == -3 ? TDERR_WriteProt : TDERR_NotSpecified);
}

static LONG xfer(struct BMHDDev *d, ULONG unit, ULONG lba, ULONG n, UBYTE *buf, int wr)
{
    while (n) {
        ULONG k = n > BMHD_CHUNK / 512 ? BMHD_CHUNK / 512 : n;
        LONG e = xfer1(d, unit, lba, k, buf, wr);
        if (e) return e;
        lba += k; n -= k; buf += k * 512;
    }
    return 0;
}

/* ---- mounting ------------------------------------------------------------- */

#define ID_RDSK 0x5244534Bu
#define ID_PART 0x50415254u

static void patch_fs(struct DeviceNode *dn, ULONG dostype)
{
    struct FileSysResource *fsr = OpenResource("FileSystem.resource");
    if (!fsr) return;
    for (struct Node *n = fsr->fsr_FileSysEntries.lh_Head; n && n->ln_Succ; n = n->ln_Succ) {
        struct FileSysEntry *fse = (struct FileSysEntry *)n;
        if (fse->fse_DosType != dostype) continue;
        ULONG *dst = &dn->dn_Type, *src = &fse->fse_Type;
        for (int i = 0; i < 9; i++)
            if (fse->fse_PatchFlags & (1u << i)) dst[i] = src[i];
        return;
    }
}

static int name_used(char names[][32], int n, const char *s)
{
    for (int i = 0; i < n; i++) {
        int k = 0;
        while (names[i][k] && names[i][k] == s[k]) k++;
        if (!names[i][k] && !s[k]) return 1;
    }
    return 0;
}

static void mount(struct BMHDDev *d, struct Library *eb, APTR cd, ULONG unit, const char *name, ULONG *env, LONG bootpri, int boot)
{
    char *dname = AllocMem(32, MEMF_PUBLIC | MEMF_CLEAR);
    ULONG *pp = AllocMem(4 * 24, MEMF_PUBLIC | MEMF_CLEAR);
    if (!dname || !pp) return;
    int i = 0;
    for (; name[i] && i < 26; i++) dname[i] = name[i];
    dname[i] = 0;
    while (name_used(d->used, d->nused, dname) && i < 30) {   /* DH0 twice: DH0_1 */
        dname[i] = '_'; dname[i + 1] = '1'; dname[i + 2] = 0;
        if (name_used(d->used, d->nused, dname)) dname[i + 1] = '2';
        break;
    }
    if (d->nused < 16) { int k = 0; for (; dname[k]; k++) d->used[d->nused][k] = dname[k]; d->used[d->nused][k] = 0; d->nused++; }
    pp[0] = (ULONG)dname;
    pp[1] = (ULONG)NAME;
    pp[2] = unit;
    pp[3] = 0;
    ULONG ts = env[0] < 19 ? env[0] : 19;
    for (ULONG k = 0; k <= ts; k++) pp[4 + k] = env[k];
    /* de_BootBlocks 0: Kickstart's strap then boots the drive through the
       board's BootPoint (dos.library straight away) instead of looking for
       a boot block - a hard disk partition has none (strap 40.1, $F8463E) */
    if (ts >= 19) pp[4 + 19] = 0;
    struct DeviceNode *dn = MakeDosNode(eb, pp);
    if (!dn) { dbg("[BMHD] MakeDosNode failed\n"); return; }
    patch_fs(dn, ts >= 16 ? env[16] : 0x444F5300u);
    AddBootNode(eb, boot ? bootpri : -128, ADNF_STARTPROC, dn, cd);
    d->mounted++;
    dbg("[BMHD] mounted "); dbg(dname); dbg(" type "); dbg_hex(ts >= 16 ? env[16] : 0); dbg("\n");
}


/* ---- file systems from the RDB (PFS3, SFS, newer FFS ...) ---------------- */

#define ID_FSHD 0x46534844u
#define ID_LSEG 0x4C534547u

/* LoadSeg for a hunk file in memory: dos.library is not up yet at boot.
   Returns the seglist as a BPTR, 0 on error. */
static BPTR load_hunks(const ULONG *p, const ULONG *end)
{
    if (*p++ != 0x3F3) return 0;
    while (*p) { p += *p + 1; if (p >= end) return 0; }      /* resident library names */
    p++;
    ULONG tsize = *p++, first = *p++, last = *p++;
    (void)tsize;
    ULONG nh = last - first + 1;
    if (nh == 0 || nh > 64) return 0;
    ULONG *hunk[64];
    for (ULONG i = 0; i < nh; i++) {
        ULONG sz = (p[i] & 0x3fffffffu) * 4, fl = MEMF_PUBLIC | MEMF_CLEAR;
        if ((p[i] >> 30) == 1) fl |= MEMF_CHIP;
        ULONG *h = AllocMem(sz + 8, fl);
        if (!h) return 0;                               /* (leaks the rest: boot only) */
        h[0] = sz + 8;
        h[1] = 0;
        hunk[i] = h + 2;
        if (i) hunk[i - 1][-1] = (ULONG)(h + 1) >> 2;
    }
    p += nh;
    ULONG cur = 0;
    while (p < end && cur < nh) {
        ULONG type = *p++ & 0x3fffffffu;
        switch (type) {
        case 0x3E9: case 0x3EA: {                       /* CODE, DATA */
            ULONG n = *p++;
            CopyMem(p, hunk[cur], n * 4);
            p += n;
            break;
        }
        case 0x3EB: p++; break;                         /* BSS: cleared already */
        case 0x3EC: case 0x3F8:                         /* RELOC32 */
            for (;;) {
                ULONG n = *p++;
                if (!n) break;
                ULONG t = *p++;
                if (t >= nh) return 0;
                for (ULONG k = 0; k < n; k++) {
                    UBYTE *a = (UBYTE *)hunk[cur] + *p++;
                    *(ULONG *)a += (ULONG)hunk[t];
                }
            }
            break;
        case 0x3FC: case 0x3F7: {                       /* RELOC32SHORT, DREL32 */
            const UWORD *w = (const UWORD *)p;
            for (;;) {
                ULONG n = *w++;
                if (!n) break;
                ULONG t = *w++;
                if (t >= nh) return 0;
                for (ULONG k = 0; k < n; k++) {
                    UBYTE *a = (UBYTE *)hunk[cur] + *w++;
                    *(ULONG *)a += (ULONG)hunk[t];
                }
            }
            if ((ULONG)w & 2) w++;
            p = (const ULONG *)w;
            break;
        }
        case 0x3F0:                                     /* SYMBOL */
            while (*p) { p += *p + 2; }
            p++;
            break;
        case 0x3F1: case 0x3E8: p += *p + 1; break;      /* DEBUG, NAME */
        case 0x3F2: cur++; break;                       /* END */
        default: return 0;
        }
    }
    CacheClearU();
    return (ULONG)(hunk[0] - 1) >> 2;
}

static struct FileSysEntry *fs_find(struct FileSysResource *fsr, ULONG dostype)
{
    for (struct Node *n = fsr->fsr_FileSysEntries.lh_Head; n && n->ln_Succ; n = n->ln_Succ)
        if (((struct FileSysEntry *)n)->fse_DosType == dostype) return (struct FileSysEntry *)n;
    return 0;
}

static void load_filesystems(struct BMHDDev *d, ULONG u, ULONG fshd, UBYTE *blk)
{
    struct FileSysResource *fsr = OpenResource("FileSystem.resource");
    if (!fsr) return;
    int guard = 0;
    while (fshd != 0xffffffffu && guard++ < 16) {
        if (xfer(d, u, fshd, 1, blk, 0)) return;
        ULONG *l = (ULONG *)blk;
        if (l[0] != ID_FSHD) return;
        ULONG next = l[4], dostype = l[8], version = l[9], lseg = l[18];
        ULONG fsfields[9];
        for (int k = 0; k < 9; k++) fsfields[k] = l[11 + k];
        ULONG patch = l[10];
        struct FileSysEntry *have = fs_find(fsr, dostype);
        if (!have || have->fse_Version < version) {
            /* the LSEG chain: 123 data longs per block */
            ULONG cap = 2048 * 1024, got = 0;
            ULONG *buf = AllocMem(cap, MEMF_PUBLIC);
            int ok = buf != 0, g2 = 0;
            while (ok && lseg != 0xffffffffu && g2++ < 4000) {
                if (xfer(d, u, lseg, 1, blk, 0)) { ok = 0; break; }
                l = (ULONG *)blk;
                if (l[0] != ID_LSEG || got + 123 * 4 > cap) { ok = 0; break; }
                CopyMem(l + 5, (UBYTE *)buf + got, 123 * 4);
                got += 123 * 4;
                lseg = l[4];
            }
            BPTR seg = ok ? load_hunks(buf, (ULONG *)((UBYTE *)buf + got)) : 0;
            if (buf) FreeMem(buf, cap);
            struct FileSysEntry *fse = seg ? AllocMem(sizeof *fse, MEMF_PUBLIC | MEMF_CLEAR) : 0;
            if (fse) {
                fse->fse_Node.ln_Name = NAME;
                fse->fse_DosType = dostype;
                fse->fse_Version = version;
                fse->fse_PatchFlags = patch | (1u << 7);        /* always the seglist */
                ULONG *dst = &fse->fse_Type;
                for (int k = 0; k < 9; k++) dst[k] = fsfields[k];
                fse->fse_SegList = seg;
                Forbid();
                AddHead(&fsr->fsr_FileSysEntries, &fse->fse_Node);
                Permit();
                dbg("[BMHD] file system from the RDB: "); dbg_hex(dostype); dbg(" version "); dbg_hex(version); dbg("\n");
            } else dbg("[BMHD] could not load a file system from the RDB\n");
        }
        fshd = next;
    }
}

static void mount_unit(struct BMHDDev *d, struct Library *eb, APTR cd, ULONG u, UBYTE *blk)
{
    volatile struct bmhd_unit *ui = &d->mb->unit_info[u];
    ULONG blocks = ui->blocks;
    /* a Rigid Disk Block in the first 16 sectors? */
    for (ULONG b = 0; b < 16 && b < blocks; b++) {
        if (xfer(d, u, b, 1, blk, 0)) return;
        ULONG *l = (ULONG *)blk;
        if (l[0] != ID_RDSK) continue;
        ULONG part = l[7];                    /* rdb_PartitionList */
        ULONG fshd = l[8];                    /* rdb_FileSysHeaderList */
        if (fshd != 0xffffffffu && fshd < blocks) {
            load_filesystems(d, u, fshd, blk);
            if (xfer(d, u, b, 1, blk, 0)) return;
        }
        int guard = 0;
        while (part != 0xffffffffu && part < blocks && guard++ < 32) {
            if (xfer(d, u, part, 1, blk, 0)) return;
            l = (ULONG *)blk;
            if (l[0] != ID_PART) break;
            ULONG next = l[4], flags = l[5];
            char nm[32];
            UBYTE len = blk[36];
            if (len > 30) len = 30;
            for (int k = 0; k < len; k++) nm[k] = (char)blk[37 + k];
            nm[len] = 0;
            ULONG env[20];
            for (int k = 0; k < 20; k++) env[k] = l[32 + k];
            if (!(flags & 2))                 /* PBFF_NOMOUNT */
                mount(d, eb, cd, u, nm, env, (LONG)env[15], flags & 1);
            part = next;
        }
        return;
    }
    /* plain hardfile: the whole image is one partition */
    ULONG secs = ui->sectors ? ui->sectors : 32, surf = ui->surfaces ? ui->surfaces : 1;
    ULONG res = ui->reserved ? ui->reserved : 2;
    if (xfer(d, u, 0, 1, blk, 0)) return;
    ULONG dostype = *(ULONG *)blk;
    if ((dostype & 0xffffff00u) != 0x444F5300u) dostype = 0x444F5303u;   /* unformatted: FFS intl */
    ULONG env[20];
    memset(env, 0, sizeof env);
    env[0] = 19;                    /* de_TableSize   */
    env[1] = 128;                   /* de_SizeBlock (longs) */
    env[3] = surf;                  /* de_Surfaces    */
    env[4] = 1;                     /* de_SectorPerBlock */
    env[5] = secs;                  /* de_BlocksPerTrack */
    env[6] = res;                   /* de_Reserved    */
    env[9] = 0;                     /* de_LowCyl      */
    env[10] = blocks / (secs * surf) - 1;
    env[11] = 30;                   /* de_NumBuffers  */
    env[12] = MEMF_PUBLIC;          /* de_BufMemType  */
    env[13] = 0x7fffffffu;          /* de_MaxTransfer */
    env[14] = 0x7ffffffeu;          /* de_Mask        */
    env[15] = (ULONG)ui->bootpri;   /* de_BootPri     */
    env[16] = dostype;              /* de_DosType     */
    env[19] = 0;                    /* de_BootBlocks: none, DOS boots it */
    char nm[32];
    for (int k = 0; k < 31; k++) { nm[k] = ui->dosname[k]; if (!nm[k]) break; }
    nm[31] = 0;
    mount(d, eb, cd, u, nm, env, (LONG)ui->bootpri, 1);
}


/* ---- folder drives: a DOS handler ----------------------------------------
   Each folder of amiga/hdd is a volume served by this handler. It turns DOS
   packets into requests on the shared page; the kernel looks the paths up
   on the card's FAT. Read-only for now: writing answers "write protected". */

struct DosPacket { struct Message *dp_Link; APTR dp_Port; LONG dp_Type, dp_Res1, dp_Res2;
                   LONG dp_Arg1, dp_Arg2, dp_Arg3, dp_Arg4, dp_Arg5, dp_Arg6, dp_Arg7; };
struct FileLock  { BPTR fl_Link; LONG fl_Key; LONG fl_Access; APTR fl_Task; BPTR fl_Volume; };
struct FileHandleA { struct Message *fh_Link; APTR fh_Port; APTR fh_Type; LONG fh_Buf, fh_Pos, fh_End;
                     LONG fh_Funcs, fh_Func2, fh_Func3, fh_Arg1, fh_Arg2; };
struct InfoData  { LONG id_NumSoftErrors, id_UnitNumber, id_DiskState, id_NumBlocks, id_NumBlocksUsed,
                   id_BytesPerBlock, id_DiskType; BPTR id_VolumeNode; LONG id_InUse; };
struct DosListV  { BPTR dol_Next; LONG dol_Type; APTR dol_Task; BPTR dol_Lock;
                   LONG dol_VolumeDate[3]; BPTR dol_LockList; LONG dol_DiskType; LONG pad; BPTR dol_Name; };
_Static_assert(__builtin_offsetof(struct FileHandleA, fh_Arg1) == 36, "fh");
_Static_assert(__builtin_offsetof(struct DosListV, dol_DiskType) == 32, "dol");

#define BADDR(b) ((void *)((ULONG)(b) << 2))
#define MKBADDR(p) ((BPTR)((ULONG)(p) >> 2))
#define DOSTRUE  (-1)
#define ERR_NOT_FOUND 205
#define ERR_WRONG_TYPE 212
#define ERR_WRITE_PROT 214
#define ERR_SEEK 219
#define ERR_NO_MORE 232
#define ERR_UNKNOWN 209
#define ERR_NOMEM 103

struct FH { ULONG key, pos, size; };
struct FS {
    struct BMHDDev *d; ULONG unit;
    APTR port; struct Library *dos;
    struct DosListV *vol, *newvol; ULONG rootkey, rootdays, rootmins, ntrace;
    struct bmhd_fsinfo fi;
};

/* one request on the page with the fsinfo / data coming back;
   in: inlen bytes to put on the page first (writes, two names) */
static LONG fs_call_in(struct FS *fs, ULONG cmd, ULONG lba, ULONG count, ULONG arg,
                       const char *name, const void *in, ULONG inlen, void *out, ULONG outmax)
{
    struct BMHDDev *d = fs->d;
    volatile struct bmhd_shared *m = d->mb;
    LONG res;
    int tr = fs->ntrace < 12;                    /* amiga/log.txt: the first requests step by step */
    if (tr) { fs->ntrace++; dbg("[BMHD] Ordner "); dbg_char((char)('0' + fs->unit)); dbg(" Anfrage "); dbg_hex(cmd); dbg("\n"); }
    /* one request on the page at a time - see page_lock() */
    int sem = page_lock(d);
    if (name) {
        ULONG i = 0;
        for (; name[i] && i < 255; i++) m->data[i] = (UBYTE)name[i];
        m->data[i] = 0;
    }
    if (in && inlen) CopyMem((APTR)in, (void *)m->data, inlen);
    m->cmd = cmd; m->unit = fs->unit; m->lba = lba; m->count = count; m->arg = arg;
    m->seq = ++d->seq;
    m->state = BMHD_REQ;
    for (;;) {
        ULONG st = m->state;
        if ((st == BMHD_DONE || st == BMHD_ERROR) && m->completed == d->seq) break;
    }
    res = (LONG)m->result;
    if (out && res >= 0) {
        ULONG n = cmd == BMHD_FS_READ ? (ULONG)res : sizeof(struct bmhd_fsinfo);
        if (n > outmax) n = outmax;
        CopyMem((void *)m->data, out, n);
    }
    m->state = BMHD_IDLE;
    page_unlock(d, sem);
    if (tr) { dbg("[BMHD] Ordner Antwort "); dbg_hex((ULONG)res); dbg("\n"); }
    return res;
}
static LONG fs_call(struct FS *fs, ULONG cmd, ULONG lba, ULONG count, ULONG arg,
                    const char *name, void *out, ULONG outmax)
{
    return fs_call_in(fs, cmd, lba, count, arg, name, 0, 0, out, outmax);
}
/* a kernel result <0 as an AmigaDOS error code */
static LONG fs_err(LONG r, LONG dflt) { return r <= -100 && r > -400 ? -r : dflt; }

static BPTR new_lock(struct FS *fs, ULONG key)
{
    struct FileLock *l = AllocMem(sizeof *l, MEMF_PUBLIC | MEMF_CLEAR);
    if (!l) return 0;
    l->fl_Key = (LONG)key;
    l->fl_Access = -2;                           /* SHARED_LOCK */
    l->fl_Task = fs->port;
    l->fl_Volume = MKBADDR(fs->vol);
    return MKBADDR(l);
}
static ULONG lock_key(struct FS *fs, BPTR lock)
{
    if (!lock) return fs->rootkey;
    return (ULONG)((struct FileLock *)BADDR(lock))->fl_Key;
}

static void bstr_from(const UBYTE *b, char *out, int max)
{
    int n = b ? b[0] : 0, i = 0;
    for (; i < n && i < max - 1; i++) out[i] = (char)b[1 + i];
    out[i] = 0;
}

static void fill_fib(struct FS *fs, UBYTE *fib, ULONG diskkey)
{
    struct bmhd_fsinfo *fi = &fs->fi;
    LONG t = fi->type == 3 ? 1 : fi->type == 1 ? 2 : -3;     /* ST_ROOT, ST_USERDIR, ST_FILE */
    memset(fib, 0, 260);
    *(ULONG *)(fib + 0) = diskkey;
    *(LONG *)(fib + 4) = t;
    int n = 0;
    while (fi->name[n] && n < 106) { fib[9 + n] = (UBYTE)fi->name[n]; n++; }
    fib[8] = (UBYTE)n;
    *(LONG *)(fib + 120) = t;
    *(ULONG *)(fib + 124) = fi->size;
    *(ULONG *)(fib + 128) = (fi->size + 511) / 512;
    *(ULONG *)(fib + 132) = fi->days;
    *(ULONG *)(fib + 136) = fi->mins;
    *(ULONG *)(fib + 140) = fi->ticks;
}

static void info_fill(struct FS *fs, struct InfoData *id)
{
    ULONG sp[2] = { 0, 0 };
    LONG r = fs_call_in(fs, BMHD_FS_INFO, 0, 0, 0, 0, 0, 0, sp, sizeof sp);
    memset(id, 0, sizeof *id);
    id->id_UnitNumber = (LONG)fs->unit;
    id->id_DiskState = fs->d->mb->unit_info[fs->unit].readonly ? 80 : 82;   /* ID_WRITE_PROTECTED / ID_VALIDATED */
    id->id_NumBlocks = 8000000;                  /* the card's numbers, or about 4 GB half free */
    id->id_NumBlocksUsed = 4000000;
    if (r >= 0 && sp[0]) { id->id_NumBlocks = (LONG)sp[0]; id->id_NumBlocksUsed = (LONG)(sp[0] - sp[1]); }
    id->id_BytesPerBlock = 512;
    id->id_DiskType = 0x444F5300;                /* ID_DOS_DISK */
    id->id_VolumeNode = MKBADDR(fs->vol);
}

static struct FH *open_fh(struct FS *fs, ULONG key, LONG *err)
{
    if (fs_call(fs, BMHD_FS_EXAMINE, key, 0, 0, 0, &fs->fi, sizeof fs->fi) < 0) { *err = ERR_NOT_FOUND; return 0; }
    if (fs->fi.type != 2) { *err = ERR_WRONG_TYPE; return 0; }
    struct FH *h = AllocMem(sizeof *h, MEMF_PUBLIC | MEMF_CLEAR);
    if (!h) { *err = ERR_NOMEM; return 0; }
    h->key = key; h->size = fs->fi.size;
    return h;
}

/* Pi4000: the reply to a packet with exec alone (what dos.library's
   ReplyPkt does). The startup packet comes while dos.library may still be
   setting itself up - calling into it then held the whole boot. */
static void reply_pkt(struct FS *fs, struct DosPacket *pk, LONG r1, LONG r2)
{
    APTR rp = pk->dp_Port;
    struct Message *m = pk->dp_Link;
    pk->dp_Port = fs->port;
    m->mn_Node.ln_Name = (char *)pk;
    pk->dp_Res1 = r1;
    pk->dp_Res2 = r2;
    PutMsg(rp, m);
}

/* dos.library and the volume, once DOS is there.
   v0.86: the volume list is only tried, never waited for. Whoever sends us a
   packet may hold that list (Wanderer looking at every drive, for one):
   waiting here for it then holds them both forever. Not there yet - the
   main loop tries again a moment later. */
static void fs_dos(struct FS *fs)
{
    if (!fs->dos) {
        Forbid();
        fs->dos = FindName((UBYTE *)SysBase + 378, "dos.library");     /* ExecBase->LibList */
        Permit();
        if (!fs->dos) return;
        dbg("[BMHD] Ordner-Treiber: dos.library da\n");
    }
    if (fs->vol) return;
    struct BMHDDev *d = fs->d;
    if (!fs->newvol) {
        dbg("[BMHD] Ordner-Treiber: Datentraeger anlegen\n");
        fs->newvol = (struct DosListV *)DOS3(fs->dos, LVO_MakeDosEntry, d->mb->unit_info[fs->unit].volname, 2, 0);
        dbg("[BMHD] Ordner-Treiber: MakeDosEntry "); dbg_hex((ULONG)fs->newvol); dbg("\n");
        if (!fs->newvol) return;
        fs->newvol->dol_Task = fs->port;
        fs->newvol->dol_DiskType = 0x444F5300;
        fs->newvol->dol_VolumeDate[0] = (LONG)fs->rootdays;
        fs->newvol->dol_VolumeDate[1] = (LONG)fs->rootmins;
    }
    if (!DOS3(fs->dos, LVO_AttemptLockDosList, 8 | 2, 0, 0))      /* LDF_VOLUMES | LDF_WRITE */
        return;
    DOS3(fs->dos, LVO_AddDosEntry, fs->newvol, 0, 0);
    DOS3(fs->dos, LVO_UnLockDosList, 8 | 2, 0, 0);
    fs->vol = fs->newvol;
    dbg("[BMHD] Ordner-Treiber "); dbg_char((char)('0' + fs->unit)); dbg(": Datentraeger angemeldet\n");
}

void fs_main(struct BMHDDev *d, ULONG unit)
{
    struct FS fsv, *fs = &fsv;
    memset(fs, 0, sizeof *fs);
    fs->d = d; fs->unit = unit;
    dbg("[BMHD] Ordner-Treiber "); dbg_char((char)('0' + unit)); dbg(" startet\n");
    UBYTE *proc = FindTask(0);
    fs->port = proc + 92;                        /* pr_MsgPort */
    struct Message *msg;
    struct DosPacket *pk;
    WaitPort(fs->port);
    msg = GetMsg(fs->port);
    pk = (struct DosPacket *)msg->mn_Node.ln_Name;
    dbg("[BMHD] Ordner-Treiber: Startpaket\n");
    struct DeviceNode *dn = BADDR(pk->dp_Arg3);
    LONG rk = fs_call(fs, BMHD_FS_LOOKUP, 0, 0, 0, "", &fs->fi, sizeof fs->fi);
    if (rk <= 0) {
        dbg("[BMHD] Ordner-Treiber: Wurzel fehlt\n");
        reply_pkt(fs, pk, 0, ERR_NOT_FOUND);
        return;
    }
    fs->rootkey = (ULONG)rk;
    fs->rootdays = fs->fi.days; fs->rootmins = fs->fi.mins;
    dn->dn_Task = fs->port;
    reply_pkt(fs, pk, DOSTRUE, 0);
    dbg("[BMHD] folder handler up\n");
    /* v0.86: a drive that is not booted from starts once DOS runs, and may
       hear nothing until someone opens it - so it makes its volume now */
    if (d->mb->unit_info[unit].bootpri < 0) fs_dos(fs);
    /* the volume only once the first packet comes: while DOS is still
       starting up, MakeDosEntry/AddDosEntry from here broke the boot
       (alert 0100000F, then a reset) */

    ULONG npk = 0;
    for (;;) {
        /* no volume yet (v0.86): once DOS is there it is tried every 0.1 s,
           whether packets come or not */
        if (!fs->vol && fs->dos && fs->newvol) {
            fs_dos(fs);
            struct List *ml = (struct List *)((UBYTE *)fs->port + 20);     /* mp_MsgList */
            if (!fs->vol && !ml->lh_Head->ln_Succ) {
                DOS3(fs->dos, LVO_Delay, 5, 0, 0);
                continue;
            }
        } else
            WaitPort(fs->port);
        while ((msg = GetMsg(fs->port))) {
            pk = (struct DosPacket *)msg->mn_Node.ln_Name;
            LONG r1 = 0, r2 = 0;
            fs_dos(fs);
            if (npk < 400) {                         /* amiga/log.txt: what DOS asked */
                npk++;
                dbg("[BMHD] Einheit "); dbg_char((char)('0' + unit)); dbg(" Paket "); dbg_hex((ULONG)pk->dp_Type); dbg("\n");
            }
            switch (pk->dp_Type) {
            case 8: {                                         /* LOCATE_OBJECT */
                char nm[256];
                bstr_from(BADDR(pk->dp_Arg2), nm, sizeof nm);
                LONG k = fs_call(fs, BMHD_FS_LOOKUP, lock_key(fs, pk->dp_Arg1), 0, 0, nm, &fs->fi, sizeof fs->fi);
                if (k > 0) { r1 = new_lock(fs, (ULONG)k); if (!r1) r2 = ERR_NOMEM; }
                else r2 = ERR_NOT_FOUND;
                break;
            }
            case 15:                                          /* FREE_LOCK */
                if (pk->dp_Arg1) FreeMem(BADDR(pk->dp_Arg1), sizeof(struct FileLock));
                r1 = DOSTRUE;
                break;
            case 19:                                          /* COPY_DIR */
                r1 = new_lock(fs, lock_key(fs, pk->dp_Arg1));
                if (!r1) r2 = ERR_NOMEM;
                break;
            case 1030: {                                      /* COPY_DIR_FH */
                struct FH *h = (struct FH *)pk->dp_Arg1;
                r1 = h ? new_lock(fs, h->key) : 0;
                break;
            }
            case 29: case 1031: {                             /* PARENT, PARENT_FH */
                ULONG k = pk->dp_Type == 29 ? lock_key(fs, pk->dp_Arg1) : ((struct FH *)pk->dp_Arg1)->key;
                LONG p = fs_call(fs, BMHD_FS_PARENT, k, 0, 0, 0, 0, 0);
                if (p > 0) r1 = new_lock(fs, (ULONG)p);
                else if (p == 0) { r1 = 0; r2 = 0; }
                else r2 = ERR_NOT_FOUND;
                break;
            }
            case 23: case 1034: {                             /* EXAMINE_OBJECT, EXAMINE_FH */
                ULONG k = pk->dp_Type == 23 ? lock_key(fs, pk->dp_Arg1) : ((struct FH *)pk->dp_Arg1)->key;
                if (fs_call(fs, BMHD_FS_EXAMINE, k, 0, 0, 0, &fs->fi, sizeof fs->fi) < 0) { r2 = ERR_NOT_FOUND; break; }
                fill_fib(fs, BADDR(pk->dp_Arg2), 0);
                r1 = DOSTRUE;
                break;
            }
            case 24: {                                        /* EXAMINE_NEXT */
                UBYTE *fib = BADDR(pk->dp_Arg2);
                ULONG idx = *(ULONG *)fib;
                LONG k = fs_call(fs, BMHD_FS_NEXT, lock_key(fs, pk->dp_Arg1), idx, 0, 0, &fs->fi, sizeof fs->fi);
                if (k < 0) { r2 = ERR_NO_MORE; break; }
                fill_fib(fs, fib, idx + 1);
                r1 = DOSTRUE;
                break;
            }
            case 1005: case 1004: case 1006: case 1026: {     /* FINDINPUT, FINDUPDATE, FINDOUTPUT, FH_FROM_LOCK */
                struct FileHandleA *fh = BADDR(pk->dp_Arg1);
                ULONG key;
                if (pk->dp_Type == 1026) key = lock_key(fs, pk->dp_Arg2);
                else {
                    char nm[256];
                    bstr_from(BADDR(pk->dp_Arg3), nm, sizeof nm);
                    LONG k = -205;
                    if (pk->dp_Type != 1005)                  /* may create: OUTPUT empties, UPDATE keeps */
                        k = fs_call(fs, BMHD_FS_CREATE, lock_key(fs, pk->dp_Arg2), 0, pk->dp_Type == 1004 ? 1 : 0,
                                    nm, &fs->fi, sizeof fs->fi);
                    if (pk->dp_Type == 1006 && k <= 0) { r2 = fs_err(k, ERR_UNKNOWN); break; }
                    if (k <= 0 && pk->dp_Type == 1004 && k != -214) { r2 = fs_err(k, ERR_UNKNOWN); break; }
                    if (k <= 0)                               /* FINDINPUT, or UPDATE on a read-only drive */
                        k = fs_call(fs, BMHD_FS_LOOKUP, lock_key(fs, pk->dp_Arg2), 0, 0, nm, &fs->fi, sizeof fs->fi);
                    if (k <= 0) { r2 = fs_err(k, ERR_NOT_FOUND); break; }
                    key = (ULONG)k;
                }
                struct FH *h = open_fh(fs, key, &r2);
                if (!h) break;
                fh->fh_Arg1 = (LONG)h;
                fh->fh_Port = 0;                              /* not interactive */
                if (pk->dp_Type == 1026 && pk->dp_Arg2) FreeMem(BADDR(pk->dp_Arg2), sizeof(struct FileLock));
                r1 = DOSTRUE;
                break;
            }
            case 82: {                                        /* READ */
                struct FH *h = (struct FH *)pk->dp_Arg1;
                UBYTE *buf = (UBYTE *)pk->dp_Arg2;
                LONG want = pk->dp_Arg3, done = 0;
                while (want > 0) {
                    ULONG n = (ULONG)want > BMHD_CHUNK ? BMHD_CHUNK : (ULONG)want;
                    LONG got = fs_call(fs, BMHD_FS_READ, h->key, n, h->pos, 0, buf + done, n);
                    if (got < 0) { done = -1; r2 = ERR_NOT_FOUND; break; }
                    if (got == 0) break;
                    h->pos += (ULONG)got; done += got; want -= got;
                    if ((ULONG)got < n) break;
                }
                r1 = done;
                break;
            }
            case 1008: {                                      /* SEEK */
                struct FH *h = (struct FH *)pk->dp_Arg1;
                LONG np = pk->dp_Arg2;
                if (pk->dp_Arg3 == 0) np += (LONG)h->pos;           /* OFFSET_CURRENT */
                else if (pk->dp_Arg3 == 1) np += (LONG)h->size;     /* OFFSET_END */
                if (np < 0 || (ULONG)np > h->size) { r1 = -1; r2 = ERR_SEEK; break; }
                r1 = (LONG)h->pos;
                h->pos = (ULONG)np;
                break;
            }
            case 1007:                                        /* END */
                if (pk->dp_Arg1) FreeMem((APTR)pk->dp_Arg1, sizeof(struct FH));
                r1 = DOSTRUE;
                break;
            case 25:                                          /* DISK_INFO */
                info_fill(fs, BADDR(pk->dp_Arg1));
                r1 = DOSTRUE;
                break;
            case 26:                                          /* INFO */
                info_fill(fs, BADDR(pk->dp_Arg2));
                r1 = DOSTRUE;
                break;
            case 40:                                          /* SAME_LOCK */
                r1 = lock_key(fs, pk->dp_Arg1) == lock_key(fs, pk->dp_Arg2) ? DOSTRUE : 0;
                break;
            case 7:                                           /* CURRENT_VOLUME */
                r1 = MKBADDR(fs->vol);
                break;
            case 1027: case 27: case 31: case 5:              /* IS_FILESYSTEM, FLUSH, INHIBIT, DIE */
                r1 = DOSTRUE;
                break;
            case 87: {                                        /* WRITE */
                struct FH *h = (struct FH *)pk->dp_Arg1;
                const UBYTE *buf = (const UBYTE *)pk->dp_Arg2;
                LONG want = pk->dp_Arg3, done = 0;
                while (want > 0) {
                    ULONG n = (ULONG)want > BMHD_CHUNK ? BMHD_CHUNK : (ULONG)want;
                    LONG w = fs_call_in(fs, BMHD_FS_WRITE, h->key, n, h->pos, 0, buf + done, n, 0, 0);
                    if (w < 0) { r2 = fs_err(w, ERR_UNKNOWN); break; }
                    h->pos += (ULONG)w; done += w; want -= w;
                    if (h->pos > h->size) h->size = h->pos;
                }
                r1 = r2 ? -1 : done;
                break;
            }
            case 1022: {                                      /* SET_FILE_SIZE */
                struct FH *h = (struct FH *)pk->dp_Arg1;
                LONG ns = pk->dp_Arg2;
                if (pk->dp_Arg3 == 0) ns += (LONG)h->pos;           /* OFFSET_CURRENT */
                else if (pk->dp_Arg3 == 1) ns += (LONG)h->size;     /* OFFSET_END */
                if (ns < 0) { r1 = -1; r2 = ERR_SEEK; break; }
                LONG r = fs_call(fs, BMHD_FS_SETSIZE, h->key, 0, (ULONG)ns, 0, 0, 0);
                if (r < 0) { r1 = -1; r2 = fs_err(r, ERR_UNKNOWN); break; }
                h->size = (ULONG)ns;
                if (h->pos > h->size) h->pos = h->size;
                r1 = ns;
                break;
            }
            case 16: {                                        /* DELETE_OBJECT */
                char nm[256];
                bstr_from(BADDR(pk->dp_Arg2), nm, sizeof nm);
                LONG r = fs_call(fs, BMHD_FS_DELETE, lock_key(fs, pk->dp_Arg1), 0, 0, nm, 0, 0);
                if (r < 0) r2 = fs_err(r, ERR_NOT_FOUND); else r1 = DOSTRUE;
                break;
            }
            case 17: {                                        /* RENAME_OBJECT */
                char two[512];
                bstr_from(BADDR(pk->dp_Arg2), two, 256);
                ULONG l1 = 0;
                while (two[l1]) l1++;
                bstr_from(BADDR(pk->dp_Arg4), two + l1 + 1, 256);
                ULONG l2 = 0;
                while (two[l1 + 1 + l2]) l2++;
                LONG r = fs_call_in(fs, BMHD_FS_RENAME, lock_key(fs, pk->dp_Arg1), 0, lock_key(fs, pk->dp_Arg3),
                                    0, two, l1 + l2 + 2, 0, 0);
                if (r < 0) r2 = fs_err(r, ERR_NOT_FOUND); else r1 = DOSTRUE;
                break;
            }
            case 22: {                                        /* CREATE_DIR */
                char nm[256];
                bstr_from(BADDR(pk->dp_Arg2), nm, sizeof nm);
                LONG k = fs_call(fs, BMHD_FS_MKDIR, lock_key(fs, pk->dp_Arg1), 0, 0, nm, &fs->fi, sizeof fs->fi);
                if (k <= 0) { r2 = fs_err(k, ERR_UNKNOWN); break; }
                r1 = new_lock(fs, (ULONG)k);
                if (!r1) r2 = ERR_NOMEM;
                break;
            }
            case 21: case 28: case 34:                        /* SET_PROTECT SET_COMMENT SET_DATE: FAT keeps none */
                if (fs->d->mb->unit_info[fs->unit].readonly) r2 = ERR_WRITE_PROT;
                else r1 = DOSTRUE;
                break;
            case 1001:                                        /* SET_OWNER */
                r1 = DOSTRUE;
                break;
            case 4097: case 4098:                             /* ADD_NOTIFY, REMOVE_NOTIFY (v0.77): taken, */
                r1 = DOSTRUE;                                 /* never fired - the drive changes only from here */
                break;
            default:
                dbg("[BMHD] unbekanntes Paket "); dbg_hex((ULONG)pk->dp_Type); dbg("\n");
                r1 = 0; r2 = ERR_UNKNOWN;
                break;
            }
            reply_pkt(fs, pk, r1, r2);
        }
    }
}

/* a seglist DOS can start: pushes the device and unit, calls fs_main */
static BPTR handler_seg(struct BMHDDev *d, ULONG unit)
{
    UWORD *m = AllocMem(40, MEMF_PUBLIC | MEMF_CLEAR);
    if (!m) return 0;
    ULONG *l = (ULONG *)m;
    l[0] = 40;                       /* the segment's size */
    l[1] = 0;                        /* next segment */
    UWORD *c = m + 4;
    *c++ = 0x2F3C; *c++ = (UWORD)(unit >> 16); *c++ = (UWORD)unit;                      /* move.l #unit,-(sp) */
    *c++ = 0x2F3C; *c++ = (UWORD)((ULONG)d >> 16); *c++ = (UWORD)(ULONG)d;              /* move.l #dev,-(sp)  */
    *c++ = 0x4EB9; *c++ = (UWORD)((ULONG)fs_main >> 16); *c++ = (UWORD)(ULONG)fs_main;  /* jsr fs_main        */
    *c++ = 0x508F;                                                                       /* addq.l #8,sp       */
    *c++ = 0x4E75;                                                                       /* rts                */
    CacheClearU();
    return MKBADDR(l + 1);
}

static void mount_folder(struct BMHDDev *d, struct Library *eb, APTR cd, ULONG u)
{
    volatile struct bmhd_unit *ui = &d->mb->unit_info[u];
    ULONG env[20];
    memset(env, 0, sizeof env);
    env[0] = 19; env[1] = 128; env[3] = 1; env[4] = 1; env[5] = 1; env[10] = 1;
    env[11] = 5; env[12] = MEMF_PUBLIC; env[13] = 0x7fffffff; env[14] = 0x7ffffffe;
    env[15] = (ULONG)ui->bootpri; env[16] = 0x444F5300; env[19] = 0;
    char *dname = AllocMem(32, MEMF_PUBLIC | MEMF_CLEAR);
    ULONG *pp = AllocMem(4 * 24, MEMF_PUBLIC | MEMF_CLEAR);
    if (!dname || !pp) return;
    for (int i = 0; i < 15 && ui->dosname[i]; i++) dname[i] = ui->dosname[i];
    pp[0] = (ULONG)dname; pp[1] = (ULONG)NAME; pp[2] = u; pp[3] = 0;
    for (int k = 0; k < 20; k++) pp[4 + k] = env[k];
    struct DeviceNode *dn = MakeDosNode(eb, pp);
    if (!dn) return;
    dn->dn_SegList = handler_seg(d, u);
    dn->dn_GlobalVec = (BPTR)-1;
    dn->dn_StackSize = 8192;
    dn->dn_Priority = 10;
    if (!dn->dn_SegList) return;
    AddBootNode(eb, ui->bootpri, ADNF_STARTPROC, dn, cd);
    d->mounted++;
    dbg("[BMHD] folder drive "); dbg(dname); dbg("\n");
}

/* ---- device entry points (called through stubs.S) ------------------------- */


/* A board of our own for the boot: strap boots a DOS drive by calling the
   BootPoint of the board its boot node names, and that code starts
   dos.library (UAE's hard disk board does the same). In RAM: a ConfigDev
   whose diag area (er_Reserved0c) holds just the boot code. */
static APTR boot_board(struct Library *eb)
{
    static const UBYTE code[] = {
        0x43, 0xFA, 0x00, 0x18,         /* lea   dosname(pc),a1          */
        0x2C, 0x78, 0x00, 0x04,         /* movea.l 4.w,a6                */
        0x4E, 0xAE, 0xFF, 0xA0,         /* jsr   FindResident(a6)        */
        0x4A, 0x80,                     /* tst.l d0                      */
        0x67, 0x08,                     /* beq.s done                    */
        0x20, 0x40,                     /* movea.l d0,a0                 */
        0x20, 0x68, 0x00, 0x16,         /* movea.l rt_Init(a0),a0        */
        0x4E, 0x90,                     /* jsr   (a0)                    */
        0x4E, 0x75,                     /* done: rts                     */
        'd','o','s','.','l','i','b','r','a','r','y',0
    };
    UBYTE *da = AllocMem(64, MEMF_PUBLIC | MEMF_CLEAR);
    UBYTE *cd = AllocConfigDev(eb);
    if (!da || !cd) return 0;
    da[0] = 0x90;                       /* da_Config: DAC_WORDWIDE | DAC_CONFIGTIME */
    da[3] = 64;                         /* da_Size                       */
    da[7] = 16;                         /* da_BootPoint: the code below  */
    for (unsigned i = 0; i < sizeof code; i++) da[16 + i] = code[i];
    CacheClearU();
    cd[16] = 0xC0 | 0x10;               /* er_Type: Zorro II, diag area valid */
    cd[17] = 0x70;                      /* er_Product                    */
    *(UWORD *)(cd + 20) = 0x6d73;       /* er_Manufacturer               */
    *(ULONG *)(cd + 28) = (ULONG)da;    /* er_Reserved0c: the diag area  */
    *(ULONG *)(cd + 32) = (ULONG)da;    /* cd_BoardAddr                  */
    *(ULONG *)(cd + 36) = 0x10000;      /* cd_BoardSize                  */
    AddConfigDev(eb, cd);
    return cd;
}

/* rtg.c: the built-in Picasso96 card, uaegfx.card */
void rtg_install(volatile struct bmhd_shared *m);

struct BMHDDev *dev_init(struct BMHDDev *d, BPTR seg)
{
    d->seg = seg;
    d->lib.lib_Node.ln_Type = NT_DEVICE;
    d->lib.lib_Node.ln_Name = NAME;
    d->lib.lib_Flags = 6;            /* LIBF_SUMUSED | LIBF_CHANGED */
    d->lib.lib_Version = VERSION;
    d->lib.lib_Revision = REVISION;
    d->lib.lib_IdString = IDSTR;
    InitSemaphore(&d->sem);
    for (int i = 0; i < (int)BMHD_UNITS; i++) { d->unit[i].dev = d; d->unit[i].num = (ULONG)i; }
    ULONG page = bmhd_page;
    /* not patched (no kernel support): the placeholder's top byte. Not the
       whole placeholder - the kernel patches every copy of it it finds. */
    d->mb = (volatile struct bmhd_shared *)page;
    if ((page >> 24) == (BMHD_PLACEHOLDER >> 24) || !page || d->mb->magic != BMHD_MAGIC) {
        dbg("[BMHD] no page from the kernel\n");
        d->mb = 0;
        return d;
    }
    d->mb->reserved[2] = 0;          /* v1.30: Forbid() until the kernel says AmigaOS is up */
    rtg_install(d->mb);              /* uaegfx.card (rtg.c), before the drives */
    ULONG n = d->mb->units;
    dbg("[BMHD] page at "); dbg_hex(page); dbg(", units "); dbg_hex(n); dbg("\n");
    if (!n) { d->mb->reserved[1] = 0x8000u; return d; }
    struct Library *eb = OpenLibrary("expansion.library", 36);
    UBYTE *blk = AllocMem(512, MEMF_PUBLIC);
    if (eb && blk) {
        APTR cd = boot_board(eb);                      /* our own, for booting - as UAE does */
        if (!cd) cd = FindConfigDev(eb, 0, 0x6d73, 2); /* else the Emu68 ROM board's */
        for (ULONG u = 0; u < n && u < BMHD_UNITS; u++)
            if (!d->mb->unit_info[u].present) continue;
            else if (d->mb->unit_info[u].flags & BMHD_UF_FOLDER) mount_folder(d, eb, cd, u);
            else mount_unit(d, eb, cd, u, blk);
    }
    if (blk) FreeMem(blk, 512);
    if (eb) CloseLibrary(eb);
    d->mb->reserved[1] = 0x8000u | (d->mounted & 0xff);    /* for the menu (bm_hd_status) */
    return d;
}

LONG dev_open(struct BMHDDev *d, struct IOStdReq *io, ULONG unit, ULONG flags)
{
    (void)flags;
    /* folder units open too: AROS's strap opens the boot node's device and
       asks TD_CHANGESTATE before it boots from it - a failed open meant
       "no disk" and AROS never started from a folder drive. Block commands
       on a folder unit are refused in dev_beginio. */
    if (!d->mb || unit >= d->mb->units || unit >= BMHD_UNITS || !d->mb->unit_info[unit].present) {
        io->io_Error = IOERR_OPENFAIL;
        return IOERR_OPENFAIL;
    }
    io->io_Unit = &d->unit[unit];
    io->io_Error = 0;
    d->lib.lib_OpenCnt++;
    d->lib.lib_Flags &= ~LIBF_DELEXP;
    return 0;
}

BPTR dev_close(struct BMHDDev *d, struct IOStdReq *io)
{
    io->io_Unit = (APTR)-1;
    io->io_Device = (APTR)-1;
    if (d->lib.lib_OpenCnt) d->lib.lib_OpenCnt--;
    return 0;                        /* in ROM: never expunged */
}

BPTR dev_expunge(struct BMHDDev *d) { (void)d; return 0; }
ULONG dev_null(void) { return 0; }
LONG dev_abort(struct IOStdReq *io) { (void)io; return 0; }

static const UWORD cmds[] = {
    CMD_READ, CMD_WRITE, CMD_UPDATE, CMD_CLEAR, TD_MOTOR, TD_SEEK, TD_FORMAT, TD_REMOVE,
    TD_CHANGENUM, TD_CHANGESTATE, TD_PROTSTATUS, TD_GETDRIVETYPE, TD_ADDCHANGEINT, TD_REMCHANGEINT,
    TD_GETGEOMETRY, TD_READ64, TD_WRITE64, TD_SEEK64, TD_FORMAT64,
    NSCMD_DEVICEQUERY, NSCMD_TD_READ64, NSCMD_TD_WRITE64, NSCMD_TD_SEEK64, NSCMD_TD_FORMAT64, 0
};

void dev_beginio(struct BMHDDev *d, struct IOStdReq *io)
{
    struct BMUnit *un = io->io_Unit;
    ULONG u = un->num;
    volatile struct bmhd_unit *ui = &d->mb->unit_info[u];
    LONG err = 0;
    io->io_Error = 0;
    UWORD cmd = io->io_Command;
    if ((ui->flags & BMHD_UF_FOLDER) &&
        (cmd == CMD_READ || cmd == CMD_WRITE || cmd == TD_FORMAT || cmd == TD_READ64 || cmd == TD_WRITE64 ||
         cmd == TD_FORMAT64 || cmd == NSCMD_TD_READ64 || cmd == NSCMD_TD_WRITE64 || cmd == NSCMD_TD_FORMAT64 ||
         cmd == TD_GETGEOMETRY))
        cmd = 0xffff;                                 /* a folder has no blocks */
    switch (cmd) {
    case CMD_READ: case CMD_WRITE: case TD_FORMAT:
    case TD_READ64: case TD_WRITE64: case TD_FORMAT64:
    case NSCMD_TD_READ64: case NSCMD_TD_WRITE64: case NSCMD_TD_FORMAT64: {
        UWORD c = io->io_Command;
        int is64 = c == TD_READ64 || c == TD_WRITE64 || c == TD_FORMAT64 ||
                   c == NSCMD_TD_READ64 || c == NSCMD_TD_WRITE64 || c == NSCMD_TD_FORMAT64;
        int wr = !(c == CMD_READ || c == TD_READ64 || c == NSCMD_TD_READ64);
        ULONG hi = is64 ? io->io_Actual : 0, lo = io->io_Offset, len = io->io_Length;
        io->io_Actual = 0;
        if ((lo | len) & 511) { err = IOERR_BADLENGTH; break; }
        if (hi >> 9) { err = IOERR_BADADDRESS; break; }
        ULONG lba = (hi << 23) | (lo >> 9), n = len >> 9;
        if (lba > ui->blocks || n > ui->blocks - lba) { err = IOERR_BADADDRESS; break; }
        if (wr && ui->readonly) { err = TDERR_WriteProt; break; }
        err = xfer(d, u, lba, n, io->io_Data, wr);
        if (!err) io->io_Actual = len;
        break;
    }
    case TD_GETGEOMETRY: {
        struct DriveGeometry *g = io->io_Data;
        ULONG secs = ui->sectors ? ui->sectors : 32, heads = ui->surfaces ? ui->surfaces : 1;
        if (io->io_Length < sizeof *g) { err = IOERR_BADLENGTH; break; }
        memset(g, 0, sizeof *g);
        g->dg_SectorSize = 512;
        g->dg_TotalSectors = ui->blocks;
        g->dg_Heads = heads;
        g->dg_TrackSectors = secs;
        g->dg_CylSectors = secs * heads;
        g->dg_Cylinders = ui->blocks / (secs * heads);
        g->dg_BufMemType = MEMF_PUBLIC;
        io->io_Actual = sizeof *g;
        break;
    }
    case TD_PROTSTATUS: io->io_Actual = ui->readonly ? 1 : 0; break;
    case TD_CHANGENUM:  io->io_Actual = 1; break;
    case TD_CHANGESTATE: io->io_Actual = 0; break;
    case TD_GETDRIVETYPE: io->io_Actual = 1; break;
    case TD_ADDCHANGEINT: case TD_REMCHANGEINT:
    case CMD_UPDATE: case CMD_CLEAR: case TD_MOTOR: case TD_SEEK: case TD_SEEK64:
    case NSCMD_TD_SEEK64: case TD_REMOVE: case CMD_START: case CMD_STOP: case CMD_FLUSH:
        io->io_Actual = 0;
        break;
    case NSCMD_DEVICEQUERY: {
        struct NSDeviceQueryResult *q = io->io_Data;
        if (io->io_Length < 16) { err = IOERR_BADLENGTH; break; }
        q->DevQueryFormat = 0;
        q->SizeAvailable = 16;
        q->DeviceType = NSDEVTYPE_TRACKDISK;
        q->DeviceSubType = 0;
        q->SupportedCommands = (UWORD *)cmds;
        io->io_Actual = 16;
        break;
    }
    default:
        err = IOERR_NOCMD;
        break;
    }
    /* TD_ADDCHANGEINT keeps the request; everything else is done now */
    io->io_Error = (BYTE)err;
    if (io->io_Command == TD_ADDCHANGEINT && !err) return;
    if (!(io->io_Flags & IOF_QUICK)) ReplyMsg(io);
}
