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
#define REVISION 1
#define IDSTR   "bmhd.device 1.1 (20.12.2026) Pi4000"

struct BMHDDev;
struct BMUnit { struct BMHDDev *dev; ULONG num; };
struct BMHDDev {
    struct Library lib;
    UWORD pad;
    BPTR seg;
    volatile struct bmhd_shared *mb;
    struct SignalSemaphore sem;
    ULONG seq;
    struct BMUnit unit[BMHD_UNIT_NOS];    /* by unit number, the CD drive (BMHD_CD_UNIT) too */
    struct BMUnit ctl;               /* v1.52: BMHD_CTL_UNIT, for C:CPUSpeed */
    char used[64][32];               /* DOS names mounted so far */
    int nused;
    ULONG mounted;
    /* v1.42, the CD drive */
    struct List cd_ints;             /* TD_ADDCHANGEINT requests */
    struct Interrupt cd_vbl;         /* looks for a disc change every frame */
    ULONG cd_vbl_on, cd_seen, cd_ua, cd_nlog;
    ULONG cd_told;                   /* v1.68: the play_seq whose end was reported */
    UBYTE cd_aud[8];                 /* mode page 0E: the four outputs' channel and volume */
    UBYTE sense[18];                 /* for REQUEST SENSE */
    /* v1.51: log.txt, per hard disk unit: refused commands, SCSI commands */
    UBYTE hd_nerr[BMHD_UNIT_NOS], hd_nscsi[BMHD_UNIT_NOS];
    /* the hard disks' own task: see hd_task() */
    struct MsgPort hd_port;
    struct Task hd_tc;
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

#define UNIT_CH(u) ("0123456789abcdefgh"[(u) % BMHD_UNIT_NOS])      /* a unit number in the log */
/* what the kernel says of a hard disk, by its unit number */
static volatile struct bmhd_unit *unit_ui(struct BMHDDev *d, ULONG unit)
{
    return bmhd_unit_at(d->mb, bmhd_unit_index(unit));
}

static int name_used(char names[][32], int n, const char *s)
{
    for (int i = 0; i < n; i++) {
        int k = 0;                           /* DOS names: case does not count */
        while (names[i][k] && (names[i][k] | 32) == (s[k] | 32)) k++;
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
    for (char c = '1'; c <= '9' && name_used(d->used, d->nused, dname); c++) {   /* DH0 twice: DH0_1 */
        dname[i] = '_'; dname[i + 1] = c; dname[i + 2] = 0;
    }
    if (d->nused < 64) { int k = 0; for (; dname[k]; k++) d->used[d->nused][k] = dname[k]; d->used[d->nused][k] = 0; d->nused++; }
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
        case 0x3FC: case 0x3F7: case 0x3FD: {           /* RELOC32SHORT, DREL32, RELRELOC32 (from there to here) */
            const UWORD *w = (const UWORD *)p;
            for (;;) {
                ULONG n = *w++;
                if (!n) break;
                ULONG t = *w++;
                if (t >= nh) return 0;
                for (ULONG k = 0; k < n; k++) {
                    UBYTE *a = (UBYTE *)hunk[cur] + *w++;
                    *(ULONG *)a += (ULONG)hunk[t] - (type == 0x3FD ? (ULONG)a : 0);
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
        if (!have || have->fse_Version < version || !(have->fse_PatchFlags & (1u << 7)) || !have->fse_SegList) {   /* AROS lists some it does not have */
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
            } else dbg("[BMHD] could not load this file system\n");
        }
        fshd = next;
    }
}

/* v1.51, log.txt: one line per partition of an RDB - where it lies, its
   type and flags, and a warning if it ends after the end of the file. A
   file system that cannot read a partition's last block reports "no disk"
   (issue #23); this line shows why. */
static void part_log(const char *nm, ULONG flags, const ULONG *env, ULONG blocks)
{
    ULONG bsize = env[1] * 4, spb = env[4] ? env[4] : 1;
    ULONG per = bsize >= 512 ? bsize / 512 : 1;         /* 512-byte sectors per block */
    ULONG cyl = env[3] * env[5] * spb * per;             /* sectors per cylinder */
    ULONG first = env[9] * cyl, end = (env[10] + 1) * cyl;   /* end: the first sector after it */
    dbg("[BMHD]   partition "); dbg(nm); dbg(" type "); dbg_hex(env[16]);
    dbg(" sectors "); dbg_hex(first); dbg("-"); dbg_hex(end ? end - 1 : 0);
    dbg(" block "); dbg_hex(bsize); dbg(" flags "); dbg_hex(flags);
    dbg(" interleave "); dbg_hex(env[8]); dbg(" maxtransfer "); dbg_hex(env[13]);
    dbg(" mask "); dbg_hex(env[14]); dbg(" bootpri "); dbg_hex(env[15]); dbg("\n");
    if (!cyl || end > blocks || end < first)
        dbg("[BMHD]   ! this partition ends after the end of the file\n");
}

static void mount_unit(struct BMHDDev *d, struct Library *eb, APTR cd, ULONG u, UBYTE *blk)
{
    volatile struct bmhd_unit *ui = unit_ui(d, u);
    ULONG blocks = ui->blocks;
    /* a Rigid Disk Block in the first 16 sectors? */
    for (ULONG b = 0; b < 16 && b < blocks; b++) {
        if (xfer(d, u, b, 1, blk, 0)) return;
        ULONG *l = (ULONG *)blk;
        if (l[0] != ID_RDSK) continue;
        ULONG part = l[7];                    /* rdb_PartitionList */
        ULONG fshd = l[8];                    /* rdb_FileSysHeaderList */
        /* v1.51, log.txt: the RDB's own idea of the disk */
        dbg("[BMHD] unit "); dbg_hex(u); dbg(": RDB at block "); dbg_hex(b);
        dbg(", cylinders "); dbg_hex(l[16]); dbg(" sectors "); dbg_hex(l[17]); dbg(" heads "); dbg_hex(l[18]);
        dbg(", file blocks "); dbg_hex(blocks); dbg("\n");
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
            part_log(nm, flags, env, blocks);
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
    if ((dostype & 0xffffff00u) != 0x444F5300u) {
        /* v2.07: PFS3, SFS ...: its file system, if the kernel has it (bm_hdfs.h) */
        if (!xfer(d, u, BMHD_FSV_LBA, 1, blk, 0) && ((ULONG *)blk)[0] == ID_FSHD) {
            dostype = ((ULONG *)blk)[8];
            load_filesystems(d, u, BMHD_FSV_LBA, blk);
        } else dostype = 0x444F5303u;                                    /* unformatted: FFS intl */
    }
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

struct FH { ULONG key, pos, size; struct FH *next; };       /* next: v1.98, every open file of the drive */
#define LVO_Open          (-30)
#define LVO_Close         (-36)
#define LVO_Read          (-42)
#define LVO_Write         (-48)
#define LVO_Rename        (-78)
#define LVO_DeleteFile    (-72)
#define LVO_Lock          (-84)
#define LVO_UnLock        (-90)
#define LVO_Examine       (-102)
#define LVO_ExNext        (-108)
#define LVO_Info          (-114)
#define LVO_CreateNewProc (-498)
#define LVO_SystemTagList (-606)
#define NP_Entry      0x800003EBu
#define NP_StackSize  0x800003F3u
#define NP_Name       0x800003F4u
#define NP_Priority   0x800003F5u
#define SYS_Input     0x80000021u
#define SYS_Output    0x80000022u

struct FS {
    struct BMHDDev *d; ULONG unit;
    APTR port; struct Library *dos;
    struct DosListV *vol, *newvol; ULONG rootkey, rootdays, rootmins, ntrace;
    struct FileLock *locks;          /* every lock we gave out (chained by fl_Link) */
    struct FH *files;                /* v1.98: and every open file */
    struct bmhd_fsinfo fi;
    /* v1.57, USB0: a medium that comes and goes */
    int usb, have, announced, tried;
    ULONG mgen, tried_gen;
    struct DosListV *stale;          /* the last stick's volume, while locks on it remain */
    UBYTE *tmem;                     /* timer: port (64) + request (40) */
    LONG tsig; int tok, tarmed;
};
#define ID_NO_DISK_PRESENT (-1)
#define ERR_NO_DISK 226
#define LVO_RemDosEntry  (-672)
#define LVO_FreeDosEntry (-702)
static volatile struct bmhd_unit *fs_ui(struct FS *fs)
{
    return fs->usb ? &fs->d->mb->usb.ui : unit_ui(fs->d, fs->unit);
}

/* one request on the page with the fsinfo / data coming back;
   in: inlen bytes to put on the page first (writes, two names) */
static LONG fs_call_once(struct FS *fs, ULONG cmd, ULONG lba, ULONG count, ULONG arg,
                       const char *name, const void *in, ULONG inlen, void *out, ULONG outmax)
{
    struct BMHDDev *d = fs->d;
    volatile struct bmhd_shared *m = d->mb;
    LONG res;
    int tr = fs->ntrace < 12;                    /* amiga/log.txt: the first requests step by step */
    if (tr) { fs->ntrace++; dbg("[BMHD] Ordner "); dbg_char(UNIT_CH(fs->unit)); dbg(" Anfrage "); dbg_hex(cmd); dbg("\n"); }
    /* one request on the page at a time - see page_lock() */
    int sem = page_lock(d);
    if (name) {
        ULONG i = 0;
        for (; name[i] && i < 255; i++) m->data[i] = (UBYTE)name[i];
        m->data[i] = 0;
    }
    if (in && inlen) CopyMem((APTR)in, (void *)m->data, inlen);
    m->cmd = cmd; m->lba = lba; m->count = count; m->arg = arg;
    m->unit = fs->usb ? (BMHD_USB_UNIT | (fs->mgen << 8)) : fs->unit;   /* v1.57: USB0: names its mount */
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
/* v1.98 (issue #65): the kernel has no key left. It hears which ones we still
   hold - every lock and open file of ours - and takes the others back. */
static LONG fs_keep(struct FS *fs)
{
    ULONG k[64], n = 0, first = 1;
    struct FileLock *l = fs->locks;
    struct FH *h = fs->files;
    k[n++] = fs->rootkey;
    for (;;) {
        while (n < 64 && l) { k[n++] = (ULONG)l->fl_Key; l = BADDR(l->fl_Link); }
        while (n < 64 && h) { k[n++] = h->key; h = h->next; }
        ULONG last = !l && !h;
        LONG r = fs_call_once(fs, BMHD_FS_KEEP, first, n, last, 0, k, n * 4, 0, 0);
        if (last || r < 0) return r;
        first = 0; n = 0;
    }
}
static LONG fs_call_in(struct FS *fs, ULONG cmd, ULONG lba, ULONG count, ULONG arg,
                       const char *name, const void *in, ULONG inlen, void *out, ULONG outmax)
{
    LONG r = fs_call_once(fs, cmd, lba, count, arg, name, in, inlen, out, outmax);
    if (r == -ERR_NOMEM && fs_keep(fs) >= 0) r = fs_call_once(fs, cmd, lba, count, arg, name, in, inlen, out, outmax);
    return r;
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
    /* v1.32: the volume node also while it is not in DOS's list yet. During
       the boot DOS makes its locks (SYS:, C:, S:, LIBS: ...) before the
       volume could be added; those locks had no volume. Kickstart 3.1 lets
       that pass, OS 3.9's SetPatch/shell do not: "C:Version not found", the
       assigns seemed gone. Locks made before even the node existed get it
       in fs_dos(). */
    l->fl_Volume = MKBADDR(fs->vol ? fs->vol : fs->newvol);
    l->fl_Link = MKBADDR(fs->locks);
    fs->locks = l;
    return MKBADDR(l);
}
static void free_lock(struct FS *fs, struct FileLock *l)
{
    /* unlink (fl_Link holds BPTRs) */
    struct FileLock *prev = 0, *c = fs->locks;
    while (c && c != l) { prev = c; c = BADDR(c->fl_Link); }
    if (c) { if (prev) prev->fl_Link = c->fl_Link; else fs->locks = BADDR(c->fl_Link); }
    FreeMem(l, sizeof(struct FileLock));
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
    memset(id, 0, sizeof *id);
    id->id_UnitNumber = (LONG)fs->unit;
    if (fs->usb && !fs->have) {                  /* v1.57: USB0: without a stick */
        id->id_DiskState = 80;
        id->id_BytesPerBlock = 512;
        id->id_DiskType = ID_NO_DISK_PRESENT;
        return;
    }
    LONG r = fs_call_in(fs, BMHD_FS_INFO, 0, 0, 0, 0, 0, 0, sp, sizeof sp);
    id->id_DiskState = fs_ui(fs)->readonly ? 80 : 82;   /* ID_WRITE_PROTECTED / ID_VALIDATED */
    id->id_NumBlocks = 8000000;                  /* the card's numbers, or about 4 GB half free */
    id->id_NumBlocksUsed = 4000000;
    if (r >= 0 && sp[0]) { id->id_NumBlocks = (LONG)sp[0]; id->id_NumBlocksUsed = (LONG)(sp[0] - sp[1]); }
    id->id_BytesPerBlock = 512;
    id->id_DiskType = 0x444F5300;                /* ID_DOS_DISK */
    id->id_VolumeNode = MKBADDR(fs->vol ? fs->vol : fs->newvol);
}

static struct FH *open_fh(struct FS *fs, ULONG key, LONG *err)
{
    if (fs_call(fs, BMHD_FS_EXAMINE, key, 0, 0, 0, &fs->fi, sizeof fs->fi) < 0) { *err = ERR_NOT_FOUND; return 0; }
    if (fs->fi.type != 2) { *err = ERR_WRONG_TYPE; return 0; }
    struct FH *h = AllocMem(sizeof *h, MEMF_PUBLIC | MEMF_CLEAR);
    if (!h) { *err = ERR_NOMEM; return 0; }
    h->key = key; h->size = fs->fi.size;
    h->next = fs->files; fs->files = h;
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
    if (fs->usb && !fs->have) return;           /* v1.57: USB0: no stick mounted */
    if (!fs->newvol) {
        dbg("[BMHD] Ordner-Treiber: Datentraeger anlegen\n");
        fs->newvol = (struct DosListV *)DOS3(fs->dos, LVO_MakeDosEntry, fs_ui(fs)->volname, 2, 0);
        dbg("[BMHD] Ordner-Treiber: MakeDosEntry "); dbg_hex((ULONG)fs->newvol); dbg("\n");
        if (!fs->newvol) return;
        fs->newvol->dol_Task = fs->port;
        fs->newvol->dol_DiskType = 0x444F5300;
        fs->newvol->dol_VolumeDate[0] = (LONG)fs->rootdays;
        fs->newvol->dol_VolumeDate[1] = (LONG)fs->rootmins;
        for (struct FileLock *l = fs->locks; l; l = BADDR(l->fl_Link))   /* v1.32: locks from before */
            if (!l->fl_Volume) l->fl_Volume = MKBADDR(fs->newvol);
    }
    if (!DOS3(fs->dos, LVO_AttemptLockDosList, 8 | 2, 0, 0))      /* LDF_VOLUMES | LDF_WRITE */
        return;
    DOS3(fs->dos, LVO_AddDosEntry, fs->newvol, 0, 0);
    DOS3(fs->dos, LVO_UnLockDosList, 8 | 2, 0, 0);
    fs->vol = fs->newvol;
    /* v1.33: DOS runs - the first folder drive starts the Picasso96 helper */
    dbg("[BMHD] Ordner-Treiber "); dbg_char(UNIT_CH(fs->unit)); dbg(": Datentraeger angemeldet\n");
}

/* ---- v1.57: USB0:, the USB stick ------------------------------------------
   The drive is always there; the stick's volume comes when the kernel says
   it is mounted (F11 menu, or by itself when plugged in) and goes when it
   is ejected or pulled. A volume with locks still on it stays in DOS's list
   without a handler (as a floppy's does) until the last lock goes. The
   Workbench hears of both through input events, as from trackdisk. */
static void usb_input(UBYTE cls)
{
    LONG sig = AllocSignal(-1);
    if (sig < 0) return;
    UBYTE *m = AllocMem(64 + 64 + 32, MEMF_PUBLIC | MEMF_CLEAR);
    if (m) {
        UBYTE *port = m, *io = m + 64, *ie = m + 128;
        port[8] = 4;                                          /* NT_MSGPORT */
        port[15] = (UBYTE)sig;                                /* mp_SigBit, mp_Flags PA_SIGNAL */
        *(APTR *)(port + 16) = FindTask(0);
        *(APTR *)(port + 20) = port + 24;                     /* an empty mp_MsgList */
        *(APTR *)(port + 28) = port + 20;
        port[32] = 5;
        io[8] = 5;                                            /* NT_MESSAGE */
        *(APTR *)(io + 14) = port;                            /* mn_ReplyPort */
        *(UWORD *)(io + 18) = 48;
        if (OpenDevice("input.device", 0, io, 0) == 0) {
            ie[4] = cls;                                      /* ie_Class */
            *(UWORD *)(io + 28) = 11;                         /* IND_WRITEEVENT */
            *(ULONG *)(io + 36) = 22;                         /* sizeof(struct InputEvent) */
            *(APTR *)(io + 40) = ie;
            DoIO(io);
            CloseDevice(io);
        }
        FreeMem(m, 64 + 64 + 32);
    }
    FreeSignal(sig);
}
static int locks_on(struct FS *fs, struct DosListV *v)
{
    for (struct FileLock *l = fs->locks; l; l = BADDR(l->fl_Link))
        if (BADDR(l->fl_Volume) == v) return 1;
    return 0;
}
/* out of DOS's list and freed; 0 = not now (the list is busy) */
static int vol_free(struct FS *fs, struct DosListV *v, int listed)
{
    if (listed) {
        if (!DOS3(fs->dos, LVO_AttemptLockDosList, 8 | 2, 0, 0)) return 0;
        DOS3(fs->dos, LVO_RemDosEntry, v, 0, 0);
        DOS3(fs->dos, LVO_UnLockDosList, 8 | 2, 0, 0);
    }
    DOS3(fs->dos, LVO_FreeDosEntry, v, 0, 0);
    return 1;
}
static void usb_gone(struct FS *fs)
{
    struct DosListV *v = fs->vol ? fs->vol : fs->newvol;
    int listed = fs->vol != 0;
    fs->have = 0; fs->vol = fs->newvol = 0;
    if (v) {
        v->dol_Task = 0;                                      /* no handler: "please insert" */
        if (!locks_on(fs, v) && vol_free(fs, v, listed)) v = 0;
        if (v && listed) {
            if (fs->stale && !locks_on(fs, fs->stale) && vol_free(fs, fs->stale, 1)) fs->stale = 0;
            if (!fs->stale) fs->stale = v;                    /* (a third one would only stay listed) */
        }
    }
    if (fs->announced) { fs->announced = 0; usb_input(0x0F); }   /* IECLASS_DISKREMOVED */
    dbg("[BMHD] USB0: Stick weg\n");
}
static void usb_poll(struct FS *fs)
{
    volatile struct bmhd_usb *u = &fs->d->mb->usb;
    ULONG mnt = u->mounted, g = u->mgen;
    if (fs->have && (!mnt || g != fs->mgen)) usb_gone(fs);
    if (!fs->have && mnt && fs->dos && !(fs->tried && fs->tried_gen == g)) {
        fs->mgen = g;
        fs->tried = 1; fs->tried_gen = g;
        LONG rk = fs_call(fs, BMHD_FS_LOOKUP, 0, 0, 0, "", &fs->fi, sizeof fs->fi);
        if (rk > 0) {
            fs->rootkey = (ULONG)rk;
            fs->rootdays = fs->fi.days; fs->rootmins = fs->fi.mins;
            fs->have = 1;
            dbg("[BMHD] USB0: Stick da\n");
        }
    }
    if (fs->have) fs_dos(fs);
    if (fs->vol && !fs->announced) { fs->announced = 1; usb_input(0x10); }   /* IECLASS_DISKINSERTED */
    if (fs->stale && !locks_on(fs, fs->stale) && vol_free(fs, fs->stale, 1)) fs->stale = 0;
}
/* wait for a packet, at most half a second */
static void usb_wait(struct FS *fs)
{
    struct List *ml = (struct List *)((UBYTE *)fs->port + 20);     /* mp_MsgList */
    if (!fs->dos) fs_dos(fs);
    usb_poll(fs);
    if (ml->lh_Head->ln_Succ) return;
    if (!fs->tok) { WaitPort(fs->port); return; }
    UBYTE *treq = fs->tmem + 64;
    if (!fs->tarmed) {
        *(UWORD *)(treq + 28) = 9;                            /* TR_ADDREQUEST */
        *(ULONG *)(treq + 32) = 0;
        *(ULONG *)(treq + 36) = 500000;
        SendIO(treq);
        fs->tarmed = 1;
    }
    ULONG psig = 1u << ((UBYTE *)fs->port)[15];
    Wait(psig | (1u << fs->tsig));
    if (CheckIO(treq)) { WaitIO(treq); fs->tarmed = 0; }
}
static void usb_timer(struct FS *fs)
{
    fs->tsig = AllocSignal(-1);
    fs->tmem = AllocMem(64 + 40, MEMF_PUBLIC | MEMF_CLEAR);
    if (fs->tsig < 0 || !fs->tmem) return;
    UBYTE *port = fs->tmem, *io = fs->tmem + 64;
    port[8] = 4; port[15] = (UBYTE)fs->tsig;
    *(APTR *)(port + 16) = FindTask(0);
    *(APTR *)(port + 20) = port + 24; *(APTR *)(port + 28) = port + 20; port[32] = 5;
    io[8] = 5; *(APTR *)(io + 14) = port; *(UWORD *)(io + 18) = 40;
    fs->tok = OpenDevice("timer.device", 1, io, 0) == 0;      /* UNIT_VBLANK */
}
/* packets that make sense without a stick */
static int usb_nodisk_ok(LONG t)
{
    return t == 15 || t == 1007 || t == 25 || t == 26 || t == 1027 || t == 7 || t == 5 ||
           t == 27 || t == 31 || t == 4097 || t == 4098 || t == 82 || t == 1008;
}

void fs_main(struct BMHDDev *d, ULONG unit)
{
    struct FS fsv, *fs = &fsv;
    memset(fs, 0, sizeof *fs);
    fs->d = d; fs->unit = unit;
    dbg("[BMHD] Ordner-Treiber "); dbg_char(UNIT_CH(unit)); dbg(" startet\n");
    UBYTE *proc = FindTask(0);
    fs->port = proc + 92;                        /* pr_MsgPort */
    struct Message *msg;
    struct DosPacket *pk;
    WaitPort(fs->port);
    msg = GetMsg(fs->port);
    pk = (struct DosPacket *)msg->mn_Node.ln_Name;
    dbg("[BMHD] Ordner-Treiber: Startpaket\n");
    struct DeviceNode *dn = BADDR(pk->dp_Arg3);
    fs->usb = unit == BMHD_USB_UNIT;
    if (fs->usb) {                               /* v1.57: no stick needed to start */
        dn->dn_Task = fs->port;
        reply_pkt(fs, pk, DOSTRUE, 0);
        usb_timer(fs);
        dbg("[BMHD] USB0: Treiber laeuft\n");
        fs_dos(fs);
    } else {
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
    if (unit_ui(d, unit)->bootpri < 0) fs_dos(fs);
    }
    /* the volume only once the first packet comes: while DOS is still
       starting up, MakeDosEntry/AddDosEntry from here broke the boot
       (alert 0100000F, then a reset) */

    ULONG npk = 0;
    for (;;) {
        /* no volume yet (v0.86): once DOS is there it is tried every 0.1 s,
           whether packets come or not */
        if (fs->usb) usb_wait(fs);                   /* v1.57: and the stick coming or going */
        else if (!fs->vol && fs->dos && fs->newvol) {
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
                dbg("[BMHD] Einheit "); dbg_char(UNIT_CH(unit)); dbg(" Paket "); dbg_hex((ULONG)pk->dp_Type); dbg("\n");
            }
            if (fs->usb && !fs->have && !usb_nodisk_ok(pk->dp_Type)) {   /* v1.57: no stick in USB0: */
                reply_pkt(fs, pk, pk->dp_Type == 82 || pk->dp_Type == 87 ? -1 : 0, ERR_NO_DISK);
                continue;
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
                if (pk->dp_Arg1) free_lock(fs, BADDR(pk->dp_Arg1));
                if (fs->stale && !locks_on(fs, fs->stale) && vol_free(fs, fs->stale, 1)) fs->stale = 0;   /* v1.57 */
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
                if (pk->dp_Type == 1026 && pk->dp_Arg2) free_lock(fs, BADDR(pk->dp_Arg2));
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
                if (pk->dp_Arg1) {
                    struct FH **p = &fs->files;
                    while (*p && *p != (struct FH *)pk->dp_Arg1) p = &(*p)->next;
                    if (*p) *p = (*p)->next;
                    FreeMem((APTR)pk->dp_Arg1, sizeof(struct FH));
                }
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
                r1 = MKBADDR(fs->vol ? fs->vol : fs->newvol);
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
                if (fs_ui(fs)->readonly) r2 = ERR_WRITE_PROT;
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
    volatile struct bmhd_unit *ui = unit_ui(d, u);
    ULONG env[20];
    memset(env, 0, sizeof env);
    env[0] = 19; env[1] = 128; env[3] = 1; env[4] = 1; env[5] = 1; env[10] = 1;
    env[11] = 5; env[12] = MEMF_PUBLIC; env[13] = 0x7fffffff; env[14] = 0x7ffffffe;
    env[15] = (ULONG)ui->bootpri; env[16] = 0x444F5300; env[19] = 0;
    char *dname = AllocMem(32, MEMF_PUBLIC | MEMF_CLEAR);
    ULONG *pp = AllocMem(4 * 24, MEMF_PUBLIC | MEMF_CLEAR);
    if (!dname || !pp) return;
    for (int i = 0; i < 15 && ui->dosname[i]; i++) dname[i] = ui->dosname[i];
    /* v1.33: folders come after the hard disks. If a partition of an HDF
       already has this name (its second partition DH1, say), the folder takes
       the next free DHn - before, both were DH1 and the partition stayed away */
    if (name_used(d->used, d->nused, dname))
        for (int n = 0; n < 64; n++) {
            dname[0] = 'D'; dname[1] = 'H';
            if (n < 10) { dname[2] = (char)('0' + n); dname[3] = 0; }
            else { dname[2] = (char)('0' + n / 10); dname[3] = (char)('0' + n % 10); dname[4] = 0; }
            if (!name_used(d->used, d->nused, dname)) break;
        }
    if (d->nused < 64) { int k = 0; for (; dname[k]; k++) d->used[d->nused][k] = dname[k]; d->used[d->nused][k] = 0; d->nused++; }
    pp[0] = (ULONG)dname; pp[1] = (ULONG)NAME; pp[2] = u; pp[3] = 0;
    for (int k = 0; k < 20; k++) pp[4 + k] = env[k];
    struct DeviceNode *dn = MakeDosNode(eb, pp);
    if (!dn) return;
    dn->dn_SegList = handler_seg(d, u);
    dn->dn_GlobalVec = (BPTR)-1;
    dn->dn_StackSize = 8192;
    dn->dn_Priority = 10;
    if (!dn->dn_SegList) return;
    /* v1.33: boot priority -128 = never booted from (the drive "Pi4000",
       say). Without our board the Kickstart has no boot code for it and
       only mounts it - with it, a Kickstart without any other drive
       booted from it and showed a bare Shell. As AROS' bootscan does. */
    AddBootNode(eb, ui->bootpri, ADNF_STARTPROC, dn, ui->bootpri <= -128 ? 0 : cd);
    d->mounted++;
    dbg("[BMHD] folder drive "); dbg(dname); dbg(ui->bootpri <= -128 ? " (not bootable)\n" : "\n");
}

/* v1.57: USB0:, the USB stick - always there on a Pi with the drive, a
   stick or not; never booted from */
static void mount_usb(struct BMHDDev *d, struct Library *eb)
{
    if (!d->mb->usb.present) return;
    if (name_used(d->used, d->nused, "USB0")) { dbg("[BMHD] USB0: the name is taken\n"); return; }
    ULONG env[20];
    memset(env, 0, sizeof env);
    env[0] = 19; env[1] = 128; env[3] = 1; env[4] = 1; env[5] = 1; env[10] = 1;
    env[11] = 5; env[12] = MEMF_PUBLIC; env[13] = 0x7fffffff; env[14] = 0x7ffffffe;
    env[15] = (ULONG)-128; env[16] = 0x444F5300; env[19] = 0;
    char *dname = AllocMem(8, MEMF_PUBLIC | MEMF_CLEAR);
    ULONG *pp = AllocMem(4 * 24, MEMF_PUBLIC | MEMF_CLEAR);
    if (!dname || !pp) return;
    dname[0] = 'U'; dname[1] = 'S'; dname[2] = 'B'; dname[3] = '0';
    pp[0] = (ULONG)dname; pp[1] = (ULONG)NAME; pp[2] = BMHD_USB_UNIT; pp[3] = 0;
    for (int k = 0; k < 20; k++) pp[4 + k] = env[k];
    struct DeviceNode *dn = MakeDosNode(eb, pp);
    if (!dn) return;
    dn->dn_SegList = handler_seg(d, BMHD_USB_UNIT);
    dn->dn_GlobalVec = (BPTR)-1;
    dn->dn_StackSize = 8192;
    dn->dn_Priority = 10;
    if (!dn->dn_SegList) return;
    AddBootNode(eb, -128, ADNF_STARTPROC, dn, 0);
    if (d->nused < 64) { d->used[d->nused][0] = 'U'; d->used[d->nused][1] = 'S'; d->used[d->nused][2] = 'B'; d->used[d->nused][3] = '0'; d->used[d->nused][4] = 0; d->nused++; }
    d->mounted++;
    dbg("[BMHD] USB0 mounted (USB stick drive)\n");
}

/* v1.47: CD0 without anything on the Amiga's disks (F11 Drives "CD0
   automatic"): ODFileSystem from inside this driver, on unit 4, as the
   entry DOSDrivers/CD0 of tools/cd-rom would mount it. For a fresh
   installation from CD, from any Install floppy. Never booted from. */
extern const ULONG odfs_hunks[], odfs_end[];
static void mount_cd(struct BMHDDev *d, struct Library *eb)
{
    if (!(d->mb->reserved[0] & BMHD_OPT_CD0)) return;
    if (name_used(d->used, d->nused, "CD0")) { dbg("[BMHD] CD0: the name is taken\n"); return; }
    BPTR seg = load_hunks(odfs_hunks, odfs_end);
    if (!seg) { dbg("[BMHD] CD0: ODFileSystem did not load\n"); return; }
    ULONG env[20];
    memset(env, 0, sizeof env);
    env[0] = 19; env[1] = 512;                 /* 2048-byte blocks */
    env[3] = 1; env[4] = 1; env[5] = 1;        /* surfaces, sectors per block, blocks per track */
    env[11] = 20; env[12] = MEMF_PUBLIC; env[13] = 0x7fffffff; env[14] = 0x7ffffffe;
    env[15] = (ULONG)-128; env[16] = 0x43443031;   /* CD01 */
    char *dname = AllocMem(8, MEMF_PUBLIC | MEMF_CLEAR);
    ULONG *pp = AllocMem(4 * 24, MEMF_PUBLIC | MEMF_CLEAR);
    if (!dname || !pp) return;
    dname[0] = 'C'; dname[1] = 'D'; dname[2] = '0';
    pp[0] = (ULONG)dname; pp[1] = (ULONG)NAME; pp[2] = BMHD_CD_UNIT; pp[3] = 0;
    for (int k = 0; k < 20; k++) pp[4 + k] = env[k];
    struct DeviceNode *dn = MakeDosNode(eb, pp);
    if (!dn) return;
    dn->dn_SegList = seg;
    dn->dn_GlobalVec = (BPTR)-1;
    dn->dn_StackSize = 16384;
    dn->dn_Priority = 5;
    AddBootNode(eb, -128, ADNF_STARTPROC, dn, 0);
    if (d->nused < 64) { d->used[d->nused][0] = 'C'; d->used[d->nused][1] = 'D'; d->used[d->nused][2] = '0'; d->used[d->nused][3] = 0; d->nused++; }
    d->mounted++;
    dbg("[BMHD] CD0 mounted (ODFileSystem, unit 4)\n");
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
void net_install(volatile struct bmhd_shared *m);
void uahi_install(volatile struct bmhd_shared *m);
void bsd_install(volatile struct bmhd_shared *m);

static void hd_start(struct BMHDDev *d);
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
    for (int i = 0; i < (int)BMHD_UNIT_NOS; i++) { d->unit[i].dev = d; d->unit[i].num = (ULONG)i; }
    d->ctl.dev = d; d->ctl.num = BMHD_CTL_UNIT;
    d->cd_ints.lh_Head = (struct Node *)&d->cd_ints.lh_Tail;
    d->cd_ints.lh_Tail = 0;
    d->cd_ints.lh_TailPred = (struct Node *)&d->cd_ints.lh_Head;
    ULONG page = bmhd_page;
    /* not patched (no kernel support): the placeholder's top byte. Not the
       whole placeholder - the kernel patches every copy of it it finds. */
    d->mb = (volatile struct bmhd_shared *)page;
    if ((page >> 24) == (BMHD_PLACEHOLDER >> 24) || !page || d->mb->magic != BMHD_MAGIC) {
        dbg("[BMHD] no page from the kernel\n");
        d->mb = 0;
        return d;
    }
    d->mb->reserved[2] = 0;          /* v1.31: Forbid() until the kernel says AmigaOS is up */
    d->cd_told = d->mb->cd.play_seq;
    d->cd_aud[0] = 1; d->cd_aud[1] = 255; d->cd_aud[2] = 2; d->cd_aud[3] = 255;
    d->cd_aud[4] = d->cd_aud[5] = d->cd_aud[6] = d->cd_aud[7] = 0;
    d->cd_seen = d->cd_ua = d->mb->cd.changes;   /* v1.42: the disc in at power-on is no change */
    rtg_install(d->mb);              /* uaegfx.card (rtg.c), before the drives */
    net_install(d->mb);              /* v1.43: uaenet.device (net.c) */
    uahi_install(d->mb);             /* uae.resource (ahi.c): sound for uae.audio */
    bsd_install(d->mb);              /* bsdsocket.library (bsdsock.c): the internet without a stack */
    ULONG n = d->mb->units;
    dbg("[BMHD] page at "); dbg_hex(page); dbg(", units "); dbg_hex(n); dbg("\n");
    if (!n && !(d->mb->reserved[0] & BMHD_OPT_CD0) && !d->mb->usb.present) { d->mb->reserved[1] = 0x8000u; return d; }
    struct Library *eb = OpenLibrary("expansion.library", 36);
    UBYTE *blk = AllocMem(512, MEMF_PUBLIC);
    if (eb && blk) {
        APTR cd = boot_board(eb);                      /* our own, for booting - as UAE does */
        if (!cd) cd = FindConfigDev(eb, 0, 0x6d73, 2); /* else the Emu68 ROM board's */
        /* v1.33: hard disks (with all their partitions) first, then the
           folders - so a folder gives way to a partition of the same name */
        for (ULONG u = 0; u < n && u < BMHD_UNITS; u++) {
            volatile struct bmhd_unit *ui = bmhd_unit_at(d->mb, u);
            if (ui->present && !(ui->flags & BMHD_UF_FOLDER)) {
                if (!d->hd_port.mp_SigTask) hd_start(d);
                mount_unit(d, eb, cd, bmhd_unit_no(u), blk);
            }
        }
        for (ULONG u = 0; u < n && u < BMHD_UNITS; u++) {
            volatile struct bmhd_unit *ui = bmhd_unit_at(d->mb, u);
            if (ui->present && (ui->flags & BMHD_UF_FOLDER))
                mount_folder(d, eb, cd, bmhd_unit_no(u));
        }
        mount_cd(d, eb);                               /* v1.47: after the drives' names */
        mount_usb(d, eb);                              /* v1.57: USB0:, the USB stick */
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
    if (d->mb && unit == BMHD_CTL_UNIT) {  /* v1.52: no drive - Pi4000's settings (C:CPUSpeed) */
        io->io_Unit = &d->ctl;
        io->io_Error = 0;
        d->lib.lib_OpenCnt++;
        d->lib.lib_Flags &= ~LIBF_DELEXP;
        return 0;
    }
    if (d->mb && unit == BMHD_CD_UNIT) {   /* v1.42: the CD drive is always there, a disc or not */
        dbg("[BMHD] CD0: OpenDevice unit 4\n");
        io->io_Unit = &d->unit[unit];
        io->io_Error = 0;
        d->lib.lib_OpenCnt++;
        d->lib.lib_Flags &= ~LIBF_DELEXP;
        return 0;
    }
    if (!d->mb || bmhd_unit_index(unit) >= BMHD_UNITS || bmhd_unit_index(unit) >= d->mb->units || !unit_ui(d, unit)->present) {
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


/* ---- v1.42: the CD drive (unit 4) ------------------------------------------
   A CD-ROM drive as on an A4000's SCSI bus: SCSI commands through
   HD_SCSICMD for the CD file system (OS 3.9's CDFileSystem, AmiCDFS ...),
   and trackdisk-style reads of the 2048-byte sectors. The kernel reads the
   image (machine/arm/bm_cd.c); the disc changes from the F11 menu. */

extern void cd_vbl_stub(void);
void cd_vbl(struct BMHDDev *d);

/* n sectors from lba (n <= BMHD_CD_MAXSEC): bytes skip .. skip+take-1 of
   them to dst. The kernel's answer: n, or < 0 (bm_hd.h) */
static LONG cd_ask(struct BMHDDev *d, ULONG cmd, ULONG lba, ULONG n, UBYTE *dst, ULONG skip, ULONG take)
{
    volatile struct bmhd_shared *m = d->mb;
    int sem = page_lock(d);
    m->cmd = cmd;
    m->unit = BMHD_CD_UNIT;
    m->lba = lba;
    m->count = n;
    m->seq = ++d->seq;
    m->state = BMHD_REQ;
    for (;;) {
        ULONG st = m->state;
        if ((st == BMHD_DONE || st == BMHD_ERROR) && m->completed == d->seq) break;
    }
    LONG res = (LONG)m->result;
    if (dst && res == (LONG)n) CopyMem((UBYTE *)m->data + skip, dst, take);
    m->state = BMHD_IDLE;
    page_unlock(d, sem);
    return res;
}

static LONG cd_req(struct BMHDDev *d, ULONG lba, ULONG n, UBYTE *dst, ULONG skip, ULONG take)
{
    return cd_ask(d, BMHD_CD_READ, lba, n, dst, skip, take);
}

/* whole sectors; 0 = ok, else the kernel's error */
static LONG cd_sectors(struct BMHDDev *d, ULONG lba, ULONG n, UBYTE *buf)
{
    while (n) {
        ULONG k = n > BMHD_CD_MAXSEC ? BMHD_CD_MAXSEC : n;
        LONG r = cd_req(d, lba, k, buf, 0, k * 2048);
        if (r != (LONG)k) return r < 0 ? r : -4;
        lba += k; n -= k; buf += k * 2048;
    }
    return 0;
}

/* trackdisk reads: any byte offset and length */
static LONG cd_bytes(struct BMHDDev *d, ULONG hi, ULONG lo, ULONG len, UBYTE *buf)
{
    ULONG lba = (hi << 21) | (lo >> 11), in = lo & 2047;
    while (len) {
        ULONG k = (in + len + 2047) >> 11;
        if (k > BMHD_CD_MAXSEC) k = BMHD_CD_MAXSEC;
        ULONG take = k * 2048 - in;
        if (take > len) take = len;
        LONG r = cd_req(d, lba, k, buf, in, take);
        if (r != (LONG)k) return r < 0 ? r : -4;
        lba += k; len -= take; buf += take; in = 0;
    }
    return 0;
}

/* VERTB server (stubs.S): a disc went in or out -> the change interrupts */
void cd_vbl(struct BMHDDev *d)
{
    ULONG c = d->mb->cd.changes;
    if (c == d->cd_seen) return;
    d->cd_seen = c;
    for (struct Node *n = d->cd_ints.lh_Head; n->ln_Succ; n = n->ln_Succ) {
        struct IOStdReq *r = (struct IOStdReq *)n;
        if (r->io_Data) Cause(r->io_Data);
    }
}

static void put(UBYTE *b, ULONG max, ULONG i, ULONG v) { if (i < max) b[i] = (UBYTE)v; }
static void put32(UBYTE *b, ULONG max, ULONG i, ULONG v)
{
    put(b, max, i, v >> 24); put(b, max, i + 1, v >> 16); put(b, max, i + 2, v >> 8); put(b, max, i + 3, v);
}
/* a CD address: the sector, or minute/second/frame (+ 2 s lead-in) */
static void put_addr(UBYTE *b, ULONG max, ULONG i, ULONG lba, int msf)
{
    if (!msf) { put32(b, max, i, lba); return; }
    lba += 150;
    put(b, max, i, 0); put(b, max, i + 1, lba / 4500); put(b, max, i + 2, lba / 75 % 60); put(b, max, i + 3, lba % 75);
}
static const char inq_vendor[] = "PI4000  CD-ROM          1.42";

/* the mode pages a CD file system may ask for; returns the bytes */
static ULONG mode_page(struct BMHDDev *d, UBYTE *b, ULONG max, ULONG i, ULONG pc)
{
    ULONG s = i;
    if (pc == 0x01 || pc == 0x3f) {                     /* read error recovery */
        put(b, max, i, 0x01); put(b, max, i + 1, 6);
        for (int k = 2; k < 8; k++) put(b, max, i + k, 0);
        i += 8;
    }
    if (pc == 0x0e || pc == 0x3f) {                     /* CD audio control */
        static const UBYTE p[8] = { 0x0e, 14, 4, 0, 0, 0, 0, 75 };
        for (int k = 0; k < 8; k++) { put(b, max, i + k, p[k]); put(b, max, i + 8 + k, d->cd_aud[k]); }
        i += 16;
    }
    if (pc == 0x2a || pc == 0x3f) {                     /* capabilities: reads, plays audio, tray, eject */
        static const UBYTE p[22] = { 0x2a, 20, 0, 0, 0x01, 0x01, 0x29, 0, 0x05, 0x80, 0x01, 0x00,
                                     0x00, 0x40, 0x05, 0x80, 0, 0, 0, 0, 0, 0 };
        for (int k = 0; k < 22; k++) put(b, max, i + k, p[k]);
        i += 22;
    }
    return i - s;
}

/* v1.68: MODE SELECT - only page 0E, the audio outputs' volume, does something */
static void cd_mode_select(struct BMHDDev *d, const UBYTE *b, ULONG n, int ten)
{
    ULONG i = ten ? 8 : 4;
    if (n < i) return;
    i += ten ? ((ULONG)b[6] << 8 | b[7]) : b[3];
    for (; i + 2 <= n; i += 2 + (ULONG)b[i + 1]) {
        if ((b[i] & 0x3f) != 0x0e || i + 12 > n || b[i + 1] < 10) continue;
        for (ULONG k = 0; k < 8 && i + 8 + k < n; k++) d->cd_aud[k] = k & 1 ? b[i + 8 + k] : b[i + 8 + k] & 15;
        cd_ask(d, BMHD_CD_VOLUME, (ULONG)d->cd_aud[0] << 24 | (ULONG)d->cd_aud[1] << 16 | (ULONG)d->cd_aud[2] << 8 | d->cd_aud[3], 0, 0, 0, 0);
    }
}
/* the sense for the player's answers */
static void cd_played(LONG r, ULONG *key, ULONG *asc)
{
    if (r >= 0) return;
    if (r == -1) { *key = 2; *asc = 0x3a; }              /* no disc */
    else if (r == -2) { *key = 5; *asc = 0x21; }         /* outside the disc */
    else if (r == -3) { *key = 5; *asc = 0x64; }         /* not an audio track */
    else if (r == -5) { *key = 5; *asc = 0x2c; }         /* pause while nothing plays */
    else { *key = 3; *asc = 0x11; }
}
#define MSF(p) ((((ULONG)(p)[0] * 60 + (p)[1]) * 75 + (p)[2]) - 150)

static LONG cd_scsi(struct BMHDDev *d, struct IOStdReq *io)
{
    struct SCSICmd *sc = io->io_Data;
    if (!sc || io->io_Length < sizeof *sc || !sc->scsi_Command) return IOERR_BADLENGTH;
    volatile struct bmhd_cd *c = &d->mb->cd;
    const UBYTE *cdb = sc->scsi_Command;
    UBYTE *b = (UBYTE *)sc->scsi_Data;
    ULONG max = b ? sc->scsi_Length : 0, act = 0, key = 0, asc = 0;
    UBYTE op = cdb[0];
    ULONG present = c->present, blocks = c->blocks, nt = c->ntracks;
    sc->scsi_Actual = 0;
    sc->scsi_CmdActual = sc->scsi_CmdLength;
    sc->scsi_Status = 0;
    sc->scsi_SenseActual = 0;
    io->io_Actual = sizeof *sc;
    if (op != 0x12 && op != 0x03 && d->cd_ua != c->changes) {   /* the disc changed: once */
        d->cd_ua = c->changes;
        key = 6; asc = 0x28;
        goto check;
    }
    switch (op) {
    case 0x00:                                           /* TEST UNIT READY */
        if (!present) { key = 2; asc = 0x3a; }
        break;
    case 0x03: {                                         /* REQUEST SENSE */
        ULONG n = cdb[4] < 18 ? cdb[4] : 18;
        for (ULONG i = 0; i < 18; i++) put(b, max, i, d->sense[i]);
        act = n;
        memset(d->sense, 0, sizeof d->sense);
        d->sense[0] = 0x70; d->sense[7] = 10;
        break;
    }
    case 0x12: {                                         /* INQUIRY */
        if (cdb[1] & 1) { key = 5; asc = 0x24; break; }
        put(b, max, 0, 0x05); put(b, max, 1, 0x80); put(b, max, 2, 0x02); put(b, max, 3, 0x02);
        put(b, max, 4, 31); put(b, max, 5, 0); put(b, max, 6, 0); put(b, max, 7, 0);
        for (int i = 0; i < 28; i++) put(b, max, 8 + i, (UBYTE)inq_vendor[i]);
        act = cdb[4] < 36 ? cdb[4] : 36;
        break;
    }
    case 0x1a: case 0x5a: {                              /* MODE SENSE (6), (10) */
        int ten = op == 0x5a;
        ULONG pc = cdb[2] & 0x3f, hl = ten ? 8 : 4, bd = (cdb[1] & 8) ? 0 : 8;
        if (pc != 0x01 && pc != 0x0e && pc != 0x2a && pc != 0x3f && pc != 0) { key = 5; asc = 0x24; break; }
        ULONG i = hl;
        if (bd) {
            ULONG nb = blocks > 0xffffff ? 0xffffff : blocks;
            put32(b, max, i, nb); put(b, max, i, 0);
            put32(b, max, i + 4, 2048);
            i += 8;
        }
        if (pc) i += mode_page(d, b, max, i, pc);
        if (ten) { put(b, max, 0, (i - 2) >> 8); put(b, max, 1, i - 2); for (int k = 2; k < 6; k++) put(b, max, k, 0);
                   put(b, max, 6, 0); put(b, max, 7, bd); }
        else { put(b, max, 0, i - 1); put(b, max, 1, 0); put(b, max, 2, 0); put(b, max, 3, bd); }
        ULONG al = ten ? ((ULONG)cdb[7] << 8 | cdb[8]) : cdb[4];
        act = i < al ? i : al;
        break;
    }
    case 0x15: case 0x55:                                /* MODE SELECT: block size etc. - taken */
        if (b) cd_mode_select(d, b, max, op == 0x55);
        act = max;
        break;
    case 0x1b:                                           /* START STOP: stop ends the music */
        if (cdb[4] & 1) break;
        /* fall through */
    case 0x2b: case 0x0b: case 0x4e:                     /* SEEK, STOP PLAY */
        if (present && c->play_state != BMHD_PLAY_NONE) cd_ask(d, BMHD_CD_STOP, 0, 0, 0, 0, 0);
        break;
    case 0x1e: case 0x2f: case 0x35:                     /* lock, verify, flush */
        break;
    case 0x4b:                                           /* PAUSE RESUME */
        cd_played(cd_ask(d, BMHD_CD_PAUSE, !(cdb[8] & 1), 0, 0, 0, 0), &key, &asc);
        break;
    case 0x45: case 0xa5: case 0x47: case 0x48: case 0x49: case 0xa9: {   /* PLAY AUDIO (10), (12), MSF, TRACK INDEX, TRACK RELATIVE */
        if (!present) { key = 2; asc = 0x3a; break; }
        ULONG from, n;
        if (op == 0x47) {
            ULONG end = MSF(cdb + 6);
            from = cdb[3] == 0xff && cdb[4] == 0xff && cdb[5] == 0xff ? 0xffffffff : MSF(cdb + 3);
            ULONG at = from == 0xffffffff ? c->play_lba : from;
            if ((LONG)at < 0 || (LONG)end < (LONG)at) { key = 5; asc = 0x24; break; }
            n = end - at;
        } else if (op == 0x48) {
            ULONG t0 = cdb[4], t1 = cdb[7];
            if (t1 > nt) t1 = nt;
            if (!t0 || t0 > nt || t1 < t0) { key = 5; asc = 0x24; break; }
            from = c->start[t0 - 1];
            n = c->start[t1] - from;                     /* only INDEX 01 is known: whole tracks */
        } else {
            from = (ULONG)cdb[2] << 24 | (ULONG)cdb[3] << 16 | (ULONG)cdb[4] << 8 | cdb[5];
            n = op == 0x45 || op == 0x49 ? ((ULONG)cdb[7] << 8 | cdb[8])
              : ((ULONG)cdb[6] << 24 | (ULONG)cdb[7] << 16 | (ULONG)cdb[8] << 8 | cdb[9]);
            if (op == 0x49 || op == 0xa9) {              /* counted from a track's start */
                ULONG t = op == 0x49 ? cdb[6] : cdb[10];
                if (!t || t > nt) { key = 5; asc = 0x24; break; }
                from += c->start[t - 1];
            }
        }
        cd_played(cd_ask(d, BMHD_CD_PLAY, from, n, 0, 0, 0), &key, &asc);
        break;
    }
    case 0x25:                                           /* READ CAPACITY */
        if (!present) { key = 2; asc = 0x3a; break; }
        put32(b, max, 0, blocks ? blocks - 1 : 0);
        put32(b, max, 4, 2048);
        act = 8;
        break;
    case 0x08: case 0x28: case 0xa8: case 0xbe: {        /* READ (6), (10), (12), READ CD */
        ULONG lba, n;
        if (op == 0x08) { lba = ((ULONG)(cdb[1] & 0x1f) << 16) | ((ULONG)cdb[2] << 8) | cdb[3]; n = cdb[4] ? cdb[4] : 256; }
        else {
            lba = ((ULONG)cdb[2] << 24) | ((ULONG)cdb[3] << 16) | ((ULONG)cdb[4] << 8) | cdb[5];
            n = op == 0x28 ? ((ULONG)cdb[7] << 8 | cdb[8])
              : op == 0xbe ? ((ULONG)cdb[6] << 16 | (ULONG)cdb[7] << 8 | cdb[8])
              : ((ULONG)cdb[6] << 24 | (ULONG)cdb[7] << 16 | (ULONG)cdb[8] << 8 | cdb[9]);
            if (op == 0xbe) {
                ULONG t = 0, type = (cdb[1] >> 2) & 7;
                while (t + 1 < nt && c->start[t + 1] <= lba) t++;
                if (present && type < 2 && lba < blocks && !c->ctl[t] && (cdb[9] & 0x10) && !(cdb[9] & 7) && !(cdb[10] & 7)) {
                    if (n > blocks - lba) { key = 5; asc = 0x21; break; }     /* v1.68: audio, 2352 bytes a sector */
                    if (n > max / 2352) n = max / 2352;
                    LONG r = 0;
                    for (ULONG k; n && !key; n -= k, lba += k) {
                        k = n > BMHD_CD_RAWSEC ? BMHD_CD_RAWSEC : n;
                        r = cd_ask(d, BMHD_CD_RAW, lba, k, b + act, 0, k * 2352);
                        if (r != (LONG)k) cd_played(r < 0 ? r : -4, &key, &asc); else act += k * 2352;
                    }
                    break;
                }
                if ((cdb[9] & 0xf8) != 0x10 || type == 1) { key = 5; asc = type == 1 ? 0x64 : 0x24; break; }   /* user data only */
            }
        }
        if (!present) { key = 2; asc = 0x3a; break; }
        if (lba > blocks || n > blocks - lba) { key = 5; asc = 0x21; break; }
        if (n > max / 2048) n = max / 2048;
        LONG r = n ? cd_sectors(d, lba, n, b) : 0;
        if (r == -1) { key = 2; asc = 0x3a; break; }
        if (r == -2) { key = 5; asc = 0x21; break; }
        if (r == -3) { key = 5; asc = 0x64; break; }    /* an audio track */
        if (r) { key = 3; asc = 0x11; break; }
        act = n * 2048;
        break;
    }
    case 0x43: {                                         /* READ TOC */
        if (!present) { key = 2; asc = 0x3a; break; }
        int msf = cdb[1] & 2;
        ULONG fmt = cdb[2] & 15, first = cdb[6], al = (ULONG)cdb[7] << 8 | cdb[8], i = 4;
        if (!fmt && (cdb[9] & 0xc0)) fmt = cdb[9] >> 6;
        if (fmt == 0) {
            if (first > nt && first != 0xaa) { key = 5; asc = 0x24; break; }
            for (ULONG t = 0; t <= nt; t++) {
                ULONG no = t < nt ? t + 1 : 0xaa;
                if (t < nt && no < first) continue;
                if (t < nt && first == 0xaa) continue;
                put(b, max, i, 0); put(b, max, i + 1, 0x10 | (t < nt ? c->ctl[t] : 4));
                put(b, max, i + 2, no); put(b, max, i + 3, 0);
                put_addr(b, max, i + 4, c->start[t], msf);
                i += 8;
            }
            put(b, max, 2, 1); put(b, max, 3, nt);
        } else if (fmt == 1) {                           /* sessions: one */
            put(b, max, 2, 1); put(b, max, 3, 1);
            put(b, max, 4, 0); put(b, max, 5, 0x10 | c->ctl[0]); put(b, max, 6, 1); put(b, max, 7, 0);
            put_addr(b, max, 8, c->start[0], msf);
            i = 12;
        } else { key = 5; asc = 0x24; break; }
        put(b, max, 0, (i - 2) >> 8); put(b, max, 1, i - 2);
        act = i < al ? i : al;
        break;
    }
    case 0x42: {                                         /* READ SUB-CHANNEL: what is playing, and where */
        if (!present) { key = 2; asc = 0x3a; break; }
        ULONG st = c->play_state, at = c->play_lba, t = 0;
        if (st == BMHD_PLAY_DONE || st == BMHD_PLAY_ERROR) {      /* said once, as SCSI has it */
            if (d->cd_told == c->play_seq) st = BMHD_PLAY_NONE;
            d->cd_told = c->play_seq;
        }
        while (t + 1 < nt && c->start[t + 1] <= at) t++;
        ULONG al = (ULONG)cdb[7] << 8 | cdb[8], n = 4, fmt = cdb[3];
        put(b, max, 0, 0); put(b, max, 1, st);
        if (cdb[2] & 0x40) {
            n = fmt == 1 ? 16 : 24;
            for (ULONG k = 4; k < n; k++) put(b, max, k, 0);
            put(b, max, 4, fmt);
            if (fmt == 1) {
                put(b, max, 5, 0x10 | c->ctl[t]); put(b, max, 6, t + 1); put(b, max, 7, 1);
                put_addr(b, max, 8, at, cdb[1] & 2);
                ULONG rel = at > c->start[t] ? at - c->start[t] : 0;
                if (cdb[1] & 2) { put(b, max, 12, 0); put(b, max, 13, rel / 4500); put(b, max, 14, rel / 75 % 60); put(b, max, 15, rel % 75); }
                else put32(b, max, 12, rel);
            }
        }
        put(b, max, 2, 0); put(b, max, 3, n - 4);
        act = n < al ? n : al;
        break;
    }
    default:                                             /* writing ...: not here */
        key = 5; asc = 0x20;
        break;
    }
    if (act > max) act = max;
    sc->scsi_Actual = act;
check:
    if (d->cd_nlog < 80) {                               /* log.txt: what the file system asks */
        d->cd_nlog++;
        dbg("[BMHD] CD0 SCSI "); dbg_hex(op); dbg(" len "); dbg_hex(max);
        dbg(key ? " -> sense " : " -> ok "); dbg_hex(key << 16 | asc); dbg("\n");
    }
    if (!key) return 0;
    memset(d->sense, 0, sizeof d->sense);
    d->sense[0] = 0x70; d->sense[2] = (UBYTE)key; d->sense[7] = 10; d->sense[12] = (UBYTE)asc;
    sc->scsi_Status = 2;                                 /* CHECK CONDITION */
    if ((sc->scsi_Flags & SCSIF_AUTOSENSE) && sc->scsi_SenseData) {
        ULONG n = sc->scsi_SenseLength < 18 ? sc->scsi_SenseLength : 18;
        CopyMem(d->sense, sc->scsi_SenseData, n);
        sc->scsi_SenseActual = (UWORD)n;
    }
    return HFERR_BadStatus;
}

static const UWORD cd_cmds[] = {
    CMD_READ, CMD_WRITE, CMD_UPDATE, CMD_CLEAR, TD_MOTOR, TD_SEEK, TD_FORMAT, TD_REMOVE,
    TD_CHANGENUM, TD_CHANGESTATE, TD_PROTSTATUS, TD_GETDRIVETYPE, TD_ADDCHANGEINT, TD_REMCHANGEINT,
    TD_GETGEOMETRY, TD_EJECT, TD_READ64, TD_SEEK64, HD_SCSICMD,
    NSCMD_DEVICEQUERY, NSCMD_TD_READ64, NSCMD_TD_SEEK64, 0
};

static __attribute__((noinline)) void cd_beginio(struct BMHDDev *d, struct IOStdReq *io)
{
    volatile struct bmhd_cd *c = &d->mb->cd;
    LONG err = 0;
    io->io_Error = 0;
    if (io->io_Command != HD_SCSICMD && d->cd_nlog < 80) {
        d->cd_nlog++;
        dbg("[BMHD] CD0 command "); dbg_hex(io->io_Command); dbg(" offset "); dbg_hex(io->io_Offset);
        dbg(" length "); dbg_hex(io->io_Length); dbg("\n");
    }
    switch (io->io_Command) {
    case CMD_READ: case TD_READ64: case NSCMD_TD_READ64: {
        ULONG hi = io->io_Command == CMD_READ ? 0 : io->io_Actual, lo = io->io_Offset, len = io->io_Length;
        io->io_Actual = 0;
        if (!c->present) { err = TDERR_DiskChanged; break; }
        if (hi >> 11) { err = IOERR_BADADDRESS; break; }
        ULONG lba = (hi << 21) | (lo >> 11), end = (lo & 2047) + len;
        if (lba > c->blocks || ((end + 2047) >> 11) > c->blocks - lba) { err = IOERR_BADADDRESS; break; }
        LONG r = len ? cd_bytes(d, hi, lo, len, io->io_Data) : 0;
        if (r == -1) err = TDERR_DiskChanged;
        else if (r) err = TDERR_NotSpecified;
        else io->io_Actual = len;
        break;
    }
    case CMD_WRITE: case TD_FORMAT: case TD_WRITE64: case TD_FORMAT64:
    case NSCMD_TD_WRITE64: case NSCMD_TD_FORMAT64:
        err = TDERR_WriteProt;
        break;
    case HD_SCSICMD:
        err = cd_scsi(d, io);
        break;
    case TD_GETGEOMETRY: {
        struct DriveGeometry *g = io->io_Data;
        if (io->io_Length < sizeof *g) { err = IOERR_BADLENGTH; break; }
        if (!c->present) { err = TDERR_DiskChanged; break; }
        memset(g, 0, sizeof *g);
        g->dg_SectorSize = 2048;
        g->dg_TotalSectors = c->blocks;
        g->dg_Cylinders = c->blocks;
        g->dg_CylSectors = 1;
        g->dg_Heads = 1;
        g->dg_TrackSectors = 1;
        g->dg_BufMemType = MEMF_PUBLIC;
        g->dg_DeviceType = DG_CDROM;
        g->dg_Flags = DGF_REMOVABLE;
        io->io_Actual = sizeof *g;
        break;
    }
    case TD_PROTSTATUS:   io->io_Actual = 1; break;
    case TD_CHANGENUM:    io->io_Actual = c->changes; break;
    case TD_CHANGESTATE:  io->io_Actual = c->present ? 0 : 1; break;
    case TD_GETDRIVETYPE: io->io_Actual = 1; break;
    case TD_ADDCHANGEINT:
        Disable();
        AddTail(&d->cd_ints, (struct Node *)io);
        Enable();
        if (!d->cd_vbl_on) {                             /* the first one: start looking */
            d->cd_vbl_on = 1;
            d->cd_seen = c->changes;
            d->cd_vbl.is_Node.ln_Type = NT_INTERRUPT;
            d->cd_vbl.is_Node.ln_Pri = -10;
            d->cd_vbl.is_Node.ln_Name = NAME;
            d->cd_vbl.is_Data = d;
            d->cd_vbl.is_Code = cd_vbl_stub;
            AddIntServer(INTB_VERTB, &d->cd_vbl);
        }
        io->io_Flags &= ~IOF_QUICK;                      /* kept until TD_REMCHANGEINT */
        return;
    case TD_REMCHANGEINT: {
        Disable();
        for (struct Node *n = d->cd_ints.lh_Head; n->ln_Succ; n = n->ln_Succ)
            if (n == (struct Node *)io || n == (struct Node *)io->io_Data) { Remove(n); break; }
        Enable();
        break;
    }
    case CMD_UPDATE: case CMD_CLEAR: case TD_MOTOR: case TD_SEEK: case TD_SEEK64:
    case NSCMD_TD_SEEK64: case TD_REMOVE: case CMD_START: case CMD_STOP: case CMD_FLUSH: case TD_EJECT:
        io->io_Actual = 0;
        break;
    case NSCMD_DEVICEQUERY: {
        struct NSDeviceQueryResult *q = io->io_Data;
        if (io->io_Length < 16) { err = IOERR_BADLENGTH; break; }
        q->DevQueryFormat = 0;
        q->SizeAvailable = 16;
        q->DeviceType = NSDEVTYPE_TRACKDISK;
        q->DeviceSubType = 0;
        q->SupportedCommands = (UWORD *)cd_cmds;
        io->io_Actual = 16;
        break;
    }
    default:
        err = IOERR_NOCMD;
        break;
    }
    io->io_Error = (BYTE)err;
    if (!(io->io_Flags & IOF_QUICK)) ReplyMsg(io);
}

/* ---- v1.51: SCSI commands for the hard disks (HD_SCSICMD) ----------------
   A real A4000 with a SCSI controller (A4091, A3000) answers them, and so
   does WinUAE. PFS3 with the DosType PDS\3 reads through them ("direct
   SCSI"); a partition set to force it reads in no other way, and without
   them its volume said "No disk present" (issue #23). The disk is the HDF:
   512-byte sectors, the geometry the unit has. */
static const char hd_vendor[] = "PI4000  HARDFILE        1.51";

static LONG hd_scsi(struct BMHDDev *d, struct IOStdReq *io, ULONG u, volatile struct bmhd_unit *ui)
{
    struct SCSICmd *sc = io->io_Data;
    if (!sc || io->io_Length < sizeof *sc || !sc->scsi_Command) return IOERR_BADLENGTH;
    const UBYTE *cdb = sc->scsi_Command;
    UBYTE *b = (UBYTE *)sc->scsi_Data;
    ULONG max = b ? sc->scsi_Length : 0, act = 0, key = 0, asc = 0;
    UBYTE op = cdb[0];
    ULONG blocks = ui->blocks;
    ULONG secs = ui->sectors ? ui->sectors : 32, heads = ui->surfaces ? ui->surfaces : 1;
    sc->scsi_Actual = 0;
    sc->scsi_CmdActual = sc->scsi_CmdLength;
    sc->scsi_Status = 0;
    sc->scsi_SenseActual = 0;
    io->io_Actual = sizeof *sc;
    switch (op) {
    case 0x00:                                           /* TEST UNIT READY */
    case 0x1b: case 0x35: case 0x91: case 0x2f: case 0x0b: case 0x2b: case 0x1e:
        break;                                           /* start/stop, sync cache, verify, seek, lock */
    case 0x03: {                                         /* REQUEST SENSE */
        ULONG n = cdb[4] < 18 ? cdb[4] : 18;
        for (ULONG i = 0; i < 18; i++) put(b, max, i, d->sense[i]);
        act = n;
        memset(d->sense, 0, sizeof d->sense);
        d->sense[0] = 0x70; d->sense[7] = 10;
        break;
    }
    case 0x12: {                                         /* INQUIRY: a fixed disk */
        if (cdb[1] & 1) { key = 5; asc = 0x24; break; }
        put(b, max, 0, 0x00); put(b, max, 1, 0x00); put(b, max, 2, 0x02); put(b, max, 3, 0x02);
        put(b, max, 4, 31); put(b, max, 5, 0); put(b, max, 6, 0); put(b, max, 7, 0);
        for (int i = 0; i < 28; i++) put(b, max, 8 + i, (UBYTE)hd_vendor[i]);
        act = cdb[4] < 36 ? cdb[4] : 36;
        break;
    }
    case 0x25:                                           /* READ CAPACITY (10) */
        put32(b, max, 0, blocks ? blocks - 1 : 0);
        put32(b, max, 4, 512);
        act = 8;
        break;
    case 0x9e:                                           /* READ CAPACITY (16) */
        if ((cdb[1] & 0x1f) != 0x10) { key = 5; asc = 0x20; break; }
        for (ULONG i = 0; i < 32; i++) put(b, max, i, 0);
        put32(b, max, 4, blocks ? blocks - 1 : 0);
        put32(b, max, 8, 512);
        act = 32;
        break;
    case 0x1a: case 0x5a: {                              /* MODE SENSE (6), (10) */
        int ten = op == 0x5a;
        ULONG pc = cdb[2] & 0x3f, hl = ten ? 8 : 4, bd = (cdb[1] & 8) ? 0 : 8;
        if (pc != 0 && pc != 0x03 && pc != 0x04 && pc != 0x3f) { key = 5; asc = 0x24; break; }
        ULONG i = hl, cyls = blocks / (secs * heads);
        if (bd) {
            put32(b, max, i, blocks > 0xffffff ? 0xffffff : blocks); put(b, max, i, 0);
            put32(b, max, i + 4, 512);
            i += 8;
        }
        if (pc == 0x03 || pc == 0x3f) {                  /* format device: sectors per track */
            put(b, max, i, 0x03); put(b, max, i + 1, 22);
            for (int k = 2; k < 24; k++) put(b, max, i + k, 0);
            put(b, max, i + 10, secs >> 8); put(b, max, i + 11, secs);
            put(b, max, i + 12, 2); put(b, max, i + 13, 0);   /* 512 bytes a sector */
            put(b, max, i + 20, 0x40);                    /* hard sectored */
            i += 24;
        }
        if (pc == 0x04 || pc == 0x3f) {                  /* rigid disk geometry */
            put(b, max, i, 0x04); put(b, max, i + 1, 22);
            for (int k = 2; k < 24; k++) put(b, max, i + k, 0);
            put(b, max, i + 2, cyls >> 16); put(b, max, i + 3, cyls >> 8); put(b, max, i + 4, cyls);
            put(b, max, i + 5, heads);
            i += 24;
        }
        if (ten) { put(b, max, 0, (i - 2) >> 8); put(b, max, 1, i - 2); for (int k = 2; k < 6; k++) put(b, max, k, 0);
                   put(b, max, 6, 0); put(b, max, 7, bd); }
        else { put(b, max, 0, i - 1); put(b, max, 1, 0); put(b, max, 2, ui->readonly ? 0x80 : 0); put(b, max, 3, bd); }
        if (ten) put(b, max, 3, ui->readonly ? 0x80 : 0);
        ULONG al = ten ? ((ULONG)cdb[7] << 8 | cdb[8]) : cdb[4];
        act = i < al ? i : al;
        break;
    }
    case 0x15: case 0x55:                                /* MODE SELECT - taken */
        act = max;
        break;
    case 0x08: case 0x28: case 0x88:                     /* READ (6), (10), (16) */
    case 0x0a: case 0x2a: case 0x8a: {                   /* WRITE (6), (10), (16) */
        int wr = op == 0x0a || op == 0x2a || op == 0x8a;
        ULONG lba, n;
        if (op == 0x08 || op == 0x0a) {
            lba = ((ULONG)(cdb[1] & 0x1f) << 16) | ((ULONG)cdb[2] << 8) | cdb[3];
            n = cdb[4] ? cdb[4] : 256;
        } else if (op == 0x28 || op == 0x2a) {
            lba = ((ULONG)cdb[2] << 24) | ((ULONG)cdb[3] << 16) | ((ULONG)cdb[4] << 8) | cdb[5];
            n = (ULONG)cdb[7] << 8 | cdb[8];
        } else {
            if (cdb[2] | cdb[3] | cdb[4] | cdb[5]) { key = 5; asc = 0x21; break; }   /* over 2 TB */
            lba = ((ULONG)cdb[6] << 24) | ((ULONG)cdb[7] << 16) | ((ULONG)cdb[8] << 8) | cdb[9];
            n = ((ULONG)cdb[10] << 24) | ((ULONG)cdb[11] << 16) | ((ULONG)cdb[12] << 8) | cdb[13];
        }
        if (lba > blocks || n > blocks - lba) { key = 5; asc = 0x21; break; }   /* LBA out of range */
        if (n > max / 512) { key = 5; asc = 0x24; break; }                       /* no room for it */
        if (wr && ui->readonly) { key = 7; asc = 0x27; break; }                  /* write protected */
        if (n && xfer(d, u, lba, n, b, wr)) { key = 3; asc = wr ? 0x0c : 0x11; break; }
        act = n * 512;
        break;
    }
    default:
        key = 5; asc = 0x20;                             /* invalid command */
        break;
    }
    if (act > max) act = max;
    sc->scsi_Actual = act;
    if (key || d->hd_nscsi[u] < 12) {                    /* log.txt: the first ones, and every refusal */
        if (d->hd_nscsi[u] < 40) {
            d->hd_nscsi[u]++;
            dbg("[BMHD] unit "); dbg_hex(u); dbg(" SCSI "); dbg_hex(op); dbg(" len "); dbg_hex(max);
            dbg(key ? " -> sense " : " -> ok "); dbg_hex(key << 16 | asc); dbg("\n");
        }
    }
    if (!key) return 0;
    memset(d->sense, 0, sizeof d->sense);
    d->sense[0] = 0x70; d->sense[2] = (UBYTE)key; d->sense[7] = 10; d->sense[12] = (UBYTE)asc;
    sc->scsi_Status = 2;                                 /* CHECK CONDITION */
    if ((sc->scsi_Flags & SCSIF_AUTOSENSE) && sc->scsi_SenseData) {
        ULONG n = sc->scsi_SenseLength < 18 ? sc->scsi_SenseLength : 18;
        CopyMem(d->sense, sc->scsi_SenseData, n);
        sc->scsi_SenseActual = (UWORD)n;
    }
    return HFERR_BadStatus;
}

/* ---- v1.52: the control unit - C:CPUSpeed (and v1.54: C:WaitNet) ---------
   io_Length: 0 asks, n sets speed n-1 (F11 System -> CPU speed, same order),
   BMHD_CPU_RESTORE goes back. The kernel (core 2) takes it from the page and
   says it is done by clearing cpu_req; io_Actual is then cpu_cur. */
static __attribute__((noinline)) void ctl_beginio(struct BMHDDev *d, struct IOStdReq *io)
{
    volatile struct bmhd_shared *m = d->mb;
    LONG err = 0;
    io->io_Error = 0;
    io->io_Actual = 0;
    if (io->io_Command == BMHD_CMD_NETSTATE) {           /* v1.54: C:WaitNet */
        m->net_req = 1;
        ULONG k = 0;
        while (m->net_req && ++k < 4000000u) ;
        if (m->net_req) { m->net_req = 0; err = TDERR_NotSpecified; }
        io->io_Actual = m->net_state;
        io->io_Offset = m->net_ip;
    }
    else if (io->io_Command != BMHD_CMD_CPUSPEED) err = IOERR_NOCMD;
    else {
        ULONG r = io->io_Length;
        if (r) {
            m->cpu_req = r;
            ULONG k = 0;
            while (m->cpu_req && ++k < 4000000u) ;      /* the kernel answers within a millisecond */
            if (m->cpu_req) { m->cpu_req = 0; err = TDERR_NotSpecified; }
        }
        io->io_Actual = m->cpu_cur;
    }
    io->io_Error = (BYTE)err;
    if (!(io->io_Flags & IOF_QUICK)) ReplyMsg(io);
}

static const UWORD cmds[] = {
    CMD_READ, CMD_WRITE, CMD_UPDATE, CMD_CLEAR, TD_MOTOR, TD_SEEK, TD_FORMAT, TD_REMOVE,
    TD_CHANGENUM, TD_CHANGESTATE, TD_PROTSTATUS, TD_GETDRIVETYPE, TD_ADDCHANGEINT, TD_REMCHANGEINT,
    TD_GETGEOMETRY, TD_READ64, TD_WRITE64, TD_SEEK64, TD_FORMAT64, HD_SCSICMD,
    NSCMD_DEVICEQUERY, NSCMD_TD_READ64, NSCMD_TD_WRITE64, NSCMD_TD_SEEK64, NSCMD_TD_FORMAT64, 0
};

static __attribute__((noinline)) void unit_do(struct BMHDDev *d, struct IOStdReq *io)
{
    ULONG u = ((struct BMUnit *)io->io_Unit)->num;
    volatile struct bmhd_unit *ui = unit_ui(d, u);
    LONG err = 0;
    io->io_Error = 0;
    UWORD cmd = io->io_Command;
    ULONG log_hi = io->io_Actual;                    /* the offset's high half (64-bit commands), for the log */
    if ((ui->flags & BMHD_UF_FOLDER) &&
        (cmd == CMD_READ || cmd == CMD_WRITE || cmd == TD_FORMAT || cmd == TD_READ64 || cmd == TD_WRITE64 ||
         cmd == TD_FORMAT64 || cmd == NSCMD_TD_READ64 || cmd == NSCMD_TD_WRITE64 || cmd == NSCMD_TD_FORMAT64 ||
         cmd == TD_GETGEOMETRY || cmd == HD_SCSICMD))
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
    case HD_SCSICMD:
        err = hd_scsi(d, io, u, ui);
        break;
    default:
        err = IOERR_NOCMD;
        break;
    }
    /* v1.51, log.txt: the first refused requests of each unit - what the
       file system asked for and what it got (issue #23) */
    if (err && io->io_Command != HD_SCSICMD && d->hd_nerr[u] < 8) {
        d->hd_nerr[u]++;
        dbg("[BMHD] unit "); dbg_hex(u); dbg(" command "); dbg_hex(io->io_Command);
        dbg(" offset "); dbg_hex(io->io_Command == CMD_READ || io->io_Command == CMD_WRITE ? 0 : log_hi);
        dbg(":"); dbg_hex(io->io_Offset); dbg(" length "); dbg_hex(io->io_Length);
        dbg(" -> error "); dbg_hex((ULONG)(LONG)err); dbg("\n");
    }
    /* TD_ADDCHANGEINT keeps the request; everything else is done now */
    io->io_Error = (BYTE)err;
    if (io->io_Command == TD_ADDCHANGEINT && !err) return;
    if (!(io->io_Flags & IOF_QUICK)) ReplyMsg(io);
}

/* ---- the hard disks' task ------------------------------------------------
   Requests to a hard disk are done by a task of our own, not on the caller's
   stack. Kickstart's FastFileSystem runs every packet on a small stack of its
   own (512 bytes, fixed in the ROM) and reads the bitmap from the deepest
   point of creating a file. A whole transfer there plus one task switch ran
   over the end: "Software Failure, DH0, 80000004" when a file was written to
   a disk with many full bitmap blocks in a row. */
#define HD_STACK 4096
#define HD_PRI   10                                      /* as the file systems, which did this before */
#define HD_SIG   31

static void hd_task(void)
{
    struct BMHDDev *d = ((struct Task *)FindTask(0))->tc_UserData;
    for (;;) {
        struct IOStdReq *io;
        WaitPort(&d->hd_port);
        while ((io = GetMsg(&d->hd_port))) unit_do(d, io);
    }
}

static void new_list(struct List *l)
{
    l->lh_Head = (struct Node *)&l->lh_Tail;
    l->lh_Tail = 0;
    l->lh_TailPred = (struct Node *)&l->lh_Head;
}

static void hd_start(struct BMHDDev *d)
{
    struct Task *t = &d->hd_tc;
    UBYTE *stack = AllocMem(HD_STACK, MEMF_PUBLIC | MEMF_CLEAR);
    if (!stack) return;                                  /* then as before, on the caller's stack */
    t->tc_Node.ln_Type = NT_TASK;
    t->tc_Node.ln_Pri = HD_PRI;
    t->tc_Node.ln_Name = NAME;
    t->tc_SPLower = stack;
    t->tc_SPUpper = t->tc_SPReg = stack + HD_STACK;
    t->tc_UserData = d;
    new_list(&t->tc_MemEntry);
    d->hd_port.mp_Node.ln_Type = NT_MSGPORT;
    d->hd_port.mp_SigBit = HD_SIG;
    new_list(&d->hd_port.mp_MsgList);
    d->hd_port.mp_SigTask = t;
    AddTask(t, hd_task);
}

/* runs on the caller's stack: keep it small */
void dev_beginio(struct BMHDDev *d, struct IOStdReq *io)
{
    ULONG u = ((struct BMUnit *)io->io_Unit)->num;
    if (u == BMHD_CTL_UNIT) { ctl_beginio(d, io); return; }
    if (u == BMHD_CD_UNIT) { cd_beginio(d, io); return; }
    if (d->hd_port.mp_SigTask && !(unit_ui(d, u)->flags & BMHD_UF_FOLDER)) {
        io->io_Flags &= (UBYTE)~IOF_QUICK;
        PutMsg(&d->hd_port, io);
        return;
    }
    unit_do(d, io);
}
