/* bm_log.c — Pi4000: keyboard timing log on the card (amiga/sys/log.txt).
 *
 * Diagnosis for "the menu sticks / keys get lost". Every core drops small
 * binary events into a lock-free ring (bm_log_ev); core 2 turns them into
 * text once a second, adds that second's worst timings, and every 5 s
 * rewrites amiga/sys/log.txt with everything since boot. Switched on and off in
 * F11 -> System -> Log (v1.94), at once and for every start from then on. Never
 * touched there, an empty amiga/sys/log.txt made on the card switches it on, as
 * before - for a Pi that shows no picture. Switched off, a file that is there
 * stays as it is.
 *
 * Times are ms since boot, with three decimals.
 */
#define BM_TCPSTAT_TYPES
#include "bm_tcpstat.h"
#include <stdint.h>
#include <string.h>
#include <support.h>
#include <tlsf.h>
#include "bm_fat.h"
#include "bm_version.h"
#include "aga_glue.h"
#define BMHD_LOG_UNITS 17  /* bm_hd.c: BMHD_UNITS + the USB stick */

/* 1 while WLAN is being tested (v1.28): amiga/sys/log.txt is written on
   every start without making the file first. 0 for the release. */
#ifndef BM_LOG_AUTO
#define BM_LOG_AUTO 0
#endif

#define EV_N     4096u               /* power of two */
#define TXT_CAP  (1024u * 1024u)     /* the file holds at most this much (v0.53: per-second core figures) */

struct ev { uint32_t seq; uint32_t t; uint8_t type, code; uint16_t aux; uint32_t val; };
static struct ev ring[EV_N];
static volatile uint32_t ev_wr;      /* next free slot (fetch_add) */
static uint32_t ev_rd;               /* core 2 only */
static volatile uint32_t ev_lost;

/* per-second worst values, set by the cores, taken (and reset) by core 2 */
volatile uint32_t bm_iv_usb_loop_us, bm_iv_vcia_gap_us, bm_iv_frame_gap_us, bm_iv_frames, bm_iv_mouse_reports;
volatile uint32_t bm_iv_skipped_total, bm_iv_behind_max_us, bm_iv_behind_end_us;   /* Pi4000: chipset core, frame skip */
volatile uint32_t bm_iv_aud[31];   /* Pi4000: sound counters (aga_audio_logcounts) */
volatile uint32_t bm_iv_busy_us, bm_iv_cyc_us, bm_iv_lock_us, bm_iv_perf[8], bm_iv_cpu_acc, bm_iv_busy_max_us;   /* Pi4000: chipset core work per frame, core counters */

static inline uint64_t cnt(void) { uint64_t t; __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(t)); return t; }
static inline uint64_t frq(void) { uint64_t f; __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f)); return f; }
static uint64_t t0;

static uint32_t now_us(void)
{
    uint64_t t = cnt();
    if (!t0) t0 = t;                 /* first event: close to boot */
    return (uint32_t)((t - t0) * 1000000u / frq());
}

/* type: 1 USB key change, 2 menu/Amiga took the code, 3 menu repeat step,
         4 keyboard report, 5 menu opened/closed */
/* 1 only while the log runs: otherwise nothing is collected, nothing is made,
   nothing is written */
static volatile int log_on;
/* v1.94: F11 -> System -> Log (bm_cfg.c, bm-amiga.ini log=): 1 on, 0 off,
   -1 never touched - the file on the card decides */
volatile int bm_log_want = -1;
int bm_osd_log(void) { int w = bm_log_want; return w >= 0 ? w : log_on; }
void bm_log_ev(int type, int code, int aux, uint32_t val)
{
    if (!log_on) return;
    uint32_t i = __atomic_load_n(&ev_wr, __ATOMIC_ACQUIRE);
    do {    /* claim a slot only if there is room: no gaps for core 2 to wait on */
        if (i - __atomic_load_n(&ev_rd, __ATOMIC_ACQUIRE) >= EV_N) { ev_lost++; return; }
    } while (!__atomic_compare_exchange_n(&ev_wr, &i, i + 1u, 1, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    struct ev *e = &ring[i & (EV_N - 1u)];
    e->t = now_us(); e->type = (uint8_t)type; e->code = (uint8_t)code;
    e->aux = (uint16_t)aux; e->val = val;
    __atomic_store_n(&e->seq, i + 1u, __ATOMIC_RELEASE);
}

static char *txt;
static uint32_t txt_len;
static int full;

static void put(const char *s)
{
    uint32_t n = (uint32_t)strlen(s);
    if (full || !txt) return;
    if (txt_len + n + 40u > TXT_CAP) {
        const char *m = "--- Protokoll voll ---\r\n";
        memcpy(txt + txt_len, m, strlen(m)); txt_len += (uint32_t)strlen(m);
        full = 1;
        return;
    }
    memcpy(txt + txt_len, s, n); txt_len += n;
}

static char *num(char *p, uint32_t v, int w)
{
    char b[12]; int n = 0;
    do { b[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n < w) b[n++] = '0';
    while (n) *p++ = b[--n];
    return p;
}

static char *stamp(char *p, uint32_t us)
{
    uint32_t ms = us / 1000u;
    char b[12]; int n = 0; uint32_t s = ms / 1000u;
    do { b[n++] = (char)('0' + s % 10u); s /= 10u; } while (s);
    for (int i = n; i < 5; i++) *p++ = ' ';
    while (n) *p++ = b[--n];
    *p++ = '.';
    p = num(p, ms % 1000u, 3);
    *p++ = ' ';
    return p;
}

static const char *key_name(int c)
{
    switch (c & 0x7f) {
    case 0x4C: return "HOCH";
    case 0x4D: return "RUNTER";
    case 0x4E: return "RECHTS";
    case 0x4F: return "LINKS";
    case 0x44: return "RETURN";
    case 0x43: return "ENTER";
    case 0x45: return "ESC";
    case 0x40: return "LEER";
    case 0x41: return "BACKSP";
    case 0x7e: return "F12";
    case 0x7f: return "F11";
    case 0x63: return "STRG";
    case 0x60: return "SHIFT";
    default:   return 0;
    }
}

static char *key(char *p, int c)
{
    const char *n = key_name(c);
    static const char hex[] = "0123456789ABCDEF";
    if (n) { while (*n) *p++ = *n++; }
    else { *p++ = '$'; *p++ = hex[(c >> 4) & 7]; *p++ = hex[c & 15]; }
    return p;
}

static char *lstr(char *p, const char *s) { while (*s) *p++ = *s++; return p; }

static void drain(void)
{
    char l[160];
    for (;;) {
        struct ev *e = &ring[ev_rd & (EV_N - 1u)];
        if (__atomic_load_n(&e->seq, __ATOMIC_ACQUIRE) != ev_rd + 1u) break;
        struct ev c = *e;
        __atomic_store_n(&ev_rd, ev_rd + 1u, __ATOMIC_RELEASE);
        char *p = stamp(l, c.t);
        switch (c.type) {
        case 1:
            p = lstr(p, "USB    "); p = key(p, c.code);
            p = lstr(p, c.aux ? " los" : " gedrueckt");
            break;
        case 2:
            p = lstr(p, c.aux == 2 ? "VERWORFEN (Amiga noch nicht bereit) " : c.aux ? "MENUE  " : "AMIGA  "); p = key(p, c.code & 0x7f);
            p = lstr(p, (c.code & 0x80) ? " los" : " gedrueckt");
            p = lstr(p, "  (nach "); p = num(p, c.val / 1000u, 1); *p++ = '.'; p = num(p, c.val % 1000u / 100u, 1);
            p = lstr(p, " ms)");
            break;
        case 3:
            p = lstr(p, "MENUE  Wiederholung "); p = key(p, c.code);
            break;
        case 4: {
            static const char hex[] = "0123456789ABCDEF";
            p = lstr(p, "USB    Bericht, Tasten:");
            for (int i = 0; i < 4; i++) {
                uint8_t k = (uint8_t)(c.val >> (24 - 8 * i));
                if (!k) continue;
                *p++ = ' '; *p++ = hex[k >> 4]; *p++ = hex[k & 15];
            }
            if (!c.val) p = lstr(p, " keine");
            break;
        }
        case 5:
            p = lstr(p, c.aux ? "MENUE  offen" : "MENUE  zu");
            break;
        case 6: {   /* keyboard watchdog: endpoint state, what was done */
            static const char hex[] = "0123456789ABCDEF";
            p = lstr(p, "USB    Tastatur 1,5 s stumm! Zustand ");
            *p++ = hex[(c.code >> 4) & 15]; *p++ = hex[c.code & 15];
            p = lstr(p, " Kanal ");
            uint32_t ch = c.val >> 24;
            if (ch == 255) p = lstr(p, "-"); else p = num(p, ch, 1);
            p = lstr(p, " hcint ");
            for (int i = 20; i >= 0; i -= 4) *p++ = hex[(c.val >> i) & 15];
            p = lstr(p, (c.aux & 3) == 3 ? " -> haengender Kanal angehalten" : (c.aux & 3) ? " -> neu angestossen" :
                       (c.aux & 4) ? " -> neu angefordert" : " -> nichts gefunden");
            break;
        }
        case 7: {
            static const char hex[] = "0123456789ABCDEF";
            p = lstr(p, "USB    unbehandelte Halts bisher "); p = num(p, c.code, 1);
            p = lstr(p, ", letzter hcint ");
            for (int i = 28; i >= 0; i -= 4) *p++ = hex[(c.val >> i) & 15];
            break;
        }
        case 8:
            p = lstr(p, c.aux ? "START  Amiga bereit, Tastatur frei" : "START  Amiga nach 20 s nicht bereit, Tastatur trotzdem frei");
            break;
        case 9: {
            static const char *const st[] = { "?", "Kickstart laeuft", "Kickstart hat die Laufwerke angemeldet: ",
                                              "AmigaOS liest vom ersten Laufwerk", "Start fertig (3 s ohne Laufwerkszugriff)" };
            p = lstr(p, "START  "); p = lstr(p, st[c.code < 5 ? c.code : 0]);
            if (c.code == 2) p = num(p, c.val, 1);
            break;
        }
        case 10: {   /* Pi4000: what a Bluetooth controller holds, as the Amiga gets it */
            static const char *const dn[4] = { " links", " rechts", " hoch", " runter" };
            p = lstr(p, "BT     Richtung");
            int any = 0;
            for (int i = 0; i < 4; i++) if (c.aux & (1 << i)) { p = lstr(p, dn[i]); any = 1; }
            if (!any) p = lstr(p, " -");
            p = lstr(p, ", Tasten");
            any = 0;
            for (int i = 0; i < 13; i++) if (c.val & (1u << i)) { *p++ = ' '; p = num(p, (uint32_t)i + 1u, 1); any = 1; }
            if (!any) p = lstr(p, " -");
            break;
        }
        default:
            p = lstr(p, "?");
        }
        *p++ = '\r'; *p++ = '\n'; *p = 0;
        put(l);
    }
}

static void second_line(void)
{
    static char l[5000]; char *p;
    uint32_t u = __atomic_exchange_n(&bm_iv_usb_loop_us, 0u, __ATOMIC_ACQ_REL);
    uint32_t c = __atomic_exchange_n(&bm_iv_vcia_gap_us, 0u, __ATOMIC_ACQ_REL);
    uint32_t g = __atomic_exchange_n(&bm_iv_frame_gap_us, 0u, __ATOMIC_ACQ_REL);
    uint32_t fr = __atomic_exchange_n(&bm_iv_frames, 0u, __ATOMIC_ACQ_REL);
    uint32_t mr = __atomic_exchange_n(&bm_iv_mouse_reports, 0u, __ATOMIC_ACQ_REL);
    p = stamp(l, now_us());
    p = lstr(p, "-- Sekunde: Bilder "); p = num(p, fr, 1);
    {   static uint32_t sk_was;
        uint32_t sk = bm_iv_skipped_total, bh = __atomic_exchange_n(&bm_iv_behind_max_us, 0u, __ATOMIC_ACQ_REL);
        p = lstr(p, " (ausgelassen "); p = num(p, sk - sk_was, 1);
        uint32_t be = __atomic_exchange_n(&bm_iv_behind_end_us, 0u, __ATOMIC_ACQ_REL);
        p = lstr(p, ", Rueckstand bis "); p = num(p, bh / 100u / 10u, 1); *p++ = ',';
        p = num(p, bh / 100u % 10u, 1); p = lstr(p, " ms, am Bildende bis ");
        p = num(p, be / 100u / 10u, 1); *p++ = ','; p = num(p, be / 100u % 10u, 1); p = lstr(p, " ms)");
        sk_was = sk; }
    p = lstr(p, ", Bildluecke "); p = num(p, g / 1000u, 1);
    p = lstr(p, " ms, USB-Runde "); p = num(p, u / 1000u, 1);
    p = lstr(p, " ms, Tastenabholung-Pause "); p = num(p, c / 1000u, 1);
    p = lstr(p, " ms, Maus-Meldungen "); p = num(p, mr, 1);
    if (ev_lost) { p = lstr(p, ", verloren "); p = num(p, ev_lost, 1); }
    {   /* v1.16: HDMI picture flips not taken, HDMI sound dropouts (resyncs) this second */
        extern uint32_t aga_video_flip_drops(void), aga_hdmi_audio_resyncs(void);
        static uint32_t fd_was, ar_was;
        uint32_t fd = aga_video_flip_drops(), ar = aga_hdmi_audio_resyncs();
        if (fd != fd_was) { p = lstr(p, ", Bildwechsel verworfen "); p = num(p, fd - fd_was, 1); }
        if (ar != ar_was) { p = lstr(p, ", HDMI-Ton-Aussetzer "); p = num(p, ar - ar_was, 1); }
        fd_was = fd; ar_was = ar;
    }
    {   /* Pi4000: Bluetooth controllers - reports this second, bytes lost so far */
        extern void bm_bt_logcounts(uint32_t out[4]);
        uint32_t b[4];
        bm_bt_logcounts(b);
        if (b[0] || b[2] || b[3]) {
            p = lstr(p, ", BT-Berichte "); p = num(p, b[0], 1);
            p = lstr(p, " (Wechsel "); p = num(p, b[1], 1);
            p = lstr(p, "), BT-Ueberlaeufe bisher "); p = num(p, b[2], 1);
            p = lstr(p, ", Puffer voll bisher "); p = num(p, b[3], 1);
        }
    }
    {   /* 2W_Amiga: CPU writes to BPLxPT on display lines, by where in the line they land
           (before the fetch / inside it / in its last block, held back / after it), the
           latest colour clock of each, and copper interrupts (COPER) that found the last
           one still pending: a raster split the CPU missed */
        extern volatile uint32_t aga_cpu_pt_n[4], aga_cpu_pt_hmax[4], aga_coper_n[2];
        static uint32_t pt_was[4], co_was[2];
        uint32_t d[4], h[4], cn = aga_coper_n[0] - co_was[0], cm = aga_coper_n[1] - co_was[1];
        int any = 0;
        for (int i = 0; i < 4; i++) { uint32_t v = aga_cpu_pt_n[i]; d[i] = v - pt_was[i]; pt_was[i] = v; h[i] = __atomic_exchange_n(&aga_cpu_pt_hmax[i], 0u, __ATOMIC_ACQ_REL); if (d[i]) any = 1; }
        co_was[0] += cn; co_was[1] += cm;
        if (any || cn) {
            p = lstr(p, "\r\n          BPLxPT von CPU vor/in/letzter Block/nach Abruf ");
            for (int i = 0; i < 4; i++) { if (i) *p++ = '/'; p = num(p, d[i], 1); }
            p = lstr(p, " (spaetestes h ");
            for (int i = 0; i < 4; i++) { if (i) *p++ = '/'; p = num(p, h[i], 1); }
            p = lstr(p, "), COPER "); p = num(p, cn, 1);
            p = lstr(p, ", davon verschmolzen "); p = num(p, cm, 1);
        }
    }
    {   /* v1.59: the Amiga's drives this second - read/written, requests, time
           (issue #36: copying into an .hdf slower than to a network share) -
           and what the SD card did for everyone (drives, floppies, SMB, log) */
        extern volatile uint32_t bm_hd_st[][4], bm_sd_st[2][3];
        extern const char *bm_hd_unit_name(int un);
        static uint32_t hd_was[BMHD_LOG_UNITS][4], sd_was[2][3];
        int any = 0;
        for (int u = 0; u < BMHD_LOG_UNITS; u++) {
            uint32_t d[4];
            for (int k = 0; k < 4; k++) { uint32_t v = bm_hd_st[u][k]; d[k] = v - hd_was[u][k]; hd_was[u][k] = v; }
            if (!d[2]) continue;
            if (!any) { p = lstr(p, "\r\n          Laufwerke:"); any = 1; }
            *p++ = ' '; p = lstr(p, bm_hd_unit_name(u)); p = lstr(p, " gelesen ");
            p = num(p, d[0] / 1024u, 1); p = lstr(p, " KB, geschrieben "); p = num(p, d[1] / 1024u, 1);
            p = lstr(p, " KB, Anfragen "); p = num(p, d[2], 1);
            p = lstr(p, ", Zeit "); p = num(p, d[3] / 1000u, 1); p = lstr(p, " ms;");
        }
        uint32_t e[2][3];
        for (int w = 0; w < 2; w++) for (int k = 0; k < 3; k++) { uint32_t v = bm_sd_st[w][k]; e[w][k] = v - sd_was[w][k]; sd_was[w][k] = v; }
        if (any || e[0][1] >= 128u || e[1][1] >= 128u) {   /* 64 KB: the SMB share's reads too, not the log's own writes */
            p = lstr(p, any ? " SD-Karte" : "\r\n          SD-Karte");
            p = lstr(p, " lesen "); p = num(p, e[0][0], 1); p = lstr(p, " Befehle/"); p = num(p, e[0][1] / 2u, 1);
            p = lstr(p, " KB/"); p = num(p, e[0][2] / 1000u, 1);
            p = lstr(p, " ms, schreiben "); p = num(p, e[1][0], 1); p = lstr(p, " Befehle/"); p = num(p, e[1][1] / 2u, 1);
            p = lstr(p, " KB/"); p = num(p, e[1][2] / 1000u, 1); p = lstr(p, " ms");
        }
    }
    {   /* v1.59: the WLAN chip's bus this second (issue #39) - data out and in
           with the time each took, of that the copy through the data port, and
           the single register commands between - only while data moves */
        extern volatile uint32_t bm_wlan_bus[7] __attribute__((weak));
        static uint32_t wb_was[7];
        if (bm_wlan_bus) {
            uint32_t d[7];
            for (int k = 0; k < 7; k++) { uint32_t v = bm_wlan_bus[k]; d[k] = v - wb_was[k]; wb_was[k] = v; }
            if (d[2] + d[4] >= 65536u) {
                p = lstr(p, "\r\n          WLAN-Bus: raus "); p = num(p, d[4] / 1024u, 1);
                p = lstr(p, " KB in "); p = num(p, d[5] / 1000u, 1);
                p = lstr(p, " ms, rein "); p = num(p, d[2] / 1024u, 1);
                p = lstr(p, " KB in "); p = num(p, d[3] / 1000u, 1);
                p = lstr(p, " ms, davon Datenport "); p = num(p, d[6] / 1000u, 1);
                p = lstr(p, " ms, Einzelbefehle "); p = num(p, d[0], 1);
                p = lstr(p, " in "); p = num(p, d[1] / 1000u, 1); p = lstr(p, " ms");
                {   /* v1.95: frames fetched while the SD card worked */
                    extern uint32_t bm_wlan_aside __attribute__((weak));
                    static uint32_t as_was;
                    if (&bm_wlan_aside) {
                        uint32_t v = bm_wlan_aside;
                        p = lstr(p, ", waehrend der SD-Karte geholt "); p = num(p, v - as_was, 1);
                        as_was = v;
                    }
                }
            }
        }
    }
    {   /* v1.64: the Amiga's TCP connections this second (bm_tcpstat.h, issue
           #39): who waited for whom, count/ms/longest ms - only while data moves */
        extern volatile struct bm_tcpstat bm_tcpstat __attribute__((weak));
        extern volatile uint32_t bm_wlan_queue[2] __attribute__((weak));
        static uint32_t was[18];
        if (&bm_tcpstat) {
            volatile struct bm_tcpstat *s = &bm_tcpstat;
            uint32_t v[18], d[18], m[11];
            for (int i = 0; i < 5; i++) { v[i] = s->n[i]; v[5 + i] = s->us[i]; m[i] = __atomic_exchange_n(&s->max[i], 0u, __ATOMIC_ACQ_REL); }
            for (int i = 0; i < 2; i++) {
                v[10 + i] = s->pk[i]; v[12 + i] = s->by[i]; v[14 + i] = s->again[i];
                m[5 + i] = __atomic_exchange_n(&s->win[i], 0u, __ATOMIC_ACQ_REL);
                m[7 + i] = __atomic_exchange_n(&s->seg[i], 0u, __ATOMIC_ACQ_REL);
            }
            v[16] = s->pick_n; v[17] = s->pick_us;
            m[9] = __atomic_exchange_n(&s->flight, 0u, __ATOMIC_ACQ_REL);
            m[10] = __atomic_exchange_n(&s->pick_max, 0u, __ATOMIC_ACQ_REL);
            for (int i = 0; i < 18; i++) { d[i] = v[i] - was[i]; was[i] = v[i]; }
            static uint32_t q_was;
            uint32_t q = 0, qm = 0;
            if (bm_wlan_queue) {
                uint32_t t = bm_wlan_queue[0]; q = t - q_was; q_was = t;
                qm = __atomic_exchange_n(&bm_wlan_queue[1], 0u, __ATOMIC_ACQ_REL);
            }
            if (d[12] + d[13] >= 65536u) {
                static const char *const nm[5] = { " Bestaetigung ", ", Antwort ", ", weitere Daten ", "; auf den Amiga ", ", er sendet weiter " };
                for (int i = 0; i < 2; i++) {
                    p = lstr(p, i ? ", rein " : "\r\n          Amiga-TCP: raus ");
                    p = num(p, d[10 + i], 1); p = lstr(p, " Pakete/"); p = num(p, d[12 + i] / 1024u, 1);
                    p = lstr(p, " KB (wiederholt "); p = num(p, d[14 + i], 1);
                    p = lstr(p, ", groesstes "); p = num(p, m[7 + i], 1); p = lstr(p, " Bytes)");
                }
                p = lstr(p, ", unterwegs bis "); p = num(p, m[9], 1);
                p = lstr(p, " Bytes, Fenster Gegenstelle "); p = num(p, m[5], 1);
                p = lstr(p, ", Amiga "); p = num(p, m[6], 1);
                p = lstr(p, "\r\n          Amiga-TCP wartet (Anzahl/ms/laengstes ms): auf die Gegenstelle");
                for (int i = 0; i < 5; i++) {
                    p = lstr(p, nm[i]); p = num(p, d[i], 1); *p++ = '/';
                    p = num(p, d[5 + i] / 1000u, 1); *p++ = '/'; p = num(p, m[i] / 1000u, 1);
                }
                p = lstr(p, "; Abholen durch den Amiga "); p = num(p, d[16], 1); *p++ = '/';
                p = num(p, d[17] / 1000u, 1); *p++ = '/'; p = num(p, m[10] / 1000u, 1);
                p = lstr(p, "; WLAN-Schlange "); p = num(p, q / 1000u, 1); p = lstr(p, " ms, laengstes "); p = num(p, qm / 1000u, 1);
            }
        }
    }
    char *first_end = p;   /* the rest only every 10 s: the file holds an hour, not two minutes */
    {   /* Pi4000: what the chipset core (core 3) did per picture, and the core's counters */
        uint32_t bu = __atomic_exchange_n(&bm_iv_busy_us, 0u, __ATOMIC_ACQ_REL);
        uint32_t bx = __atomic_exchange_n(&bm_iv_busy_max_us, 0u, __ATOMIC_ACQ_REL);
        uint32_t cy = __atomic_exchange_n(&bm_iv_cyc_us, 0u, __ATOMIC_ACQ_REL);
        uint32_t lk = __atomic_exchange_n(&bm_iv_lock_us, 0u, __ATOMIC_ACQ_REL);
        static uint32_t pf_was[8], ca_was;
        uint32_t pf[8], dl[8], d = fr ? fr : 1, ca = bm_iv_cpu_acc;
        for (int i = 0; i < 8; i++) { pf[i] = bm_iv_perf[i]; dl[i] = pf[i] - pf_was[i]; pf_was[i] = pf[i]; }
        #define MS1(v) do { p = num(p, (v) / 1000u, 1); *p++ = ','; p = num(p, (v) / 100u % 10u, 1); } while (0)
        p = lstr(p, "\r\n          Kern 3 je Bild: Arbeit "); MS1(bu / d);
        p = lstr(p, " ms (schlimmstes "); MS1(bx);
        (void)cy;   /* only measured in probe builds */
        p = lstr(p, " ms), davon Warten auf CPU "); MS1(lk / d);
        p = lstr(p, " ms\r\n          je Sekunde: Zeilen gezeichnet "); p = num(p, dl[5], 1);
        p = lstr(p, ", mit Sprites "); p = num(p, dl[6], 1);
        p = lstr(p, ", langsame Abschnitte "); p = num(p, dl[2], 1);
        p = lstr(p, ", Kollisionszeilen "); p = num(p, dl[3], 1);
        p = lstr(p, ", CLXDAT gelesen "); p = num(p, dl[1], 1);
        p = lstr(p, ", Copper-Schreibzugriffe "); p = num(p, dl[4], 1);
        p = lstr(p, ", Blits "); p = num(p, dl[7], 1);
        p = lstr(p, " mit "); p = num(p, dl[0], 1);
        p = lstr(p, " Woertern, CPU-Zugriffe auf Chip-RAM/Register "); p = num(p, ca - ca_was, 1); ca_was = ca;
        #undef MS1
    }
    {   /* Pi4000: sound - what the music player asks of Paula, and the clocks it runs on */
        extern uint32_t aga_diag_ctr[];
        extern void frf_vcia_peek(uint32_t out[9]) __attribute__((weak));
        extern volatile uint32_t frf_vcia_uf[4] __attribute__((weak));
        static uint32_t au_was[17], irq_was[7], uf_was[4];
        uint32_t au[31], ci[9] = { 0 }, uf[4] = { 0 };
        for (int i = 0; i < 31; i++) au[i] = bm_iv_aud[i];
        if (frf_vcia_peek) frf_vcia_peek(ci);
        if (frf_vcia_uf) for (int i = 0; i < 4; i++) uf[i] = frf_vcia_uf[i];
        static const char *const tn[4] = { "Starts ", ", Sample-Enden ", ", Lautstaerke-Schreibzugriffe ", ", DMA aus " };
        p = lstr(p, "\r\n          Ton je Sekunde (Kanal 0/1/2/3): ");
        for (int k = 0; k < 4; k++) {
            p = lstr(p, tn[k]);
            for (int n = 0; n < 4; n++) { if (n) *p++ = '/'; p = num(p, au[k * 4 + n] - au_was[k * 4 + n], 1); }
        }
        p = lstr(p, ", Audio-Anforderungen "); p = num(p, au[16] - au_was[16], 1);
        for (int i = 0; i < 17; i++) au_was[i] = au[i];
        p = lstr(p, "\r\n          jetzt: Perioden ");
        for (int n = 0; n < 4; n++) { if (n) *p++ = '/'; p = num(p, au[19 + n], 1); }
        p = lstr(p, ", Laengen ");
        for (int n = 0; n < 4; n++) { if (n) *p++ = '/'; p = num(p, au[27 + n], 1); }
        p = lstr(p, ", Lautstaerken ");
        for (int n = 0; n < 4; n++) { if (n) *p++ = '/'; p = num(p, au[23 + n], 1); }
        p = lstr(p, ", ADKCON "); p = num(p, au[17], 1);
        p = lstr(p, ", INTENA "); p = num(p, au[18], 1);
        p = lstr(p, ", Tonfilter "); p = lstr(p, (ci[8] & 2u) ? "aus" : "an");
        p = lstr(p, "\r\n          CPU-Unterbrechungen je Sekunde L1-L7 ");
        for (int i = 0; i < 7; i++) {
            uint32_t v = aga_diag_ctr[AGA_D_IRQ_L1 + i];
            if (i) *p++ = '/';
            p = num(p, v - irq_was[i], 1); irq_was[i] = v;
        }
        p = lstr(p, "; CIA-Zeitgeber-Ablaeufe A-TA/A-TB/B-TA/B-TB ");
        for (int i = 0; i < 4; i++) { if (i) *p++ = '/'; p = num(p, uf[i] - uf_was[i], 1); uf_was[i] = uf[i]; }
        p = lstr(p, ", Startwerte "); p = num(p, ci[0], 1); *p++ = '/'; p = num(p, ci[1], 1);
        *p++ = '/'; p = num(p, ci[4], 1); *p++ = '/'; p = num(p, ci[5], 1);
        p = lstr(p, ", CRA/CRB A "); p = num(p, ci[2], 1); *p++ = '/'; p = num(p, ci[3], 1);
        p = lstr(p, " B "); p = num(p, ci[6], 1); *p++ = '/'; p = num(p, ci[7], 1);
        p = lstr(p, ", Masken A "); p = num(p, (ci[8] >> 8) & 0xFFu, 1);
        p = lstr(p, " B "); p = num(p, ci[8] >> 16, 1);
    }
    {   static uint32_t secs;
        if (secs++ % 10u) p = first_end;
    }
    *p++ = '\r'; *p++ = '\n'; *p = 0;
    put(l);
}

/* v1.44: 68k code that rewrites itself (M68k_Translator.c smc_*): written
   only in the seconds it happens */
static void jit_lines(void)
{
    char b[200], *p;
    {   /* v1.44: 68k code that rewrites itself (M68k_Translator.c smc_*) */
        extern volatile uint32_t bm_smc_marks, bm_smc_hot_units, bm_smc_dropped;
        static uint32_t m0, h0, d0;
        uint32_t m = bm_smc_marks, h = bm_smc_hot_units, d = bm_smc_dropped;
        if (m != m0 || h != h0 || d != d0) {
            p = lstr(b, "          JIT: veraenderbarer Code - neue Stellen "); p = num(p, m - m0, 1);
            p = lstr(p, ", einzeln uebersetzt "); p = num(p, h - h0, 1);
            p = lstr(p, ", verworfen "); p = num(p, d - d0, 1);
            *p++ = '\r'; *p++ = '\n'; *p = 0;
            put(b);
            m0 = m; h0 = h; d0 = d;
        }
    }
}

/* the events, then what the kernel printed (support_rpi.c keeps it):
   where a start stops is in there */
extern char bm_klog_head[65536], bm_klog_tail[65536];
extern volatile uint32_t bm_klog_head_n, bm_klog_tail_n;
static char *out;
static uint32_t with_kernel(void)
{
    if (!out) out = tlsf_malloc(tlsf, TXT_CAP + 2u * 65536u + 2u * 16384u + 512u);
    if (!out) return 0;
    uint32_t n = txt_len;
    memcpy(out, txt, n);
    static const char h1[] = "\r\n--- Kernel-Meldungen (Start) ---\r\n";
    memcpy(out + n, h1, sizeof h1 - 1); n += sizeof h1 - 1;
    uint32_t hn = bm_klog_head_n, tn = bm_klog_tail_n;
    memcpy(out + n, bm_klog_head, hn); n += hn;
    if (tn) {
        static const char h2[] = "\r\n--- Kernel-Meldungen (zuletzt) ---\r\n";
        memcpy(out + n, h2, sizeof h2 - 1); n += sizeof h2 - 1;
        uint32_t k = tn > 65536u ? 65536u : tn;
        for (uint32_t i = tn - k; i != tn; i++) out[n++] = bm_klog_tail[i & 65535u];
    }
    {   /* v1.87: Bluetooth's own lines, with the time in seconds */
        extern char bm_klog_bt[16384];
        extern volatile uint32_t bm_klog_bt_n;
        uint32_t bn = bm_klog_bt_n, k = bn > 16384u ? 16384u : bn;
        static const char h4[] = "\r\n--- Bluetooth ---\r\n";
        if (k) { memcpy(out + n, h4, sizeof h4 - 1); n += sizeof h4 - 1; }
        for (uint32_t i = bn - k; i != bn; i++) out[n++] = bm_klog_bt[i & 16383u];
    }
    {   /* the video side's own notes: RTG handover, HVS lists */
        extern uint32_t aga_diag_copy(char *out, uint32_t max);
        static const char h3[] = "\r\n--- Bild/RTG-Meldungen ---\r\n";
        memcpy(out + n, h3, sizeof h3 - 1); n += sizeof h3 - 1;
        n += aga_diag_copy(out + n, 16384u);
    }
    return n;
}

static int log_force;
void bm_log_service(void);

/* write only what changed since the last time. Before, the whole file
   (up to 1 MB) was cut to nothing and written anew every 5 s: with a long
   log that held core 2 (WLAN, Bluetooth, the file system lock) for seconds -
   the mouse stood still every 5 s, Bluetooth lost reports, the Amiga's own
   hard disk waited. The protocol at the front only grows, so in the end
   just the tail goes to the card. */
static char *prev;
static uint32_t prev_len;
static int log_write(bm_file_t *f, const char *data, uint32_t len)
{
    if (!prev) prev = tlsf_malloc(tlsf, TXT_CAP + 2u * 65536u + 2u * 16384u + 512u);
    if (!prev) return bm_fat_rewrite(f, data, len);
    uint32_t m = len < prev_len ? len : prev_len, d = 0;
    while (d < m && data[d] == prev[d]) d++;
    if (d == len && len == prev_len) return 0;                 /* nothing new */
    d &= ~511u;                                                /* whole sectors */
    int r = bm_fat_write_at(f, d, data + d, len - d);
    if (!r && f->size > len) r = bm_fat_truncate(f, len);
    if (!r) { memcpy(prev + d, data + d, len - d); prev_len = len; }
    else prev_len = 0;                                         /* next time: all of it */
    return r;
}
/* core 2, before switching off: write the file now */
void bm_log_flush(void) { log_force = 1; bm_log_service(); }

/* core 2, every round */
void bm_log_service(void)
{
    static int state;                /* 0 start, 1 running, -1 off */
    static bm_file_t f;
    static uint64_t next_sec, next_write;
    static int seen = -1;            /* the switch as it was last time */
    int want = bm_log_want, last = 0;
    if (want != seen) {              /* v1.94: switched in the menu, or the settings came late */
        seen = want;
        if (!want) {
            if (state != 1) { state = -1; return; }
            last = 1;                /* what is there still goes into the file */
        } else if (state < 0) state = 0;
    }
    if (state < 0) return;
    uint64_t t = cnt(), hz = frq();
    if (state == 0) {
        extern int bm_osd_sd_ok(void);
        if (!t0) t0 = t;
        if (t - t0 < hz * 2u) return;                /* let the boot settle */
        /* v0.93: the first start makes the data partition only once the
           start picture is up (bm_cfg_boot_late) - wait for it (a minute
           at most) instead of switching the log off for good */
        if (!bm_osd_sd_ok()) { if (t - t0 > hz * 60u) state = -1; return; }
        if (bm_fat_find("amiga/sys/log.txt", &f)) {
            /* switched on in the menu (or a test build): the file is made here */
            extern int bm_sys_dir(void);
            if (want != 1 && !BM_LOG_AUTO) { state = -1; return; }
            bm_sys_dir();
            if (bm_fat_create("amiga/sys", "log.txt", 0, &f)) { state = -1; kprintf("[LOG] amiga/sys/log.txt cannot be made\n"); return; }
        } else if (f.is_dir) { state = -1; return; }
        if (bm_fat_mend(&f) == 1) kprintf("[LOG] log.txt was damaged on the card - repaired\n");
        if (!txt) txt = tlsf_malloc(tlsf, TXT_CAP);
        if (!txt) { state = -1; return; }
        txt_len = 0; full = 0; prev_len = 0;         /* also when switched on again: from the start */
        log_on = 1;
        put("Pi4000 v" BM_VERSION " - Tastatur-Protokoll (Zeit in Sekunden seit Start)\r\n");
        put("USB = was die Tastatur meldet, MENUE/AMIGA = wann es dort ankam\r\n\r\n");
        next_sec = t + hz; next_write = t + hz * 5u;
        state = 1;
    }
    if (t >= next_sec) {
        next_sec += hz;
        drain();
        second_line();
        jit_lines();
    }
    if (t >= next_write || log_force || last) {
        log_force = 0;
        /* every 5 s in the first two minutes, then every 10 s */
        next_write = t + hz * (t - t0 < hz * 120u ? 5u : 10u);
        /* the file deleted meanwhile (share, file page): stop, never write
           into clusters that are no longer the log's */
        {   bm_file_t g;
            int gone = bm_fat_find("amiga/sys/log.txt", &g);
            if (gone && want == 1) {                 /* v1.94: switched on in the menu: a new one */
                gone = bm_fat_create("amiga/sys", "log.txt", 0, &g);
                if (!gone) { f = g; prev_len = 0; }
            }
            if (!gone && want == 1 && !g.is_dir && g.dirent_lba != f.dirent_lba) { f = g; prev_len = 0; }
            if (gone || g.is_dir || g.dirent_lba != f.dirent_lba) {
                log_on = 0; state = -1; kprintf("[LOG] amiga/sys/log.txt gone - log off\n"); return;
            }
            /* v1.69: emptied or replaced over the share: all of it, into the file as it is now */
            if (g.clus != f.clus || g.size != f.size || g.slot_first != f.slot_first) { f = g; prev_len = 0; }
        }
        drain();
        uint32_t n = with_kernel();
        if (last) log_on = 0;
        if (log_write(&f, out ? out : txt, out ? n : txt_len) != 0 || last) { state = -1; log_on = 0; }
    }
}

/* v1.77: how long after the ARM's start something was reached */
void bm_time(const char *what)
{
    kprintf("[TIME] %u ms  %s\n", (unsigned)(cnt() * 1000u / frq()), what);
}

/* v1.77 (bm_quick.h): the Pi's serial number, and whether something with a
   memory of its own (a HAT) or a PoE board sits on top of it - the firmware
   puts both into the device tree when it looks */
#include <devicetree.h>
void bm_board_look(char *serial, int n, int *extra)
{
    of_node_t *root = dt_find_node("/");
    of_property_t *p = root ? dt_find_property(root, "serial-number") : 0;
    int k = 0;
    const char *s = p ? (const char *)p->op_value : "";
    for (; p && k < n - 1 && k < (int)p->op_length && s[k] > ' '; k++) serial[k] = s[k];
    if (!k) serial[k++] = '?';
    serial[k] = 0;
    *extra = dt_find_node("/hat") != 0;
    for (of_node_t *c = root ? root->on_children : 0; c; c = c->on_next)
        for (const char *a = c->on_name; a && *a; a++) if (a[0] == 'p' && a[1] == 'o' && a[2] == 'e') *extra = 1;
}
