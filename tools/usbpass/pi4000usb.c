/* pi4000usb.c - pi4000usb.device: the Pi's USB sockets for a USB stack on the
 * Amiga (Poseidon 4, Neptune). It goes into DEVS:USBHardware.
 *
 * Which sockets: usbamiga= in bm-amiga.ini. The kernel gives the devices in them
 * to the Amiga through shared memory (machine/arm/bm_usbpass.h); the hub they
 * hang on is made up here (vhub.h).
 *
 * Everything is done inside BeginIO() and the interrupt, under Disable(). Only
 * copies of more than 512 bytes of bulk data are left to a task (core.h). Sound
 * cards and webcams do not work: the kernel has no isochronous transfers.
 *
 * SPDX-License-Identifier: MIT */
#include "usbhw.h"
#include "../../machine/arm/bm_hd.h"

static void core_reply(struct UsbIO *io, LONG error);
static inline void core_slow(struct UsbIO *io) { io->req.io_Flags &= (UBYTE)~IOF_QUICK; }
static inline void core_barrier(void) { __asm__ volatile("nop" ::: "memory"); }      /* Emu68: dsb sy */
#define CORE_BLOCK 64u
#define core_blocks core_blocks
/* MOVE16 (a0)+,(a1)+, which Emu68 makes one access of 16 bytes; the 68k's CPU here is
 * always a 68040. It rounds both addresses down, so one that is not at a multiple
 * of 16 is reached by way of 64 bytes that are. */
#define MOVE16x4 ".word 0xf620,0x9000,0xf620,0x9000,0xf620,0x9000,0xf620,0x9000\n\t"
static void core_blocks(uint8_t *to, const volatile uint8_t *from, uint32_t n)
{
    register const volatile uint8_t *a0 __asm__("a0") = from;
    register uint32_t d0 __asm__("d0") = n / CORE_BLOCK;
    if (!((ULONG)to & 15u)) {
        register uint8_t *a1 __asm__("a1") = to;
        __asm__ volatile("1:\t" MOVE16x4 "subq.l #1,%%d0\n\tbne.s 1b" : "+a"(a0), "+a"(a1), "+d"(d0) : : "cc", "memory");
    } else {
        UBYTE room[CORE_BLOCK + 15u];
        register uint8_t *a2 __asm__("a2") = to;
        register UBYTE *a3 __asm__("a3") = (UBYTE *)(((ULONG)room + 15u) & ~15u);
        __asm__ volatile("1:\tmove.l %%a3,%%a1\n\t" MOVE16x4
            "movem.l (%%a3),%%d1-%%d7/%%a1\n\tmovem.l %%d1-%%d7/%%a1,(%%a2)\n\t"
            "movem.l 32(%%a3),%%d1-%%d7/%%a1\n\tmovem.l %%d1-%%d7/%%a1,32(%%a2)\n\t"
            "lea 64(%%a2),%%a2\n\tsubq.l #1,%%d0\n\tbne.s 1b"
            : "+a"(a0), "+a"(a2), "+d"(d0) : "a"(a3) : "a1", "d1", "d2", "d3", "d4", "d5", "d6", "d7", "cc", "memory");
    }
}
#include "core.h"

extern const char devname[], idstring[];
extern void init_stub(void), functab(void), irq_stub(void);

struct Dev {
    struct Library lib;
    UWORD pad;
    BPTR seg;
    ULONG running;                    /* the interrupts are on */
    struct Interrupt vbl, ports;
    struct core core;
    struct Task *task, *closer;       /* copies what is too much for an interrupt */
};
#define TASK_STACK 4096u
#define TASK_SIZE  (sizeof(struct Task) + TASK_STACK)
#define SIG_WORK   0x80000000u
#define SIG_END    0x40000000u
#define SIGF_SINGLE 0x10u
const APTR inittab[4] = { (APTR)sizeof(struct Dev), (APTR)functab, 0, (APTR)init_stub };

void *memset(void *d, int c, unsigned long n) { UBYTE *p = d; while (n--) *p++ = (UBYTE)c; return d; }
void *memcpy(void *d, const void *s, unsigned long n) { UBYTE *p = d; const UBYTE *q = s; while (n--) *p++ = *q++; return d; }

static inline void RemIntServer(ULONG num, struct Interrupt *i)
{
    register ULONG d0 __asm__("d0") = num; register APTR a1 __asm__("a1") = i; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -174(%%a6)\n\tmove.l (%%sp)+,%%a6" : "+r"(d0), "+r"(a1) : [lbase] "a"(a6) : "d1", "a0", "cc", "memory");
}

static inline ULONG SetSignal(ULONG to, ULONG which)
{
    register ULONG d0 __asm__("d0") = to; register ULONG d1 __asm__("d1") = which; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -306(%%a6)\n\tmove.l (%%sp)+,%%a6" : "+r"(d0), "+r"(d1) : [lbase] "a"(a6) : "a0", "a1", "cc", "memory");
    return d0;
}
static inline void Signal(struct Task *t, ULONG signals)
{
    register ULONG d0 __asm__("d0") = signals; register APTR a1 __asm__("a1") = t; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -324(%%a6)\n\tmove.l (%%sp)+,%%a6" : "+r"(d0), "+r"(a1) : [lbase] "a"(a6) : "d1", "a0", "cc", "memory");
}
static inline void RemTask(struct Task *t)
{
    register APTR a1 __asm__("a1") = t; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -288(%%a6)\n\tmove.l (%%sp)+,%%a6" : "+r"(a1) : [lbase] "a"(a6) : "d0", "d1", "a0", "cc", "memory");
}

/* log.txt; only once this is known to be a Pi4000 */
static void dbg(const char *s) { while (*s) dbg_char(*s++); }
static void dbg_hex(ULONG v) { for (int i = 28; i >= 0; i -= 4) dbg_char("0123456789abcdef"[(v >> i) & 15]); }

/* ---- finding the kernel -------------------------------------------------- */

/* The memory shared with it, 0: none. An address of the board that is not mapped
   must not be read (that reaches the Pi's own hardware), so first: is it a
   Pi4000? Its hard disk driver is always there, and so is that one's page,
   which has the address. */
static volatile struct usbp_shared *find(const char **why)
{
    APTR there;
    struct Library *eb;
    UBYTE *cd = 0;
    volatile struct usbp_shared *m = 0;
    *why = 0;
    Forbid();
    there = FindName((UBYTE *)SysBase + 350, "bmhd.device");    /* DeviceList */
    Permit();
    if (!there || !(eb = OpenLibrary("expansion.library", 0))) return 0;
    *why = "this Pi4000 cannot give USB sockets to the Amiga";
    while ((cd = FindConfigDev(eb, cd, 0x6d73, 2))) {
        const ULONG board = *(ULONG *)(cd + 32), size = *(ULONG *)(cd + 36);
        const volatile struct bmhd_shared *page = (const volatile struct bmhd_shared *)(board + 0x700000u);
        if (size < 0x800000u || page->magic != BMHD_MAGIC) continue;
        if (page->usbpass) m = (volatile struct usbp_shared *)page->usbpass;
        else *why = "no USB sockets for the Amiga (usbamiga= in bm-amiga.ini)";
        break;
    }
    CloseLibrary(eb);
    if (m && (m->magic != USBP_MAGIC || m->version != USBP_VERSION)) { *why = "the kernel has another version of it"; return 0; }
    return m;
}

/* ---- requests ------------------------------------------------------------ */

static void core_reply(struct UsbIO *io, LONG error)
{
#ifdef TRACE
    if (TRACE > 1 && !error) ;        /* only what fails: for measuring */
    else if (io->req.io_Command == UH_BULK || io->req.io_Command == UH_INT) {
        dbg("[USBDEV] "); dbg_hex(io->address); dbg(io->dir == UD_IN ? " in " : " out "); dbg_hex(io->endpoint); dbg(" "); dbg_hex(io->length); dbg(": "); dbg_hex((ULONG)error); dbg(", "); dbg_hex(io->actual); dbg("\n");
    }
    else if (io->req.io_Command == UH_CONTROL) {
        ULONG w[2];
        memcpy(w, io->setup, 8);
        dbg("[USBDEV] "); dbg_hex(io->address); dbg(" "); dbg_hex(w[0]); dbg(" "); dbg_hex(w[1]); dbg(": "); dbg_hex((ULONG)error); dbg(", "); dbg_hex(io->actual); dbg("\n");
    }
#endif
    io->req.io_Error = (BYTE)error;
    if (!(io->req.io_Flags & IOF_QUICK)) ReplyMsg(io);
}

/* Disabled, as all of these. After whatever may have left something to copy */
static void wake(struct Dev *d) { if (d->task && core_waits(&d->core)) Signal(d->task, SIG_WORK); }
static void service(struct Dev *d)
{
    ULONG was[USBP_PORTS];
    int changed;
    for (int i = 0; i < (int)USBP_PORTS; i++) was[i] = d->core.hub.port[i].there;
    changed = core_service(&d->core);
    wake(d);
    if (!changed) return;
    for (int i = 0; i < (int)USBP_PORTS; i++) {
        const ULONG is = d->core.hub.port[i].there;
        if (was[i] == is) continue;
        dbg("[USBDEV] port "); dbg_hex((ULONG)i + 1u); dbg(is ? ": plugged in, arrival " : ": empty, arrival "); dbg_hex(is ? is : was[i]); dbg("\n");
    }
}

void dev_irq(struct Dev *d) { Disable(); service(d); Enable(); }

static void copier(struct Dev *d)     /* the task */
{
    for (;;) {
        int i;
        if (Wait(SIG_WORK | SIG_END) & SIG_END) break;
        for (;;) {
            Disable(); i = core_work(&d->core); Enable();
            if (i < 0) break;
            core_copy(&d->core, i);
            Disable(); core_worked(&d->core, i); Enable();
        }
    }
    Forbid();                         /* until it is gone: its memory is freed then */
    Signal(d->closer, SIGF_SINGLE);
    RemTask(0);
}
static int task_start(struct Dev *d)
{
    struct Task *t = AllocMem(TASK_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    ULONG *sp;
    if (!t) return 0;
    sp = (ULONG *)((UBYTE *)t + TASK_SIZE);
    *--sp = (ULONG)d;                 /* its argument, behind the return address exec puts there */
    t->tc_SPLower = t + 1; t->tc_SPUpper = (UBYTE *)t + TASK_SIZE; t->tc_SPReg = sp;
    t->tc_Node.ln_Type = 1;           /* NT_TASK */
    t->tc_Node.ln_Pri = 15;
    t->tc_Node.ln_Name = (char *)devname;
    core_list(&t->tc_MemEntry);
    d->task = t;
    AddTask(t, (void (*)(void))copier);
    return 1;
}
static void task_end(struct Dev *d)
{
    struct Task *t = d->task;
    d->closer = FindTask(0);
    SetSignal(0, SIGF_SINGLE);
    Signal(t, SIG_END);
    Wait(SIGF_SINGLE);
    Disable(); d->task = 0; Enable();
    FreeMem(t, TASK_SIZE);
}

static ULONG query(struct Dev *d, const ULONG *t)
{
    ULONG n = 0;
    while (t) {
        const ULONG tag = t[0], data = t[1];
        ULONG v;
        if (tag == 0) break;                                    /* TAG_DONE, _IGNORE, _MORE, _SKIP */
        t += 2;
        if (tag == 1) continue;
        if (tag == 2) { t = (const ULONG *)data; continue; }
        if (tag == 3) { t += 2 * data; continue; }
        switch (tag - UA(0)) {
        case UA_STATE: v = d->core.state; break;
        case UA_MAKER: v = (ULONG)"Pi4000"; break;
        case UA_PRODUCT: v = (ULONG)"Pi4000 USB sockets"; break;
        case UA_VERSION: v = d->lib.lib_Version; break;
        case UA_REVISION: v = d->lib.lib_Revision; break;
        case UA_ABOUT: v = (ULONG)"The Raspberry Pi's USB sockets, as usbamiga= in bm-amiga.ini says"; break;
        case UA_COPYRIGHT: v = (ULONG)"Pi4000 contributors, MIT licence"; break;
        case UA_INTERFACE: v = 0x200; break;
        case UA_CAPS: v = UC_USB20; break;
        default: continue;
        }
        *(ULONG *)data = v;
        n++;
    }
    return n;
}

void dev_beginio(struct Dev *d, struct UsbIO *io)
{
    struct core *c = &d->core;
    LONG error = 0;
    io->req.io_Error = 0;
    io->req.io_Message.mn_Node.ln_Type = 5;                     /* NT_MESSAGE: not done, for CheckIO() */
    Disable();
    switch (io->req.io_Command) {
    case UH_CONTROL: core_control(c, io); goto taken;
    case UH_INT: case UH_BULK: core_transfer(c, io); goto taken;
    case CMD_FLUSH: core_flush(c, io, 0); goto taken;
    case CMD_RESET: case UH_BUSRESET: io->state = US_OPERATIONAL; core_flush(c, io, 1); goto taken;
    case UH_QUERY: io->actual = query(d, (const ULONG *)io->data); break;
    case UH_OPER: case UH_RESUME: c->state = io->state = US_OPERATIONAL; break;
    case UH_SUSPEND: c->state = io->state = US_SUSPENDED; break;
    default: error = IOERR_NOCMD;                               /* UH_ISO too */
    }
    core_reply(io, error);
taken:
    wake(d);
    Enable();
}

LONG dev_abort(struct Dev *d, struct UsbIO *io)
{
    LONG r;
    Disable();
    r = core_abort(&d->core, io);
    wake(d);
    Enable();
    return r;
}

/* ---- the device ---------------------------------------------------------- */

struct Dev *dev_init(struct Dev *d, BPTR seg)
{
    d->seg = seg;
    d->lib.lib_Node.ln_Type = NT_DEVICE;
    d->lib.lib_Node.ln_Name = (char *)devname;
    d->lib.lib_Flags = 6;                                       /* LIBF_SUMUSED | LIBF_CHANGED */
    d->lib.lib_Version = 1;
    d->lib.lib_Revision = 0;
    d->lib.lib_IdString = (APTR)idstring;
    d->vbl.is_Node.ln_Type = NT_INTERRUPT;
    d->vbl.is_Node.ln_Pri = -20;
    d->vbl.is_Node.ln_Name = (char *)devname;
    d->vbl.is_Data = d;
    d->vbl.is_Code = irq_stub;
    d->ports = d->vbl;
    return d;
}

/* One stack at a time. exec has forbidden task switches. */
LONG dev_open(struct Dev *d, struct UsbIO *io, ULONG unit)
{
    const char *why = 0;
    volatile struct usbp_shared *m;
    LONG error = IOERR_OPENFAIL;
    d->lib.lib_OpenCnt++;                                       /* OpenLibrary() may wait: not to be thrown out then */
    if (unit == 0 && d->lib.lib_OpenCnt > 1) error = IOERR_UNITBUSY;
    else if (unit == 0 && (m = find(&why)) && task_start(d)) {
        d->lib.lib_Flags &= (UBYTE)~LIBF_DELEXP;
        dbg("[USBDEV] pi4000usb.device 1.0 opened\n");
        Disable(); core_open(&d->core, m); service(d); Enable();
        d->running = 1;
        AddIntServer(INTB_VERTB, &d->vbl);
        AddIntServer(3, &d->ports);                             /* INTB_PORTS */
        m->irq = 1;
        io->req.io_Unit = (APTR)&d->core;
        io->req.io_Error = 0;
        return 0;
    } else if (why) { dbg("[USBDEV] pi4000usb.device: "); dbg(why); dbg("\n"); }
    d->lib.lib_OpenCnt--;
    io->req.io_Device = (APTR)-1;
    io->req.io_Error = (BYTE)error;
    return error;
}

BPTR dev_expunge(struct Dev *d)
{
    const BPTR seg = d->seg;
    int busy = d->lib.lib_OpenCnt;
    if (!busy) { Disable(); busy = core_busy(&d->core); Enable(); }
    if (busy) { d->lib.lib_Flags |= LIBF_DELEXP; return 0; }
    Remove(&d->lib.lib_Node);
    FreeMem((UBYTE *)d - d->lib.lib_NegSize, (ULONG)d->lib.lib_NegSize + d->lib.lib_PosSize);
    return seg;
}

BPTR dev_close(struct Dev *d, struct UsbIO *io)
{
    if (d->running) {
        d->running = 0;
        d->core.m->irq = 0;
        RemIntServer(3, &d->ports);
        RemIntServer(INTB_VERTB, &d->vbl);
        task_end(d);
        Disable(); core_close(&d->core); Enable();
        dbg("[USBDEV] pi4000usb.device closed\n");
    }
    io->req.io_Device = io->req.io_Unit = (APTR)-1;
    if (d->lib.lib_OpenCnt) d->lib.lib_OpenCnt--;
    return !d->lib.lib_OpenCnt && d->lib.lib_Flags & LIBF_DELEXP ? dev_expunge(d) : 0;
}
