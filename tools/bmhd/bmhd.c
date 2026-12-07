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

/* n sectors (n <= BMHD_BUF/512) at lba, to or from buf; 0 = ok */
static LONG xfer1(struct BMHDDev *d, ULONG unit, ULONG lba, ULONG n, UBYTE *buf, int wr)
{
    volatile struct bmhd_shared *m = d->mb;
    ULONG bytes = n * 512;
    LONG res;
    ObtainSemaphore(&d->sem);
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
    ReleaseSemaphore(&d->sem);
    return res == (LONG)n ? 0 : (res == -3 ? TDERR_WriteProt : TDERR_NotSpecified);
}

static LONG xfer(struct BMHDDev *d, ULONG unit, ULONG lba, ULONG n, UBYTE *buf, int wr)
{
    while (n) {
        ULONG k = n > BMHD_BUF / 512 ? BMHD_BUF / 512 : n;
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
    struct DeviceNode *dn = MakeDosNode(eb, pp);
    if (!dn) { dbg("[BMHD] MakeDosNode failed\n"); return; }
    patch_fs(dn, ts >= 16 ? env[16] : 0x444F5300u);
    AddBootNode(eb, boot ? bootpri : -128, ADNF_STARTPROC, dn, cd);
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
    env[19] = 2;                    /* de_BootBlocks  */
    char nm[32];
    for (int k = 0; k < 31; k++) { nm[k] = ui->dosname[k]; if (!nm[k]) break; }
    nm[31] = 0;
    mount(d, eb, cd, u, nm, env, (LONG)ui->bootpri, 1);
}

/* ---- device entry points (called through stubs.S) ------------------------- */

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
    ULONG n = d->mb->units;
    dbg("[BMHD] page at "); dbg_hex(page); dbg(", units "); dbg_hex(n); dbg("\n");
    if (!n) return d;
    struct Library *eb = OpenLibrary("expansion.library", 36);
    UBYTE *blk = AllocMem(512, MEMF_PUBLIC);
    if (eb && blk) {
        APTR cd = FindConfigDev(eb, 0, 0x6d73, 2);    /* the Emu68 ROM board, for booting */
        for (ULONG u = 0; u < n && u < BMHD_UNITS; u++)
            if (d->mb->unit_info[u].present) mount_unit(d, eb, cd, u, blk);
    }
    if (blk) FreeMem(blk, 512);
    if (eb) CloseLibrary(eb);
    return d;
}

LONG dev_open(struct BMHDDev *d, struct IOStdReq *io, ULONG unit, ULONG flags)
{
    (void)flags;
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
    switch (io->io_Command) {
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
