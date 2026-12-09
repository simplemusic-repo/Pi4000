/* amiga.h — just the AmigaOS structures and calls bmhd.device needs.
 *
 * Built with a plain m68k-linux-gnu-gcc, not an Amiga toolchain: the m68k
 * SysV ABI aligns 32-bit fields to 2 bytes like AmigaOS, so the structures
 * below come out with the Amiga's offsets (checked with _Static_assert).
 * Library calls are inline asm with the arguments in the registers the
 * library expects.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef BMHD_AMIGA_H
#define BMHD_AMIGA_H

#include <stdint.h>

typedef uint8_t  UBYTE;
typedef int8_t   BYTE;
typedef uint16_t UWORD;
typedef int16_t  WORD;
typedef uint32_t ULONG;
typedef int32_t  LONG;
typedef void    *APTR;
typedef ULONG    BPTR;

struct Node { struct Node *ln_Succ, *ln_Pred; UBYTE ln_Type; BYTE ln_Pri; char *ln_Name; };
struct List { struct Node *lh_Head, *lh_Tail, *lh_TailPred; UBYTE lh_Type, l_pad; };
struct Library {
    struct Node lib_Node; UBYTE lib_Flags, lib_pad; UWORD lib_NegSize, lib_PosSize;
    UWORD lib_Version, lib_Revision; APTR lib_IdString; ULONG lib_Sum; UWORD lib_OpenCnt;
};
struct Message { struct Node mn_Node; APTR mn_ReplyPort; UWORD mn_Length; };
struct IORequest {
    struct Message io_Message; APTR io_Device; APTR io_Unit;
    UWORD io_Command; UBYTE io_Flags; BYTE io_Error;
};
struct IOStdReq {
    struct Message io_Message; APTR io_Device; APTR io_Unit;
    UWORD io_Command; UBYTE io_Flags; BYTE io_Error;
    ULONG io_Actual, io_Length; APTR io_Data; ULONG io_Offset;
};
struct SignalSemaphore { UBYTE ss[46]; };
struct Resident {
    UWORD rt_MatchWord; struct Resident *rt_MatchTag; APTR rt_EndSkip;
    UBYTE rt_Flags, rt_Version, rt_Type; BYTE rt_Pri;
    char *rt_Name, *rt_IdString; APTR rt_Init;
};
struct DeviceNode {
    BPTR dn_Next; ULONG dn_Type; APTR dn_Task; BPTR dn_Lock, dn_Handler;
    ULONG dn_StackSize; LONG dn_Priority; BPTR dn_Startup, dn_SegList, dn_GlobalVec, dn_Name;
};
struct FileSysEntry {
    struct Node fse_Node; ULONG fse_DosType, fse_Version, fse_PatchFlags;
    ULONG fse_Type; APTR fse_Task; BPTR fse_Lock, fse_Handler;
    ULONG fse_StackSize; LONG fse_Priority; BPTR fse_Startup, fse_SegList, fse_GlobalVec;
};
struct FileSysResource { struct Node fsr_Node; char *fsr_Creator; struct List fsr_FileSysEntries; };
struct DriveGeometry {
    ULONG dg_SectorSize, dg_TotalSectors, dg_Cylinders, dg_CylSectors, dg_Heads, dg_TrackSectors;
    ULONG dg_BufMemType; UBYTE dg_DeviceType, dg_Flags; UWORD dg_Reserved;
};
struct NSDeviceQueryResult {
    ULONG DevQueryFormat, SizeAvailable; UWORD DeviceType, DeviceSubType; UWORD *SupportedCommands;
};

_Static_assert(sizeof(struct Library) == 34, "Library");
_Static_assert(sizeof(struct IOStdReq) == 48, "IOStdReq");
_Static_assert(sizeof(struct Resident) == 26, "Resident");
_Static_assert(__builtin_offsetof(struct DeviceNode, dn_SegList) == 32, "DeviceNode");
_Static_assert(__builtin_offsetof(struct FileSysEntry, fse_Type) == 26, "FileSysEntry");
_Static_assert(__builtin_offsetof(struct FileSysResource, fsr_FileSysEntries) == 18, "FileSysResource");
_Static_assert(sizeof(struct DriveGeometry) == 32, "DriveGeometry");

#define RTC_MATCHWORD 0x4AFC
#define RTF_AUTOINIT  0x80
#define NT_DEVICE     3
#define MEMF_PUBLIC   1
#define MEMF_CLEAR    0x10000
#define IOF_QUICK     1
#define LIBF_DELEXP   8

#define CMD_READ      2
#define CMD_WRITE     3
#define CMD_UPDATE    4
#define CMD_CLEAR     5
#define CMD_STOP      6
#define CMD_START     7
#define CMD_FLUSH     8
#define TD_MOTOR      9
#define TD_SEEK       10
#define TD_FORMAT     11
#define TD_REMOVE     12
#define TD_CHANGENUM  13
#define TD_CHANGESTATE 14
#define TD_PROTSTATUS 15
#define TD_GETDRIVETYPE 18
#define TD_GETNUMTRACKS 19
#define TD_ADDCHANGEINT 20
#define TD_REMCHANGEINT 21
#define TD_GETGEOMETRY 22
#define TD_READ64     24
#define TD_WRITE64    25
#define TD_SEEK64     26
#define TD_FORMAT64   27
#define HD_SCSICMD    28
#define NSCMD_DEVICEQUERY 0x4000
#define NSCMD_TD_READ64   0xC000
#define NSCMD_TD_WRITE64  0xC001
#define NSCMD_TD_SEEK64   0xC002
#define NSCMD_TD_FORMAT64 0xC003
#define NSDEVTYPE_TRACKDISK 5

#define IOERR_OPENFAIL  (-1)
#define IOERR_NOCMD     (-3)
#define IOERR_BADLENGTH (-4)
#define IOERR_BADADDRESS (-5)
#define TDERR_NotSpecified 20
#define TDERR_WriteProt 28

#define ADNF_STARTPROC 1

/* ---- calls ---------------------------------------------------------------- */

static inline struct Library *sysbase(void)
{
    struct Library *r;
    __asm__ volatile("move.l 4.w,%0" : "=a"(r));
    return r;
}
#define SysBase sysbase()

#define LP0(off, rt, base) ({ \
    register rt _r __asm__("d0"); APTR _a6 = (base); \
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr %c1(%%a6)\n\tmove.l (%%sp)+,%%a6" : "=r"(_r) : "i"(off), [lbase] "a"(_a6) : "d1", "a0", "a1", "cc", "memory"); _r; })

static inline void Forbid(void) { (void)LP0(-132, ULONG, SysBase); }
static inline void Permit(void) { (void)LP0(-138, ULONG, SysBase); }

static inline APTR AllocMem(ULONG size, ULONG req)
{
    register APTR r __asm__("d0"); register ULONG d0 __asm__("d0") = size; register ULONG d1 __asm__("d1") = req;
    APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -198(%%a6)\n\tmove.l (%%sp)+,%%a6" : "=r"(r), "+r"(d1) : "0"(d0), [lbase] "a"(a6) : "a0", "a1", "cc", "memory");
    return r;
}
static inline void FreeMem(APTR p, ULONG size)
{
    register APTR a1 __asm__("a1") = p; register ULONG d0 __asm__("d0") = size;
    APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -210(%%a6)\n\tmove.l (%%sp)+,%%a6" : "+r"(a1), "+r"(d0) : [lbase] "a"(a6) : "d1", "a0", "cc", "memory");
}
static inline void ReplyMsg(APTR msg)
{
    register APTR a1 __asm__("a1") = msg; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -378(%%a6)\n\tmove.l (%%sp)+,%%a6" : "+r"(a1) : [lbase] "a"(a6) : "d0", "d1", "a0", "cc", "memory");
}
static inline struct Library *OpenLibrary(const char *name, ULONG ver)
{
    register struct Library *r __asm__("d0"); register const char *a1 __asm__("a1") = name;
    register ULONG d0 __asm__("d0") = ver; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -552(%%a6)\n\tmove.l (%%sp)+,%%a6" : "=r"(r), "+r"(a1) : "0"(d0), [lbase] "a"(a6) : "d1", "a0", "cc", "memory");
    return r;
}
static inline void CloseLibrary(struct Library *lib)
{
    register APTR a1 __asm__("a1") = lib; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -414(%%a6)\n\tmove.l (%%sp)+,%%a6" : "+r"(a1) : [lbase] "a"(a6) : "d0", "d1", "a0", "cc", "memory");
}
static inline APTR OpenResource(const char *name)
{
    register APTR r __asm__("d0"); register const char *a1 __asm__("a1") = name;
    APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -498(%%a6)\n\tmove.l (%%sp)+,%%a6" : "=r"(r), "+r"(a1) : [lbase] "a"(a6) : "d1", "a0", "cc", "memory");
    return r;
}
static inline void CopyMem(const void *src, void *dst, ULONG size)
{
    register const void *a0 __asm__("a0") = src; register void *a1 __asm__("a1") = dst;
    register ULONG d0 __asm__("d0") = size; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -624(%%a6)\n\tmove.l (%%sp)+,%%a6" : "+r"(a0), "+r"(a1), "+r"(d0) : [lbase] "a"(a6) : "d1", "cc", "memory");
}
static inline void InitSemaphore(struct SignalSemaphore *s)
{
    register APTR a0 __asm__("a0") = s; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -558(%%a6)\n\tmove.l (%%sp)+,%%a6" : "+r"(a0) : [lbase] "a"(a6) : "d0", "d1", "a1", "cc", "memory");
}
static inline void ObtainSemaphore(struct SignalSemaphore *s)
{
    register APTR a0 __asm__("a0") = s; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -564(%%a6)\n\tmove.l (%%sp)+,%%a6" : "+r"(a0) : [lbase] "a"(a6) : "d0", "d1", "a1", "cc", "memory");
}
static inline void ReleaseSemaphore(struct SignalSemaphore *s)
{
    register APTR a0 __asm__("a0") = s; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -570(%%a6)\n\tmove.l (%%sp)+,%%a6" : "+r"(a0) : [lbase] "a"(a6) : "d0", "d1", "a1", "cc", "memory");
}

static inline void AddHead(struct List *l, struct Node *n)
{
    register APTR a0 __asm__("a0") = l; register APTR a1 __asm__("a1") = n; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -240(%%a6)\n\tmove.l (%%sp)+,%%a6" : "+r"(a0), "+r"(a1) : [lbase] "a"(a6) : "d0", "d1", "cc", "memory");
}
static inline void CacheClearU(void) { (void)LP0(-636, ULONG, SysBase); }
#define MEMF_CHIP 2

static inline APTR FindTask(APTR name)
{
    register APTR r __asm__("d0"); register APTR a1 __asm__("a1") = name; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -294(%%a6)\n\tmove.l (%%sp)+,%%a6" : "=r"(r), "+r"(a1) : [lbase] "a"(a6) : "d1", "a0", "cc", "memory");
    return r;
}
static inline APTR WaitPort(APTR port)
{
    register APTR r __asm__("d0"); register APTR a0 __asm__("a0") = port; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -384(%%a6)\n\tmove.l (%%sp)+,%%a6" : "=r"(r), "+r"(a0) : [lbase] "a"(a6) : "d1", "a1", "cc", "memory");
    return r;
}
static inline APTR GetMsg(APTR port)
{
    register APTR r __asm__("d0"); register APTR a0 __asm__("a0") = port; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -372(%%a6)\n\tmove.l (%%sp)+,%%a6" : "=r"(r), "+r"(a0) : [lbase] "a"(a6) : "d1", "a1", "cc", "memory");
    return r;
}

static inline void PutMsg(APTR port, APTR msg)
{
    register APTR a0 __asm__("a0") = port; register APTR a1 __asm__("a1") = msg; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -366(%%a6)\n\tmove.l (%%sp)+,%%a6" : "+r"(a0), "+r"(a1) : [lbase] "a"(a6) : "d0", "d1", "cc", "memory");
}
static inline APTR FindName(APTR list, const char *name)
{
    register APTR r __asm__("d0"); register APTR a0 __asm__("a0") = list; register const char *a1 __asm__("a1") = name;
    APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -276(%%a6)\n\tmove.l (%%sp)+,%%a6" : "=r"(r), "+r"(a0), "+r"(a1) : [lbase] "a"(a6) : "d1", "cc", "memory");
    return r;
}

static inline struct Library *MakeLibrary(const APTR *vectors, ULONG dataSize)
{
    register struct Library *r __asm__("d0"); register const APTR *a0 __asm__("a0") = vectors;
    register APTR a1 __asm__("a1") = 0; register APTR a2 __asm__("a2") = 0;
    register ULONG d0 __asm__("d0") = dataSize; register ULONG d1 __asm__("d1") = 0;
    APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -84(%%a6)\n\tmove.l (%%sp)+,%%a6"
                     : "=r"(r), "+r"(a0), "+r"(a1), "+r"(d1) : "0"(d0), "r"(a2), [lbase] "a"(a6) : "cc", "memory");
    return r;
}
static inline void AddResource(APTR res)
{
    register APTR a1 __asm__("a1") = res; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -486(%%a6)\n\tmove.l (%%sp)+,%%a6"
                     : "+r"(a1) : [lbase] "a"(a6) : "d0", "d1", "a0", "cc", "memory");
}

/* dos.library: arguments in d1, d2, d3 */
#define DOS3(dos, off, a, b, c) ({ \
    register LONG _r __asm__("d0"); register LONG _d1 __asm__("d1") = (LONG)(a); \
    register LONG _d2 __asm__("d2") = (LONG)(b); register LONG _d3 __asm__("d3") = (LONG)(c); \
    APTR _a6 = (dos); \
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr %c5(%%a6)\n\tmove.l (%%sp)+,%%a6" : "=r"(_r), "+r"(_d1), "+r"(_d2), "+r"(_d3) : [lbase] "a"(_a6), "i"(off) \
                     : "a0", "a1", "cc", "memory"); _r; })
#define LVO_ReplyPkt      (-258)
#define LVO_LockDosList   (-654)
#define LVO_UnLockDosList (-660)
#define LVO_AttemptLockDosList (-666)
#define LVO_Delay         (-198)
#define LVO_AddDosEntry   (-678)
#define LVO_MakeDosEntry  (-696)   /* -702 is FreeDosEntry! */

/* expansion.library */
static inline struct DeviceNode *MakeDosNode(struct Library *eb, APTR parm)
{
    register APTR r __asm__("d0"); register APTR a0 __asm__("a0") = parm; APTR a6 = eb;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -144(%%a6)\n\tmove.l (%%sp)+,%%a6" : "=r"(r), "+r"(a0) : [lbase] "a"(a6) : "d1", "a1", "cc", "memory");
    return r;
}
static inline LONG AddBootNode(struct Library *eb, LONG pri, ULONG flags, struct DeviceNode *dn, APTR cd)
{
    register LONG r __asm__("d0"); register LONG d0 __asm__("d0") = pri; register ULONG d1 __asm__("d1") = flags;
    register APTR a0 __asm__("a0") = dn; register APTR a1 __asm__("a1") = cd; APTR a6 = eb;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -36(%%a6)\n\tmove.l (%%sp)+,%%a6" : "=r"(r), "+r"(d1), "+r"(a0), "+r"(a1) : "0"(d0), [lbase] "a"(a6) : "cc", "memory");
    return r;
}
static inline APTR AllocConfigDev(struct Library *eb)
{
    register APTR r __asm__("d0"); APTR a6 = eb;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -48(%%a6)\n\tmove.l (%%sp)+,%%a6" : "=r"(r) : [lbase] "a"(a6) : "d1", "a0", "a1", "cc", "memory");
    return r;
}
static inline void AddConfigDev(struct Library *eb, APTR cd)
{
    register APTR a0 __asm__("a0") = cd; APTR a6 = eb;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -30(%%a6)\n\tmove.l (%%sp)+,%%a6" : "+r"(a0) : [lbase] "a"(a6) : "d0", "d1", "a1", "cc", "memory");
}
static inline APTR FindConfigDev(struct Library *eb, APTR old, LONG manuf, LONG prod)
{
    register APTR r __asm__("d0"); register APTR a0 __asm__("a0") = old; register LONG d0 __asm__("d0") = manuf;
    register LONG d1 __asm__("d1") = prod; APTR a6 = eb;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -72(%%a6)\n\tmove.l (%%sp)+,%%a6" : "=r"(r), "+r"(a0), "+r"(d1) : "0"(d0), [lbase] "a"(a6) : "a1", "cc", "memory");
    return r;
}

/* Emu68 prints whatever is written to 0xdeadbeef into its log */
static inline void dbg_char(char c) { *(volatile char *)0xdeadbeef = c; }

#endif
