#include "bm_chip_speed.h"
#include "bm_btaudio.h"
#include "bm_follow.h"
#include "bm_osd_fit.h"
#include "frf_osd_steps.h"
/* AGA-STORM — video izlaz kroz VideoCore HVS (VC6: Pi 4 / CM4).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Scan the AGA frame as an HVS plane on the same display the P96 VideoCore
 * driver owns. Native screen up: I build my own list (one scaled RGBA8888
 * plane) in the free dlist RAM above the allocator and point DISPLIST1 at
 * it. RTG screen in front: DISPLIST1 goes back to whatever list was live
 * (P96's or the firmware's). Same trick the PI Mailbox GPU driver
 * (vc4gpu.c) proved from the 68k side, moved into Emu68.
 *
 * List format: VideoCore.card VC6_SetPanning, scaled plane path.
 */
#include <stdint.h>
#include "aga/chipset.h"
#include "aga_glue.h"
#ifdef FRF_SNAP_DEV_CAPTURE
#include "frf_snap_dispatch.h"
#include "frf_snap_status.h"
#endif
#if defined(FRF_VIRTUAL_AGA) && defined(FRF_RTG_HANDOFF)
#include "frf_rtg_handoff.h"
#endif
#include "aga_crop.h"
#include "aga_sharp.h"
#include "bm_lockstep.h"

extern void kprintf(const char *fmt, ...);
extern uintptr_t mmu_virt2phys(uintptr_t virt);
extern void arm_flush_cache(uintptr_t addr, uint32_t len);
extern void arm_dcache_invalidate(uintptr_t addr, uint32_t len);

#define LE32(x) __builtin_bswap32(x)            /* Emu68 vrti ARM u big-endian */

/* ---- HVS ------------------------------------------------------------------ */
#define ARM_PERIIOBASE      0xF2000000UL
#define HVS_BASE            (ARM_PERIIOBASE + 0x400000)
/* Dlist RAM is at +0x4000 on VC6 (Pi 4 / CM4), +0x2000 on VC4 (Pi 3), and
   the plane words differ too. Generation settled once at init from CNTFRQ
   (same call Emu68 makes) and every builder below asks. Layouts from
   VideoCore.card's vc4.c / vc6.c. */
#define DLIST_BASE_VC6      (HVS_BASE + 0x4000)
#define DLIST_BASE_VC4      (HVS_BASE + 0x2000)
static int       hvs_gen = 6;
static uintptr_t dlist_base = DLIST_BASE_VC6;
#define REG_DISPLIST1       (HVS_BASE + 0x24)
#define REG_DISPSTAT1       (HVS_BASE + 0x58)
#define REG_DISPLACT1       (HVS_BASE + 0x34)   /* lista koju HVS skenira SADA (latchana iz DISPLIST1 na početku framea) */

/* Where my two lists and the scaling kernel sit in the dlist RAM. These were
   constants once - measured free one day, hardcoded the next. They were not
   free: the machine reported 331 of 331 words in use. VideoCore.card parks
   its video overlay CLUT at 0x400 (overlay.c OVL_CLUT_WORD). An older note
   here claimed the mouse pointer lived there too; the driver source says no
   - see ptr_probe().

   Now picked the moment they are needed, from a survey of what is actually
   free with the desktop up, re-picked on every sandbox entry so the answer
   cannot rot like the constants did. The values below are just the fallback
   when no free run is big enough. */
#define LIST_STRIDE         0xA0UL              /* words per list */
#define KERNEL_WORDS        11                  /* one scaling kernel */
/* two lists, then two kernels: KERNEL_WORD scales across, KERNEL_WORD +
   KERNEL_WORDS down - the TV look blends across only */
#define RTG_PAL_WORDS       256                 /* RTG 8 bit: the palette, after the kernels */
#define DL_SPAN             (LIST_STRIDE * 2 + 2 * KERNEL_WORDS + RTG_PAL_WORDS)
#define RTG_PAL_WORD        (KERNEL_WORD + 2 * KERNEL_WORDS)
static uint32_t LIST_A      = 0x400UL;
static uint32_t LIST_B      = 0x4A0UL;
static uint32_t KERNEL_WORD = 0x540UL;

#define CTL_VALID           (1UL << 30)
#define CTL_WORDS(n)        (((n) & 0x3f) << 24)
#define CTL_ALPHA_EXPAND    (1UL << 12)
#define CTL_RGB_EXPAND      (1UL << 11)
#define CTL_FORMAT(n)       ((n) & 0x1f)
#define CTL_PIXEL_ORDER(n)  (((n) & 3) << 13)
#define FMT_RGBA8888        7
#define ORDER_ARGB          2                   /* memory bytes B,G,R,A (little-endian 0xAARRGGBB) */
/* Core writes pixels as native words on a big-endian kernel: memory bytes
   A,R,G,B. HVS reads little-endian, sees 0xBBGGRRAA, calls that BGRA. The
   alternative was swapping 230k words a frame on core 3 - fuck that, the
   order field is free. */
#define ORDER_BGRA          1
/* VC4: no alpha word of its own - alpha rides in POS0 - and the alpha mode
   sits in POS2's top bits. FIXED_NONZERO is what both lists here rely on:
   opaque where the pixel's alpha byte is set (core writes 0xFF), not drawn
   where the word is zero (the idle plane). */
#define VC4_POS0(x, y)      (((x) & 0xfff) | (((y) & 0xfff) << 12) | (0xffUL << 24))
#define VC4_POS1(w, h)      (((w) & 0xffff) | (((h) & 0xffff) << 16))
#define VC4_POS2(w, h)      (((w) & 0xfff) | (((h) & 0xfff) << 16) | (2UL << 30))
#define VC4_CTL_UNITY       (1UL << 4)
/* VC4 names its pixel orders backwards vs the VI: VideoCore.card's vc4.c
   maps Picasso96's A8R8G8B8 - memory bytes A,R,G,B, the core's native words
   spot on - to HVS_PIXEL_ORDER_RGBA, where the VI wants BGRA for the same
   bytes. Measured 2026-09-14: BGRA on a Pi 3 swaps red and blue (Banshee's
   brown sand came out blue). */
#define ORDER_VC4_ARGB_BYTES 0
#define POS0_X(n)           ((n) & 0x2fff)
#define POS0_Y(n)           (((n) & 0x2fff) << 16)
#define POS1_W(n)           ((n) & 0xffff)
#define POS1_H(n)           (((n) & 0xffff) << 16)
#define POS2_W(n)           ((n) & 0x3fff)
#define POS2_H(n)           (((n) & 0x3fff) << 16)
#define POS2_ALPHA_FIXED    (1UL << 30)
#define POS2_ALPHA(n)       (((n) << 4) & 0xfff0)
#define LIST_END            0x80000000UL
#define PPF_SCALER          0xc0000000UL        /* VideoCore.card default (AGC + bilinear) */
#define PPF_PHASE           128

/* Mitchell-Netravali (B = C = 1/3) kernel, VideoCore.card compute_scaling_kernel layout */
static const uint32_t kernel_words[11] = {
    0x07f40000, 0x07e7f1fa, 0x00600ffd, 0x01fcb035, 0x036988a4, 0x0001c6e3,
    0x036988a4, 0x01fcb035, 0x00600ffd, 0x07e7f1fa, 0x07f40000
};
/* Nearest neighbour for crisp square pixels (agaboot ZOOM ... SHARP): the
   Linux vc4 driver's nearest_neighbour_kernel, taps (0,0,0,0,0,0,0,0,1,1,
   1,1,255,255,255,255) in the same layout - three 9-bit taps a word, first
   five words mirrored. The smooth kernel above blurs every edge; an Amiga
   upscaler is supposed to show them hard. */
#define KW(a, b, c) (((uint32_t)(a) & 0x1ff) | (((uint32_t)(b) & 0x1ff) << 9) | (((uint32_t)(c) & 0x1ff) << 18))
static const uint32_t kernel_nearest[11] = {
    KW(0, 0, 0), KW(0, 0, 0), KW(0, 0, 1), KW(1, 1, 1), KW(255, 255, 255), KW(255, 255, 0),
    KW(255, 255, 255), KW(1, 1, 1), KW(0, 0, 1), KW(0, 0, 0), KW(0, 0, 0)
};
/* TV: all four scaler taps equal - every output pixel is the mean of four
   hires pixels, two lores. Games dithered for composite video (Virtual
   Karting: red next to cyan, colour next to black) put their pattern on
   that period and a PAL TV smeared it into the colour meant: grey
   road, green grass. Averaged over one whole period the pattern is gone at
   every phase; a tent or Gaussian that fits in four taps tints every other
   column. Across only - rows stay as the vertical kernel draws them. */
static const uint32_t kernel_tv[11] = {
    KW(64, 64, 64), KW(64, 64, 64), KW(64, 64, 64), KW(64, 64, 64), KW(64, 64, 64), KW(64, 64, 0),
    KW(64, 64, 64), KW(64, 64, 64), KW(64, 64, 64), KW(64, 64, 64), KW(64, 64, 64)
};
/* The look (agaboot's RTG Image): 0 sharp, 1 smooth, 2 TV. H and V kernels
   are separate words in the list, so TV blends across while the rows keep
   the smooth kernel. */
static const uint32_t *cur_kernel_h = kernel_words, *cur_kernel_v = kernel_words;
/* Sharp since 1.114: nearest where the picture is enlarged by a whole
   factor, and the area kernel for its step where it is not (aga_sharp.h,
   sharp_fit below) - every Amiga pixel as wide and as tall as the next */
static uint32_t kernel_area_h[SHARP_KERNEL_WORDS], kernel_area_v[SHARP_KERNEL_WORDS];
static int soft_h,soft_v,area_soft_h,area_soft_v;
static int soft_request_h,soft_request_v;
static uint32_t area_step_h, area_step_v;   /* za što su napravljeni; 0 ništa */
static int cur_look = 1;

#ifdef AGA_PI5
static uint32_t reg_rd(uintptr_t a)
{
    uint32_t v = LE32(*(volatile uint32_t *)a), r = (uint32_t)(a - (HVS_BASE + 0x100));
    /* the next and the running list: 12 bits of the register */
    return r < 0xc0 && ((r & 0x3f) == 0x10 || (r & 0x3f) == 0x1c) ? v & 0xfffu : v;
}
#else
static inline uint32_t reg_rd(uintptr_t a)          { return LE32(*(volatile uint32_t *)a); }
#endif
static inline void     reg_wr(uintptr_t a, uint32_t v) { *(volatile uint32_t *)a = LE32(v); }
/* one read of a display-list word, as it comes - only for the reads that
   report and never write anything back (the pointer probe, the map, the
   watch). Everything else reads through dl_rd below; a word read straight
   out of here is whatever the RAM feels like serving. */
static inline uint32_t dl_peek(uint32_t w)          { return reg_rd(dlist_base + w * 4); }
static inline void     dl_wr(uint32_t w, uint32_t v) { reg_wr(dlist_base + w * 4, v); }

/* A word of the display-list RAM, read until two reads in a row agree.
   RGB2RTG found it on 2026-10-09 (its dev34): an ARM read of this RAM now
   and then returns ANOTHER word of the list, roughly one read in 5000, while
   the HVS reads the same RAM - CTL0's bits came back for a scaling word, a
   context word's for a POS0. RGB2RTG kept such a word and wrote it back
   every frame, and POS0's fixed alpha $80 left the HDMI picture dark until
   the game ended. It saw this in the list RAM only and still reads its
   registers (DISPLIST1, the PixelValve) once, so reg_rd stays one read too.

   Here every read whose word gets written back goes through this: dl_borrow's
   backup, which dl_return writes back after every game; the survey, which
   decides which words I write at all; and the windowed list, a word-by-word
   copy of the live RTG list (list_len, base_plane_geometry). A bad backup
   word stays in the RAM after the game. Where the survey found a free run
   that is a stray word in free RAM; where it found none and I sat on words
   in use (aga_dl_inuse not 0 - the Pi 3's map on 2026-09-14 had no free run
   at all), it is a wrong word in somebody else's list or palette. A
   candidate for the odd picture or pointer after games, not a proven cause:
   no misread has been seen in this kernel yet, and the first few now go into
   the diagnostic log so a hardware test can tell.

   A word the HVS rewrites itself (the context words of a plane it is
   scanning) can honestly differ between two reads; it settles at the next
   pair. Eight reads at most, then the last one: a word that keeps moving
   must not stall the frame loop. */
#define DL_RD_TRIES 8                   /* one digit, for the log line */
static uint32_t dl_misreads;            /* reads that disagreed, since boot */
static void hex_put(char *d, uint32_t v, int digits);  /* with the map, below */
static void dl_misread(uint32_t w, uint32_t reads)
{
    uint32_t n = __atomic_add_fetch(&dl_misreads, 1, __ATOMIC_RELAXED);
    if (n > 8) return;                  /* log je za rijetke linije */
    char line[96];
    int k = 0;
    const char *t = "[AGA] HVS: dlist word ";
    while (*t) line[k++] = *t++;
    hex_put(line + k, w, 3); k += 3;
    t = reads ? " agreed at read " : " never agreed, reads ";
    while (*t) line[k++] = *t++;
    line[k++] = (char)('0' + (reads ? reads : DL_RD_TRIES));
    t = (n == 8) ? " - the last such line this boot" : "";
    while (*t) line[k++] = *t++;
    line[k] = 0;
    aga_diag_log(line);
}
static uint32_t dl_rd(uint32_t w)
{
    uint32_t v = dl_peek(w);
    for (uint32_t k = 2; k <= DL_RD_TRIES; k++) {
        uint32_t x = dl_peek(w);
        if (x == v) {
            if (k > 2) dl_misread(w, k);
            return v;
        }
        v = x;
    }
    dl_misread(w, 0);
    return v;
}

#ifdef AGA_PI5
#include "pi500_hvs.h"
#endif

static void write_kernels(void)
{
    for (int i = 0; i < KERNEL_WORDS; i++) {
        dl_wr(KERNEL_WORD + i, cur_kernel_h[i]);
        dl_wr(KERNEL_WORD + KERNEL_WORDS + i, cur_kernel_v[i]);
    }
}

/* ---- borrowing display-list memory ----------------------------------------
   LIST_A, LIST_B and KERNEL_WORD point into HVS dlist RAM that happened to
   be free when measured. Not mine to keep: other code writes that RAM too
   (the video overlay CLUT sits at 0x400). Save a copy before the first
   write, put it back when the screen is released, wherever the survey below
   parked me.

   First version assumed the RTG driver's mouse pointer plane lived in these
   words. VideoCore.card's source (vc6.c VC6_SetPanning) builds the pointer
   plane and palette inside the driver's own buddy block below 0x300, image
   in Amiga fast RAM - and saving/restoring these words never brought the
   pointer back, which fits. */
#define DL_BORROW_WORDS  DL_SPAN
static uint32_t dl_backup[DL_BORROW_WORDS];
static uint32_t dl_borrow_first;
static int      dl_borrowed;
uint32_t aga_dl_inuse;      /* words that were non-zero when borrowed */
uint32_t aga_dl_free_at;    /* start of the longest free run in the dlist RAM */
uint32_t aga_dl_free_len;   /* and how long it is - both published to agastat */

static void dl_survey(void);    /* definirano niže; zove se iz dl_borrow */

static void dl_borrow(void)
{
    if (dl_borrowed) return;

    /* What is free NOW, desktop up, driver settled - not what somebody
       measured free once. */
    dl_survey();
    if (aga_dl_free_len >= DL_SPAN) {
        LIST_A      = aga_dl_free_at;
        LIST_B      = LIST_A + LIST_STRIDE;
        KERNEL_WORD = LIST_B + LIST_STRIDE;
    }

    dl_borrow_first = LIST_A;
    uint32_t used = 0;
    for (uint32_t i = 0; i < DL_BORROW_WORDS; i++) {
        /* dl_return ovo vraća nakon igre: jedno čitanje koje je vratilo drugi
           word ostalo bi u RAM-u (dl_rd, 2026-10-10) */
        dl_backup[i] = dl_rd(dl_borrow_first + i);
        if (dl_backup[i]) used++;
    }
    aga_dl_inuse = used;        /* 0 = somewhere genuinely spare */
    dl_borrowed = 1;
    /* Kernels go in now, words are mine and their old shit is saved: always,
       wherever the lists landed, whichever look is chosen. Used to write
       them only when a new spot was found - and before the backup, so
       handing back "restored" my own kernel. Otherwise the boot-time one
       stayed: agaboot ZOOM ... SHARP picked nearest and the screen kept
       smooth. */
    write_kernels();
}

/* Where in the dlist RAM is there actually room?

   dlist_words_inuse came back 331 of 331: not one word at LIST_A/LIST_B/
   KERNEL_WORD was free. They land on overlay.c's OVL_CLUT_WORD, the video
   overlay palette. That is NOT where the mouse pointer lives, so moving
   stops a real trespass but is not the pointer fix; the PTR_* counters
   exist to find that.

   Find the longest run of zero words in the 4096-word (16 KB) dlist RAM and
   report it, so the next build places my two lists and the kernel somewhere
   the driver is not - from a measurement, not a guess gone stale. */
#define DL_RAM_WORDS  4096

/* Never below 0x500. Per VideoCore.card's source everything under it is
   spoken for even where it reads zero: buddyalloc.c manages words 0-0x2FF
   (live lists, pointer plane and its palette), vc6.c keeps Picasso96's
   palette and the Unicam list at 0x300, overlay.c has the 256-entry overlay
   CLUT at 0x400. A mostly black palette is one long zero run and the survey
   must not call it room. */
#define DL_SURVEY_FLOOR 0x500

static void dl_survey(void)
{
    uint32_t best_at = 0, best_len = 0, run_at = 0, run = 0;
    /* dl_rd, ne jedno čitanje: word u upotrebi koji se jednom pročitao kao
       nula stavio bi moje liste na njega. Dva čitanja po wordu gdje je išlo
       jedno - oko 3600 čitanja više, jednom po igri na prvom frameu
       (dl_borrow). */
    for (uint32_t i = DL_SURVEY_FLOOR; i < DL_RAM_WORDS; i++) {
        if (dl_rd(i) == 0) {
            if (!run) run_at = i;
            run++;
            if (run > best_len) { best_len = run; best_at = run_at; }
        } else {
            run = 0;
        }
    }
    /* dl_return() zeroes my lists before the next survey, so last time's
       region can be picked again. */
    aga_dl_free_at = best_at;
    aga_dl_free_len = best_len;
}

static void dl_return(void)
{
    if (!dl_borrowed) return;
    for (uint32_t i = 0; i < DL_BORROW_WORDS; i++)
        dl_wr(dl_borrow_first + i, dl_backup[i]);
    dl_borrowed = 0;
}

/* ---- the RTG mouse pointer, read out of the driver's live list -------------
   Diagnostic only - writes nothing, and reads one word at a time (dl_peek):
   a misread here is a wrong counter, never a wrong word in a list. Walks a
   list the way VideoCore.card vc6.c VC6_SetPanning lays it out, unity path
   and scaled: screen plane, pointer plane (CTL, POS0 at +1, PTR0 at +6,
   18 words), optional overlay plane, then 0x80000000, one zero word
   (colour 0, transparent) and the pointer's three colours. Fills six
   counters from `base`: LIST PLANES CTL POS0 IMAGE PAL. */
static void ptr_probe(uint32_t list, int base)
{
    if (hvs_gen != 6) return;            /* samo VC6 layout; diagnostic */
    uint32_t planes = 0, ctl2 = 0, pos0 = 0, image = 0, pal = 0;
    uint32_t o = list;
    for (int n = 0; n < 8 && o + 6 < DL_RAM_WORDS; n++) {
        uint32_t ctl = dl_peek(o);
        if (ctl == LIST_END) {
            pal = dl_peek(o + 2);           /* terminator, boja 0, boja 1 */
            break;
        }
        uint32_t words = (ctl >> 24) & 0x3f;
        if (!(ctl & CTL_VALID) || words == 0) break;
        if (++planes == 2) {                /* plane 2 je pointer */
            ctl2  = ctl;
            pos0  = dl_peek(o + 1);
            image = dl_peek(o + 6);
        }
        o += words;
    }
    aga_diag_set(base + 0, list);
    aga_diag_set(base + 1, planes);
    aga_diag_set(base + 2, ctl2);
    aga_diag_set(base + 3, pos0);
    aga_diag_set(base + 4, image);
    aga_diag_set(base + 5, pal);
}

/* ---- mailbox (koristi se samo pri initu, na coreu 0) ----------------------- */
#define MBOX_BASE           (ARM_PERIIOBASE + 0xB880)
#define MBOX_READ           (*(volatile uint32_t *)(MBOX_BASE + 0x00))
#define MBOX_STATUS         (*(volatile uint32_t *)(MBOX_BASE + 0x18))
#define MBOX_WRITE          (*(volatile uint32_t *)(MBOX_BASE + 0x20))
#define MBOX_FULL           0x80000000u
#define MBOX_EMPTY          0x40000000u
/* 128 bajtova na 64-byte granici: dva cijela cache linea u kojima ne živi
   ništa drugo. Bio je aligned(16), jebote, pa su se lineovi u kojima sjedi
   mogli dijeliti sa susjednim staticima, a susjeda kojeg drugi core upiše
   između cleana i firmwareovog odgovora ponovno zaprlja line sa STARIM
   requestom u njemu - vraćenim pri evictionu, preko odgovora. */
/* U low memory od 1.121: Emu68 premješta svoj kernel na vrh RAM-a, a na Pi
   s više od 1 GB (CM4 na 0x7a7c2440) buffer među mojim staticima je iza
   onoga u što firmware piše - vrati adresu i ostavi odgovor nenapisan, pa je
   temperatura na CM4 čitala 0 dok je display size, pitan prije premještanja,
   stigao. Emu68 vlastiti FBReq živi na phys 0x1000-0x11ff; moji uzimaju
   0x1c00 i 0x1c80 u tom pageu, po jedan 64-byte-aligned 128-byte blok (req
   ovdje, hud_req za core 3). */
static uint32_t req_storage[32] __attribute__((aligned(64)));
static uint32_t hud_storage[32] __attribute__((aligned(64)));
#define MBOX_LOW(off)  ((off)==0x1c00 ? req_storage : hud_storage)
#define MBOX_BUF_BYTES 128
static uint32_t *const req = MBOX_LOW(0x1c00);

static inline uint64_t mbox_now(void) { uint64_t t; __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(t)); return t; }

/* Jedan property-channel poziv. Čeka MOJ odgovor: firmware vraća adresu
   buffera koju je dobio, a odgovor za buffer nekog drugog pozivatelja
   (ostavljen u queueu ili stigao prvi) nije moj da se na njemu zaustavim.
   Prva verzija pucala je na svaki channel-8 odgovor i onda čitala buffer na
   koji firmware još nije odgovorio: temperature read pri svakom ulasku i
   izlasku iz sandboxa vraćao se s response codeom 0, na obje ploče, cijelo
   vrijeme, dok je poziv pri video initu slučajno radio. Ograničeno na 100 ms
   da firmware koji nikad ne odgovori ne može zaglaviti pozivatelja. */
/* Od 1.121 pita i core 3 (OSD monitor line, vlastiti buffer), pa moji
   pozivi idu naizmjence: svaki bi odgovor onoga drugog odbacio kao foreign.
   wait 0: odustani odmah kad je neki moj u tijeku. */
extern volatile int bm_mbox_busy;     /* support_rpi.c: one lock for every mailbox user */
#define mbox_busy bm_mbox_busy
static int mbox_bounce_logged;
extern uintptr_t aga_chip_base;
extern uint32_t aga_chip_size;

static int mbox_call_to(uint32_t *b, uint32_t bytes, int wait, unsigned tenths);
static int mbox_call_on(uint32_t *b, uint32_t bytes, int wait) { return mbox_call_to(b, bytes, wait, 1); }
static int mbox_call_to(uint32_t *b, uint32_t bytes, int wait, unsigned tenths)
{
    /* Pi4000: through Emu68's own mailbox path (support_rpi.c), the one the
       firmware has always answered: its buffer page at phys 0x1000, its
       lock for every core. Mine lived in the kernel - near 3.7 GB on a
       Pi 4, where the firmware never answered. */
    extern int frf_mbox_property(uint32_t *buf, uint32_t bytes, int wait, uint32_t timeout_ms);
    uint64_t t0 = mbox_now();
    /* a caller that may wait gets a whole second: right after the start the
       firmware is busy for a while (clock and Bluetooth calls ran into 100 ms) */
    if (wait && tenths < 10) tenths = 10;
    int rc = frf_mbox_property(b, bytes, wait, 100u * tenths);
    if (rc == -2) aga_diag_inc(AGA_D_MBOX_TIMEOUTS);
    if ((rc == -2 && mbox_bounce_logged < 8) || LE32(b[2]) == 0x30058u) {   /* timeouts and the USB chip call */
        mbox_bounce_logged++;
        uint64_t f; __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
        kprintf("[MBOX] tag %08x: %s, answer %08x, %u ms\n", LE32(b[2]),
                rc == 0 ? "ok" : rc == -2 ? "timeout" : "refused", LE32(b[1]),
                (unsigned)((mbox_now() - t0) * 1000u / f));
    }
    return rc;
}

static int mbox_call(void) { return mbox_call_on(req, MBOX_BUF_BYTES, 1); }
/* Pi4000: a property call for others (bm_xhci.c), through the same lock;
   b 16-byte aligned, in cached memory */
int aga_mbox_property(uint32_t *b, uint32_t bytes) { return mbox_call_on(b, bytes, 1); }
/* the same with a longer wait: the VL805 notify loads the USB chip's code
   (hundreds of ms) before the firmware answers */
int aga_mbox_property_slow(uint32_t *b, uint32_t bytes) { return mbox_call_to(b, bytes, 1, 30); }

/* 2W_Amiga: composite (SDTV) output. With no HDMI screen at power-on the Pi 3
   / Zero 2 W firmware drives the TV DAC (VEC) instead. On VideoCore IV the VEC
   and HDMI share pixel valve 2, fed by HVS channel 1 - the channel the AGA
   plane already goes into - so the picture needs nothing new, only the shape:
   a 4:3 tube, no EDID to say so. Recognised by what the firmware set up: no
   EDID and a 720 wide SDTV raster (240/288 progressive, 480/576 interlaced).
   cmdline.txt aga.composite / aga.nocomposite override it. Asked once, early
   (bm_cfg_boot, before the picture is up), then remembered. */
int aga_composite_force;                 /* 1 aga.composite, -1 aga.nocomposite */
static int composite_state = -1;
static uint32_t comp_storage[16] __attribute__((aligned(64)));
int aga_composite(void)
{
    if (composite_state >= 0) return composite_state;
    if (aga_composite_force) {
        composite_state = aga_composite_force > 0;
        kprintf("[AGA] composite %s by cmdline\n", composite_state ? "forced on" : "forced off");
        return composite_state;
    }
    if (!AGA_PI3_BUILD) {
        /* v1.40: the Pi 4 / 400 has no composite in Pi4000 (and HDMI is
           always forced there) - a screen without EDID at 720x576 is HDMI */
        composite_state = 0;
        return 0;
    }
    uint32_t *b = comp_storage;
    int c = 1;
    b[c++] = 0;
    b[c++] = LE32(0x40003); b[c++] = LE32(8); b[c++] = 0;   /* physical display size */
    int pos = c;
    b[c++] = 0; b[c++] = 0;
    b[c++] = 0;
    b[0] = LE32(c << 2);
    uint32_t w = 0, h = 0;
    if (mbox_call_on(b, sizeof comp_storage, 1) == 0) { w = LE32(b[pos]); h = LE32(b[pos + 1]); }
    extern int get_edid_block(uint32_t block, uint8_t *out);
    static uint8_t ed[128];
    int edid = get_edid_block(0, ed) == 0 && ed[0] == 0x00 && ed[1] == 0xff;
    composite_state = !edid && w == 720 && (h == 240 || h == 288 || h == 480 || h == 576);
    kprintf("[AGA] display %ux%u, EDID %s: %s\n", w, h, edid ? "read" : "none",
            composite_state ? "composite (TV out)" : "HDMI");
    return composite_state;
}

/* Pi4000: everything about the ARM clock in one property call, through the
   same lock as every other mailbox user here. bm_clock_service (core 2) used
   Emu68's own FBReq calls, which neither take this lock nor check whose
   answer they get: next to the menu's temperature reading (core 3) or the
   boot code (core 0) they read someone else's numbers ("Hoechsttakt 1080" -
   the screen height). set_hz 0: read only. */
static uint32_t clk_storage[48] __attribute__((aligned(64)));
int aga_arm_clock(uint32_t set_hz, uint32_t *cur, uint32_t *mx, uint32_t *mn,
                  uint32_t *meas, int *temp_c, uint32_t *thr)
{
    uint32_t *b = clk_storage;
    int c = 1;
    b[c++] = 0;
    if (set_hz) {
        b[c++] = LE32(0x38002); b[c++] = LE32(12); b[c++] = 0;     /* SET_CLOCK_RATE */
        b[c++] = LE32(3); b[c++] = LE32(set_hz); b[c++] = 0;       /* ARM, rate, turbo as usual */
    }
    b[c++] = LE32(0x30004); b[c++] = LE32(8); b[c++] = 0; int pmx = c; b[c++] = LE32(3); b[c++] = 0;
    b[c++] = LE32(0x30007); b[c++] = LE32(8); b[c++] = 0; int pmn = c; b[c++] = LE32(3); b[c++] = 0;
    b[c++] = LE32(0x30002); b[c++] = LE32(8); b[c++] = 0; int pcu = c; b[c++] = LE32(3); b[c++] = 0;
    b[c++] = LE32(0x30047); b[c++] = LE32(8); b[c++] = 0; int pme = c; b[c++] = LE32(3); b[c++] = 0;
    b[c++] = LE32(0x30006); b[c++] = LE32(8); b[c++] = 0; int pte = c; b[c++] = 0; b[c++] = 0;
    b[c++] = LE32(0x30046); b[c++] = LE32(4); b[c++] = 0; int pth = c; b[c++] = 0;
    b[c++] = 0;
    b[0] = LE32(c << 2);
    if (mbox_call_on(b, sizeof clk_storage, 1)) return -1;
    if (mx)     *mx     = LE32(b[pmx + 1]);
    if (mn)     *mn     = LE32(b[pmn + 1]);
    if (cur)    *cur    = LE32(b[pcu + 1]);
    if (meas)   *meas   = LE32(b[pme + 1]);
    if (temp_c) *temp_c = (int)((LE32(b[pte + 1]) + 500) / 1000);
    if (thr)    *thr    = LE32(b[pth]);
    return 0;
}

/* Pi4000 (bm_bt.c): a line of the firmware's GPIO expander (128 = BT_ON)
   and a clock's rate (2 = UART), through the same lock as every other
   mailbox user here. */
static uint32_t fwp_storage[16] __attribute__((aligned(64)));
int aga_fw_gpio_set(uint32_t gpio, uint32_t state)
{
    uint32_t *b = fwp_storage;
    b[0] = LE32(8 * 4); b[1] = 0;
    b[2] = LE32(0x38041); b[3] = LE32(8); b[4] = 0;
    b[5] = LE32(gpio); b[6] = LE32(state); b[7] = 0;
    return mbox_call_on(b, sizeof fwp_storage, 1);
}
/* SET_GPIO_CONFIG: an expander line as an output (Linux does this before
   using BT_ON; a line still configured as input ignores SET_GPIO_STATE) */
int aga_fw_gpio_out(uint32_t gpio, uint32_t state)
{
    uint32_t *b = fwp_storage;
    b[0] = LE32(12 * 4); b[1] = 0;
    b[2] = LE32(0x38043); b[3] = LE32(24); b[4] = 0;
    b[5] = LE32(gpio); b[6] = LE32(1); b[7] = 0; b[8] = 0; b[9] = 0; b[10] = LE32(state);
    b[11] = 0;
    return mbox_call_on(b, sizeof fwp_storage, 1);
}
uint32_t aga_fw_clock(uint32_t id)
{
    uint32_t *b = fwp_storage;
    b[0] = LE32(8 * 4); b[1] = 0;
    b[2] = LE32(0x30002); b[3] = LE32(8); b[4] = 0;
    b[5] = LE32(id); b[6] = 0; b[7] = 0;
    if (mbox_call_on(b, sizeof fwp_storage, 1)) return 0;
    return LE32(b[6]);
}

/* Firmwareov pogled na SoC: temperatura (milistupnjevi) i GET_THROTTLED
   bitovi - 0 under-voltage sada, 1 frekvencija ograničena sada, 2 throttled
   sada, 3 soft temperature limit sada; bitovi 16-19 isto od boota. Neovisno
   o video putu, pa radi i na Pi 3. */
int aga_soc_status(uint32_t *temp_mc, uint32_t *throttled)
{
    int c = 1;
    req[c++] = 0;
    req[c++] = LE32(0x30006); req[c++] = LE32(8); req[c++] = 0;   /* GET_TEMPERATURE id 0 */
    int tpos = c; req[c++] = 0; req[c++] = 0;
    req[c++] = LE32(0x30046); req[c++] = LE32(4); req[c++] = 0;   /* GET_THROTTLED, 0 = ne čisti */
    int fpos = c; req[c++] = 0;
    req[c++] = 0;
    req[0] = LE32(c << 2);
    mbox_call();
    aga_diag_inc(AGA_D_SOC_CALLS);
    aga_diag_set(AGA_D_SOC_CODE, LE32(req[1]));   /* $80000000 = firmware je odgovorio */
    if (LE32(req[1]) != 0x80000000u) return -1;
    *temp_mc = LE32(req[tpos + 1]);
    *throttled = LE32(req[fpos]);
    return 0;
}

/* Firmware display blanking (property tag 0x40003), the call
   VideoCore.card makes for Picasso96's SetSwitch. Pi 4 firmware seems to
   ignore it; Pi 3 honours it, and with no unblank the desktop is drawn
   into a dark output. Sent on the way out on a VC4. */
static int fw_blank(int blank)
{
    int c = 1;
    req[c++] = 0;
    req[c++] = LE32(0x40003); req[c++] = LE32(4); req[c++] = 0;
    int vpos = c; req[c++] = LE32((uint32_t)(blank ? 1 : 0));
    req[c++] = 0;
    req[0] = LE32(c << 2);
    mbox_call();
    return (LE32(req[1]) == 0x80000000u) ? (int)(LE32(req[vpos]) & 1) : -1;
}

/* ---- state ---------------------------------------------------------------- */
static uint8_t  *fb_va;             /* three frames of AGA_OUT_W x AGA_OUT_H x 4, uncached */
static uintptr_t fb_phys;
static int       fb_page;
static uint32_t  disp_w, disp_h;
static uint32_t  dst_w, dst_h, dst_x, dst_y;
static uint32_t  scale_x, scale_y;  /* 16.16, src/dst */
/* The part of the frame shown full screen (agaboot ZOOM). The frame is the
   whole overscan area, 800 x 286 from lores column $50 and line $1A, and a
   standard 640 x 256 screen is just the middle: fitted whole, a Workbench
   came out 63% of a 1080p width with border all round - an Amiga upscaler
   shows the visible area, not that. Plane just starts further in: same
   pitch, smaller source, nothing more to render. */
static uint32_t  crop_x, crop_y, crop_w = AGA_OUT_W, crop_h = AGA_OUT_H, crop_off;
static int       zoom_gen, cur_zoom_gen = -1;
static void fit(void);
static void crop_state(void);       /* the custom crop, AGA_D_CROP (below) */
static void snap_take(void);        /* the last game's picture kept (below) */
static void hsync_restore(void);    /* HDMI sync: the mode's own porch again (below) */
static void hsync_park(void);       /* 1.118: park adjusted porch for next game */
static uint32_t  saved_list;        /* DISPLIST1 as found before the takeover */

/* Map the dlist RAM into the diag log: every run of non-zero words as
   start:length (hex words), plus DISPLIST1. On the Pi 3 the survey found no
   free run at all (2026-09-14) and my lists fell back to the compile-time
   words; this says what the RAM really holds - at boot, first frame, after
   the hand-back - with no serial console. */
static void hex_put(char *d, uint32_t v, int digits)
{
    for (int i = digits - 1; i >= 0; i--) { d[i] = "0123456789abcdef"[v & 15]; v >>= 4; }
}
static void dl_map_log(const char *tag)
{
    char line[120];
    int n = 0;
    while (*tag && n < 24) line[n++] = *tag++;
    line[n++] = ' '; line[n++] = 'L';
    hex_put(line + n, reg_rd(REG_DISPLIST1), 4); n += 4; line[n++] = ' ';
    uint32_t run_at = 0, run = 0; int runs = 0;
    for (uint32_t i = 0; i <= DL_RAM_WORDS && runs < 12; i++) {
        uint32_t v = (i < DL_RAM_WORDS) ? dl_peek(i) : 0;
        if (v) { if (!run) run_at = i; run++; }
        else if (run) {
            if (n + 9 >= (int)sizeof line) break;
            hex_put(line + n, run_at, 3); n += 3; line[n++] = ':';
            hex_put(line + n, run, 3); n += 3; line[n++] = ' ';
            run = 0; runs++;
        }
    }
    line[n] = 0;
    aga_diag_log(line);
}
/* osam wordova liste, za isti log */
static void dl_words_log(const char *tag, uint32_t at)
{
    char line[120];
    int n = 0;
    while (*tag && n < 24) line[n++] = *tag++;
    line[n++] = ' '; hex_put(line + n, at, 4); n += 4; line[n++] = ':';
    for (int i = 0; i < 8; i++) { line[n++] = ' '; hex_put(line + n, dl_peek(at + i), 8); n += 8; }
    line[n] = 0;
    aga_diag_log(line);
}

/* The watch. hide() arms it; the housekeeper calls aga_hvs_service() every
   loop and it samples every 20 ms for three seconds: does DISPLIST1 still
   hold what got written, what does DISPLACT1 say the HVS is really
   scanning, does the line counter move between samples at all. Last sample
   dumps the map and the live list's first words. */
static volatile uint64_t watch_next, watch_end;
static uint32_t watch_list_prev, watch_stat_prev;
static int      watch_samples;
static inline uint64_t cnt_now(void) { uint64_t t; __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(t)); return t; }
static void watch_arm(void)
{
    uint64_t f; __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
    uint64_t now = cnt_now();
    watch_samples = 0;
    watch_list_prev = reg_rd(REG_DISPLIST1);
    watch_stat_prev = reg_rd(REG_DISPSTAT1);
    aga_diag_set(AGA_D_WATCH_SAMPLES, 0);
    aga_diag_set(AGA_D_WATCH_LIST_CHANGES, 0);
    aga_diag_set(AGA_D_WATCH_STAT_MOVES, 0);
    aga_diag_set(AGA_D_WATCH_LACT_FIRST, reg_rd(REG_DISPLACT1));
    watch_end = now + f * 3;
    __atomic_store_n(&watch_next, now + f / 50, __ATOMIC_RELEASE);
}
/* Wait for the HVS to latch DISPLIST1 into DISPLACT1 - frame start only -
   so the words of the list it is scanning can be rewritten. Bounded: a
   stalled channel must not stall the caller too. Returns 1 when DISPLACT1
   reads the list asked for. */
static int wait_latched(uint32_t list, uint32_t timeout_us)
{
    uint64_t f; __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
    uint64_t end = cnt_now() + (f * timeout_us) / 1000000u;
    do {
        if (reg_rd(REG_DISPLACT1) == list) return 1;
    } while (cnt_now() < end);
    return reg_rd(REG_DISPLACT1) == list;
}
void aga_hvs_service(void)
{
    if (!(AGA_PI3_BUILD && AGA_PROBES_ON)) return;   /* Pi 3 test kernels only */
    uint64_t nx = __atomic_load_n(&watch_next, __ATOMIC_ACQUIRE);
    if (!nx) return;
    uint64_t now = cnt_now();
    if (now < nx) return;
    uint64_t f; __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
    uint32_t list = reg_rd(REG_DISPLIST1);
    uint32_t lact = reg_rd(REG_DISPLACT1);
    uint32_t stat = reg_rd(REG_DISPSTAT1);
    if (list != watch_list_prev) aga_diag_inc(AGA_D_WATCH_LIST_CHANGES);
    if ((stat & 0xfff) != (watch_stat_prev & 0xfff)) aga_diag_inc(AGA_D_WATCH_STAT_MOVES);
    watch_list_prev = list; watch_stat_prev = stat;
    watch_samples++;
    aga_diag_set(AGA_D_WATCH_SAMPLES, (uint32_t)watch_samples);
    aga_diag_set(AGA_D_WATCH_LIST_LAST, list);
    aga_diag_set(AGA_D_WATCH_LACT_LAST, lact);
    aga_diag_set(AGA_D_WATCH_STAT_LAST, stat);
    aga_diag_set(AGA_D_WATCH_CTL_LAST, dl_peek(lact));
    aga_diag_set(AGA_D_WATCH_PTR0_LAST, dl_peek(lact + 4));
    if (now >= watch_end) {
        __atomic_store_n(&watch_next, (uint64_t)0, __ATOMIC_RELEASE);
        dl_map_log("[AGA] dlist@+3s");
        dl_words_log("[AGA] DISPLACT1 words", lact);
        if (list != lact) dl_words_log("[AGA] DISPLIST1 words", list);
    } else {
        __atomic_store_n(&watch_next, now + f / 50, __ATOMIC_RELEASE);
    }
}
static uint32_t  cur_list;          /* LIST_A/LIST_B kad je moja live, inače 0 */
static uint32_t  ptr0_word;         /* dlist word index PTR0 moje plane */
static int       video_ok;
#if defined(FRF_VIRTUAL_AGA) && defined(FRF_RTG_HANDOFF)
static frf_rtg_handoff frf_rtg_display;
static frf_desktop_return frf_desktop;
static frf_native_claim frf_claim;
static unsigned frf_rtg_return_requested;
#endif
/* Hand off on the video frame worker, not from the 68k reset callback.
 * Also compile the request hook for FRF_RTG_HANDOFF=OFF builds. */
static volatile uint32_t frf_guest_pal_request;
static volatile int frf_force_pal_no_handoff;
void aga_video_guest_pal_reset_request(void)
{
    __atomic_store_n(&frf_guest_pal_request,1u,__ATOMIC_RELEASE);
}


#define FB_BYTES   (AGA_OUT_W * AGA_OUT_H * 4)
static inline int fb_next_page(int p) { return p >= 2 ? 0 : p + 1; }

static uint32_t phys_w, phys_h;   /* screen size in cm from EDID, see fit() */
int aga_video_init_at(uint8_t *fbmem_va, uintptr_t fbmem_phys)
{
    fb_va = fbmem_va;
    fb_phys = fbmem_phys;

    /* Which HVS. Emu68 tells a Pi 3 from a Pi 4 by the generic timer - 19.2
       vs 54 MHz - and so do I. A VC6 list written into a VC4 scaler corrupts
       it (first Pi 3 boot of this kernel froze on the Emu68 logo that way),
       so the generation picks the RAM offset and every plane word from here
       on. */
    {
        uint64_t cntfrq;
        __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(cntfrq));
        if (cntfrq <= 20000000) { hvs_gen = 4; dlist_base = DLIST_BASE_VC4; }
        else                    { hvs_gen = 6; dlist_base = DLIST_BASE_VC6; }
        kprintf("[AGA] HVS: VideoCore %s, display lists at %p\n", hvs_gen == 4 ? "IV (Pi 3)" : "VI (Pi 4)", (void *)dlist_base);
    }
    if (hvs_gen == 4 && !AGA_PI3_BUILD) {
        /* Pi 4 kernel on a Pi 3. Its lists are VC6 lists and corrupt a VC4
           scaler, so no AGA picture: games still run, AGA toggle tells the
           user to rerun the installer for the Pi 3 kernel. */
        aga_diag_log("[AGA] HVS: Pi 4 kernel on a Pi 3 - no AGA picture, reinstall for the Pi 3");
        return -1;
    }
    if (AGA_PI3_BUILD && AGA_PROBES_ON) dl_map_log("[AGA] dlist@boot");

    /* fizička veličina displaya */
    int c = 1;
    req[c++] = 0;
    req[c++] = LE32(0x40003); req[c++] = LE32(8); req[c++] = 0;
    int pos = c;
    req[c++] = 0; req[c++] = 0;
    req[c++] = 0;
    req[0] = LE32(c << 2);
    mbox_call();
    disp_w = LE32(req[pos]);
    disp_h = LE32(req[pos + 1]);
#ifdef AGA_PI5
    disp_w = pi500_screen.w;
    disp_h = pi500_screen.h;
    p5_background();
#endif
    if (disp_w < 320 || disp_h < 200 || disp_w > 4096 || disp_h > 4096) {
        kprintf("[AGA] HVS: implausible display size %dx%d, video disabled\n", disp_w, disp_h);
        return -1;
    }

    {
        extern int get_edid_block(uint32_t block, uint8_t *out);
        static uint8_t ed[128];
        phys_w = phys_h = 0;
        uint32_t pw = 0, ph = 0;
        if (get_edid_block(0, ed) == 0 && ed[0] == 0x00 && ed[1] == 0xff && ed[21] && ed[22]) {
            pw = ed[21]; ph = ed[22];
        } else {
            /* Pi4000: monitor still silent after power-on - what the splash
               found or remembered (amiga/monitor.txt, bm_splash.c) */
            extern int bm_screen_cm(uint32_t *w, uint32_t *h);
            if (bm_screen_cm(&pw, &ph)) pw = ph = 0;
        }
        if (pw && ph) {
            /* only when the panel's shape really differs from the signal's
               (more than 4 %) - TVs often report rounded sizes */
            uint64_t a = (uint64_t)pw * disp_h * 100, b = (uint64_t)ph * disp_w * 100;
            if (a * 100 < b * 96 || a * 100 > b * 104) { phys_w = pw; phys_h = ph; }
            kprintf("[AGA] HVS: screen %ux%u cm, signal %ux%u%s\n", pw, ph, disp_w, disp_h,
                    phys_w ? " - correcting the aspect" : "");
        }
        if (aga_composite()) {
            /* 2W_Amiga: a TV - 4:3 glass whatever the raster (720 x 288 has
               pixels twice as tall as wide, 720 x 576 near square) */
            phys_w = 4; phys_h = 3;
            kprintf("[AGA] HVS: composite %ux%u, 4:3 tube\n", disp_w, disp_h);
        }
    }

    fit();

    write_kernels();

    saved_list = reg_rd(REG_DISPLIST1);
    cur_list = 0;
#if defined(FRF_VIRTUAL_AGA) && defined(FRF_RTG_HANDOFF)
    frf_rtg_handoff_init(&frf_rtg_display, saved_list);
    aga_diag_log("[RTG] HDMI HVS arbitration active, waiting for external Picasso96 list");
#endif

    video_ok = 1;
    crop_state();                       /* bit 0: Custom shvaćen */
    kprintf("[AGA] HVS: display %dx%d, AGA plane %dx%d at %d,%d (scale %08x/%08x), fb %p\n",
            disp_w, disp_h, dst_w, dst_h, dst_x, dst_y, scale_x, scale_y, (void *)fb_phys);
    return 0;
}

int aga_video_init(void)
{
    return video_ok ? 0 : -1;
}

/* The frame about to be shown, from the chipset loop (aga_video_set_frame):
   woven by the core - both pages as one frame of 572 rows, own field on rows
   2y + frame_row (aga_set_weave) - and PAL or NTSC. What the plane reads
   follows (set_source): src_rows rows of src_pitch bytes from crop_off. */
static int frame_woven, frame_row, frame_ntsc;
static uint32_t src_rows = AGA_OUT_H, src_pitch = AGA_OUT_W * 4;

/* Fit the shown part of the frame into the display. Scale (agaboot RTG
   Image, $597S), RGB2RTG's three:
     0 4:3      shape a real monitor gives - hires pixel is 0.52 of a line's
                height (14.75 MHz square-pixel rate over the 28.37 MHz hires
                one, a line two PAL scanlines tall: RGB2RTG's measure) - as
                big as fits
     1 integer  that shape, whole number of display lines per Amiga line:
                sharpest, scanlines come out even
     2 fill     whole display, shape be damned
   and since 1.116 RGB2RTG's shapes (0.75-dev63/64):
     3 5:4      square pixels - hires pixel half a line's height, PAL or
                NTSC: a PAL screen 5:4 (on a 1280 x 1024 monitor 4x
                exactly), an NTSC one 16:10
     4-7        16:9, 16:10, 21:9, 32:9: the picture stretched to that
                shape, whatever its own, as big as fits
   Up to 1.106 the one fit took hires pixels square on doubled lines, 4%
   narrower than a monitor.

   NTSC hires pixel is 0.43 of a line's height (12.27 MHz square pixels over
   the same 28.37 MHz, RGB2RTG's measure too). TV border ($59Bn across,
   $59Cn down, 0-10%, RGB2RTG's) keeps that much of the display clear round
   the picture for a TV that cuts the edges off 1080p: picture fits what is
   left, in shape, centred. */
static int scale_mode;
static int border_x, border_y;
static int scan_pct, lscan_pct;    /* the scanlines (below), for Whole lines */
static int nscan_pct = -1;  /* v1.118 NTSC scanlines: -1 inherits PAL setting */
static int scan_pct_now(void)
{
    return frame_woven ? lscan_pct : (frame_ntsc && nscan_pct >= 0) ? nscan_pct : scan_pct;
}

static int scan_shape;  /* 0 Even, 1 Crisp, 2 Whole, 4 Beam */
static int scan_top;    /* 0 bottom, 1 top */
#define SHAPE_WHOLE(x) ((x)==2 || (x)==4)
#define SHAPE_BEAM(x) ((x)==4)
static void set_source(void);
/* BM-Amiga: the screen's physical shape from its EDID (cm). The output is
   1080p50 so PAL runs at its own 50 Hz; a 5:4 or 4:3 monitor then squeezes
   that 16:9 signal onto its panel. With the real shape known the picture is
   drawn wider in signal pixels and comes out 4:3 on the glass again. 0 =
   unknown or square pixels: nothing changes. (phys_w/phys_h: above) */
static int faithful;
static int faithful_rect(void);
static void fit(void)
{
    if (faithful && faithful_rect()) {     /* 2W_Amiga: crop and plane both set there */
        scale_x = (0x10000u * crop_w) / dst_w;
        set_source();
        return;
    }
    uint32_t aw = disp_w - disp_w * (uint32_t)border_x / 100, ah = disp_h - disp_h * (uint32_t)border_y / 100;
    if (scale_mode == 2) {
        dst_w = aw;
        dst_h = ah;
    } else {
        static const uint16_t shape[8][2] = { { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 },
                                              { 16, 9 }, { 16, 10 }, { 21, 9 }, { 32, 9 } };
        uint64_t sw = (uint64_t)crop_w * (scale_mode == 3 ? 500 : frame_ntsc ? 430 : 520), sh = (uint64_t)crop_h * 1000;   /* oblik */
        if (scale_mode >= 4) { sw = shape[scale_mode][0]; sh = shape[scale_mode][1]; }
        if (phys_w && phys_h) { sw *= (uint64_t)disp_w * phys_h; sh *= (uint64_t)disp_h * phys_w; }
        if ((uint64_t)aw * sh <= (uint64_t)ah * sw) { dst_w = aw; dst_h = (uint32_t)(aw * sh / sw); }
        else                                        { dst_h = ah; dst_w = (uint32_t)(ah * sw / sh); }
        if (scale_mode == 1 && dst_h >= crop_h) {
            dst_h = (dst_h / crop_h) * crop_h;
            dst_w = (uint32_t)(dst_h * sw / sh);
        }
    }
    if (dst_w > aw) dst_w = aw;
    if (dst_h > ah) dst_h = ah;
    /* Scanline shape Whole lines (RGB2RTG's VideoCore.card 1.9): while the
       scanlines are on, a whole number of display rows per Amiga line (or
       woven row) - height rounded down to n of them, n 2 or more, width by
       the same factor so the shape is kept, centred below like any picture.
       Every line then gets the same rows, the last one dark: at 800 x 600,
       where 4:3 gives a line 2.1 rows, 2 each. Nothing when they are whole
       already (Scale integer) or fewer than 2 (no scanlines). */
    if (SHAPE_WHOLE(scan_shape) && scan_pct_now()) {
        uint32_t lines = (frame_woven && dst_h >= 2 * crop_h) ? 2 * crop_h : crop_h;   /* kako to set_source pokazuje */
        uint32_t n = lines ? dst_h / lines : 0;
        if (n >= 2 && n * lines != dst_h) {
            dst_w = (uint32_t)((uint64_t)dst_w * (n * lines) / dst_h);
            dst_h = n * lines;
        }
    }
    if (!dst_w) dst_w = 1;
    if (!dst_h) dst_h = 1;
    dst_x = (disp_w - dst_w) / 2;
    dst_y = (disp_h - dst_h) / 2;
    scale_x = (0x10000u * crop_w) / dst_w;
    set_source();                       /* redovi koji se čitaju, pa i vertikalni step */
}

/* 0: whole 800 x 286 overscan frame, 1: 720 x 272 (what a TV shows), 2:
   640 x 256 (standard screen, DIWSTRT $2C81: column 114, line 18 of the
   frame). Takes effect next frame. Column 114 is measured: six games'
   snapshots put DIW H n at column 2 x (n - 72). Up to 1.106 this said 98,
   eight lores pixels early - standard screen lost its right edge and showed
   as much border on the left - and 720 x 272 sat to match.

   Position rides on top of the crop, RGB2RTG's way: right by pos_x hires
   pixels means the crop window starts pos_x further LEFT in the frame. The
   window never leaves the frame, so a position one size allows the next may
   clamp - FULL has nowhere to go at all. Steps of two hires pixels (one
   lores) keep the plane pointer on eight bytes; 1.103 held it on sixteen
   and started 640 x 256 a lores pixel early, at 96. */
static const uint16_t zoom_rect[3][4] = { { 0, 0, 800, 286 }, { 74, 10, 720, 272 }, { 114, 18, 640, 256 } };
/* NTSC frame ends at line 262, row 236 - rows below stay black - so 237
   rows, and the standard screen is 640 x 200 in the same place: RGB2RTG
   frames NTSC the same way. */
static const uint16_t zoom_rect_ntsc[3][4] = { { 0, 0, 800, 237 }, { 74, 10, 720, 227 }, { 114, 18, 640, 200 } };
static int zoom_mode, pos_x, pos_y;
/* 2W_Amiga, composite only: the real Amiga's geometry on the TV. Every
   Amiga line one TV line; the Amiga's own pixel clock against the VEC's
   13.5 MHz (PAL hires 70.48 ns = 0.9515 TV pixels, NTSC 69.84 ns = 0.9429);
   the standard screen's centre (frame column 434) on the TV's centre; frame
   row 0 (VPOS 26) on its own TV line - the first visible line being 23 PAL
   / 21 NTSC. As much of the frame as reaches the TV is shown, never cut to
   640 x 256: the set's own overscan hides what a real one's would. Set by
   default on a CRT (osd_disp_apply_once), left by any Size from the menu.
   (faithful itself is declared above fit.) */
static int faithful_rect(void)
{
    uint32_t tvl = frame_ntsc ? 240u : 288u, k = disp_h / tvl;
    if (!disp_w || !k || k * tvl != disp_h) return 0;          /* not a TV raster */
    uint32_t ratio = frame_ntsc ? 9429u : 9515u;                /* TV pixels per hires pixel, x 10000 */
    uint32_t half = disp_w * 10000u / (2u * ratio);             /* hires pixels from centre to edge */
    uint32_t left = half < 434u ? half : 434u, right = half < 366u ? half : 366u;
    crop_x = (434u - left) & ~1u;
    crop_w = ((434u + right) - crop_x) & ~7u;
    uint32_t rows = frame_ntsc ? 237u : AGA_OUT_H;
    uint32_t yoff = (26u - (frame_ntsc ? 21u : 23u)) * k;      /* frame row 0 below the first TV line */
    uint32_t fit_rows = (disp_h - yoff) / k;
    crop_y = 0;
    crop_h = fit_rows < rows ? fit_rows : rows;
    dst_w = (crop_w * ratio + 5000u) / 10000u;
    if (dst_w > disp_w) dst_w = disp_w;
    dst_h = crop_h * k;
    uint32_t c = ((434u - crop_x) * ratio + 5000u) / 10000u;   /* TV pixels left of the centre */
    dst_x = disp_w / 2u > c ? disp_w / 2u - c : 0u;
    /* Measured on the user's BLUESKY set (2026-12-19, two rounds: +6 then
       4-5 more): centred, the picture sat ~11 TV pixels left of where a real
       one sits - the Amiga's standard screen is not centred in the line.
       ~0.8 us later; the frame's right end that then passes the line's end
       is dropped. */
    dst_x += 11u * disp_w / 720u;
    if (dst_x + dst_w > disp_w) {
        uint32_t over = dst_x + dst_w - disp_w;                 /* TV pixels */
        uint32_t cut = (over * 10000u + ratio - 1u) / ratio;    /* hires pixels, rounded up */
        crop_w = (crop_w - cut) & ~7u;
        dst_w = (crop_w * ratio + 5000u) / 10000u;
    }
    dst_y = yoff;
    return 1;
}
/* 3, Custom (1.114): the four edges the user cut off the frame, PAL's and
   NTSC's (aga_crop.h) - $58C0 / $5870 from agaboot's RTG Image. Position
   does not move it: the edges are where it lives. The crop screen (below)
   shows them whatever the size, while it is up. */
_Static_assert(CROP_FRAME_W == AGA_OUT_W && CROP_ROWS_PAL == AGA_OUT_H, "aga_crop.h has the frame's size");
static uint16_t cut[2][4] = { CROP_DEFAULT_PAL, CROP_DEFAULT_NTSC };
static uint32_t cut_latch;
static volatile int crop_on;
static volatile int last_ok, last_page, last_woven, last_row, last_ntsc;   /* zadnji prikazani frame igre (snap_take) */
static int snap_ok, snap_ntsc;
static uint32_t snap_us;            /* what the last copy took, for AGA_D_CROP */
/* 4, Auto (1.114, RGB2RTG's Crop: Auto): the game's own display window,
   followed while it runs (aga_crop.h crop_auto_track; the chipset loop hands
   the core's over once a frame, aga_video_auto_window). Until the game shows
   one, 720 x 272. Position does not move it; with Fill the window fills
   the display. Forgotten when the sandbox is left: the next game starts
   afresh, as it damn well should. */
static struct crop_auto autow = { -1, 0, 0, 0, 0, 0, 0, 0, 0 };
/* v1.50: while the F11 menu is up, a Size that cuts the picture smaller than
   the standard screen (Auto, Custom, 640x256) shows the standard 720x272,
   so the menu - drawn into the picture - is never cut. Back to the Size
   when it closes. Switched once a frame by the chipset loop
   (aga_video_auto_window), where Auto's window is applied too. */
static volatile int osd_open;
static int menu_crop;
static int osd_plane_ok(void);              /* the menu in a plane of its own: never cut */
static void apply_crop(void)
{
    int menu = menu_crop && zoom_mode >= 2 && !crop_on && !faithful;
    if (menu) {
        const uint16_t *z = (frame_ntsc ? zoom_rect_ntsc : zoom_rect)[1];
        int rows = frame_ntsc ? 237 : AGA_OUT_H;
        int cx = (int)z[0], cy = (int)z[1];
        if (cx > AGA_OUT_W - (int)z[2]) cx = AGA_OUT_W - (int)z[2];
        if (cy > rows - (int)z[3]) cy = rows - (int)z[3];
        if (cy < 0) cy = 0;
        crop_x = (uint32_t)cx & ~1u; crop_y = (uint32_t)cy; crop_w = z[2]; crop_h = z[3];
    } else if (zoom_mode == 3 || crop_on) {
        int x, y, w, h;
        crop_cut_rect(cut[frame_ntsc ? 1 : 0], frame_ntsc, &x, &y, &w, &h);
        crop_x = (uint32_t)x; crop_y = (uint32_t)y; crop_w = (uint32_t)w; crop_h = (uint32_t)h;
    } else if (zoom_mode == 4 && autow.x0 >= 0) {
        int rows = frame_ntsc ? 237 : AGA_OUT_H, y0 = autow.y0, y1 = autow.y1;
        if (y1 > rows - 1) y1 = rows - 1;       /* PAL window, a NTSC frame od tada */
        if (y0 > rows - 64) y0 = rows - 64;
        if (y1 < y0 + 63) y1 = y0 + 63;
        int cx, cw;                             /* nikad uže od standardnog screena */
        crop_auto_span(autow.x0, autow.x1, &cx, &cw);
        crop_x = (uint32_t)cx; crop_w = (uint32_t)cw;
        crop_y = (uint32_t)y0; crop_h = (uint32_t)(y1 - y0 + 1);
    } else if (faithful && disp_w && faithful_rect()) {
        /* 2W_Amiga: crop_* set there, with the plane */
    } else {
        int sz = zoom_mode > 2 ? 1 : zoom_mode, px = zoom_mode > 2 ? 0 : pos_x, py = zoom_mode > 2 ? 0 : pos_y;
        const uint16_t *z = (frame_ntsc ? zoom_rect_ntsc : zoom_rect)[sz];
        int rows = frame_ntsc ? 237 : AGA_OUT_H;
        int cx = (int)z[0] - px, cy = (int)z[1] - py;
        if (cx > AGA_OUT_W - (int)z[2]) cx = AGA_OUT_W - (int)z[2];
        if (cx < 0) cx = 0;
        if (cy > rows - (int)z[3]) cy = rows - (int)z[3];
        if (cy < 0) cy = 0;
        crop_x = (uint32_t)cx & ~1u; crop_y = (uint32_t)cy; crop_w = z[2]; crop_h = z[3];
    }
    if (disp_w) fit();
    else set_source();
    zoom_gen++;
    crop_state();
}

/* The rows the plane reads. A woven frame shows whole - both fields, twice
   the rows, a display row or more each - when the picture is tall enough on
   the display. Shrinking it needs line buffer memory this plane does not
   have (build_list: "the only plane"), so a smaller picture shows just the
   frame's own field, every other row of the woven one, like before the
   flicker fixer existed. */
static int shown_weave;
/* Sharp's kernels for the steps the plane has now. From set_source, which
   every geometry change passes through - a crop, a scale, a border,
   Auto's window, a woven frame - and a kernel is made again only when its
   step changed. While the list is mine the words go to the HVS at once (it
   reads them every line: at worst one frame shows a mix); dl_borrow writes
   them when a game takes over. */
static void sharp_fit(void)
{
    if (cur_look != 0) return;
    const uint32_t *h = kernel_nearest, *v = kernel_nearest;
    int made = 0;
    /* kernel koji padne svoju provjeru (sharp_kernel_ok) ne koristi se:
       nearest umjesto njega, neujednačeni pikseli ali bez tamnih redova */
    static int bad_logged;
    if (sharp_uneven(scale_x) || (soft_h && scale_x && scale_x<0x10000)) {
        if (area_step_h != scale_x || area_soft_h != soft_h) {
            if(soft_h) sharp_soft_kernel(scale_x,soft_h,kernel_area_h);
            else sharp_area_kernel(scale_x,kernel_area_h);
            area_step_h=scale_x; area_soft_h=soft_h; made=1;
        }
        if (sharp_kernel_ok(kernel_area_h)) h = kernel_area_h;
        else if (!bad_logged++) aga_diag_log("[AGA] HVS: Sharp's area kernel failed its check - nearest instead");
    }
    if (sharp_uneven(scale_y) || (soft_v && scale_y && scale_y<0x10000)) {
        if (area_step_v != scale_y || area_soft_v != soft_v) {
            if(soft_v) sharp_soft_kernel(scale_y,soft_v,kernel_area_v);
            else sharp_area_kernel(scale_y,kernel_area_v);
            area_step_v=scale_y; area_soft_v=soft_v; made=1;
        }
        if (sharp_kernel_ok(kernel_area_v)) v = kernel_area_v;
        else if (!bad_logged++) aga_diag_log("[AGA] HVS: Sharp's area kernel failed its check - nearest instead");
    }
    if (made || h != cur_kernel_h || v != cur_kernel_v) {
        cur_kernel_h = h;
        cur_kernel_v = v;
        if (video_ok && dl_borrowed) write_kernels();
    }
}

static void set_source(void)
{
    shown_weave = frame_woven && dst_h >= 2 * crop_h;
    int field = frame_woven && !shown_weave;
    src_rows = shown_weave ? 2 * crop_h : crop_h;
    src_pitch = AGA_OUT_W * 4 * (field ? 2 : 1);
    uint32_t row0 = shown_weave ? 2 * crop_y : field ? 2 * crop_y + (uint32_t)frame_row : crop_y;
    crop_off = (row0 * AGA_OUT_W + crop_x) * 4;
    scale_y = (0x10000u * src_rows) / (dst_h ? dst_h : 1);
    sharp_fit();
}

/* Once per frame from the chipset loop (core 3), before aga_video_present:
   what the core made of the frame it just finished. Either kind of change
   is a new geometry; a field shown alone moves every frame, and only the
   plane pointer has to follow. */
static void rtg_log(const char *what, uint32_t a, uint32_t b, uint32_t c);
void aga_video_set_frame(int woven, int row, int ntsc)
{
    int changed = (woven != frame_woven) || (ntsc != frame_ntsc);
    frame_woven = woven;
    frame_row = row;
    frame_ntsc = ntsc;
    if (changed) apply_crop();
    else if (woven) set_source();
    int sh=__atomic_load_n(&soft_request_h,__ATOMIC_ACQUIRE);
    int sv=__atomic_load_n(&soft_request_v,__ATOMIC_ACQUIRE);
    if(sh!=soft_h || sv!=soft_v) {
        soft_h=sh;soft_v=sv;sharp_fit();zoom_gen++;
    }
}
static void aga_video_set_soft(int down,int pct)
{
    pct=pct<0?0:pct>100?100:pct;
    __atomic_store_n(down?&soft_request_v:&soft_request_h,pct,__ATOMIC_RELEASE);
}
static void calib_refresh(void);   /* the Position screen, below */

void aga_video_set_zoom(int mode)
{
    if (mode < 0 || mode > 4) mode = 0;
    zoom_mode = mode;
    faithful = 0;                       /* 2W_Amiga: a Size chosen leaves the real geometry */
    apply_crop();
}

/* $58C0 + E5(d): five more bits of an edge; $5870 + E3(s): puts it into edge
   s & 3 of PAL (s < 4) or NTSC (aga_crop.h). From the 68k's trap on core 0,
   like every control word. */
void aga_video_cut_data(int d) { cut_latch = ((cut_latch << 5) | ((uint32_t)d & 31u)) & 0x3FFu; }
void aga_video_cut_store(int slot)
{
    uint32_t v = cut_latch;
    int ntsc = (slot >> 2) & 1;
    cut_latch = 0;
    cut[ntsc][slot & 3] = (uint16_t)(v > CROP_FRAME_W ? CROP_FRAME_W : v);
    if ((zoom_mode == 3 || crop_on) && ntsc == (frame_ntsc ? 1 : 0)) {
        apply_crop();
        calib_refresh();
    }
}

/* Jednom po frameu iz chipset loopa (core 3), nakon aga_video_set_frame:
   display window koji je core vidio na linijama framea sa slikom */
void aga_video_auto_window(int ok, int x0, int x1, int y0, int y1)
{
    int want_menu = osd_open && !osd_plane_ok();
    if (menu_crop != want_menu) {                /* v1.50: the menu opened or closed */
        menu_crop = want_menu;
        if (zoom_mode >= 2 && !crop_on) apply_crop();
    }
    if (!crop_auto_track(&autow, frame_ntsc ? 237 : AGA_OUT_H, ok, x0, x1, y0, y1)) return;
    aga_diag_set(AGA_D_AUTO_X, (uint32_t)autow.x0 << 16 | (uint32_t)(autow.x1 - autow.x0));
    aga_diag_set(AGA_D_AUTO_Y, (uint32_t)autow.y0 << 16 | (uint32_t)(autow.y1 - autow.y0 + 1) | (frame_ntsc ? 0x8000u : 0));
    if (zoom_mode == 4 && !crop_on) apply_crop();
}

/* $57nn / $56nn: desno / dolje, u hires pikselima / linijama, signed */
void aga_video_set_pos_x(int x) { pos_x = x; apply_crop(); calib_refresh(); }
void aga_video_set_pos_y(int y) { pos_y = y; apply_crop(); calib_refresh(); }

/* Sharp (nearest), smooth, or TV. HVS reads the kernels every line, so a
   write takes effect at once - worst case one frame shows a mix. */
void aga_video_set_look(int look)
{
    if (look < 0 || look > 2) look = 1;
    cur_look = look;
    cur_kernel_v = look == 0 ? kernel_nearest : kernel_words;
    cur_kernel_h = look == 0 ? kernel_nearest : look == 2 ? kernel_tv : kernel_words;
    sharp_fit();                        /* Sharp: area kerneli gdje su stepovi neujednačeni */
    /* samo dok su wordovi moji: na desktopu pripadaju RTG driveru, a dl_borrow
       upiše odabrane kernele kad igra preuzme */
    if (video_ok && dl_borrowed) write_kernels();
}
void aga_video_set_sharp(int on) { aga_video_set_look(on ? 0 : 1); }

/* $597S: scale, 0 4:3 / 1 integer / 2 fill (fit, gore) */
void aga_video_set_scale(int mode)
{
    scale_mode = (mode >= 0 && mode <= 7) ? mode : 0;
    if (disp_w) fit();
    zoom_gen++;
    calib_refresh();
}

/* $59Bn / $59Cn: TV border poprijeko / po visini, 0-10% (fit, gore) */
void aga_video_set_border(int down, int pct)
{
    pct = pct < 0 ? 0 : pct > 10 ? 10 : pct;
    if (down) border_y = pct; else border_x = pct;
    if (disp_w) fit();
    zoom_gen++;
    calib_refresh();
}

/* Scanlines ($598L, agaboot RTG Image), RGB2RTG's: a second plane over the
   picture, one row per display line, black where an Amiga line ends, clear
   elsewhere, SCAN_W pixels wide, stretched across by the scaler. HVS blends
   it while scanning out; nothing per frame. Levels like a Framethrower's:
   off, 25, 50, 75, 100% dark. Only where every Amiga line gets two display
   rows or more; even with Scale integer some rows come out thicker than
   others on 4:3 or fill. Image sits in the frame reserve behind the two
   pages - uncached, as the HVS reads it. */
#define SCAN_OFF   0x2A0000u
/* Scanline alpha is uniform across X; halving scratch width preserves
 * 4096 line samples while making space for v1.116's CRT aperture mask
 * without colliding with FRF's third framebuffer. */
#define SCAN_W     8
_Static_assert(3 * FB_BYTES <= SCAN_OFF, "the scanline image would overlap the three pages");
#define CTL_SCL(s) ((((uint32_t)(s)) << 5) | (((uint32_t)(s)) << 8))   /* both planes' scaling mode */
#define SCL_H_PPF_V_NONE 4
static const uint8_t scan_alpha[5] = { 0, 64, 128, 192, 255 };
static uint32_t mask_rows, mask_src, mask_level, mask_shape;   /* za što je slika u memoriji napisana */

/* The last game's picture for the crop screen, above the scanline image and
   below the HDMI sound ring. Each frame shown is marked (last_*, present),
   and copied here (snap_take) while its page still holds it: at the first
   frame without a picture after it - the core draws the next one over it,
   and a WHDLoad game quitting turns the display off before it goes - when
   the sandbox is left with it on screen, or when a Position or crop screen
   is about to draw over the pages. One page's copy, uncached to uncached:
   AGA_D_CROP keeps what it took. */
#define SNAP_OFF   0x2E0000u
_Static_assert(SCAN_OFF + 4096u * SCAN_W * 4 <= SNAP_OFF, "the scanline image for a 4096-line display would reach the snapshot");
_Static_assert(SNAP_OFF + FB_BYTES <= AGA_HDMI_AUDIO_OFF, "the snapshot would reach the HDMI sound ring");

/* CRT mask ($510n, agaboot RTG Image), RGB2RTG's (VideoCore.card 1.7 and
   1.8): an aperture grille's dark columns as a Trinitron or a PVM shows them -
   one in every three display columns, six on a display taller than 1440
   lines - as dark as the scanline levels. Darkening only: the HVS lays a
   plane over the picture and cannot part its colours like a CRT's phosphors
   do. An unscaled plane over the picture with a pitch of 0, so the HVS reads
   the same row of memory for every line: the grille costs one row, between
   the scanline image and the snapshot. With the scanlines on as well the two
   darkenings multiply, as they do on a CRT - RGB2RTG's user: "much better
   than only scanlines". Pitch 0 checked on a Pi 4 and a tester's Pi 3. */
/* FRF has three 800x286 frames (end 0x29E500), scanline scratch
 * 0x2A0000..0x2C0000 at 8 pixels x 4096 rows, and snapshot starts 0x2E0000.
 * The 16 KiB CRT mask fits in the gap at 0x2C0000..0x2C4000. */
#define MASK_OFF   0x2C0000u
#define MASK_W_MAX 4096u
_Static_assert(3 * FB_BYTES <= SCAN_OFF, "scanline scratch overlaps third framebuffer");
_Static_assert(SCAN_OFF + 4096u * SCAN_W * 4 <= MASK_OFF, "scanline scratch overlaps CRT mask");
_Static_assert(MASK_OFF + MASK_W_MAX * 4 <= SNAP_OFF, "the CRT mask's row would reach the snapshot");
static int grille_level;
static uint32_t grille_w, grille_h, grille_lv;   /* za što je red u memoriji napisan */

void aga_video_set_mask(int level)
{
    grille_level = (level >= 0 && level <= 4) ? level : 0;
    zoom_gen++;
    calib_refresh();
}

/* Grilleov red za ovu geometriju, upisan kad već nije; 0 = sada ništa.
   Njegovi stupci se broje od lijevog ruba slike. */
static int grille_ready(void)
{
    if (!grille_level || dst_w > MASK_W_MAX || !dst_w) return 0;
    if (grille_w == dst_w && grille_h == disp_h && grille_lv == (uint32_t)grille_level) return 1;
    uint32_t *row = (uint32_t *)(fb_va + MASK_OFF);
    uint32_t a = (uint32_t)scan_alpha[grille_level] << 24;     /* crno; bajtovi A,R,G,B kao frameovi */
    uint32_t period = disp_h > 1440 ? 6 : 3, dark = period / 3;
    for (uint32_t x = 0; x < dst_w; x++)
        row[x] = (x % period) >= period - dark ? a : 0;
    grille_w = dst_w; grille_h = disp_h; grille_lv = (uint32_t)grille_level;
    return 1;
}

/* Maskin plane na wordu o, preko slike: neskaliran (bez scalera, bez
   kernela), svaka linija iz tog jednog reda. Vraća word nakon njega. */
#define CTL_UNITY_VC4 (1UL << 4)
#define CTL_UNITY_VC6 (1UL << 15)
static uint32_t mask_plane(uint32_t o)
{
#ifdef AGA_PI5
    return p5_overlay(o, P5_GRILLE, dst_x, dst_y, dst_w, dst_h, fb_phys + MASK_OFF, 0);
#endif
    uint32_t start = o++;                        /* njegov control word zadnji, kao slikin */
    if (hvs_gen == 4) {
        dl_wr(o++, VC4_POS0(dst_x, dst_y));
        dl_wr(o++, (dst_w & 0xfff) | ((dst_h & 0xfff) << 16));          /* POS2: veličina, alpha po pikselu */
    } else {
        dl_wr(o++, POS0_X(dst_x) | POS0_Y(dst_y));
        dl_wr(o++, POS2_ALPHA(0xfff));                                   /* alpha po pikselu */
        dl_wr(o++, POS2_H(dst_h) | POS2_W(dst_w));
    }
    dl_wr(o++, 0xdeadbeefUL);                                            /* POS3 ctx (HVS) */
    dl_wr(o++, 0xc0000000UL | (uint32_t)(fb_phys + MASK_OFF));
    dl_wr(o++, 0xdeadbeefUL);                                            /* PTRCTX0 (HVS) */
    dl_wr(o++, 0);                                                       /* pitch 0: svaka linija isti red */
    dl_wr(start, CTL_VALID | CTL_WORDS(o - start) | (hvs_gen == 4 ? CTL_UNITY_VC4 : CTL_UNITY_VC6)
                 | CTL_ALPHA_EXPAND | CTL_RGB_EXPAND | CTL_FORMAT(FMT_RGBA8888)
                 | CTL_PIXEL_ORDER(hvs_gen == 4 ? ORDER_VC4_ARGB_BYTES : ORDER_BGRA));
    return o;
}

void aga_video_set_scanlines(int level)
{
    scan_pct = (level >= 0 && level <= 4) ? level * 25 : 0;
    apply_crop();                       /* Whole lines fits the picture to them */
    calib_refresh();
}

/* $59En: scanlines for an interlaced screen shown woven, RGB2RTG's
   "Interlaced": its rows are lines of their own, so a dark row goes after
   each one where the display is tall enough - off (0) suits most */
void aga_video_set_laced_scanlines(int level)
{
    lscan_pct = (level >= 0 && level <= 4) ? level * 25 : 0;
    apply_crop();
}

/* $511n: the scanlines' shape, RGB2RTG's (VideoCore.card 1.6 and 1.9):
     0 Even         every Amiga line as dark, also where its display rows are
                    no whole number (4:3 and Fill: 286 lines on 1080 rows are
                    3.78 each) - dark gap one row tall at each line's end, a
                    row as dark as the part of a gap it covers (the default)
     1 Crisp        a whole dark row at the end of each line, some lines a
                    row taller than others (up to 1.115 the only one)
     2 Whole lines  picture fitted to a whole number of rows a line (fit), a
                    little smaller, its shape kept: clean at low resolutions */
void aga_video_set_ntsc_scanlines(int v)
{
    nscan_pct = (v >= 1 && v <= 5) ? (v - 1) * 25 : -1;
    apply_crop();
    calib_refresh();
}

/* 1.119 Pi 3 HVS selective port: scanline strength in 1% steps. */
static int scan_select;
void aga_video_scan_select(int what) { scan_select = what; }
void aga_video_scan_value(int v)
{
    int pct = v < 0 ? 0 : (v > 100 ? 100 : v);
    if (scan_select == 0) scan_pct = pct;
    else if (scan_select == 1) lscan_pct = pct;
    else if (scan_select == 2) nscan_pct = v > 100 ? -1 : pct;
    else if (scan_select == 3) scan_top = (v == 1) ? 1 : 0;
    else return; /* frame blend, Pi4 V3D, CRT fields, fill: not yet supported */
    apply_crop();
    calib_refresh();
}
void aga_video_set_scan_shape(int shape)
{
    scan_shape = (shape >= 0 && shape <= 4 && shape != 3) ? shape : 0;
    apply_crop();
    calib_refresh();
}

/* The image for this geometry, written if not already there; 0 = none now.
   Lines are the rows the plane reads: one Amiga line each, or one woven row
   each on an interlaced screen. */
/* Beam's profile: (1 + cos(2 pi j / 64)) / 2 of 255 for j 0-32, half a line
   from its edge to its middle (the other half mirrors it) */
static const uint8_t beam_w[33] = {
    255, 254, 253, 250, 245, 240, 234, 226, 218, 208, 198, 188, 176, 165, 152, 140,
    128, 115, 103, 90, 79, 67, 57, 47, 37, 29, 21, 15, 10, 5, 2, 1, 0 };
static uint8_t scan_row[4096];         /* scan_ready tamnoća za svaki display red */
static int scan_ready(void)
{
    int pct = scan_pct_now();
    uint32_t lines = src_rows;
    uint32_t shape = (uint32_t)scan_shape | (uint32_t)scan_top << 4;
    if (!pct || dst_h < 2 * lines || dst_h > sizeof scan_row) return 0;
    if ((uint64_t)SCAN_OFF + (uint64_t)dst_h * SCAN_W * 4 > SNAP_OFF) return 0;   /* snapshot crop screena je gore */
    if (mask_rows == dst_h && mask_src == lines && mask_level == (uint32_t)pct && mask_shape == shape)
        return 1;
    uint32_t alpha = ((uint32_t)pct * 255 + 50) / 100;      /* crno; bajtovi A,R,G,B kao frameovi */
    for (uint32_t r = 0; r < dst_h; r++) {
        if (scan_shape == 0) {
            /* Even, counted in 1/dst_h of a line: row r covers [r * lines,
               r * lines + lines), the gap of the line it starts in the last
               `lines` of that line's dst_h - with a whole number of rows a
               line, Crisp's rows exactly */
            uint32_t lo = r * lines, hi = lo + lines;
            uint32_t end = (lo / dst_h + 1) * dst_h, gap = end - lines;
            uint32_t s0 = lo > gap ? lo : gap, e0 = hi < end ? hi : end;
            scan_row[r] = (uint8_t)(e0 > s0 ? (alpha * (e0 - s0) + lines / 2) / lines : 0);
        } else {
            scan_row[r] = 0;
        }
    }
    if (scan_shape != 0) {
        /* line by line, its rows as the scaler shows them (a row belongs to
           the line its middle falls in) */
        for (uint32_t r = 0; r < dst_h; ) {
            uint32_t k = ((2 * r + 1) * lines) / (2 * dst_h), r0 = r;
            while (r < dst_h && ((2 * r + 1) * lines) / (2 * dst_h) == k) r++;
            uint32_t h = r - r0;
            if (SHAPE_BEAM(scan_shape) && h >= 3) {
                /* the cosine at each row's middle, (2i + 1) / 2h of the
                   line, its edge rows at the full strength */
                uint32_t e = beam_w[(32 + h / 2) / h];
                for (uint32_t i = 0; i < h; i++) {
                    uint32_t j = ((2 * i + 1) * 32 + h / 2) / h;
                    if (j > 32) j = 64 - j;
                    scan_row[r0 + i] = (uint8_t)(e ? alpha * beam_w[j] / e : alpha);
                }
            } else {
                /* Crisp: the line's last row - as dark for the line as one
                   row is for a line of average height, so a 3-row line of
                   4:3's 3.78 is no darker than a 4-row one (the same row at
                   every whole step); what passes 255 goes on the row above */
                uint32_t want = (alpha * h * lines + dst_h / 2) / dst_h;
                scan_row[r - 1] = (uint8_t)(want > 255 ? 255 : want);
                if (want > 255 && h >= 2) scan_row[r - 2] = (uint8_t)(want - 255 > 255 ? 255 : want - 255);
            }
        }
    }
    /* Top: slika naopako - svaki gap na početku svoje linije (CRT fields
       zadržava Bottomov, pomaknut sa slikom umjesto toga: show) */
    uint32_t *m = (uint32_t *)(fb_va + SCAN_OFF);
    for (uint32_t r = 0; r < dst_h; r++) {
        uint32_t v = (uint32_t)scan_row[scan_top == 1 ? dst_h - 1 - r : r] << 24;
        for (int x = 0; x < SCAN_W; x++) *m++ = v;
    }
    mask_rows = dst_h; mask_src = lines; mask_level = (uint32_t)pct; mask_shape = shape;
    return 1;
}

/* The scanline plane at word o, over the picture, scaled across only (needs
   no line buffer). Returns the word after it. */
static uint32_t scan_plane(uint32_t o)
{
#ifdef AGA_PI5
    struct p5_plane p = { P5_SCANLINES, CTL_FORMAT(FMT_RGBA8888) | CTL_PIXEL_ORDER(ORDER_BGRA),
                          dst_x, dst_y, dst_w, dst_h, SCAN_W, dst_h, SCAN_W * 4, fb_phys + SCAN_OFF,
                          ((uint32_t)SCAN_W << 16) / dst_w, 0 };
    return p5_plane(o, &p);
#endif
    uint32_t start = o++;                        /* its control word last, like the picture's */
    if (hvs_gen == 4) {
        dl_wr(o++, VC4_POS0(dst_x, dst_y));
        dl_wr(o++, VC4_POS1(dst_w, dst_h));
        dl_wr(o++, (SCAN_W & 0xfff) | ((dst_h & 0xfff) << 16));        /* POS2: veličina sourcea, alpha po pikselu */
    } else {
        dl_wr(o++, POS0_X(dst_x) | POS0_Y(dst_y));
        dl_wr(o++, POS2_ALPHA(0xfff));                                   /* alpha per pixel */
        dl_wr(o++, POS1_H(dst_h) | POS1_W(dst_w));
        dl_wr(o++, POS2_H(dst_h) | POS2_W(SCAN_W));
    }
    dl_wr(o++, 0xdeadbeefUL);                                            /* POS3 ctx (HVS) */
    dl_wr(o++, 0xc0000000UL | (uint32_t)(fb_phys + SCAN_OFF));
    dl_wr(o++, 0xdeadbeefUL);                                            /* PTRCTX0 (HVS) */
    dl_wr(o++, SCAN_W * 4);                                              /* pitch */
    dl_wr(o++, ((((uint32_t)SCAN_W << 16) / dst_w) << 8) | PPF_SCALER | PPF_PHASE);   /* poprijeko */
    for (int i = 0; i < 4; i++) dl_wr(o++, KERNEL_WORD);                /* bilo koji: redovi su ravni */
    dl_wr(start, CTL_VALID | CTL_WORDS(o - start) | CTL_ALPHA_EXPAND | CTL_RGB_EXPAND
                 | CTL_FORMAT(FMT_RGBA8888) | CTL_PIXEL_ORDER(hvs_gen == 4 ? ORDER_VC4_ARGB_BYTES : ORDER_BGRA)
                 | CTL_SCL(SCL_H_PPF_V_NONE));
    return o;
}

/* The picture check (1.114, the Pi 3's dark HDMI picture with lines):
   what build_list wrote into the plane, word by word, mine = 0 for the
   HVS's own words and for the frame pointer a flip changes. hvs_check
   reads the live list back against it, and the scaling kernels too.
   Cheap as hell. */
#define BL_MAX 24
static uint32_t bl_want[BL_MAX], bl_ctl, bl_n, bl_block;
static uint8_t  bl_mine[BL_MAX];
static uint32_t hvs_rebuilds;

/* Build my display list in the block that is not live: one scaled plane,
   plus the scanlines over it when they are on, and the CRT mask over both. */
static int osd_pl_on;                         /* the menu plane, below */
static uint32_t osd_plane(uint32_t o);
static void build_list(uint32_t block, uintptr_t frame_phys)
{
    uint32_t o = block + 1;
#ifdef AGA_PI5
    {
        struct p5_plane p = { P5_PICTURE, CTL_FORMAT(FMT_RGBA8888) | CTL_PIXEL_ORDER(ORDER_BGRA) | P5_OPAQUE,
                              dst_x, dst_y, dst_w, dst_h, crop_w, src_rows, src_pitch, frame_phys + crop_off,
                              scale_x, scale_y };
        uint32_t d[P5_MAX_WORDS];
        uint8_t own[P5_MAX_WORDS];
        uint32_t n = p5_words(&p, d, own);
        for (uint32_t i = 1; i < n; i++) { bl_want[i - 1] = d[i]; bl_mine[i - 1] = own[i]; dl_wr(block + i, d[i]); }
        bl_ctl = d[0];
        o = block + n;
    }
#else
    #define BLW(v, mine) do { uint32_t v_ = (v); uint32_t i_ = o - block - 1; \
        if (i_ < BL_MAX) { bl_want[i_] = v_; bl_mine[i_] = (mine); } dl_wr(o++, v_); } while (0)
    if (hvs_gen == 4) {
        BLW(VC4_POS0(dst_x, dst_y), 1);                               /* POS0: x, y, alpha */
        BLW(VC4_POS1(dst_w, dst_h), 1);                               /* scaled destination size */
        BLW(VC4_POS2(crop_w, src_rows), 1);                           /* source size, alpha mode */
    } else {
        BLW(POS0_X(dst_x) | POS0_Y(dst_y), 1);                           /* POS0 */
        BLW(POS2_ALPHA_FIXED | POS2_ALPHA(0xfff), 1);                    /* POS1 (alpha, VC6) */
        BLW(POS1_H(dst_h) | POS1_W(dst_w), 1);                           /* skalirana veličina odredišta */
        BLW(POS2_H(src_rows) | POS2_W(crop_w), 1);                       /* veličina sourcea */
    }
    BLW(0xdeadbeefUL, 0);                                            /* POS3 ctx (HVS) */
    ptr0_word = o;
    BLW(0xc0000000UL | (uint32_t)(frame_phys + crop_off), 0);        /* PTR0: prikazani dio */
    BLW(0xdeadbeefUL, 0);                                            /* PTRCTX0 (HVS) */
    BLW(src_pitch, 1);                                               /* pitch: a field alone skips rows */
    BLW(0, 1);                                                       /* LBM base: the only plane */
    BLW((scale_x << 8) | PPF_SCALER | PPF_PHASE, 1);                 /* PPF0 horizontal */
    BLW((scale_y << 8) | PPF_SCALER | PPF_PHASE, 1);                 /* PPF1 vertical */
    BLW(0, 0);                                                       /* scratch (HVS) */
    BLW(KERNEL_WORD, 1);                            /* kerneli: HPPF plane 0 (poprijeko) */
    BLW(KERNEL_WORD + KERNEL_WORDS, 1);             /* VPPF plane 0 (po visini) */
    BLW(KERNEL_WORD, 1);                            /* plane 1, RGB ih ne koristi */
    BLW(KERNEL_WORD + KERNEL_WORDS, 1);
    #undef BLW
#endif
    bl_n = o - block - 1;
    bl_block = block;
#ifndef AGA_PI5
    bl_ctl = CTL_VALID | CTL_WORDS(o - block) | CTL_ALPHA_EXPAND | CTL_RGB_EXPAND
           | CTL_FORMAT(FMT_RGBA8888) | CTL_PIXEL_ORDER(hvs_gen == 4 ? ORDER_VC4_ARGB_BYTES : ORDER_BGRA);
#endif
    dl_wr(block, bl_ctl);
    if (scan_ready()) o = scan_plane(o);
    if (grille_ready()) o = mask_plane(o);
    if (osd_pl_on) o = osd_plane(o);      /* the menu, on top of everything */
    dl_wr(o++, LIST_END);
    hvs_rebuilds++;
}


/* Dužina plane liste u wordovima (0 ako ne izgleda kao jedna). */
static uint32_t list_len(uint32_t start)
{
    uint32_t n = 0;
    for (;;) {
        uint32_t ctl = dl_rd(start + n);
        if (ctl == LIST_END) return n;
        if (!(ctl & CTL_VALID)) return 0;
        uint32_t words = (ctl >> 24) & 0x3f;
        if (words == 0 || n + words > 0x70) return 0;
        n += words;
    }
}

/* Geometry of a list's first plane (the RTG screen): where screen pixel
   (0,0) lands on the display, and its scale (16.16 display px per screen px). */
static void base_plane_geometry(uint32_t start, int *ox, int *oy, uint32_t *sx, uint32_t *sy, uint32_t *modew)
{
    uint32_t ctl = dl_rd(start);
    uint32_t pos0 = dl_rd(start + 1);
    *sx = *sy = 0x10000; *modew = disp_w;
    if (hvs_gen == 4) {
        /* VC4: POS0 = x | y<<12 | alpha; unity lists are POS0, POS2, scaled
           ones POS0, POS1(dst), POS2(src); unity flag is bit 4 */
        *ox = pos0 & 0xfff; *oy = (pos0 >> 12) & 0xfff;
        if (ctl & VC4_CTL_UNITY) {
            *modew = dl_rd(start + 2) & 0xfff;
        } else {
            uint32_t dst = dl_rd(start + 2), src = dl_rd(start + 3);
            uint32_t dw = dst & 0xffff, dh = (dst >> 16) & 0xffff;
            uint32_t sw = src & 0xfff, sh = (src >> 16) & 0xfff;
            if (sw && sh && dw && dh) { *sx = (dw << 16) / sw; *sy = (dh << 16) / sh; *modew = sw; }
        }
        return;
    }
    *ox = pos0 & 0x2fff; *oy = (pos0 >> 16) & 0x2fff;
    if (ctl & (1UL << 15)) {                         /* UNITY: POS0, POS1(alpha), POS2(veličina) */
        uint32_t pos2 = dl_rd(start + 3);
        *modew = pos2 & 0x3fff;
    } else {                                         /* scaled: POS0, POS1(alpha), POS1(dst), POS2(src) */
        uint32_t dst = dl_rd(start + 3), src = dl_rd(start + 4);
        uint32_t dw = dst & 0xffff, dh = (dst >> 16) & 0xffff;
        uint32_t sw = src & 0x3fff, sh = (src >> 16) & 0x3fff;
        if (sw && sh && dw && dh) { *sx = (dw << 16) / sw; *sy = (dh << 16) / sh; *modew = sw; }
    }
}

/* Windowed: cijeli frame u windowu - woven framea njegovo vlastito field */
static uint32_t win_off(void) { return frame_woven ? (uint32_t)frame_row * AGA_OUT_W * 4 : 0; }

/* Windowed: copy the live RTG list, insert my plane after its first (so the
   mouse pointer stays on top), scaled into the window rectangle. The copy
   is read with dl_rd: it is the list on screen until the geometry changes -
   a page flip rewrites PTR0 alone - so one word that read as another would
   sit wrong for the whole game. */
static void build_windowed_list(uint32_t block, uint32_t base, uintptr_t frame_phys, int wx, int wy, int ww, int wh)
{
#ifdef AGA_PI5     /* a window on a real Amiga's screen: never in Pi4000 */
    build_list(block, frame_phys);
    return;
#endif
    uint32_t n = list_len(base);
    int ox, oy; uint32_t sx, sy, modew;
    base_plane_geometry(base, &ox, &oy, &sx, &sy, &modew);
    uint32_t first = (dl_rd(base) >> 24) & 0x3f;
    /* window rectangle u display pikselima */
    int dx = ox + (int)(((int64_t)wx * sx) >> 16);
    int dy = oy + (int)(((int64_t)wy * sy) >> 16);
    int dw = (int)(((int64_t)ww * sx) >> 16);
    int dh = (int)(((int64_t)wh * sy) >> 16);
    if (dw < 16) dw = 16;
    if (dh < 16) dh = 16;
    if (dx < 0) dx = 0;
    if (dy < 0) dy = 0;
    if (dx + dw > (int)disp_w) dw = (int)disp_w - dx;
    if (dy + dh > (int)disp_h) dh = (int)disp_h - dy;
    if (dw < 16 || dh < 16) { build_list(block, frame_phys); return; }
    uint32_t scx = (0x10000u * AGA_OUT_W) / (uint32_t)dw;
    uint32_t scy = (0x10000u * AGA_OUT_H) / (uint32_t)dh;

    uint32_t o = block;
    for (uint32_t i = 0; i < first; i++) dl_wr(o++, dl_rd(base + i));      /* RTG screen plane */
    uint32_t plane = o++;
    if (hvs_gen == 4) {
        dl_wr(o++, VC4_POS0(dx, dy));
        dl_wr(o++, VC4_POS1(dw, dh));
        dl_wr(o++, VC4_POS2(AGA_OUT_W, AGA_OUT_H));
    } else {
        dl_wr(o++, POS0_X(dx) | POS0_Y(dy));
        dl_wr(o++, POS2_ALPHA_FIXED | POS2_ALPHA(0xfff));
        dl_wr(o++, POS1_H(dh) | POS1_W(dw));
        dl_wr(o++, POS2_H(AGA_OUT_H) | POS2_W(AGA_OUT_W));
    }
    dl_wr(o++, 0xdeadbeefUL);
    ptr0_word = o;
    /* woven frame: njegov vlastiti field, svaki drugi red (win_off, present) */
    dl_wr(o++, 0xc0000000UL | (uint32_t)(frame_phys + win_off()));
    dl_wr(o++, 0xdeadbeefUL);
    dl_wr(o++, AGA_OUT_W * 4 * (frame_woven ? 2 : 1));
    dl_wr(o++, 8 * modew + 1024);                       /* LBM: nakon RTG plane i njezina mouse pointera */
    dl_wr(o++, (scx << 8) | PPF_SCALER | PPF_PHASE);
    dl_wr(o++, (scy << 8) | PPF_SCALER | PPF_PHASE);
    dl_wr(o++, 0);
    dl_wr(o++, KERNEL_WORD); dl_wr(o++, KERNEL_WORD + KERNEL_WORDS);    /* poprijeko, po visini (kao build_list) */
    dl_wr(o++, KERNEL_WORD); dl_wr(o++, KERNEL_WORD + KERNEL_WORDS);
    dl_wr(plane, CTL_VALID | CTL_WORDS(o - plane) | CTL_ALPHA_EXPAND | CTL_RGB_EXPAND
               | CTL_FORMAT(FMT_RGBA8888) | CTL_PIXEL_ORDER(hvs_gen == 4 ? ORDER_VC4_ARGB_BYTES : ORDER_BGRA));
    for (uint32_t i = first; i < n; i++) dl_wr(o++, dl_rd(base + i));     /* mouse pointer, overlayevi */
    dl_wr(o++, LIST_END);
}

static int win_mode, win_x, win_y, win_w, win_h;
static int cur_is_windowed, cur_x, cur_y, cur_w, cur_h;
static int cur_black;       /* live list = empty one (RGB port only) */
/* FRF standalone runs native AGA without PiStorm's sandbox flag.
 * OSD input is valid whenever a real native AGA framebuffer is being
 * presented, independent of whether agaboot entered a sandbox. */
static volatile uint32_t frf_osd_native_video_active;
int aga_osd_keyboard_active(void)
{
    /* BM-Amiga: F11/F12 work whenever the video output runs - not only while
       a frame counts as "native AGA" (that flips on the Kickstart screen and
       swallowed the hotkeys). */
    (void)frf_osd_native_video_active;
    return video_ok;
}

/* Native game output owns HDMI until an explicit P96/ASL yield.
   Unexpected P96 page flips during native activity must not stall presents. */

/* v0.8.4: the diagnostic HUD is part of FINAL FRAME COMPOSITION, not an
   asynchronous write to a page that may already be on HDMI.  show_frame()
   calls this only after the Pi 3 HVS active-list check has proved that the
   page is not being scanned, and immediately before queuing the alternate
   display list for the next HDMI frame boundary. */
static void ovl_draw(uint32_t *dst);
static volatile int ovl_on;              /* defined with the overlay, below */
static void osd_render(uint32_t *dst, int woven);
static void osd_plane_update(void);
static int osd_enabled(void);
static int menu_on_screen(void);   /* v1.58: the menu or a message (not the Monitor digits) */
static void hud_compose(uintptr_t frame_phys)
{
    if (frame_phys < fb_phys || frame_phys >= fb_phys + 3u * FB_BYTES) return;
    uintptr_t off = frame_phys - fb_phys;
    if (off % FB_BYTES) return;
    uint32_t *dst=(uint32_t *)(fb_va + off);
    osd_render(dst,frame_woven);
    if(!frame_woven && ovl_on)ovl_draw(dst);   /* the diagnostic digits only when asked for */
}

/* Pi4000: the menu is always visible. While the Amiga shows no pictures -
   before its first one, or standing still (Shift+F11 pause, a hang) -
   core 2 puts the menu on the screen itself (aga_osd_early_service). */
static volatile int osd_amiga_shown;           /* core 3 presented a picture */
volatile uint64_t bm_m68k_start_tick;           /* start.c: when the 68k began */
static volatile uint32_t show_lock;            /* core 2 and core 3 in show_frame */
static volatile uint32_t flip_drops;           /* v1.16: presents dropped, the last list not latched yet (log) */
uint32_t aga_video_flip_drops(void) { return flip_drops; }
static void show_frame_nl(uintptr_t frame_phys, int compose_hud);
static int show_dropped;                        /* the last show_frame left its frame out */
static volatile uint64_t last_present_t;        /* core 3 last offered a frame */
static uintptr_t last_phys;                     /* core 3's last page, and when */
static volatile uint64_t last_show_t;
static void show_frame(uintptr_t frame_phys, int compose_hud)
{
    while (__atomic_exchange_n(&show_lock, 1u, __ATOMIC_ACQUIRE)) __asm__ volatile("yield");
    show_frame_nl(frame_phys, compose_hud);
    last_phys = frame_phys;
    uint64_t t; __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(t));
    __atomic_store_n(&last_show_t, t, __ATOMIC_RELEASE);
    __atomic_store_n(&show_lock, 0u, __ATOMIC_RELEASE);
}
static void show_frame_nl(uintptr_t frame_phys, int compose_hud)
{
    {   /* v1.11: the first start makes the data partition with its progress
           strip on the start picture - the chipset's (still empty) frames
           must not replace it before that is done */
        extern int bm_first_start_busy(void);
        if (bm_first_start_busy()) return;
    }
    {   /* the splash is replaced from here on */
        extern void frf_boot_splash_done(void);
        frf_boot_splash_done();
    }
    uint32_t live = reg_rd(REG_DISPLIST1);
    if (aga_program_mode && cur_list &&
        live != LIST_A && live != LIST_B && !aga_program_rtg_yield) {
        /* P96 may flip its desktop list in the background of a native
           game. Remember that list for return, but do not display it. */
        saved_list = live;
    }
    int same_geometry = cur_is_windowed == win_mode && cur_x == win_x && cur_y == win_y && cur_w == win_w && cur_h == win_h
                        && cur_zoom_gen == zoom_gen;
    if (cur_list && live == cur_list && same_geometry && !cur_black) {
        /* Tear-free page flip, Pi 3 (VC4) and since v1.16 Pi 4 (VC6) too.

           The old fast path rewrote PTR0 in the display list that the HVS
           was already scanning. The HVS reads the list's words every line,
           so frame N showed above the write point and N+1 below it. A
           static picture or a vertical scroll hid that; a sideways scroll
           showed it as a split, jerking picture - Turrican's levels on the
           Pi 400, while its intro (scrolling up) was smooth (2026-12-10). And
           HDMI sync steers every present to the middle of the picture, so
           the split sat there all the time.

           Never touch a pending or active list. If the previous requested
           list has not latched yet, keep showing it and drop this present;
           triple buffering prevents the renderer from immediately drawing
           over the page currently being scanned. */
        uint32_t block = (cur_list == LIST_A) ? LIST_B : LIST_A;
        uint32_t active = reg_rd(REG_DISPLACT1);
        static int drop_run;   /* VC6: should DISPLACT1 not follow, never drop more than two in a row */
        /* v1.26, VC6: wait for the latch (at most one refresh) instead of
           dropping. A dropped page sends the renderer on to the third page -
           the one the HVS is still scanning - and a Pi 4 draws a whole frame
           in about 6 ms, faster than the scan. That page then lost the menu
           (composed only here) below the beam: with the menu open the Pi 400
           flickered every time present and refresh drifted across each
           other (2026-12-10, since v1.25 lets them drift). Core 3 has the
           time - about 6 ms of work per 20 ms frame. */
        /* v1.56: no longer waited for on a plain picture. The wait held core 3
           until the next HDMI refresh, so the chipset could never finish more
           frames than the screen shows: an NTSC picture (59.3 frames) on a
           50 Hz screen ran at 50 frames - the whole emulated machine at 84%,
           and the HDMI sound, made from emulated time, ran dry 3-4 times a
           second (issue #27: AmigaVision switched to NTSC, the MOD crackled).
           Now the frame is left out and the chipset draws the next one into
           the same page again (aga_keep_render_page): never into the page
           being scanned, which is what the wait was for. A woven frame (two
           pages as one) cannot be kept that way and still waits. */
        /* v1.58: a woven frame no longer waits either, unless the menu is
           open. Woven is one page only (page 0, both fields) - the chipset
           draws into the page that is shown anyway, so leaving a frame out
           cannot hand it a wrong page. The wait held an NTSC interlace
           screen on a 50 Hz HDMI output to 50 frames: the Amiga at 84 %
           and the HDMI sound running dry 3-4 times a second (issue #27:
           AmigaVision's NTSC menu, log: 50 frames, none left out, gap
           30 ms, 3-4 dropouts a second - its Workbench, not interlaced,
           59-60 frames and clean). With the menu or a message on screen it
           still waits: they are composed into the shown page here (v1.26).
           The Monitor digits are not drawn on a woven picture. */
        if (active == block && hvs_gen != 4 && frame_woven && menu_on_screen() && !osd_plane_ok() && wait_latched(cur_list, 25000)) active = reg_rd(REG_DISPLACT1);
        if (active == block && (hvs_gen == 4 || drop_run < 2)) { drop_run++; flip_drops++; show_dropped = 1; return; }
        drop_run = 0;

        /* The current HDMI refresh is now committed to cur_list. The
           completed render page is still a back buffer; compose the HUD
           here, at the END of frame production, before the alternate list
           can make the page visible on the next refresh. */
        if (compose_hud) hud_compose(frame_phys);
        osd_plane_update();

        if (win_mode && list_len(saved_list) > 0)
            build_windowed_list(block, saved_list, frame_phys, win_x, win_y, win_w, win_h);
        else
            build_list(block, frame_phys);
        reg_wr(REG_DISPLIST1, block);   /* latched at display frame start */
        cur_list = block;
        return;
    }
    /* someone else's list is live: remember it to hand back / build on */
    if (live != LIST_A && live != LIST_B) saved_list = live;
    if (hvs_gen == 4) {                       /* VC6 pointer probe counters su ovdje slobodni */
        aga_diag_set(AGA_D_PTR_IN_LIST, saved_list);
        aga_diag_set(AGA_D_PTR_IN_PLANES, list_len(saved_list));
        aga_diag_set(AGA_D_PTR_IN_CTL, dl_peek(saved_list));
        aga_diag_set(AGA_D_PTR_IN_POS0, dl_peek(saved_list + 1));
        aga_diag_set(AGA_D_PTR_IN_IMAGE, dl_peek(saved_list + 4));
    }
    if (AGA_PROBES_ON && !cur_list) ptr_probe(saved_list, AGA_D_PTR_IN_LIST);   /* the pointer as it was found */
    if (AGA_PI3_BUILD && AGA_PROBES_ON && !dl_borrowed) dl_map_log("[AGA] dlist@show");
    dl_borrow();            /* before the first write into words that are not mine */
    uint32_t block = (cur_list == LIST_A) ? LIST_B : LIST_A;
    /* two rebuilds in one display frame would write into the list the HVS
       is still scanning; wait for it to move to the current one first */
    if (AGA_PI3_BUILD && cur_list && reg_rd(REG_DISPLACT1) == block) wait_latched(cur_list, 25000);
    if (compose_hud) hud_compose(frame_phys);
    osd_plane_update();
    if (win_mode && list_len(saved_list) > 0)
        build_windowed_list(block, saved_list, frame_phys, win_x, win_y, win_w, win_h);
    else
        build_list(block, frame_phys);
    reg_wr(REG_DISPLIST1, block);
    cur_list = block;
    cur_black = 0;
    cur_is_windowed = win_mode; cur_x = win_x; cur_y = win_y; cur_w = win_w; cur_h = win_h;
    cur_zoom_gen = zoom_gen;
}

static void show(uintptr_t frame_phys)
{
    show_frame(frame_phys, 0);
}

/* RGB port only: HDMI black for the game. My list is the empty one then -
   just the end word - and with no plane the HVS shows its background, the
   black the letterbox bars have always been. Same switch as show() (block
   not live, Pi 3 latch wait), so hide() hands the driver's list back after,
   the same as for a picture. */
static void show_black(void)
{
    uint32_t live = reg_rd(REG_DISPLIST1);
    if (cur_black && cur_list && live == cur_list) return;
    if (live != LIST_A && live != LIST_B) saved_list = live;
    dl_borrow();
    uint32_t block = (cur_list == LIST_A) ? LIST_B : LIST_A;
    if (AGA_PI3_BUILD && cur_list && reg_rd(REG_DISPLACT1) == block) wait_latched(cur_list, 25000);
    dl_wr(block, LIST_END);
    reg_wr(REG_DISPLIST1, block);
    cur_list = block;
    cur_black = 1;
}

static void hide(void)
{
    if (!cur_list) return;
    uint32_t live = reg_rd(REG_DISPLIST1);
    /* Hand the driver's list back whenever mine was the one shown. Used to
       be conditional on the register reading back my address, and a Pi 3
       stayed black after the first game it ever displayed (2026-09-14) - a
       read that does not match must not leave the HVS on a plane whose
       frame is about to stop. Only a live list that is neither of mine (the
       driver re-panned meanwhile) is left alone. */
    if (live == cur_list || live == LIST_A || live == LIST_B) reg_wr(REG_DISPLIST1, saved_list);
    aga_diag_log(live == cur_list ? "[AGA] HVS: handed the driver's list back" : "[AGA] HVS: live list was not ours at hide");
    if (hvs_gen == 4) {
        aga_diag_set(AGA_D_PTR_OUT_LIST, live);
        aga_diag_set(AGA_D_PTR_OUT_PLANES, list_len(saved_list));
        aga_diag_set(AGA_D_PTR_OUT_CTL, dl_peek(saved_list));
        aga_diag_set(AGA_D_PTR_OUT_POS0, dl_peek(saved_list + 1));
        aga_diag_set(AGA_D_PTR_OUT_IMAGE, dl_peek(saved_list + 4));
        int r = fw_blank(0);
        aga_diag_set(AGA_D_PTR_NOW_LIST, reg_rd(REG_DISPLIST1));
        aga_diag_set(AGA_D_PTR_NOW_PLANES, (uint32_t)r);
        aga_diag_log(r < 0 ? "[AGA] HVS: firmware unblank failed" : "[AGA] HVS: firmware unblank sent");
    }
    cur_list = 0;
    cur_black = 0;
    /* Only after the HVS is scanning the driver's list again, never while
       it is still walking mine. This used to be a comment and no wait: on
       the Pi 3 the restored words are garbage, the scaler parses them for
       the rest of the frame, hangs, never reaches the frame start where it
       latches the new address - black desktop, line counter frozen. */
    if (AGA_PI3_BUILD) {
        uint64_t t0 = cnt_now();
        int ok = wait_latched(saved_list, 60000);
        uint64_t f; __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
        aga_diag_set(AGA_D_WATCH_LATCH_US, (uint32_t)(((cnt_now() - t0) * 1000000u) / f));
        aga_diag_log(ok ? "[AGA] HVS: driver's list latched, ours released" : "[AGA] HVS: driver's list NOT latched in 60 ms");
    }
    dl_return();
    if (AGA_PROBES_ON) ptr_probe(reg_rd(REG_DISPLIST1), AGA_D_PTR_OUT_LIST);      /* the pointer as it was left */
    if (AGA_PI3_BUILD && AGA_PROBES_ON) {
        dl_map_log("[AGA] dlist@hide");
        dl_words_log("[AGA] handed-back words", saved_list);
        watch_arm();
    }
}

/* Sandbox leave / watchdog park. The loop stops presenting, but nothing
   told the HVS to stop SHOWING - so the last frame stayed on top of the
   desktop. Nobody noticed while the last frame was always a hidden one; the
   moment the overlay made it a black frame with digits, a machine that had
   left the sandbox cleanly looked wedged, counters frozen at whatever they
   read on the way out. */
void aga_video_hide(void)
{
    if (!video_ok) return;
    snap_take();            /* the game's last picture, before the next session draws over the pages */
    crop_auto_reset(&autow);    /* the next game's window is its own */
    hsync_park();               /* v1.118: leave stable adjusted porch for next game */
    if (zoom_mode == 4) apply_crop();
    hide();
}

/* Live read, from the diag dump path: whatever the HVS is scanning right
   now, sandbox or not. Run agastat with the pointer invisible and these
   counters are the state on screen. Reads only. */
void aga_video_probe_pointer(void)
{
    if (video_ok) ptr_probe(reg_rd(REG_DISPLIST1), AGA_D_PTR_NOW_LIST);
}
volatile int aga_overlay_idle = 0;   /* pokaži overlay na praznoj plane dok sandbox miruje */

/* Zove se iz chipset loopa (core 3) jednom po završenom frameu. */
void aga_video_set_window(int mode, int x, int y, int w, int h)
{
    win_mode = mode; win_x = x; win_y = y; win_w = w; win_h = h;
}

/* ---- OSD i monitor line (1.121) -------------------------------------------
 * Ctrl + Alt + Help u igri (ili u System wide) otvara mali menu preko slike:
 * RTG Image postavke koje mijenjaju kako igra izgleda, live, bez AmigaOS-a -
 * kernel vidi tipke kako ih igra čita iz CIA-A serial registra (aga_glue.c
 * aga_cia_read, core 0) i zadržava ih od igre dok je menu otvoren. Up/Down
 * bira liniju, Left/Right je mijenja, Return na "Save for this game" zamoli
 * agaboot da sačuva sliku kao tu igrinu (čita se kroz aga_diag.c SEL_OSD kad
 * igra završi), Esc ili Help zatvara. Postavke se mijenjaju kroz iste
 * funkcije kao agabootovi control wordovi, pa sljedeća igra opet počinje sa
 * svojom slikom, osim ako je ova sačuvana.
 *
 * Monitor line: SoC temperatura i frameovi prikazani u sekundi, gore desno,
 * zeleno, žuto pri firmwareovom soft temperature limitu, crveno dok je
 * throttled ili under-voltage. Firmwareove brojke, čita ih core 3 svake dvije
 * sekunde s vlastitim bufferom; samo monitor, ništa se njime ne mijenja.
 *
 * Crta se u frame kao debug znamenke: font piksel je dva hires stupca po
 * jednoj liniji (dva reda woven framea), unutar dijela framea na ekranu.
 * Font je moj vlastiti 5 x 7. */
/* The menu's font: 8 x 8, ASCII 0x20-0x7E, one font pixel = one hires
   column by one line - the size Topaz has on a Workbench screen. Glyphs:
   Daniel Hepper's font8x8_basic (public domain, after IBM's public-domain
   VGA font), rows top down, most significant bit = leftmost pixel. */
static const uint8_t osd_font[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},   /* ' ' */
    {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00},   /* '!' */
    {0x6C,0x6C,0x00,0x00,0x00,0x00,0x00,0x00},   /* '"' */
    {0x6C,0x6C,0xFE,0x6C,0xFE,0x6C,0x6C,0x00},   /* '#' */
    {0x30,0x7C,0xC0,0x78,0x0C,0xF8,0x30,0x00},   /* '$' */
    {0x00,0xC6,0xCC,0x18,0x30,0x66,0xC6,0x00},   /* '%' */
    {0x38,0x6C,0x38,0x76,0xDC,0xCC,0x76,0x00},   /* '&' */
    {0x60,0x60,0xC0,0x00,0x00,0x00,0x00,0x00},   /* "'" */
    {0x18,0x30,0x60,0x60,0x60,0x30,0x18,0x00},   /* '(' */
    {0x60,0x30,0x18,0x18,0x18,0x30,0x60,0x00},   /* ')' */
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00},   /* '*' */
    {0x00,0x30,0x30,0xFC,0x30,0x30,0x00,0x00},   /* '+' */
    {0x00,0x00,0x00,0x00,0x00,0x30,0x30,0x60},   /* ',' */
    {0x00,0x00,0x00,0xFC,0x00,0x00,0x00,0x00},   /* '-' */
    {0x00,0x00,0x00,0x00,0x00,0x30,0x30,0x00},   /* '.' */
    {0x06,0x0C,0x18,0x30,0x60,0xC0,0x80,0x00},   /* '/' */
    {0x7C,0xC6,0xCE,0xDE,0xF6,0xE6,0x7C,0x00},   /* '0' */
    {0x30,0x70,0x30,0x30,0x30,0x30,0xFC,0x00},   /* '1' */
    {0x78,0xCC,0x0C,0x38,0x60,0xCC,0xFC,0x00},   /* '2' */
    {0x78,0xCC,0x0C,0x38,0x0C,0xCC,0x78,0x00},   /* '3' */
    {0x1C,0x3C,0x6C,0xCC,0xFE,0x0C,0x1E,0x00},   /* '4' */
    {0xFC,0xC0,0xF8,0x0C,0x0C,0xCC,0x78,0x00},   /* '5' */
    {0x38,0x60,0xC0,0xF8,0xCC,0xCC,0x78,0x00},   /* '6' */
    {0xFC,0xCC,0x0C,0x18,0x30,0x30,0x30,0x00},   /* '7' */
    {0x78,0xCC,0xCC,0x78,0xCC,0xCC,0x78,0x00},   /* '8' */
    {0x78,0xCC,0xCC,0x7C,0x0C,0x18,0x70,0x00},   /* '9' */
    {0x00,0x30,0x30,0x00,0x00,0x30,0x30,0x00},   /* ':' */
    {0x00,0x30,0x30,0x00,0x00,0x30,0x30,0x60},   /* ';' */
    {0x18,0x30,0x60,0xC0,0x60,0x30,0x18,0x00},   /* '<' */
    {0x00,0x00,0xFC,0x00,0x00,0xFC,0x00,0x00},   /* '=' */
    {0x60,0x30,0x18,0x0C,0x18,0x30,0x60,0x00},   /* '>' */
    {0x78,0xCC,0x0C,0x18,0x30,0x00,0x30,0x00},   /* '?' */
    {0x7C,0xC6,0xDE,0xDE,0xDE,0xC0,0x78,0x00},   /* '@' */
    {0x30,0x78,0xCC,0xCC,0xFC,0xCC,0xCC,0x00},   /* 'A' */
    {0xFC,0x66,0x66,0x7C,0x66,0x66,0xFC,0x00},   /* 'B' */
    {0x3C,0x66,0xC0,0xC0,0xC0,0x66,0x3C,0x00},   /* 'C' */
    {0xF8,0x6C,0x66,0x66,0x66,0x6C,0xF8,0x00},   /* 'D' */
    {0xFE,0x62,0x68,0x78,0x68,0x62,0xFE,0x00},   /* 'E' */
    {0xFE,0x62,0x68,0x78,0x68,0x60,0xF0,0x00},   /* 'F' */
    {0x3C,0x66,0xC0,0xC0,0xCE,0x66,0x3E,0x00},   /* 'G' */
    {0xCC,0xCC,0xCC,0xFC,0xCC,0xCC,0xCC,0x00},   /* 'H' */
    {0x78,0x30,0x30,0x30,0x30,0x30,0x78,0x00},   /* 'I' */
    {0x1E,0x0C,0x0C,0x0C,0xCC,0xCC,0x78,0x00},   /* 'J' */
    {0xE6,0x66,0x6C,0x78,0x6C,0x66,0xE6,0x00},   /* 'K' */
    {0xF0,0x60,0x60,0x60,0x62,0x66,0xFE,0x00},   /* 'L' */
    {0xC6,0xEE,0xFE,0xFE,0xD6,0xC6,0xC6,0x00},   /* 'M' */
    {0xC6,0xE6,0xF6,0xDE,0xCE,0xC6,0xC6,0x00},   /* 'N' */
    {0x38,0x6C,0xC6,0xC6,0xC6,0x6C,0x38,0x00},   /* 'O' */
    {0xFC,0x66,0x66,0x7C,0x60,0x60,0xF0,0x00},   /* 'P' */
    {0x78,0xCC,0xCC,0xCC,0xDC,0x78,0x1C,0x00},   /* 'Q' */
    {0xFC,0x66,0x66,0x7C,0x6C,0x66,0xE6,0x00},   /* 'R' */
    {0x78,0xCC,0xE0,0x70,0x1C,0xCC,0x78,0x00},   /* 'S' */
    {0xFC,0xB4,0x30,0x30,0x30,0x30,0x78,0x00},   /* 'T' */
    {0xCC,0xCC,0xCC,0xCC,0xCC,0xCC,0xFC,0x00},   /* 'U' */
    {0xCC,0xCC,0xCC,0xCC,0xCC,0x78,0x30,0x00},   /* 'V' */
    {0xC6,0xC6,0xC6,0xD6,0xFE,0xEE,0xC6,0x00},   /* 'W' */
    {0xC6,0xC6,0x6C,0x38,0x38,0x6C,0xC6,0x00},   /* 'X' */
    {0xCC,0xCC,0xCC,0x78,0x30,0x30,0x78,0x00},   /* 'Y' */
    {0xFE,0xC6,0x8C,0x18,0x32,0x66,0xFE,0x00},   /* 'Z' */
    {0x78,0x60,0x60,0x60,0x60,0x60,0x78,0x00},   /* '[' */
    {0xC0,0x60,0x30,0x18,0x0C,0x06,0x02,0x00},   /* '\\' */
    {0x78,0x18,0x18,0x18,0x18,0x18,0x78,0x00},   /* ']' */
    {0x10,0x38,0x6C,0xC6,0x00,0x00,0x00,0x00},   /* '^' */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF},   /* '_' */
    {0x30,0x30,0x18,0x00,0x00,0x00,0x00,0x00},   /* '`' */
    {0x00,0x00,0x78,0x0C,0x7C,0xCC,0x76,0x00},   /* 'a' */
    {0xE0,0x60,0x60,0x7C,0x66,0x66,0xDC,0x00},   /* 'b' */
    {0x00,0x00,0x78,0xCC,0xC0,0xCC,0x78,0x00},   /* 'c' */
    {0x1C,0x0C,0x0C,0x7C,0xCC,0xCC,0x76,0x00},   /* 'd' */
    {0x00,0x00,0x78,0xCC,0xFC,0xC0,0x78,0x00},   /* 'e' */
    {0x38,0x6C,0x60,0xF0,0x60,0x60,0xF0,0x00},   /* 'f' */
    {0x00,0x00,0x76,0xCC,0xCC,0x7C,0x0C,0xF8},   /* 'g' */
    {0xE0,0x60,0x6C,0x76,0x66,0x66,0xE6,0x00},   /* 'h' */
    {0x30,0x00,0x70,0x30,0x30,0x30,0x78,0x00},   /* 'i' */
    {0x0C,0x00,0x0C,0x0C,0x0C,0xCC,0xCC,0x78},   /* 'j' */
    {0xE0,0x60,0x66,0x6C,0x78,0x6C,0xE6,0x00},   /* 'k' */
    {0x70,0x30,0x30,0x30,0x30,0x30,0x78,0x00},   /* 'l' */
    {0x00,0x00,0xCC,0xFE,0xFE,0xD6,0xC6,0x00},   /* 'm' */
    {0x00,0x00,0xF8,0xCC,0xCC,0xCC,0xCC,0x00},   /* 'n' */
    {0x00,0x00,0x78,0xCC,0xCC,0xCC,0x78,0x00},   /* 'o' */
    {0x00,0x00,0xDC,0x66,0x66,0x7C,0x60,0xF0},   /* 'p' */
    {0x00,0x00,0x76,0xCC,0xCC,0x7C,0x0C,0x1E},   /* 'q' */
    {0x00,0x00,0xDC,0x76,0x66,0x60,0xF0,0x00},   /* 'r' */
    {0x00,0x00,0x7C,0xC0,0x78,0x0C,0xF8,0x00},   /* 's' */
    {0x10,0x30,0x7C,0x30,0x30,0x34,0x18,0x00},   /* 't' */
    {0x00,0x00,0xCC,0xCC,0xCC,0xCC,0x76,0x00},   /* 'u' */
    {0x00,0x00,0xCC,0xCC,0xCC,0x78,0x30,0x00},   /* 'v' */
    {0x00,0x00,0xC6,0xD6,0xFE,0xFE,0x6C,0x00},   /* 'w' */
    {0x00,0x00,0xC6,0x6C,0x38,0x6C,0xC6,0x00},   /* 'x' */
    {0x00,0x00,0xCC,0xCC,0xCC,0x7C,0x0C,0xF8},   /* 'y' */
    {0x00,0x00,0xFC,0x98,0x30,0x64,0xFC,0x00},   /* 'z' */
    {0x1C,0x30,0x30,0xE0,0x30,0x30,0x1C,0x00},   /* '{' */
    {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00},   /* '|' */
    {0xE0,0x30,0x30,0x1C,0x30,0x30,0xE0,0x00},   /* '}' */
    {0x76,0xDC,0x00,0x00,0x00,0x00,0x00,0x00},   /* '~' */
};

/* kamo crtež ide: frame (ili oba pagea woven jednog), njegovi redovi,
   redovi po liniji, i dio njega na ekranu */
struct osd_meas { int x0, y0, x1, y1; uint32_t hash; };
/* d: where the pixels go, pitch in pixels. A drawing at (x, y) of the frame
   lands at ((x - ox) * sx, (y - oy) * sy) of d, clipped to bw x bh. With m
   set nothing is written: the drawing is only measured and hashed - that is
   how the menu plane knows its size and whether anything changed. */
struct osd_fb {
    uint32_t *d; int pitch, sx, sy, ox, oy, bw, bh;
    int x0, y0, w, h;                 /* the visible part of the frame */
    struct osd_meas *m;
};

static void osd_fill(const struct osd_fb *f, int x, int y, int w, int h, uint32_t col)
{
    if (w <= 0 || h <= 0) return;
    if (f->m) {
        struct osd_meas *m = f->m;
        if (x < m->x0) m->x0 = x;
        if (y < m->y0) m->y0 = y;
        if (x + w > m->x1) m->x1 = x + w;
        if (y + h > m->y1) m->y1 = y + h;
        uint32_t v[5] = { (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h, col };
        for (int i = 0; i < 5; i++) m->hash = (m->hash ^ v[i]) * 16777619u;
        return;
    }
    x = (x - f->ox) * f->sx; w *= f->sx;
    y = (y - f->oy) * f->sy; h *= f->sy;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > f->bw) w = f->bw - x;
    if (y + h > f->bh) h = f->bh - y;
    if (w <= 0 || h <= 0) return;
    uint64_t c2 = ((uint64_t)col << 32) | col;
    for (int j = 0; j < h; j++) {
        uint32_t *r = f->d + (y + j) * f->pitch + x;
        int i = 0;
        if (((uintptr_t)r & 4) && w) { r[0] = col; i = 1; }        /* to 8 bytes */
        for (; i + 1 < w; i += 2) *(uint64_t *)(r + i) = c2;     /* two pixels a store: uncached memory */
        if (i < w) r[i] = col;
    }
}

/* letters beyond ASCII for the languages from files (bm_lang.h), Latin-1: the
   accent in the two rows above a small letter, the cedilla in the last one */
static const struct { uint8_t c, g[8]; } osd_font_l1[] = {
    { 0xE0, {0x60,0x30,0x78,0x0C,0x7C,0xCC,0x76,0x00} },   /* a grave */
    { 0xE2, {0x30,0x48,0x78,0x0C,0x7C,0xCC,0x76,0x00} },   /* a circumflex */
    { 0xE4, {0x6C,0x00,0x78,0x0C,0x7C,0xCC,0x76,0x00} },   /* a diaeresis */
    { 0xE7, {0x00,0x00,0x78,0xCC,0xC0,0xCC,0x78,0x30} },   /* c cedilla */
    { 0xE8, {0x60,0x30,0x78,0xCC,0xFC,0xC0,0x78,0x00} },   /* e grave */
    { 0xE9, {0x0C,0x18,0x78,0xCC,0xFC,0xC0,0x78,0x00} },   /* e acute */
    { 0xEA, {0x30,0x48,0x78,0xCC,0xFC,0xC0,0x78,0x00} },   /* e circumflex */
    { 0xEB, {0x6C,0x00,0x78,0xCC,0xFC,0xC0,0x78,0x00} },   /* e diaeresis */
    { 0xEE, {0x30,0x48,0x70,0x30,0x30,0x30,0x78,0x00} },   /* i circumflex */
    { 0xEF, {0x6C,0x00,0x70,0x30,0x30,0x30,0x78,0x00} },   /* i diaeresis */
    { 0xF1, {0x76,0xDC,0xF8,0xCC,0xCC,0xCC,0xCC,0x00} },   /* n tilde */
    { 0xF3, {0x0C,0x18,0x78,0xCC,0xCC,0xCC,0x78,0x00} },   /* o acute */
    { 0xF4, {0x30,0x48,0x78,0xCC,0xCC,0xCC,0x78,0x00} },   /* o circumflex */
    { 0xF6, {0x6C,0x00,0x78,0xCC,0xCC,0xCC,0x78,0x00} },   /* o diaeresis */
    { 0xF9, {0x60,0x30,0xCC,0xCC,0xCC,0xCC,0x76,0x00} },   /* u grave */
    { 0xFA, {0x0C,0x18,0xCC,0xCC,0xCC,0xCC,0x76,0x00} },   /* u acute */
    { 0xFB, {0x30,0x48,0xCC,0xCC,0xCC,0xCC,0x76,0x00} },   /* u circumflex */
    { 0xFC, {0x6C,0x00,0xCC,0xCC,0xCC,0xCC,0x76,0x00} },   /* u diaeresis */
    { 0xE1, {0x0C,0x18,0x78,0x0C,0x7C,0xCC,0x76,0x00} },   /* a acute */
    { 0xED, {0x0C,0x18,0x70,0x30,0x30,0x30,0x78,0x00} },   /* i acute */
    { 0xDF, {0x78,0xCC,0xCC,0xF8,0xCC,0xCC,0xF8,0xC0} },   /* sharp s */
    { 0xEC, {0x60,0x30,0x70,0x30,0x30,0x30,0x78,0x00} },   /* i grave */
    { 0xF2, {0x60,0x30,0x78,0xCC,0xCC,0xCC,0x78,0x00} },   /* o grave */
    { 0xBF, {0x30,0x00,0x30,0x60,0xC0,0xCC,0x78,0x00} },   /* inverted question mark */
    { 0xA1, {0x18,0x00,0x18,0x18,0x3C,0x3C,0x18,0x00} },   /* inverted exclamation mark */
    { 0xC0, {0x60,0x30,0x78,0xCC,0xFC,0xCC,0xCC,0x00} },   /* A grave */
    { 0xC8, {0x30,0xFE,0x62,0x78,0x68,0x62,0xFE,0x00} },   /* E grave */
    { 0xD1, {0x76,0x00,0xC6,0xE6,0xF6,0xDE,0xCE,0x00} },   /* N tilde */
    { 0xC9, {0x0C,0xFE,0x62,0x78,0x68,0x62,0xFE,0x00} },   /* E acute */
};
extern const char *bm_lang_tr(const char *s);        /* bm_cfg.c: the text in a language from a file */
#define OSD_CW 8       /* character cell: 8 hires columns */
#define OSD_CH 10      /* ...and 10 lines, 8 of them glyph */

/* as it is: names of files, networks, controllers. A disk called "Monitor" keeps its name in every language */
static void osd_text_raw(const struct osd_fb *f, int x, int y, const char *s, uint32_t col)
{
    for (; *s; s++, x += OSD_CW) {
        unsigned c = (unsigned char)*s;
        const uint8_t *g = c >= 0x20 && c <= 0x7e ? osd_font[c - 0x20] : 0;
        for (unsigned k = 0; !g && k < sizeof osd_font_l1 / sizeof osd_font_l1[0]; k++) if (osd_font_l1[k].c == c) g = osd_font_l1[k].g;
        if (!g) g = osd_font['?' - 0x20];
        for (int r = 0; r < 8; r++) {
            uint8_t b = g[r];
            for (int k = 0; k < 8 && b; ) {            /* runs of set pixels, one fill each */
                if (!(b & 0x80)) { b = (uint8_t)(b << 1); k++; continue; }
                int n = 0;
                while (k + n < 8 && (b & 0x80)) { b = (uint8_t)(b << 1); n++; }
                osd_fill(f, x + k, y + r, n, 1, col);
                k += n;
            }
        }
    }
}

static void osd_text(const struct osd_fb *f, int x, int y, const char *s, uint32_t col) { osd_text_raw(f, x, y, bm_lang_tr(s), col); }
static int osd_rawlen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static int osd_len(const char *s) { return osd_rawlen(bm_lang_tr(s)); }    /* as it is drawn: what places it, fits it */

/* broj kao tekst, bez biblioteke */
static char *osd_num(char *p, int v)
{
    char t[12];
    int n = 0;
    if (v < 0) { *p++ = '-'; v = -v; }
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 11);
    while (n) *p++ = t[--n];
    *p = 0;
    return p;
}

/* ---- što menu pokazuje i mijenja (core 0 mijenja, core 3 crta) ---- */
extern void aga_tone_get(int *bright, int *gamma, int *weave);   /* aga_glue.c */
static volatile int osd_open, osd_row, osd_saved, hud_on;
/* Snapshot slots are UI-only until an atomic CPU+chipset+RAM state backend
 * and the WHDLoad drawer path bridge exist. Never write fake .ss files. */
static volatile int osd_ss_slot = 1;
static volatile int osd_ss_unavailable;
static volatile int osd_adf_slot=1,osd_adf_result;
static volatile int osd_reset_confirm;
/* kako se OSD otvara ($5288 + mode, agaboot OSD, Boot settings): 0 nikako,
   1 Ctrl + Alt + Help, 2 to ili USB padov Select (default), 3 to ili
   stickovi načini - dvije tipke držane, fire + Up Down Up Down, što
   shoot-'em-up radi sam od sebe, pa se traže */
static volatile int osd_mode = 2;
static volatile int osd_save_req;              /* "Save for this game": agaboot ga čuva (SEL_OSD) */
static void osd_set_open(int on);              /* niže: otvaranje skriva i port 1 od igre */
static int osd_paused;                          /* Shift+F11 */

enum { OI_SCAN, OI_SHAPE, OI_MASK, OI_LOOK, OI_SIZE, OI_SCALE, OI_BRIGHT, OI_GAMMA, OI_FLICKER,
       OI_HUD, OI_SAVE, OI_SS_SLOT, OI_SS_WRITE, OI_SS_READ, OI_HDMI_VOLUME,
       OI_DISPLAY_DETAIL, OI_DF_SLOT, OI_DF0_INSERT, OI_DF0_EJECT,
       OI_DF1_INSERT, OI_DF1_EJECT, OI_AMIGA_RESET, OI_SOFT_H, OI_SOFT_V, OI_CLOSE,
       /* BM-Amiga (like BMCA): system, memory, menu, actions, areas */
       OI_MODEL, OI_KICK, OI_CPU, OI_CHIPSET, OI_VIDEO, OI_CHIPRAM, OI_FASTRAM, OI_LANG, OI_PAUSE,
       OI_AUDIO_OUT, OI_KBJOY,
       OI_NFLOPPY, OI_DH0, OI_DH1, OI_DH2, OI_DH3, OI_DH4, OI_DH5, OI_DH6, OI_DH7, OI_DH8, OI_DH9,
       OI_DH10, OI_DH11, OI_DH12, OI_DH13, OI_DH14, OI_DH15, OI_HDINFO, OI_KBINFO, OI_KBTIME, OI_PICLOCK, OI_FLTURBO, OI_HDMIMODE,
       OI_PAD_INFO, OI_PAD_PORT, OI_PAD_FIRE, OI_PAD_FIRE2, OI_PAD_UP, OI_PAD_AUTO, OI_PAD_RATE, OI_KB_AUTO, OI_PAD_HELD, OI_PI_TEMP, OI_STEREO, OI_MOUSE_SPEED, OI_AFILTER, OI_HDFNEW, OI_PI_MHZ, OI_AUDCH, OI_EMURAM, OI_CPUSPEED, OI_CD0, OI_RCTRL,
       OI_BT_ON, OI_BT_STATE, OI_BT_SCAN, OI_BT_DEV0, OI_BT_DEV1, OI_BT_DEV2, OI_BT_DEV3, OI_BT_PAIRED,
       OI_WLAN_ON, OI_WLAN_NET, OI_WLAN_STATE, OI_WLAN_ADDR, OI_WLAN_SMB, OI_WLAN_SMBPW, OI_WLAN_AMIGA, OI_LAN, OI_CD0AUTO, OI_PAD_MENU, OI_CHIPSPEED, OI_USB, OI_USBAUTO, OI_FLSOUND, OI_CDMUSIC, OI_FOLLOW, OI_PAD_DEF, OI_PP_SET, OI_PP_SAVE, OI_PP_DEL, OI_QUICK, OI_REALFLP,
       OI_PAD_CD32, OI_PSEUDO, OI_PSDELAY, OI_Z2RAM, OI_UPDATE, OI_LOG, OI_FAKEID, OI_RTG32, OI_REALFLPW,
       OI_CF_SAVE, OI_CF_DEL, OI_CF_0, OI_CF_LAST = OI_CF_0 + 15,       /* v2.04: configurations (bm_conf.h) */
       OI_PS_DEV, OI_PS_ALL, OI_PS_UP, OI_PS_DOWN, OI_PS_LEFT, OI_PS_RIGHT, OI_PS_S, OI_PS_E, OI_PS_W, OI_PS_N,
       OI_PS_L1, OI_PS_R1, OI_PS_L2, OI_PS_R2, OI_PS_L3, OI_PS_R3, OI_PS_SELECT, OI_PS_START, OI_PS_HOME, OI_PS_RESET,
       OI_ACT_SAVE, OI_ACT_DEFAULT, OI_ACT_RESTART, OI_ACT_OFF, OI_HELP,
       OI_CAT_SYSTEM, OI_CAT_MEM, OI_CAT_DISPLAY, OI_CAT_FLOPPY, OI_CAT_MENU, OI_CAT_DRIVES, OI_CAT_PAD, OI_CAT_SOUND, OI_CAT_BT, OI_CAT_WLAN, OI_CAT_PADSET, OI_CAT_CONF, OI_BT_AUDIO_SCAN, OI_BT_AUDIO_LINK, OI_N };
_Static_assert(OI_N <= 255, "the lists of rows are bytes");
static const char *const osd_label[OI_N] = {
    "Scanlines", "Shape", "CRT mask", "Look", "Size", "Scale", "Brightness", "Gamma",
    "Flicker fixer", "Monitor", "Save for this game", "State slot", "Save state",
    "Load state", "Volume", "Display detail", "Disk",
    "DF0 insert", "DF0 eject", "DF1 insert", "DF1 eject",
    "Amiga reset", "Soft H", "Soft V", "Close",
    "Amiga model", "Kickstart", "CPU", "Chipset", "Video standard", "Chip RAM", "Zorro III RAM", "Language", "Pause Amiga",
    "Sound output", "Keyboard joystick",
    "Floppy drives", "DH0", "DH1", "DH2", "DH3", "DH4", "DH5", "DH6", "DH7", "DH8", "DH9", "DH10", "DH11", "DH12", "DH13", "DH14", "DH15", "Driver", "Keyboard info", "Times (ms)", "Pi clock", "Floppy turbo", "HDMI output",
    "Controller", "Amiga port", "Fire", "Fire 2", "Jump", "Autofire", "Autofire rate", "Keyboard autofire", "Buttons held", "Temperature", "Stereo", "Mouse speed", "Audio filter", "New hard disk", "Clock (measured)", "Sound channels", "Emu68 RAM", "CPU speed", "CD0", "Right Ctrl",
    "Bluetooth", "Status", "Search controllers", "Found 1", "Found 2", "Found 3", "Found 4", "Paired",
    "WLAN", "Network", "Status", "File page", "Share", "Share password", "Amiga in network", "LAN cable", "CD0 automatic", "Menu button", "Chip RAM speed", "USB stick", "USB automatic", "Floppy sounds", "CD music", "Smooth scrolling", "Set to default", "My setup", "Save setup as", "Delete my setup", "Quick start", "Real floppy",
    "CD32 pad", "Pseudo stereo", "Stereo delay", "Fast RAM", "Pi4000 update", "Log", "Compatibility", "RTG 32 bit", "Write real disks",
    "Save as", "Delete", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "",
    "Device", "Assign all", "Up", "Down", "Left", "Right", "Cross / A", "Circle / B", "Square / X", "Triangle / Y",
    "L1", "R1", "L2", "R2", "L3 (stick)", "R3 (stick)", "Select", "Start", "Home / PS", "Remove setup",
    "Save", "Defaults", "Restart", "Power off", "Help",
    "System", "Memory", "Display", "Floppy drives", "Menu", "Drives", "Controller", "Sound", "Bluetooth", "WLAN / LAN", "CD32 pad", "Configurations",
    "Search speakers", "Speaker",
};
static const char *const osd_label_de[OI_N] = {
    "Scanlines", "Form", "CRT-Maske", "Look", "Groesse", "Skalierung", "Helligkeit", "Gamma",
    "Flimmerfilter", "Monitor", "Save for this game", "State-Slot", "Save State",
    "Load State", "Lautstaerke", "Detail", "Diskette",
    "DF0 einlegen", "DF0 auswerfen", "DF1 einlegen", "DF1 auswerfen",
    "Amiga-Reset", "Soft H", "Soft V", "Schliessen",
    "Amiga-Modell", "Kickstart", "CPU", "Chipsatz", "Videonorm", "Chip-RAM", "Zorro-III-RAM", "Sprache", "Amiga anhalten",
    "Ton-Ausgang", "Tastatur-Joystick",
    "Diskettenlaufwerke", "DH0", "DH1", "DH2", "DH3", "DH4", "DH5", "DH6", "DH7", "DH8", "DH9", "DH10", "DH11", "DH12", "DH13", "DH14", "DH15", "Treiber", "Tastatur-Info", "Zeiten (ms)", "Pi-Takt", "Disketten-Turbo", "HDMI-Ausgabe",
    "Controller", "Amiga-Port", "Feuer", "Feuer 2", "Springen", "Dauerfeuer", "Dauerfeuer-Rate", "Tastatur-Dauerfeuer", "Gedrueckt", "Temperatur", "Stereo", "Maus-Tempo", "Audiofilter", "Neue Festplatte", "Takt (gemessen)", "Tonkanaele", "Emu68-RAM", "CPU-Tempo", "CD0", "Rechte Strg",
    "Bluetooth", "Status", "Controller suchen", "Gefunden 1", "Gefunden 2", "Gefunden 3", "Gefunden 4", "Gekoppelt",
    "WLAN", "Netzwerk", "Status", "Dateiseite", "Freigabe", "Freigabe-Passwort", "Amiga im Netz", "LAN-Kabel", "CD0 automatisch", "Menue-Taste", "Chip-RAM-Tempo", "USB-Stick", "USB automatisch", "Floppy-Geraeusche", "CD-Musik", "Ruhiges Scrollen", "Standard setzen", "Mein Setup", "Setup speichern", "Mein Setup weg", "Schnellstart", "Echtes Laufwerk",
    "CD32-Pad", "Pseudo-Stereo", "Stereo-Verzoeg.", "Fast-RAM", "Pi4000-Update", "Log", "Kompatibilitaet", "RTG 32 Bit", "Disks beschreiben",
    "Speichern als", "Loeschen", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "", "",
    "Geraet", "Alle zuweisen", "Hoch", "Runter", "Links", "Rechts", "Kreuz / A", "Kreis / B", "Quadrat / X", "Dreieck / Y",
    "L1", "R1", "L2", "R2", "L3 (Stick)", "R3 (Stick)", "Select", "Start", "Home / PS", "Setup loeschen",
    "Speichern", "Standard", "Neustart", "Ausschalten", "Hilfe",
    "System", "Speicher", "Bild", "Diskettenlaufwerke", "Menue", "Laufwerke", "Controller", "Ton", "Bluetooth", "WLAN / LAN", "CD32-Pad", "Konfigurationen",
    "Lautsprecher suchen", "Lautsprecher",
};
/* Areas on the left, values on the right - BMCA's F11 layout, as one list
   per level: the area list (with the actions below it) and one per area. */
/* F11. The floppy rows are not here: they are F12's own menu. */
static const uint8_t osd_list_top[] = { OI_CAT_SYSTEM, OI_CAT_MEM, OI_CAT_DISPLAY,
                                        OI_CAT_DRIVES, OI_CAT_PAD, OI_CAT_PADSET, OI_CAT_BT, OI_CAT_WLAN, OI_CAT_SOUND, OI_CAT_CONF, OI_CAT_MENU, OI_ACT_SAVE, OI_ACT_DEFAULT, OI_ACT_RESTART, OI_ACT_OFF, OI_CLOSE, OI_HELP };
static const uint8_t osd_list_system[] = { OI_KICK, OI_CPU, OI_CPUSPEED, OI_CHIPSPEED, OI_PICLOCK, OI_PI_MHZ, OI_PI_TEMP, OI_CHIPSET, OI_VIDEO,
                                           OI_RCTRL,
#ifndef AGA_PI5
                                           OI_QUICK,
#endif
                                           OI_FAKEID, OI_AMIGA_RESET, OI_LOG, OI_UPDATE };
/* like BMCA's "Controller": what each pad button does, autofire, keys */
/* v1.76: the same rows for every controller. The other buttons (green, yellow,
   shoulders, Start, Select, Home) go by their names (pm_rows): which one is
   which is set in the area CD32 pad, and there alone. The menu button too. */
static const uint8_t osd_list_pad[] = { OI_PAD_DEF, OI_PP_SET, OI_PP_SAVE, OI_PP_DEL, OI_PAD_INFO, OI_PAD_PORT, OI_PAD_FIRE, OI_PAD_FIRE2, OI_PAD_UP,
                                        OI_PAD_AUTO, OI_PAD_RATE, OI_KBJOY, OI_KB_AUTO, OI_MOUSE_SPEED, OI_PAD_HELD };
extern volatile int bm_pad_cd32;
static volatile int *osd_pad_button(int item)      /* the rows that take a controller's button; NULL: another row */
{
    extern volatile int bm_pad_fire, bm_pad_fire2, bm_pad_up, bm_pad_auto, bm_pad_menu;
    switch (item) {
    case OI_PAD_FIRE:   return &bm_pad_fire;
    case OI_PAD_FIRE2:  return &bm_pad_fire2;
    case OI_PAD_UP:     return &bm_pad_up;
    case OI_PAD_AUTO:   return &bm_pad_auto;
    case OI_PAD_MENU:   return &bm_pad_menu;
    default:            return 0;
    }
}
/* v1.76: controller setups under names of one's own (bm_padprof.h) */
extern int bm_pp_count(void), bm_pp_current(void), bm_pp_changed(void), bm_pp_find(const char *), bm_pp_save(const char *), bm_pp_delete(void);
extern const char *bm_pp_name(int i);
extern void bm_pp_step(int dir), bm_pad_default(void);
#define PN_MAX 20
static char pn_name[PN_MAX + 1];    /* the name being typed (osd_direct 8) */
static int pn_len, pn_err;
static int pp_said, pp_code;        /* the row that has something to say, and what: 0 done, else the error */
static int osd_learn;               /* OI_PAD_*: waiting for a pad button (the row) */
static uint32_t osd_learn_prev;     /* buttons held when it began */   /* one machine: no model row */
#include "bm_cfg.h"
/* v1.70: which button of the controller is which (bm_padmap.h). v1.72: the area
   is called CD32 pad and begins with its switch: on, or off and set up by hand */
static const uint8_t osd_list_padset[] = { OI_PAD_CD32, OI_PS_DEV, OI_PS_ALL, OI_PS_UP, OI_PS_DOWN, OI_PS_LEFT, OI_PS_RIGHT, OI_PS_S, OI_PS_E, OI_PS_W, OI_PS_N,
                                           OI_PS_L1, OI_PS_R1, OI_PS_L2, OI_PS_R2, OI_PS_L3, OI_PS_R3, OI_PS_SELECT, OI_PS_START, OI_PS_HOME, OI_PS_RESET, OI_PAD_MENU };
#define PS_WAIT 8                            /* s for each button of "Assign all" */
/* a row that does nothing while the CD32 pad is on: the buttons lie as on that pad */
static int osd_pad_grey(int it)
{
    return bm_pad_cd32 && ((it >= OI_PS_DEV && it <= OI_PS_RESET) || it == OI_PAD_FIRE || it == OI_PAD_FIRE2 || it == OI_PAD_UP || it == OI_PAD_AUTO);
}
static int ps_is_button(int it) { return it >= OI_PS_UP && it <= OI_PS_HOME; }
static int ps_index(int it)                  /* its place in the setup */
{
    static const uint8_t at[BM_PADSET_N] = { 15, 16, 13, 14, 0, 1, 2, 3, 4, 5, 6, 7, 10, 11, 8, 9, 12 };
    return at[it - OI_PS_UP];
}
static int ps_all;                           /* "Assign all" is running */
static uint32_t ps_dev;                      /* the controller that began (0: none yet) */
static uint8_t ps_src[BM_PADSET_N];
static uint64_t ps_until;
static uint64_t osd_now(void), osd_hz(void);
static void ps_begin(int it, int all)
{
    osd_learn = it;
    ps_all = all;
    osd_learn_prev = bm_ps_bits;
    ps_dev = all ? 0 : bm_ps_key;
    if (all) for (int i = 0; i < BM_PADSET_N; i++) ps_src[i] = 0;
    else bm_padset_get(ps_src);
    ps_until = osd_now() + PS_WAIT * osd_hz();
}
static void ps_next(void)                    /* one button is done */
{
    if (!ps_all) { bm_padset_put(ps_dev, ps_src); osd_learn = 0; return; }
    ps_until = osd_now() + PS_WAIT * osd_hz();
    if (osd_learn < OI_PS_HOME) { osd_learn++; return; }
    int n = 0;
    for (int i = 0; i < BM_PADSET_N; i++) n += ps_src[i] != 0;
    if (ps_dev && n >= 5) bm_padset_put(ps_dev, ps_src);      /* else nobody was there */
    osd_learn = ps_all = 0;
}
static void ps_tick(void)
{
    uint32_t dev = bm_ps_key, bits = bm_ps_bits;
    if (ps_dev && dev != ps_dev) bits = 0;                    /* another one does not disturb */
    uint32_t nw = bits & ~osd_learn_prev;
    osd_learn_prev &= bits;
    if (nw) {
        int b = __builtin_ctz(nw) + 1, me = ps_index(osd_learn);
        osd_learn_prev |= bits;
        ps_dev = dev;
        for (int i = 0; i < BM_PADSET_N; i++) if (ps_src[i] == b) {
            if (ps_all) return;                               /* has its place already: another one, please */
            ps_src[i] = ps_src[me];                           /* the two change places */
        }
        ps_src[me] = (uint8_t)b;
        ps_next();
    } else if (ps_all && osd_now() >= ps_until) {
        if (!ps_dev) { osd_learn = ps_all = 0; return; }      /* nobody there */
        ps_next();
    }
}
static const uint8_t osd_list_mem[] = { OI_CHIPRAM, OI_Z2RAM, OI_FASTRAM, OI_EMURAM };
static const uint8_t osd_list_wlan[] = { OI_LAN, OI_WLAN_ON, OI_WLAN_NET, OI_WLAN_STATE, OI_WLAN_ADDR, OI_WLAN_SMB, OI_WLAN_SMBPW, OI_WLAN_AMIGA };   /* v1.28 */   /* Fast RAM: always the most (bm_cfg.c) - shown, not changeable */
static const uint8_t osd_list_display[] = { OI_SCAN, OI_SHAPE, OI_MASK, OI_LOOK, OI_SIZE, OI_SCALE,
                                            OI_BRIGHT, OI_GAMMA, OI_FLICKER, OI_DISPLAY_DETAIL,
                                            OI_SOFT_H, OI_SOFT_V, OI_HDMIMODE, OI_FOLLOW, OI_RTG32, OI_HUD };
/* Pi4000: everything about sound in an area of its own */
static const uint8_t osd_list_sound[] = { OI_AUDIO_OUT, OI_HDMI_VOLUME, OI_CDMUSIC, OI_FLSOUND, OI_STEREO, OI_PSEUDO, OI_PSDELAY, OI_AFILTER, OI_AUDCH };
/* Pi4000: which of Paula's four channels are heard - to find the one that
   misbehaves (0 all, 1-4 only channel 0-3, 5-8 all but channel 0-3). Not saved. */
static int osd_audch;
static void osd_audch_apply(void)
{
    extern void aga_audio_mask(unsigned m);
    int k = osd_audch;
    aga_audio_mask(k == 0 ? 15u : k <= 4 ? 1u << (k - 1) : 15u & ~(1u << (k - 5)));
}
static const uint8_t osd_list_floppy[] = { OI_DF_SLOT, OI_DF0_INSERT, OI_DF0_EJECT, OI_DF1_INSERT,
                                           OI_DF1_EJECT, OI_AMIGA_RESET };
static const uint8_t osd_list_menu[] = { OI_LANG };
/* Pi4000: Bluetooth controllers (bm_bt.c) */
/* the controllers found appear only once the search is over, as rows named
   after them (bm_bt.c) - the list changes with that */
static uint8_t osd_list_bt[10];
static const uint8_t *osd_bt_rows(int *n)
{
    extern int bm_bt_found(void), bm_bt_scanning(void);
    int k = 0;
    osd_list_bt[k++] = OI_BT_ON;                   /* v1.98 */
    osd_list_bt[k++] = OI_BT_STATE;
    osd_list_bt[k++] = OI_BT_SCAN;
#ifndef AGA_PI5                                    /* v2.06: a speaker (Pi 3, 4 and 400); the Pi 500's radio is driven another way */
    osd_list_bt[k++] = OI_BT_AUDIO_SCAN;
    osd_list_bt[k++] = OI_BT_AUDIO_LINK;
#endif
    if (!bm_bt_scanning()) {
        int f = bm_bt_found();
        for (int i = 0; i < f && i < 4; i++) osd_list_bt[k++] = (uint8_t)(OI_BT_DEV0 + i);
    }
    osd_list_bt[k++] = OI_BT_PAIRED;
    *n = k;
    return osd_list_bt;
}
/* v2.04: whole configurations of the Amiga (bm_conf.h): Save as, a row for each,
   and below them Delete with the name of the one it would take */
static int osd_cf_scanned;          /* the list read once per menu opening */
static int cf_del, cf_said, cf_code; /* which one Delete shows; the row that has something to say, and what */
static int cf_named;                /* the name being typed (osd_direct 8) is a configuration's */
static const uint8_t *osd_conf_rows(int *n)
{
    static uint8_t l[OI_CF_LAST - OI_CF_0 + 3];
    int k = 0, c = bm_cf_count();
    l[k++] = OI_CF_SAVE;
    for (int i = 0; i < c && i <= OI_CF_LAST - OI_CF_0; i++) l[k++] = (uint8_t)(OI_CF_0 + i);
    if (c) l[k++] = OI_CF_DEL;
    *n = k;
    return l;
}
static void osd_cf_scan(void);
static int osd_bt_forget;           /* Gekoppelt: second Enter forgets them all */
static int osd_hd_scanned;          /* amiga/hdf + amiga/hdd read once per menu opening */
/* like BMCA: how many floppy drives, and DH0-DH15 (an image, a folder or off) */
static const uint8_t osd_list_drives[] = { OI_NFLOPPY, OI_FLTURBO, OI_REALFLP, OI_REALFLPW, OI_DH0, OI_DH1, OI_DH2, OI_DH3, OI_DH4, OI_DH5, OI_DH6, OI_DH7, OI_DH8, OI_DH9,
                                           OI_DH10, OI_DH11, OI_DH12, OI_DH13, OI_DH14, OI_DH15, OI_CD0, OI_CD0AUTO,
                                           OI_USB, OI_USBAUTO, OI_HDINFO, OI_HDFNEW };   /* v1.57: the USB stick */
/* Pi 3 and Zero 2 W: no USB0: (their USB stack has no sticks for the Amiga yet) - the two rows are left out */
static const uint8_t osd_list_drives_nousb[] = { OI_NFLOPPY, OI_FLTURBO, OI_DH0, OI_DH1, OI_DH2, OI_DH3, OI_DH4, OI_DH5, OI_DH6, OI_DH7, OI_DH8, OI_DH9,
                                                 OI_DH10, OI_DH11, OI_DH12, OI_DH13, OI_DH14, OI_DH15, OI_CD0, OI_CD0AUTO,
                                                 OI_HDINFO, OI_HDFNEW };
/* Pi 3 and Zero 2 W with TinyUSB: no USB0:, but a real floppy drive (frf_tinyusb_floppy.c) */
static const uint8_t osd_list_drives_nousb_real[] = { OI_NFLOPPY, OI_FLTURBO, OI_REALFLP, OI_REALFLPW, OI_DH0, OI_DH1, OI_DH2, OI_DH3, OI_DH4, OI_DH5, OI_DH6, OI_DH7, OI_DH8, OI_DH9,
                                                      OI_DH10, OI_DH11, OI_DH12, OI_DH13, OI_DH14, OI_DH15, OI_CD0,
                                                      OI_CD0AUTO, OI_HDINFO, OI_HDFNEW };
static int osd_pick = -1, osd_pick_row;   /* DHn: the choice list is open (n), its row; PICK_CD = CD0 */
#define PICK_CD BM_HD_N
#define OSD_LIST(a) a, (int)sizeof(a)
static const uint8_t *osd_list = osd_list_top;
static int osd_list_n = (int)sizeof osd_list_top;
static int osd_level;               /* 0 areas, 1 rows of an area     */
static int osd_cat = OI_CAT_SYSTEM; /* area shown at level 1          */
static void power_off_start(void);
static int osd_direct;              /* opened straight into an area (F12, Shift+F12): Esc closes */
/* v0.87: the first-start window (osd_direct 3) */
volatile uint32_t bm_data_mb;                  /* bm_cfg.c: the data partition in MB (F11 > Hilfe) */
volatile uint32_t bm_first_start_mb;           /* bm_cfg.c: the data partition in MB while bm-amiga.ini says willkommen=an */
static uint32_t welcome_mb;
static int welcome_sel = 1;                    /* 0 Ausschalten, 1 Weiter */
static int help_page;                          /* F11 > Hilfe: 0 Dateien, 1 Tasten, 2 RTG */
static void welcome_do(void);
static int osd_confirm;             /* action waiting for a second Enter */
static int osd_act_result;          /* last action: 1 ok, <0 error    */
#include "bm_cfg.h"
#include "bm_version.h"
#include "bm_usb.h"
#include "bm_update.h"
static int osd_en(void) { return bm_osd_lang_en(); }
static void osd_bt_refresh(void);
/* a row's name as it is drawn */
static const char *osd_lbl(int item);
static const char *osd_row_name(int item) { const char *s = osd_lbl(item); return (item >= OI_BT_DEV0 && item <= OI_BT_DEV3) || (item >= OI_CF_0 && item <= OI_CF_LAST) ? s : bm_lang_tr(s); }
static const char *osd_lbl(int item)
{
    if (item >= OI_BT_DEV0 && item <= OI_BT_DEV3) {       /* Pi4000: the controller's own name */
        extern const char *bm_bt_found_name(int i);
        return bm_bt_found_name(item - OI_BT_DEV0);
    }
    if (item >= OI_CF_0 && item <= OI_CF_LAST) return bm_cf_name(item - OI_CF_0);
    return osd_en() ? osd_label[item] : osd_label_de[item];
}
static int osd_item(void) { osd_bt_refresh(); return osd_list[osd_row < osd_list_n ? osd_row : 0]; }

/* Size (RTG Imageov): koliko se framea pokazuje - FULL zadržava igrin
   border, pa ga Fill i dalje pokazuje oko slike; 640x256 ili Auto ispune
   ekran samom igrom */
static const char *const size_names[5] = { "Full", "720x272", "640x256", "Custom", "Auto" };
static const char *const look_names[3]  = { "Sharp", "Smooth", "TV" };
static const char *const shape_names[6] = { "Even", "Crisp", "Whole", "Whole fill", "Beam", "Beam fill" };
static const char *const scale_names[8] = { "4:3", "Integer", "Fill", "5:4", "16:9", "16:10", "21:9", "32:9" };
static const char *const gamma_names[3] = { "Exact", "CRT", "Lighter" };
static const int bright_pct[5] = { 100, 110, 120, 135, 150 };

static int osd_value(int item)
{
    int b, g, w;
    aga_tone_get(&b, &g, &w);
    switch (item) {
    case OI_SOFT_H: return __atomic_load_n(&soft_request_h,__ATOMIC_ACQUIRE);
    case OI_SOFT_V: return __atomic_load_n(&soft_request_v,__ATOMIC_ACQUIRE);
    case OI_SCAN:    return scan_pct;
    case OI_SHAPE:   return scan_shape;
    case OI_MASK:    return grille_level;
    case OI_LOOK:    return cur_look;
    case OI_SIZE:    return zoom_mode;
    case OI_SCALE:   return scale_mode;
    case OI_BRIGHT:  return b;
    case OI_GAMMA:   return g;
    case OI_FLICKER: return w;
    case OI_HUD:     return hud_on;
    case OI_SS_SLOT: return osd_ss_slot;
    case OI_HDMI_VOLUME: return aga_hdmi_volume_get();
    /* This is HDMI presentation detail, NOT the game's BPLCON0 resolution.
       SHARP vs TV horizontal filtering comes from the existing renderer. */
    case OI_DISPLAY_DETAIL: return cur_look == 0 ? 1 : 0;
    case OI_DF_SLOT: return osd_adf_slot;
    case OI_DF0_EJECT: return aga_disk_drive_present(0);
    case OI_DF1_EJECT: return aga_disk_drive_present(1);
    }
    return 0;
}

#include <mmu.h>
/* a 68k longword, if the 68k address is mapped on this core - else 0 */
static int osd_peek68k(uint32_t a, uint32_t *v)
{
    /* v1.26: word alignment is enough, as on the 68k - ExecBase->MemList
       sits at +322, and with ExecBase on a long boundary that read always
       failed: the menu showed the Z3 board's 128 MB, never AmigaOS's total */
    if (a & 1) return 0;
    uintptr_t ph = mmu_virt2phys((uintptr_t)a);
    if (ph == (uintptr_t)-1 || mmu_virt2phys((uintptr_t)a + 3) == (uintptr_t)-1) return 0;
    uintptr_t pa = a;
    __asm__ volatile("" : "+r"(pa));             /* a real address, not a null pointer plus 4 */
    const volatile uint16_t *h = (const volatile uint16_t *)pa;
    *v = ((uint32_t)h[0] << 16) | h[1];          /* Emu68 is big-endian: as the 68k sees it */
    return 1;
}
/* AmigaOS's memory list (ExecBase->MemList): free and total of everything
   that is not Chip RAM. 0 while no OS runs (a WHDLoad game). */
/* v1.26: zorro = 1 the Zorro III board's memory, 0 the rest - the Pi's RAM
   Emu68 hands AmigaOS directly (devicetree, "expansion memory") */
static int osd_amiga_fastmem(int zorro, uint32_t *fr, uint32_t *tot)
{
    extern uint32_t frf_z3ram_size, frf_z3ram_guest_base;
    const uint32_t zb = frf_z3ram_guest_base, ze = zb + frf_z3ram_size;
    uint32_t eb, node;
    if (!osd_peek68k(4, &eb) || !eb || (eb & 1)) return 0;
    if (!osd_peek68k(eb + 322, &node)) return 0;             /* MemList.lh_Head */
    uint32_t f = 0, t = 0;
    int n = 0;
    for (int k = 0; k < 16 && node; k++) {
        uint32_t succ, attr, lo, hi, fre;
        if (!osd_peek68k(node, &succ)) return 0;
        if (!succ) break;                                     /* the list's tail */
        if (!osd_peek68k(node + 12, &attr) || !osd_peek68k(node + 20, &lo) ||
            !osd_peek68k(node + 24, &hi) || !osd_peek68k(node + 28, &fre)) return 0;
        attr &= 0xFFFF;                                       /* mh_Attributes at +14 */
        if (lo >= 0x200000u && lo < 0xA00000u) { node = succ; continue; }    /* the Zorro II card */
        int inz = zb && lo >= zb && lo < ze;
        if (!(attr & 2) && hi > lo && inz == !!zorro) { t += hi - lo; f += fre; n++; }   /* not MEMF_CHIP */
        node = succ;
    }
    if (f > t) return 0;
    if (!n && zorro) return 0;
    *fr = f; *tot = t;
    return 1;
}
/* 123.456.789 */
static char *osd_dots(char *p, uint32_t v)
{
    char d[16]; int n = 0;
    do { d[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    for (int i = n - 1; i >= 0; i--) { *p++ = d[i]; if (i && i % 3 == 0) *p++ = '.'; }
    *p = 0;
    return p;
}
/* ---- v1.28: WLAN (bm_wlan.c, bm_net.c) - the area and its two windows ----
   F11 > WLAN: on/off, the network, the state, the address of the file page.
   Enter on "Netzwerk" opens the list of the networks in range (osd_direct 6);
   Enter on one asks for its password (7), as in BMCA. */
#include "bm_lan.h"
#include "bm_wlan.h"
#include <string.h>
static int wl_row, wl_top;
static char wl_pw[65];
static int wl_pwlen, wl_hide;
static char wl_ssid[33];
static int wl_secure;
static int osd_ralt;

/* for the 7-bit font: umlauts spelled out, other non-ASCII as '?' */
static void wlan_shown(char *o, const char *s, int max)
{
    int n = 0;
    for (int i = 0; s[i] && n < max - 2; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) { o[n++] = (char)c; continue; }
        if (c == 0xC3 && s[i + 1]) {
            unsigned char d = (unsigned char)s[++i];
            const char *r = d == 0xA4 ? "ae" : d == 0xB6 ? "oe" : d == 0xBC ? "ue" : d == 0x84 ? "Ae" :
                            d == 0x96 ? "Oe" : d == 0x9C ? "Ue" : d == 0x9F ? "ss" : "?";
            while (*r && n < max - 1) o[n++] = *r++;
            continue;
        }
        while (s[i + 1] && ((unsigned char)s[i + 1] & 0xC0) == 0x80) i++;
        o[n++] = '?';
    }
    o[n] = 0;
}
static void wlan_state_text(char *o)
{
    const int en = osd_en();
    const char *s;
    switch (bm_wlan_state()) {
    case BM_WLAN_OFF:       s = en ? "off" : "aus"; break;
    case BM_WLAN_STARTING:  s = en ? "starting ..." : "startet ..."; break;
    case BM_WLAN_READY:     s = bm_wlan_error()[0] ? bm_wlan_error() : bm_wlan_scanning() ? (en ? "searching ..." : "sucht ...") : (en ? "not connected" : "nicht verbunden"); break;
    case BM_WLAN_JOINING:   s = en ? "connecting ..." : "verbindet ..."; break;
    case BM_WLAN_CONNECTED: { char ip[16]; s = bm_net_cable() || bm_net_ip(ip) ? (en ? "connected" : "verbunden") : (en ? "getting an address ..." : "holt Adresse ..."); break; }
    default:                s = bm_wlan_error()[0] ? bm_wlan_error() : (en ? "error" : "Fehler"); break;
    }
    int i = 0;
    while (s[i] && i < 40) { o[i] = s[i]; i++; }
    o[i] = 0;
}
static void wlan_open_list(void)
{
    if (!bm_wlan_cfg_on()) bm_wlan_cfg_set_on(1);
    if (!bm_wlan_count() && bm_wlan_state() == BM_WLAN_READY) bm_wlan_request_scan();
    wl_row = 0; wl_top = 0;
    osd_direct = 6;
}
/* row 0 = "search again", then the networks */
static void wlan_pick(void)
{
    if (wl_row == 0) { bm_wlan_request_scan(); return; }
    const bm_wlan_net_t *n = bm_wlan_net(wl_row - 1);
    if (!n) return;
    int i = 0;
    while (n->ssid[i] && i < 32) { wl_ssid[i] = n->ssid[i]; i++; }
    wl_ssid[i] = 0;
    wl_secure = n->secure;
    if (!wl_secure) {
        bm_wlan_cfg_save(wl_ssid, "");
        bm_wlan_request_join(wl_ssid, "", 0);
        osd_direct = 0;
        return;
    }
    char sv[33], pw[65];
    wl_pwlen = 0; wl_pw[0] = 0;
    if (bm_wlan_cfg_saved(sv, pw) && !strcmp(sv, wl_ssid)) {
        while (pw[wl_pwlen] && wl_pwlen < 64) { wl_pw[wl_pwlen] = pw[wl_pwlen]; wl_pwlen++; }
        wl_pw[wl_pwlen] = 0;
    }
    wl_hide = 0;
    osd_direct = 7;
}
static void wlan_connect(void)
{
    if (wl_pwlen < 8) return;                     /* WPA2: 8 to 63 characters */
    bm_wlan_cfg_save(wl_ssid, wl_pw);
    bm_wlan_request_join(wl_ssid, wl_pw, 1);
    osd_direct = 0;
}
/* a key typed into the password: Amiga raw code -> UTF-8, German layout
   unless the menu is English (then US), as in BMCA */
static const char *wlan_char(int code, int shift, int altgr)
{
    static const char *const de_n[0x3b] = {
        "^","1","2","3","4","5","6","7","8","9","0","\xC3\x9F","\xC2\xB4","","","0",
        "q","w","e","r","t","z","u","i","o","p","\xC3\xBC","+","","1","2","3",
        "a","s","d","f","g","h","j","k","l","\xC3\xB6","\xC3\xA4","#","","4","5","6",
        "<","y","x","c","v","b","n","m",",",".","-" };
    static const char *const de_s[0x3b] = {
        "\xC2\xB0","!","\"","\xC2\xA7","$","%","&","/","(",")","=","?","`","","","0",
        "Q","W","E","R","T","Z","U","I","O","P","\xC3\x9C","*","","1","2","3",
        "A","S","D","F","G","H","J","K","L","\xC3\x96","\xC3\x84","'","","4","5","6",
        ">","Y","X","C","V","B","N","M",";",":","_" };
    static const char *const us_n[0x3b] = {
        "`","1","2","3","4","5","6","7","8","9","0","-","=","\\","","0",
        "q","w","e","r","t","y","u","i","o","p","[","]","","1","2","3",
        "a","s","d","f","g","h","j","k","l",";","'","\\","","4","5","6",
        "\\","z","x","c","v","b","n","m",",",".","/" };
    static const char *const us_s[0x3b] = {
        "~","!","@","#","$","%","^","&","*","(",")","_","+","|","","0",
        "Q","W","E","R","T","Y","U","I","O","P","{","}","","1","2","3",
        "A","S","D","F","G","H","J","K","L",":","\"","|","","4","5","6",
        "|","Z","X","C","V","B","N","M","<",">","?" };
    if (code == 0x40) return " ";
    if (code >= 0x3d && code <= 0x3f) return code == 0x3d ? "7" : code == 0x3e ? "8" : "9";
    if (code < 0 || code >= 0x3b) return "";
    if (!osd_en() && altgr) {
        switch (code) {
        case 0x10: return "@";  case 0x12: return "\xE2\x82\xAC"; case 0x36: return "\xC2\xB5";
        case 0x02: return "\xC2\xB2"; case 0x03: return "\xC2\xB3";
        case 0x07: return "{";  case 0x08: return "[";  case 0x09: return "]";  case 0x0A: return "}";
        case 0x0B: return "\\"; case 0x1B: return "~";  case 0x30: return "|";
        default: return "";
        }
    }
    if (osd_en()) return (shift ? us_s : us_n)[code];
    return (shift ? de_s : de_n)[code];
}
static void wlan_type(int code, int shift)
{
    const char *c = wlan_char(code, shift, osd_ralt);
    int l = osd_rawlen(c);
    if (!l || wl_pwlen + l > 63) return;
    for (int i = 0; i < l; i++) wl_pw[wl_pwlen++] = c[i];
    wl_pw[wl_pwlen] = 0;
}
static void wlan_backspace(void)
{
    while (wl_pwlen > 0 && ((unsigned char)wl_pw[wl_pwlen - 1] & 0xC0) == 0x80) wl_pwlen--;
    if (wl_pwlen > 0) wl_pwlen--;
    wl_pw[wl_pwlen] = 0;
}

static void osd_menu_box(const struct osd_fb *f, int *left_w, int *px, int *py, int *pw, int *ph);
/* v1.76: the name of a controller setup. It begins with the chosen one's, or
   "Setup 1": who has only the controller takes that with fire. */
static void pn_open(void)
{
    const char *s = bm_pp_name(bm_pp_current());
    char t[8] = "Setup 1";
    for (int i = 0; !*s && i < 9; i++) { t[6] = (char)('1' + i); if (bm_pp_find(t) < 0) break; }
    if (!*s) s = t;
    for (pn_len = 0; s[pn_len] && pn_len < PN_MAX; pn_len++) pn_name[pn_len] = s[pn_len];
    pn_name[pn_len] = 0;
    pn_err = 0; cf_named = 0;
    osd_direct = 8;
}
static void osd_disp_gather(int d[BMD_N]);
static void osd_show(int level, int cat, int row);
/* the same window for the name of a configuration; pn_name is Latin-1 then, as the card's names are */
static void cf_open(void)
{
    static const char *const base[2] = { "Konfiguration 1", "Configuration 1" };
    const char *s = bm_cf_name(bm_cf_running());
    char t[20];
    int l = 0;
    for (const char *b = base[osd_en()]; b[l]; l++) t[l] = b[l];
    t[l] = 0;
    for (int i = 0; !*s && i < 9; i++) { t[l - 1] = (char)('1' + i); if (bm_cf_find(t) < 0) break; }
    if (!*s) s = t;
    for (pn_len = 0; s[pn_len] && pn_len < PN_MAX; pn_len++) pn_name[pn_len] = s[pn_len];
    pn_name[pn_len] = 0;
    pn_err = 0; cf_named = 1;
    osd_direct = 8;
}
static void cf_done(void)
{
    int d[BMD_N];
    osd_disp_gather(d);
    int rc = bm_cf_save(pn_name, d);
    if (rc == -1 || rc == -2) { pn_err = rc; return; }
    osd_direct = 0;
    osd_show(1, OI_CAT_CONF, 0);
    cf_said = OI_CF_SAVE; cf_code = rc;
}
static void pn_done(void)
{
    if (cf_named) { cf_done(); return; }
    int rc = bm_pp_save(pn_name);
    if (rc == -1 || rc == -2) { pn_err = rc; return; }      /* no name, or no place: stay */
    pp_said = OI_PP_SAVE; pp_code = rc;
    osd_direct = 0;
}
static void pn_type(int code, int shift)
{
    const char *c = wlan_char(code, shift, osd_ralt);
    int l = osd_rawlen(c);
    char one[2] = { 0, 0 };
    if (cf_named && l) {                         /* a file's name: one byte a letter, and not every sign */
        unsigned char a = (unsigned char)c[0];
        if (a >= 0x80) { if ((a != 0xC2 && a != 0xC3) || l != 2) return; a = (unsigned char)(((a & 3) << 6) | ((unsigned char)c[1] & 0x3F)); }
        for (const char *q = "\\/:*?\"<>|"; *q; q++) if (a == (unsigned char)*q) return;
        one[0] = (char)a; c = one; l = 1;
    }
    if (!l || pn_len + l > PN_MAX) return;
    for (int i = 0; i < l; i++) pn_name[pn_len++] = c[i];
    pn_name[pn_len] = 0; pn_err = 0;
}
static void pn_backspace(void)
{
    while (!cf_named && pn_len > 0 && ((unsigned char)pn_name[pn_len - 1] & 0xC0) == 0x80) pn_len--;
    if (pn_len > 0) pn_len--;
    pn_name[pn_len] = 0; pn_err = 0;
}
static void pn_draw(const struct osd_fb *f)
{
    const uint32_t back = 0xFF0055AAu, white = 0xFFFFFFFFu, dim = 0xFFB0C8E8u, orange = 0xFFFF8800u;
    const int cw = OSD_CW, ch = OSD_CH, rh = OSD_CH + 1, en = osd_en();
    int lw, x, y, w, h;
    osd_menu_box(f, &lw, &x, &y, &w, &h);
    osd_fill(f, x - 2, y - 2, w + 4, h + 4, white);
    osd_fill(f, x, y, w, h, back);
    osd_text(f, x + cw, y + ch / 2 + 1, cf_named ? (en ? "Save configuration" : "Konfiguration speichern") : en ? "Save controller setup" : "Controller-Setup speichern", white);
    int y_top = y + 2 * ch, y_bot = y + h - 2 * ch, ly = y_top + ch / 2;
    osd_fill(f, x + cw, y_top - 3, w - 2 * cw, 1, orange);
    osd_text(f, x + 2 * cw, ly, cf_named ? (en ? "Name, for example Workbench or A500 games:" : "Name, zum Beispiel Workbench oder A500-Spiele:")
                                     : en ? "Name, for example Shooter or Racing:" : "Name, zum Beispiel Shooter oder Autorennen:", dim);
    ly += rh + ch / 2;
    char b[2 * PN_MAX + 4];
    if (cf_named) { int q = 0; for (; pn_name[q]; q++) b[q] = pn_name[q]; b[q] = 0; }
    else wlan_shown(b, pn_name, 2 * PN_MAX + 2);
    int n = osd_rawlen(b);
    b[n] = '_'; b[n + 1] = 0;
    osd_fill(f, x + 2 * cw, ly - 2, w - 4 * cw, ch + 4, white);
    osd_text_raw(f, x + 3 * cw, ly, b, back);
    ly += 2 * rh;
    const char *t = pn_err == -1 ? (en ? "Please type a name" : "Bitte einen Namen eingeben")
                  : pn_err == -2 && cf_named ? (en ? "All 16 places are taken - delete one first" : "Alle 16 Plaetze belegt - erst eine loeschen")
                  : pn_err == -2 ? (en ? "All 8 places are taken - delete one first" : "Alle 8 Plaetze belegt - erst eins loeschen")
                  : (cf_named ? bm_cf_find(pn_name) : bm_pp_find(pn_name)) >= 0 ? (en ? "There is one of this name: Enter replaces it" : "Gibt es schon: Enter ersetzt es") : 0;
    if (t) osd_text(f, x + 2 * cw, ly, t, orange);
    osd_fill(f, x + cw, y_bot - 3, w - 2 * cw, 1, dim);
    osd_text(f, x + cw, y_bot + ch / 2, en ? "Enter save  Esc back" : "Enter speichern  Esc zurueck", dim);
}
static void wlan_draw(const struct osd_fb *f)
{
    const uint32_t back = 0xFF0055AAu, white = 0xFFFFFFFFu, dim = 0xFFB0C8E8u, orange = 0xFFFF8800u;
    const int cw = OSD_CW, ch = OSD_CH, rh = OSD_CH + 1;
    const int en = osd_en();
    int lw, x, y, w, h;
    osd_menu_box(f, &lw, &x, &y, &w, &h);
    osd_fill(f, x - 2, y - 2, w + 4, h + 4, white);
    osd_fill(f, x, y, w, h, back);
    osd_text(f, x + cw, y + ch / 2 + 1, en ? "WLAN - networks" : "WLAN - Netzwerke", white);
    int y_top = y + 2 * ch;
    osd_fill(f, x + cw, y_top - 3, w - 2 * cw, 1, orange);
    int y_bot = y + h - 2 * ch;
    int ly = y_top + ch / 2;
    char b[80];
    const char *help;
    if (osd_direct == 7) {
        char sh[40];
        wlan_shown(sh, wl_ssid, 34);
        osd_text(f, x + 2 * cw, ly, en ? "Network:" : "Netzwerk:", dim);
        osd_text_raw(f, x + 12 * cw, ly, sh, white);
        ly += 2 * rh;
        osd_text(f, x + 2 * cw, ly, en ? "Password:" : "Passwort:", dim);
        ly += rh + ch / 2;
        int n = 0;
        if (wl_hide) { for (int i = 0; i < wl_pwlen && n < 64; i++) if (((unsigned char)wl_pw[i] & 0xC0) != 0x80) b[n++] = '*'; b[n] = 0; }
        else wlan_shown(b, wl_pw, 66);
        n = osd_rawlen(b);
        b[n] = '_'; b[n + 1] = 0;
        osd_fill(f, x + 2 * cw, ly - 2, w - 4 * cw, ch + 4, white);
        osd_text_raw(f, x + 3 * cw, ly, b, back);
        ly += 2 * rh;
        osd_text(f, x + 2 * cw, ly, en ? "Keyboard: US layout" : "Tastatur: deutsche Belegung (AltGr+Q = @)", dim);
        ly += rh;
        if (wl_pwlen && wl_pwlen < 8) osd_text(f, x + 2 * cw, ly, en ? "At least 8 characters" : "Mindestens 8 Zeichen", orange);
        help = en ? "Enter connect  Tab hide/show  Esc back" : "Enter verbinden  Tab verbergen/zeigen  Esc zurueck";
    } else {
        int n = bm_wlan_count();
        int rows = (y_bot - 4 - ly) / rh;
        if (rows < 3) rows = 3;
        if (wl_row > n) wl_row = n;
        if (wl_row < wl_top) wl_top = wl_row;
        if (wl_row >= wl_top + rows) wl_top = wl_row - rows + 1;
        for (int r = 0; r < rows && wl_top + r <= n; r++, ly += rh) {
            int i = wl_top + r;
            int sel = i == wl_row;
            if (i == 0) {
                char st[48];
                wlan_state_text(st);
                const char *t = bm_wlan_scanning() ? (en ? "[ searching ... ]" : "[ suche ... ]") : (en ? "[ search again ]" : "[ neu suchen ]");
                if (sel) osd_fill(f, x + cw, ly - 1, w - 2 * cw, ch + 1, white);
                osd_text(f, x + 2 * cw, ly, t, sel ? back : white);
                int tl = osd_len(t) + 1;
                osd_text(f, x + 2 * cw + (tl > 20 ? tl : 20) * cw, ly, st, sel ? back : dim);
                continue;
            }
            const bm_wlan_net_t *nt = bm_wlan_net(i - 1);
            if (!nt) break;
            int bars = nt->rssi >= -55 ? 4 : nt->rssi >= -65 ? 3 : nt->rssi >= -75 ? 2 : 1;
            char sh[40];
            wlan_shown(sh, nt->ssid, 34);
            int k = 0;
            for (int q = 0; q < 4; q++) b[k++] = q < bars ? '#' : '.';
            b[k++] = ' ';
            const char *o = nt->secure ? "       " : bm_lang_tr(en ? "(open)  " : "(offen) ");
            while (*o && k < 20) b[k++] = *o++;
            while (b[k - 1] == ' ') k--;
            do b[k++] = ' '; while (k < 13);
            for (int q = 0; sh[q]; q++) b[k++] = sh[q];
            b[k] = 0;
            if (sel) osd_fill(f, x + cw, ly - 1, w - 2 * cw, ch + 1, white);
            int cur = !strcmp(nt->ssid, bm_wlan_ssid()) && bm_wlan_state() == BM_WLAN_CONNECTED;
            osd_text_raw(f, x + 2 * cw, ly, b, sel ? back : cur ? orange : white);
        }
        if (!n && !bm_wlan_scanning() && bm_wlan_state() == BM_WLAN_READY)
            osd_text(f, x + 2 * cw, y_top + ch / 2 + 2 * rh, en ? "No network found." : "Kein Netzwerk gefunden.", dim);
        if (bm_wlan_state() == BM_WLAN_STARTING || bm_wlan_state() == BM_WLAN_FAILED) {
            char st[48];
            wlan_state_text(st);
            osd_text(f, x + 2 * cw, y_top + ch / 2 + 2 * rh, st, orange);
        }
        help = en ? "Up/Down choose  Enter connect  Esc back" : "Hoch/Runter waehlen  Enter verbinden  Esc zurueck";
    }
    osd_fill(f, x + cw, y_bot - 3, w - 2 * cw, 1, dim);
    osd_text(f, x + cw, y_bot + ch / 2, help, dim);
}

/* "870 frei / 880 MB" - short, the value column is narrow */
static void osd_mem_text(char *buf, uint32_t fr, uint32_t tot)
{
    char *p = osd_dots(buf, fr >> 20);
    const char *t = osd_en() ? " free / " : " frei / ";
    while (*t) *p++ = *t++;
    p = osd_dots(p, (tot + (1u << 19)) >> 20);
    p[0] = ' '; p[1] = 'M'; p[2] = 'B'; p[3] = 0;
}
static int osd_own_name;          /* the value is a name the user gave: never translated */
static void osd_value_text(int item, char *buf)
{
    int v = osd_value(item);
    const char *s = 0;
    if (item >= OI_CF_0 && item <= OI_CF_LAST) {              /* v2.04: a configuration */
        const int en = osd_en(), run = item - OI_CF_0 == bm_cf_running();
        if (cf_said == item && bm_cf_error()) {
            char *p = buf; const char *t = bm_lang_tr(en ? "Did not work " : "Ging nicht "); while (*t && p < buf + 36) *p++ = *t++;
            p = osd_num(p, -bm_cf_error()); *p = 0; osd_own_name = 1; return;
        }
        s = osd_confirm == item ? (en ? "Enter = yes" : "Enter = ja") : !run ? "" : bm_cf_changed() ? (en ? "running (changed)" : "aktiv (anders)") : en ? "running" : "aktiv";
        for (; (*buf = *s) != 0; s++) buf++;
        return;
    }
    switch (item) {
    case OI_SCAN:
        if (!v) { s = osd_en() ? "Off" : "Aus"; break; }
        { char *p = osd_num(buf, v); p[0] = '%'; p[1] = 0; }
        return;
    case OI_MASK:
        if (!v) { s = osd_en() ? "Off" : "Aus"; break; }
        { char *p = osd_num(buf, 25 * v); p[0] = '%'; p[1] = 0; }
        return;
    case OI_SHAPE:   s = shape_names[v >= 0 && v < 6 ? v : 0]; break;
    case OI_LOOK:    s = look_names[v >= 0 && v < 3 ? v : 1]; break;
    case OI_SIZE:    s = faithful ? "Real TV" : size_names[v >= 0 && v < 5 ? v : 0]; break;
    case OI_SCALE:   s = scale_names[v & 7]; break;
    case OI_SOFT_H: case OI_SOFT_V: {char *p=osd_num(buf,v);p[0]='%';p[1]=0;} return;
    case OI_BRIGHT:  { char *p = osd_num(buf, bright_pct[v >= 0 && v < 5 ? v : 0]); p[0] = '%'; p[1] = 0; } return;
    case OI_GAMMA:   s = gamma_names[v >= 0 && v < 3 ? v : 0]; break;
    case OI_FLICKER: case OI_HUD: s = v ? (osd_en() ? "On" : "An") : (osd_en() ? "Off" : "Aus"); break;
    case OI_SAVE:    s = osd_saved ? "OK" : ""; break;               /* sačuvano kad igra završi */
    case OI_SS_SLOT:
        { char *p=osd_num(buf,v); *p=0; } return;
    case OI_SS_WRITE: case OI_SS_READ:
#ifdef FRF_SNAP_DEV_CAPTURE
        {unsigned n=frf_snap_slot_count();unsigned slot=(unsigned)(osd_ss_slot-1);
         int st=frf_snap_slot_status();
         s=frf_snap_readiness(n,osd_ss_slot,st);
         if(!s) {
            if(st==2)s="Saving";
            else if(st==5)s="Loading";
            else if(st==3&&item==OI_SS_WRITE)s="Saved";
            else if(st==4&&item==OI_SS_READ)s="Loaded";
            else if(st==-6)s="Busy";
            else if(st<0)s="Refused";
            else s=slot>=n?"No slot":item==OI_SS_READ&&!frf_snap_slot_used(slot)?"Empty":frf_snap_slot_used(slot)?"Used":"Ready";
         }}
#else
        s="No engine";
#endif
        break;
    case OI_HDMI_VOLUME:
        if (v == -1) { s = osd_en() ? "Mute" : "Stumm"; break; }
        {
            char *p=osd_num(buf,frf_osd_volume_pc(v)); *p++='%'; *p=0;
        }
        return;
    case OI_DISPLAY_DETAIL: s = v ? "Hires FX" : "Lores FX"; break;
    case OI_DF_SLOT: {
        char *p=osd_num(buf,v);*p++=' ';
        const char *n=aga_disk_slot_available(v-1) ? aga_disk_slot_name(v-1) : (osd_en() ? "Empty" : "Leer");
        for(int i=0;n[i] && i<14;i++) *p++=n[i];
        *p=0;
        return;
    }
    case OI_DF0_INSERT: case OI_DF1_INSERT: {
        int e=osd_en();
        if(osd_adf_result==1) s=e?"No ADF":"Kein ADF";
        else if(osd_adf_result==3) s=e?"Changed":"Geaendert";
        else if(osd_adf_result==2) s=e?"Inserted":"Eingelegt";
        else s=aga_disk_slot_available(osd_adf_slot-1) ? (e?"Ready":"Bereit") : (e?"No ADF":"Kein ADF");
        break;
    }
    case OI_DF0_EJECT: case OI_DF1_EJECT: {
        int e=osd_en();
        s=osd_adf_result==3?(e?"Changed":"Geaendert"):v?(e?"Inserted":"Eingelegt"):(e?"Empty":"Leer");
        break;
    }
    case OI_AMIGA_RESET: s=osd_reset_confirm ? (osd_en() ? "Confirm" : "Enter = ja") : ""; break;
    case OI_MODEL: {
        osd_own_name = 1;
        const char *n = bm_osd_model_name(bm_osd_model());
        int i = 0;
        for (; n[i] && i < 16; i++) buf[i] = n[i];
        if (bm_osd_model_changed()) buf[i++] = '*';
        buf[i] = 0;
        return;
    }
    case OI_KICK: bm_osd_kick_text(buf, 19); return;
    case OI_CPU: s = "68040 JIT"; break;
    case OI_CHIPSET: s = bm_osd_ecs() ? "ECS" : "AGA"; break;
    case OI_VIDEO: {
        extern int bm_osd_ntsc_pending(void);
        s = bm_osd_ntsc() ? (bm_osd_ntsc_pending() ? (osd_en() ? "NTSC (restart)" : "NTSC (Neustart)") : "NTSC")
                          : (bm_osd_ntsc_pending() ? (osd_en() ? "PAL (restart)" : "PAL (Neustart)") : "PAL");
        break;
    }
    case OI_CHIPRAM: v = bm_osd_chip_kb(); s = v == 512 ? "512 KB" : v == 1024 ? "1 MB" : "2 MB"; break;
    case OI_Z2RAM: s = bm_osd_z2_mb() ? "8 MB (Zorro II)" : "Max"; break;    /* v1.91: 8 MB: for programs with 24-bit addresses */
    case OI_FASTRAM: {
        /* Pi4000: what AmigaOS has, like the Workbench title - free and
           total of every memory that is not Chip RAM, in bytes */
        uint32_t fr, tot;
        if (osd_amiga_fastmem(1, &fr, &tot)) { osd_mem_text(buf, fr, tot); return; }
    }
        v = bm_osd_z3_mb();
        if (!v) { s = osd_en() ? "None" : "Keins"; break; }
        { char *p = osd_num(buf, v); p[0] = ' '; p[1] = 'M'; p[2] = 'B'; p[3] = 0; }
        return;
    case OI_EMURAM: {   /* v1.26: the Pi's RAM that Emu68 gives AmigaOS beside the board */
        uint32_t fr, tot;
        if (osd_amiga_fastmem(0, &fr, &tot) && tot) { osd_mem_text(buf, fr, tot); return; }
        if (bm_osd_z2_mb()) { s = osd_en() ? "None" : "Keins"; break; }
        s = osd_en() ? "- (no AmigaOS)" : "- (kein AmigaOS)";
        break;
    }
    case OI_WLAN_ON: s = bm_wlan_cfg_on() ? (osd_en() ? "On" : "An") : (osd_en() ? "Off" : "Aus"); break;
    case OI_WLAN_NET: {
        const char *c = bm_wlan_ssid();
        char sv[33], pw[65];
        if (!c[0] && bm_wlan_cfg_saved(sv, pw)) c = sv;
        if (!c[0]) { s = osd_en() ? "choose ..." : "waehlen ..."; break; }
        wlan_shown(buf, c, 30);
        osd_own_name = 1;
        return;
    }
    case OI_WLAN_STATE: wlan_state_text(buf); return;
    case OI_LAN: {                                       /* v2.05: "On - 1000 Mbit/s" */
        const int en = osd_en(), st = bm_lan_state();
        if (!bm_lan_on) { s = en ? "Off" : "Aus"; break; }
        if (st == BM_LAN_FAILED) { s = en ? "error" : "Fehler"; break; }
        if (st == BM_LAN_NOCABLE) { s = en ? "On - no cable" : "An - kein Kabel"; break; }
        if (st != BM_LAN_UP) { s = en ? "On" : "An"; break; }
        const char *a = en ? "On - " : "An - ";
        char *p = buf;
        while (*a) *p++ = *a++;
        p = osd_num(p, bm_lan_speed());
        for (a = " Mbit/s"; *a; ) *p++ = *a++;
        *p = 0;
        return;
    }
    case OI_WLAN_ADDR: {
        char ip[16];
        if (!bm_net_ip(ip)) { s = "-"; break; }
        const char *a = "http://";
        char *p = buf;
        while (*a) *p++ = *a++;
        for (int i = 0; ip[i]; i++) *p++ = ip[i];
        *p = 0;
        return;
    }
    case OI_WLAN_SMB: {                                  /* Windows Explorer / Mac Finder */
        char ip[16];
        s = bm_net_ip(ip) ? "\\\\PI4000\\amiga" : "-";
        break;
    }
    case OI_WLAN_SMBPW: { extern const char *bm_net_smb_password(void); s = bm_net_smb_password(); break; }
    case OI_CD0AUTO: { extern volatile int bm_cd_auto; s = bm_cd_auto ? (osd_en() ? "On" : "An") : (osd_en() ? "Off" : "Aus"); break; }
    case OI_LOG: { extern int bm_osd_log(void); s = bm_osd_log() ? (osd_en() ? "On" : "An") : (osd_en() ? "Off" : "Aus"); break; }   /* v1.94 (bm_log.c) */
    case OI_RTG32: { extern volatile int bm_rtg32;       /* v2.06 */
        s = bm_rtg32 == 1 ? (osd_en() ? "ARGB only" : "nur ARGB") : bm_rtg32 == 2 ? (osd_en() ? "BGRA only" : "nur BGRA") : "ARGB + BGRA"; break; }
    case OI_USBAUTO: { s = bm_usb_auto ? (osd_en() ? "On" : "An") : (osd_en() ? "Off" : "Aus"); break; }
    case OI_USB: {                                       /* v1.57: "MYSTICK: eject", "7,5 GB: mount" */
        int st = bm_usbd_state(), en = osd_en();
        if (st == BM_USBD_NONE) { s = en ? "no stick" : "kein Stick"; break; }
        if (st == BM_USBD_NOFS) { s = en ? "no FAT32/exFAT" : "kein FAT32/exFAT"; break; }
        char *p = buf;
        if (st == BM_USBD_MOUNTED || st == BM_USBD_BUSY) {
            const char *l = bm_usbd_label();
            for (int i = 0; l[i] && i < 14; i++) *p++ = l[i];
        } else {
            uint32_t mb = bm_usbd_mb();
            if (mb >= 1024u) { p = osd_num(p, (int)(mb / 1024u)); *p++ = en ? '.' : ','; p = osd_num(p, (int)(mb % 1024u * 10u / 1024u)); *p++ = ' '; *p++ = 'G'; *p++ = 'B'; }
            else { p = osd_num(p, (int)mb); *p++ = ' '; *p++ = 'M'; *p++ = 'B'; }
        }
        const char *a = st == BM_USBD_BUSY ? (en ? ": in use" : ": in Benutzung") : st == BM_USBD_MOUNTED ? (en ? ": eject" : ": auswerfen") : (en ? ": mount" : ": einhaengen");
        while (*a) *p++ = *a++;
        *p = 0;
        return;
    }
    case OI_WLAN_AMIGA: {   /* v1.47: behind the Pi (10.0.2.15) or its own address in the home network */
        extern volatile int bm_anet_lan;
        extern uint32_t bm_anet_lan_ip(void);
        if (!bm_anet_lan) { s = osd_en() ? "Behind the Pi" : "Hinter dem Pi"; break; }
        uint32_t a = bm_anet_lan_ip();
        if (!a) { s = osd_en() ? "Own address" : "Eigene Adresse"; break; }
        const char *t = osd_en() ? "Own " : "Eigene ";
        char *p = buf;
        while (*t) *p++ = *t++;
        for (int i = 3; i >= 0; i--) { p = osd_num(p, (int)((a >> (8 * i)) & 255u)); if (i) *p++ = '.'; }
        *p = 0;
        return;
    }
    case OI_LANG: s = bm_osd_lang_name(); break;         /* English, Deutsch, the files in amiga/sys/lang */
    case OI_AUDIO_OUT: {
        extern int bm_osd_audio_out(void);
        int o = bm_osd_audio_out();
        s = o == 2 ? "USB" : o == 1 ? (osd_en() ? "Jack" : "Klinke") : "HDMI";
        break;
    }
    case OI_KBJOY: {
        static const char *const de[5] = { "Aus", "Pfeile+Strg", "Ziffernbl.+0", "WASD+Alt", "Pfeile+Strg+Alt" };
        static const char *const en[5] = { "Off", "Arrows+Ctrl", "Keypad+0", "WASD+Alt", "Arrows+Ctrl+Alt" };
        s = (osd_en() ? en : de)[bm_osd_kbjoy()];
        break;
    }
    case OI_PAD_INFO: {
        extern uint32_t frf_tinyusb_gamepad_count(void) __attribute__((weak));
        int n = frf_tinyusb_gamepad_count ? (int)frf_tinyusb_gamepad_count() : 0;
        /* v1.72: Bluetooth's count too, and one that is there but cannot be used is said to be there */
        extern int bm_bt_pads(void);
        extern volatile uint32_t bm_pad_refused __attribute__((weak));
        int bt = bm_bt_pads();
        uint32_t no = &bm_pad_refused ? bm_pad_refused : 0;
        if (!n && !bt && no) {
            char *p = buf;
            for (int i = 28; i >= 0; i -= 4) { *p++ = "0123456789ABCDEF"[no >> i & 15u]; if (i == 16) *p++ = ':'; }
            for (const char *t = osd_en() ? " not supported" : " geht nicht"; *t; ) *p++ = *t++;
            *p = 0;
            return;
        }
        if (!n && bt) { s = osd_en() ? "Bluetooth connected" : "Bluetooth verbunden"; break; }
        if (!n) { s = osd_en() ? "none connected" : "keiner verbunden"; break; }
        char *p = osd_num(buf, n);
        const char *t = osd_en() ? " connected" : " verbunden";
        while (*t) *p++ = *t++;
        *p = 0;
        return;
    }
    case OI_PAD_PORT: { extern volatile int bm_pad_port1; s = bm_pad_port1 ? "Port 1" : "Port 2"; break; }
    case OI_PI_TEMP: {           /* "54 C", "gebremst" when the firmware holds it back */
        extern int bm_osd_temp(uint32_t *thr);
        uint32_t thr = 0;
        int t = bm_osd_temp(&thr);
        if (t < 0) { s = "-"; break; }
        char *p = osd_num(buf, t);
        *p++ = ' '; *p++ = 'C';
        if (thr & 0x6u) { const char *x = osd_en() ? "  throttled" : "  gebremst"; while (*x) *p++ = *x++; }
        if (thr & 0x1u) { const char *x = osd_en() ? "  low voltage" : "  Unterspannung"; while (*x) *p++ = *x++; }
        *p = 0;
        return;
    }
    case OI_PI_MHZ: {
        extern int bm_osd_temp(uint32_t *thr);
        extern int bm_osd_arm_mhz(void);
        uint32_t thr;
        (void)bm_osd_temp(&thr);               /* the same reading, every 2 s */
        int m = bm_osd_arm_mhz();
        if (m <= 0) { s = "-"; break; }
        char *p = osd_num(buf, m);
        const char *t = " MHz"; while (*t) *p++ = *t++;
        *p = 0;
        return;
    }
    case OI_STEREO: {
        static const char *const de[5] = { "Amiga (100%)", "75%", "50%", "25%", "Mono" };
        static const char *const en[5] = { "Amiga (100%)", "75%", "50%", "25%", "Mono" };
        s = (osd_en() ? en : de)[bm_osd_stereo() % 5];
        break;
    }
    case OI_PSEUDO: {
        if (!bm_osd_pseudo()) { s = osd_en() ? "Off" : "Aus"; break; }
        char *p = osd_num(buf, bm_osd_pseudo()); *p++ = '%'; *p = 0; return; }
    case OI_PSDELAY: { char *p = osd_num(buf, bm_osd_pseudo_ms()); *p++ = ' '; *p++ = 'm'; *p++ = 's'; *p = 0; return; }
    case OI_CDMUSIC: { char *p = osd_num(buf, bm_osd_cdmusic()); *p++ = '%'; *p = 0; return; }
    case OI_FLSOUND: { char *p = osd_num(buf, bm_osd_floppyvol()); *p++ = '%'; *p = 0; return; }
    case OI_MOUSE_SPEED: { char *p = osd_num(buf, bm_osd_mouse_pct()); *p++ = '%'; *p = 0; return; }
    case OI_CPUSPEED: s = bm_osd_cpuspeed_name(osd_en()); break;
    case OI_PAD_DEF: s = pp_said == item ? (osd_en() ? "Done" : "Erledigt") : "Enter"; break;
    case OI_PP_SET: {        /* v1.76: "Shooter", "Shooter (changed)" */
        if (!bm_pp_count()) { s = osd_en() ? "none saved" : "keins gespeichert"; break; }
        if (bm_pp_current() < 0) { s = osd_en() ? "none" : "keins"; break; }
        wlan_shown(buf, bm_pp_name(bm_pp_current()), 24);
        osd_own_name = 1;
        if (bm_pp_changed()) { char *p = buf + osd_rawlen(buf); const char *t = bm_lang_tr(osd_en() ? " (changed)" : " (anders)"); while (*t && p < buf + 46) *p++ = *t++; *p = 0; }
        return;
    }
    case OI_PP_SAVE: case OI_PP_DEL: {
        if (pp_said == item) {
            if (!pp_code) { s = item == OI_PP_SAVE ? (osd_en() ? "Saved" : "Gespeichert") : (osd_en() ? "Deleted" : "Geloescht"); break; }
            char *p = buf; const char *t = osd_en() ? "Not on the card " : "Nicht auf Karte "; while (*t) *p++ = *t++;
            p = osd_num(p, -pp_code); *p = 0; return;
        }
        s = item == OI_PP_SAVE ? "Enter" : bm_pp_current() < 0 ? "-" : osd_confirm == OI_PP_DEL ? (osd_en() ? "Enter = yes" : "Enter = ja") : "Enter";
        break;
    }
    case OI_CF_SAVE:
        if (!bm_osd_sd_ok()) { s = "-"; break; }
        if (cf_said == item && cf_code) {
            char *p = buf; const char *t = osd_en() ? "Not on the card " : "Nicht auf Karte "; while (*t) *p++ = *t++;
            p = osd_num(p, -cf_code); *p = 0; return;
        }
        s = cf_said != item ? "Enter" : bm_osd_needs_restart() ? (osd_en() ? "Saved, not restarted yet" : "Gespeichert, noch kein Neustart") : (osd_en() ? "Saved" : "Gespeichert");
        break;
    case OI_CF_DEL:
        if (cf_said == item) { s = cf_code ? (osd_en() ? "Not deleted" : "Nicht geloescht") : (osd_en() ? "Deleted" : "Geloescht"); break; }
        if (osd_confirm == item) { s = osd_en() ? "Enter = yes" : "Enter = ja"; break; }
        { int q = 0; for (const char *t = bm_cf_name(cf_del); t[q] && q < 40; q++) buf[q] = t[q]; buf[q] = 0; }
        osd_own_name = 1;
        return;
    case OI_UPDATE: {    /* v1.94 (bm_update.c) */
        int st = bm_upd_state();
        if (st == BM_UPD_NEW || st == BM_UPD_FULL) {
            char *p = buf; *p++ = 'v';
            for (const char *t = bm_upd_version(); *t; ) *p++ = *t++;
            for (const char *t = osd_en() ? " is there" : " ist da"; *t; ) *p++ = *t++;
            *p = 0; return;
        }
        s = st == BM_UPD_NONE ? (osd_en() ? "Newest version" : "Neueste Version") : (osd_en() ? "Enter: look for one" : "Enter: suchen");
        break;
    }
    case OI_REALFLPW: {  /* writing to the real drive's disks: Off, On (disk protected) ... */
        extern int bm_osd_realflpw(void), bm_osd_realflpw_boot(void), bm_osd_realflp_boot(void);
        extern int bm_real_wp(void) __attribute__((weak));
        extern volatile int bm_gw_state __attribute__((weak));
        int on = bm_osd_realflpw(), e = osd_en();
        if (on != bm_osd_realflpw_boot()) s = on ? (e ? "On (restart)" : "An (Neustart)") : (e ? "Off (restart)" : "Aus (Neustart)");
        else if (!on) s = e ? "Off" : "Aus";
        else if (bm_osd_realflp_boot() >= 0 && &bm_gw_state && bm_gw_state == 5 && bm_real_wp)   /* 5: GW_DISK, a disk in */
            s = bm_real_wp() ? (e ? "On (protected)" : "An (geschuetzt)") : (e ? "On" : "An");
        else s = e ? "On" : "An";
        break;
    }
    case OI_FAKEID: {    /* what Amiga software takes Pi4000 for (boards/frf_fakeid.c) */
        int on = bm_osd_fakeid();
        s = !bm_osd_fakeid_changed() ? (on ? "UAE" : osd_en() ? "Off" : "Aus")
          : on ? (osd_en() ? "UAE (restart)" : "UAE (Neustart)") : (osd_en() ? "Off (restart)" : "Aus (Neustart)");
        break;
    }
    case OI_QUICK: {     /* v1.77 (bm_quick.h) */
        extern int bm_osd_quick(void), bm_quick_fast(void);
        int on = bm_osd_quick();
        s = !on ? (bm_quick_fast() ? (osd_en() ? "Off (next start)" : "Aus (naechster Start)") : (osd_en() ? "Off" : "Aus"))
                : bm_quick_fast() ? (osd_en() ? "On" : "An") : (osd_en() ? "On (next start)" : "An (naechster Start)");
        break;
    }
    case OI_FOLLOW: {    /* v1.75: "On (+0.16%)" - how much faster the Amiga runs */
        if (!bm_follow_on) { s = osd_en() ? "Off" : "Aus"; break; }
        if (bm_follow_on == 2) {                             /* v1.81: the HDMI frame follows the Amiga's */
            extern int aga_video_lockstep_state(void);
            s = aga_video_lockstep_state() < 0 ? (osd_en() ? "HDMI lockstep (inactive)" : "HDMI-Lockstep (inaktiv)") : osd_en() ? "HDMI lockstep" : "HDMI-Lockstep";
            break;
        }
        int32_t c = (int32_t)(((int64_t)bm_follow_e * 10000 + (bm_follow_e < 0 ? -354690 : 354690)) / FO_E_HZ);
        char *p = buf;
        const char *t = osd_en() ? "On (" : "An (";
        while (*t) *p++ = *t++;
        *p++ = c < 0 ? '-' : '+';
        if (c < 0) c = -c;
        p = osd_num(p, c / 100); *p++ = osd_en() ? '.' : ','; *p++ = (char)('0' + c / 10 % 10); *p++ = (char)('0' + c % 10);
        *p++ = '%'; *p++ = ')'; *p = 0;
        return;
    }
    case OI_CHIPSPEED: { /* v1.52: 7 MHz like an A4000, or not held back */
        s = (bm_chip_read() & CHIP_FAST) ? (osd_en() ? "Fast" : "Schnell") : (osd_en() ? "Real (7 MHz)" : "Echt (7 MHz)"); break; }
    case OI_HDFNEW: {            /* "100 MB", "Anlegen 40%", "Neu1.hdf angelegt" */
        uint32_t done; const char *nm;
        int st = bm_osd_hdfnew_state(&done, &nm), mb = bm_osd_hdfnew_mb();
        char *p = buf;
        const char *t;
        if (st == 1) {
            t = osd_en() ? "making " : "wird angelegt ";
            while (*t) *p++ = *t++;
            p = osd_num(p, (int)(done * 100u / (uint32_t)mb)); *p++ = '%'; *p = 0;
            return;
        }
        if (st == 2) { while (*nm && p < buf + 20) *p++ = *nm++; t = osd_en() ? " made" : " angelegt"; while (*t) *p++ = *t++; *p = 0; return; }
        if (st < 0) { t = osd_en() ? "error " : "Fehler "; while (*t) *p++ = *t++; osd_num(p, -st); return; }
        if (!mb) { t = osd_en() ? "Folder  Enter" : "Ordner  Enter"; while (*t) *p++ = *t++; *p = 0; return; }   /* v1.39 */
        p = osd_num(p, mb >= 1000 ? mb / 1000 : mb);
        t = mb >= 1000 ? " GB  Enter" : " MB  Enter";
        while (*t) *p++ = *t++;
        *p = 0;
        return;
    }
    case OI_BT_ON: { extern volatile int bm_bt_enable; s = bm_bt_enable ? (osd_en() ? "On" : "An") : (osd_en() ? "Off" : "Aus"); break; }
    case OI_BT_STATE: { extern void bm_bt_status(char *o, int en); bm_bt_status(buf, osd_en()); return; }
    case OI_BT_SCAN: case OI_BT_AUDIO_SCAN: {
        extern int bm_bt_ready(void), bm_bt_scanning(void), bm_bt_scan_left(void);
        if (!bm_bt_ready()) { s = "-"; break; }
        if (bm_bt_scanning()) {                        /* sucht, sucht., sucht.., sucht... */
            uint64_t c, f;
            __asm__ volatile("mrs %0, cntvct_el0" : "=r"(c));
            __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
            int dots = f ? (int)((c / (f * 4 / 10)) % 4) : 3;
            const char *t = osd_en() ? "searching" : "sucht";
            char *p = buf;
            while (*t) *p++ = *t++;
            for (int i = 0; i < 3; i++) *p++ = i < dots ? '.' : ' ';
            *p = 0;
            (void)bm_bt_scan_left;
            return;
        }
        s = "Enter"; break;
    }
    case OI_BT_DEV0: case OI_BT_DEV1: case OI_BT_DEV2: case OI_BT_DEV3: {
        extern int bm_bt_found(void);
        int i = item - OI_BT_DEV0;
        if (i >= bm_bt_found()) s = "";
        else if (bm_bt_found_audio(i)) {
            switch (bm_bt_found_audio_state(i)) {
            case BT_AUDIO_BUSY: s = osd_en() ? "Pairing..." : "Koppelt..."; break;
            case BT_AUDIO_SAVED: s = osd_en() ? "Paired (saved)" : "Gekoppelt"; break;
            case BT_AUDIO_FAILED: s = osd_en() ? "Failed - retry" : "Erneut versuchen"; break;
            case BT_AUDIO_UNSAVED: s = osd_en() ? "Not saved - retry" : "Nicht gespeichert"; break;
            default: s = osd_en() ? "Enter = pair audio" : "Enter = koppeln"; break;
            }
        }
        else s = osd_en() ? "Enter = pair" : "Enter = koppeln";
        break;
    }
    case OI_BT_AUDIO_LINK:
        switch (bm_bt_audio_link_state()) {
        case BT_LINK_OFF: s = osd_en() ? "Off" : "Aus"; break;
        case BT_LINK_NO_BOND: s = osd_en() ? "Pair first" : "Erst koppeln"; break;
        case BT_LINK_CONNECTING: s = osd_en() ? "Connecting..." : "Verbindet..."; break;
        case BT_LINK_SDP: case BT_LINK_AVDTP: s = osd_en() ? "Connecting..." : "Verbindet..."; break;
        case BT_LINK_READY: s = osd_en() ? "Connected" : "Verbunden"; break;
        case BT_LINK_FAILED: s = osd_en() ? "Failed - retry" : "Erneut versuchen"; break;
        case BT_LINK_CLOSING: s = osd_en() ? "Disconnecting" : "Trennt..."; break;
        default: s = osd_en() ? "Enter = connect" : "Enter = verbinden"; break;
        }
        break;
    case OI_BT_PAIRED: {
        extern int bm_bt_paired(void);
        if (osd_bt_forget) { s = osd_en() ? "Enter = forget all" : "Enter = alle vergessen"; break; }
        osd_num(buf, bm_bt_paired());
        return;
    }
    case OI_AUDCH: {
        int k = osd_audch;
        if (!k) { s = osd_en() ? "All" : "Alle"; break; }
        const char *t = k <= 4 ? (osd_en() ? "Only " : "Nur ") : (osd_en() ? "All but " : "Ohne ");
        char *p = buf;
        while (*t) *p++ = *t++;
        *p++ = (char)('0' + (k <= 4 ? k - 1 : k - 5)); *p = 0;
        return;
    }
    case OI_AFILTER: {           /* the A500's / the A1200's (= A4000's) low-pass, HDMI */
        static const char *const de[3] = { "Aus", "A500", "A1200/A4000 (LED)" }, *const en[3] = { "Off", "A500", "A1200/A4000 (LED)" };
        s = (osd_en() ? en : de)[bm_osd_afilter() % 3];
        break;
    }
    case OI_PAD_FIRE: case OI_PAD_FIRE2: case OI_PAD_UP: case OI_PAD_AUTO: case OI_PAD_MENU: {
        if (osd_learn == item) { s = osd_en() ? "press a button..." : "Taste druecken..."; break; }
        volatile int *pb = osd_pad_button(item);
        int b = pb ? *pb : 0;
        if (!b) { s = osd_en() ? "none" : "keine"; break; }
        const char *t = osd_en() ? "Button " : "Taste ";
        char *p = buf;
        while (*t) *p++ = *t++;
        p = osd_num(p, b);
        if (b <= 13 && bm_padset_named()) {        /* v1.70: its name too */
            static const char *const nm[13] = { "X/A", "O/B", "[]/X", "^/Y", "L1", "R1", "L2", "R2", "Select", "Start", "L3", "R3", "Home" };
            *p++ = ' '; *p++ = '(';
            for (t = nm[b - 1]; *t; ) *p++ = *t++;
            *p++ = ')'; *p = 0;
        }
        return;
    }
    case OI_PS_DEV: {
        uint32_t k = bm_ps_key;
        if (!k) { s = osd_en() ? "press a button on it" : "Taste am Controller druecken"; break; }
        if (bm_ps_kind == BM_PADKIND_NAMED) { s = "Bluetooth"; break; }
        char *p = buf;
        for (const char *t = "USB "; *t; ) *p++ = *t++;
        for (int i = 28; i >= 0; i -= 4) { *p++ = "0123456789ABCDEF"[k >> i & 15u]; if (i == 16) *p++ = ':'; }
        *p = 0;
        return;
    }
    case OI_PS_ALL: s = osd_learn && ps_all ? (osd_en() ? "running" : "laeuft") : (osd_en() ? "Enter = start" : "Enter = los"); break;
    case OI_PS_RESET: s = bm_padset_has() ? "Enter" : (osd_en() ? "none" : "keins"); break;
    case OI_PS_UP: case OI_PS_DOWN: case OI_PS_LEFT: case OI_PS_RIGHT: case OI_PS_S: case OI_PS_E: case OI_PS_W: case OI_PS_N:
    case OI_PS_L1: case OI_PS_R1: case OI_PS_L2: case OI_PS_R2: case OI_PS_L3: case OI_PS_R3: case OI_PS_SELECT: case OI_PS_START: case OI_PS_HOME: {
        char *p = buf;
        const char *t;
        if (osd_learn == item) {
            for (t = osd_en() ? "press it..." : "druecken..."; *t; ) *p++ = *t++;
            if (ps_all) {
                uint64_t now = osd_now();
                *p++ = ' ';
                p = osd_num(p, now < ps_until ? (int)((ps_until - now) / osd_hz()) + 1 : 0);
            }
            *p = 0;
            return;
        }
        uint8_t m[BM_PADSET_N];
        if (osd_learn && ps_all) {
            if (item > osd_learn) { s = "-"; break; }
            memcpy(m, ps_src, sizeof m);
        } else if (!bm_ps_key) { s = "-"; break; }
        else bm_padset_get(m);
        int b = m[ps_index(item)];
        if (!b) { s = osd_en() ? "none" : "keine"; break; }
        if (b > 28) {
            static const char *const de[4] = { "Richtung links", "Richtung rechts", "Richtung hoch", "Richtung runter" },
                              *const en[4] = { "Direction left", "Direction right", "Direction up", "Direction down" };
            s = (osd_en() ? en : de)[(b - 29) & 3];
            break;
        }
        for (t = osd_en() ? "Button " : "Taste "; *t; ) *p++ = *t++;
        osd_num(p, b);
        return;
    }
    case OI_PAD_CD32: s = bm_pad_cd32 ? (osd_en() ? "On" : "An") : (osd_en() ? "Off" : "Aus"); break;
    case OI_PAD_RATE: {
        extern volatile int bm_pad_rate;
        static const char *const de[3] = { "langsam", "mittel", "schnell" }, *const en[3] = { "slow", "medium", "fast" };
        s = (osd_en() ? en : de)[bm_pad_rate % 3];
        break;
    }
    case OI_RCTRL: { extern volatile int bm_rctrl_ramiga; s = bm_rctrl_ramiga ? (osd_en() ? "Right Amiga" : "Rechte Amiga") : (osd_en() ? "Ctrl" : "Strg"); break; }
    case OI_KB_AUTO: { extern volatile int bm_kb_auto; s = bm_kb_auto ? (osd_en() ? "On" : "An") : (osd_en() ? "Off" : "Aus"); break; }
    case OI_PAD_HELD: {          /* the first pad's buttons, to see their numbers */
        extern volatile uint32_t bm_pad_raw;
        uint32_t r = bm_pad_raw;
        char *p = buf;
        for (int i = 0; i < 20 && p < buf + 30; i++)
            if (r & (1u << i)) { p = osd_num(p, i + 1); *p++ = ' '; }
        if (p == buf) { const char *t = "-"; while (*t) *p++ = *t++; }
        *p = 0;
        return;
    }
    case OI_HDMIMODE: {
        extern int bm_osd_hdmi_auto_res(void);
        int hm = bm_osd_hdmi_native(), ar = hm == 4 && !bm_osd_hdmi_changed() ? bm_osd_hdmi_auto_res() : -1;
        char *p = buf;
        const char *t;
        if (hm == 4) {   /* v1.15: Automatisch (what it picked for this monitor) */
            t = osd_en() ? "Auto" : "Automatisch";
            while (*t) *p++ = *t++;
            if (ar >= 0) {
                t = ar == 5 ? (osd_en() ? " (monitor)" : " (Monitor)") : ar == 3 ? (bm_osd_ntsc() ? " (480p)" : " (576p)") : ar == 2 ? " (720p)" : " (1080p)";
                while (*t) *p++ = *t++;
            }
            t = "";
        } else
            t = hm == 1 ? (osd_en() ? "Monitor's own mode" : "Monitor-Aufloesung")
              : hm == 2 ? (bm_osd_ntsc() ? "720p 60 Hz" : "720p 50 Hz")
                        : (bm_osd_ntsc() ? "1080p 60 Hz" : "1080p 50 Hz");
        while (*t) *p++ = *t++;
        if (bm_osd_hdmi_changed()) { t = osd_en() ? " (restart)" : " (Neustart)"; while (*t) *p++ = *t++; }
        *p = 0;
        return;
    }
    case OI_REALFLP: {   /* DF0 or DF1 is a real drive (bm_gw.c): and what is with it */
        extern int bm_osd_realflp(void), bm_osd_realflp_boot(void);
        extern volatile int bm_gw_state __attribute__((weak));
        static char t[48];
        int v = bm_osd_realflp(), b = bm_osd_realflp_boot(), e = osd_en(), st = &bm_gw_state ? bm_gw_state : 0;
        static const char *const en[6] = { "not found", "starting", "old firmware", "no drive", "no disk", "disk in" };
        static const char *const de[6] = { "nicht gefunden", "startet", "Firmware alt", "kein Laufwerk", "leer", "Diskette drin" };
        const char *x = v != b ? (e ? "restart" : "Neustart") : v < 0 ? "" : (e ? en : de)[st >= 0 && st < 6 ? st : 0];
        const char *a = v < 0 ? (e ? "Off" : "Aus") : v ? "DF1" : "DF0";
        x = bm_lang_tr(x); a = bm_lang_tr(a);           /* put together below: each piece in a language from a file */
        int k = 0;
        while (*a && k < 20) t[k++] = *a++;                /* a file may say anything, t has 48 */
        if (*x) { t[k++] = ' '; t[k++] = '('; while (*x && k < 46) t[k++] = *x++; t[k++] = ')'; }
        t[k] = 0;
        s = t;
        break;
    }
    case OI_FLTURBO: s = bm_osd_turbo() ? (osd_en() ? "On" : "An") : (osd_en() ? "Off" : "Aus"); break;
    case OI_PICLOCK: {           /* "80% (960 MHz)" */
        char *p = osd_num(buf, bm_osd_clock_pct());
        *p++ = '%';
        int mhz = bm_osd_clock_mhz();
        if (mhz) { *p++ = ' '; *p++ = '('; p = osd_num(p, mhz); const char *t = " MHz)"; while (*t) *p++ = *t++; }
        *p = 0;
        return;
    }
    case OI_PAUSE: s = bm_osd_pause() ? (osd_en() ? "On" : "An") : (osd_en() ? "Off" : "Aus"); break;
    case OI_ACT_SAVE:
        if (!bm_osd_sd_ok()) {                    /* with the error, for the diagnosis */
            const char *e = osd_en() ? "No SD " : "Keine SD ";
            char *p = buf;
            while (*e) *p++ = *e++;
            osd_num(p, bm_osd_sd_err());
            return;
        }
        else if (osd_act_result < 0) { char *p = buf; const char *e = osd_en() ? "Error " : "Fehler "; while (*e) *p++ = *e++; osd_num(p, osd_act_result); return; }
        else if (osd_act_result == 2) s = osd_en() ? "Saved" : "Gespeichert";
        else if (osd_confirm == OI_ACT_SAVE) s = osd_en() ? "Enter = yes" : "Enter = ja";
        else s = bm_osd_needs_restart() ? (osd_en() ? "+ restart" : "+ Neustart") : "";
        break;
    case OI_ACT_RESTART: s = osd_confirm == OI_ACT_RESTART ? (osd_en() ? "Enter = yes" : "Enter = ja") : ""; break;
    case OI_ACT_OFF:     s = osd_confirm == OI_ACT_OFF ? (osd_en() ? "Enter = yes" : "Enter = ja") : ""; break;
    case OI_ACT_DEFAULT: s = osd_act_result == 1 ? "OK" : ""; break;
    case OI_CAT_SYSTEM: case OI_CAT_MEM: case OI_CAT_DISPLAY: case OI_CAT_FLOPPY: case OI_CAT_MENU: case OI_CAT_PAD:
    case OI_CAT_DRIVES: case OI_CAT_SOUND: case OI_CAT_BT: case OI_CAT_PADSET: case OI_CAT_CONF:
        s = ">"; break;
    case OI_NFLOPPY: {
        char *p = osd_num(buf, bm_osd_nfloppy());
        if (bm_osd_nfloppy() != bm_osd_nfloppy_boot()) { const char *t = osd_en() ? " (restart)" : " (Neustart)"; while (*t) *p++ = *t++; }
        *p = 0;
        return;
    }
    case OI_DH0: case OI_DH1: case OI_DH2: case OI_DH3: case OI_DH4:
    case OI_DH5: case OI_DH6: case OI_DH7: case OI_DH8: case OI_DH9:
    case OI_DH10: case OI_DH11: case OI_DH12: case OI_DH13: case OI_DH14: case OI_DH15:
        bm_osd_hd_text(item - OI_DH0, buf, 27);
        return;
    case OI_CD0:
        bm_osd_cd_text(buf, 27);
        return;
    case OI_KBINFO: {
        /* where key presses get lost: USB reports, key changes from them,
           codes the menu/Amiga took, codes dropped for a full queue */
        extern void frf_native_usb_keyboard_stats(uint32_t out[5]) __attribute__((weak));
        extern volatile uint32_t frf_osd_input_drained;
        extern void frf_vcia_keyboard_stats(uint32_t *, uint32_t *, uint32_t *, uint32_t *, uint32_t *);
        uint32_t k[5] = { 0 }, dep = 0, peak = 0, drops = 0, to = 0, ack = 0;
        if (frf_native_usb_keyboard_stats) frf_native_usb_keyboard_stats(k);
        frf_vcia_keyboard_stats(&dep, &peak, &drops, &to, &ack);
        char *p = buf;
        *p++ = 'U'; p = osd_num(p, (int)(k[0] % 10000u)); *p++ = ' ';
        *p++ = 'T'; p = osd_num(p, (int)(k[1] % 10000u)); *p++ = ' ';
        *p++ = 'M'; p = osd_num(p, (int)(frf_osd_input_drained % 10000u)); *p++ = ' ';
        *p++ = 'X'; p = osd_num(p, (int)(drops % 1000u));
        *p = 0;
        return;
    }
    case OI_KBTIME: {
        /* worst cases since boot, in ms: K = USB key to menu, U = USB loop
           round, C = pause of the keyboard service (core 3), H = longest
           cursor key hold the keyboard reported */
        extern volatile uint32_t bm_key_latency_max_us, bm_usb_loop_max_us,
                                 bm_vcia_gap_max_us, bm_kbd_hold_max_us;
        char *p = buf;
        *p++ = 'K'; p = osd_num(p, (int)(bm_key_latency_max_us / 1000u % 10000u)); *p++ = ' ';
        *p++ = 'U'; p = osd_num(p, (int)(bm_usb_loop_max_us / 1000u % 10000u)); *p++ = ' ';
        *p++ = 'C'; p = osd_num(p, (int)(bm_vcia_gap_max_us / 1000u % 10000u)); *p++ = ' ';
        *p++ = 'H'; p = osd_num(p, (int)(bm_kbd_hold_max_us / 1000u % 10000u));
        *p = 0;
        return;
    }
    case OI_HDINFO: {
        extern void bm_hd_status(char *buf, int n, int en);
        if (bm_osd_hd_changed()) s = osd_en() ? "Save = restart" : "Speichern = Neustart";
        else { bm_hd_status(buf, 27, osd_en()); return; }
        break;
    }
    default:         s = ""; break;
    }
    int i = 0;
    while (s[i]) { buf[i] = s[i]; i++; }
    buf[i] = 0;
}

/* Left (-1) / Right (+1) na liniji: isto kao agabootov control word */
extern void frf_osd_set_cpu_pause(int on);
static void osd_change(int item, int dir)
{
    int v = osd_value(item);
    switch (item) {
    case OI_SCAN: {
        int step = (v + (dir > 0 ? 0 : 24)) / 25 + dir;          /* na sljedeći step od 25% */
        aga_video_scan_select(0);
        aga_video_scan_value(step < 0 ? 0 : step > 4 ? 100 : 25 * step);
        break;
    }
    case OI_SHAPE:   aga_video_set_scan_shape((v + dir + 3) % 3); break;   /* Even, Crisp, Whole */
    case OI_MASK:    aga_video_set_mask(v + dir < 0 ? 0 : v + dir > 4 ? 4 : v + dir); break;
    case OI_LOOK:    aga_video_set_look((v + dir + 3) % 3); break;
    case OI_SIZE:    aga_video_set_zoom((v + dir + 5) % 5); break;
    case OI_SCALE:   aga_video_set_scale((v + dir + 8) % 8); break;
    case OI_SOFT_H: case OI_SOFT_V: aga_video_set_soft(item==OI_SOFT_V,v+dir*10);break;
    case OI_BRIGHT:  aga_brightness(v + dir < 0 ? 0 : v + dir > 4 ? 4 : v + dir); break;
    case OI_GAMMA:   aga_gamma((v + dir + 3) % 3); break;
    case OI_FLICKER: aga_flickerfix(!v); break;
    case OI_HUD:     hud_on = !v; break;
    case OI_SS_SLOT:
#ifdef FRF_SNAP_DEV_CAPTURE
        {int n=(int)frf_snap_slot_count();if(!n)n=4;if(v>n)v=1;osd_ss_slot=(v-1+dir+n)%n+1;}
#else
        osd_ss_slot=frf_osd_slot_step(v,dir);
#endif
        osd_ss_unavailable=0;break;
    case OI_HDMI_VOLUME:
        aga_hdmi_volume(frf_osd_volume_step(v,dir));
        break;
    case OI_DISPLAY_DETAIL:
        /* Emulated game stays in its own low-/hires mode. This selects
         * the existing HVS sharp/TV presentation filter only. */
        aga_video_set_look(dir > 0 ? 0 : 2);
        break;
    case OI_SS_WRITE: case OI_SS_READ:
#ifdef FRF_SNAP_DEV_CAPTURE
        if(item==OI_SS_WRITE)frf_snap_request_slot((unsigned)(osd_ss_slot-1));
        else frf_snap_request_load((unsigned)(osd_ss_slot-1));
#else
        osd_ss_unavailable=1;
#endif
        return;
    case OI_DF_SLOT: {
        int n=aga_disk_slot_count(), at=osd_adf_slot-1;
        for(int k=0;k<n;k++) {
            at=(at+dir+n)%n;
            if(aga_disk_slot_available(at)) break;
        }
        osd_adf_slot=at+1;
        osd_adf_result=0;
        return;
    }
    case OI_MODEL: {
        int n=bm_osd_model_count();
        if(n) bm_osd_model_set((bm_osd_model()+dir+n)%n);
        return;
    }
    case OI_KICK:    bm_osd_kick_step(dir); return;
    case OI_CHIPSET: bm_osd_ecs_set(!bm_osd_ecs()); return;
    case OI_VIDEO:   bm_osd_ntsc_set(!bm_osd_ntsc()); return;
    case OI_CHIPRAM: bm_osd_chip_step(dir); return;
    case OI_Z2RAM:   bm_osd_z2_step(dir); return;
    case OI_FAKEID:  bm_osd_fakeid_step(dir); return;
    case OI_REALFLPW: { extern void bm_osd_realflpw_step(int); bm_osd_realflpw_step(dir); return; }
    case OI_FASTRAM: case OI_EMURAM: return;    /* Pi4000: only shown - always the most */
    case OI_LANG:    bm_osd_lang_step(dir); return;
    case OI_AUDIO_OUT: {   /* v1.22: HDMI, Klinke, USB - USB only with a USB sound device there */
        extern int bm_osd_audio_out(void);
        extern void bm_osd_audio_out_set(int v);
        extern volatile int aga_usb_audio_present;
        int n = aga_usb_audio_present ? 3 : 2, o = bm_osd_audio_out();
        if (o >= n) o = 0;
        bm_osd_audio_out_set((o + n + (dir < 0 ? -1 : 1)) % n);
        return;
    }
    case OI_NFLOPPY:   bm_osd_nfloppy_step(dir); return;
    case OI_DH0: case OI_DH1: case OI_DH2: case OI_DH3: case OI_DH4:
    case OI_DH5: case OI_DH6: case OI_DH7: case OI_DH8: case OI_DH9:
    case OI_DH10: case OI_DH11: case OI_DH12: case OI_DH13: case OI_DH14: case OI_DH15: bm_osd_hd_step(item - OI_DH0, dir); return;
    case OI_CD0: {                             /* left/right open the list too: discs are not stepped through */
        extern int bm_osd_cd_get(void);
        int c = bm_osd_cd_get();
        osd_pick = PICK_CD;
        osd_pick_row = c > 0 ? c : 0;
        return;
    }
    case OI_HDINFO: case OI_KBINFO: case OI_KBTIME: return;
    case OI_KBJOY:     {      /* the two with the arrows next to each other */
        static const uint8_t next[5] = { 1, 4, 3, 0, 2 }, prev[5] = { 3, 0, 4, 2, 1 };
        bm_osd_kbjoy_set((dir < 0 ? prev : next)[bm_osd_kbjoy()]); return;
    }
    case OI_PICLOCK: bm_osd_clock_set(bm_osd_clock_pct() + 10 * dir); return;
    case OI_REALFLP: { extern void bm_osd_realflp_step(int); bm_osd_realflp_step(dir); return; }
    case OI_FLTURBO: bm_osd_turbo_set(!bm_osd_turbo()); return;
    case OI_HDMIMODE: {   /* v1.15: Automatisch, 720p, 1080p, the monitor's own - in that order */
        static const int ord[4] = { 4, 2, 0, 1 };
        int cur = bm_osd_hdmi_native(), i = cur == 4 ? 0 : cur == 2 ? 1 : cur == 0 ? 2 : 3;
        bm_osd_hdmi_native_set(ord[(i + 4 + dir) % 4]);
        return;
    }
    case OI_PAD_PORT: { extern volatile int bm_pad_port1; bm_pad_port1 = !bm_pad_port1; return; }
    case OI_PSEUDO:  bm_osd_pseudo_step(dir); return;
    case OI_PSDELAY: bm_osd_pseudo_ms_step(dir); return;
    case OI_STEREO: bm_osd_stereo_set((bm_osd_stereo() + 5 + dir) % 5); return;
    case OI_CDMUSIC: bm_osd_cdmusic_step(dir); return;
    case OI_FLSOUND: bm_osd_floppyvol_step(dir); return;
    case OI_MOUSE_SPEED: bm_osd_mouse_step(dir); return;
    case OI_CPUSPEED: bm_osd_cpuspeed_step(dir); return;
    case OI_PP_SET: bm_pp_step(dir); return;
    case OI_CF_DEL: { int n = bm_cf_count(); cf_said = 0; if (n) cf_del = (cf_del + n + (dir < 0 ? -1 : 1)) % n; return; }
    case OI_PAD_DEF: case OI_PP_SAVE: case OI_PP_DEL: return;              /* Enter only */
    case OI_QUICK: { extern int bm_osd_quick(void); extern void bm_osd_quick_set(int); bm_osd_quick_set(!bm_osd_quick()); return; }
    case OI_FOLLOW:
#ifndef AGA_PI5
        bm_follow_on = (bm_follow_on + (dir < 0 ? 2 : 1)) % 3; return;       /* v1.81: off, on, HDMI lockstep */
#else
        bm_follow_on = !bm_follow_on; return;
#endif
                       /* v1.75: right away */
    case OI_CHIPSPEED: { unsigned fast = bm_chip_toggle();
        kprintf("[BM-CFG] Chip RAM speed: %s\n", fast ? "fast" : "real (7 MHz)"); return; }
    case OI_HDFNEW: bm_osd_hdfnew_step(dir); return;
    case OI_AFILTER: bm_osd_afilter_set((bm_osd_afilter() + 3 + dir) % 3); return;
    case OI_AUDCH: osd_audch = (osd_audch + 9 + dir) % 9; osd_audch_apply(); return;
    case OI_BT_STATE: return;
    case OI_BT_ON: { extern volatile int bm_bt_enable; extern void bm_osd_bt_set(int); bm_osd_bt_set(!bm_bt_enable); return; }   /* v1.98: right away, noted at once */
    case OI_WLAN_ON: bm_wlan_cfg_set_on(!bm_wlan_cfg_on()); return;
    case OI_WLAN_NET: case OI_WLAN_STATE: case OI_WLAN_ADDR: case OI_WLAN_SMB: case OI_WLAN_SMBPW: return;
    case OI_WLAN_AMIGA: { extern volatile int bm_anet_lan; bm_anet_lan = !bm_anet_lan; return; }
    case OI_LAN: bm_lan_on = !bm_lan_on; return;
    case OI_CD0AUTO: { extern volatile int bm_cd_auto; bm_cd_auto = !bm_cd_auto; return; }   /* at the next start */
    case OI_LOG: { extern int bm_osd_log(void); extern void bm_osd_log_set(int); bm_osd_log_set(!bm_osd_log()); return; }   /* v1.94: right away, noted at once */
    case OI_RTG32: { extern volatile int bm_rtg32; extern void bm_rtg32_set(int); bm_rtg32_set((bm_rtg32 + (dir < 0 ? 2 : 1)) % 3); return; }   /* v2.06 */
    case OI_USBAUTO: bm_usb_auto = !bm_usb_auto; return;                 /* v1.57: right away */
    case OI_USB: {                                                       /* v1.57: mount / eject */
        int st = bm_usbd_state();
        if (st == BM_USBD_MOUNTED) bm_usbd_eject();
        else if (st == BM_USBD_IN) bm_usbd_mount();
        return;
    }
    case OI_BT_SCAN: case OI_BT_AUDIO_SCAN: {
        extern void bm_bt_scan(void), bm_bt_scan_audio(void);
        extern int bm_bt_scanning(void);
        if (!bm_bt_scanning()) {
            if (item == OI_BT_AUDIO_SCAN) bm_bt_scan_audio();
            else bm_bt_scan();
        }
        return;
    }
    case OI_BT_DEV0: case OI_BT_DEV1: case OI_BT_DEV2: case OI_BT_DEV3: {
        extern int bm_bt_found(void);
        extern void bm_bt_pair(int i);
        int i = item - OI_BT_DEV0;
        if (i < bm_bt_found()) {
            if (bm_bt_found_audio(i)) bm_bt_pair_audio(i);
            else bm_bt_pair(i);
        }
        return;
    }
    case OI_BT_AUDIO_LINK:
        bm_bt_audio_toggle();
        return;
    case OI_BT_PAIRED: {
        extern void bm_bt_forget(void);
        if (osd_bt_forget) { bm_bt_forget(); osd_bt_forget = 0; }
        else osd_bt_forget = 1;
        return;
    }
    case OI_PAD_FIRE: case OI_PAD_FIRE2: case OI_PAD_UP: case OI_PAD_AUTO: case OI_PAD_MENU: {
        volatile int *b = osd_pad_button(item);
        if (!b || osd_pad_grey(item)) return;
        *b = *b > 13 ? (dir > 0 ? 0 : 13) : (*b + 14 + dir) % 14;      /* none, buttons 1-13 */
        osd_learn = 0;
        return;
    }
    case OI_PAD_CD32: bm_pad_cd32 = !bm_pad_cd32; return;
    case OI_PAD_RATE: { extern volatile int bm_pad_rate; bm_pad_rate = (bm_pad_rate + 3 + dir) % 3; return; }
    case OI_KB_AUTO: { extern volatile int bm_kb_auto; bm_kb_auto = !bm_kb_auto; return; }
    case OI_RCTRL:   { extern volatile int bm_rctrl_ramiga; bm_rctrl_ramiga = !bm_rctrl_ramiga; return; }
    case OI_PAUSE:
        bm_osd_pause_set(!bm_osd_pause());
        /* Pi4000: no pause by the menu any more (Shift+F11) */
        return;
    case OI_DF0_INSERT: case OI_DF1_INSERT: {
        int rc=aga_disk_slot_insert(item==OI_DF0_INSERT ? 0 : 1,osd_adf_slot-1);
        osd_adf_result=rc==1 ? 2 : rc==-2 ? 3 : 1;
        return;
    }
    case OI_DF0_EJECT: case OI_DF1_EJECT: {
        int drive=item==OI_DF0_EJECT ? 0 : 1;
        if(aga_disk_drive_dirty(drive)) {osd_adf_result=3;return;}
        aga_disk_command(drive ? 0xE1u : 0xE0u);
        osd_adf_result=0;
        return;
    }
    case OI_AMIGA_RESET:
        if(!osd_reset_confirm) {
            osd_reset_confirm=1;
        } else {
            osd_set_open(0);
            frf_vcia_guest_soft_reset_request();
        }
        return;
    default: return;
    }
    osd_saved = 0;
}

/* aga_glue.c, core 0: tipka koju je igra pročitala, Amiga key code i
   up/down. 1 = menu ju je uzeo - igra ju ne smije vidjeti. */
/* Invoked on AGA CPU from the direct HID hotkey request. */
static volatile uint32_t frf_osd_open_count,frf_osd_render_count;
static volatile uint32_t frf_osd_key_calls,frf_osd_last_key;
extern volatile uint32_t frf_osd_input_emitted,frf_osd_input_drained;
extern volatile uint32_t frf_osd_last_emitted,frf_osd_last_drained;
extern volatile uint32_t frf_osd_hotkey_accepted;
extern void frf_native_usb_keyboard_stats(uint32_t out[5]);
void aga_osd_shortcut(void)
{
    int new_state=!__atomic_load_n(&osd_open,__ATOMIC_ACQUIRE);
    osd_set_open(new_state);
    frf_osd_open_count++;
    kprintf("[FRF OSD] toggle=%u state=%d mode=%d\n",
            frf_osd_open_count,new_state,(int)osd_mode);
}
/* ---- BM-Amiga menu navigation (keyboard and pad alike) ------------------ */
/* the rows of an area (0 = the area list itself) */
/* DH4-DH15 only as far as they are needed (bm_osd_hd_rows) */
static const uint8_t *osd_drive_rows(const uint8_t *a, int len, int *n)
{
    static uint8_t l[sizeof osd_list_drives];
    const int dh = bm_osd_hd_rows(0);
    int k = 0;
    for (int i = 0; i < len; i++) if (a[i] < OI_DH0 + dh || a[i] > OI_DH15) l[k++] = a[i];
    *n = k;
    return l;
}
static const uint8_t *osd_cat_list(int cat, int *n)
{
    switch (cat) {
    case OI_CAT_SYSTEM:  *n = (int)sizeof osd_list_system;  return osd_list_system;
    case OI_CAT_MEM:     *n = (int)sizeof osd_list_mem;     return osd_list_mem;
    case OI_CAT_DISPLAY: *n = (int)sizeof osd_list_display; return osd_list_display;
    case OI_CAT_FLOPPY:  *n = (int)sizeof osd_list_floppy;  return osd_list_floppy;
    case OI_CAT_MENU:    *n = (int)sizeof osd_list_menu;    return osd_list_menu;
    case OI_CAT_DRIVES: {
        extern volatile int bm_usb_host;              /* v1.57: USB0: only where there is one */
        extern volatile int bm_gw_state __attribute__((weak));     /* the Greaseweazle's driver: bm_xhci.c, or frf_tinyusb_floppy.c */
        if (!&bm_gw_state) return osd_drive_rows(OSD_LIST(osd_list_drives_nousb), n);
        if (!bm_usb_host) return osd_drive_rows(OSD_LIST(osd_list_drives_nousb_real), n);
        return osd_drive_rows(OSD_LIST(osd_list_drives), n);
    }
    case OI_CAT_PAD:
        *n = (int)sizeof osd_list_pad;
        return osd_list_pad;
    case OI_CAT_SOUND:   *n = (int)sizeof osd_list_sound;   return osd_list_sound;
    case OI_CAT_PADSET:  *n = (int)sizeof osd_list_padset;  return osd_list_padset;
    case OI_CAT_BT:      return osd_bt_rows(n);
    case OI_CAT_CONF:    return osd_conf_rows(n);
    case OI_CAT_WLAN: {  int no = bm_lan_state() == BM_LAN_NONE;      /* v2.05: no row for a socket that is not there */
                         *n = (int)sizeof osd_list_wlan - no; return osd_list_wlan + no; }
    default:             *n = (int)sizeof osd_list_top;     return osd_list_top;
    }
}

static void osd_bt_refresh(void)
{
    if (osd_level && osd_cat == OI_CAT_DRIVES) { osd_list = osd_cat_list(OI_CAT_DRIVES, &osd_list_n); return; }   /* v2.03: DH4 and up */
    if (osd_level && osd_cat == OI_CAT_PAD) { osd_list = osd_cat_list(OI_CAT_PAD, &osd_list_n); return; }   /* v1.68: CD32 pad on/off */
    if (!osd_level || osd_cat != OI_CAT_BT) return;
    int was = osd_list_n;
    osd_list = osd_bt_rows(&osd_list_n);
    if (osd_list_n != was && osd_row >= osd_list_n) osd_row = osd_list_n - 1;
}

/* the lists of images: read when they are first shown, and again when there is
   a new one or (v2.05) a USB stick came or went */
static void osd_hd_fresh(int shown)
{
    extern volatile int osd_hd_rescan_req;
    if (osd_hd_rescan_req) { osd_hd_rescan_req = 0; osd_hd_scanned = 0; }
    if (shown && !osd_hd_scanned) { osd_hd_scanned = 1; bm_osd_hd_scan(); }
}

static void osd_show(int level, int cat, int row)
{
    osd_level = level;
    osd_cat = cat;
    if (level && cat == OI_CAT_CONF) osd_cf_scan();       /* each time: "changed" is as of now */
    cf_said = 0;
    bm_osd_hd_rows(1);
    osd_list = osd_cat_list(level ? cat : 0, &osd_list_n);
    osd_hd_fresh(level && cat == OI_CAT_DRIVES);
    osd_row = row >= 0 && row < osd_list_n ? row : 0;
    osd_confirm = 0;
    osd_act_result = 0;
    pp_said = 0;
    osd_reset_confirm = 0;
    osd_adf_result = 0;
}

/* ---- toast: a short message over the Amiga picture (BMCA's OsdToast) ---- */
static char toast_text[40];
static uint64_t toast_until;
/* v1.39: while a screenshot waits for its picture, nothing of Pi4000's own
   (menu, message, HUD) is painted into the Amiga's frames - on a Pi 4 they
   are painted into them, and the message of the last screenshot ended up in
   the next one. osd_render_n counts the frames painted. */
static volatile int osd_shot_hold;
static volatile uint32_t osd_render_n;
static void toast(const char *a, const char *b)
{
    int n = 0;
    for (; a && *a && n < 38; a++) toast_text[n++] = *a;
    for (; b && *b && n < 38; b++) toast_text[n++] = *b;
    toast_text[n] = 0;
    uint64_t t, f;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    toast_until = t + 3 * f;                                    /* 3 s */
}
#include "bm_trouble.h"
volatile uint32_t bm_core2_beat, bm_core2_step;   /* start.c: core 2's rounds, and where it is */
static void trouble_toast(uint64_t t)
{
    extern volatile uint32_t bm_sd_ev, bm_sd_lba, bm_sd_wr, bm_sd_busy;
    extern volatile int bm_sd_rc, bm_sd_gone;
    static struct bm_trouble tr;
    static uint64_t next;
    if (t < next) return;                                       /* four times a second */
    uint64_t f, m = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(m));
    if (((m >> (m & 0xff ? 0 : 8)) & 3) != 3) return;          /* core 3 alone: it has nothing to do with the card */
    next = t + f / 4;
    char s[64];
    if (!trouble_look(&tr, t, f, osd_en(), bm_sd_ev, bm_sd_rc, bm_sd_gone, bm_sd_lba, bm_sd_wr, bm_sd_busy, bm_core2_beat, bm_core2_step, s)) return;
    if (strcmp(s, toast_text)) toast(s, 0);
    toast_until = t + (bm_sd_busy ? 1 : 10) * f;
}
static int toast_on(void)
{
    uint64_t t;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t));
    trouble_toast(t);
    if (!toast_until) return 0;
    if (t < toast_until) return 1;
    toast_until = 0;
    return 0;
}

/* ---- F12: drives, BMCA's floppy browser ---------------------------------
   Tabs DF0 / DF1 / DH0 / DH1 / RESET (Left/Right), list: eject, "..",
   folders, images (Up/Down), Enter inserts / opens, Backspace one folder up.
   Floppies come from amiga/adf and go in at once; a hard disk image from
   amiga/hdf is written into the .uae and the Pi restarts with it. */
static int flp_drive, flp_row, flp_msg, flp_rows = 10;
static int flp_last_drive;
enum { FLP_NEW = -4, FLP_EJECT = -3, FLP_UP = -2 };
/* tabs: DF0 .. DFn-1 (the drives connected this start), then RESET */
#define FT_RESET (bm_osd_nfloppy_boot())
#define FT_N     (FT_RESET + 1)
#define FT_DH0   0
static int flp_is_dh(void) { return 0; }      /* hard drives: F11 -> LAUFWERKE */
static const char *flp_in(void)               /* what is in the selected drive */
{
    if (flp_drive < FT_RESET) return bm_flp_drive_name(flp_drive);
    if (flp_is_dh()) return bm_hdf_drive_name(flp_drive - FT_DH0);
    return "";
}
static int flp_n(void)
{
    if (flp_drive == FT_RESET) return 1;
    return 2 + (bm_flp_at_root() || bm_flp_in_zip() || bm_flp_on_usb() ? 0 : 1) + bm_flp_count();     /* no blank disk onto the stick */
}
static int flp_entry(int r)                      /* FLP_EJECT, FLP_UP or list index */
{
    if (r == 0) return FLP_EJECT;
    if (bm_flp_in_zip() || bm_flp_on_usb()) return r == 1 ? FLP_UP : r - 2;
    if (r == 1) return FLP_NEW;
    r -= 2;
    if (!bm_flp_at_root()) { if (r == 0) return FLP_UP; r--; }
    return r;
}
static void flp_open(void)
{
    /* RESET is an action, not a drive to reopen on the next F12. */
    if (flp_drive == FT_RESET) flp_drive = flp_last_drive < FT_RESET ? flp_last_drive : 0;
    flp_last_drive = flp_drive;
    flp_row = 0;
    bm_flp_root(flp_is_dh());
    int member = bm_flp_reopen_zip(flp_drive);
    if (member >= 0) {
        flp_row = member + 2;  /* eject, parent, then ZIP members */
        flp_msg = 0;
        return;
    }
    flp_msg = bm_flp_list() < 0 ? -20 : 0;
    /* like BMCA: start on the disk that is in the drive */
    const char *in = flp_in();
    if (in[0])
        for (int r = 0; r < flp_n(); r++) {
            int e = flp_entry(r);
            if (e >= 0 && !bm_flp_is_dir(e)) {
                const char *a = bm_flp_name(e), *b = in;
                while (*a && *a == *b) a++, b++;
                if (!*a && !*b) { flp_row = r; break; }
            }
        }
}
static void flp_enter(void)
{
    static const char *const df[4] = { "DF0: ", "DF1: ", "DF2: ", "DF3: " };
    if (flp_drive == FT_RESET) {                 /* RESET: one Enter, like BMCA */
        osd_set_open(0);
        frf_vcia_guest_soft_reset_request();
        toast("Reset", 0);
        return;
    }
    int e = flp_entry(flp_row);
    {   /* the real drive: disks go in and out by hand */
        extern int bm_osd_realflp_boot(void);
        if (flp_drive == bm_osd_realflp_boot() && (e == FLP_EJECT || (e >= 0 && !bm_flp_is_dir(e)))) { flp_msg = -6; return; }
    }
    if (e == FLP_EJECT) {
        if (aga_disk_drive_dirty(flp_drive)) { flp_msg = -2; return; }
        bm_flp_eject(flp_drive);
        osd_set_open(0);
        toast(df[flp_drive], bm_lang_tr(osd_en() ? "ejected" : "ausgeworfen"));
        return;
    }
    if (e == FLP_UP) { bm_flp_up(); flp_row = 0; flp_msg = 0; return; }
    if (e == FLP_NEW) {                          /* a blank disk, then the cursor on it */
        extern int bm_flp_new_blank(void);
        int k = bm_flp_new_blank();
        if (k < 0) { flp_msg = -3; return; }
        for (int r = 0; r < flp_n(); r++) if (flp_entry(r) == k) { flp_row = r; break; }
        flp_msg = 4;
        return;
    }
    if (bm_flp_is_dir(e)) { flp_msg = bm_flp_open(e) < 0 ? -20 : 0; flp_row = 0; return; }
    int rc = bm_flp_insert(e, flp_drive);
    if (rc == 2) { flp_row = 2; flp_msg = 0; return; }
    if (rc <= -8 && rc >= -10) { flp_msg = rc; return; }
    if (rc == 1) {                               /* inserted: menu closes, the Amiga goes on */
        osd_set_open(0);
        toast(df[flp_drive], bm_flp_drive_name(flp_drive));
        return;
    }
    flp_msg = rc == -7 ? -7 : rc == -2 ? -2 : rc == -20 ? -20 : rc == -5 ? -5 : -1;
}
/* a long list (#84): a page on (Shift and an arrow); a letter or a digit goes to the next name with it */
static void flp_page(int d)
{
    int r = flp_row + d * (flp_rows - 1), n = flp_n();
    flp_row = r < 0 ? 0 : r >= n ? n - 1 : r;
    if (flp_msg != -20) flp_msg = 0;
}
static void flp_letter(const char *c)
{
    int n = flp_n(), l = *c >= 'A' && *c <= 'Z' ? *c + 32 : *c;
    if (flp_drive == FT_RESET || l <= ' ' || l > '~') return;
    for (int i = 1; i <= n; i++) {
        int r = (flp_row + i) % n, e = flp_entry(r);
        if (e < 0) continue;
        int x = bm_flp_name(e)[0];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (x == l) { flp_row = r; if (flp_msg != -20) flp_msg = 0; return; }
    }
}
static void flp_back(void)
{
    if (!bm_flp_at_root()) { bm_flp_up(); flp_row = 0; flp_msg = 0; }
    else osd_set_open(0);
}

static void osd_disp_gather(int d[BMD_N])
{
    int b, g, w;
    aga_tone_get(&b, &g, &w);
    d[BMD_SCAN] = scan_pct;     d[BMD_SHAPE] = scan_shape;  d[BMD_MASK] = grille_level;
    d[BMD_LOOK] = cur_look;     d[BMD_SIZE] = zoom_mode;    d[BMD_SCALE] = scale_mode;
    d[BMD_BRIGHT] = b;          d[BMD_GAMMA] = g;           d[BMD_FLICKER] = w;
    d[BMD_VOLUME] = aga_hdmi_volume_get();
    d[BMD_SOFT_H] = __atomic_load_n(&soft_request_h, __ATOMIC_ACQUIRE);
    d[BMD_SOFT_V] = __atomic_load_n(&soft_request_v, __ATOMIC_ACQUIRE);
    d[BMD_MONITOR] = hud_on ? 1 : 0;
}

static void osd_cf_scan(void) { int d[BMD_N]; osd_disp_gather(d); bm_cf_scan(d); osd_cf_scanned = 1; if (cf_del >= bm_cf_count()) cf_del = 0; }

/* the display values of the .uae, once the picture is up (core 3) */
static void osd_disp_apply_once(void)
{
    static int done;
    if (done) return;
    done = 1;
    int v[BMD_N], ok[BMD_N];
    bm_cfg_display_get(v, ok);
    if (ok[BMD_SCAN])    { aga_video_scan_select(0); aga_video_scan_value(v[BMD_SCAN]); }
    if (ok[BMD_SHAPE])   aga_video_set_scan_shape(v[BMD_SHAPE]);
    if (ok[BMD_MASK])    aga_video_set_mask(v[BMD_MASK]);
    if (ok[BMD_LOOK])    aga_video_set_look(v[BMD_LOOK]);
    if (aga_composite()) {
        /* 2W_Amiga: on a CRT the real Amiga's geometry (faithful_rect):
           its pixel clock, one Amiga line one TV line, the whole frame the
           TV reaches. Only a saved Size Custom (the edges trimmed for one's
           own set) replaces it at the start - any Size picked in F11 leaves
           it until the next start. Saved Full/720/640 values came from the
           HDMI side or from an older build and are not taken. */
        if (ok[BMD_SIZE] && v[BMD_SIZE] == 3) {
            aga_video_set_zoom(3);
            aga_video_set_scale(ok[BMD_SCALE] ? v[BMD_SCALE] : 1);
        } else {
            aga_video_set_zoom(0);
            aga_video_set_scale(1);
            faithful = 1;
            apply_crop();
        }
        kprintf("[AGA] composite: %s, frame %u,%u %ux%u -> plane %ux%u at %u,%u of %ux%u\n",
                faithful ? "real Amiga geometry" : "Size Custom", crop_x, crop_y, crop_w, crop_h,
                dst_w, dst_h, dst_x, dst_y, disp_w, disp_h);
    } else {
        if (ok[BMD_SIZE])  aga_video_set_zoom(v[BMD_SIZE]);
        if (ok[BMD_SCALE]) aga_video_set_scale(v[BMD_SCALE]);
    }
    if (ok[BMD_BRIGHT])  aga_brightness(v[BMD_BRIGHT]);
    if (ok[BMD_GAMMA])   aga_gamma(v[BMD_GAMMA]);
    if (ok[BMD_FLICKER]) aga_flickerfix(v[BMD_FLICKER]);
    if (ok[BMD_VOLUME])  aga_hdmi_volume(v[BMD_VOLUME]);
    if (ok[BMD_SOFT_H])  aga_video_set_soft(0, v[BMD_SOFT_H]);
    if (ok[BMD_SOFT_V])  aga_video_set_soft(1, v[BMD_SOFT_V]);
    if (ok[BMD_MONITOR]) hud_on = v[BMD_MONITOR] ? 1 : 0;   /* v1.58: Monitor is saved too (issue #27) */
}

/* ---- v1.94: F11 > System > Pi4000 update (bm_update.c does it) -------------- */
static int upd_sel;                 /* the chosen button: 0 left, 1 right */
static int upd_top;                 /* first shown row of the list */
static void upd_open(void)
{
    int st = bm_upd_state();
    osd_direct = 9; upd_top = 0; upd_sel = 0;
    if (st != BM_UPD_NEW && st != BM_UPD_FULL) bm_upd_ask_check();
}
/* the buttons of the window as it is now; "" = none */
static void upd_buttons(const char **a, const char **b)
{
    const int en = osd_en(), st = bm_upd_state();
    *a = *b = "";
    if (st == BM_UPD_DONE) { *a = en ? "Yes" : "Ja"; return; }
    if (bm_upd_busy()) return;
    *a = en ? "Back" : "Zurueck";
    if (st == BM_UPD_NEW) *b = en ? "Install" : "Installieren";
    else if (st == BM_UPD_FAILED) *b = en ? "Try again" : "Nochmal";
}
static void upd_back(void)
{
    if (bm_upd_busy()) return;
    osd_direct = 0;
}
static void upd_enter(void)
{
    const char *a, *b;
    const int st = bm_upd_state();
    upd_buttons(&a, &b);
    if (st == BM_UPD_DONE) { bm_upd_ask_restart(); return; }
    if (bm_upd_busy() || !a[0]) return;
    if (!upd_sel || !b[0]) { upd_back(); return; }
    upd_sel = 0;
    if (st == BM_UPD_NEW) bm_upd_ask_start();
    else if (st == BM_UPD_FAILED) bm_upd_ask_check();
}
/* one line of the list, broken at the blanks. Draws the rows from..from+n that
   are in it and returns how many it has; f NULL: only counts */
static int upd_line_rows(const struct osd_fb *f, const char *l, int cols, int x, int y, int rh, int from, int n)
{
    const uint32_t white = 0xFFFFFFFFu, orange = 0xFFFF8800u;
    const char kind = l[0];
    const int in = kind == '-' ? 2 : 0;
    int row = 0;
    char b[100];
    l++;
    if (cols > 98) cols = 98;
    for (;;) {
        int len = osd_rawlen(l), k = len;
        if (k > cols - in) {
            for (k = cols - in; k > cols / 2 && l[k] != ' '; k--) {}
            if (l[k] != ' ') k = cols - in;
        }
        if (f && row >= from && row < from + n) {
            for (int i = 0; i < k; i++) b[i] = l[i];
            b[k] = 0;
            if (kind == '-' && !row) osd_text(f, x, y + (row - from) * rh, "-", orange);
            osd_text_raw(f, x + in * OSD_CW, y + (row - from) * rh, b, kind == '-' ? white : orange);
        }
        row++;
        l += k;
        while (*l == ' ') l++;
        if (!*l) return row;
    }
}
static void upd_draw(const struct osd_fb *f)
{
    const uint32_t back = 0xFF0055AAu, white = 0xFFFFFFFFu, dim = 0xFFB0C8E8u, orange = 0xFFFF8800u, red = 0xFFD00000u;
    const int cw = OSD_CW, ch = OSD_CH, rh = OSD_CH + 1, en = osd_en(), st = bm_upd_state();
    int lw, x, y, w, h;
    osd_menu_box(f, &lw, &x, &y, &w, &h);
    osd_fill(f, x - 2, y - 2, w + 4, h + 4, white);
    osd_fill(f, x, y, w, h, back);
    osd_text(f, x + cw, y + ch / 2 + 1, en ? "Pi4000 update" : "Pi4000-Update", white);
    {   const char *vt = "v" BM_VERSION; osd_text(f, x + w - cw - osd_len(vt) * cw, y + ch / 2 + 1, vt, dim); }
    const int y_top = y + 2 * ch, y_bot = y + h - 2 * ch, tx = x + 2 * cw;
    osd_fill(f, x + cw, y_top - 3, w - 2 * cw, 1, orange);
    osd_fill(f, x + cw, y_bot - 3, w - 2 * cw, 1, dim);
    int ly = y_top + ch / 2;
    char v[64], *p = v;
    *p++ = 'v'; for (const char *t = bm_upd_version(); *t; ) *p++ = *t++;
    const char *m = "", *m2 = "";

    if (st == BM_UPD_NEW || st == BM_UPD_FULL) {
        for (const char *t = en ? " is there. What is new since v" BM_VERSION ":" : " ist da. Neu seit v" BM_VERSION ":"; *t; ) *p++ = *t++;
        *p = 0;
        osd_text(f, tx, ly, v, white);
        ly += rh + ch / 2;
        /* below the list: what matters before it is started, red on white */
        const char *r1 = 0, *r2 = 0;
        if (st == BM_UPD_FULL) {
            r1 = en ? "This one cannot be installed from here:" : "Diese Version geht nicht von hier aus:";
            r2 = en ? "please write the full image to the card." : "bitte das volle Image auf die Karte schreiben.";
        } else if (bm_upd_settings_lost()) {
            r1 = en ? "ATTENTION: your settings do not fit this version." : "ACHTUNG: Die Einstellungen passen danach nicht mehr.";
            r2 = en ? "After the update they have to be made again in F11." : "Nach dem Update in F11 bitte neu einstellen.";
        }
        const int y_low = y_bot - 6 - (r1 ? 2 * rh + 4 : 0) - rh;
        if (r1) {
            osd_fill(f, x + cw, y_low + rh, w - 2 * cw, 2 * rh + 3, white);
            osd_text(f, tx, y_low + rh + 3, r1, red);
            osd_text(f, tx, y_low + 2 * rh + 3, r2, red);
        }
        osd_text(f, tx, y_low, st == BM_UPD_FULL ? "https://pi4000.com" : en ? "Save your work on the Amiga first." : "Vorher die Arbeit am Amiga speichern.", dim);
        int rows = (y_low - 4 - ly) / rh, all = 0, at = 0;
        const int cols = (w - 5 * cw) / cw;
        const char *l;
        if (rows < 1) rows = 1;
        for (int i = 0; (l = bm_upd_line(i)); i++) all += upd_line_rows(0, l, cols, 0, 0, rh, 0, 0);
        if (upd_top > all - rows) upd_top = all - rows;
        if (upd_top < 0) upd_top = 0;
        for (int i = 0; (l = bm_upd_line(i)); i++) {
            int from = upd_top - at, yy = ly + (at - upd_top) * rh, left = rows - (at - upd_top);
            if (from < 0) from = 0; else yy = ly;
            if (left > rows) left = rows;
            if (left <= 0) break;
            at += upd_line_rows(f, l, cols, tx, yy, rh, from, left);
        }
        if (upd_top > 0) osd_text(f, x + w - 2 * cw, ly, "^", orange);
        if (upd_top + rows < all) osd_text(f, x + w - 2 * cw, ly + (rows - 1) * rh, "v", orange);
    } else if (bm_upd_busy()) {
        *p = 0;
        ly += rh;
        if (st == BM_UPD_DONE) {
            for (const char *t = en ? " is installed." : " ist installiert."; *t; ) *p++ = *t++;
            *p = 0;
            osd_text(f, x + (w - osd_len(v) * cw) / 2, ly + rh, v, white);
            m = en ? "Restart?" : "Neustart?";
            osd_text(f, x + (w - osd_len(m) * cw) / 2, ly + 4 * rh, m, orange);
        } else {
            m = st == BM_UPD_QUIET ? (en ? "The Amiga finishes writing ..." : "Der Amiga schreibt noch zu Ende ...")
              : st == BM_UPD_LOAD ? (en ? "1/2  Downloading" : "1/2  Herunterladen")
              : (en ? "2/2  Installing" : "2/2  Installieren");
            osd_text(f, tx, ly, v, white);
            osd_text(f, tx, ly + 2 * rh, m, white);
            const int pc = st == BM_UPD_QUIET ? 0 : bm_upd_percent(), bw = w - 4 * cw, by = ly + 3 * rh + 4;
            osd_fill(f, tx, by, bw, 14, white);
            osd_fill(f, tx + 2, by + 2, bw - 4, 10, back);
            osd_fill(f, tx + 2, by + 2, (bw - 4) * pc / 100, 10, orange);
            p = osd_num(v, pc); *p++ = ' '; *p++ = '%'; *p = 0;
            osd_text(f, x + (w - osd_len(v) * cw) / 2, by + 14 + ch / 2, v, white);
            osd_fill(f, x + cw, by + 14 + 3 * rh, w - 2 * cw, 2 * rh + 3, white);
            m = en ? "Do NOT switch off the Pi and leave the card in." : "Den Pi NICHT ausschalten, die Karte drin lassen.";
            m2 = en ? "Everything else is locked until it is done." : "Alles andere ist bis zum Ende gesperrt.";
            osd_text(f, tx, by + 14 + 3 * rh + 3, m, red);
            osd_text(f, tx, by + 14 + 4 * rh + 3, m2, red);
            return;
        }
    } else if (st == BM_UPD_CHECK) {
        osd_text(f, tx, ly, en ? "Looking for a newer version ..." : "Suche nach einer neueren Version ...", white);
    } else if (st == BM_UPD_NONE) {
        osd_text(f, tx, ly, en ? "You have the newest version: v" BM_VERSION : "Das ist die neueste Version: v" BM_VERSION, white);
    } else if (st == BM_UPD_FAILED) {
        static const char *const de[][2] = { { "", "" },
            { "Kein Netzwerk.", "Bitte erst in F11 > WLAN / LAN verbinden." }, { "Die Verbindung zu GitHub klappt nicht.", "Bitte spaeter nochmal versuchen." },
            { "Keine sichere Verbindung zu GitHub.", "Dann wird auch nichts geladen." }, { "GitHub antwortet nicht wie erwartet.", "Bitte spaeter nochmal versuchen." },
            { "Zu wenig freier Speicher.", "Pi neu starten und nochmal versuchen." }, { "Die SD-Karte laesst sich nicht lesen", "oder beschreiben." },
            { "Datum und Uhrzeit sind nicht bekannt.", "Bitte gleich nochmal versuchen." }, { "Das Paket ist beschaedigt.", "Es wurde verworfen." },
            { "Auf der SD-Karte ist zu wenig Platz.", "Bitte etwas loeschen." }, { "Noch nicht alle Dateien sind getauscht.", "Der naechste Start holt es nach." } };
        static const char *const e_[][2] = { { "", "" },
            { "No network.", "Please connect in F11 > WLAN / LAN first." }, { "GitHub cannot be reached.", "Please try again later." },
            { "No safe connection to GitHub.", "So nothing is downloaded." }, { "GitHub does not answer as expected.", "Please try again later." },
            { "Not enough free memory.", "Restart the Pi and try again." }, { "The SD card cannot be read", "or written." },
            { "Date and time are not known yet.", "Please try again in a moment." }, { "The package is damaged.", "It was thrown away." },
            { "Not enough room on the SD card.", "Please delete something." }, { "Not all files have changed places yet.", "The next start finishes it." } };
        int er = bm_upd_error();
        if (er < 1 || er > BM_UPDE_HALF) er = BM_UPDE_HTTP;
        osd_text(f, tx, ly, (en ? e_ : de)[er][0], orange);
        osd_text(f, tx, ly + rh, (en ? e_ : de)[er][1], orange);
        if (er != BM_UPDE_HALF) osd_text(f, tx, ly + 3 * rh, en ? "v" BM_VERSION " is still there, complete." : "v" BM_VERSION " ist weiter vollstaendig da.", white);
    }

    {   /* the buttons */
        const char *b[2];
        upd_buttons(&b[0], &b[1]);
        const int n = b[1][0] ? 2 : b[0][0] ? 1 : 0, gap = 4 * cw;
        int bw[2] = { (osd_len(b[0]) + 4) * cw, (osd_len(b[1]) + 4) * cw };
        int bx = x + (w - bw[0] - (n > 1 ? gap + bw[1] : 0)) / 2, by = y_bot + ch / 2;
        for (int i = 0; i < n; i++) {
            const int sel = n == 1 || i == upd_sel;
            osd_fill(f, bx - 1, by - 3, bw[i] + 2, ch + 4, sel ? white : dim);
            osd_fill(f, bx, by - 2, bw[i], ch + 2, sel ? white : back);
            osd_text(f, bx + 2 * cw, by, b[i], sel ? back : white);
            bx += bw[i] + gap;
        }
    }
}
static void osd_action(int item)
{
    if (item == OI_HELP) { welcome_mb = bm_data_mb; help_page = 0; osd_direct = 4; return; }   /* the welcome window's text */
    if (item == OI_ACT_DEFAULT) { bm_osd_defaults(); aga_hdmi_volume(0); osd_act_result = 1; return; }   /* Lautstaerke: 100 % */
    if (item == OI_ACT_SAVE && !bm_osd_sd_ok()) return;
    if (osd_confirm != item) { osd_confirm = item; return; }   /* second Enter does it */
    osd_confirm = 0;
    if (item == OI_ACT_RESTART) bm_osd_restart();
    if (item == OI_ACT_OFF) power_off_start();    /* core 2 finishes it (bm_cfg.c) */
    if (item == OI_ACT_SAVE) {
        int d[BMD_N];
        osd_disp_gather(d);
        int rc = bm_osd_save_restart(d);          /* restarts when the system changed */
        osd_act_result = rc == 0 ? 2 : rc;
    }
}

static void osd_back(void)
{
    if (osd_direct == 3) return;
    if (osd_direct == 4) { osd_direct = 0; return; }
    if (osd_direct == 6) { osd_direct = 0; return; }
    if (osd_direct == 7) { osd_direct = 6; return; }
    if (osd_direct == 8) { osd_direct = 0; return; }
    if (osd_direct == 9) { upd_back(); return; }
    if (osd_learn) { osd_learn = 0; return; }
    if (osd_pick >= 0) { osd_pick = -1; return; }
    if (osd_direct == 1) { osd_set_open(0); return; }
    if (osd_level && !osd_direct) {
        int r = 0;
        for (int k = 0; k < (int)sizeof osd_list_top; k++) if (osd_list_top[k] == osd_cat) r = k;
        osd_show(0, 0, r);
    } else osd_set_open(0);
}

static int  pick_n(void)   { return osd_pick == PICK_CD ? bm_osd_cd_choices() : bm_osd_hd_choices(); }
static int  pick_get(void) { return osd_pick == PICK_CD ? bm_osd_cd_get() : bm_osd_hd_get(osd_pick); }
static void pick_text(int i, char *b, int n) { if (osd_pick == PICK_CD) bm_osd_cd_choice_text(i, b, n); else bm_osd_hd_choice_text(i, b, n); }
static void pick_take(int i) { if (osd_pick == PICK_CD) bm_osd_cd_set(i); else bm_osd_hd_set(osd_pick, i); }

static void osd_enter(void)
{
    if (osd_direct == 3) { welcome_do(); return; }
    if (osd_direct == 4) { osd_direct = 0; return; }
    if (osd_direct == 6) { wlan_pick(); return; }
    if (osd_direct == 7) { wlan_connect(); return; }
    if (osd_direct == 8) { pn_done(); return; }
    if (osd_direct == 9) { upd_enter(); return; }
    if (osd_direct == 1) { flp_enter(); return; }
    if (osd_pick >= 0) {                           /* take it, stay in the menu */
        pick_take(osd_pick_row);
        osd_pick = -1;
        return;
    }
    osd_hd_fresh(osd_level && osd_cat == OI_CAT_DRIVES);
    int it = osd_item();
    if (osd_level && ((it >= OI_DH0 && it <= OI_DH15) || it == OI_CD0)) {   /* open the choice list */
        osd_pick = it == OI_CD0 ? PICK_CD : it - OI_DH0;
        int c = pick_get();
        osd_pick_row = c > 0 ? c : 0;
        return;
    }
    if (osd_level == 0) {
        if (it >= OI_CAT_SYSTEM) { osd_show(1, it, 0); return; }
        if (it == OI_CLOSE) { osd_set_open(0); return; }
        osd_action(it);
        return;
    }
    if (it == OI_MODEL && osd_direct == 2) {                  /* Shift+F12: pick and restart */
        if (!bm_osd_model_changed()) { osd_set_open(0); return; }
        int d[BMD_N];
        osd_disp_gather(d);
        if (osd_confirm != OI_MODEL) { osd_confirm = OI_MODEL; return; }
        osd_act_result = bm_osd_save_restart(d);
        return;
    }
    if (osd_learn && ps_is_button(osd_learn)) {               /* v1.70 Enter: there is no such button */
        if (!ps_all) osd_learn = 0;
        else if (!ps_dev) osd_learn = ps_all = 0;
        else ps_next();
        return;
    }
    if (it == OI_CF_SAVE) { if (bm_osd_sd_ok()) cf_open(); return; }
    if (it == OI_CF_DEL) {
        if (osd_confirm != it || cf_said) { osd_confirm = it; cf_said = 0; return; }
        int rc = bm_cf_delete(cf_del);
        osd_show(1, OI_CAT_CONF, 0);
        osd_row = bm_cf_count() ? osd_list_n - 1 : 0;
        cf_said = OI_CF_DEL; cf_code = rc;
        return;
    }
    if (it >= OI_CF_0 && it <= OI_CF_LAST) {              /* the Pi restarts with it */
        if (osd_confirm != it) { cf_said = 0; bm_cf_check(it - OI_CF_0); osd_confirm = it; return; }
        osd_confirm = 0;
        cf_said = it;                                     /* if it comes back: why (bm_cf_error) */
        bm_cf_start(it - OI_CF_0);
        if (bm_cf_going()) { osd_direct = 5; frf_osd_set_cpu_pause(0); }   /* as power_off_start */
        return;
    }
    if (it == OI_PAD_DEF) { bm_pad_default(); pp_said = it; pp_code = 0; return; }
    if (it == OI_PP_SET) { bm_pp_step(0); return; }
    if (it == OI_PP_SAVE) { pn_open(); return; }
    if (it == OI_PP_DEL) {
        if (bm_pp_current() < 0) return;
        if (osd_confirm != it) { osd_confirm = it; pp_said = 0; return; }
        osd_confirm = 0;
        pp_code = bm_pp_delete(); pp_said = it;
        return;
    }
    if (osd_pad_grey(it) || it == OI_PS_DEV) return;
    if (it == OI_PS_ALL) { ps_begin(OI_PS_UP, 1); return; }
    if (it == OI_PS_RESET) { if (bm_padset_has()) bm_padset_put(bm_ps_key, 0); return; }
    if (ps_is_button(it)) { if (bm_ps_key) ps_begin(it, 0); return; }
    if (osd_pad_button(it)) {
        extern volatile uint32_t bm_pad_raw;
        osd_learn = osd_learn == it ? 0 : it;     /* Enter again: stop waiting */
        osd_learn_prev = bm_pad_raw;
        return;
    }
    if (it == OI_PAD_INFO || it == OI_PAD_HELD || it == OI_PI_TEMP || it == OI_PI_MHZ || it == OI_FASTRAM || it == OI_EMURAM) return;
    if (it == OI_HDFNEW) { bm_osd_hdfnew_start(); return; }
    if (it == OI_UPDATE) { upd_open(); return; }
    if (it == OI_WLAN_NET) { wlan_open_list(); return; }
    if (it == OI_WLAN_STATE || it == OI_WLAN_ADDR || it == OI_WLAN_SMB || it == OI_WLAN_SMBPW) return;
    if (it == OI_DISPLAY_DETAIL) aga_video_set_look(osd_value(OI_DISPLAY_DETAIL) ? 2 : 0);
    else if (it == OI_CPU) {}
    else osd_change(it, +1);
}

static void osd_move(int d)
{
    if (osd_learn && ps_is_button(osd_learn)) return;         /* v1.70: first finish it */
    if (osd_direct == 3 || osd_direct == 4 || osd_direct == 7 || osd_direct == 8) return;
    if (osd_direct == 9) { upd_top += d; return; }           /* upd_draw keeps it in range */
    if (osd_direct == 6) { int n = bm_wlan_count() + 1; wl_row = (wl_row + n + d) % n; return; }
    if (osd_pick >= 0) {
        int n = pick_n();
        osd_pick_row = (osd_pick_row + n + d) % n;
        return;
    }
    if (osd_direct == 1) {
        int n = flp_n();
        flp_row = (flp_row + n + d) % n;
        if (flp_msg != -20) flp_msg = 0;
        return;
    }
    osd_reset_confirm = 0; osd_adf_result = 0; osd_confirm = 0; pp_said = 0;
    if (osd_act_result >= 1) osd_act_result = 0;
    osd_bt_refresh();
    osd_row = (osd_row + osd_list_n + d) % osd_list_n;
    cf_said = 0;
    if (osd_level == 0 && osd_item() == OI_CAT_CONF && !osd_cf_scanned) osd_cf_scan();
    if (osd_pick < 0) osd_hd_fresh((osd_level == 0 && osd_item() == OI_CAT_DRIVES) || (osd_level && osd_cat == OI_CAT_DRIVES));
}

static void osd_lr(int d)
{
    if (osd_learn && ps_is_button(osd_learn)) return;
    if (osd_direct == 3) { welcome_sel = d > 0; return; }
    if (osd_direct == 4) { help_page = (help_page + 3 + d) % 3; return; }
    if (osd_direct == 9) { upd_sel = d > 0; return; }
    if (osd_direct >= 6 && osd_direct <= 8) return;
    if (osd_pick >= 0) return;
    osd_hd_fresh(osd_level && osd_cat == OI_CAT_DRIVES && !osd_direct);
    if (osd_direct == 1) {
        int was_dh = flp_is_dh();
        flp_drive = (flp_drive + FT_N + d) % FT_N;
        (void)was_dh;
        if (flp_drive != FT_RESET) flp_open();   /* that drive's disk preselected */
        if (flp_row >= flp_n()) flp_row = 0;
        if (flp_msg != -20) flp_msg = 0;
        return;
    }
    if (osd_level == 0) { if (d > 0) osd_enter(); else osd_set_open(0); return; }
    osd_confirm = 0;
    osd_change(osd_item(), d);
}

/* key repeat for the arrows (USB keyboards send no repeats themselves) */
static int osd_rep_code, osd_shift;
static uint64_t osd_rep_from;
static uint32_t osd_keys_seen;          /* key presses that reached the menu (diagnosis) */
static uint64_t osd_rep_at;
static uint64_t osd_now(void) { uint64_t t; __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t)); return t; }
static uint64_t osd_hz(void)  { uint64_t f; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f)); return f; }
/* from the chipset loop (core 3), with the keyboard service */
int aga_kbd_allowed(void);
/* Pi4000: Fn+F10 (Pi 400) / Ctrl+F10 - the keyboard (USB core) only asks */
static volatile int power_key_req;
void bm_power_key_request(void) { power_key_req = 1; }

static int cf_off_state(void) { extern int bm_osd_off_state(void); return bm_osd_off_state(); }
void aga_osd_tick(void)
{
    if (power_key_req) {                          /* as the menu's Ausschalten, and the menu shows how far */
        power_key_req = 0;
        extern int bm_osd_off_state(void);
        if (!bm_osd_off_state() && !bm_upd_busy() && aga_kbd_allowed()) {
            kprintf("[PI4000] Ausschalten per Taste\n");
            power_off_start();
        }
    }
    /* the first start: once the Amiga is up, its window opens (once) */
    if (bm_first_start_mb && !osd_open && osd_mode >= 1 && aga_kbd_allowed()) {
        welcome_mb = bm_first_start_mb;
        welcome_sel = 1;
        bm_first_start_mb = 0;
        osd_set_open(1);
        osd_direct = 3;
        kprintf("[PI4000] Willkommensfenster (Datenpartition %u MB)\n", welcome_mb);
    }
    if (osd_direct == 5 && !bm_cf_going() && !cf_off_state()) osd_direct = 0;    /* v2.04: no change over (the card), back in the menu */
    if (!osd_open) { osd_rep_code = 0; osd_learn = 0; return; }
    if (osd_learn && ps_is_button(osd_learn)) {
        ps_tick();
        if (osd_learn && ps_all) osd_row = 3 + osd_learn - OI_PS_UP;
    } else if (osd_learn) {   /* a pad button that was not held when learning began */
        extern volatile uint32_t bm_pad_raw;
        uint32_t r = bm_pad_raw, nw = r & ~osd_learn_prev;
        osd_learn_prev &= r;                      /* released ones count again */
        if (nw) {
            int b = 1;
            while (!(nw & 1u) && b < 32) { nw >>= 1; b++; }
            volatile int *t = osd_pad_button(osd_learn);
            if (t) *t = b;
            osd_learn = 0;
        }
    }
    if (!osd_rep_code || osd_now() < osd_rep_at) return;
    if (osd_now() - osd_rep_from > osd_hz() * 5 / 2) { osd_rep_code = 0; return; }   /* 2.5 s at most */
    {   /* the key-up may have been lost: repeat only what is really held */
        extern int frf_usb_arrow_held(int amiga_code) __attribute__((weak));
        if (frf_usb_arrow_held && !frf_usb_arrow_held(osd_rep_code)) { osd_rep_code = 0; return; }
    }
    osd_rep_at = osd_now() + osd_hz() * 3 / 25;   /* every 0.12 s */
    { extern void bm_log_ev(int, int, int, uint32_t); bm_log_ev(3, osd_rep_code, 0, 0); }
    switch (osd_rep_code) {
    case 0x4C: if (osd_shift && osd_direct == 1) flp_page(-1); else osd_move(-1); break;
    case 0x4D: if (osd_shift && osd_direct == 1) flp_page(+1); else osd_move(+1); break;
    case 0x4F: osd_lr(-1); break;
    case 0x4E: osd_lr(+1); break;
    }
}

int aga_osd_key(int code, int up)
{
    {   extern int bm_osd_off_state(void);       /* switching off: no more keys for anyone */
        if (bm_osd_off_state()) { (void)code; (void)up; return 1; }
    }
    __atomic_add_fetch(&frf_osd_key_calls,1u,__ATOMIC_RELAXED);
    __atomic_store_n(&frf_osd_last_key,(uint32_t)(code | (up?0x80:0)),__ATOMIC_RELAXED);
    static int lctrl, lalt, lshift, rshift;
    if (code == 0x63) { lctrl = !up; return 0; }  /* Left Ctrl only; RCtrl translated afterward */
    if (code == 0x64) { lalt = !up; return 0; }    /* Left Alt only */
    if (code == 0x65) { osd_ralt = !up; return 0; }   /* Right Alt is not a shortcut modifier (AltGr when typing) */
    if (code == 0x60) { lshift = !up; osd_shift = lshift || rshift; return 0; }
    if (code == 0x61) { rshift = !up; osd_shift = lshift || rshift; return 0; } /* Right Shift */
    if (bm_upd_busy()) {                          /* v1.94: an update runs - nothing but its last question */
        if (!up && (code == 0x44 || code == 0x43 || code == 0x40)) upd_enter();
        osd_rep_code = 0;
        return 1;
    }
    /* v0.90: keyboards without F11/F12 (Pi 400): Ctrl+Esc = F11, Ctrl+Tab = F12 */
    if (lctrl && code == 0x45) code = 0x7f;
    else if (lctrl && code == 0x42) code = 0x7e;
    if (code == 0x7f && (lshift || rshift) && !lalt) {   /* Shift+F11 / Ctrl+Shift+Esc: the Amiga stops / goes on */
        if (!up) {
            osd_paused = !osd_paused;
            frf_osd_set_cpu_pause(osd_paused || osd_open);
            if (osd_en()) toast(osd_paused ? "Pause - Shift+F11 goes on" : "Running", "");
            else toast(osd_paused ? "Pause - Shift+F11 geht weiter" : "Laeuft weiter", "");
        }
        return 1;
    }
    if (code == 0x66 || code == 0x67) return 0;   /* Amiga keys */
    if (!osd_open) {
        if (up || osd_mode < 1) return 0;
        /* Legacy: LCtrl + LAlt/LShift + F12 opens the settings */
        if (code == 0x7e && lctrl && (lalt || lshift)) {
            osd_set_open(1); osd_direct = 0; osd_show(0, 0, 0); return 1;
        }
        /* F12: floppy menu */
        if (code == 0x7e) {
            osd_set_open(1); osd_direct = 1; osd_show(1, OI_CAT_FLOPPY, 0); flp_open(); return 1;
        }
        /* F11: settings */
        if (code == 0x7f) {
            osd_set_open(1); osd_direct = 0; osd_show(0, 0, 0); return 1;
        }
        return 0;
    }
    if (!up && osd_open) osd_keys_seen++;
    if (osd_direct == 8) {                       /* v1.76: the name of a controller setup */
        if (up) return 1;
        switch (code) {
        case 0x44: case 0x43: pn_done(); return 1;
        case 0x45: osd_direct = 0; return 1;                  /* Esc */
        case 0x41: pn_backspace(); return 1;
        case 0x7e: case 0x7f: osd_set_open(0); return 1;
        case 0x42: case 0x4c: case 0x4d: case 0x4e: case 0x4f: return 1;
        default: pn_type(code, lshift || rshift); return 1;
        }
    }
    if (osd_direct == 7) {                       /* v1.28: the WLAN password */
        if (up) return 1;
        switch (code) {
        case 0x44: case 0x43: wlan_connect(); return 1;       /* Return, Enter */
        case 0x45: osd_direct = 6; return 1;                  /* Esc */
        case 0x41: wlan_backspace(); return 1;
        case 0x42: wl_hide = !wl_hide; return 1;              /* Tab */
        case 0x7e: case 0x7f: osd_set_open(0); return 1;
        case 0x4c: case 0x4d: case 0x4e: case 0x4f: return 1;
        default: wlan_type(code, lshift || rshift); return 1;
        }
    }
    if (osd_direct == 4) {                       /* F11 > Hilfe: back to the menu */
        if (up) return 1;
        if (code == 0x4F) help_page = (help_page + 2) % 3;                       /* Left */
        else if (code == 0x4E) help_page = (help_page + 1) % 3;                  /* Right */
        else if (code == 0x44 || code == 0x43 || code == 0x40 || code == 0x45 || code == 0x41) osd_direct = 0;
        else if (code == 0x7e || code == 0x7f) osd_set_open(0);
        return 1;
    }
    if (osd_direct == 3) {                       /* the first-start window: Ausschalten or Weiter */
        if (up) return 1;
        if (code == 0x4F || code == 0x4E) welcome_sel = code == 0x4E;           /* Left, Right */
        if (code == 0x44 || code == 0x43 || code == 0x40) welcome_do();          /* Return, Enter, Space */
        return 1;
    }
    if (code >= 0x4C && code <= 0x4F) {          /* arrows repeat while held */
        if (up) { if (osd_rep_code == code) osd_rep_code = 0; }
        else { osd_rep_code = code; osd_rep_at = osd_now() + osd_hz() * 2 / 5; osd_rep_from = osd_now(); }
    }
    if (up) return 1;
    switch (code) {
    case 0x4C: if (osd_shift && osd_direct == 1) flp_page(-1); else osd_move(-1); break;   /* Up */
    case 0x4D: if (osd_shift && osd_direct == 1) flp_page(+1); else osd_move(+1); break;   /* Down */
    case 0x4F: osd_lr(-1); break;                                /* Left */
    case 0x4E: osd_lr(+1); break;                                /* Right */
    case 0x44: case 0x43: case 0x40: osd_enter(); break;         /* Return, Enter, Space */
    case 0x45:                                                   /* Esc: one step back, closes at the top */
        if (osd_direct == 1) flp_back();
        else osd_back();
        break;
    case 0x41: if (osd_direct == 1) flp_back(); else osd_back(); break;   /* Backspace: back */
    case 0x01: case 0x02: case 0x03: case 0x04:               /* F12: 1-4 = DF0-DF3 */
        if (osd_direct == 1 && code - 1 < FT_RESET) { flp_drive = code - 1; flp_open(); }
        break;
    case 0x7e: case 0x7f: osd_set_open(0); break;                /* F12, F11 close */
    default: if (osd_direct == 1) flp_letter(wlan_char(code, 0, 0)); break;
    }
    return 1;
}

/* ---- pad i joystick (1.121) -------------------------------------------------
 * aga_pad.c samplea port 1 svakih 8 ms otprilike kako ga igra čita - DB9
 * stick, njegov fire i druga tipka, A314-ov i Pi-jev USB pad - i predaje što
 * je pritisnuto. Zatvoren: USB padov Select otvara menu, ili fire i druga
 * tipka držani zajedno dvije sekunde (stickov način; padovi crveni i plavi
 * također), ili fire držan dok stick ide Up, Down, Up, Down unutar dvije
 * sekunde (stick s jednom tipkom). Otvoren: smjerovi pomiču i mijenjaju
 * (držani se ponavljaju), fire / crveni bira kao Return, druga tipka / plavi
 * ili Select zatvara. Port 1 se igri čita kao ništa pritisnuto dok je menu
 * otvoren, i nakon što se zatvori dok se sve ne pusti.
 *
 * Sample se uzima unutar chipsetova locka (JOY1DAT read), a slikini setteri
 * uzimaju taj lock, pa promjena čeka sljedeći 68k I/O read izvan njega
 * (aga_osd_run, vectors.c). */
volatile int aga_osd_hide;                     /* port 1 neutralan za igru (aga_pad.c) */
volatile int aga_osd_pend;                     /* promjena čeka aga_osd_run */
static volatile int osd_pend_item, osd_pend_dir;
static int osd_in_last, osd_wait_release;
static uint64_t osd_both_from, osd_pad_rep_at, osd_closed_at;
static int osd_flick;                          /* fire držan: Up Down Up Down dosad gurnuto, 0-4 */
static uint64_t osd_flick_from;

extern void frf_osd_set_cpu_pause(int on);
extern void aga_dim(int on);
static void osd_set_open(int on)
{
    if (!on && bm_upd_busy()) return;             /* v1.94: the update window stays till the restart */
    if (!on != !osd_open) { extern void bm_log_ev(int, int, int, uint32_t); bm_log_ev(5, 0, on ? 1 : 0, 0); }
    osd_pick = -1;
    if (on && !osd_open) osd_hd_scanned = osd_cf_scanned = 0;
    if (on && !osd_open) { osd_direct = 0; osd_show(0, 0, 0); }
    if (!on != !osd_open) aga_dim(on);           /* the Amiga picture darker behind the menu */
    osd_open = on;
    if (on) {
        osd_saved=0;osd_ss_unavailable=0;osd_adf_result=0;
        osd_reset_confirm=0;aga_osd_hide=1;
        frf_osd_set_cpu_pause(1);               /* the Amiga stands still while the menu is up */
    }
    else {
        osd_reset_confirm=0;aga_osd_hide=osd_in_last?1:0;osd_wait_release=0;   /* v1.50: a pad button still held stays away from the game */
        if (!osd_paused) frf_osd_set_cpu_pause(0);   /* on again - unless Shift+F11 holds it */
    }
}

void aga_osd_soft_reset(void)
{
    osd_set_open(0);
    osd_saved=0;
    osd_ss_unavailable=0;
    osd_row=0;
    /* v1.58: Monitor (hud_on) stays on over an Amiga reset - it is a
       display setting of the Pi, saved with the others (issue #27) */
}

static void osd_queue(int item, int dir)
{
    if (__atomic_load_n(&aga_osd_pend, __ATOMIC_ACQUIRE)) return;   /* jedno po jedno */
    osd_pend_item = item;
    osd_pend_dir = dir;
    __atomic_store_n(&aga_osd_pend, 1, __ATOMIC_RELEASE);
}

/* vectors.c, core 0, izvan locka: promjena koju je pad tražio */
void aga_osd_run(void)
{
    if (!__atomic_exchange_n(&aga_osd_pend, 0, __ATOMIC_ACQ_REL)) return;
    osd_change(osd_pend_item, osd_pend_dir);
}

/* aga_pad.c, core 0: što port 1 sada ima pritisnuto (OSDI_*, aga_glue.h) */
void aga_osd_input(int in)
{
    uint64_t now = mbox_now(), f;
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
    int prev = osd_in_last, edge = in & ~prev;
    osd_in_last = in;
    if (!osd_open && !osd_mode) {                /* isključeno: nema ulaza, igra ima sve */
        osd_both_from = 0;
        osd_flick = 0;
        aga_osd_hide = 0;
        return;
    }
    if (!osd_open) {
        if ((edge & OSDI_SEL) && osd_mode >= 2) { osd_set_open(1); osd_wait_release = 1; osd_both_from = 0; return; }
        if (osd_mode < 3) osd_both_from = 0, osd_flick = 0;   /* stickovi načini nisu traženi */
        else if ((in & OSDI_BOTH) == OSDI_BOTH) {
            if (!osd_both_from) osd_both_from = now;
            else if (now - osd_both_from >= 2 * f) {
                osd_set_open(1);
                osd_wait_release = 1;            /* dvije tipke su još dolje */
                osd_both_from = 0;
            }
        } else osd_both_from = 0;
        /* fire držan, stick Up, Down, Up, Down unutar dvije sekunde: način za
           stick čija druga tipka ne stiže do mene */
        if (!(in & OSDI_A) || osd_mode < 3) osd_flick = 0;
        else if (edge & (OSDI_UP | OSDI_DOWN)) {
            int want = (osd_flick & 1) ? OSDI_DOWN : OSDI_UP;
            if (osd_flick && now - osd_flick_from > 2 * f) osd_flick = 0, want = OSDI_UP;
            if (edge & want) {
                if (!osd_flick) osd_flick_from = now;
                if (++osd_flick == 4) {
                    osd_flick = 0;
                    osd_set_open(1);
                    osd_wait_release = 1;        /* fire je još dolje */
                    return;
                }
            } else if (edge & OSDI_UP) { osd_flick = 1; osd_flick_from = now; }
            else osd_flick = 0;
        }
        if (aga_osd_hide) {                      /* zatvoren: sve pušteno, ili najviše sekunda */
            if (!osd_closed_at) osd_closed_at = now;
            if (!in || now - osd_closed_at > f) { aga_osd_hide = 0; osd_closed_at = 0; }
        }
        return;
    }
    aga_osd_hide = 1;
    if (osd_learn) { osd_wait_release = ps_is_button(osd_learn) ? 2 : 1; return; }   /* v1.50: a button being learned is not a menu key */
    if (osd_wait_release) {                      /* što ga je otvorilo, prvo pušteno */
        if (in & (osd_wait_release == 2 ? ~0 : OSDI_A | OSDI_B | OSDI_SEL)) return;    /* 2: a direction was learned */
        osd_wait_release = 0;
        edge = in;
    }
    int act = edge, dirs = in & 15;
    if (edge & 15) osd_pad_rep_at = now + f * 2 / 5;            /* držan smjer ponavlja nakon 0.4 s */
    else if (dirs && now >= osd_pad_rep_at) { act |= dirs; osd_pad_rep_at = now + f * 3 / 20; }   /* ...svakih 0.15 s */
    if (act & OSDI_UP)    osd_move(-1);
    if (act & OSDI_DOWN)  osd_move(+1);
    if (act & OSDI_LEFT)  osd_lr(-1);
    if (act & OSDI_RIGHT) osd_lr(+1);
    if (act & OSDI_A)     osd_enter();
    if (act & OSDI_B)     osd_back();
    if (act & OSDI_SEL)   osd_set_open(0);
}

/* $5284 / $5285: monitor line off / on (agaboot HUD); $5286: save request
   pročitan i obavljen (agaboot, pri izlasku); $5288-$528B (8-11): kako se
   OSD otvara (osd_mode) - off ga zatvara i ne ostavlja način da se otvori */
void aga_osd_command(int v)
{
    if (v == 0 || v == 1) hud_on = v;
    if (v == 2) osd_save_req = 0;
    if (v >= 8 && v <= 11) {
        osd_mode = v & 3;
        if (!osd_mode) { osd_open = 0; hud_on = 0; }
    }
}

/* aga_diag.c SEL_OSD: word 0 flags (bit 0 save zatražen, bit 1 monitor
   uključen, bit 2 menu otvoren), pa scanlines %, shape, mask, look, scale,
   brightness, gamma, flicker fixer */
uint16_t aga_osd_info(int i)
{
    if (i == 0) return (uint16_t)((osd_save_req ? 1 : 0) | (hud_on ? 2 : 0) | (osd_open ? 4 : 0) | 8);   /* 8: word 9 je veličina */
    static const uint8_t item[10] = { 0, OI_SCAN, OI_SHAPE, OI_MASK, OI_LOOK, OI_SCALE,
                                      OI_BRIGHT, OI_GAMMA, OI_FLICKER, OI_SIZE };
    if (i >= 1 && i <= 9) return (uint16_t)osd_value(item[i]);
    return 0;
}

/* ---- monitorove brojke (core 3, svake dvije sekunde dok je uključen) ---- */
static uint32_t *const hud_req = MBOX_LOW(0x1c80);     /* low memory, kao req */
static int hud_temp = -1, hud_fps = -1;
static uint32_t hud_thr;
static uint64_t hud_next, hud_fps_from;
static uint32_t hud_frames;
static int mbox_call_on(uint32_t *b, uint32_t bytes, int wait);

static int hud_gap_ms, hud_key_ms, hud_usb_ms;
volatile uint32_t bm_usb_loop_us;                 /* set by the USB loop (core 1) */
static uint64_t hud_last_frame, hud_gap_max;
static void hud_sample(void)
{
    uint64_t now = mbox_now(), f;
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
    if (hud_last_frame && now - hud_last_frame > hud_gap_max) hud_gap_max = now - hud_last_frame;
    hud_last_frame = now;
    hud_frames++;
    if (!hud_fps_from) { hud_fps_from = now; hud_frames = 0; }
    if (now - hud_fps_from >= f) {
        hud_fps = (int)((uint64_t)hud_frames * f / (now - hud_fps_from));
        hud_gap_ms = (int)(hud_gap_max * 1000u / f);
        hud_gap_max = 0;
        extern volatile uint32_t bm_key_latency_us;
        hud_key_ms = (int)(bm_key_latency_us / 1000u); bm_key_latency_us = 0;
        hud_usb_ms = (int)(bm_usb_loop_us / 1000u); bm_usb_loop_us = 0;
        hud_fps_from = now;
        hud_frames = 0;
    }
    if (now < hud_next) return;
    hud_next = now + 2 * f;
    int c = 1;
    hud_req[c++] = 0;
    hud_req[c++] = LE32(0x30006); hud_req[c++] = LE32(8); hud_req[c++] = 0;   /* GET_TEMPERATURE */
    int tpos = c; hud_req[c++] = 0; hud_req[c++] = 0;
    hud_req[c++] = LE32(0x30046); hud_req[c++] = LE32(4); hud_req[c++] = 0;   /* GET_THROTTLED */
    int fpos = c; hud_req[c++] = 0;
    hud_req[c++] = 0;
    hud_req[0] = LE32(c << 2);
    if (mbox_call_on(hud_req, MBOX_BUF_BYTES, 0) == 0) {           /* ne čeka drugog pozivatelja */
        hud_temp = (int)((LE32(hud_req[tpos + 1]) + 500) / 1000);
        hud_thr = LE32(hud_req[fpos]);
    }
}

/* Pi4000: F11 > System > Temperatur and the ARM clock as measured - read
   every 2 s while asked for */
static int osd_arm_mhz = -1;
int bm_osd_arm_mhz(void) { return osd_arm_mhz; }
int bm_osd_temp(uint32_t *thr)
{
    uint64_t now = mbox_now();
    if (now >= hud_next) {
        int c = 1;
        hud_req[c++] = 0;
        hud_req[c++] = LE32(0x30006); hud_req[c++] = LE32(8); hud_req[c++] = 0;
        int tpos = c; hud_req[c++] = 0; hud_req[c++] = 0;
        hud_req[c++] = LE32(0x30046); hud_req[c++] = LE32(4); hud_req[c++] = 0;
        int fpos = c; hud_req[c++] = 0;
        hud_req[c++] = LE32(0x30047); hud_req[c++] = LE32(8); hud_req[c++] = 0;   /* GET_CLOCK_RATE_MEASURED */
        int mpos = c; hud_req[c++] = LE32(3); hud_req[c++] = 0;                   /* ARM */
        hud_req[c++] = 0;
        hud_req[0] = LE32(c << 2);
        if (mbox_call_on(hud_req, MBOX_BUF_BYTES, 0) == 0) {
            hud_temp = (int)((LE32(hud_req[tpos + 1]) + 500) / 1000);
            hud_thr = LE32(hud_req[fpos]);
            osd_arm_mhz = (int)((LE32(hud_req[mpos + 1]) + 500000u) / 1000000u);
        }
        uint64_t f; __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
        hud_next = now + 2 * f;
    }
    *thr = hud_thr;
    return hud_temp;
}

/* The TinyUSB wheel counter is optional (the alternative native DWC2
 * backend has no report parser). Missing symbols must not break its link. */
extern void frf_tinyusb_mouse_wheel_stats(uint32_t*,uint32_t*)
    __attribute__((weak));
extern void frf_tinyusb_mouse_packet_stats(uint32_t*,uint32_t*) __attribute__((weak));
extern void frf_tinyusb_mouse_identity_stats(uint32_t*,uint32_t*) __attribute__((weak));
static void hud_draw(const struct osd_fb *f)
{
    char t[48], *p = t;
    if (hud_temp >= 0) { p = osd_num(p, hud_temp); *p++ = 'C'; *p++ = ' '; }
    if (hud_fps >= 0) { p = osd_num(p, hud_fps); *p++ = 'F'; *p++ = 'P'; *p++ = 'S'; }
    {   /* BM-Amiga: the longest gap between two frames in the last second
           (ms) - where the chipset loop stalls, e.g. right after a reset */
        *p++ = ' '; *p++ = 'G'; p = osd_num(p, hud_gap_ms);
        /* K: worst delay of a key from USB to the menu, U: longest USB loop round (ms) */
        *p++ = ' '; *p++ = 'K'; p = osd_num(p, hud_key_ms);
        *p++ = ' '; *p++ = 'U'; p = osd_num(p, hud_usb_ms);
        { extern uint32_t bm_osd_draw_us(void); *p++ = ' '; *p++ = 'D'; p = osd_num(p, (int)(bm_osd_draw_us() / 1000u)); }
    }
    if (frf_tinyusb_mouse_wheel_stats) {
        uint32_t reports=0,notches=0;
        frf_tinyusb_mouse_wheel_stats(&reports,&notches);
        *p++=' '; *p++='W';
        p=osd_num(p,(int)(notches%100000u));
    }
    if(frf_tinyusb_mouse_packet_stats) {
        uint32_t len=0,mode=0;
        frf_tinyusb_mouse_packet_stats(&len,&mode);
        *p++=' ';*p++=mode?'R':'B';p=osd_num(p,(int)(len%100u));
    }
    if(frf_tinyusb_mouse_identity_stats) {
        uint32_t id=0,e=0;
        static const char hex[]="0123456789ABCDEF";
        frf_tinyusb_mouse_identity_stats(&id,&e);
        *p++=' ';
        for(int i=28;i>=0;i-=4){if(i==12)*p++=':';*p++=hex[(id>>i)&15u];}
        *p++=' ';*p++='E';*p++=e?'1':'0';
    }
    *p = 0;
    if (!t[0]) return;
    uint32_t col = (hud_thr & 0x7) ? 0xFFFF4040u : (hud_thr & 0x8) ? 0xFFFFD040u : 0xFF60FF60u;
    int w = osd_len(t) * OSD_CW, x = f->x0 + f->w - w - 10, y = f->y0 + 4;
    osd_fill(f, x - 4, y - 2, w + 6, OSD_CH + 2, 0xFF000000u);
    osd_text(f, x, y, t, col);
}

/* Pi4000 keyboard diagnosis, always at the top left of the screen, menu or
   not: the worst values since boot (ms) - K key USB->menu, U USB loop round,
   C pause of the keyboard service, H longest cursor key hold reported by
   the keyboard - and the counters T (key changes) / M (taken by the menu). */
static volatile int diag_on = 0;   /* 1: diagnosis line on screen (keyboard hunt, v0.20-v0.24) */
static void diag_draw(const struct osd_fb *f)
{
    extern volatile uint32_t bm_key_latency_max_us, bm_usb_loop_max_us,
                             bm_vcia_gap_max_us, bm_kbd_hold_max_us;
    extern void frf_native_usb_keyboard_stats(uint32_t out[5]) __attribute__((weak));
    extern volatile uint32_t frf_osd_input_drained;
    uint32_t k[5] = { 0 };
    if (frf_native_usb_keyboard_stats) frf_native_usb_keyboard_stats(k);
    char t[64], *p = t;
    *p++ = 'K'; p = osd_num(p, (int)(bm_key_latency_max_us / 1000u % 10000u)); *p++ = ' ';
    *p++ = 'U'; p = osd_num(p, (int)(bm_usb_loop_max_us / 1000u % 10000u)); *p++ = ' ';
    *p++ = 'C'; p = osd_num(p, (int)(bm_vcia_gap_max_us / 1000u % 10000u)); *p++ = ' ';
    *p++ = 'H'; p = osd_num(p, (int)(bm_kbd_hold_max_us / 1000u % 10000u)); *p++ = ' ';
    *p++ = 'T'; p = osd_num(p, (int)(k[1] % 10000u)); *p++ = ' ';
    *p++ = 'M'; p = osd_num(p, (int)(frf_osd_input_drained % 10000u));
    *p = 0;
    int w = osd_len(t) * OSD_CW, x = f->x0 + 10, y = f->y0 + 4;
    osd_fill(f, x - 4, y - 2, w + 6, OSD_CH + 2, 0xFF000000u);
    osd_text(f, x, y, t, 0xFFFFD040u);
}

static uint32_t osd_fps;    /* menu frames per second (diagnosis) */
__attribute__((unused)) static void osd_fps_draw(const struct osd_fb *f, int x, int y, int w, uint32_t col)
{
    char b[24];
    char *p = osd_num(b, (int)osd_fps);
    *p++ = ' '; *p++ = 'K';
    p = osd_num(p, (int)(osd_keys_seen % 1000u));
    p[0] = 0;
    osd_text(f, x + w - 10 - osd_len(b) * OSD_CW, y, b, col);
}

/* F12, BMCA's floppy menu: drive tabs on top (DF0 DF1 | RESET), the disk in
   the drive, then the list - "..", eject, [folders], images - and help. */
static void flp_draw(const struct osd_fb *f)
{
    const uint32_t back = 0xFF0055AAu, white = 0xFFFFFFFFu, dim = 0xFFB0C8E8u,
                   orange = 0xFFFF8800u, sel_fg = 0xFF0055AAu;
    const int cw = OSD_CW, ch = OSD_CH;
    const int en = osd_en();
    const int ndf = FT_RESET, reset_tab = flp_drive == FT_RESET;
    const char *help = reset_tab ? (en ? "<> drive  Enter reset  Esc close" : "<> Laufwerk  Enter Reset  Esc zu")
                                 : (en ? "<> drive  Enter  Backspace up  Esc close" : "<> Laufwerk  Enter  Ruecktaste hoch  Esc zu");
    int need = (ndf * 5 + 8) * cw + 24 * cw;                 /* tabs and the folder */
    int nh = (osd_len(help) + 2) * cw;
    if (nh > need) need = nh;
    int w = f->w / 2;
    if (w < need) w = need;
    if (w > f->w - 8) w = f->w - 8;
    int h = f->h * 2 / 3;
    int x = f->x0 + (f->w - w) / 2, y = f->y0 + (f->h - h) / 2;
    int cols = w / cw - 2;
    int rows = h / ch - 6;
    if (rows < 3) rows = 3;
    flp_rows = rows;

    osd_fill(f, x - 2, y - 2, w + 4, h + 4, white);
    osd_fill(f, x, y, w, h, back);

    /* tabs: DF0 DF1 ..., a small line, RESET */
    int ty = y + ch / 2 + 1;
    for (int d = 0; d < ndf; d++) {
        char tab[4] = { 'D', 'F', (char)('0' + d), 0 };
        int tx = x + cw + d * 5 * cw;
        int sel = d == flp_drive;
        if (sel) osd_fill(f, tx - cw / 2, ty - 1, 4 * cw, ch, white);
        osd_text(f, tx, ty, tab, sel ? sel_fg : dim);
    }
    {
        int tx = x + cw + ndf * 5 * cw;
        osd_fill(f, tx - cw, ty - 1, 1, ch, dim);
        if (reset_tab) osd_fill(f, tx - cw / 2, ty - 1, 6 * cw, ch, white);
        osd_text(f, tx, ty, "RESET", reset_tab ? sel_fg : dim);
    }
    if (!reset_tab) {   /* the folder, right; its end if it is long */
        const char *d = bm_flp_dir();
        int l = osd_rawlen(d), room = cols - (ndf * 5 + 8);
        if (room > 4) {
            if (l > room) d += l - room, l = room;
            osd_text_raw(f, x + w - cw - l * cw, ty, d, dim);
        }
    }

    /* what is in the drive */
    int y0 = y + 2 * ch + ch / 2;
    {
        char info[80]; int k = 0;
        const char *v;
        if (reset_tab) v = bm_lang_tr(en ? "Restart the Amiga (reset)" : "Amiga neu starten (Reset)");
        else { const char *in = flp_in(); v = in[0] ? in : "-"; }
        for (; *v && k < cols && k < 79; v++) info[k++] = *v;
        info[k] = 0;
        osd_text_raw(f, x + cw, y0, info, white);
    }
    osd_fill(f, x + cw, y0 + ch + 1, w - 2 * cw, 1, dim);

    /* the list */
    int y_list = y0 + ch + ch / 2;
    int n = flp_n();
    int first = flp_row >= rows ? flp_row - rows + 1 : 0;
    for (int j = 0; j < rows && first + j < n; j++) {
        int r = first + j, ly = y_list + j * ch;
        int sel = r == flp_row;
        if (sel) osd_fill(f, x + cw / 2, ly - 1, w - cw, ch, white);
        char t[80]; int m = 0;
        uint32_t col = white;
        if (reset_tab) {
            const char *v = en ? "Enter = reset" : "Enter = Reset";
            for (; *v; v++) t[m++] = *v;
        } else {
            int e = flp_entry(r);
            if (e == FLP_UP) { t[m++] = '.'; t[m++] = '.'; }
            else if (e == FLP_EJECT || e == FLP_NEW) {
                const char *v = e == FLP_EJECT ? (en ? "< eject >" : "< auswerfen >")
                                               : (en ? "< new blank disk >" : "< neue leere Diskette >");
                for (; *v; v++) t[m++] = *v;
                col = dim;
            } else {
                const char *v = bm_flp_is_usb(e) ? bm_lang_tr(en ? "USB stick" : "USB-Stick") : bm_flp_name(e);
                int dir = bm_flp_is_dir(e), vol = bm_flp_is_vol(e);
                int l = osd_rawlen(v);
                if (!dir && !vol && l > 4 && (v[l-3] == 'a' || v[l-3] == 'A')) l -= 4;                  /* no ".adf" */
                if (dir || vol) t[m++] = '[';
                for (int i = 0; i < l && m < cols - 1 && m < 78; i++) t[m++] = v[i] == '_' ? ' ' : v[i];
                if (dir || vol) t[m++] = ']';
            }
        }
        t[m] = 0;
        osd_text(f, x + cw, ly, t, sel ? sel_fg : col);
    }
    if (first > 0) osd_text(f, x + w - 2 * cw, y_list, "^", orange);
    if (first + rows < n) osd_text(f, x + w - 2 * cw, y_list + (rows - 1) * ch, "v", orange);

    /* a message, else the help */
    const char *msg =
        flp_msg == 1  ? (en ? "Inserted" : "Eingelegt") :
        flp_msg == 2  ? (en ? "Ejected" : "Ausgeworfen") :
        flp_msg == 4  ? (en ? "Blank disk made - Enter inserts it" : "Leere Diskette angelegt - Enter legt sie ein") :
        flp_msg == -2 ? (en ? "Disk was written - it stays in" : "Diskette beschrieben - bleibt drin") :
        flp_msg == -20? (en ? "SD card busy - press F12 again" : "SD-Karte belegt - F12 nochmal") :
        flp_msg == -1 ? (en ? "Could not read the image" : "Image konnte nicht gelesen werden") :
        flp_msg == -10 ? (en ? "ZIP list or name too long" : "ZIP-Liste oder Name zu lang") :
        flp_msg == -9 ? (en ? "No matching ADF or IPF in ZIP" : "Keine passende ADF oder IPF im ZIP") :
        flp_msg == -8 ? (en ? "Unsupported or damaged ZIP" : "ZIP nicht unterstuetzt oder defekt") :
        flp_msg == -7 ? (en ? "Unsupported or damaged IPF" : "IPF nicht unterstuetzt oder defekt") :
        flp_msg == -6 ? (en ? "A real drive: change the disk by hand" : "Echtes Laufwerk: Diskette von Hand wechseln") :
        flp_msg == -5 ? (en ? "Not enough memory - eject a disk" : "Speicher reicht nicht - Disk auswerfen") :
        flp_msg == -3 ? (en ? "Could not save" : "Konnte nicht speichern") :
        NULL;
    int yb = y + h - ch - ch / 2;
    osd_fill(f, x + cw, yb - 4, w - 2 * cw, 1, dim);
    osd_text(f, x + cw, yb, msg ? msg : help, msg ? orange : dim);
}

/* DHn's choice list: off, the .hdf files (with their ending), the folders [like this] */
static void pick_draw(const struct osd_fb *f)
{
    const uint32_t back = 0xFF0055AAu, white = 0xFFFFFFFFu, dim = 0xFFB0C8E8u,
                   orange = 0xFFFF8800u, blue = 0xFF0055AAu;
    int n = pick_n(), cur = pick_get();
    int visible = n < 12 ? n : 12;
    int first = osd_pick_row >= visible ? osd_pick_row - visible + 1 : 0;
    /* v1.43: wider (48 characters), and a long name is shortened in the
       middle ("ProTracker-Simp...RTG.hdf") instead of running out of the
       window over the menu behind it */
    int w = 48 * OSD_CW + 16, h = (visible + 4) * OSD_CH + 14;
    if (w > f->w - 16) w = f->w - 16;
    int x = f->x0 + (f->w - w) / 2, y = f->y0 + (f->h - h) / 2;
    if (x < f->x0) x = f->x0;
    if (y < f->y0) y = f->y0;
    int en = osd_en();
    osd_fill(f, x - 2, y - 2, w + 4, h + 4, white);
    osd_fill(f, x, y, w, h, back);
    char t[40] = "DH0";
    int k = 3;
    if (osd_pick > 9 && osd_pick != PICK_CD) { t[2] = (char)('0' + osd_pick / 10); t[k++] = (char)('0' + osd_pick % 10); }
    else t[2] = (char)('0' + osd_pick);
    if (osd_pick == PICK_CD) { t[0] = 'C'; t[1] = 'D'; t[2] = '0'; }
    const char *a = bm_lang_tr(en ? " - choose" : " - auswaehlen");
    while (*a && k < 38) t[k++] = *a++;
    t[k] = 0;
    osd_text(f, x + 10, y + 4, t, white);
    osd_fill(f, x + 8, y + OSD_CH + 4, w - 16, 1, orange);
    for (int j = 0; j < visible; j++) {
        int i = first + j, ly = y + 4 + (j + 2) * OSD_CH;
        char v[136], full[208];
        pick_text(i, full, sizeof full);
        const char *ft = i ? full : bm_lang_tr(full);        /* 0: "Off", "Empty"; the others are names */
        int room = (w - 20) / OSD_CW - 4;                   /* "* " in front, the scroll mark behind */
        if (room < 8) room = 8;
        if (room > (int)sizeof v - 3) room = (int)sizeof v - 3;
        int l = osd_rawlen(ft), m = 2;
        if (l <= room) { for (int q = 0; q < l; q++) v[m++] = ft[q]; }
        else {
            int tail = ft[0] == '[' ? 4 : 8, head = room - 3 - tail;   /* the end stays: ".hdf", "]" */
            for (int q = 0; q < head; q++) v[m++] = ft[q];
            v[m++] = '.'; v[m++] = '.'; v[m++] = '.';
            for (int q = l - tail; q < l; q++) v[m++] = ft[q];
        }
        v[m] = 0;
        v[0] = i == cur ? '*' : ' ';
        v[1] = ' ';
        int sel = i == osd_pick_row;
        if (sel) osd_fill(f, x + 4, ly - 1, w - 8, OSD_CH, white);
        osd_text_raw(f, x + 10, ly, v, sel ? blue : (v[2] == '[' ? orange : white));
    }
    if (first > 0) osd_text(f, x + w - 22, y + 4 + 2 * OSD_CH, "<", orange);
    if (first + visible < n) osd_text(f, x + w - 22, y + 4 + (visible + 1) * OSD_CH, ">", orange);
    int by = y + 4 + (visible + 2) * OSD_CH;
    osd_fill(f, x + 8, by + 2, w - 16, 1, dim);
    osd_text(f, x + 10, by + 6, en ? "Enter take   Esc back" : "Enter uebernehmen   Esc zurueck", dim);
}

/* what an action on the left does, and where it stands (BMCA's two lines) */
static void osd_action_lines(int it, const char **l1, char *l2)
{
    int en = osd_en();
    char v[48];
    osd_value_text(it, v);
    const char *d = "";
    switch (it) {
    case OI_ACT_SAVE:    *l1 = en ? "Write the settings to the card" : "Einstellungen auf die Karte schreiben";
                         d = en ? "Enter (restarts when the system changed)" : "Enter (Neustart, wenn sich das System aendert)"; break;
    case OI_ACT_DEFAULT: *l1 = en ? "Back to the defaults (then Save)" : "Zurueck auf Standard (danach Speichern)";
                         d = "Enter"; break;
    case OI_ACT_RESTART: *l1 = en ? "Restart the Pi with the saved settings" : "Pi mit den gespeicherten Einstellungen neu starten";
                         d = "Enter"; break;
    case OI_ACT_OFF:     *l1 = en ? "Write the drives back, then switch off" : "Laufwerke sichern, dann ausschalten";
                         d = "Enter"; break;
    case OI_CLOSE:       *l1 = en ? "Close the menu" : "Menue schliessen";
                         d = "Enter / Esc"; break;
    case OI_HELP:        *l1 = en ? "Which files go into which folder" : "Welche Dateien in welchen Ordner gehoeren";
                         d = "Enter"; break;
    default:             *l1 = ""; break;
    }
    const char *src = v[0] ? v : d;
    int i = 0;
    for (; src[i] && i < 47; i++) l2[i] = src[i];
    l2[i] = 0;
}

/* F11, BMCA's layout: the areas and the actions on the left, the rows of
   the area on the right ("label  < value >"), a help line at the bottom.
   Topaz-sized font, Workbench 1.3 blue and white. */
/* F11's window: where and how big (the first-start window takes the same) */
static void osd_menu_box(const struct osd_fb *f, int *left_w, int *px, int *py, int *pw, int *ph)
{
    const int cw = OSD_CW, ch = OSD_CH, rh = OSD_CH + 1;
    const int ntop = (int)sizeof osd_list_top;
    int left_chars = 0;
    for (int k = 0; k < ntop; k++) { int l = osd_len(osd_lbl(osd_list_top[k])); if (l > left_chars) left_chars = l; }
    *left_w = (left_chars + 2) * cw;
    int w = *left_w + 54 * cw;
    if (w > f->w - 8) w = f->w - 8;
    int list_rows = ntop + 3;
    int h = 2 * ch + ch / 2 + list_rows * rh + 2 * ch;
    if (h > f->h - 8) h = f->h - 8;
    int x = f->x0 + (f->w - w) / 2, y = f->y0 + (f->h - h) / 2;
    if (x < f->x0) x = f->x0;
    if (y < f->y0) y = f->y0;
    *px = x; *py = y; *pw = w; *ph = h;
}

/* v1.71: n lines of text in avail lines of picture: the usual 11 a row, on a
   low picture (NTSC, 200 lines) closer together, 9 at the least */
static int osd_row_fit(int n, int avail)
{
    int rh = OSD_CH + 1;
    while (rh > OSD_CH - 1 && (n - 1) * rh + OSD_CH - 2 > avail) rh--;
    return rh;
}

/* v0.87: the first start - the data partition was made, and where things go */
static void welcome_draw(const struct osd_fb *f)
{
    const uint32_t back = 0xFF0055AAu, white = 0xFFFFFFFFu, dim = 0xFFB0C8E8u, orange = 0xFFFF8800u;
    const int cw = OSD_CW, ch = OSD_CH;
    const int en = osd_en();
    int lw, x, y, w, h;
    osd_menu_box(f, &lw, &x, &y, &w, &h);
    osd_fill(f, x - 2, y - 2, w + 4, h + 4, white);
    osd_fill(f, x, y, w, h, back);
    const int help = osd_direct == 4;              /* F11 > Hilfe: the same text */
    osd_text(f, x + cw, y + ch / 2 + 1, help ? (en ? "Pi4000 help" : "Pi4000 Hilfe")
                                             : (en ? "Welcome to Pi4000" : "Willkommen beim Pi4000"), white);
    {   const char *vt = "v" BM_VERSION;
        osd_text(f, x + w - cw - osd_len(vt) * cw, y + ch / 2 + 1, vt, dim);
    }
    if (help) {   /* the pages as tabs, after the title */
        static const char *const tde[3] = { "Dateien", "Tasten", "RTG" }, *const ten[3] = { "Files", "Keys", "RTG" };
        int tx = x + cw + (osd_len(en ? "Pi4000 help" : "Pi4000 Hilfe") + 3) * cw, ty = y + ch / 2 + 1;
        for (int i = 0; i < 3; i++) {
            const char *t = (en ? ten : tde)[i];
            if (i == help_page) osd_fill(f, tx - cw / 2, ty - 1, (osd_len(t) + 1) * cw, ch, white);
            osd_text(f, tx, ty, t, i == help_page ? back : dim);
            tx += (osd_len(t) + 3) * cw;
        }
    }
    int y_top = y + 2 * ch;
    osd_fill(f, x + cw, y_top - 3, w - 2 * cw, 1, orange);
    int y_bot = y + h - 2 * ch;

    if (help && help_page) {
        static const char *const kde[] = {
            "  F11, Strg+Esc              Einstellungen",
            "  Shift+F11, Strg+Shift+Esc  Amiga anhalten / weiter",
            "  F12, Strg+Tab              Disketten (1-4 = DF0-DF3)",
            "  Strg+Amiga+Amiga           Amiga-Reset",
            "  Strg+li.Alt+F11            Amiga-Reset",
            "  F11>System>Rechte Strg     auch rechte Amiga-Taste",
            "  Strg+li.Shift+F11          Pi neu starten",
            "  Strg+li.Shift+Ruecktaste   Pi neu starten",
            "  Fn+F10 (Pi 400), Strg+F10  Pi ausschalten",
            "  Druck                      Bildschirmfoto nach amiga/scr",
            "",
            "In den Menues: Hoch/Runter waehlen, Links/Rechts",
            "aendern, Enter ausfuehren, Esc zurueck.",
            "",
            "Tastatur-Joystick (F11 > Controller):",
            "  Pfeile + Strg, Ziffernblock + 0 oder WASD + Alt",
            "  Pfeile + Strg + Alt: Alt ist Feuerknopf 2",
        };
        static const char *const ken[] = {
            "  F11, Ctrl+Esc              settings",
            "  Shift+F11, Ctrl+Shift+Esc  pause / resume the Amiga",
            "  F12, Ctrl+Tab              floppies (1-4 = DF0-DF3)",
            "  Ctrl+Amiga+Amiga           Amiga reset",
            "  Ctrl+l.Alt+F11             Amiga reset",
            "  F11>System>Right Ctrl      can be right Amiga",
            "  Ctrl+l.Shift+F11           restart the Pi",
            "  Ctrl+l.Shift+Backspace     restart the Pi",
            "  Fn+F10 (Pi 400), Ctrl+F10  switch the Pi off",
            "  Print                      screenshot into amiga/scr",
            "",
            "In the menus: Up/Down choose, Left/Right change,",
            "Enter does it, Esc goes back.",
            "",
            "Keyboard joystick (F11 > Controller):",
            "  arrows + Ctrl, keypad + 0 or WASD + Alt",
            "  arrows + Ctrl + Alt: Alt is fire button 2",
        };
        static const char *const rde[] = {
            "RTG: die Workbench in hoher Aufloesung ueber HDMI",
            "(bis 1920x1080, 16 oder 32 Bit). Die Grafikkarte",
            "uaegfx ist eingebaut, ein Treiber ist nicht noetig.",
            "",
            "RTG mit Picasso96 funktioniert nicht mit AROS.",
            "",
            "  1. Eigenes Kickstart 3.x nach amiga/rom und in",
            "     F11 > System > Kickstart waehlen.",
            "  2. Picasso96 installieren (Aminet oder iComp),",
            "     im Installer die Karte \"uaegfx\" waehlen.",
            "  3. Neu starten, in Prefs/ScreenMode einen Modus",
            "     \"Pi4000:...\" waehlen, Testen, Speichern.",
        };
        static const char *const ren[] = {
            "RTG: the Workbench in high resolution over HDMI",
            "(up to 1920x1080, 16 or 32 bit). The graphics card",
            "uaegfx is built in, no driver is needed.",
            "",
            "RTG with Picasso96 does not work with AROS.",
            "",
            "  1. Your own Kickstart 3.x into amiga/rom, then",
            "     pick it in F11 > System > Kickstart.",
            "  2. Install Picasso96 (Aminet or iComp), choose",
            "     the card \"uaegfx\" in the installer.",
            "  3. Restart, pick a mode \"Pi4000:...\" in",
            "     Prefs/ScreenMode, Test, Save.",
        };
        const char *const *pl; int n;
        if (help_page == 1) { pl = en ? ken : kde; n = (int)(sizeof kde / sizeof kde[0]); }
        else { pl = en ? ren : rde; n = (int)(sizeof rde / sizeof rde[0]); }
        int ly = y_top + ch / 2, rh = osd_row_fit(n, y_bot - 4 - ly);
        for (int i = 0; i < n && ly + ch - 2 <= y_bot - 4; i++, ly += rh)
            osd_text(f, x + 2 * cw, ly, pl[i], pl[i][0] == ' ' ? white : dim);
        goto bottom;
    }

    char size[48], *p = size;
    uint32_t mb = welcome_mb;
    const char *pre = en ? "now " : "jetzt ";
    while (*pre) *p++ = *pre++;
    if (mb >= 10240u) { p = osd_num(p, (int)(mb / 1024u)); *p++ = ' '; *p++ = 'G'; *p++ = 'B'; }
    else if (mb >= 1024u) { p = osd_num(p, (int)(mb / 1024u)); *p++ = ','; p = osd_num(p, (int)(mb % 1024u * 10u / 1024u)); *p++ = ' '; *p++ = 'G'; *p++ = 'B'; }
    else { p = osd_num(p, (int)mb); *p++ = ' '; *p++ = 'M'; *p++ = 'B'; }
    *p = 0;

    static const char *const de[] = {
        "Die Datenpartition PI4000 wurde auf die",
        "ganze SD-Karte vergroessert:",
        "",
        "Am PC (Laufwerk PI4000) in die Ordner unter",
        "amiga/ kopieren:",
        "  amiga/rom     Kickstart-ROMs (kick31.rom ...)",
        "  amiga/hdf     Festplatten-Images (.hdf)",
        "  amiga/hdd     Ordner, die der Amiga als",
        "                Festplatte sieht",
        "  amiga/adf     Disketten-Images (.adf)",
        "  amiga/iso     CD-Abbilder (.iso .cue .bin .chd)",
        "",
        "Ohne eigenes ROM startet das freie AROS-ROM.",
        "RTG mit Picasso96 funktioniert nicht mit AROS,",
        "nur mit eigenem Kickstart 3.x (Karte uaegfx).",
        "F11/Strg+Esc Einstellungen, F12/Strg+Tab Disketten.",
    };
    static const char *const enl[] = {
        "The data partition PI4000 was grown to",
        "fill the whole SD card:",
        "",
        "On a PC (drive PI4000), copy into the folders",
        "under amiga/:",
        "  amiga/rom     Kickstart ROMs (kick31.rom ...)",
        "  amiga/hdf     hard disk images (.hdf)",
        "  amiga/hdd     folders the Amiga sees as",
        "                hard disks",
        "  amiga/adf     floppy images (.adf)",
        "  amiga/iso     CD images (.iso .cue .bin .chd)",
        "",
        "Without your own ROM the free AROS ROM starts.",
        "RTG with Picasso96 does not work with AROS,",
        "only with your own Kickstart 3.x (card uaegfx).",
        "F11/Ctrl+Esc settings, F12/Ctrl+Tab floppies.",
    };
    const char *const *l = en ? enl : de;
    static const char *const hde[2] = { "Die Datenpartition PI4000 auf der", "SD-Karte ist" };
    static const char *const hen[2] = { "The data partition PI4000 on the", "SD card is" };
    int ly = y_top + ch / 2, rh = osd_row_fit((int)(sizeof de / sizeof de[0]), y_bot - 4 - ly);
    for (int i = 0; i < (int)(sizeof de / sizeof de[0]) && ly + ch - 2 <= y_bot - 4; i++, ly += rh) {
        const char *t = (help && i < 2) ? (en ? hen : hde)[i] : l[i];
        osd_text(f, x + 2 * cw, ly, t, t[0] == ' ' ? white : dim);
        if (i == 1) osd_text(f, x + 2 * cw + (osd_len(t) + 1) * cw, ly, help ? size + (en ? 4 : 6) : size, orange);
    }
bottom:
    osd_fill(f, x + cw, y_bot - 3, w - 2 * cw, 1, dim);
    {   /* switching off: what is happening; else the two buttons, centred */
        extern int bm_osd_off_state(void);
        int st = bm_osd_off_state();
        if (st) {
            const char *m = st == 1 ? (en ? "Powering off - please wait" : "Ausschalten - bitte warten")
                                    : (en ? "You can switch off now" : "Jetzt ausschalten");
            osd_text(f, x + (w - osd_len(m) * cw) / 2, y_bot + ch / 2, m, orange);
            return;
        }
        if (help) {                               /* one button: back to the menu */
            const char *z = en ? "Back" : "Zurueck";
            int zw = (osd_len(z) + 4) * cw, zx = x + (w - zw) / 2, zy = y_bot + ch / 2;
            osd_fill(f, zx - 1, zy - 3, zw + 2, ch + 4, white);
            osd_fill(f, zx, zy - 2, zw, ch + 2, white);
            osd_text(f, zx + 2 * cw, zy, z, back);
            osd_text(f, x + cw, zy, en ? "<> page" : "<> Seite", dim);
            return;
        }
        const char *b[2] = { en ? "Power off" : "Ausschalten", en ? "Continue" : "Weiter" };
        int bw[2] = { (osd_len(b[0]) + 4) * cw, (osd_len(b[1]) + 4) * cw }, gap = 4 * cw;
        int bx = x + (w - bw[0] - gap - bw[1]) / 2, by = y_bot + ch / 2;
        for (int i = 0; i < 2; i++) {
            int sel = i == welcome_sel;
            osd_fill(f, bx - 1, by - 3, bw[i] + 2, ch + 4, sel ? white : dim);
            osd_fill(f, bx, by - 2, bw[i], ch + 2, sel ? white : back);
            osd_text(f, bx + 2 * cw, by, b[i], sel ? back : white);
            bx += bw[i] + gap;
        }
    }
}

/* Pi4000: switching off - all input blocked, the Amiga finishes writing, a small window in the
   middle says what is happening (F11 > Ausschalten, the welcome window's
   button, Fn+F10 / Strg+F10) */
static void off_draw(const struct osd_fb *f)
{
    const uint32_t back = 0xFF0055AAu, white = 0xFFFFFFFFu, orange = 0xFFFF8800u;
    const int cw = OSD_CW, ch = OSD_CH;
    const int en = osd_en();
    extern int bm_osd_off_state(void);
    const int st = bm_osd_off_state();
    const char *t = bm_cf_going() ? (en ? "Changing the configuration" : "Konfiguration wird gewechselt")
                                  : en ? "Pi4000 is switching off" : "Pi4000 wird ausgeschaltet";
    /* v1.23: smaller - shorter words, less border (it was 47 x 6 cells) */
    const char *m = st >= 2 ? (en ? "You can switch off now" : "Jetzt kann der Strom aus")
                            : (en ? "Saving the drives ..." : "Laufwerke sichern ...");
    int lw, x, y, w, h;
    osd_menu_box(f, &lw, &x, &y, &w, &h);
    int tl = osd_len(t) > osd_len(m) ? osd_len(t) : osd_len(m);
    int bw = (tl + 3) * cw, bh = 5 * ch;
    int bx = x + (w - bw) / 2, by = y + (h - bh) / 2;
    osd_fill(f, bx - 2, by - 2, bw + 4, bh + 4, white);
    osd_fill(f, bx, by, bw, bh, back);
    osd_text(f, bx + (bw - osd_len(t) * cw) / 2, by + 4 * ch / 5, t, white);
    osd_fill(f, bx + cw, by + 12 * ch / 5, bw - 2 * cw, 1, orange);
    osd_text(f, bx + (bw - osd_len(m) * cw) / 2, by + 31 * ch / 10, m, st >= 2 ? white : orange);
}
static void power_off_start(void)
{
    extern void bm_osd_shutdown(void);
    extern int bm_osd_off_state(void);
    if (bm_osd_off_state()) return;
    bm_osd_shutdown();                            /* from now on no key, mouse or joystick reaches the Amiga */
    if (!osd_open) osd_set_open(1);
    osd_direct = 5;
    frf_osd_set_cpu_pause(0);                     /* it runs on a moment: its disk buffers get written;
                                                     bm_off_service stops it once the drives are quiet */
}

/* the first-start window's buttons */
static void welcome_do(void)
{
    if (welcome_sel == 0) { power_off_start(); return; }   /* Ausschalten */
    extern int bm_osd_welcome_done(void);         /* Weiter: never again (bm-amiga.ini) */
    int rc = bm_osd_welcome_done();
    if (rc) kprintf("[PI4000] Willkommensfenster: bm-amiga.ini nicht geschrieben (%d)\n", rc);
    osd_set_open(0);
}

static void osd_draw(const struct osd_fb *f)
{
    if (osd_direct == 1) { flp_draw(f); return; }
    if (osd_direct == 3 || osd_direct == 4) { welcome_draw(f); return; }
    if (osd_direct == 5) { off_draw(f); return; }
    if (osd_direct == 9) { upd_draw(f); return; }
    if (osd_direct == 6 || osd_direct == 7) { wlan_draw(f); return; }
    if (osd_direct == 8) { pn_draw(f); return; }
    if (osd_pick >= 0) { pick_draw(f); return; }
    const uint32_t back = 0xFF0055AAu, white = 0xFFFFFFFFu, dim = 0xFFB0C8E8u,
                   orange = 0xFFFF8800u, sel_fg = 0xFF0055AAu;
    const int cw = OSD_CW, ch = OSD_CH, rh = OSD_CH + 1;
    const int en = osd_en();
    const int ntop = (int)sizeof osd_list_top;
    /* which area: the selected one on the left (level 0) or the open one */
    int left_sel = 0;
    if (osd_level == 0) left_sel = osd_row;
    else for (int k = 0; k < ntop; k++) if (osd_list_top[k] == osd_cat) left_sel = k;
    int left_item = osd_list_top[left_sel < ntop ? left_sel : 0];
    int first_act = ntop;
    for (int k = 0; k < ntop; k++) if (osd_list_top[k] < OI_CAT_SYSTEM) { first_act = k; break; }

    int left_w, x, y, w, h;
    osd_menu_box(f, &left_w, &x, &y, &w, &h);
    osd_fill(f, x - 2, y - 2, w + 4, h + 4, white);          /* frame */
    osd_fill(f, x, y, w, h, back);

    /* title */
    const char *t = osd_direct == 2 ? (en ? "Amiga model" : "Amiga-Modell")
                                    : (en ? "Pi4000 settings" : "Pi4000 Einstellungen");
    {   extern int bm_osd_off_state(void);
        int st = bm_osd_off_state();
        if (st == 1) t = en ? "Powering off - please wait" : "Ausschalten - bitte warten";
        else if (st == 2) t = en ? "You can switch off now" : "Jetzt ausschalten";
    }
    osd_text(f, x + cw, y + ch / 2 + 1, t, white);
    {   /* the version, right */
        const char *vt = "v" BM_VERSION;
        osd_text(f, x + w - cw - osd_len(vt) * cw, y + ch / 2 + 1, vt, dim);
    }
    int y_top = y + 2 * ch;
    osd_fill(f, x + cw, y_top - 3, w - 2 * cw, 1, orange);
    int y_bot = y + h - 2 * ch;

    /* left: the areas, a gap, the actions */
    int x_sep = x + cw + left_w;
    osd_fill(f, x_sep, y_top, 1, y_bot - y_top - ch / 2, dim);
    /* v1.71: all of them have to end above the line at the bottom. On a low
       picture (NTSC, also behind an RTG screen) the rows move closer and the
       gap shrinks; if that is not enough, the list scrolls */
    int lrh = rh, lgap = 0, lvis = ntop, lfirst = 0;
    {
        int room = y_bot - 4 - (y_top + ch / 2);
        for (;; lrh--) {
            lgap = room - ((ntop - 1) * lrh + ch - 2);
            if (lgap >= (lrh > ch - 1 ? 4 : 0)) { if (lgap > lrh) lgap = lrh; break; }
            if (lrh == ch - 1) {
                lgap = 0;
                lvis = (room - (ch - 2)) / lrh + 1;
                if (lvis < 1) lvis = 1;
                if (left_sel >= lvis) lfirst = left_sel - lvis + 1;
                break;
            }
        }
    }
    if (lfirst > 0) osd_text(f, x_sep - cw - 2, y_top + ch / 2, "^", orange);
    if (lfirst + lvis < ntop) osd_text(f, x_sep - cw - 2, y_top + ch / 2 + (lvis - 1) * lrh, "v", orange);
    for (int k = lfirst; k < ntop && k < lfirst + lvis; k++) {
        int it = osd_list_top[k];
        int ly = y_top + ch / 2 + (k - lfirst) * lrh + (k >= first_act ? lgap : 0);
        int sel = k == left_sel;
        if (sel) osd_fill(f, x + cw / 2, ly - 1, left_w, ch, osd_level ? dim : white);
        osd_text(f, x + cw, ly, osd_lbl(it), sel ? sel_fg : (it < OI_CAT_SYSTEM ? dim : white));
    }

    /* right: the area's rows, or what the action does */
    int xr = x_sep + cw;
    int rcols = (x + w - cw - xr) / cw;
    int y_list = y_top + ch / 2;
    if (left_item < OI_CAT_SYSTEM) {
        const char *l1; char l2[48];
        osd_action_lines(left_item, &l1, l2);
        osd_text(f, xr, y_list, l1, white);
        osd_text(f, xr, y_list + rh, l2, (osd_confirm || osd_act_result) ? orange : dim);
    } else {
        int n;
        const uint8_t *rows = osd_level ? osd_list : osd_cat_list(left_item, &n);
        if (osd_level) { osd_bt_refresh(); rows = osd_list; n = osd_list_n; }
        int lab = 0;
        for (int r = 0; r < n; r++) { int l = osd_rawlen(osd_row_name(rows[r])); if (l > lab) lab = l; }
        lab += 2;
        /* v1.94: a line before what belongs to the update */
        int part = -1, pgap = 0;
        for (int r = 1; r < n; r++) if (rows[r] == OI_UPDATE) { part = r; pgap = ch - 4; }
        /* v2.05: the configurations stand apart from Save as and Delete: a line above
           and below them, a dot before each, filled and orange for the one that runs */
        const int conf = left_item == OI_CAT_CONF && n > 1, cgap = conf ? ch - 4 : 0;
        if (conf) { pgap = 2 * cgap; lab += 2; }
        int vis = (y_bot - 4 - y_list - pgap) / rh;
        if (vis < 3) vis = 3;
        int cur = osd_level ? osd_row : 0;
        int first = cur >= vis ? cur - vis + 1 : 0;
        if (first > (n > vis ? n - vis : 0)) first = n > vis ? n - vis : 0;
        int xa = x + w - 2 * cw;
        if (first > 0) osd_text(f, xa, y_list, "^", orange);
        if (first + vis < n) osd_text(f, xa, y_list + (vis - 1) * rh + (first ? 0 : cgap), "v", orange);
        for (int r = first; r < n && r < first + vis; r++) {
            int it = rows[r];
            int ly = y_list + (r - first) * rh;
            if (part > first && r >= part) {
                ly += pgap;
                if (r == part) osd_fill(f, xr, ly - pgap / 2 - 2, x + w - cw - xr, 1, dim);
            }
            if (conf && r > 0 && !first) {
                ly += cgap;
                if (r == 1) osd_fill(f, xr, ly - cgap / 2 - 2, x + w - cw - xr, 1, dim);
            }
            if (conf && it == OI_CF_DEL && r > first) {
                ly += cgap;
                osd_fill(f, xr, ly - cgap / 2 - 2, x + w - cw - xr, 1, dim);
            }
            int sel = osd_level && r == osd_row;
            if (sel) osd_fill(f, xr - cw / 2, ly - 1, x + w - cw / 2 - (xr - cw / 2), ch, white);
            const int cf = it >= OI_CF_0 && it <= OI_CF_LAST;
            if (cf) {
                const int on = it - OI_CF_0 == bm_cf_running();
                const uint32_t c = sel ? sel_fg : on ? orange : dim;
                osd_fill(f, xr + 2, ly + 1, 4, 6, c); osd_fill(f, xr + 1, ly + 2, 6, 4, c);
                if (!on) osd_fill(f, xr + 2, ly + 2, 4, 4, sel ? white : back);
            }
            osd_text_raw(f, cf ? xr + 2 * cw : xr, ly, osd_row_name(it), osd_pad_grey(it) ? (sel ? 0xFF8090A8u : 0xFF90A8C8u) : sel ? sel_fg : cf ? white : dim);
            char v[48], vv[56];
            osd_own_name = 0;
            osd_value_text(it, v);
            const char *vt = osd_own_name ? v : bm_lang_tr(v);       /* before the < > come around it */
            if (v[0]) {
                /* v1.10: values the menu only shows (temperature, clock, CPU,
                   Fast RAM, ...) greyed and without the < > */
                int ro = it == OI_PAD_DEF || it == OI_PP_SAVE || it == OI_PP_DEL || it == OI_CF_SAVE || (it >= OI_CF_0 && it <= OI_CF_LAST) || (it == OI_PP_SET && !bm_pp_count()) || it == OI_CPU || it == OI_FASTRAM || it == OI_EMURAM || it == OI_UPDATE || it == OI_HDINFO || it == OI_KBINFO ||
                         it == OI_KBTIME || it == OI_PAD_INFO || it == OI_PAD_HELD || it == OI_PI_TEMP || it == OI_PS_DEV || it == OI_PS_ALL || it == OI_PS_RESET ||
                         it == OI_PI_MHZ || it == OI_BT_STATE || it == OI_WLAN_NET || it == OI_WLAN_STATE || it == OI_WLAN_ADDR ||
                         it == OI_WLAN_SMB || it == OI_WLAN_SMBPW || osd_pad_grey(it) ||
                         (it == OI_USB && bm_usbd_state() != BM_USBD_IN && bm_usbd_state() != BM_USBD_MOUNTED);
                int k = 0, maxv = rcols - lab - 4;
                if (maxv < 4) maxv = 4;
                if (!ro) { vv[k++] = '<'; vv[k++] = ' '; }
                for (int i = 0; vt[i] && i < maxv && k < 52; i++) vv[k++] = vt[i];
                if (!ro) { vv[k++] = ' '; vv[k++] = '>'; }
                vv[k] = 0;
                const uint32_t grey = sel ? 0xFF8090A8u : 0xFF90A8C8u;
                osd_text_raw(f, xr + lab * cw + (ro ? 2 * cw : 0), ly, vv, ro ? grey : (sel ? sel_fg : white));
            }
        }
    }

    /* help */
    osd_fill(f, x + cw, y_bot - 3, w - 2 * cw, 1, dim);
    const char *hl;
    if (osd_level == 0)
        hl = en ? "Up/Down choose  Enter/Right open  Esc close" : "Hoch/Runter waehlen  Enter/Rechts oeffnen  Esc zu";
    else if (osd_direct == 2)
        hl = en ? "<> model  Enter restart  Esc close" : "<> Modell  Enter Neustart  Esc zu";
    else
        hl = en ? "<> value  Up/Down line  Enter  Esc back" : "<> Wert  Hoch/Runter Zeile  Enter  Esc zurueck";
    {   /* v1.57: on the USB stick's rows a warning instead, in Kickstart 1.3's orange */
        int it = osd_level && osd_row >= 0 && osd_row < osd_list_n ? osd_list[osd_row] : -1;
        if (osd_learn && ps_is_button(osd_learn)) {
            osd_text(f, x + cw, y_bot + ch / 2,
                     !ps_all ? (en ? "Press it on the controller   Esc stop" : "Taste am Controller druecken   Esc abbrechen")
                             : (en ? "Press it on the controller   Enter: has none   Esc stop"
                                   : "Taste am Controller druecken   Enter: gibt es nicht   Esc Abbruch"), orange);
            return;
        }
        if (it >= OI_CF_0 && it <= OI_CF_LAST) {   /* v2.04 */
            const char *miss = bm_cf_missing();
            if (osd_confirm == it && miss[0]) {
                char b[72];
                int q = 0;
                for (const char *m = bm_lang_tr(en ? "Not there: " : "Fehlt: "); *m && q < 24; ) b[q++] = *m++;
                int l = osd_rawlen(miss), room = (w - 2 * cw) / cw - q;
                if (room > 70 - q) room = 70 - q;
                for (const char *m = l > room ? miss + l - room : miss; *m; ) b[q++] = *m++;       /* its end says more */
                b[q] = 0;
                osd_text_raw(f, x + cw, y_bot + ch / 2, b, orange);
            } else
                osd_text(f, x + cw, y_bot + ch / 2, osd_confirm == it ? (en ? "The Pi restarts. What is not saved is lost." : "Der Pi startet neu. Nicht Gespeichertes geht verloren.")
                                                                      : (en ? "Enter: restart with this configuration   Esc back" : "Enter: Neustart damit   Esc zurueck"), orange);
            return;
        }
        if (it == OI_CF_DEL) {
            osd_text(f, x + cw, y_bot + ch / 2, en ? "<> which one  Enter delete  Esc back" : "<> welche  Enter loeschen  Esc zurueck", dim);
            return;
        }
        if (it == OI_LOG) {                      /* v1.94: where it is */
            osd_text(f, x + cw, y_bot + ch / 2,
                     en ? "Drive PI4000: amiga/sys/log.txt - no Save needed" : "Laufwerk PI4000: amiga/sys/log.txt - ohne Speichern", orange);
            return;
        }
        if (it == OI_RTG32) {                    /* v2.06 */
            osd_text(f, x + cw, y_bot + ch / 2,
                     en ? "Save, then restart the Amiga" : "Speichern, dann Amiga neu starten", orange);
            return;
        }
        if (it == OI_USB || it == OI_USBAUTO) {
            osd_text(f, x + cw, y_bot + ch / 2,
                     en ? "Always eject the stick here before pulling it out" : "Stick vor dem Abziehen immer hier auswerfen", orange);
            return;
        }
    }
    osd_text(f, x + cw, y_bot + ch / 2, hl, dim);
}

static int menu_on_screen(void)
{
    return __atomic_load_n(&osd_open,__ATOMIC_ACQUIRE) || toast_on();
}
/* Allow overlay composition even without debug HUD enabled. */
static int osd_enabled(void)
{
    return __atomic_load_n(&osd_open,__ATOMIC_ACQUIRE) ||
           __atomic_load_n(&hud_on,__ATOMIC_ACQUIRE) || toast_on() || diag_on;
}
/* aga_video_present, core 3: menu i monitor preko ovog framea */
/* what the menu layer shows: the menu, else the toast */
static void osd_paint(const struct osd_fb *f)
{
    if (osd_open) { osd_draw(f); return; }
    if (toast_on()) {                    /* BMCA's toast: bottom centre, white frame */
        int l = osd_len(toast_text);
        int w = l * OSD_CW + 16, h = OSD_CH + 8;
        int x = f->x0 + (f->w - w) / 2, y = f->y0 + f->h - h - 3 * OSD_CH;
        osd_fill(f, x - 2, y - 2, w + 4, h + 4, 0xffffffffu);
        osd_fill(f, x, y, w, h, 0xff0055aau);
        osd_text(f, x + 8, y + 4, toast_text, 0xffffffffu);
    }
}
static void osd_fb_view(struct osd_fb *f)
{
    f->x0 = (int)crop_x; f->y0 = (int)crop_y;
    f->w = (int)crop_w;  f->h = (int)crop_h;
    if (f->w <= 0 || f->h <= 0) { f->x0 = f->y0 = 0; f->w = AGA_OUT_W; f->h = AGA_OUT_H; }
}

/* ---- the menu as its own HVS plane (Pi 3 / VC4, since v1.76 every Pi) ----------------------------
   Drawing the menu into the Amiga's frames flickered and tore: the chipset
   core keeps writing its pages while one of them is on HDMI, and a dropped
   present leaves a page up that the core then draws over. So the menu gets
   its own picture, double buffered, laid over the Amiga's by the HVS
   unscaled (v1.76: enlarged here, bm_osd_fit.h). It is redrawn only when
   it changes, into the buffer the HVS is not reading. */
#define OSD_BUF_OFF    0x400000u
#define OSD_BUF_BYTES  0x300000u
_Static_assert(OSD_BUF_OFF + 2u * OSD_BUF_BYTES <= AGA_HDMI_AUDIO_OFF, "the menu buffers would reach the HDMI sound ring");
static int osd_pl_on, osd_pl_buf;
static uint32_t osd_scratch[AGA_OUT_W * 2 * AGA_OUT_H];
static uint32_t osd_draw_us;               /* the last menu redraw (HUD: D) */
static inline uint64_t cntfrq_el0(void) { uint64_t f; __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f)); return f; }
static uint32_t osd_pl_x, osd_pl_y, osd_pl_w, osd_pl_h, osd_pl_pitch, osd_pl_hash;

/* v1.76: on every Pi, over every picture. Up to v1.75 a Pi 4 painted the menu
   into the Amiga's own picture (v0.92: not over an RTG screen) - as large as
   that was drawn, so nearly the whole screen with 256 lines, and small with 286. */
static int osd_plane_ok(void) { return !win_mode && disp_w && disp_h && dst_w && crop_w && crop_h; }

static void osd_plane_update(void)
{
    if (!osd_plane_ok() || (!osd_open && !toast_on())) { osd_pl_on = 0; return; }
    struct osd_meas m = { 1 << 30, 1 << 30, -(1 << 30), -(1 << 30), 2166136261u };
    struct osd_fb f = { 0 };
    f.w = OSD_VIEW_W; f.h = OSD_VIEW_H;
    f.m = &m;
    osd_paint(&f);
    if (m.x1 <= m.x0 || m.y1 <= m.y0) { osd_pl_on = 0; return; }
    const int lw = m.x1 - m.x0, lh = m.y1 - m.y0;
    /* v1.76: size and shape from the display alone (bm_osd_fit.h). They came
       from the Amiga's picture, and whole display pixels had to do: over a
       Workbench, a game in 800 x 600 and the Amiga's own picture the menu had
       three sizes, and on a 5:4 monitor letters too narrow or too wide
       (Dell P190S). */
    int sx, sy;
    osd_fit(disp_w, disp_h, phys_w, phys_h, OSD_BUF_BYTES, &sx, &sy);
    uint32_t bw = (uint32_t)(lw * sx + 7) / 8u, bh = (uint32_t)(lh * sy + 7) / 8u, pitch = (bw + 3u) & ~3u;
    if ((uint64_t)pitch * bh * 4u > OSD_BUF_BYTES || bw > disp_w || bh > disp_h || lw > AGA_OUT_W || lh > 2 * AGA_OUT_H) { osd_pl_on = 0; return; }
    int px = (int)((int64_t)(m.x0 + m.x1) * (int)disp_w / (2 * OSD_VIEW_W)) - (int)bw / 2;
    int py = (int)((int64_t)(m.y0 + m.y1) * (int)disp_h / (2 * OSD_VIEW_H)) - (int)bh / 2;
    if (px + (int)bw > (int)disp_w) px = (int)disp_w - (int)bw;
    if (py + (int)bh > (int)disp_h) py = (int)disp_h - (int)bh;
    if (px < 0) px = 0;
    if (py < 0) py = 0;
    uint32_t hash = (m.hash ^ (uint32_t)sx) * 16777619u;
    hash = (hash ^ (uint32_t)sy) * 16777619u;
    if (osd_pl_on && hash == osd_pl_hash && bw == osd_pl_w && bh == osd_pl_h) {
        osd_pl_x = (uint32_t)px; osd_pl_y = (uint32_t)py;
        return;                                  /* nothing changed: same buffer */
    }
    int b = osd_pl_on ? 1 - osd_pl_buf : osd_pl_buf;   /* never the one on HDMI */
    f.m = 0;
    f.d = osd_scratch; f.pitch = AGA_OUT_W; f.sx = f.sy = 1;       /* one to one, in cached memory */
    f.ox = m.x0; f.oy = m.y0; f.bw = lw; f.bh = lh;
    uint64_t t0, t1;
    __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(t0));
    osd_paint(&f);
    osd_grow(osd_scratch, AGA_OUT_W, lw, lh, (uint32_t *)(fb_va + OSD_BUF_OFF + (uintptr_t)b * OSD_BUF_BYTES), (int)pitch, (int)bw, (int)bh, sx, sy);
    __asm__ volatile("dsb sy" ::: "memory");
    __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(t1));
    osd_draw_us = (uint32_t)((t1 - t0) * 1000000u / cntfrq_el0());
    osd_pl_buf = b; osd_pl_on = 1; osd_pl_hash = hash;
    osd_pl_x = (uint32_t)px; osd_pl_y = (uint32_t)py;
    osd_pl_w = bw; osd_pl_h = bh; osd_pl_pitch = pitch;
}

/* unity plane: CTL, POS0, (VC6: alpha,) POS2, POS3, PTR0, PTRCTX0, PITCH0 */
static uint32_t osd_plane(uint32_t o)
{
#ifdef AGA_PI5
    return p5_overlay(o, P5_MENU, osd_pl_x, osd_pl_y, osd_pl_w, osd_pl_h,
                      fb_phys + OSD_BUF_OFF + (uintptr_t)osd_pl_buf * OSD_BUF_BYTES, osd_pl_pitch * 4u);
#endif
    uint32_t start = o++;
    if (hvs_gen == 4) {
        dl_wr(o++, VC4_POS0(osd_pl_x, osd_pl_y));
        dl_wr(o++, VC4_POS2(osd_pl_w, osd_pl_h));
    } else {   /* v0.92: as mask_plane on the Pi 4 */
        dl_wr(o++, POS0_X(osd_pl_x) | POS0_Y(osd_pl_y));
        dl_wr(o++, POS2_ALPHA(0xfff));                                   /* alpha per pixel */
        dl_wr(o++, POS2_H(osd_pl_h) | POS2_W(osd_pl_w));
    }
    dl_wr(o++, 0xdeadbeefUL);                                            /* POS3 ctx (HVS) */
    dl_wr(o++, 0xc0000000UL | (uint32_t)(fb_phys + OSD_BUF_OFF + (uintptr_t)osd_pl_buf * OSD_BUF_BYTES));
    dl_wr(o++, 0xdeadbeefUL);                                            /* PTRCTX0 (HVS) */
    dl_wr(o++, osd_pl_pitch * 4u);
    dl_wr(start, CTL_VALID | CTL_WORDS(o - start) | CTL_ALPHA_EXPAND | CTL_RGB_EXPAND
                 | CTL_FORMAT(FMT_RGBA8888)
                 | (hvs_gen == 4 ? CTL_PIXEL_ORDER(ORDER_VC4_ARGB_BYTES) | VC4_CTL_UNITY
                                 : CTL_PIXEL_ORDER(ORDER_BGRA) | CTL_UNITY_VC6));
    return o;
}

static int toast_on(void);
/* v1.34: the menu in a woven (interlaced) frame, on a Pi 4 without the
   menu's own plane. A woven frame is one page the display shows while the
   chipset draws the next field into it - a live picture. Two things went
   wrong there (videos, OS 3.9 High Res Laced):
   - the chipset's lines ran across the menu: stripes. So the menu's
     rectangle is handed to the chipset, which leaves it alone
     (aga_glue.c, aga_set_overlay_mask);
   - the menu was painted anew every frame, its box white first, then blue,
     then the text - on the live picture that showed as white bands running
     through it. So it is painted aside (osd_scratch) and only the finished
     rectangle copied in, and only when it changed. */
static volatile int osd_mask_on, osd_mask_x0, osd_mask_y0, osd_mask_x1, osd_mask_y1;
int aga_video_osd_mask(int *x0, int *y0, int *x1, int *y1)
{
    *x0 = osd_mask_x0; *y0 = osd_mask_y0; *x1 = osd_mask_x1; *y1 = osd_mask_y1;
    /* the menu closed (or it has its own plane): the chipset draws there again */
    if (!(osd_open || toast_on()) || osd_plane_ok() || osd_shot_hold) osd_mask_on = 0;
    return osd_mask_on;
}

/* aga_video_present, core 3: HUD - and on a Pi 4 the menu too - into this frame */
static void osd_render(uint32_t *dst, int woven)
{
    osd_render_n++;
    if (hud_on) hud_sample();
    else hud_fps_from = 0;
    if (osd_shot_hold) return;                    /* v1.39: a screenshot is waiting for a clean frame */
    int menu = !osd_plane_ok() && (osd_open || toast_on());
    if (!hud_on && !menu && !diag_on) return;
    struct osd_fb f = { 0 };
    f.d = dst; f.pitch = AGA_OUT_W; f.sx = 1; f.sy = woven ? 2 : 1;
    f.bw = AGA_OUT_W; f.bh = woven ? 2 * AGA_OUT_H : AGA_OUT_H;
    osd_fb_view(&f);
    int aside = 0;
    if (menu && woven) {
        static uint32_t last_hash;
        static int last_x0, last_y0, last_x1, last_y1, again;
        struct osd_meas m = { 1 << 30, 1 << 30, -(1 << 30), -(1 << 30), 2166136261u };
        struct osd_fb g = f;
        g.m = &m;
        osd_paint(&g);
        int x0 = (m.x0 - f.ox) * f.sx, x1 = (m.x1 - f.ox) * f.sx;
        int y0 = (m.y0 - f.oy) * f.sy, y1 = (m.y1 - f.oy) * f.sy;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > f.bw) x1 = f.bw;
        if (y1 > f.bh) y1 = f.bh;
        if (m.x1 > m.x0 && m.y1 > m.y0 && x1 > x0 && y1 > y0) {
            /* anew when it changed - and twice more, until the chipset has
               the rectangle and has stopped drawing there */
            if (!osd_mask_on || m.hash != last_hash || x0 != last_x0 || y0 != last_y0 || x1 != last_x1 || y1 != last_y1)
                again = 3;
            last_hash = m.hash; last_x0 = x0; last_y0 = y0; last_x1 = x1; last_y1 = y1;
            osd_mask_x0 = x0; osd_mask_x1 = x1; osd_mask_y0 = y0; osd_mask_y1 = y1;
            osd_mask_on = 1;
            if (again) {
                again--;
                for (int y = y0; y < y1; y++) {     /* what is there now, for pixels the menu leaves */
                    const uint32_t *a = dst + (size_t)y * AGA_OUT_W;
                    uint32_t *b = osd_scratch + (size_t)y * AGA_OUT_W;
                    for (int x = x0; x < x1; x++) b[x] = a[x];
                }
                struct osd_fb sc = f;
                sc.d = osd_scratch;
                osd_paint(&sc);
                for (int y = y0; y < y1; y++) {
                    const uint32_t *a = osd_scratch + (size_t)y * AGA_OUT_W;
                    uint32_t *b = dst + (size_t)y * AGA_OUT_W;
                    for (int x = x0; x < x1; x++) b[x] = a[x];
                }
            }
            aside = 1;
        } else osd_mask_on = 0;
    } else osd_mask_on = 0;
    if (hud_on) hud_draw(&f);
    if (diag_on) diag_draw(&f);
    if (menu && !aside) osd_paint(&f);
}

/* ---- debug overlay --------------------------------------------------------
 * When a game wedges, AmigaOS is gone and caffed cannot answer - but the
 * chipset loop keeps presenting frames, so the screen is the only channel
 * left. And every way out of a wedge (Ctrl-Amiga-Amiga included, measured
 * 2026-09-07) resets the Pi and wipes the counters, which is why two
 * Banshee runs in a row told me jack shit. So: draw the numbers into the
 * frame and photograph them.
 *
 * Seven-segment, not a font: sixteen glyphs from a sixteen-byte table and
 * four rectangles, no font data to carry.
 */
#define OVL_ROWS 12
static volatile uint32_t ovl_val[OVL_ROWS];
static volatile int      ovl_allowed = 0;  /* v0.8.5: only boot config may open this gate */
static volatile int      ovl_on = 0;       /* always off at power-on */

void aga_video_overlay(int row, uint32_t v) { if ((unsigned)row < OVL_ROWS) ovl_val[row] = v; }
void aga_video_overlay_allow(int on)
{
    ovl_allowed = on ? 1 : 0;
    if (!ovl_allowed) ovl_on = 0;
}
void aga_video_overlay_enable(int on)
{
    ovl_on = (ovl_allowed && on) ? 1 : 0;
}

/* bit 0..6 = segmenti a,b,c,d,e,f,g */
static const uint8_t seg7[16] = {
    0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07,
    0x7F, 0x6F, 0x77, 0x7C, 0x39, 0x5E, 0x79, 0x71,
};

#define DW 10          /* širina digit cella  */
#define DH 18          /* visina digit cella */
#define DT 2           /* debljina segmenta */

static void ovl_fill(uint32_t *dst, int x, int y, int w, int h, uint32_t col)
{
    if (x < 0 || y < 0 || x + w > AGA_OUT_W || y + h > AGA_OUT_H) return;
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++)
            dst[(y + j) * AGA_OUT_W + (x + i)] = col;      /* native, kao coreovi pikseli */
}

static void ovl_digit(uint32_t *dst, int x, int y, int d, uint32_t col)
{
    int s = seg7[d & 15], half = (DH - 3 * DT) / 2;
    if (s & 0x01) ovl_fill(dst, x + DT,      y,                     DW - 2 * DT, DT,   col); /* a */
    if (s & 0x02) ovl_fill(dst, x + DW - DT, y + DT,                DT,          half, col); /* b */
    if (s & 0x04) ovl_fill(dst, x + DW - DT, y + 2 * DT + half,     DT,          half, col); /* c */
    if (s & 0x08) ovl_fill(dst, x + DT,      y + 2 * DT + 2 * half, DW - 2 * DT, DT,   col); /* d */
    if (s & 0x10) ovl_fill(dst, x,           y + 2 * DT + half,     DT,          half, col); /* e */
    if (s & 0x20) ovl_fill(dst, x,           y + DT,                DT,          half, col); /* f */
    if (s & 0x40) ovl_fill(dst, x + DT,      y + DT + half,         DW - 2 * DT, DT,   col); /* g */
}

static void ovl_draw(uint32_t *dst)
{
    const int x0 = 8, y0 = 8, pitch = DH + 6;
    ovl_fill(dst, x0 - 4, y0 - 4, 8 * (DW + 2) + 8, OVL_ROWS * pitch + 8, 0xFF000000u);
    for (int r = 0; r < OVL_ROWS; r++) {
        uint32_t v = ovl_val[r];
        /* red 0 je najvažniji, pa nek se istakne */
        uint32_t col = 0xFF000000u | (r == 0 ? 0x00FF6060u : 0x0000FF00u);
        for (int d = 0; d < 8; d++)
            ovl_digit(dst, x0 + d * (DW + 2), y0 + r * pitch, (v >> ((7 - d) * 4)) & 0xF, col);
    }
}

/* ---- the Position screen ------------------------------------------------------
 * agaboot POSITION (Chipset menu - RTG Image - Position...) moves the picture
 * over this. RGB2RTG opens a native screen for it because there the Amiga's
 * own output is what HDMI shows; here the desktop's native screens never
 * reach HDMI, so the kernel draws the pattern into the frame itself, right
 * where a standard PAL screen lands (DIWSTRT $2C81: 640 x 256 from column
 * 114, line 18), and shows it through the current size, look and position.
 * The rest of the frame - overscan a game may use - is dark blue, so its
 * edges show too. Grid, border, corner marks and centre as on RGB2RTG's
 * screen; the two offsets, right and down, in the overlay's digits. agaboot
 * keeps the window that takes the keys and mouse; on the desktop nobody can
 * see it anyway. Never while the sandbox is up: a game or the system-wide
 * desktop owns the plane then, and a move shows on the live picture. */
#define CAL_X0  114
#define CAL_Y0  18
#define CAL_W   640
#define CAL_H   256
static volatile int calib_on;

static void cal_hline(uint32_t *d, int x0, int x1, int y, uint32_t c) { ovl_fill(d, x0, y, x1 - x0 + 1, 1, c); }
static void cal_vline(uint32_t *d, int x, int y0, int y1, uint32_t c) { ovl_fill(d, x, y0, 1, y1 - y0 + 1, c); }

/* sign i do tri znamenke, desno poravnato u četiri cella */
static void cal_number(uint32_t *d, int x, int y, int v, uint32_t col)
{
    int a = v < 0 ? -v : v, half = (DH - 3 * DT) / 2;
    if (a > 999) a = 999;
    if (v) {
        ovl_fill(d, x + DT, y + DT + half, DW - 2 * DT, DT, col);                   /* minus: segment g */
        if (v > 0) ovl_fill(d, x + DW / 2 - DT / 2, y + DT + half / 2, DT, half + DT, col);   /* plus: i jedna uspravna */
    }
    for (int i = 3; i >= 1; i--) {
        ovl_digit(d, x + i * (DW + 2), y, a % 10, col);
        a /= 10;
        if (!a) break;
    }
}

static void calib_pattern(uint32_t *d)
{
    const uint32_t outside = 0xFF101830u, black = 0xFF000000u, grid = 0xFF404050u,
                   white = 0xFFFFFFFFu, orange = 0xFFFF9900u;
    for (int i = 0; i < AGA_OUT_W * AGA_OUT_H; i++) d[i] = outside;
    ovl_fill(d, CAL_X0, CAL_Y0, CAL_W, CAL_H, black);
    for (int x = 32; x < CAL_W; x += 32) cal_vline(d, CAL_X0 + x, CAL_Y0, CAL_Y0 + CAL_H - 1, grid);
    for (int y = 32; y < CAL_H; y += 32) cal_hline(d, CAL_X0, CAL_X0 + CAL_W - 1, CAL_Y0 + y, grid);
    for (int k = 0; k < 2; k++) {                  /* border standardnog područja, dva piksela */
        cal_hline(d, CAL_X0 + k, CAL_X0 + CAL_W - 1 - k, CAL_Y0 + k, white);
        cal_hline(d, CAL_X0 + k, CAL_X0 + CAL_W - 1 - k, CAL_Y0 + CAL_H - 1 - k, white);
        cal_vline(d, CAL_X0 + k, CAL_Y0 + k, CAL_Y0 + CAL_H - 1 - k, white);
        cal_vline(d, CAL_X0 + CAL_W - 1 - k, CAL_Y0 + k, CAL_Y0 + CAL_H - 1 - k, white);
    }
    for (int k = 0; k < 4; k++) {                  /* kutne oznake, osam piksela unutra */
        int cx = CAL_X0 + ((k & 1) ? CAL_W - 9 : 8), cy = CAL_Y0 + ((k & 2) ? CAL_H - 9 : 8);
        int hx = (k & 1) ? cx - 40 : cx, vy = (k & 2) ? cy - 20 : cy;
        cal_hline(d, hx, hx + 40, cy, orange);
        cal_vline(d, cx, vy, vy + 20, orange);
    }
    cal_hline(d, CAL_X0 + 300, CAL_X0 + 340, CAL_Y0 + CAL_H / 2, orange);          /* centar */
    cal_vline(d, CAL_X0 + 320, CAL_Y0 + CAL_H / 2 - 20, CAL_Y0 + CAL_H / 2 + 20, orange);
}

static void calib_draw(uint32_t *d)
{
    const uint32_t black = 0xFF000000u, white = 0xFFFFFFFFu, orange = 0xFFFF9900u;
    calib_pattern(d);
    /* offseti, kako ih agaboot kaže: strelica desno i njezin broj, strelica
       dolje i njezin broj, na crnom da ih grid ne presijeca */
    int y = CAL_Y0 + 80, x = CAL_X0 + 320 - 80, mid = y + DH / 2;
    ovl_fill(d, x - 8, y - 6, 176, DH + 12, black);
    cal_hline(d, x, x + 12, mid, white);
    for (int k = 1; k <= 4; k++) { ovl_fill(d, x + 12 - k, mid - k, 1, 1, white); ovl_fill(d, x + 12 - k, mid + k, 1, 1, white); }
    cal_number(d, x + 18, y, pos_x, orange);
    x += 18 + 4 * (DW + 2) + 16;
    cal_vline(d, x + 6, y + 2, y + DH - 3, white);
    for (int k = 1; k <= 4; k++) { ovl_fill(d, x + 6 - k, y + DH - 3 - k, 1, 1, white); ovl_fill(d, x + 6 + k, y + DH - 3 - k, 1, 1, white); }
    cal_number(d, x + 16, y, pos_y, orange);
}

/* Copy the last game frame to SNAP_OFF while the pages still hold it: for a
   woven one - both pages one frame of 572 rows - its own field. 64-bit
   volatile copies, aligned: the pages are uncached. */
static void snap_take(void)
{
    if (!last_ok) return;
    last_ok = 0;
    uint64_t t0 = cnt_now();
    volatile uint64_t *d = (volatile uint64_t *)(fb_va + SNAP_OFF);
    for (int y = 0; y < AGA_OUT_H; y++) {
        uintptr_t row = last_woven ? (uintptr_t)(2 * y + last_row) * AGA_OUT_W * 4
                                   : (uintptr_t)last_page * FB_BYTES + (uintptr_t)y * AGA_OUT_W * 4;
        const volatile uint64_t *s = (const volatile uint64_t *)(fb_va + row);
        for (int i = 0; i < AGA_OUT_W / 2; i++) *d++ = s[i];
    }
    snap_ok = 1;
    snap_ntsc = last_ntsc;
    uint64_t f;
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
    uint64_t us = ((cnt_now() - t0) * 1000000u) / (f ? f : 1);
    snap_us = us > 0xFFFF ? 0xFFFF : (uint32_t)us;
    crop_state();
}

/* ---- crop screen --------------------------------------------------------------
 * agabootov Crop... (RTG Image, Size Custom): slika zadnje igre - ili, kad
 * se nijedan standard nije rezao od kad je Pi startao, pattern Position
 * screena - odrezana na rubove koji se postavljaju, kako će je igra
 * pokazati. Broj svakog ruba sjedi uz njega; onaj koji tipke pomiču je
 * narančast, s trakom duž sebe. $5880 + E3(s) ga digne (aga_crop.h) ili
 * označi drugi rub, $5930 ga završi kako završava Position. Samo desktop,
 * kao Position: sa sandboxom gore agaboot reže live sliku umjesto toga. */
static int crop_std, crop_edge;

/* AGA_D_CROP, za agaboot: bit 0 kernel reže Custom rubove, bit 1 crop
   screen pokazuje sliku zadnje igre, bit 2 frame koji se reže je NTSC, bit 3
   postoji slika zadnje igre za pokazati, bit 4 ona je NTSC; bitovi 16-31
   mikrosekunde koje je kopija zadnje slike uzela */
static void crop_state(void)
{
    int have = snap_ok || last_ok, hn = last_ok ? last_ntsc : snap_ntsc;
    aga_diag_set(AGA_D_CROP, 1u | ((crop_on && snap_ok && snap_ntsc == crop_std) ? 2u : 0u) | (frame_ntsc ? 4u : 0u)
                             | (have ? 8u : 0u) | ((have && hn) ? 16u : 0u) | (snap_us << 16));
}

/* do tri znamenke, desno poravnato, na crnom */
static void crop_number(uint32_t *d, int x, int y, int v, uint32_t col)
{
    ovl_fill(d, x - 4, y - 4, 3 * (DW + 2) + 6, DH + 8, 0xFF000000u);
    for (int i = 2; i >= 0; i--) {
        ovl_digit(d, x + i * (DW + 2), y, v % 10, col);
        v /= 10;
        if (!v) break;
    }
}

static void crop_marks(uint32_t *d)
{
    const uint32_t white = 0xFFFFFFFFu, orange = 0xFFFF9900u;
    int x = (int)crop_x, y = (int)crop_y, w = (int)crop_w, h = (int)crop_h, nw = 3 * (DW + 2) - 2;
    int rows = frame_ntsc ? 237 : AGA_OUT_H;
    int v[4]  = { x, y, AGA_OUT_W - x - w, rows - y - h };
    int nx[4] = { x + 10, x + (w - nw) / 2, x + w - 10 - nw, x + (w - nw) / 2 };
    int ny[4] = { y + (h - DH) / 2, y + 10, y + (h - DH) / 2, y + h - 10 - DH };
    switch (crop_edge) {                         /* traka, unutar ruba */
    case CUT_L: ovl_fill(d, x, y, 4, h, orange); break;
    case CUT_T: ovl_fill(d, x, y, w, 2, orange); break;
    case CUT_R: ovl_fill(d, x + w - 4, y, 4, h, orange); break;
    default:    ovl_fill(d, x, y + h - 2, w, 2, orange); break;
    }
    for (int e = 0; e < 4; e++) crop_number(d, nx[e], ny[e], v[e], e == crop_edge ? orange : white);
}

static void crop_show(void)
{
    int p = fb_next_page(fb_page);
    uint32_t *d = (uint32_t *)(fb_va + (uintptr_t)p * FB_BYTES);
    if (snap_ok && snap_ntsc == crop_std) {
        volatile uint64_t *o = (volatile uint64_t *)d;
        const volatile uint64_t *s = (const volatile uint64_t *)(fb_va + SNAP_OFF);
        for (uint32_t i = 0; i < FB_BYTES / 8; i++) o[i] = s[i];
    } else {
        calib_pattern(d);
    }
    frame_woven = 0;                    /* jedan page, standarda koji se reže */
    frame_row = 0;
    frame_ntsc = crop_std;
    apply_crop();
    crop_marks(d);
    show(fb_phys + (uintptr_t)p * FB_BYTES);
    fb_page = p;
}

void aga_video_crop_screen(int slot)
{
    if (!video_ok || aga_sandbox_active) return;
    snap_take();
    calib_on = 0;
    crop_std = (slot >> 2) & 1;
    crop_edge = slot & 3;
    crop_on = 1;
    crop_show();
}

static void calib_show(void)
{
    int p = fb_next_page(fb_page);
    uint32_t *d = (uint32_t *)(fb_va + (uintptr_t)p * FB_BYTES);
    calib_draw(d);
    show(fb_phys + (uintptr_t)p * FB_BYTES);
    fb_page = p;
}

/* $5931 on, $5930 off. From the abort handler on core 0, like every control
   word; with the sandbox down core 3 does not present, so the pages and
   lists are mine to use here. */
void aga_video_calibrate(int on)
{
    if (!video_ok) return;
    if (!on) {
        if (!calib_on && !crop_on) return;
        int was_crop = crop_on;
        calib_on = 0;
        crop_on = 0;
        if (!aga_sandbox_active) hide();
        if (was_crop) apply_crop();     /* the size's own geometry again */
        return;
    }
    if (aga_sandbox_active) return;
    snap_take();                        /* the last game's picture, before the pattern covers it */
    if (crop_on) { crop_on = 0; apply_crop(); }
    calib_on = 1;
    /* the pattern is one PAL page: whatever the last game left the frame
       state at - woven, NTSC - the Position screen gets framed as PAL */
    if (frame_woven || frame_ntsc) aga_video_set_frame(0, 0, 0);
    calib_show();
}

static void calib_refresh(void)
{
    if (!video_ok || aga_sandbox_active) return;
    if (calib_on) calib_show();
    else if (crop_on) crop_show();
}

/* ---- HDMI sync (1.114, agaboot RTG Image) ----------------------------------------
 * The HDMI frame follows the emulated one (bm_lockstep.h): at each frame shown,
 * the HVS's line says where in the HDMI frame it was presented, and the
 * vertical front porch of the PixelValve that times HDMI - VERTB's top half -
 * is made a line or two longer to hold that place. RGB2RTG's rules for the
 * writes (its rgb_follow.c): the mode's own porch to 16 lines more, never
 * less; one line at a time; only while the HVS is well inside the picture,
 * since a porch changed while the PixelValve is in it could send its line
 * counter past the end and the display lose sync; the mode's own porch kept
 * from the first look, and the PixelValve looked at again once a second -
 * a new mode (another active height) is learned afresh, and a PixelValve
 * not enabled or not showing the HVS's height is never written. HDMI0's on
 * the Pi 4 (PixelValve 2), the only one on the Pi 3. Off by default -
 * $5891 on, $5890 off - and the mode's own porch comes back when it is
 * switched off and when the sandbox is left. */
#define PV_BASE      (hvs_gen == 4 ? 0xF2807000UL : 0xF220A000UL)
#define PV_V_CONTROL 0x04
#define PV_VERTA     0x14
#define PV_VERTB     0x18
static volatile int hsync_on = 0;   /* v1.81: a choice again (bm_follow_on 2). v1.24: off again (v1.13-1.23 on): every change of the HDMI timing made
                                      monitors such as a Dell P190S go black for a moment - opening the
                                      menu, Auto size, a slow Pi. Off, PAL 49.92 Hz on 50 Hz HDMI shows a
                                      frame twice every 12.5 s instead: a tiny hitch, never black */
static uint32_t frame_len; /* last emulated frame's actual colour-clock length */
static int pv_state;                    /* 0 not looked at, 1 good, -1 not to be written */
static int pv_have;                     /* vfp0/vactive0 are the mode's own */
static uint32_t pv_vfp0, pv_vactive0;
static int pv_k;                        /* porch lines over the mode's own, in force */
static uint64_t pv_look;                /* the next look at the PixelValve */
static struct lockstep hs = { .prev = -1, .ph16 = -1 };
static int pv_want = -1;                /* v1.81: porch lines to be written when the display is at a good line; -1 nothing */
static int pv_vtotal;                   /* the lines of the mode's own frame */
static uint32_t pv_changes;

static uint64_t cnt_freq(void) { uint64_t f; __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f)); return f ? f : 1; }

static int pv_check(void)
{
    uint32_t vc = reg_rd(PV_BASE + PV_V_CONTROL), va = reg_rd(PV_BASE + PV_VERTA), vb = reg_rd(PV_BASE + PV_VERTB);
    if (!pv_have || (vb & 0xffff) != pv_vactive0) {        /* prvi pogled, ili novi mode */
        pv_vfp0 = vb >> 16;
        pv_vactive0 = vb & 0xffff;
        pv_have = 1;
        pv_k = 0; pv_want = -1;
        ls_reset(&hs);
    }
    int32_t dh = (int32_t)disp_h - (int32_t)pv_vactive0;
    uint32_t vtotal = pv_vactive0 + (vb >> 16) + (va >> 16) + (va & 0xffff);
    pv_vtotal = (int)vtotal - pv_k;             /* VERTB is read with the lines added */
    aga_diag_set(AGA_D_HDMI_SYNC_PV, pv_vfp0 << 16 | pv_vactive0);
    return (vc & 1) && pv_vfp0 >= 1 && pv_vfp0 < 64 && dh >= -2 && dh <= 2 && vtotal > pv_vactive0;
}

static void hsync_report(int phase)
{
    aga_diag_set(AGA_D_HDMI_SYNC, (uint32_t)(hsync_on ? 1 : 0) | (uint32_t)(pv_state == 1 ? 2 : pv_state < 0 ? 4 : 0)
                                  | (uint32_t)(hs.reach + 1) << 4 | (uint32_t)pv_k << 8 | (uint32_t)(phase & 0xffff) << 16);
    aga_diag_set(AGA_D_HDMI_SYNC_NEED, (uint32_t)hs.need16);
    aga_diag_set(AGA_D_HDMI_SYNC_SLIPS, hs.slips);
}

/* v1.81: the wanted number of lines is written while the display is well inside
   its picture, a sixteenth from either end. Asked for right after a picture was
   shown (as up to v1.23) it never was when pictures came late in the frame:
   720p and 576p stayed out of step. Core 3 comes by every few lines. */
void aga_video_lockstep_poll(void)
{
    int k = pv_want;
    if (k < 0 || pv_state != 1) return;
    uint32_t line = reg_rd(REG_DISPSTAT1) & 0xfff, edge = pv_vactive0 / 16u;
    static uint32_t seen; static int again;              /* again: one line was written in this frame, more are to come */
    if (line < seen) again = 0;                          /* the next frame has begun */
    seen = line;
    if (again || line < edge || line + edge > pv_vactive0) return;
    if (k < pv_k - 1) k = pv_k - 1;
    if (k > pv_k + 1) k = pv_k + 1;
    reg_wr(PV_BASE + PV_VERTB, (pv_vfp0 + (uint32_t)k) << 16 | pv_vactive0);
    pv_k = k; again = 1;
    pv_changes++; ls_done(&hs);
    if (k == pv_want) pv_want = -1;
}

/* opet modeov vlastiti porch (isključeno, sandbox napušten) */
static void hsync_restore(void)
{
    pv_want = pv_have && pv_state == 1 && pv_k ? 0 : -1;     /* v1.81: line by line, without waiting */
    ls_pause(&hs);
    hsync_report(-1);
}

/* A stable, in-range sync porch may stay in place during desktop
   handoff: the next 50.2Hz game avoids six display timing writes.
   Out-of-reach or remeasuring modes go back to the original porch. */
static void hsync_park(void)
{
    if (hsync_on && pv_have && pv_state == 1 && hs.reach == 1) {
        ls_pause(&hs);
        hsync_report(-1);
        return;
    }
    hsync_restore();
}

/* v1.75: smooth scrolling - the Amiga follows the display (bm_follow.h). This
   side looks where each picture lands; aga_glue.c turns the answer into the
   colour clock and the CIAs' E clock. The HDMI timing is only read. */
volatile int bm_follow_on;
static struct follow fo = { .prev = -1 };
int32_t aga_video_follow_ppm(void) { return bm_follow_on == 1 ? fo.ppm : 0; }

void aga_video_set_frame_len(uint32_t cck, uint32_t cck_hz)
{
    frame_len = cck;
    if (bm_follow_on == 1) follow_len(&fo, cck, cck_hz);
}

volatile int aga_skip_active;   /* aga_glue.c: pictures are being left out */

/* svaki prikazani frame (core 3, nakon show) */
static void follow_frame(void)
{
    static int was_on;
    static uint32_t shown, said_slips;
    static int said_lost;
    if (bm_follow_on != was_on) {
        was_on = bm_follow_on;
        follow_reset(&fo);
        shown = said_slips = 0; said_lost = 0;
        /* v1.81: HDMI lockstep; switched off, the mode's own porch comes back below */
        hsync_on = was_on == 2; pv_look = 0; ls_reset(&hs);
        if (!hsync_on) hsync_restore();
        kprintf("[BM-VIDEO] smooth scrolling: %s\n", was_on == 2 ? "HDMI lockstep" : was_on ? "on" : "off");
        return;                                 /* the picture's length comes with the next one */
    }
    if (was_on != 1) return;
    if (hsync_on || osd_open || aga_skip_active) { follow_hold(&fo); return; }
    uint32_t line = reg_rd(REG_DISPSTAT1) & 0xfff;
    follow_step(&fo, line + 2 < disp_h ? (int)line : -1, (int)disp_h);
    int lost = fo.lost || !fo.hz;
    if (lost != said_lost) {
        said_lost = lost;
        if (lost) kprintf("[BM-VIDEO] smooth scrolling: this picture does not run at the display's rate - not followed\n");
    }
    if (++shown % 3000 == 500 && !lost) {       /* once settled, then once a minute */
        kprintf("[BM-VIDEO] smooth scrolling: Amiga clock %s%d ppm, picture in display line %d of %d, %d repeated or missed\n",
                fo.ppm < 0 ? "-" : "+", fo.ppm < 0 ? -fo.ppm : fo.ppm, (int)line, (int)disp_h, (int)(fo.slips - said_slips));
        said_slips = fo.slips;
    }
}

static void hsync_frame(void)
{
    follow_frame();
    if (!hsync_on) return;
    /* v1.25: the HDMI timing never moves while the pictures come unevenly -
       the menu open (the Amiga stands, or the menu costs time) or the Pi
       leaving pictures out. Their phase jumps made the controller pull the
       porch frame after frame, and a Dell P190S on a Pi 3 blanked at every
       change (2026-12-10). Held as it is; measuring starts afresh after. */
    if (osd_open || aga_skip_active) { ls_pause(&hs); hsync_report(-1); return; }
    uint64_t now = cnt_now();
    if (!pv_state || now >= pv_look) {
        pv_state = pv_check() ? 1 : -1;
        pv_look = now + cnt_freq();
    }
    if (pv_state != 1) { hsync_report(-1); return; }
    uint32_t line = reg_rd(REG_DISPSTAT1) & 0xfff;
    int phase = line + 2 < pv_vactive0 ? (int)line : -1;
    ls_len(&hs, frame_len, pv_vtotal);
    int want = ls_step(&hs, phase, (int)pv_vactive0, pv_vtotal, pv_k);
    if (pv_want < 0 && want != pv_k) pv_want = want;      /* else one is still on its way */
    static uint32_t shown, said_slips, said_changes;
    if (++shown % 3000 == 500) {                 /* v1.81: once settled, then once a minute */
        if (hs.reach < 0) kprintf("[BM-VIDEO] HDMI lockstep: this picture is out of HDMI's reach - not followed\n");
        else kprintf("[BM-VIDEO] HDMI lockstep: %d lines more a frame, picture in display line %d of %d, %u repeated or missed, %u changes of the timing\n",
                     pv_k, (int)line, (int)disp_h, (unsigned)(hs.slips - said_slips), (unsigned)(pv_changes - said_changes));
        said_slips = hs.slips; said_changes = pv_changes;
    }
    hsync_report(phase);
}

int aga_video_lockstep_state(void) { return pv_state < 0 ? -1 : hs.reach; }    /* 1 in step, 0 finding out, -1 not possible with this picture */

/* $5891 on / $5890 off (agaboot RTG Image, HDMI sync) - core 0, trap */
void aga_video_hdmi_sync(int on)
{
    if (!video_ok) return;
#ifdef AGA_PI5
    on = 0;                             /* the HDMI timing: stage 4, docs/PI500.md */
#endif
    hsync_on = on ? 1 : 0;
    if (!on) hsync_restore();
    else hsync_report(-1);
}

/* Read the live plane and the kernels back against what was written: a
   word that differs is logged (the first eight a boot) with what it holds
   now. Every 50th frame, core 3, from aga_video_present. It found nothing
   changed when the Pi 3's picture went dark with lines (2026-10-10) - the
   kernel itself had been computed wrong, a GCC miscompile of the A53
   tuning (see Emu68's CMakeLists). Sneaky shit, that was. It stays as
   the cheap guard it is. */
static void hvs_check(void)
{
    static int logged;
    static uint32_t looks, bad_total;
    static char line[96];
    if (!cur_list || cur_black || cur_is_windowed || bl_block != cur_list) return;
    looks++;
    uint32_t bad = 0;
    for (uint32_t i = 0; i <= bl_n && i < BL_MAX + 1; i++) {
        uint32_t w, want;
        if (i == 0) { w = bl_block; want = bl_ctl; }
        else if (i - 1 < BL_MAX && bl_mine[i - 1]) { w = bl_block + i; want = bl_want[i - 1]; }
        else continue;
        uint32_t v = dl_rd(w);
        if (v == want) continue;
        bad++;
        if (logged < 8) {
            int n = 0;
            for (const char *s = "[AGA] HVS check: word "; *s; ) line[n++] = *s++;
            hex_put(line + n, w, 3); n += 3;
            for (const char *s = " wrote "; *s; ) line[n++] = *s++;
            hex_put(line + n, want, 8); n += 8;
            for (const char *s = " now "; *s; ) line[n++] = *s++;
            hex_put(line + n, v, 8); n += 8;
            line[n] = 0;
            aga_diag_log(line);
            logged++;
        }
    }
    for (int i = 0; i < KERNEL_WORDS; i++) {
        uint32_t kh = dl_rd(KERNEL_WORD + i), kv = dl_rd(KERNEL_WORD + KERNEL_WORDS + i);
        for (int k = 0; k < 2; k++) {
            uint32_t v = k ? kv : kh, want = k ? cur_kernel_v[i] : cur_kernel_h[i];
            if (v == want) continue;
            bad++;
            if (logged < 8) {
                int n = 0;
                for (const char *s = k ? "[AGA] HVS check: kernel V " : "[AGA] HVS check: kernel H "; *s; ) line[n++] = *s++;
                hex_put(line + n, (uint32_t)i, 2); n += 2;
                for (const char *s = " wrote "; *s; ) line[n++] = *s++;
                hex_put(line + n, want, 8); n += 8;
                for (const char *s = " now "; *s; ) line[n++] = *s++;
                hex_put(line + n, v, 8); n += 8;
                line[n] = 0;
                aga_diag_log(line);
                logged++;
            }
        }
    }
    bad_total += bad;
}

void aga_video_request_rtg_return(void)
{
#if defined(FRF_VIRTUAL_AGA) && defined(FRF_RTG_HANDOFF)
    __atomic_store_n(&frf_rtg_return_requested,1u,__ATOMIC_RELEASE);
#endif
}

/* ---- Pi4000 RTG: the built-in uaegfx.card (tools/bmhd/rtg.c) -----------
   Picasso96 draws into the card memory; the card driver writes what is to be
   seen onto the bmhd page (struct bmhd_rtg). Here, once a display frame on
   core 3, that memory becomes the only plane on HDMI - aspect kept, centred,
   the menu plane over it. Same two lists and the same tear-free rule as the
   Amiga picture (show_frame_nl): never write the list the HVS still scans. */
#include "bm_hd.h"
#define FMT_RGB565   4
#define FMT_RGB555   2
#define ORDER_XRGB   2
#ifdef AGA_PI5
#define P5_RTG8_FRESH(a, n) arm_dcache_invalidate((uintptr_t)(a), (n))
#include "pi500_rtg8.h"
#define RTG8_BUF_OFF   0xB00000u
#define RTG8_BUF_BYTES 0x900000u                    /* 1920 x 1200 in 32 bit */
#endif
static int rtg_shown;                /* the last list built was the RTG screen */
static uint32_t rtg_said;            /* what the log last heard, to say it once */

static int rtg_format(uint32_t f, uint32_t *ctl, uint32_t *bpp)
{
    switch (f) {
    case 6:  *ctl = CTL_FORMAT(FMT_RGBA8888) | CTL_PIXEL_ORDER(hvs_gen == 4 ? ORDER_VC4_ARGB_BYTES : ORDER_BGRA);
             *bpp = 4; return 1;   /* A8R8G8B8: bytes A,R,G,B - as the AGA frame, so its order on either HVS */
    /* v1.33: the other 32-bit layouts too, should Picasso96 pick one of them
       (WinUAE's uaegfx uses B8G8R8A8, and settings made there carry it).
       On the VI, BGRA (1) shows bytes A,R,G,B; the other three orders are
       that one with R/B and/or the alpha end swapped. The VC4 names them the
       other way round in R/B (see ORDER_VC4_ARGB_BYTES): order ^ 1. */
    case 7:  *ctl = CTL_FORMAT(FMT_RGBA8888) | CTL_PIXEL_ORDER(hvs_gen == 4 ? 1 : 0); *bpp = 4; return 1;   /* A8B8G8R8 */
    case 8:  *ctl = CTL_FORMAT(FMT_RGBA8888) | CTL_PIXEL_ORDER(hvs_gen == 4 ? 2 : 3); *bpp = 4; return 1;   /* R8G8B8A8 */
    case 9:  *ctl = CTL_FORMAT(FMT_RGBA8888) | CTL_PIXEL_ORDER(hvs_gen == 4 ? 3 : ORDER_ARGB); *bpp = 4; return 1;  /* B8G8R8A8 */
    case 4:  *ctl = CTL_FORMAT(FMT_RGB565) | CTL_PIXEL_ORDER(ORDER_XRGB); *bpp = 2; return 1;            /* R5G6B5PC */
    case 5:  *ctl = CTL_FORMAT(FMT_RGB555) | CTL_PIXEL_ORDER(ORDER_XRGB); *bpp = 2; return 1;            /* R5G5B5PC */
#ifdef AGA_PI5     /* this HVS' palette words: open, docs/PI500.md - shown as format 6, made by rtg_present */
    case 1:  *ctl = CTL_FORMAT(FMT_RGBA8888) | CTL_PIXEL_ORDER(ORDER_BGRA); *bpp = 1; return 1;
#else
    case 1:  *ctl = CTL_FORMAT(13) | CTL_PIXEL_ORDER(3); *bpp = 1; return 1;     /* CLUT: palette, order 3 = 8 bpp */
#endif
    default: return 0;
    }
}

static void rtg_log(const char *what, uint32_t a, uint32_t b, uint32_t c)
{
    char t[120], *q = t;
    while (*what && q < t + 80) *q++ = *what++;
    uint32_t v[3] = { a, b, c };
    for (int k = 0; k < 3; k++) {
        *q++ = ' ';
        char d[11]; int n = 0; uint32_t x = v[k];
        do { d[n++] = (char)('0' + x % 10u); x /= 10u; } while (x && n < 10);
        while (n) *q++ = d[--n];
    }
    *q = 0;
    aga_diag_log(t);
}

/* ---- v1.21: uaegfx.card's hardware sprite as its own plane ------------------
   Picasso96 draws the pointer into the card memory itself without it (and
   puts the background back on every move). With BIF_HARDWARESPRITE the 68k
   only says image, colours and place (bmhd_cursor); here it becomes ARGB in
   one of two buffers - whole display pixels per sprite pixel, the nearest
   to the RTG screen's own scale - and a unity plane over the screen, under
   the menu. Clipped at the display's edges (a unity plane never starts
   left of or above it). Redrawn only when image, colours, scale or clip
   change; a move alone is the plane's position. */
#define CUR_BUF_OFF    0xA00000u
#define CUR_BUF_BYTES  0x40000u                     /* 256 x 256 ARGB */
_Static_assert(OSD_BUF_OFF + 2u * OSD_BUF_BYTES <= CUR_BUF_OFF, "the pointer buffers would overlap the menu's");
_Static_assert(CUR_BUF_OFF + 2u * CUR_BUF_BYTES <= AGA_HDMI_AUDIO_OFF, "the pointer buffers would reach the HDMI sound ring");
#ifdef AGA_PI5
_Static_assert(CUR_BUF_OFF + 2u * CUR_BUF_BYTES <= RTG8_BUF_OFF, "the 8-bit RTG buffers would overlap the pointer's");
_Static_assert(RTG8_BUF_OFF + 2u * RTG8_BUF_BYTES <= AGA_HDMI_AUDIO_OFF, "the 8-bit RTG buffers would reach the HDMI sound ring");
#endif
static int cur_pl_on, cur_pl_buf;
static uint32_t cur_pl_x, cur_pl_y, cur_pl_w, cur_pl_h, cur_pl_pitch, cur_key;

static void cur_update(uint32_t w, uint32_t h, uint32_t dx, uint32_t dy, uint32_t dw, uint32_t dh)
{
    volatile struct bmhd_rtg *r = bm_hd_rtg();
    if (!r) { cur_pl_on = 0; return; }
    volatile struct bmhd_shared *pg = (volatile struct bmhd_shared *)((uintptr_t)r - __builtin_offsetof(struct bmhd_shared, rtg));
    volatile struct bmhd_cursor *c = &pg->cursor;
    uint32_t cw0 = c->w, ch0 = c->h, seq = c->seq;
    if (!c->on || !cw0 || !ch0 || cw0 > BMHD_CUR_MAX || ch0 > BMHD_CUR_MAX || !w || !h) { cur_pl_on = 0; return; }
    uint32_t kx = (dw + w / 2u) / w, ky = (dh + h / 2u) / h;
    if (kx < 1) kx = 1;
    if (ky < 1) ky = 1;
    if (kx > 4) kx = 4;
    if (ky > 4) ky = 4;
    int32_t px = (int32_t)dx + (int32_t)((int64_t)c->x * (int64_t)dw / (int64_t)w);
    int32_t py = (int32_t)dy + (int32_t)((int64_t)c->y * (int64_t)dh / (int64_t)h);
    int32_t vw = (int32_t)(cw0 * kx), vh = (int32_t)(ch0 * ky), sx0 = 0, sy0 = 0;
    if (px < 0) { sx0 = -px; vw -= sx0; px = 0; }
    if (py < 0) { sy0 = -py; vh -= sy0; py = 0; }
    if (px + vw > (int32_t)disp_w) vw = (int32_t)disp_w - px;
    if (py + vh > (int32_t)disp_h) vh = (int32_t)disp_h - py;
    if (vw <= 0 || vh <= 0) { cur_pl_on = 0; return; }
    uint32_t key = seq * 2654435761u ^ (kx << 28) ^ (ky << 24) ^ ((uint32_t)sx0 << 16) ^ ((uint32_t)sy0 << 8)
                   ^ ((uint32_t)vw << 20) ^ ((uint32_t)vh << 4) ^ cw0 ^ (ch0 << 12);
    if (cur_pl_on && key == cur_key) { cur_pl_x = (uint32_t)px; cur_pl_y = (uint32_t)py; return; }
    uint32_t pitch = ((uint32_t)vw + 3u) & ~3u;
    if (pitch * (uint32_t)vh * 4u > CUR_BUF_BYTES) { cur_pl_on = 0; return; }
    int b = cur_pl_on ? 1 - cur_pl_buf : cur_pl_buf;            /* never the one on HDMI */
    volatile uint32_t *d = (volatile uint32_t *)(fb_va + CUR_BUF_OFF + (uintptr_t)b * CUR_BUF_BYTES);
    uint32_t col[4] = { 0, 0xff000000u | (c->col[1] & 0xffffffu), 0xff000000u | (c->col[2] & 0xffffffu),
                        0xff000000u | (c->col[3] & 0xffffffu) };
    for (int32_t y = 0; y < vh; y++) {
        const volatile uint8_t *row = c->img + (uint32_t)((y + sy0) / (int32_t)ky) * BMHD_CUR_MAX;
        volatile uint32_t *q = d + (uint32_t)y * pitch;
        for (int32_t x = 0; x < (int32_t)pitch; x++)
            q[x] = x < vw ? col[row[(x + sx0) / (int32_t)kx] & 3u] : 0u;
    }
    __asm__ volatile("dsb sy" ::: "memory");
    cur_pl_buf = b; cur_pl_on = 1; cur_key = key;
    cur_pl_x = (uint32_t)px; cur_pl_y = (uint32_t)py;
    cur_pl_w = (uint32_t)vw; cur_pl_h = (uint32_t)vh; cur_pl_pitch = pitch;
}

/* as osd_plane: unity, alpha per pixel */
static uint32_t cur_plane(uint32_t o)
{
#ifdef AGA_PI5
    return p5_overlay(o, P5_POINTER, cur_pl_x, cur_pl_y, cur_pl_w, cur_pl_h,
                      fb_phys + CUR_BUF_OFF + (uintptr_t)cur_pl_buf * CUR_BUF_BYTES, cur_pl_pitch * 4u);
#endif
    uint32_t start = o++;
    if (hvs_gen == 4) {
        dl_wr(o++, VC4_POS0(cur_pl_x, cur_pl_y));
        /* alpha from the pixels (mode 0, pipeline) - VC4_POS2's mode 2 left the
           clear ones black (Pi 3, v1.21-1.23) */
        dl_wr(o++, (cur_pl_w & 0xfffu) | ((cur_pl_h & 0xfffu) << 16));
    } else {
        dl_wr(o++, POS0_X(cur_pl_x) | POS0_Y(cur_pl_y));
        dl_wr(o++, POS2_ALPHA(0xfff));
        dl_wr(o++, POS2_H(cur_pl_h) | POS2_W(cur_pl_w));
    }
    dl_wr(o++, 0xdeadbeefUL);
    dl_wr(o++, 0xc0000000UL | (uint32_t)(fb_phys + CUR_BUF_OFF + (uintptr_t)cur_pl_buf * CUR_BUF_BYTES));
    dl_wr(o++, 0xdeadbeefUL);
    dl_wr(o++, cur_pl_pitch * 4u);
    dl_wr(start, CTL_VALID | CTL_WORDS(o - start) | CTL_ALPHA_EXPAND | CTL_RGB_EXPAND
                 | CTL_FORMAT(FMT_RGBA8888)
                 | (hvs_gen == 4 ? CTL_PIXEL_ORDER(ORDER_VC4_ARGB_BYTES) | VC4_CTL_UNITY
                                 : CTL_PIXEL_ORDER(ORDER_BGRA) | CTL_UNITY_VC6));
    return o;
}

static void rtg_build(uint32_t block, uint32_t phys, uint32_t w, uint32_t h, uint32_t bpr, uint32_t ctlf)
{
    /* as big as fits, square pixels ON THE GLASS: a panel whose shape is not
       the signal's (a 5:4 or 4:3 monitor fed 16:9 and stretching it) has
       non-square signal pixels - EDID's cm (phys_w/phys_h), as fit() does */
    uint64_t aw = (uint64_t)w, ah = (uint64_t)h;      /* wanted width:height in signal pixels */
    if (phys_w && phys_h) { aw *= (uint64_t)disp_w * phys_h; ah *= (uint64_t)disp_h * phys_w; }
    uint32_t dw = disp_w, dh = (uint32_t)(ah * disp_w / aw);
    if (dh > disp_h) { dh = disp_h; dw = (uint32_t)(aw * disp_h / ah); }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    uint32_t dx = (disp_w - dw) / 2u, dy = (disp_h - dh) / 2u;
    uint32_t sx = (uint32_t)((0x10000ull * w) / dw), sy = (uint32_t)((0x10000ull * h) / dh);
#ifdef AGA_PI5
    struct p5_plane p = { P5_PICTURE, ctlf | P5_OPAQUE, dx, dy, dw, dh, w, h, bpr, phys, sx, sy };
    uint32_t o = p5_plane(block, &p);
#else
    uint32_t o = block + 1;
    if (hvs_gen == 4) {
        dl_wr(o++, VC4_POS0(dx, dy));
        dl_wr(o++, VC4_POS1(dw, dh));
        dl_wr(o++, (w & 0xfff) | ((h & 0xfff) << 16) | (1UL << 30));   /* POS2: alpha FIXED - P96 leaves A at 0 */
    } else {   /* v0.90: the Pi 4's HVS (as build_list) */
        dl_wr(o++, POS0_X(dx) | POS0_Y(dy));
        dl_wr(o++, POS2_ALPHA_FIXED | POS2_ALPHA(0xfff));                /* alpha FIXED - P96 leaves A at 0 */
        dl_wr(o++, POS1_H(dh) | POS1_W(dw));
        dl_wr(o++, POS2_H(h) | POS2_W(w));
    }
    dl_wr(o++, 0xdeadbeefUL);                                       /* POS3 ctx (HVS) */
    dl_wr(o++, 0xc0000000UL | phys);                                /* PTR0 */
    dl_wr(o++, 0xdeadbeefUL);                                       /* PTRCTX0 (HVS) */
    dl_wr(o++, bpr);                                                /* pitch */
    if ((ctlf & 0x1f) == 13) dl_wr(o++, 0xc0000000UL | (RTG_PAL_WORD << 2));   /* 8 bit: where the palette is */
    dl_wr(o++, 0);                                                  /* LBM base */
    dl_wr(o++, (sx << 8) | PPF_SCALER | PPF_PHASE);                 /* PPF0 */
    dl_wr(o++, (sy << 8) | PPF_SCALER | PPF_PHASE);                 /* PPF1 */
    dl_wr(o++, 0);                                                  /* scratch (HVS) */
    dl_wr(o++, KERNEL_WORD);
    dl_wr(o++, KERNEL_WORD + KERNEL_WORDS);
    dl_wr(o++, KERNEL_WORD);
    dl_wr(o++, KERNEL_WORD + KERNEL_WORDS);
    dl_wr(block, CTL_VALID | CTL_WORDS(o - block) | CTL_ALPHA_EXPAND | CTL_RGB_EXPAND | ctlf);
#endif
    cur_update(w, h, dx, dy, dw, dh);
    if (cur_pl_on) o = cur_plane(o);                                /* v1.21: the mouse pointer */
    if (osd_pl_on) o = osd_plane(o);                                /* the menu, on top */
    dl_wr(o++, LIST_END);
    hvs_rebuilds++;
}

/* Pi4000 screenshot (bm_shot.c, core 2): what is on HDMI as RGB, 3 bytes a
   pixel, allocated here, freed by the caller. RTG: Picasso96's screen as it
   is; AGA: the shown part of the last frame, each line twice (a woven
   interlaced frame already has both fields). */
void aga_osd_toast(const char *a, const char *b) { toast(a, b); }
void bm_upd_say_restart(void)                 /* v1.94: a change of version the power had interrupted is finished */
{
    if (osd_en()) toast(bm_lang_tr("Update finished"), bm_lang_tr("Please restart the Pi"));
    else toast("Update fertig", "Bitte den Pi neu starten");
}
/* v1.39, core 2: a screenshot asks for a frame without menu and messages.
   prepare: from now on nothing is painted in; ready: 1 once three frames
   have gone by like that (an interlaced frame needs both fields, and the
   chipset first takes the menu's rectangle back), or after 0.3 s when the
   Amiga shows no pictures; release: as before. */
static uint32_t shot_n0;
static uint64_t shot_t0;
void aga_shot_prepare(void)
{
    shot_n0 = osd_render_n;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(shot_t0));
    __atomic_store_n(&osd_shot_hold, 1, __ATOMIC_RELEASE);
}
int aga_shot_ready(void)
{
    uint64_t t, f;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return osd_render_n - shot_n0 >= 3u || t - shot_t0 > f * 3u / 10u;
}
void aga_shot_release(void) { __atomic_store_n(&osd_shot_hold, 0, __ATOMIC_RELEASE); }
/* one line of Picasso96's screen as RGB (3 bytes a pixel) */
static void shot_rtg_line(volatile struct bmhd_rtg *r, uint32_t y, uint8_t *q)
{
    uint32_t w = r->width, bpr = r->bpr, fmt = r->format;
    const uint8_t *p = (const uint8_t *)(uintptr_t)r->addr + y * bpr;
    volatile struct bmhd_shared *pg = (volatile struct bmhd_shared *)((uintptr_t)r - __builtin_offsetof(struct bmhd_shared, rtg));
    for (uint32_t x = 0; x < w; x++, q += 3) {
        uint32_t R, G, B;
        if (fmt == 6) { R = p[4 * x + 1]; G = p[4 * x + 2]; B = p[4 * x + 3]; }
        else if (fmt == 9) { B = p[4 * x]; G = p[4 * x + 1]; R = p[4 * x + 2]; }      /* v1.73: B,G,R,A */
        else if (fmt == 4 || fmt == 5) {
            uint32_t v = p[2 * x] | ((uint32_t)p[2 * x + 1] << 8);
            if (fmt == 4) { R = (v >> 11) << 3; G = ((v >> 5) & 63) << 2; B = (v & 31) << 3; }
            else          { R = ((v >> 10) & 31) << 3; G = ((v >> 5) & 31) << 3; B = (v & 31) << 3; }
        } else { uint32_t c = pg->clut[p[x]]; R = (c >> 16) & 255; G = (c >> 8) & 255; B = c & 255; }
        q[0] = (uint8_t)R; q[1] = (uint8_t)G; q[2] = (uint8_t)B;
    }
}
/* one line of the Amiga's own screen as RGB, from the last whole frame; the
   part of it and its size are those of aga_shot_grab (shot_*) */
static int shot_rtg, shot_w, shot_h, shot_cx, shot_cy;
static void shot_aga_line(int y, uint8_t *q)
{
    const uint32_t *row = last_woven
        ? (const uint32_t *)(fb_va + (uintptr_t)(2 * shot_cy + y) * AGA_OUT_W * 4)
        : (const uint32_t *)(fb_va + (uintptr_t)last_page * FB_BYTES + (uintptr_t)(shot_cy + y / 2) * AGA_OUT_W * 4);
    for (int x = 0; x < shot_w; x++, q += 3) {
        uint32_t v = row[shot_cx + x];               /* 0xAARRGGBB as the core writes it */
        q[0] = (uint8_t)(v >> 16); q[1] = (uint8_t)(v >> 8); q[2] = (uint8_t)v;
    }
}
/* v1.45 (issue #16): an RTG screen too big to copy whole (1920x1080 = 6 MB:
   the kernel's memory had no room for it next to the PNG) is read line by
   line while the PNG is written, and so is the Amiga's own screen when there
   is no room for its 1.3 MB. 1 = a line came, 0 = no RTG screen now */
int aga_shot_line(int y, uint8_t *q)
{
    if (!shot_rtg) {
        if (y < 0 || y >= shot_h) return 0;
        shot_aga_line(y, q);
        return 1;
    }
    volatile struct bmhd_rtg *r = bm_hd_rtg();
    if (!r || !rtg_shown || y < 0 || (uint32_t)y >= r->height) return 0;
    shot_rtg_line(r, (uint32_t)y, q);
    return 1;
}
int aga_shot_grab(uint8_t **out, int *ow, int *oh)
{
    extern void *tlsf;
    extern void *tlsf_malloc(void *, size_t);
    if (rtg_shown) {
        volatile struct bmhd_rtg *r = bm_hd_rtg();
        if (!r) return -1;
        uint32_t w = r->width, h = r->height;
        if (!w || !h || w > 4096 || h > 4096) return -1;
        *ow = (int)w; *oh = (int)h;
        shot_rtg = 1;
        uint8_t *d = tlsf_malloc(tlsf, w * h * 3u);
        if (!d) { *out = 0; return 1; }           /* too big: line by line (aga_shot_line) */
        for (uint32_t y = 0; y < h; y++) shot_rtg_line(r, y, d + y * w * 3u);
        *out = d;
        return 0;
    }
    if (!video_ok) return -1;
    int w = (int)crop_w, h = (int)crop_h;
    int cx = (int)crop_x, cy = (int)crop_y;
    if (w <= 0 || h <= 0 || cx + w > AGA_OUT_W || cy + h > AGA_OUT_H) { cx = cy = 0; w = AGA_OUT_W; h = AGA_OUT_H; }
    shot_rtg = 0; shot_w = w; shot_h = 2 * h; shot_cx = cx; shot_cy = cy;
    *ow = w; *oh = shot_h;
    uint8_t *d = tlsf_malloc(tlsf, (size_t)w * (size_t)shot_h * 3u);
    *out = d;
    if (!d) return 1;                             /* no room: line by line */
    for (int y = 0; y < shot_h; y++) shot_aga_line(y, d + (size_t)y * (size_t)w * 3u);
    return 0;
}

/* core 3, aga_video_present: 1 = the RTG screen is on HDMI this frame */
static int rtg_present(void)
{
    if (!disp_w || !disp_h) return 0;          /* v0.90: Pi 4 / 400 too */
    volatile struct bmhd_rtg *r = bm_hd_rtg();
    if (!r || r->magic != BMHD_RTG_MAGIC) return 0;
    if (r->disp_w != disp_w || r->disp_h != disp_h) { r->disp_w = disp_w; r->disp_h = disp_h; }
    uint32_t on = r->on, w = r->width, h = r->height, bpr = r->bpr, addr = r->addr, fmt = r->format;
    uint32_t ctlf = 0, bpp = 0;
    int fmt_ok = rtg_format(fmt, &ctlf, &bpp);
    int ok = on && fmt_ok && w >= 16 && h >= 16 && w <= 4095 && h <= 4095 && bpr >= w * bpp &&
             addr >= r->vram && (uint64_t)addr + (uint64_t)(h - 1) * bpr + (uint64_t)w * bpp <= (uint64_t)r->vram + r->vram_size;
#ifdef AGA_PI5
    if (fmt == 1) {
        extern uintptr_t vid_base;
        extern uint32_t vid_memory;
        if (!p5_rtg8_fits(w, h, RTG8_BUF_BYTES) || !p5_rtg8_inside(w, h, bpr, addr, vid_base, (uint64_t)vid_memory << 20)) ok = 0;
    }
#endif
    uint32_t say = ok ? (w << 16) ^ (h << 4) ^ fmt ^ 0x80000000u : (on ? 2u + (fmt_ok ? 0u : 4u) : 1u);
    if (say != rtg_said) {
        rtg_said = say;
        if (ok) {
            rtg_log("[RTG] uaegfx: Bild auf HDMI, Breite Hoehe Format", w, h, fmt);
            rtg_log("[RTG] HDMI-Signal Breite Hoehe, Bildschirm cm (Breite*1000+Hoehe, 0 = quadratische Pixel)",
                    disp_w, disp_h, phys_w * 1000u + phys_h);
        }
        else if (!on) { if (rtg_shown) rtg_log("[RTG] uaegfx: aus, Amiga-Bild zurueck", 0, 0, 0); }
        else if (!fmt_ok) rtg_log("[RTG] uaegfx: Format nicht unterstuetzt (Format, Breite, Hoehe)", fmt, w, h);
        else rtg_log("[RTG] uaegfx: Werte unbrauchbar (Breite, Hoehe, Bytes je Zeile)", w, h, bpr);
    }
    if (!ok) { rtg_shown = 0; return 0; }
    if (osd_open && !osd_plane_ok()) { rtg_shown = 0; return 0; }   /* the menu lives in the Amiga picture */
    while (__atomic_exchange_n(&show_lock, 1u, __ATOMIC_ACQUIRE)) __asm__ volatile("yield");
    {
        extern void frf_boot_splash_done(void);
        frf_boot_splash_done();
    }
    if (!dl_borrowed) dl_borrow();
#ifndef AGA_PI5
    if (fmt == 1) {   /* 8 bit: the 256 colours into the dlist RAM when they changed */
        static uint32_t pal_seq = ~0u, pal_at;
        volatile struct bmhd_shared *pg = (volatile struct bmhd_shared *)((uintptr_t)r - __builtin_offsetof(struct bmhd_shared, rtg));
        uint32_t sq = r->clut_seq;
        if (sq != pal_seq || pal_at != RTG_PAL_WORD) {
            for (uint32_t i = 0; i < 256; i++) dl_wr(RTG_PAL_WORD + i, 0xff000000u | (pg->clut[i] & 0xffffffu));
            pal_seq = sq; pal_at = RTG_PAL_WORD;
        }
    }
#endif
    uint32_t live = reg_rd(REG_DISPLIST1);
    if (live != LIST_A && live != LIST_B) saved_list = live;
    /* the last list asked for not latched yet: keep it a frame longer */
    if (!(cur_list && live == cur_list && reg_rd(REG_DISPLACT1) != cur_list)) {
        osd_plane_update();
        uint32_t block = (cur_list == LIST_A) ? LIST_B : LIST_A;
#ifdef AGA_PI5
        if (fmt == 1) {   /* into the buffer the last list does not show; its list is latched by now */
            static uint32_t buf;
            volatile struct bmhd_shared *pg = (volatile struct bmhd_shared *)((uintptr_t)r - __builtin_offsetof(struct bmhd_shared, rtg));
            buf ^= 1u;
            uint32_t off = RTG8_BUF_OFF + buf * RTG8_BUF_BYTES;
            static struct p5_rtg8_buf done[2];
            static uint32_t frames, lines, us, worst, told;
            uint32_t pal[256];
            uint64_t t0, t1, hz;
            __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(t0));
            p5_rtg8_palette(pal, pg->clut, &r->clut_seq);
            /* read through the kernel's cached 1:1 map (start.c): see pi500_rtg8.h */
            lines += p5_rtg8_convert(&done[buf], fb_va + off, (const uint8_t *)(0xffffff9000000000ull + addr), w, h, bpr, pal);
            __asm__ volatile("dsb sy; isb; mrs %0, cntvct_el0" : "=r"(t1) :: "memory");
            __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
            uint32_t took = (uint32_t)((t1 - t0) * 1000000u / hz);
            us += took;
            if (took > worst) worst = took;
            if (++frames == 500u) {
                if (told < 5u) { told++; rtg_log("[RTG] 8 bit, 500 frames: us a frame, worst, lines a frame", us / frames, worst, lines / frames); }
                frames = lines = us = worst = 0;
            }
            addr = (uint32_t)(fb_phys + off);
            bpr = p5_rtg8_pitch(w);
        }
#endif
        rtg_build(block, addr, w, h, bpr, ctlf);
        reg_wr(REG_DISPLIST1, block);
        cur_list = block;
        cur_black = 0;
    }
    __atomic_store_n(&show_lock, 0u, __ATOMIC_RELEASE);
    { static int said; if (!said) { said = 1; extern void bm_time(const char *); bm_time("Amiga: first Picasso96 screen"); } }
    rtg_shown = 1;
    r->frames++;
    return 1;
}

void aga_video_present(const uint32_t *frame, int native_active, uint32_t vbr, uint64_t copper, int display_lines, int had_data, int x0, int x1, int y0, int y1)
{
    {   /* splash progress bar until the first Amiga picture */
        extern void frf_boot_progress_tick(void);
        frf_boot_progress_tick();
    }
    (void)vbr;(void)copper;(void)display_lines;(void)had_data;
    (void)x0;(void)x1;(void)y0;(void)y1;
    /* Native output state is not the sandbox state in standalone mode. */
    __atomic_store_n(&frf_osd_native_video_active,0u,__ATOMIC_RELEASE);
    if (!video_ok) return;
    {   /* v1.64 (issue #44): with the first frame, whatever it shows. It waited
           for the first picture of the Amiga's own chipset - on an Amiga that
           starts straight into a Picasso96 screen there is none, so F11 showed
           the defaults again, and its next Save wrote them over the saved ones */
        extern int bm_first_start_busy(void);
        if (!bm_first_start_busy()) osd_disp_apply_once();
    }
    __atomic_store_n(&osd_amiga_shown, 1, __ATOMIC_RELEASE);
    { uint64_t t; __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(t)); __atomic_store_n(&last_present_t, t, __ATOMIC_RELEASE); }
    {   /* Pi4000 log: frames and the longest gap between two, per second */
        extern volatile uint32_t bm_iv_frame_gap_us, bm_iv_frames;
        static uint64_t last;
        uint64_t t, f; __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(t)); __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
        if (last) { uint32_t us = (uint32_t)((t - last) * 1000000u / f); if (us > bm_iv_frame_gap_us) bm_iv_frame_gap_us = us; }
        last = t;
        __atomic_add_fetch(&bm_iv_frames, 1u, __ATOMIC_RELAXED);
    }
    if (__atomic_exchange_n(&frf_guest_pal_request,0u,__ATOMIC_ACQ_REL)) {
#if defined(FRF_VIRTUAL_AGA) && defined(FRF_RTG_HANDOFF)
        frf_rtg_handoff_guest_pal_reset(&frf_rtg_display);
        frf_desktop=(frf_desktop_return){0};
        frf_claim=(frf_native_claim){0};
        __atomic_store_n(&frf_rtg_return_requested,0u,__ATOMIC_RELEASE);
#else
        frf_force_pal_no_handoff=1;
#endif
        aga_video_set_frame(0,0,0); /* native non-interlaced PAL */
        ls_pause(&hs);
        aga_diag_log("[RTG] guest reset: forced native PAL, old P96 ownership revoked");
        {   volatile struct bmhd_rtg *r = bm_hd_rtg();   /* Pi4000: uaegfx.card starts over too */
            if (r) r->on = 0; }
    }
    if (rtg_present()) return;   /* Pi4000: a Picasso96 screen is up */
#if defined(FRF_VIRTUAL_AGA) && defined(FRF_RTG_HANDOFF)
    /* P96 VideoCore.card writes DISPLIST1 independently on the 68k.
       On a standalone Amiga our AGA core runs persistently; without this
       ownership check show_frame() can overwrite P96's list every 20 ms.
       Nothing is inferred from missing hardware and no RTG driver is patched.
       Check a *valid* external HVS list only; don't misread blank/floating
       display memory as ownership. */
    if (!osd_open)   /* Pi4000: a menu is up - the Amiga picture with the menu, never someone else's list */
    {
        uint32_t live = reg_rd(REG_DISPLIST1);
        int external = live != 0 && live != LIST_A && live != LIST_B &&
                       live != frf_rtg_display.boot_list &&
                       live < DL_RAM_WORDS - 0x70u && list_len(live) > 0;
        unsigned was=frf_rtg_display.rtg_owns;
        int own=cur_list!=0 && (live==LIST_A || live==LIST_B);
        int desktop=external && !own;
        int pal_gate=frf_rtg_handoff_pal_gate(&frf_rtg_display,native_active,external,live,cur_list!=0);
        int picture=0,claim=native_active,rtg=0;
        int release=__atomic_exchange_n(&frf_rtg_return_requested,0u,__ATOMIC_ACQ_REL);
        /* Never resurrect a firmware boot list as a desktop. */
        int saved_desktop=saved_list && saved_list!=frf_rtg_display.boot_list &&
            saved_list!=LIST_A && saved_list!=LIST_B &&
            saved_list<DL_RAM_WORDS-0x70u && list_len(saved_list)>0;
        if(!pal_gate) {
            if((desktop||was) && !own && native_active && had_data) {
                if(frame_woven){y0*=2;y1=y1*2+1;}
                picture=frf_visible_picture(frame,AGA_OUT_W,
                    frame_woven?2*AGA_OUT_H:AGA_OUT_H,x0,x1,y0,y1);
            }
            claim=frf_native_claim_step(&frf_claim,&frf_desktop,desktop||was,
                own,native_active,display_lines,had_data,vbr,copper,picture);
            rtg=frf_rtg_handoff_step(&frf_rtg_display,live,LIST_A,LIST_B,claim,external,cur_list!=0);
            int context_native=native_active;
            if(desktop && !frf_desktop.known && !had_data)context_native=0;
            if(frf_desktop.release_latch && !own)context_native=claim;
            int restored=frf_desktop_return_step(&frf_desktop,desktop,own,
                context_native,vbr,copper,release && (desktop||saved_desktop));
            if(restored && (desktop||saved_desktop)) {
                if(cur_list)aga_video_hide();
                frf_rtg_display.rtg_owns=1;
                frf_rtg_display.saw_native_off=!claim;
                frf_rtg_display.prev_native=!!claim;
                frf_claim.useful_run=0;
                return;
            }
        }
        {   /* Pi4000: every change of who owns HDMI, for amiga/log.txt */
            static int p_ext=-1,p_own=-1,p_rtg=-1,p_claim=-1,p_nat=-1; static uint32_t p_live;
            if(external!=p_ext||own!=p_own||rtg!=p_rtg||claim!=p_claim||native_active!=p_nat||(external&&live!=p_live)){
                char b[120],*q=b; const char *t="[RTG] live=";
                while(*t)*q++=*t++;
                for(int i=12;i>=0;i-=4)*q++="0123456789abcdef"[(live>>i)&15];
                const char *f[]={" ext"," own"," desk"," rtg"," claim"," native"," pal"," was"};
                int v[]={external,own,desktop,rtg,claim,native_active,pal_gate,(int)was};
                for(int i=0;i<8;i++){ t=f[i]; while(*t)*q++=*t++; *q++='='; *q++=(char)('0'+(v[i]?1:0)); }
                t=" lines="; while(*t)*q++=*t++;
                for(int i=12;i>=0;i-=4)*q++="0123456789abcdef"[((uint32_t)display_lines>>i)&15];
                *q=0; aga_diag_log(b);
                p_ext=external;p_own=own;p_rtg=rtg;p_claim=claim;p_nat=native_active;p_live=live;
            }
        }
        if(rtg) {
            if(!was && external)saved_list=live;
            if(cur_list)hide();
            return;
        }
        if(was)aga_diag_log("[RTG] native AGA display became active; HDMI reclaimed");
        /* Preserve existing PAL reset path before bitplanes become active. */
        if(!pal_gate)native_active=frf_native_present(claim,own,rtg,
            aga_program_mode && aga_program_rtg_yield);

    }
#endif
    calib_on = 0;      /* the sandbox has the pages now: a Position screen left up is over */
    if (crop_on) { crop_on = 0; apply_crop(); }   /* ...and a crop screen */
    /* No native display. Normally hide the plane and let the RTG desktop
       show through - and that is what the "grey screen" was all along:
       not my output at all, but P96's screen sitting blank after WHDLoad
       took the machine off AmigaOS. Which also means the overlay never
       drew, because the code returned here first.

       Sandbox up, that is the case worth looking at, so show a
       black plane with the numbers on it instead. Outside the sandbox
       nothing changes, desktop untouched. */
    /* BM-Amiga: while a menu is open the Amiga picture is always shown, so
       the menu drawn into it is always visible. */
    if (osd_open) native_active = 1;
    if (!native_active) {
#if defined(FRF_VIRTUAL_AGA) && defined(FRF_RTG_HANDOFF)
        if (frf_rtg_display.force_pal_until_rtg) {
#else
        if (frf_force_pal_no_handoff) {
#endif
            /* Before Kickstart programs its first bitplanes, keep an opaque
             * PAL-native HVS plane up. Hiding here would reveal the old RTG
             * list, exactly the wrong behavior during warm reset. */
            /* v1.34: the plane is the Amiga's finished frame - what a real
               Amiga shows then, its background colour. It used to be a
               page filled black here, and that page was one the chipset
               was drawing its (dark grey) lines into at the same time:
               black and grey took turns, the "black start screen" of
               OS 3.9 flickered until the Workbench came (measured: the
               Amiga's picture was steady - no LACE, one copper list, one
               colour - and the video showed two brightnesses in bands). */
            int p = frame == (const uint32_t *)(fb_va + 2 * FB_BYTES) ? 2
                  : frame == (const uint32_t *)(fb_va + FB_BYTES) ? 1 : 0;
            show_frame(fb_phys+(uintptr_t)p*FB_BYTES,0);
            fb_page=p;
            __atomic_store_n(&frf_osd_native_video_active,1u,__ATOMIC_RELEASE);
            return;
        }
        snap_take();        /* the frame before this one is still in its page, until the next is drawn */
        ls_pause(&hs);      /* HDMI sync: the next frame shown starts a new run of phases */
        follow_hold(&fo);
        /* Default: hide. My display list REPLACES the HVS list, so while
           the plane is up the RTG desktop is not drawn at all - which hid
           WHDLoad's own splash menu and nobody could click Start. The idle
           overlay is opt-in (agaboot OVERLAY ON, $5F01) for when a game
           hangs without ever drawing. */
#ifdef FRF_VIRTUAL_AGA
        if (!(ovl_on && aga_overlay_idle)) { hide(); return; }
#else
        if (!(ovl_on && aga_sandbox_active && aga_overlay_idle)) { hide(); return; }
#endif
        if (frame_woven) aga_video_set_frame(0, 0, frame_ntsc);   /* the digits go on one page */
        /* TRANSPARENT, not black. The plane runs alpha mode FIXED_NONZERO
           (POS2_ALPHA_FIXED), so a pixel with a zero alpha byte is not drawn
           at all and the RTG desktop shows through; the overlay box stays
           opaque and readable. A black plane hid a WHDLoad requester behind
           the digits and cost a power-cut to find. */
        int p = fb_next_page(fb_page);
        uint32_t *d = (uint32_t *)(fb_va + (uintptr_t)p * FB_BYTES);
        for (int i = 0; i < AGA_OUT_W * AGA_OUT_H; i++) d[i] = 0;
        ovl_draw(d);
        show(fb_phys + (uintptr_t)p * FB_BYTES);
        fb_page = p;
        return;
    }

    __atomic_store_n(&frf_osd_native_video_active,1u,__ATOMIC_RELEASE);
    frf_force_pal_no_handoff=0; /* fallback when optional RTG handshake is off */
    /* Core rendered this frame straight into one of my three pages (see
       aga_set_framebuffers3): no copy, and the pages are uncached, so no
       flush either. Used to be 900 KB read, 900 KB written, 900 KB of cache
       cleaned per frame - 1.2 ms on a Pi 4, and on a Pi 3 the working set
       the game's chip RAM traffic evicted. */
    int page = frame == (const uint32_t *)(fb_va + 2 * FB_BYTES) ? 2
             : frame == (const uint32_t *)(fb_va + FB_BYTES) ? 1 : 0;
    uint32_t *dst = (uint32_t *)(fb_va + (uintptr_t)page * FB_BYTES);
    /* the RGB port's picture: the frame, or for a woven one - both pages as
       one, from the first - its own field, every other row */
    const uint32_t *rgb = dst;
    int rgb_pitch = AGA_OUT_W;
    if (frame_woven) {
        page = 0;
        dst = (uint32_t *)fb_va;
        rgb = (const uint32_t *)(fb_va + (uintptr_t)frame_row * AGA_OUT_W * 4);
        rgb_pitch = 2 * AGA_OUT_W;
    }
    /* slika crop screena, dok je ništa ne prekriva (snap_take) */
    last_page = page;
    last_woven = frame_woven;
    last_row = frame_row;
    last_ntsc = frame_ntsc ? 1 : 0;
    last_ok = 1;
    crop_state();
    /* FRF RUN/P96 bridge: P96 owns HDMI temporarily, but the virtual AGA
       chipset and physical HAM6 stream continue without a sandbox teardown. */
    if (aga_program_mode && aga_program_rtg_yield) {
        hide();
        fb_page = page;
        aga_rgbout_frame(rgb, rgb_pitch, frame_woven ? -1 : page);
        return;
    }
    if (aga_rgbout_hdmi_off()) {
        /* igra samo na RGB portu: frame ipak ide coreu 1 */
        show_black();
        fb_page = page;
        aga_rgbout_frame(rgb, rgb_pitch, frame_woven ? -1 : page);
        return;
    }
    show_dropped = 0;
    show_frame(fb_phys + (uintptr_t)page * FB_BYTES, (ovl_on && !frame_woven) || osd_enabled());
    if (show_dropped && !frame_woven) {
        /* v1.56: not shown - the next frame goes into this page again */
        extern void aga_glue_keep_page(void);
        aga_glue_keep_page();
    }
    fb_page = page;
    {
        static uint32_t check_n;
        if (++check_n % 50 == 0) hvs_check();
    }
    hsync_frame();
    aga_rgbout_frame(rgb, rgb_pitch, frame_woven ? -1 : page);   /* i na RGB port kao HAM6, kad ga igra ima uključenog (core 1) */
}

/* ---- mode switch: reboot the Pi, optionally with the firmware's one-shot
   tryboot flag so tryboot.txt (the AGA config) is used next boot only ------- */
#ifdef PISTORM_CLASSIC
/* Classic protocol keeps its reset inline in the housekeeper and exports no
   pi_reset(), so copy the watchdog sequence it uses (ps_classic_protocol.c,
   PIN_RESET branch). */
#define PM_RSTC         ((volatile unsigned int *)(0xf2000000 + 0x0010001c))
#define PM_RSTS         ((volatile unsigned int *)(0xf2000000 + 0x00100020))
#define PM_WDOG         ((volatile unsigned int *)(0xf2000000 + 0x00100024))
#define PM_WDOG_MAGIC   0x5a000000
#define PM_RSTC_FULLRST 0x00000020
static void pi_reset(void)
{
    unsigned int r = LE32(*PM_RSTS);
    r &= ~0xfffffaaau;                       /* boot s particije 0 */
    *PM_RSTS = LE32(PM_WDOG_MAGIC | r);
    *PM_WDOG = LE32(PM_WDOG_MAGIC | 10);
    *PM_RSTC = LE32(PM_WDOG_MAGIC | PM_RSTC_FULLRST);
    for (;;) { }
}
#else
extern void pi_reset(void);
#endif

void aga_reboot(int tryboot)
{
    aga_diag_inc(AGA_D_REBOOTS);
    {   extern void bm_adf_flush_all(void) __attribute__((weak));   /* Pi4000: written floppies first */
        if (bm_adf_flush_all) bm_adf_flush_all(); }
    {   extern void bm_wlan_sign_off(void) __attribute__((weak));   /* Pi4000: the access point is told */
        if (bm_wlan_sign_off) bm_wlan_sign_off(); }
    {   extern void bm_usb_last_sync(void) __attribute__((weak));   /* v2.05: hard disks on the USB stick */
        if (bm_usb_last_sync) bm_usb_last_sync(); }
#ifdef FRF_VIRTUAL_AGA
    /* Standalone has no physical reset-line housekeeper to save the previous
       session. Save it explicitly before the Pi watchdog reset. */
    aga_diag_log("[AGA] standalone host reboot: preserving previous session");
    aga_diag_persist();
#endif
    if (tryboot) {
        int c = 1;
        req[c++] = 0;
        req[c++] = LE32(0x38064); req[c++] = LE32(4); req[c++] = 0;   /* SET_REBOOT_FLAGS */
        req[c++] = LE32(1);                                           /* bit 0 = tryboot */
        req[c++] = 0;
        req[0] = LE32(c << 2);
        mbox_call();
        kprintf("[AGA] tryboot flag set, rebooting into AGA mode\n");
    } else {
        kprintf("[AGA] rebooting into ECS mode\n");
    }
    pi_reset();
}

uint32_t bm_osd_draw_us(void) { return osd_draw_us; }

/* core 2, every round: the menu (and a toast) while the Amiga presents no
   pictures - before its first one on a black page, later (paused, hung) on
   its last page when the menu has its own plane. 50 times a second. */
void aga_osd_early_service(void)
{
    static uint64_t next;
    static int cleared, drew;
    if (!video_ok) return;
    uint64_t t, f;
    __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(t)); __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
    if (t < next) return;
    next = t + f / 50u;
    int want = __atomic_load_n(&osd_open, __ATOMIC_ACQUIRE) || toast_on();
    int shown = __atomic_load_n(&osd_amiga_shown, __ATOMIC_ACQUIRE);
    uint64_t ls = __atomic_load_n(&last_present_t, __ATOMIC_ACQUIRE);
    int stale = !shown || !ls || t - ls > f / 10u;            /* core 3 offered no frame for 0.1 s */
    if (!stale) { drew = 0; return; }
    if (!want && !drew) return;                               /* nothing to show or to take away */
    if (shown && !osd_plane_ok()) return;                     /* would draw into the Amiga's page */
    if (__atomic_exchange_n(&show_lock, 1u, __ATOMIC_ACQUIRE)) return;   /* core 3 is presenting */
    if (!shown) {
        if (!cleared || !osd_plane_ok()) {                    /* the menu is drawn into it */
            volatile uint64_t *q = (volatile uint64_t *)(fb_va + 2u * FB_BYTES);
            for (uint32_t i = 0; i < FB_BYTES / 8u; i++) q[i] = 0;
        }
        cleared = 1;
        show_frame_nl(fb_phys + 2u * FB_BYTES, 1);
    } else if (last_phys) show_frame_nl(last_phys, 0);
    drew = want;
    __atomic_store_n(&show_lock, 0u, __ATOMIC_RELEASE);
}

/* Pi4000: the keyboard counts only once the Amiga is ready - Kickstart has
   built its system (bmhd.device registered its drives) and its first picture
   is out - and half a second more. If it never gets there (a hang), after
   20 s anyway, so the menu can still help. Ctrl+Shift+F11 (Pi restart) is
   always there: core 1 handles it. */
int aga_kbd_allowed(void)
{
    static volatile int ok;
    static uint64_t ready_t;
    if (ok) return 1;
    extern int bm_hd_kick_ready(void);
    extern volatile uint64_t bm_m68k_start_tick;
    uint64_t t, f;
    __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(t)); __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
    uint64_t st = __atomic_load_n(&bm_m68k_start_tick, __ATOMIC_ACQUIRE);
    if (!st) return 0;
    if (!ready_t && __atomic_load_n(&osd_amiga_shown, __ATOMIC_ACQUIRE) && bm_hd_kick_ready()) {
        ready_t = t;
        kprintf("[PI4000] Amiga bereit - Tastatur in 0,5 s frei\n");
    }
    if ((ready_t && t - ready_t >= f / 2u) || t - st >= 20u * f) {
        if (!ready_t) kprintf("[PI4000] Amiga nach 20 s nicht bereit - Tastatur trotzdem frei\n");
        ok = 1;
        extern void bm_log_ev(int, int, int, uint32_t);
        bm_log_ev(8, 0, ready_t ? 1 : 0, 0);
    }
    return ok;
}
