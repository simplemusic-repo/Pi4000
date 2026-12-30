/* ahi.c — Pi4000: AHI's driver for UAE, uae.audio, plays on HDMI.
 *
 * Distributions made for UAE (Coffin R65 and others) select uae.audio by Bernd
 * Roesch (4.4, 2004) in AHI. It opens uae.resource, asks its first function for
 * "ahi_winuae" and calls the address it gets with a function number in d0:
 *
 *   0  open: d2 = rate, d3 = frames in a block -> 0 = failed
 *   1  close
 *   2  play the block at a0 (16-bit stereo)
 *   3  record -> -1 = nothing there
 *   4  asked in its EXTER interrupt: is another block wanted? -> > 0 = yes
 *
 * Without the resource it calls $F0FFC0, where Pi4000 has nothing: a crash.
 * So here is that resource, there only with F11 -> System -> Compatibility on
 * UAE. The blocks go into a ring the kernel plays on HDMI, the one
 * aga-hdmi.audio (tools/ahi) uses as well (machine/arm/aga_hdmi.c, "AHI"); a
 * rate the screen does not take is converted. While a program plays, a timer
 * looks every 4 ms (sooner with short blocks) whether the ring has room and then raises EXTER.
 *
 * "uaelib_demux" is there for C:uae-configuration (uaecfg.h). Any other name
 * gets 0, UAE's own answer for what it does not have.
 *
 * Some programs, as UAE-Control, take the address of UAE's code from the resource
 * and call it at $FF60 in there: the same as uaelib_demux, here too.
 *
 * Lives in bmhd.device's ROM module: no writable static data, everything is in
 * struct UaeAhi.
 *
 * SPDX-License-Identifier: MIT
 */
#include "amiga.h"
#include "../../machine/arm/bm_hd.h"

static void adbg(const char *s) { while (*s) dbg_char(*s++); }
static void adbg_dec(ULONG v)
{
    char b[12]; int i = 11;
    b[i] = 0;
    do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v);
    adbg(b + i);
}

struct Ring {                           /* aga_hdmi.c, struct ahi_hdr */
    ULONG magic, frames;
    volatile ULONG wr, rd;              /* frames written (we), read (the kernel), counting on */
    ULONG rate, flags, res[2];
    ULONG pcm[];                        /* left and right, 16 bits each */
};
#define RING_MAGIC 0x41484931u          /* "AHI1" */

struct TimerReq { struct IORequest r; ULONG secs, micro; };
#define TR_ADDREQUEST 9
#define PA_SOFTINT    1
#define NT_RESOURCE   8
#define TICK_US       4000u             /* ... or half a block, but no less than TICK_MIN */
#define TICK_MIN      700u
#define STILL_US      200000u           /* so long without a frame read: the kernel does not play */

#include "uaecfg.h"

struct UaeAhi {
    UWORD get_code[6], trap_code[6], cfg_code[6];   /* the entries in RAM */
    struct UaeCfg cfg;
    struct Ring *ring;
    ULONG frames;                       /* the ring's size */
    ULONG in_rate, out_rate, blk, blk_out, want;
    ULONG phase, frac;                  /* converting: in 1/out_rate of an input frame; 2^30 / out_rate */
    ULONG tick;                         /* microseconds */
    WORD  pl, pr;                       /* the input frame before */
    UBYTE open, live, ticking, timer;   /* live: the kernel has the ring */
    UBYTE alone, pad;                   /* alone: nobody reads, we keep the time (silent) */
    ULONG last_rd, still, vfill;
    struct MsgPort port;
    struct Interrupt soft;
    struct TimerReq tr;
};
struct UaeRes {                         /* as WinUAE's */
    struct Library lib;
    UWORD version, revision, subrevision, zero;
    ULONG rombase;
};

extern void uahi_get(void), uahi_trap(void), uahi_soft(void), uahi_cfg(void);     /* ahi_stubs.S */

/* ---- the kernel ------------------------------------------------------------ */
#define AGA_CTRL (*(volatile UWORD *)0xDFF1F2)
#define DIAG_SEL (*(volatile UWORD *)0xDFF1E8)
#define DIAG_DAT (*(volatile UWORD *)0xDFF1EA)
#define INTREQ   (*(volatile UWORD *)0xDFF09C)
#define SEL_AHI  0x17FF                 /* bm_ahi_port.h: BM_AHI_SEL_AHI */

/* bit 0 takes rings, bit 1 has one, bits 4-9 the rates the screen takes */
static ULONG kernel_state(void)
{
    Disable();
    DIAG_SEL = SEL_AHI;
    ULONG hi = DIAG_DAT, lo = DIAG_DAT;
    Enable();
    return hi << 16 | lo;
}
static void kernel_ring(struct Ring *r)
{
    ULONG a = (ULONG)r;
    Disable();
    if (r)
        for (int i = 28; i >= 0; i -= 4) {
            ULONG n = (a >> i) & 15;
            AGA_CTRL = (UWORD)(0x58A0 | (n & 1) | (n & 14) << 1);
        }
    AGA_CTRL = r ? 0x5895 : 0x5894;
    Enable();
}
/* the count after its frames: Emu68 ends a CAS with a barrier, the reader is another core */
static void publish(volatile ULONG *p, ULONG v)
{
    ULONG old = *p;
    __asm__ volatile("cas.l %0,%2,%1" : "+d"(old), "+m"(*p) : "d"(v) : "cc", "memory");
}

/* the rate itself, a multiple of it, or the nearest above, or the highest; 0 = none */
static ULONG pick_rate(ULONG in, ULONG offered)
{
    static const ULONG hz[6] = { 44100, 48000, 88200, 96000, 176400, 192000 };
    ULONG best = 0;
    for (int pass = 0; pass < 3; pass++)
        for (int i = 0; i < 4; i++) {                 /* no more than 96 kHz: the driver's highest */
            if (!((offered >> i) & 1)) continue;
            if (pass == 0 ? hz[i] == in : pass == 1 ? hz[i] % in == 0 : hz[i] >= in) return hz[i];
            best = hz[i];
        }
    return best;
}

/* ---- playing ----------------------------------------------------------------- */

static int wants(const struct UaeAhi *s)
{
    ULONG fill = s->alone ? s->vfill : s->ring->wr - s->ring->rd;
    return s->open && fill + s->blk_out <= s->want;
}

static void timer_go(struct UaeAhi *s)
{
    s->tr.r.io_Command = TR_ADDREQUEST;
    s->tr.r.io_Flags = 0;
    s->tr.secs = 0;
    s->tr.micro = s->tick;
    register APTR a1 __asm__("a1") = &s->tr; APTR a6 = s->tr.r.io_Device;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -30(%%a6)\n\tmove.l (%%sp)+,%%a6"
                     : "+r"(a1) : [lbase] "a"(a6) : "d0", "d1", "a0", "cc", "memory");
}

/* The timer's software interrupt. After a close it goes on until the ring is
   played out: AHI closes and opens again whenever the player's rate changes. */
void uahi_tick(struct UaeAhi *s)
{
    if (!GetMsg(&s->port)) return;
    Disable();
    struct Ring *r = s->ring;
    if (r->rd != s->last_rd) {
        s->last_rd = r->rd;
        s->still = 0;
        s->alone = 0;
    } else if (r->wr != r->rd && !s->alone && (s->still += s->tick) >= STILL_US) {
        s->alone = 1;
        s->vfill = r->wr - r->rd;
    }
    if (s->alone) {
        ULONG n = s->out_rate / (1000000u / s->tick);
        s->vfill -= n < s->vfill ? n : s->vfill;
    }
    if (!s->open && (s->alone || r->wr == r->rd)) {
        if (!s->alone) kernel_ring(0);
        s->live = 0;
    }
    int need = wants(s), on = s->live;
    if (!on) s->ticking = 0;
    Enable();
    if (need) INTREQ = 0xA000;                         /* set EXTER */
    if (on) timer_go(s);
}

static int prepare(struct UaeAhi *s)                   /* the first time: a program's task */
{
    if (!s->ring) {
        for (ULONG n = 65536; n >= 16384 && !s->ring; n >>= 2) {
            s->ring = AllocMem(sizeof(struct Ring) + 4 * n, MEMF_PUBLIC | MEMF_CLEAR);
            s->frames = n;
        }
        if (!s->ring) return 0;
        s->ring->magic = RING_MAGIC;
        s->ring->frames = s->frames;
    }
    if (!s->timer) {
        if (OpenDevice("timer.device", 0, &s->tr, 0)) return 0;      /* UNIT_MICROHZ */
        s->timer = 1;
    }
    return 1;
}

static ULONG snd_open(struct UaeAhi *s, ULONG rate, ULONG blk)
{
    ULONG k = kernel_state(), out = pick_rate(rate ? rate : 1, k & 1 ? k >> 4 : 0);
    if (rate < 4000 || rate > 192000 || !blk || blk > 32768 || !out) {
        adbg("[UAEAHI] cannot play: no rate the screen takes, or a wrong one\n");
        return 0;
    }
    if (!prepare(s)) { adbg("[UAEAHI] no memory or no timer\n"); return 0; }
    /* frames a block becomes, one more for the fraction */
    ULONG q = blk / rate, m = blk % rate;               /* m < 32768, out < 131072: fits */
    ULONG n = q * out + m * out / rate + 1;
    if (n > s->frames / 2) { adbg("[UAEAHI] block too long\n"); return 0; }
    Disable();
    int again = s->live && !s->alone && s->out_rate == out;
    if (!again || s->in_rate != rate) { s->phase = 0; s->pl = s->pr = 0; }
    s->in_rate = rate;
    s->out_rate = out;
    s->frac = (1u << 30) / out;
    s->blk = blk;
    s->blk_out = n;
    ULONG us = blk > rate / 100 ? TICK_US : blk * (500000000u / rate) / 1000;
    s->tick = us > TICK_US ? TICK_US : us < TICK_MIN ? TICK_MIN : us;
    s->want = 2 * n + out / 24;                         /* two blocks and 42 ms: the kernel starts at 40 */
    if (s->want > s->frames - 64) s->want = s->frames - 64;
    if (!again) {
        struct Ring *r = s->ring;
        kernel_ring(0);
        r->rate = out;
        r->rd = r->wr;
        s->last_rd = r->rd;
        s->still = s->vfill = 0;
        s->alone = 0;
        kernel_ring(r);
        s->live = (kernel_state() & 2) != 0;
    }
    s->open = s->live;
    int start = s->live && !s->ticking;
    if (start) s->ticking = 1;
    Enable();
    if (start) timer_go(s);
    if (!s->live) { adbg("[UAEAHI] the kernel does not take the ring\n"); return 0; }
    if (!again) {
        adbg("[UAEAHI] uae.audio: "); adbg_dec(rate); adbg(" Hz, "); adbg_dec(blk);
        adbg(" frames a block, HDMI "); adbg_dec(out); adbg(" Hz\n");
    }
    return rate;
}

static ULONG snd_block(struct UaeAhi *s, const ULONG *in)
{
    if (!s->open || !in) return 0;
    if (s->alone) { s->vfill += s->blk_out; return s->blk; }
    struct Ring *r = s->ring;
    ULONG w = r->wr, mask = s->frames - 1, n = s->blk;
    if (w - r->rd + s->blk_out > s->frames) return 0;   /* not asked for */
    if (s->in_rate == s->out_rate) {
        while (n--) r->pcm[w++ & mask] = *in++;
    } else {
        LONG pl = s->pl, pr = s->pr;
        ULONG ph = s->phase, frac = s->frac, step = s->in_rate, one = s->out_rate;
        while (n--) {
            ULONG v = *in++;
            LONG l = (WORD)(v >> 16), rr = (WORD)v;
            while (ph < one) {                     /* on the line from the frame before to this one */
                LONG f = (LONG)((ph * frac) >> 16);     /* 0 .. 16384 */
                ULONG ol = (ULONG)(pl + (((l - pl) * f) >> 14)), or = (ULONG)(pr + (((rr - pr) * f) >> 14));
                r->pcm[w++ & mask] = ol << 16 | (or & 0xffff);
                ph += step;
            }
            ph -= one;
            pl = l; pr = rr;
        }
        s->pl = (WORD)pl; s->pr = (WORD)pr;
        s->phase = ph;
    }
    publish(&r->wr, w);
    return s->blk;
}

/* "ahi_winuae" */
LONG uahi_call(struct UaeAhi *s, ULONG fn, const ULONG *a0, ULONG d2, ULONG d3)
{
    switch (fn) {
    case 0: return (LONG)snd_open(s, d2, d3);
    case 1: s->open = 0; return 0;                      /* uahi_tick lets the ring go */
    case 2: return (LONG)snd_block(s, a0);
    case 3: return -1;
    case 4: return s->open && wants(s);
    }
    return 0;
}

static int same(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
/* uae.resource's function: the address behind a name */
APTR uahi_getfunc(struct UaeAhi *s, const char *name)
{
    if (!name) return 0;
    if (same(name, "ahi_winuae")) return s->trap_code;
    if (same(name, "uaelib_demux")) return s->cfg_code;
    return 0;
}

/* ---- install ------------------------------------------------------------------ */

static void entry(UWORD *c, APTR data, void (*to)(void))
{
    c[0] = 0x2F3C; c[1] = (UWORD)((ULONG)data >> 16); c[2] = (UWORD)(ULONG)data;    /* move.l #data,-(sp) */
    c[3] = 0x4EF9; c[4] = (UWORD)((ULONG)to >> 16);   c[5] = (UWORD)(ULONG)to;      /* jmp to */
}

/* bmhd.device's dev_init */
void uahi_install(volatile struct bmhd_shared *m)
{
    if (!m || !(m->reserved[0] & BMHD_OPT_UAE)) return;
    struct UaeAhi *s = AllocMem(sizeof *s, MEMF_PUBLIC | MEMF_CLEAR);
    if (!s) return;
    entry(s->get_code, s, uahi_get);
    entry(s->trap_code, s, uahi_trap);
    s->cfg.m = m;
    entry(s->cfg_code, &s->cfg, uahi_cfg);
    CacheClearU();
    s->soft.is_Node.ln_Type = NT_INTERRUPT; s->soft.is_Node.ln_Name = "uae.resource";
    s->soft.is_Data = s; s->soft.is_Code = uahi_soft;
    s->port.mp_Node.ln_Type = NT_MSGPORT;
    s->port.mp_Flags = PA_SOFTINT;
    s->port.mp_SigTask = &s->soft;
    struct List *l = &s->port.mp_MsgList;
    l->lh_Head = (struct Node *)&l->lh_Tail;
    l->lh_TailPred = (struct Node *)&l->lh_Head;
    s->tr.r.io_Message.mn_ReplyPort = &s->port;
    s->tr.r.io_Message.mn_Length = sizeof s->tr;
    APTR v[2] = { s->get_code, (APTR)-1 };
    struct UaeRes *u = (struct UaeRes *)MakeLibrary((const APTR *)v, sizeof *u);
    if (!u) { FreeMem(s, sizeof *s); return; }
    u->lib.lib_Node.ln_Type = NT_RESOURCE;
    u->lib.lib_Node.ln_Name = "uae.resource";
    u->lib.lib_Flags = 6;
    u->lib.lib_Version = 1;
    u->lib.lib_IdString = "uae.resource 1.0 (30.12.2026) Pi4000\r\n";
    u->version = 1;
    u->rombase = (ULONG)s->cfg_code - 0xFF60;           /* what is called at $FF60 is uaelib_demux */
    AddResource(u);
    adbg("[UAEAHI] uae.resource: uae.audio plays on HDMI\n");
}
