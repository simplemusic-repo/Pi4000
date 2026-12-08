/* rtg.c — Pi4000: the built-in Picasso96 board driver, uaegfx.card.
 *
 * Installed by bmhd.device at boot as a library in memory, the way WinUAE
 * does it (rtg.library looks for a card library in memory before the disk).
 * So: install Picasso96, pick "uaegfx", done - the modes come from here.
 *
 * The driver itself only keeps book: what Picasso96 wants on the screen
 * (first pixel, bytes a row, size, pixel format, on/off) goes onto the
 * bmhd page (struct bmhd_rtg), and the kernel's HVS code (aga_hvs.c) puts
 * that memory on HDMI. Drawing is rtg.library's CPU code into the card
 * memory, which the kernel set aside (vc4-mem, 16 MB) and the 68k sees at
 * its physical address.
 *
 * BoardInfo/ModeInfo/LibResolution offsets: WinUAE's picasso96.h (PSSO_*).
 *
 * SPDX-License-Identifier: MIT
 */
#include "amiga.h"
#include "../../machine/arm/bm_hd.h"

extern volatile ULONG bmhd_page;

/* BoardInfo */
#define BI_RegisterBase       0
#define BI_MemoryBase         4
#define BI_MemorySize         12
#define BI_BoardName          16
#define BI_ResolutionsList    158
#define BI_BoardType          170
#define BI_PaletteChipType    174
#define BI_GraphicsCtrlType   178
#define BI_BitsPerCannon      184
#define BI_Flags              186
#define BI_RGBFormats         200
#define BI_MaxHorValue        202
#define BI_MaxVerValue        212
#define BI_MaxHorResolution   222
#define BI_MaxVerResolution   232
#define BI_MemoryClock        250
#define BI_PixelClockCount    254
#define BI_SetSwitch          282
#define BI_SetColorArray      286
#define BI_SetDAC             290
#define BI_SetGC              294
#define BI_SetPanning         298
#define BI_CalculateBytesPerRow 302
#define BI_CalculateMemory    306
#define BI_GetCompatibleFormats 310
#define BI_SetDisplay         314
#define BI_ResolvePixelClock  318
#define BI_GetPixelClock      322
#define BI_SetClock           326
#define BI_SetMemoryMode      330
#define BI_SetWriteMask       334
#define BI_SetClearMask       338
#define BI_SetReadPlane       342
#define BI_WaitVerticalSync   346
#define BI_CLUT               578      /* 256 x R,G,B */
#define BI_XOffset            566
#define BI_YOffset            568
#define BI_CardData           1482     /* [0] = the bmhd page */

/* ModeInfo, 48 bytes */
#define MI_Active 16
#define MI_Width 18
#define MI_Height 20
#define MI_Depth 22
#define MI_HorTotal 24
#define MI_HorBlankSize 26
#define MI_HorSyncStart 28
#define MI_HorSyncSize 30
#define MI_VerTotal 34
#define MI_VerBlankSize 36
#define MI_VerSyncStart 38
#define MI_VerSyncSize 40
#define MI_Numerator 42
#define MI_Denominator 43
#define MI_PixelClock 44
#define MI_SIZE 48

/* LibResolution, 80 bytes */
#define LR_P96ID 14
#define LR_Name 20
#define LR_DisplayID 42
#define LR_Width 46
#define LR_Height 48
#define LR_Flags 50
#define LR_Modes 52              /* [PLANAR, CHUNKY, HICOLOR, TRUECOLOR, TRUEALPHA] */
#define LR_BoardInfo 72
#define LR_SIZE 80

enum { M_PLANAR, M_CHUNKY, M_HICOLOR, M_TRUECOLOR, M_TRUEALPHA };
enum { RGBFB_NONE, RGBFB_CLUT, RGBFB_R8G8B8, RGBFB_B8G8R8, RGBFB_R5G6B5PC, RGBFB_R5G5B5PC,
       RGBFB_A8R8G8B8, RGBFB_A8B8G8R8, RGBFB_R8G8B8A8, RGBFB_B8G8R8A8, RGBFB_R5G6B5, RGBFB_R5G5B5,
       RGBFB_B5G6R5PC, RGBFB_B5G5R5PC };
/* what the HVS shows without help: 16 bits little-endian, 32 bits A,R,G,B */
#define RGBFORMATS ((1u << RGBFB_CLUT) | (1u << RGBFB_R5G6B5PC) | (1u << RGBFB_R5G5B5PC) | (1u << RGBFB_A8R8G8B8))

#define BT_uaegfx 14
#define BIF_NOMEMORYMODEMIX   (1u << 1)
#define BIF_INDISPLAYCHAIN    (1u << 20)
#define BIF_GRANTDIRECTACCESS (1u << 26)
#define P96F_PUBLIC 2
#define HOR_BLANK 8
#define VER_BLANK 8

#define L(p, o) (*(volatile ULONG *)((UBYTE *)(p) + (o)))
#define W(p, o) (*(volatile UWORD *)((UBYTE *)(p) + (o)))
#define B(p, o) (*(volatile UBYTE *)((UBYTE *)(p) + (o)))

static void dbg(const char *s) { while (*s) dbg_char(*s++); }
static void dbg_dec(ULONG v)
{
    char b[12]; int n = 0;
    do { b[n++] = (char)('0' + v % 10u); v /= 10u; } while (v && n < 11);
    while (n) dbg_char(b[--n]);
}

static inline void AddLibrary(struct Library *lib)
{
    register APTR a1 __asm__("a1") = lib; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -396(%%a6)\n\tmove.l (%%sp)+,%%a6"
                     : "+r"(a1) : [lbase] "a"(a6) : "d0", "d1", "a0", "cc", "memory");
}
static inline void AddTail(APTR list, APTR node)
{
    register APTR a0 __asm__("a0") = list; register APTR a1 __asm__("a1") = node; APTR a6 = SysBase;
    __asm__ volatile("move.l %%a6,-(%%sp)\n\tmove.l %[lbase],%%a6\n\tjsr -246(%%a6)\n\tmove.l (%%sp)+,%%a6"
                     : "+r"(a0), "+r"(a1) : [lbase] "a"(a6) : "d0", "d1", "cc", "memory");
}

static volatile struct bmhd_shared *page_of(APTR bi)
{
    return (volatile struct bmhd_shared *)L(bi, BI_CardData);
}

static ULONG bpp_of(ULONG fmt)
{
    switch (fmt) {
    case RGBFB_CLUT: return 1;
    case RGBFB_R8G8B8: case RGBFB_B8G8R8: return 3;
    case RGBFB_A8R8G8B8: case RGBFB_A8B8G8R8: case RGBFB_R8G8B8A8: case RGBFB_B8G8R8A8: return 4;
    case RGBFB_NONE: return 1;
    default: return 2;
    }
}

/* ---- the library ---------------------------------------------------------- */

struct CardBase { struct Library lib; ULONG found; };

struct Library *rtgc_open(struct CardBase *cb)
{
    cb->lib.lib_OpenCnt++;
    return &cb->lib;
}
ULONG rtgc_close(struct CardBase *cb)
{
    if (cb->lib.lib_OpenCnt) cb->lib.lib_OpenCnt--;
    return 0;                        /* in ROM: never expunged */
}

/* FindCard: the card's memory. One board only. */
LONG rtgc_findcard(APTR bi, struct CardBase *cb)
{
    ULONG pg = bmhd_page;
    volatile struct bmhd_shared *m = (volatile struct bmhd_shared *)pg;
    if (cb->found || !pg || m->rtg.magic != BMHD_RTG_MAGIC || !m->rtg.vram) return 0;
    cb->found = 1;
    L(bi, BI_CardData) = pg;
    L(bi, BI_RegisterBase) = 0;
    L(bi, BI_MemoryBase) = m->rtg.vram;
    L(bi, BI_MemorySize) = m->rtg.vram_size;
    dbg("[UAEGFX] FindCard: Speicher "); dbg_dec(m->rtg.vram_size >> 20); dbg(" MB\n");
    return -1;
}

/* the modes we offer, each 16 and 32 bit; WinUAE's mode ids so prefs files
   made in WinUAE pick the same ones */
static const UWORD modes[][3] = {
    {  320, 200,   0 }, {  320, 240,   1 }, {  320, 256,   9 }, {  640, 400,   2 },
    {  640, 480,   3 }, {  640, 512,  10 }, {  720, 576, 132 }, {  800, 600,   4 },
    { 1024, 600, 194 }, { 1024, 768,   5 }, { 1280, 720, 142 }, { 1280, 800, 144 },
    { 1280,1024,   7 }, { 1366, 768, 147 }, { 1440, 900, 148 }, { 1600, 900, 170 },
    { 1600,1200, 150 }, { 1680,1050, 151 }, { 1920,1080, 152 }, { 1920,1200, 153 },
};
#define NMODES (sizeof modes / sizeof modes[0])

static void fill_mode(UBYTE *mi, ULONG w, ULONG h, ULONG depth)
{
    W(mi, MI_Active) = 1;
    W(mi, MI_Width) = (UWORD)w;
    W(mi, MI_Height) = (UWORD)h;
    B(mi, MI_Depth) = (UBYTE)depth;
    W(mi, MI_HorTotal) = (UWORD)(w + HOR_BLANK);
    W(mi, MI_HorBlankSize) = HOR_BLANK;
    W(mi, MI_HorSyncStart) = 2;
    W(mi, MI_HorSyncSize) = 2;
    W(mi, MI_VerTotal) = (UWORD)(h + VER_BLANK);
    W(mi, MI_VerBlankSize) = VER_BLANK;
    W(mi, MI_VerSyncStart) = 2;
    W(mi, MI_VerSyncSize) = 2;
    B(mi, MI_Numerator) = 98;
    B(mi, MI_Denominator) = 14;
    L(mi, MI_PixelClock) = (w + HOR_BLANK) * (h + VER_BLANK) * 50u;
}

static void name_mode(char *d, ULONG w, ULONG h)
{
    const char *p = "Pi4000:";
    int n = 0;
    while (*p) d[n++] = *p++;
    char t[6]; int k;
    k = 0; do { t[k++] = (char)('0' + w % 10u); w /= 10u; } while (w); while (k) d[n++] = t[--k];
    d[n++] = 'x';
    k = 0; do { t[k++] = (char)('0' + h % 10u); h /= 10u; } while (h); while (k) d[n++] = t[--k];
    d[n] = 0;
}

/* hooks (rtg_stubs.S) */
extern char rtgs_setswitch[], rtgs_setcolorarray[], rtgs_setdac[], rtgs_setgc[], rtgs_setpanning[],
            rtgs_bytesperrow[], rtgs_calcmemory[], rtgs_compatformats[], rtgs_setdisplay[],
            rtgs_resolveclock[], rtgs_getclock[], rtgs_nop[];

LONG rtgc_initcard(APTR bi)
{
    volatile struct bmhd_shared *m = page_of(bi);
    if (!m) return 0;
    ULONG dw = m->rtg.disp_w, dh = m->rtg.disp_h;
    if (dw < 640 || dh < 480) { dw = 1920; dh = 1080; }

    L(bi, BI_BoardName) = (ULONG)"Pi4000";
    L(bi, BI_BoardType) = BT_uaegfx;
    L(bi, BI_PaletteChipType) = 0;
    L(bi, BI_GraphicsCtrlType) = 0;
    W(bi, BI_BitsPerCannon) = 8;
    W(bi, BI_RGBFormats) = (UWORD)RGBFORMATS;
    L(bi, BI_MemoryClock) = 200000000u;
    ULONG fl = L(bi, BI_Flags) & 0xffff0000u;        /* the user's (tooltypes) */
    fl |= BIF_NOMEMORYMODEMIX | BIF_GRANTDIRECTACCESS | BIF_INDISPLAYCHAIN;
    L(bi, BI_Flags) = fl;
    for (int i = 0; i < 5; i++) {
        L(bi, BI_PixelClockCount + 4 * i) = 1;
        W(bi, BI_MaxHorValue + 2 * i) = 0x4000;
        W(bi, BI_MaxVerValue + 2 * i) = 0x4000;
        W(bi, BI_MaxHorResolution + 2 * i) = 0;
        W(bi, BI_MaxVerResolution + 2 * i) = 0;
    }

    L(bi, BI_SetSwitch) = (ULONG)rtgs_setswitch;
    L(bi, BI_SetColorArray) = (ULONG)rtgs_setcolorarray;
    L(bi, BI_SetDAC) = (ULONG)rtgs_setdac;
    L(bi, BI_SetGC) = (ULONG)rtgs_setgc;
    L(bi, BI_SetPanning) = (ULONG)rtgs_setpanning;
    L(bi, BI_CalculateBytesPerRow) = (ULONG)rtgs_bytesperrow;
    L(bi, BI_CalculateMemory) = (ULONG)rtgs_calcmemory;
    L(bi, BI_GetCompatibleFormats) = (ULONG)rtgs_compatformats;
    L(bi, BI_SetDisplay) = (ULONG)rtgs_setdisplay;
    L(bi, BI_ResolvePixelClock) = (ULONG)rtgs_resolveclock;
    L(bi, BI_GetPixelClock) = (ULONG)rtgs_getclock;
    L(bi, BI_SetClock) = (ULONG)rtgs_nop;
    L(bi, BI_SetMemoryMode) = (ULONG)rtgs_nop;
    L(bi, BI_SetWriteMask) = (ULONG)rtgs_nop;
    L(bi, BI_SetClearMask) = (ULONG)rtgs_nop;
    L(bi, BI_SetReadPlane) = (ULONG)rtgs_nop;
    L(bi, BI_WaitVerticalSync) = (ULONG)rtgs_nop;

    /* the resolutions, each with a 16-bit and a 32-bit mode */
    ULONG vram = m->rtg.vram_size, n = 0, maxw = 0, maxh = 0;
    UBYTE *mem = AllocMem(NMODES * (LR_SIZE + 3 * MI_SIZE), MEMF_PUBLIC | MEMF_CLEAR);
    if (!mem) return 0;
    for (ULONG i = 0; i < NMODES; i++) {
        ULONG w = modes[i][0], h = modes[i][1];
        if (w > dw || h > dh || w * h * 4u > vram / 4u * 3u) continue;
        UBYTE *lr = mem, *m8 = mem + LR_SIZE, *m16 = m8 + MI_SIZE, *m32 = m16 + MI_SIZE;
        mem += LR_SIZE + 3 * MI_SIZE;
        const char *id = "P96-0:";
        for (int k = 0; k < 6; k++) B(lr, LR_P96ID + k) = (UBYTE)id[k];
        L(lr, 10) = (ULONG)(lr + LR_P96ID);                 /* ln_Name, as WinUAE */
        name_mode((char *)lr + LR_Name, w, h);
        L(lr, LR_DisplayID) = 0x50001000u | ((ULONG)modes[i][2] << 16);
        W(lr, LR_Width) = (UWORD)w;
        W(lr, LR_Height) = (UWORD)h;
        W(lr, LR_Flags) = P96F_PUBLIC;
        fill_mode(m8, w, h, 8);
        fill_mode(m16, w, h, 16);
        fill_mode(m32, w, h, 32);
        L(lr, LR_Modes + 4 * M_CHUNKY) = (ULONG)m8;
        L(lr, LR_Modes + 4 * M_HICOLOR) = (ULONG)m16;
        L(lr, LR_Modes + 4 * M_TRUEALPHA) = (ULONG)m32;
        L(lr, LR_BoardInfo) = (ULONG)bi;
        AddTail((UBYTE *)bi + BI_ResolutionsList, lr);
        if (w > maxw) maxw = w;
        if (h > maxh) maxh = h;
        n++;
    }
    W(bi, BI_MaxHorResolution + 2 * M_CHUNKY) = (UWORD)maxw;
    W(bi, BI_MaxVerResolution + 2 * M_CHUNKY) = (UWORD)maxh;
    W(bi, BI_MaxHorResolution + 2 * M_HICOLOR) = (UWORD)maxw;
    W(bi, BI_MaxVerResolution + 2 * M_HICOLOR) = (UWORD)maxh;
    W(bi, BI_MaxHorResolution + 2 * M_TRUEALPHA) = (UWORD)maxw;
    W(bi, BI_MaxVerResolution + 2 * M_TRUEALPHA) = (UWORD)maxh;
    m->rtg.card = BMHD_RTG_CARD;
    dbg("[UAEGFX] InitCard: "); dbg_dec(n); dbg(" Aufloesungen bis "); dbg_dec(maxw);
    dbg("x"); dbg_dec(maxh); dbg(", 8, 16 und 32 Bit\n");
    return -1;
}

/* ---- hooks: what to show ---------------------------------------------- */

static void changed(volatile struct bmhd_shared *m)
{
    m->rtg.seq++;
    m->rtg.calls++;
}

/* d0 = on: 1 RTG on HDMI, 0 the Amiga chipset; returns the old state */
ULONG rtgc_setswitch(APTR bi, ULONG on)
{
    volatile struct bmhd_shared *m = page_of(bi);
    if (!m) return 0;
    ULONG old = m->rtg.on;
    m->rtg.on = (on & 0xffff) ? 1u : 0u;
    changed(m);
    if (old != m->rtg.on) { dbg("[UAEGFX] SetSwitch "); dbg_dec(m->rtg.on); dbg("\n"); }
    return old;
}

ULONG rtgc_setdisplay(APTR bi, ULONG on)
{
    volatile struct bmhd_shared *m = page_of(bi);
    if (!m) return 0;
    ULONG old = m->rtg.display;
    m->rtg.display = (on & 0xffff) ? 1u : 0u;
    changed(m);
    return old;
}

void rtgc_setgc(APTR bi, UBYTE *mi, ULONG border)
{
    (void)border;
    volatile struct bmhd_shared *m = page_of(bi);
    if (!m || !mi) return;
    ULONG w = W(mi, MI_Width), h = W(mi, MI_Height);
    if (w != m->rtg.width || h != m->rtg.height) {
        dbg("[UAEGFX] SetGC "); dbg_dec(w); dbg("x"); dbg_dec(h); dbg("x"); dbg_dec(B(mi, MI_Depth)); dbg("\n");
    }
    m->rtg.width = w;
    m->rtg.height = h;
    changed(m);
}

/* a1 = the bitmap's memory, d0 = its width in pixels, d1/d2 = the first
   visible pixel in it, d7 = the format */
void rtgc_setpanning(APTR bi, ULONG addr, ULONG width, ULONG x, ULONG y, ULONG fmt)
{
    volatile struct bmhd_shared *m = page_of(bi);
    if (!m) return;
    WORD xo = (WORD)x, yo = (WORD)y;
    ULONG bpp = bpp_of(fmt), bpr = (width & 0xffff) * bpp;
    W(bi, BI_XOffset) = (UWORD)xo;
    W(bi, BI_YOffset) = (UWORD)yo;
    m->rtg.addr = addr + (ULONG)((LONG)yo * (LONG)bpr) + (ULONG)((LONG)xo * (LONG)bpp);
    m->rtg.bpr = bpr;
    if (fmt != m->rtg.format) { dbg("[UAEGFX] Format "); dbg_dec(fmt); dbg("\n"); }
    m->rtg.format = fmt;
    changed(m);
}

/* d0 = first colour, d1 = how many: from bi->CLUT (R,G,B bytes) to the page */
void rtgc_setcolorarray(APTR bi, ULONG start, ULONG count)
{
    volatile struct bmhd_shared *m = page_of(bi);
    if (!m) return;
    start &= 0xffff; count &= 0xffff;
    for (ULONG i = start; i < start + count && i < 256; i++) {
        const UBYTE *c = (const UBYTE *)bi + BI_CLUT + 3 * i;
        m->clut[i] = ((ULONG)c[0] << 16) | ((ULONG)c[1] << 8) | c[2];
    }
    m->rtg.clut_seq++;
}

ULONG rtgc_bytesperrow(APTR bi, ULONG width, ULONG fmt)
{
    (void)bi;
    return (width & 0xffff) * bpp_of(fmt);
}

/* ---- install -------------------------------------------------------------- */

extern char rtgs_open[], rtgs_close[], rtgs_expunge[], rtgs_null[], rtgs_findcard[], rtgs_initcard[];

void rtg_install(volatile struct bmhd_shared *m)
{
    if (!m || m->rtg.magic != BMHD_RTG_MAGIC || !m->rtg.vram) {
        dbg("[UAEGFX] keine Grafikkarte vom Kern - uaegfx.card nicht angelegt\n");
        return;
    }
    m->rtg.on = 0;                                      /* a reset: Picasso96 starts over */
    m->rtg.card = 0;
    m->rtg.width = m->rtg.height = m->rtg.bpr = m->rtg.addr = m->rtg.format = 0;
    APTR v[7] = { rtgs_open, rtgs_close, rtgs_expunge, rtgs_null, rtgs_findcard, rtgs_initcard, (APTR)-1 };
    struct CardBase *cb = (struct CardBase *)MakeLibrary((const APTR *)v, sizeof(struct CardBase));
    if (!cb) return;
    cb->lib.lib_Node.ln_Type = 9;                       /* NT_LIBRARY */
    cb->lib.lib_Node.ln_Pri = 0;
    cb->lib.lib_Node.ln_Name = "uaegfx.card";
    cb->lib.lib_Flags = 6;                              /* LIBF_SUMUSED | LIBF_CHANGED */
    cb->lib.lib_Version = 4;
    cb->lib.lib_Revision = 0;
    cb->lib.lib_IdString = "uaegfx.card 4.0 (Pi4000)\r\n";
    cb->found = 0;
    AddLibrary(&cb->lib);
    dbg("[UAEGFX] uaegfx.card bereit: Picasso96 mit \"uaegfx\" installieren\n");
}
