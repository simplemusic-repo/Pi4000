/* bm_cfg.c — BM-Amiga: the machine as amiga/config/A4000.uae (see bm_cfg.h).
 *
 * Modelled on BMCA's frontend (bmconfig.cpp / osd.cpp): the same folders,
 * the same .uae keys, the same Kickstart naming and fallback rules.
 *
 * SPDX-License-Identifier: MIT
 */
#include "bm_chip_speed.h"
#include "bm_cfg.h"
#include "frf_cpu_speed.h"
#include "bm_sd.h"
#include "bm_fat.h"
#include "bm_usbown.h"
#include "bm_any.h"
#include <stddef.h>
#include <string.h>

#ifdef BM_CFG_HOST_TEST
#include <stdio.h>
#include <stdlib.h>
#define kprintf printf
#define bm_alloc(n) calloc(1, (n))
#define bm_free(p)  free(p)
#else
#include <support.h>
#include <tlsf.h>
extern void *tlsf;
#define bm_alloc(n) ({ void *_p = tlsf_malloc(tlsf, (n)); if (_p) memset(_p, 0, (n)); _p; })
#define bm_free(p)  tlsf_free(tlsf, (p))
#endif

#include "bm_default_cfg.h"
#include "bm_lang.h"
#include "bm_lang_files.h"

#ifdef BM_CFG_HOST_TEST
static void frf_boot_progress(unsigned pct) { (void)pct; }
#else
extern void frf_boot_progress(unsigned pct);   /* splash progress bar */
#endif

#define NDEF      ((int)(sizeof bm_default_cfgs / sizeof bm_default_cfgs[0]))
#define CFG_MAX   16
#define CFG_CAP   (40u * 1024u)
#define ROM_MAX   16

/* ---- boot outputs ------------------------------------------------------ */

uint32_t    bm_boot_chip_bytes = 2u << 20;
int         bm_boot_ntsc;
int         bm_boot_ecs;
uint32_t    bm_boot_z2_mb = 0;
uint32_t    bm_boot_z3_mb = 128;
uint32_t    bm_boot_fakeid;                  /* 0 off, 1 UAE (boards/frf_fakeid.c) */
const void *bm_boot_rom;
uint32_t    bm_boot_rom_size;

/* ---- state ------------------------------------------------------------- */

typedef struct {
    char  file[64];       /* "A4000.uae"                    */
    char *text;           /* file contents, NUL-terminated  */
    uint32_t len;
} cfg_t;

typedef struct {
    char     file[64];
    uint32_t size;
    int      ver, rev;    /* exec version / revision, 0 = unknown */
    int      aros;
    int      enc;         /* v1.39: Amiga Forever ROM, needs amiga/rom/rom.key */
} rom_t;

/* system values as the menu edits them */
typedef struct {
    int kick;             /* -1 auto, -2 AROS, -3 built-in, >= 0 rom index */
    int ecs, ntsc, chip_kb, z2_mb, z3_mb;
} msys_t;

static int    fakeid;                       /* the setting; bm_boot_fakeid: what the Amiga started with */
static cfg_t  cfgs[CFG_MAX];
static int    ncfg, cur_cfg = -1, sel_cfg = -1;
static rom_t  roms[ROM_MAX];
static int    nrom, aros_idx = -1, aros_pair_ext = -1;
static msys_t  msys, msys_boot;   /* edited / what this boot runs with */
static int    lang_sel;                 /* 0 English, 1 German (built in), 2 on: amiga/sys/lang/<code>.txt */
#define lang_en (lang_sel != 1)               /* a language from a file: the menu runs in English, its texts are looked up */
static struct bm_lang langs[BM_LANG_FILES];      /* those of the kernel (image/lang), then the files */
static int nlangs;
static char lang_want[16] = "en";             /* bm-amiga.ini lang=, kept also when its file is gone */
static int    pause_on = 1;     /* Amiga stands still while a menu is open */
/* Pi4000: controller (like BMCA's): which USB pad button is what. Button
   numbers are 1.. (the pad's own numbering, bit n-1), 0 = none. Autofire:
   held, it fires on and off - rate 0 slow 6, 1 medium 12, 2 fast 25 shots
   a second. pad_port1: the first pad goes into Amiga port 1, not 2.
   kb_auto: the keyboard joystick's fire key fires on and off too. */
volatile int bm_pad_fire = 1, bm_pad_fire2 = 2, bm_pad_up, bm_pad_auto, bm_pad_rate = 1,
             bm_pad_port1, bm_kb_auto;
/* v1.68: the pad of the CD32 (frf_cd32pad.h). v1.71: on, the buttons lie as on
   that pad and none of these count. Off, these do: fire, fire 2, jump and
   autofire above, and for a controller with a setup the others here too, so
   that every one of its buttons reaches the Amiga (bm_pad_map) */
static void pm_load(void), pm_save(void), pp_load(void), pp_to_ini(void);           /* the controllers' setups */
volatile int bm_pad_cd32, bm_pad_green = 3, bm_pad_yellow = 4, bm_pad_rew = 5, bm_pad_ffw = 6, bm_pad_play = 8;
volatile int bm_pad_l2 = 12, bm_pad_r2 = 13;       /* v1.70: Amiga keys $5A and $5B, with the CD32 pad on */
volatile int bm_pad_sel, bm_pad_home;              /* v1.71: $5C and $5D, set by the controller setup (bm_padmap.h) */
/* v1.44: Right Ctrl goes to the Amiga as the right Amiga key (ini rctrl=amiga) */
volatile int bm_rctrl_ramiga;
volatile uint32_t bm_pad_raw;             /* buttons held on the first pad, for learning */
volatile int bm_pad_menu;                 /* v1.50: the first pad's button that opens the F11 menu, 0 none */
volatile int bm_pad_menu_held;            /* ...held now */
static int    floppy_turbo = 1;
volatile int  osd_hd_rescan_req;          /* a new .hdf: the DHn lists read amiga/hdf again */
static int    stereo_i;
static int    pseudo_pct, pseudo_ms = 12; /* v1.68: pseudo stereo, 0 off - 100 %, and its delay (ini pseudostereo=, stereodelay=) */
static int    cdmusic_vol = 100;          /* v1.68: CD0's audio tracks, 0-100 % (ini cdmusic=) */
static int    floppy_vol;                 /* v1.67: the floppy drives' sound, 0-100 % (ini floppysound=) */
static int    afilter;                    /* Pi4000: 0 off, 1 A500, 2 A1200/A4000 LED filter (ini filter=) */                   /* Pi4000: 0 Amiga 100 %, 75, 50, 25, 4 mono (ini stereo=) */
volatile int  bm_mouse_pct = 100;         /* Pi4000: mouse speed 50..200 % (ini maus=) */  /* Pi4000: disk DMA 64x (bm-amiga.ini turbo=) */
static volatile int pi_clock_pct = 100;   /* Pi4000: ARM clock in % of the most (bm-amiga.ini takt=) */
static volatile int pi_clock_req;         /* core 2 sets it (bm_clock_service) */
/* v1.37: the 68k's speed (bm-amiga.ini cpu=). Instructions a second, roughly
   what each CPU manages in ordinary code - not cycle exact: enough for delay
   loops and intros that count on a slower CPU. 0 = as fast as the JIT goes. */
static const struct { const char *key, *name; uint32_t ips; } cpu_speeds[] = {
    { "full",   NULL,                 0u        },
    { "060-75", "68060 75 MHz",       55000000u },
    { "060-50", "68060 50 MHz",       37000000u },
    { "040-40", "68040 40 MHz",       20000000u },
    { "040-25", "68040 25 MHz A4000", 12500000u },
    { "030-50", "68030 50 MHz",       10000000u },
    { "030-25", "68030 25 MHz A3000",  5000000u },
    { "020-14", "68020 14 MHz A1200",  2800000u },
    { "000-14", "68000 14 MHz",        1400000u },
    { "000-7",  "68000 7 MHz A500",     700000u },
};
#define NCPUSPEED ((int)(sizeof cpu_speeds / sizeof cpu_speeds[0]))
/* v1.52: the CPU's way to Chip RAM. 0: at the A4000's 7 MHz, as on the real
   machine (default). 1: not held back - like Amiberry and WinUAE; programs
   that keep their data in Chip RAM run faster, timing-sensitive ones may
   not. bm-amiga.ini chipspeed=real|fast, F11 -> System -> Chip RAM speed. */
unsigned bm_chip_state;
/* Each profile has a distinct limit. Derive the selection from the
   request itself so the index and limit cannot get out of sync. */
int bm_cpu_speed_get(int *pending)
{
    uint32_t r = __atomic_load_n(&frf_cpu_ips, __ATOMIC_ACQUIRE);
    if (pending) *pending = !!(r & FRF_SPEED_PENDING);
    for (int i = 0; i < NCPUSPEED; i++)
        if (cpu_speeds[i].ips == (r & ~FRF_SPEED_PENDING)) return i;
    return 0;
}
static void cpu_speed_apply(int i)
{
    frf_speed_request(cpu_speeds[i].ips);
}
#ifdef AGA_PI5                  /* the Pi 500 has no jack: HDMI from the start, "jack" in the ini too */
static int    audio_jack = 0;
#else
static int    audio_jack = 1;   /* sound on the headphone jack (else HDMI) */
#endif
static volatile int audio_usb;  /* v1.22: sound on a USB sound device (Pi 4/400) - when one is there */
static int audio_chosen;        /* 2W_Amiga: bm-amiga.ini names the output (else audio_default) */
static int    nfloppy = 4, nfloppy_boot = 4;   /* nr_floppies: drives connected */
static int    hd_changed;       /* DH0-DH15 edited: takes effect at the next start */
static int kbjoy_from_text(const char *t);
volatile int  bm_kbjoy_layout = 1;  /* keyboard joystick: 0 off, 1 arrows + left Ctrl,
                                       2 keypad + 0, 3 W A S D + left Alt, 4 (v1.79) arrows + Ctrl,
                                       button 2 on Alt (core 1 reads it) */
static int    sd_ok;
static int    sd_err;           /* why not: bm_sd_init code, or -100 - mount code */
static char  *ini_text;
static uint32_t ini_len;
#define INI_CAP 8192
static char   boot_rom_desc[48];

/* ---- small string helpers --------------------------------------------- */

static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int ieqn(const char *a, const char *b, int n)
{
    for (int i = 0; i < n; i++) { if (lc(a[i]) != lc(b[i])) return 0; if (!a[i]) return 1; }
    return 1;
}
static int ieq(const char *a, const char *b) { return strlen(a) == strlen(b) && ieqn(a, b, (int)strlen(a)); }
static int atoi_s(const char *s)
{
    int neg = 0, v = 0;
    while (*s == ' ') s++;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}
static char *itoa_s(char *p, int v)
{
    char t[12]; int n = 0;
    if (v < 0) { *p++ = '-'; v = -v; }
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) *p++ = t[--n];
    *p = 0;
    return p;
}
static void scopy(char *d, const char *s, int n)
{
    int i = 0;
    for (; s[i] && i < n - 1; i++) d[i] = s[i];
    d[i] = 0;
}
static void sappend(char *d, const char *s, int n)
{
    int i = (int)strlen(d);
    while (*s && i < n - 1) d[i++] = *s++;
    d[i] = 0;
}
static void path2(char *d, int n, const char *dir, const char *file)
{
    scopy(d, dir, n);
    sappend(d, file, n);
}
/* basename of a path in any OS notation, without extension */
static void stem_of(const char *path, char *out, int n)
{
    const char *b = path, *dot = NULL;
    for (const char *p = path; *p; p++) if (*p == '/' || *p == '\\' || *p == ':') b = p + 1;
    for (const char *p = b; *p; p++) if (*p == '.') dot = p;
    int i = 0;
    for (; b[i] && (!dot || b + i < dot) && i < n - 1; i++) out[i] = lc(b[i]);
    out[i] = 0;
}

/* ---- .uae / .ini text: key=value lines --------------------------------- */

/* Finds "key=" at the start of a line (comments ';' '#' skipped).
 * Returns the value start and its length, or NULL. */
static const char *kv_find(const char *t, const char *key, int *vlen, const char **line, const char **eol)
{
    int kl = (int)strlen(key);
    const char *p = t;
    while (p && *p) {
        const char *ls = p;
        const char *le = p;
        while (*le && *le != '\n') le++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p != ';' && *p != '#' && ieqn(p, key, kl)) {
            const char *q = p + kl;
            while (*q == ' ' || *q == '\t') q++;
            if (*q == '=') {
                q++;
                while (*q == ' ' || *q == '\t') q++;
                const char *e = le;
                while (e > q && (e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) e--;
                *vlen = (int)(e - q);
                if (line) *line = ls;
                if (eol) *eol = *le ? le + 1 : le;
                return q;
            }
        }
        p = *le ? le + 1 : le;
    }
    return NULL;
}

static void kv_get(const char *t, const char *key, char *out, int n)
{
    int vl;
    const char *v = t ? kv_find(t, key, &vl, NULL, NULL) : NULL;
    if (!v) { out[0] = 0; return; }
    if (vl > n - 1) vl = n - 1;
    memcpy(out, v, (size_t)vl);
    out[vl] = 0;
}
static int kv_has(const char *t, const char *key)
{
    int vl;
    return t && kv_find(t, key, &vl, NULL, NULL) != NULL;
}
static int kv_int(const char *t, const char *key, int def)
{
    char b[24];
    if (!kv_has(t, key)) return def;
    kv_get(t, key, b, sizeof b);
    return b[0] ? atoi_s(b) : def;
}

/* Sets key=value in a text buffer of capacity cap (replacing the line or
 * appending one). Keeps the file's line endings. */
static void kv_set(char *t, uint32_t *len, uint32_t cap, const char *key, const char *val)
{
    int crlf = strstr(t, "\r\n") != NULL;
    char line[400];
    int n = 0;
    for (const char *s = key; *s && n < 100; s++) line[n++] = *s;
    line[n++] = '=';
    for (const char *s = val; *s && n < 390; s++) line[n++] = *s;
    if (crlf) line[n++] = '\r';
    line[n++] = '\n';
    line[n] = 0;

    int vl;
    const char *ls, *le;
    const char *v = kv_find(t, key, &vl, &ls, &le);
    uint32_t start, end;
    if (v) { start = (uint32_t)(ls - t); end = (uint32_t)(le - t); }
    else {
        start = end = *len;
        if (*len && t[*len - 1] != '\n') {            /* missing final newline */
            if (*len + 2 >= cap) return;
            if (crlf) t[(*len)++] = '\r';
            t[(*len)++] = '\n';
            start = end = *len;
        }
    }
    uint32_t nl = (uint32_t)n;
    if (*len - (end - start) + nl + 1 > cap) return;
    memmove(t + start + nl, t + end, *len - end);
    memcpy(t + start, line, nl);
    *len = *len - (end - start) + nl;
    t[*len] = 0;
}

/* ---- models ------------------------------------------------------------ */

/* the built-in A4000.uae (image/config, embedded by gen-default-cfg.py) */
static const char *def_text_for(const char *file, const char *text)
{
    (void)file; (void)text;
    return bm_default_cfgs[0].text;
}

static int add_cfg(const char *file, const char *text, uint32_t len)
{
    int idx = ncfg;
    for (int i = 0; i < ncfg; i++) if (ieq(cfgs[i].file, file)) idx = i;
    if (idx == ncfg && ncfg >= CFG_MAX) return -1;
    cfg_t *c = &cfgs[idx];
    if (!c->text) c->text = bm_alloc(CFG_CAP);
    if (!c->text) return -1;
    if (len > CFG_CAP - 1024) len = CFG_CAP - 1024;
    memcpy(c->text, text, len);
    c->text[len] = 0;
    c->len = (uint32_t)strlen(c->text);
    scopy(c->file, file, sizeof c->file);
    if (idx == ncfg) ncfg++;
    return idx;
}

/* ---- Kickstart --------------------------------------------------------- */

/* "kick31" -> 40, "kick13" -> 34, "kick40068" -> 40 rev 68,
   FS-UAE "amiga-os-310-a1200" -> 40.  0: not such a name. */
static int kick_wanted(const char *stem, int *rev)
{
    *rev = 0;
    const char *d = NULL;
    if (ieqn(stem, "kick", 4)) d = stem + 4;
    else if (ieqn(stem, "amiga-os-", 9)) d = stem + 9;
    if (!d || !*d) return 0;
    char n[8]; int i = 0;
    while (d[i] >= '0' && d[i] <= '9' && i < 7) { n[i] = d[i]; i++; }
    n[i] = 0;
    if (!i) return 0;
    if (i == 5) { *rev = atoi_s(n + 2); n[2] = 0; return atoi_s(n); }
    static const struct { const char *s; int v; } map[] = {
        {"10",30},{"11",31},{"12",33},{"13",34},{"130",34},{"20",37},{"204",37},{"205",37},
        {"30",39},{"300",39},{"31",40},{"310",40},{"314",46},{"32",47},{"320",47},{"322",47},
    };
    for (unsigned k = 0; k < sizeof map / sizeof map[0]; k++) if (!strcmp(n, map[k].s)) return map[k].v;
    return 0;
}

static int model_default_ver(const char *text)
{
    char m[16];
    kv_get(text, "chipset_compatible", m, sizeof m);
    return (ieq(m, "A500") || ieq(m, "A500+") || ieq(m, "A1000") || ieq(m, "A2000")) ? 34 : 40;
}

#include "frf_kickname.h"
#include "frf_cdlist.h"
static const char *rom_name(int i) { return roms[i].file; }

/* Resolves a kickstart_rom_file value to the menu's choice. */
static int kick_resolve(const char *val, const char *text)
{
    char v[96];
    scopy(v, val, sizeof v);
    if (ieq(v, ":AROS") || ieq(v, "aros")) return -2;
    if (ieq(v, ":BUILTIN")) return -3;
    if (!v[0]) return -1;
    char st[64];
    stem_of(v, st, sizeof st);
    int same = kickname_find(v, rom_name, nrom); /* same file, else same stem */
    if (same >= 0) return same;
    int rev, want = kick_wanted(st, &rev);
    if (!want) return -2;
    int best = -1, bs = -1;
    for (int i = 0; i < nrom; i++) {
        if (roms[i].ver != want) continue;
        int sc = 1 + (rev && roms[i].rev == rev ? 2 : 0);
        if (sc > bs) bs = sc, best = i;
    }
    (void)text;
    return best >= 0 ? best : -2;
}

/* The ROM file that a choice ends up using (or -2 AROS, -3 built-in). */
static int kick_effective(int k, const char *text)
{
    if (k >= 0 && k < nrom) return k;
    if (k == -1) {
        int want = model_default_ver(text), best = -1;
        for (int i = 0; i < nrom; i++) if (roms[i].ver == want) { best = i; break; }
        if (best >= 0) return best;
        k = -2;
    }
    if (k == -2 && aros_idx >= 0) return -2;
    return -3;
}

/* ---- loading from the card --------------------------------------------- */

/* v1.39: rom.key from Amiga Forever, read once when amiga/rom is listed */
#include "frf_romkey.h"
static uint8_t *rom_key;
static uint32_t rom_key_len;
static int rom_key_cb(const bm_file_t *f, void *v)
{
    (void)v;
    if (f->is_dir || !ieq(f->name, "rom.key") || rom_key || !f->size || f->size > 65536u) return 0;
    rom_key = bm_alloc(f->size);
    if (rom_key && bm_fat_read(f, rom_key, f->size) == (int)f->size) rom_key_len = f->size;
    else { if (rom_key) bm_free(rom_key); rom_key = NULL; }
    return 0;
}

struct list_ctx { int what; };
static int rom_cb(const bm_file_t *f, void *v)
{
    (void)v;
    if (f->is_dir || nrom >= ROM_MAX) return 0;
    uint8_t h[512 + ROMKEY_MAGIC_LEN];
    int enc = 0;
    if (romkey_rom_size(f->size) && bm_fat_read(f, h, sizeof h) == (int)sizeof h && romkey_is_encrypted(h, sizeof h))
        enc = 1;                                  /* v1.39: Amiga Forever */
    else if (f->size != 262144u && f->size != 524288u && f->size != 1048576u && f->size != 2097152u) return 0;
    rom_t *r = &roms[nrom];
    memset(r, 0, sizeof *r);
    scopy(r->file, f->name, sizeof r->file);
    r->size = f->size;
    r->enc = enc;
    if (enc) {
        r->size = romkey_rom_size(f->size);
        for (int i = 0; i < 512; i++) h[i] = h[i + ROMKEY_MAGIC_LEN];
        romkey_decode(h, 512, 0, rom_key, rom_key_len);
        if (!rom_key_len || !romkey_looks_like_kick(h)) {
            kprintf("[BM-CFG] %s: Amiga Forever ROM, %s\n", r->file,
                    !rom_key_len ? "rom.key is missing in amiga/rom" : "rom.key does not fit");
            h[0] = 0;                             /* no header: the name decides below */
        }
    }
    if (enc || bm_fat_read(f, h, 512) == 512) {
        int norm = h[2] == 0x4e && h[3] == 0xf9;         /* 0x11114EF9 / 0x11144EF9 */
        int sw   = h[2] == 0xf9 && h[3] == 0x4e;         /* byte-swapped dump       */
        if (h[0] == 0x11 && norm) { r->ver = h[12] << 8 | h[13]; r->rev = h[14] << 8 | h[15]; }
        else if (h[1] == 0x11 && sw) { r->ver = h[13] << 8 | h[12]; r->rev = h[15] << 8 | h[14]; }
    }
    char st[64];
    stem_of(r->file, st, sizeof st);
    if (strstr(st, "aros")) r->aros = 1;
    if (!r->ver && !r->aros) {                   /* no header: trust the name */
        int rev;
        r->ver = kick_wanted(st, &rev);
        r->rev = rev;
    }
    nrom++;
    return 0;
}

static int cfg_cb(const bm_file_t *f, void *v)
{
    (void)v;
    int n = (int)strlen(f->name);
    if (f->is_dir || n < 5 || !ieq(f->name, "A4000.uae") || f->size > CFG_CAP - 1024) return 0;
    char *buf = bm_alloc(f->size + 1);
    if (!buf) return 1;
    int got = bm_fat_read(f, buf, f->size);
    if (got >= 0) { buf[got] = 0; add_cfg(f->name, buf, (uint32_t)got); }
    bm_free(buf);
    return ncfg >= CFG_MAX;
}

static uint8_t *load_file(const char *path, uint32_t *size)
{
    bm_file_t f;
    if (bm_fat_find(path, &f) || f.is_dir) return NULL;
    uint8_t *b = bm_alloc(f.size + 1);
    if (!b) return NULL;
    if (bm_fat_read(&f, b, f.size) != (int)f.size) { bm_free(b); return NULL; }
    b[f.size] = 0;
    *size = f.size;
    return b;
}

/* ---- values of a model ------------------------------------------------- */

static void sys_from_text(msys_t *s, const char *t)
{
    char v[96];
    kv_get(t, "kickstart_rom_file", v, sizeof v);
    s->kick = kick_resolve(v, t);
    kv_get(t, "chipset", v, sizeof v);
    s->ecs = v[0] && !ieq(v, "aga");
    kv_get(t, "ntsc", v, sizeof v);
    s->ntsc = ieq(v, "true") || ieq(v, "yes") || ieq(v, "1");
    int chip = kv_int(t, "chipmem_size", 4);        /* units of 512 KB */
    int slow = kv_int(t, "bogomem_size", 0);        /* units of 256 KB */
    int kb = chip * 512 + slow * 256;
    s->chip_kb = kb <= 512 ? 512 : kb <= 1024 ? 1024 : 2048;
    int z3 = kv_int(t, "z3mem_size", 0);
    int fast = kv_int(t, "a3000mem_size", 0) + kv_int(t, "mbresmem_size", 0);
    if (!z3 && fast) z3 = fast;                      /* mainboard RAM -> Z3 */
    s->z3_mb = z3 <= 0 ? 0 : z3 <= 16 ? 16 : z3 <= 32 ? 32 : z3 <= 64 ? 64 : z3 <= 128 ? 128 : z3 <= 256 ? 256 : 512;
    /* v1.91: Fast RAM is the most there is, or 8 MB of Zorro II and nothing else */
    s->z2_mb = !s->z3_mb && kv_int(t, "fastmem_size", 0) > 0 ? 8 : 0;
    if (!s->z2_mb) s->z3_mb = 128;
}

static void sys_to_text(const msys_t *s, cfg_t *c)
{
    char b[80];
    if (s->kick == -1) b[0] = 0;
    else if (s->kick == -2) scopy(b, ":AROS", sizeof b);
    else if (s->kick == -3) scopy(b, ":BUILTIN", sizeof b);
    else scopy(b, roms[s->kick].file, sizeof b);
    kv_set(c->text, &c->len, CFG_CAP, "kickstart_rom_file", b);
    char cur[16];
    kv_get(c->text, "chipset", cur, sizeof cur);
    if (s->ecs ? ieq(cur, "aga") || !cur[0] : !ieq(cur, "aga"))
        kv_set(c->text, &c->len, CFG_CAP, "chipset", s->ecs ? "ecs" : "aga");
    kv_set(c->text, &c->len, CFG_CAP, "ntsc", s->ntsc ? "true" : "false");
    itoa_s(b, s->chip_kb / 512);
    kv_set(c->text, &c->len, CFG_CAP, "chipmem_size", b);
    kv_set(c->text, &c->len, CFG_CAP, "bogomem_size", "0");
    itoa_s(b, s->z3_mb);
    kv_set(c->text, &c->len, CFG_CAP, "z3mem_size", b);
    if (kv_int(c->text, "fastmem_size", 0) != s->z2_mb) kv_set(c->text, &c->len, CFG_CAP, "fastmem_size", s->z2_mb ? "8" : "0");
    if (kv_int(c->text, "a3000mem_size", 0)) kv_set(c->text, &c->len, CFG_CAP, "a3000mem_size", "0");
}

static const char *const disp_keys[BMD_N] = {
    "bm_scanlines", "bm_scan_shape", "bm_crt_mask", "bm_look", "bm_size", "bm_scale",
    "bm_brightness", "bm_gamma", "bm_flicker_fixer", "bm_hdmi_volume", "bm_soft_h", "bm_soft_v",
    "bm_monitor",                                /* v1.58: F11 > Display > Monitor (issue #27) */
};

void bm_cfg_display_get(int v[BMD_N], int valid[BMD_N])
{
    const char *t = cur_cfg >= 0 ? cfgs[cur_cfg].text : NULL;
    for (int i = 0; i < BMD_N; i++) {
        valid[i] = kv_has(t, disp_keys[i]);
        v[i] = valid[i] ? kv_int(t, disp_keys[i], 0) : 0;
    }
}

/* ---- boot -------------------------------------------------------------- */

static uint8_t *rom_buf;

static int load_rom(int k)
{
    if (k == -2) {
        if (aros_pair_ext >= 0) {                     /* aros-ext + aros-rom */
            rom_buf = bm_alloc(1048576u);
            char p[96];
            uint32_t s1 = 0, s2 = 0;
            path2(p, sizeof p, "amiga/rom/", roms[aros_pair_ext].file);
            uint8_t *e = load_file(p, &s1);
            path2(p, sizeof p, "amiga/rom/", roms[aros_idx].file);
            uint8_t *m = load_file(p, &s2);
            if (rom_buf && e && m && s1 == 524288u && s2 == 524288u) {
                memcpy(rom_buf, e, 524288u);
                memcpy(rom_buf + 524288u, m, 524288u);
                bm_boot_rom = rom_buf;
                bm_boot_rom_size = 1048576u;
                scopy(boot_rom_desc, "AROS", sizeof boot_rom_desc);
            }
            if (e) bm_free(e);
            if (m) bm_free(m);
            return bm_boot_rom ? 0 : -1;
        }
        k = aros_idx;
    }
    if (k < 0 || k >= nrom) return -1;
    char p[96];
    path2(p, sizeof p, "amiga/rom/", roms[k].file);
    uint32_t sz = 0;
    rom_buf = load_file(p, &sz);
    if (!rom_buf) return -1;
    if (roms[k].enc) {                            /* v1.39: Amiga Forever - decoded here, in memory only */
        uint32_t rs = romkey_rom_size(sz);
        if (!rs || !rom_key_len || !romkey_is_encrypted(rom_buf, sz)) {
            kprintf("[BM-CFG] %s is an encrypted Amiga Forever ROM: copy rom.key from Amiga Forever into amiga/rom\n", roms[k].file);
            bm_free(rom_buf); rom_buf = NULL;
            return -1;
        }
        for (uint32_t i = 0; i < rs; i++) rom_buf[i] = rom_buf[i + ROMKEY_MAGIC_LEN];
        romkey_decode(rom_buf, rs, 0, rom_key, rom_key_len);
        if (!romkey_looks_like_kick(rom_buf)) {
            kprintf("[BM-CFG] %s: decoded with rom.key, but it is no Kickstart - the key does not fit\n", roms[k].file);
            bm_free(rom_buf); rom_buf = NULL;
            return -1;
        }
        kprintf("[BM-CFG] %s: Amiga Forever ROM decoded with rom.key\n", roms[k].file);
        sz = rs;
    }
    bm_boot_rom = rom_buf;
    bm_boot_rom_size = sz;
    scopy(boot_rom_desc, roms[k].file, sizeof boot_rom_desc);
    return 0;
}

/* HDMI refresh follows the video standard: PAL 50 Hz, NTSC 60 Hz. The Pi
   firmware sets the mode from config.txt (boot partition) before the kernel
   runs, so the line is rewritten there. Only CEA modes the image uses:
   1080p 31 <-> 16, 720p 19 <-> 4, 576p 18 <-> 480p 3 (v1.14). Returns 1 when config.txt was changed.
   Leaves partition 2 mounted again. */
static int hdmi_native = -1, hdmi_native_boot = -1;   /* Pi4000: 0 1080p, 1 the monitor's own resolution, 2 720p (v1.13), 4 automatic (v1.15, default) */
static int hdmi_auto_res = -1;   /* what Automatisch picked this boot - 0 1080p, 2 720p, 3 576p, 5 the monitor's own default (v1.19) */

/* v1.19: Automatisch - every monitor gets a picture first. A 50/60 Hz TV
   mode only when the monitor lists it itself (the EDID's CTA block, its
   video data block): 1080p when its panel is 1920x1080 or more and it
   lists 1080p50 (PAL) / 1080p60 (NTSC), else 720p, else 576p/480p. A
   monitor that lists none of them - a DVI one, an old PC monitor without
   50 Hz - gets what the firmware picks from its EDID itself (hdmi_group=0),
   as the Pi does with no card. -1 when the EDID cannot be read: then the
   mode in force stays, so a flaky read never flips it and restarts. */
static int edid_auto(int ntsc)
{
    extern int get_edid_block(uint32_t block, uint8_t *out);
    static uint8_t e[256];
    if (get_edid_block(0, e) || e[0] != 0 || e[1] != 0xff) return -1;
    int w = 0, h = 0;
    const uint8_t *d = e + 54;
    if (d[0] | d[1]) {
        w = d[2] | ((d[4] & 0xF0) << 4); h = d[5] | ((d[7] & 0xF0) << 4);
        if (d[17] & 0x80) h *= 2;
    }
    uint8_t vic[64]; int nv = 0;
    if (e[126] && get_edid_block(1, e + 128) == 0 && e[128] == 0x02) {      /* CTA extension */
        int end = e[130] >= 4 && e[130] <= 127 ? e[130] : 4;
        for (int o = 4; o < end; ) {
            int tag = e[128 + o] >> 5, l = e[128 + o] & 31;
            if (tag == 2)                                                    /* video data block */
                for (int i = 1; i <= l && o + i < end && nv < 64; i++) {
                    uint8_t v = e[128 + o + i];
                    vic[nv++] = (v >= 129 && v <= 192) ? (uint8_t)(v & 0x7f) : v;   /* bit 7: native */
                }
            o += 1 + l;
        }
    }
    int has1080 = 0, has720 = 0, has576 = 0;
    for (int i = 0; i < nv; i++) {
        if (vic[i] == (ntsc ? 16 : 31)) has1080 = 1;
        if (vic[i] == (ntsc ? 4 : 19))  has720 = 1;
        if (vic[i] == (ntsc ? 2 : 17) || vic[i] == (ntsc ? 3 : 18)) has576 = 1;
    }
    (void)has1080;                                  /* v1.20: Automatisch goes no higher than 720p */
    int r = has720 ? 2 : has576 ? 3 : 5;
    kprintf("[BM-CFG] Monitor: %dx%d, %d TV-Modi, %s %d Hz: %s\n", w, h, nv, ntsc ? "NTSC" : "PAL", ntsc ? 60 : 50,
            r == 0 ? "1080p" : r == 2 ? "720p" : r == 3 ? (ntsc ? "480p" : "576p") : "keiner - Monitor-Standard");
    return r;
}

/* v1.07: the monitor's own resolution, but at most 1920x1200 - Pi4000 (and
   gpu_mem=32) does not drive a 4K picture: with hdmi_group=0 the firmware
   took the 4K monitor's 3840x2160 and the Pi did not start. The EDID's
   preferred mode when it fits, else the biggest that fits, 50-76 Hz, not
   interlaced. Returns 0 with w/h/hz, -1 when nothing fits (then 1080p). */
static void edid_dtd(const uint8_t *d, int *bw, int *bh, int *bhz, int *first)
{
    uint32_t pclk = (uint32_t)(d[0] | (d[1] << 8)) * 10000u;
    if (!pclk) return;
    int w = d[2] | ((d[4] & 0xF0) << 4), hb = d[3] | ((d[4] & 0x0F) << 8);
    int h = d[5] | ((d[7] & 0xF0) << 4), vb = d[6] | ((d[7] & 0x0F) << 8);
    if (d[17] & 0x80) return;                                   /* interlaced */
    uint32_t tot = (uint32_t)(w + hb) * (uint32_t)(h + vb);
    int hz = tot ? (int)((pclk + tot / 2) / tot) : 0;
    if (w < 640 || h < 400 || w > 1920 || h > 1200 || hz < 49 || hz > 76) { *first = 0; return; }
    if (*first || w * h > *bw * *bh) { *bw = w; *bh = h; *bhz = hz; }
    if (*first) *first = 2;                                     /* the preferred one fits: keep it */
}
static int edid_pick(int *w, int *h, int *hz)
{
    extern int get_edid_block(uint32_t block, uint8_t *out);
    static uint8_t e[256];
    if (get_edid_block(0, e) || e[0] != 0 || e[1] != 0xff) return -1;
    int bw = 0, bh = 0, bhz = 0, first = 1;
    for (int i = 0; i < 4; i++) {
        edid_dtd(e + 54 + 18 * i, &bw, &bh, &bhz, &first);
        if (first == 2) break;
        first = 0;
    }
    if (first != 2 && e[126] && get_edid_block(1, e + 128) == 0 && e[128] == 0x02) {   /* CTA extension */
        for (int o = e[130]; o >= 4 && o + 18 <= 127; o += 18) edid_dtd(e + 128 + o, &bw, &bh, &bhz, &first);
    }
    if (!bw) return -1;
    *w = bw; *h = bh; *hz = bhz;
    return 0;
}

static int sync_hdmi(int ntsc)
{
#ifdef AGA_PI5
    return 0;                           /* the Pi 500's firmware ignores these settings */
#endif
    int changed = 0;
    bm_file_t f;
    if (bm_fat_mount(1) == 0 && bm_fat_find("config.txt", &f) == 0 && f.size < 12000u) {
        uint32_t cap = f.size + 512u, len = f.size;
        char *t = bm_alloc(cap);
        extern int aga_composite(void);
        int got = t && bm_fat_read(&f, t, f.size) == (int)f.size;
        if (got && aga_composite()) {
            /* 2W_Amiga: composite - the firmware's TV standard follows PAL/NTSC
               the way the HDMI mode does below: sdtv_mode 18 PAL 288p <-> 16
               NTSC 240p (2 <-> 0 when interlaced). The HDMI lines stay as
               they are for the day HDMI is plugged in again. */
            t[len] = 0;
            int sd = kv_int(t, "sdtv_mode", -1);
            int want_sd = (sd & 16) | (ntsc ? 0 : 2);
            if (sd >= 0 && want_sd != sd) {
                char b[12];
                itoa_s(b, want_sd);
                kv_set(t, &len, cap, "sdtv_mode", b);
                if (bm_fat_rewrite(&f, t, len) == 0) {
                    changed = 1;
                    kprintf("[BM-CFG] config.txt: sdtv_mode %d -> %d (%s)\n", sd, want_sd, ntsc ? "NTSC" : "PAL");
                }
            }
        } else if (got) {
            t[len] = 0;
            int grp = kv_int(t, "hdmi_group", 0), mode = kv_int(t, "hdmi_mode", 0);
            char cvt[40] = "", want_cvt[40] = "";
            kv_get(t, "hdmi_cvt", cvt, sizeof cvt);
            /* native: the old hdmi_group=0, or group 2 mode 87 with hdmi_cvt (v1.07) */
            int is_native = grp == 0 || (grp == 2 && mode == 87);
            int is_720 = grp == 1 && (mode == 19 || mode == 4);
            int is_576 = grp == 1 && (mode == 17 || mode == 18 || mode == 2 || mode == 3);
            char pm[16];
            kv_get(t, "pi4000_hdmi", pm, sizeof pm);              /* v1.15: the menu's choice; none = Automatisch */
            if (hdmi_native < 0)
                hdmi_native = hdmi_native_boot = ieq(pm, "1080p") ? 0 : ieq(pm, "monitor") ? 1 : ieq(pm, "720p") ? 2
                                              : (!pm[0] && is_native) ? 1 : 4;
            if (hdmi_native == 4) {
                int r = edid_auto(ntsc);
                if (r < 0) r = grp == 0 ? 5 : is_720 ? 2 : is_576 ? 3 : 0;   /* no EDID: keep what runs */
                hdmi_auto_res = r;
            }
            int want_grp = 1, want_mode;
            if (hdmi_native == 1) {
                int w = 0, h = 0, hz = 0;
                if (edid_pick(&w, &h, &hz) == 0 && !((w == 1920 && h == 1080) || (w == 1280 && h == 720))) {
                    hz = ntsc ? 60 : 50;               /* v1.09: PAL is 50 Hz on HDMI too, whatever the monitor prefers */
                    char *q = want_cvt;
                    itoa_s(q, w); q += strlen(q); *q++ = ' ';
                    itoa_s(q, h); q += strlen(q); *q++ = ' ';
                    itoa_s(q, hz); q += strlen(q);
                    const char *tail = w >= 1600 ? " 0 0 0 1" : " 0 0 0 0";   /* reduced blanking for the big ones */
                    while (*tail) *q++ = *tail++;
                    *q = 0;
                    want_grp = 2;
                    kprintf("[BM-CFG] Monitor-Aufloesung: %dx%d %d Hz\n", w, h, hz);
                } else {
                    kprintf("[BM-CFG] Monitor-Aufloesung: %s - 1080p\n", w ? "1080p/720p oder mehr als 1920x1200" : "kein EDID");
                }
            }
            if (want_grp == 2) want_mode = 87;
            else if (hdmi_native == 4 && hdmi_auto_res == 5) { want_grp = 0; want_mode = mode; }   /* v1.19: the firmware's own pick */
            else if (hdmi_native == 4 && hdmi_auto_res == 3) want_mode = ntsc ? 3 : 18;   /* 480p 60 / 576p 50 Hz, 16:9 */
            else if (hdmi_native == 2 || (hdmi_native == 4 && hdmi_auto_res == 2)) want_mode = ntsc ? 4 : 19;   /* 720p 60 / 50 Hz */
            else want_mode = ntsc ? 16 : 31;                         /* 1080p 60 / 50 Hz */
            int cvt_bad = want_grp == 2 && strcmp(cvt, want_cvt) != 0;
            const char *want_pm = hdmi_native == 0 ? "1080p" : hdmi_native == 1 ? "monitor" : hdmi_native == 2 ? "720p" : "auto";
            {   /* v1.20: Automatisch at most 720p - also what the firmware picks itself
                   (hdmi_group=0): pixel clock up to 720p's 74.25 MHz; the fixed
                   choices up to 1080p's (162 MHz: never 4K) */
                const char *want_lim = hdmi_native == 4 ? "75000000" : "162000000";
                char lim[16];
                kv_get(t, "hdmi_pixel_freq_limit", lim, sizeof lim);
                if (strcmp(lim, want_lim) != 0) {
                    kv_set(t, &len, cap, "hdmi_pixel_freq_limit", want_lim);
                    if (want_grp == 0) cvt_bad = 1;                  /* the firmware's own pick changes: restart */
                    else if (want_grp == grp && want_mode == mode && !cvt_bad && bm_fat_rewrite(&f, t, len) == 0)
                        kprintf("[BM-CFG] config.txt: hdmi_pixel_freq_limit=%s\n", want_lim);
                }
            }
            if (!ieq(pm, want_pm)) {                               /* the choice itself: no restart for it */
                kv_set(t, &len, cap, "pi4000_hdmi", want_pm);
                if (want_grp == grp && want_mode == mode && !cvt_bad && bm_fat_rewrite(&f, t, len) == 0)
                    kprintf("[BM-CFG] config.txt: pi4000_hdmi=%s\n", want_pm);
            }
            if (want_grp != grp || want_mode != mode || cvt_bad) {
                char b[12];
                itoa_s(b, want_grp); kv_set(t, &len, cap, "hdmi_group", b);
                itoa_s(b, want_mode); kv_set(t, &len, cap, "hdmi_mode", b);
                if (want_grp == 2) kv_set(t, &len, cap, "hdmi_cvt", want_cvt);
                if (bm_fat_rewrite(&f, t, len) == 0) {
                    changed = 1;
                    kprintf("[BM-CFG] config.txt: hdmi_group %d/mode %d -> %d/%d%s%s\n", grp, mode, want_grp, want_mode,
                            want_grp == 2 ? ", hdmi_cvt " : "", want_grp == 2 ? want_cvt : "");
                }
            }
        }
        if (t) bm_free(t);
    }
    bm_fat_mount(2);
    return changed;
}

#include "bm_quick.h"

/* a real floppy drive on a Greaseweazle in place of DF0 or DF1 (F11 -> Drives,
   bm-amiga.ini realfloppy=); -1 none. Taken over at the start. */
static int real_flp = -1, real_flp_boot = -1;
int  bm_osd_realflp(void) { return real_flp; }
int  bm_osd_realflp_boot(void) { return real_flp_boot; }
void bm_osd_realflp_step(int dir) { real_flp = (real_flp + 1 + dir + 3) % 3 - 1; }
/* ... and whether the Amiga may write to it (realfloppy_write=), off by default. Taken over at the start too:
   the adapter's port is set for it then (a DrawBridge holds the bytes back with CTS while it writes) */
static int real_flpw, real_flpw_boot;
int  bm_osd_realflpw(void) { return real_flpw; }
int  bm_osd_realflpw_boot(void) { return real_flpw_boot; }
void bm_osd_realflpw_step(int dir) { (void)dir; real_flpw = !real_flpw; }

/* the USB sockets that are to be the Amiga's (bm_usbown.h, bm-amiga.ini
   usbamiga=), as they were asked for: what the board can do of it is the USB
   driver's business (frf_usb_own.c, Pi 3). */
volatile uint32_t bm_usb_own_want;

static volatile int first_start_pending;   /* v0.91: no data partition - made in bm_cfg_boot_late, on screen */

/* v0.91: Pi4000's own files live in amiga/sys - amiga/ holds only folders */
int bm_sys_dir(void)
{
    bm_file_t d;
    if (!bm_fat_find("amiga/sys", &d)) return 0;
    return bm_fat_create("amiga", "sys", 1, &d);
}
/* v1.33: amiga/dat holds Pi4000's settings, amiga/sys only log.txt - so
   amiga/sys can be on the network (bm_smb.c) without the WLAN passwords */
int bm_dat_dir(void)
{
    bm_file_t d;
    if (!bm_fat_find("amiga/dat", &d)) return 0;
    return bm_fat_create("amiga", "dat", 1, &d);
}
/* older cards: the files from amiga/ (before v0.91) or amiga/sys (before
   v1.33) into amiga/dat, log.txt into amiga/sys */
static void sys_migrate(void)
{
    static const char *const nm[] = { "bm-amiga.ini", "uhr.txt", "monitor.txt", "bluetooth.txt", "wlan.txt", "log.txt" };
    for (unsigned i = 0; i < sizeof nm / sizeof nm[0]; i++) {
        int log = !strcmp(nm[i], "log.txt");
        const char *dir = log ? "amiga/sys" : "amiga/dat";
        static const char *const from_dirs[2] = { "amiga/", "amiga/sys/" };
        for (int k = 0; k < 2; k++) {
            char from[48], to[48];
            bm_file_t f;
            if (log && k == 1) continue;
            strcpy(from, from_dirs[k]); strcat(from, nm[i]);
            strcpy(to, dir); strcat(to, "/"); strcat(to, nm[i]);
            if (bm_fat_find(from, &f) || !bm_fat_find(to, &f)) continue;
            if ((log ? bm_sys_dir() : bm_dat_dir()) || bm_fat_rename(from, dir, nm[i]))
                kprintf("[BM-CFG] %s: not moved to %s\n", from, dir);
            else kprintf("[BM-CFG] %s -> %s\n", from, dir);
        }
    }
}

/* ---- the menu's languages from amiga/sys/lang (bm_lang.h) ---------------- */
static void *lang_alloc(uint32_t n) { return bm_alloc(n); }
static void lang_release(void *p) { bm_free(p); }
/* 0 kept, else why not. One of the same code is replaced: a file goes before what the kernel has */
static int lang_add(const char *code, const char *t, uint32_t len)
{
    struct bm_lang n;
    memset(&n, 0, sizeof n);
    scopy(n.code, code, sizeof n.code);
    if (bm_lang_parse(&n, t, len, 0, lang_alloc, lang_release)) return 1;
    if (!n.name[0]) scopy(n.name, code, sizeof n.name);
    int k = 0;
    while (k < nlangs && strcmp(langs[k].code, code)) k++;
    if (!n.n || k == BM_LANG_FILES) { lang_release(n.text); lang_release(n.slot); return 2; }       /* no text in it, or all places taken */
    if (k < nlangs) { lang_release(langs[k].text); lang_release(langs[k].slot); } else nlangs++;
    langs[k] = n;
    return 0;
}
static int lang_cb(const bm_file_t *f, void *ctx)
{
    (void)ctx;
    size_t n = strlen(f->name);
    if (f->is_dir || f->name[0] == '.' || f->name[0] == '_' || n < 5 || n > 4 + 15 || !f->size || f->size > BM_LANG_MAXFILE) return 0;
    if (!ieq(f->name + n - 4, ".txt")) return 0;
    char code[16];
    for (size_t i = 0; i < n - 4; i++) code[i] = lc(f->name[i]);
    code[n - 4] = 0;
    if (!strcmp(code, "en") || !strcmp(code, "de")) return 0;                        /* those are built in */
    char path[48] = "amiga/sys/lang/";
    strcat(path, f->name);
    uint32_t sz = 0;
    uint8_t *t = load_file(path, &sz);
    if (!t) return 0;
    int r = lang_add(code, (const char *)t, sz);
    bm_free(t);
    kprintf("[BM-CFG] %s: %s\n", path, r == 1 ? "out of memory" : r ? "no texts in it, or too many languages" : "a language for the menu");
    return 0;
}
static void lang_load(void)
{
    static int done;
    if (done) return;
    done = 1;
    for (unsigned i = 0; i < sizeof bm_lang_files / sizeof *bm_lang_files; i++) lang_add(bm_lang_files[i].code, bm_lang_files[i].text, (uint32_t)strlen(bm_lang_files[i].text));
    bm_fat_list("amiga/sys/lang", lang_cb, NULL);
}
static void lang_pick(const char *c)          /* bm-amiga.ini lang= */
{
    int k;
    if (c[0]) { strncpy(lang_want, c, sizeof lang_want - 1); lang_want[sizeof lang_want - 1] = 0; }
    for (k = 0; lang_want[k]; k++) if (lang_want[k] >= 'A' && lang_want[k] <= 'Z') lang_want[k] += 32;
    lang_sel = !strcmp(lang_want, "de");
    for (k = 0; k < nlangs; k++) if (!strcmp(lang_want, langs[k].code)) lang_sel = 2 + k;
}
/* the data partition is there: clock, bm-amiga.ini, configs, ROMs */
static void card_load(void)
{
    sd_ok = 1;
    sys_migrate();
    {   /* v1.42: the CD images' folder, on cards made before it */
        bm_file_t d;
        if (bm_fat_find("amiga/iso", &d) && !bm_fat_find("amiga", &d) && d.is_dir &&
            !bm_fat_create("amiga", "iso", 1, &d))
            kprintf("[BM-CFG] amiga/iso angelegt\n");
        if (bm_fat_find("amiga/fs", &d) && !bm_fat_find("amiga", &d) && d.is_dir)      /* v2.07: file systems for plain images */
            (void)bm_fat_create("amiga", "fs", 1, &d);
    }
    { extern void bm_rtc_boot(void); bm_rtc_boot(); }   /* the Amiga's clock goes on */
    lang_load();                                        /* before bm-amiga.ini says which one */
    uint32_t n = 0;
    uint8_t *ini = load_file("amiga/dat/bm-amiga.ini", &n);
    if (ini) {
        ini_text = bm_alloc(INI_CAP);
        if (ini_text) {
            if (n > INI_CAP - 1000) n = INI_CAP - 1000;   /* v1.76: was 3000 - the controller setups need room */
            memcpy(ini_text, ini, n);
            ini_text[n] = 0;
            ini_len = n;
        }
        bm_free(ini);
        char c[64];
        kv_get(ini_text, "lang", c, sizeof c);
        lang_pick(c);
        kv_get(ini_text, "pause", c, sizeof c);
        if (c[0]) pause_on = !(ieq(c, "off") || ieq(c, "0") || ieq(c, "false"));
        kv_get(ini_text, "audio", c, sizeof c);
        if (c[0]) { audio_usb = ieq(c, "usb"); audio_jack = !ieq(c, "hdmi") && !audio_usb; audio_chosen = 1; }
#ifdef AGA_PI5
        audio_jack = 0;                 /* the Pi 500 has no jack */
#endif
        {   static const char *const k[18] = { "pad_fire", "pad_fire2", "pad_up", "pad_auto", "pad_rate", "pad_port", "kb_auto", "pad_menu",
                                                 "pad_cd32", "pad_green", "pad_yellow", "pad_rew", "pad_ffw", "pad_play", "pad_l2", "pad_r2", "pad_select", "pad_home" };
            volatile int *v[18] = { &bm_pad_fire, &bm_pad_fire2, &bm_pad_up, &bm_pad_auto, &bm_pad_rate, &bm_pad_port1, &bm_kb_auto, &bm_pad_menu,
                                      &bm_pad_cd32, &bm_pad_green, &bm_pad_yellow, &bm_pad_rew, &bm_pad_ffw, &bm_pad_play, &bm_pad_l2, &bm_pad_r2, &bm_pad_sel, &bm_pad_home };
            for (int i = 0; i < 18; i++) {
                kv_get(ini_text, k[i], c, sizeof c);
                if (!c[0]) continue;
                int n = 0;
                for (int j = 0; c[j] >= '0' && c[j] <= '9'; j++) n = n * 10 + (c[j] - '0');
                if (i == 5) n = ieq(c, "1") || ieq(c, "port1");
                if (i == 6 || i == 8) n = ieq(c, "on") || ieq(c, "1");
                *v[i] = n > 32 ? 0 : n;
            }
            if (bm_pad_rate > 2) bm_pad_rate = 1;
            pm_load();
            pp_load();
        }
        kv_get(ini_text, "rctrl", c, sizeof c);
        bm_rctrl_ramiga = ieq(c, "amiga");
        kv_get(ini_text, "filter", c, sizeof c);
        afilter = ieq(c, "a500") ? 1 : ieq(c, "a1200") || ieq(c, "led") ? 2 : 0;
        kv_get(ini_text, "cdmusic", c, sizeof c);       /* v1.68 */
        if (c[0] >= '0' && c[0] <= '9') { int v = 0; for (int j = 0; c[j] >= '0' && c[j] <= '9' && j < 3; j++) v = v * 10 + (c[j] - '0');
                    cdmusic_vol = v > 100 ? 100 : v / 10 * 10; }
        kv_get(ini_text, "floppysound", c, sizeof c);   /* v1.67 */
        if (c[0]) { int v = 0; for (int j = 0; c[j] >= '0' && c[j] <= '9' && j < 3; j++) v = v * 10 + (c[j] - '0');
                    floppy_vol = v > 100 ? 100 : v / 10 * 10; }
        for (int i = 0; i < 2; i++) {
            kv_get(ini_text, i ? "stereodelay" : "pseudostereo", c, sizeof c);
            if (!c[0]) continue;
            int n = 0;
            for (int j = 0; j < 3 && c[j] >= '0' && c[j] <= '9'; j++) n = n * 10 + (c[j] - '0');
            if (i) pseudo_ms = n < 1 ? 1 : n > 23 ? 23 : n;
            else   pseudo_pct = n > 100 ? 100 : n;
        }
        kv_get(ini_text, "stereo", c, sizeof c);
        if (c[0] >= '0' && c[0] <= '4') stereo_i = c[0] - '0';
        kv_get(ini_text, "maus", c, sizeof c);
        if (c[0]) { int v = 0; for (int j = 0; c[j] >= '0' && c[j] <= '9'; j++) v = v * 10 + (c[j] - '0');
                    if (v >= 25 && v <= 300) bm_mouse_pct = v; }
        kv_get(ini_text, "realfloppy", c, sizeof c);
        real_flp = real_flp_boot = ieq(c, "df0") ? 0 : ieq(c, "df1") ? 1 : -1;
        kv_get(ini_text, "realfloppy_write", c, sizeof c);
        real_flpw = real_flpw_boot = ieq(c, "on");
        kv_get(ini_text, "turbo", c, sizeof c);
        if (c[0]) floppy_turbo = !(ieq(c, "off") || ieq(c, "0") || ieq(c, "false"));
        kv_get(ini_text, "bluetooth", c, sizeof c);   /* Pi4000: off = radio and UART0 left alone */
        if (c[0]) { extern volatile int bm_bt_enable; bm_bt_enable = !(ieq(c, "off") || ieq(c, "0") || ieq(c, "false")); }
        kv_get(ini_text, "cd0auto", c, sizeof c);    /* v1.47: the driver mounts CD0 itself */
        { extern volatile int bm_cd_auto; bm_cd_auto = ieq(c, "on") || ieq(c, "an") || ieq(c, "1"); }
        kv_get(ini_text, "identify", c, sizeof c);   /* what Amiga software takes Pi4000 for */
        fakeid = ieq(c, "uae");
        kv_get(ini_text, "amiganet", c, sizeof c);   /* v1.47: lan = the Amiga's own address in the home network */
        { extern volatile int bm_anet_lan; bm_anet_lan = ieq(c, "lan"); }
        c[0] = 0;
        kv_get(ini_text, "lan", c, sizeof c);        /* v2.05: the network socket, on unless it says off */
        { extern volatile int bm_lan_on; bm_lan_on = !ieq(c, "off"); }
        kv_get(ini_text, "gpiojoy", c, sizeof c);     /* v1.57: Atari joysticks on GPIO (bm_gpio_joy.c, PR #33) */
        {
            int v = (c[0] == '1' || c[0] == '2') && !c[1] ? c[0] - '0' : 0;
#ifdef BM_GPIO_JOY
            extern volatile int bm_gpio_joy_req;
            bm_gpio_joy_req = v;
            extern char bm_gpio_joy_pins[64];         /* v2.08: bmc64, retropie or numbers (#113) */
            kv_get(ini_text, "gpiojoypins", bm_gpio_joy_pins, sizeof bm_gpio_joy_pins);
#else
            if (v) kprintf("[BM-CFG] gpiojoy=%d: GPIO joysticks are not there on the Pi 3 - ignored\n", v);
#endif
        }
        kv_get(ini_text, "usbauto", c, sizeof c);     /* v1.57: mount a USB stick when plugged in */
        { extern volatile int bm_usb_auto; bm_usb_auto = ieq(c, "on") || ieq(c, "an") || ieq(c, "1"); }
        kv_get(ini_text, "rtg32", c, sizeof c);       /* v2.06: the 32-bit modes of the graphics card */
        { extern volatile int bm_rtg32; bm_rtg32 = ieq(c, "argb") ? 1 : ieq(c, "bgra") ? 2 : 0; }
        kv_get(ini_text, "usbamiga", c, sizeof c);    /* USB sockets for the Amiga */
        bm_usb_own_want = usbown_parse(c);
        kv_get(ini_text, "log", c, sizeof c);         /* v1.94: F11 -> System -> Log; not there: log.txt decides */
        { extern volatile int bm_log_want; if (c[0]) bm_log_want = ieq(c, "on") || ieq(c, "an") || ieq(c, "1"); }
        kv_get(ini_text, "smoothscroll", c, sizeof c);   /* v1.75: the Amiga follows the display (bm_follow.h); v1.81: hdmi = the other way round */
        { extern volatile int bm_follow_on; bm_follow_on = ieq(c, "hdmi") ? 2 : ieq(c, "on") || ieq(c, "an") || ieq(c, "1");
#ifdef AGA_PI5
          if (bm_follow_on == 2) bm_follow_on = 1;       /* the Pi 500's HDMI timing is not ours to change */
#endif
          if (bm_follow_on) kprintf("[BM-CFG] smooth scrolling: %s\n", bm_follow_on == 2 ? "HDMI follows the Amiga (lockstep)" : "the Amiga follows the display"); }
        kv_get(ini_text, "chipspeed", c, sizeof c);   /* v1.52 */
        __atomic_store_n(&bm_chip_state, ieq(c, "fast") || ieq(c, "schnell"), __ATOMIC_RELAXED);
        if ((bm_chip_read() & CHIP_FAST)) kprintf("[BM-CFG] Chip RAM speed: fast (not held to 7 MHz)\n");
        kv_get(ini_text, "cpu", c, sizeof c);
        for (int i = 0; c[0] && i < NCPUSPEED; i++)
            if (ieq(c, cpu_speeds[i].key)) cpu_speed_apply(i);
        int cpu_speed_i = bm_cpu_speed_get(NULL);
        if (cpu_speed_i) kprintf("[BM-CFG] CPU speed %s (%u instructions a second)\n", cpu_speeds[cpu_speed_i].name, cpu_speeds[cpu_speed_i].ips);
        kv_get(ini_text, "takt", c, sizeof c);
        if (c[0]) {
            int v = 0;
            for (int i = 0; c[i] >= '0' && c[i] <= '9'; i++) v = v * 10 + (c[i] - '0');
            if (v >= 60 && v <= 100) { pi_clock_pct = v - v % 10; if (pi_clock_pct != 100) pi_clock_req = 1; }
        }
    }
    {   /* v0.87: the welcome window - v1.06: only on the very first start,
           the one that made the data partition (willkommen=aus still wins) */
        char c[16];
        extern volatile uint32_t bm_first_start_mb, bm_data_mb;
        extern int bm_fat_space(uint64_t *total, uint64_t *freeb);
        uint64_t tot = 0, fr = 0;
        bm_fat_space(&tot, &fr);
        uint32_t mb = (uint32_t)(tot >> 20);
        bm_data_mb = mb ? mb : 1u;
        kv_get(ini_text ? ini_text : "", "willkommen", c, sizeof c);
        if (first_start_pending && !ieq(c, "aus")) bm_first_start_mb = bm_data_mb;
    }
    /* files on the card replace the built-in texts of the same name */
    bm_fat_list("amiga/config", cfg_cb, NULL);
    bm_fat_list("amiga/rom", rom_key_cb, NULL);   /* v1.39: rom.key first */
    bm_fat_list("amiga/rom", rom_cb, NULL);
    for (int i = 0; i < nrom; i++) {
        if (!roms[i].aros) continue;
        char st[64];
        stem_of(roms[i].file, st, sizeof st);
        if (strstr(st, "ext")) { if (aros_pair_ext < 0) aros_pair_ext = i; }
        else if (aros_idx < 0) aros_idx = i;
    }
    if (aros_pair_ext >= 0 && (aros_idx < 0 || roms[aros_idx].size != 524288u)) aros_pair_ext = -1;
    kprintf("[BM-CFG] %d ROM(s) on the card\n", nrom);
}

void bm_cfg_boot(void)
{
    /* the built-in models are always there */
    for (int i = 0; i < NDEF; i++)
        add_cfg(bm_default_cfgs[i].name, bm_default_cfgs[i].text, (uint32_t)strlen(bm_default_cfgs[i].text));

    /* one machine: an A4000 (68040, AGA) - amiga/config/A4000.uae */
    char want[64] = "A4000.uae";
    frf_boot_progress(10);
    int rc_sd = bm_sd_init(), rc_fat = rc_sd ? 0 : bm_fat_mount(2);
    if (!rc_sd && rc_fat == -2) {                /* first start: no data partition yet */
        /* v0.91: made later (bm_cfg_boot_late), once the start picture is
           up and can show it; until then the built-in A4000 and its ROM */
        kprintf("[BM-CFG] first start: the data partition comes once the picture is up\n");
        first_start_pending = 1;
    }
    sd_err = rc_sd ? rc_sd : rc_fat ? -100 + rc_fat : 0;
    if (!rc_sd && !rc_fat) {
        card_load();
    } else {
        kprintf("[BM-CFG] no SD access (%d) - built-in A4000 settings\n", sd_err);
    }
    /* Resolve LEDs before secondary cores start, even without an INI.
       Share the locked mailbox read with default audio selection. */
    extern uint32_t frf_get_board_revision(void);
    uint32_t rev = 0;
#if defined(AGA_PI3) || defined(AGA_PI5)
    if (!audio_chosen)
#endif
        rev = frf_get_board_revision();
    {
        extern void bm_led_configure(uint32_t, int, int, int, int);
        extern volatile int bm_led_active_low, bm_led_power_dim;
        static const char *const keys[] = { "led_power", "led_disk", "led_wlan", "led_floppy" };
        char c[32];
        int pins[4];
        for (int i = 0; i < 4; i++) {
            kv_get(ini_text, keys[i], c, sizeof c);
            int v = -1;
            if (!i && (!kv_has(ini_text, keys[i]) || ieq(c, "auto"))) v = -2;
            else if (c[0] >= '0' && c[0] <= '9') {
                v = 0;
                for (const char *q = c; *q >= '0' && *q <= '9' && v < 100; q++)
                    v = v * 10 + (*q - '0');
            }
            pins[i] = v;
        }
        bm_led_configure(rev, pins[0], pins[1], pins[2], pins[3]);
        kv_get(ini_text, "led_active_low", c, sizeof c);
        bm_led_active_low = ieq(c, "on") || ieq(c, "an") || ieq(c, "1") || ieq(c, "yes");
        kv_get(ini_text, "led_power_dim", c, sizeof c);
        bm_led_power_dim = !(ieq(c, "off") || ieq(c, "aus") || ieq(c, "0") || ieq(c, "no"));
    }
    if (!audio_chosen) {
        /* 2W_Amiga: no output saved yet. On composite the TV has no HDMI
           sound: a USB sound card (used once one is found). A Zero 2 W has
           no headphone jack: HDMI. The Pi 3 keeps the jack. */
        extern int aga_composite(void);
        int zero2w = (rev & (1u << 23)) && ((rev >> 4) & 0xffu) == 0x12u;
        if (aga_composite()) { audio_usb = 1; audio_jack = 0; }
        else if (zero2w)     { audio_jack = 0; }
        kprintf("[BM-CFG] sound output (default): %s\n", audio_usb ? "USB" : audio_jack ? "jack" : "HDMI");
    }

    cur_cfg = -1;
    for (int i = 0; i < ncfg; i++) if (ieq(cfgs[i].file, want)) cur_cfg = i;

    if (cur_cfg < 0) cur_cfg = 0;
    sel_cfg = cur_cfg;
    sys_from_text(&msys, cfgs[cur_cfg].text);
    msys_boot = msys;
    if (sd_ok && sync_hdmi(msys.ntsc)) {
        kprintf("[BM-CFG] HDMI refresh changed for %s - restarting\n", msys.ntsc ? "NTSC" : "PAL");
        bm_pi_reboot();
    }
    if (sd_ok) quick_start();

    bm_boot_chip_bytes = (uint32_t)msys.chip_kb << 10;
    bm_boot_ntsc = msys.ntsc;
    bm_boot_ecs = msys.ecs;
    /* Pi4000: the most there is, always - a 128 MB Zorro III board, and
       Emu68 adds the Pi's spare memory on top. v1.91: or 8 MB of Zorro II
       alone, for programs that only know 24-bit addresses. */
    if (!msys.z2_mb) msys.z3_mb = msys_boot.z3_mb = 128;
    bm_boot_z3_mb = (uint32_t)msys.z3_mb;             /* 0 with the Zorro II card */
    bm_boot_z2_mb = (uint32_t)msys.z2_mb;
    bm_boot_fakeid = (uint32_t)fakeid;
    if (fakeid) kprintf("[BM-CFG] compatibility: UAE\n");

    frf_boot_progress(15);
    int eff = kick_effective(msys.kick, cfgs[cur_cfg].text);
    {   /* v1.33: why this Kickstart - the setting, the choice, the ROMs seen */
        char kv[96];
        kv_get(cfgs[cur_cfg].text, "kickstart_rom_file", kv, sizeof kv);
        kprintf("[BM-CFG] kickstart_rom_file=\"%s\" -> choice %d, used %d; ROMs:", kv, msys.kick, eff);
        for (int i = 0; i < nrom; i++) kprintf(" %s(v%d%s)", roms[i].file, roms[i].ver, roms[i].aros ? ",AROS" : "");
        kprintf("\n");
    }
    if (sd_ok && eff != -3 && load_rom(eff) != 0)
        kprintf("[BM-CFG] Kickstart could not be loaded - built-in ROM\n");
    if (!bm_boot_rom) scopy(boot_rom_desc, "built-in", sizeof boot_rom_desc);
    frf_boot_progress(20);

    kprintf("[BM-CFG] %s: Kickstart %s, %s, %s, chip %d KB, Z2 %d MB, Z3 %d MB\n",
            cfgs[cur_cfg].file, boot_rom_desc, msys.ecs ? "ECS" : "AGA",
            msys.ntsc ? "NTSC" : "PAL", msys.chip_kb, msys.z2_mb, msys.z3_mb);
}

/* ---- floppies --------------------------------------------------------- */

#define FLP_MAX 8192        /* of one folder (#84); the room for them grows as they come */
#define NAME_N  (int)sizeof(((bm_file_t *)0)->name)     /* a name as bm_fat.c gives it (#77: 64 here cut long ones) */
#define PATH_N  256                                     /* a whole path in the lists, the .uae and the drives */
typedef struct { char name[NAME_N]; uint8_t dir; } flp_ent_t;
static flp_ent_t *flp;
static int    nflp, flp_room;
static char   flp_dir[PATH_N] = "amiga/adf";
static int    flp_hdf;                      /* browsing amiga/hdf (DH0/DH1) */
static uint8_t *flp_buf;                    /* one image, 1.76 MB */
static char   drv_path[4][PATH_N];             /* what is in DF0..DF3, for the .uae */

static int is_ipf(const char *n)
{
    int l = (int)strlen(n);
    return l > 4 && ieq(n + l - 4, ".ipf");
}

static int is_adf(const char *n)
{
    int l = (int)strlen(n);
    return l > 4 && ieq(n + l - 4, ".adf");
}

#include "bm_floppy_zip.h"
static char flp_zip[PATH_N];       /* parent directory remains in flp_dir */
int bm_flp_in_zip(void) { return flp_zip[0] != 0; }

static int flp_more(void)
{
    int n = flp ? flp_room * 2 : 256;
    if (n > FLP_MAX) return -1;
    flp_ent_t *p = bm_alloc((uint32_t)n * sizeof *p);
    if (!p) return -1;
    if (flp) { memcpy(p, flp, (uint32_t)nflp * sizeof *p); bm_free(flp); }
    flp = p; flp_room = n;
    return 0;
}

/* what Windows keeps on every stick */
static int usb_pc_folder(const char *n) { return n[0] == '$' || ieq(n, "System Volume Information"); }
/* v2.05: the USB stick has a file system we can read (not on the Pi 3) */
static int usb_there(void) { return bm_usb_host && bm_usb.state == BM_USB_READY && !bm_usb_fs(); }

static int flp_cb(const bm_file_t *f, void *v)
{
    int vol = v != NULL;                        /* listing amiga/hdd: folders are drives */
    if (nflp >= flp_room && flp_more()) { kprintf("[BM-CFG] %s: only the first %d entries are listed\n", flp_dir, nflp); return 1; }
    if (f->name[0] == '_' || f->name[0] == '.') return 0;   /* _info.txt, hidden */
    if (f->is_dir && usb_pc_folder(f->name)) return 0;
    if (vol) {
        if (!f->is_dir) return 0;
        scopy(flp[nflp].name, f->name, sizeof flp[0].name);
        flp[nflp].dir = 2;
        nflp++;
        return 0;
    }
    if (flp_hdf && f->is_dir) return 0;         /* like BMCA: images at the top only */
    if (!f->is_dir && flp_hdf) {
        int l = (int)strlen(f->name);
        if (l < 5 || !ieq(f->name + l - 4, ".hdf") || f->size < 64u * 512u) return 0;
    } else if (!f->is_dir && !is_zip(f->name) && (is_ipf(f->name) ? f->size > 1802240u :
               (!is_adf(f->name) || (f->size != 901120u && f->size != 1802240u)))) return 0;
    scopy(flp[nflp].name, f->name, sizeof flp[0].name);
    flp[nflp].dir = f->is_dir;
    nflp++;
    return 0;
}

static int flp_rank(const flp_ent_t *e) { return e->dir == 3 ? 0 : e->dir == 1 ? 1 : 2; }   /* the stick, folders, disks */
static int flp_less(const flp_ent_t *a, const flp_ent_t *b)
{
    if (flp_rank(a) != flp_rank(b)) return flp_rank(a) < flp_rank(b);
    for (int i = 0;; i++) {
        char x = lc(a->name[i]), y = lc(b->name[i]);
        if (x != y || !x) return x < y;
    }
}

static void flp_sift(int i, int n)
{
    flp_ent_t e = flp[i];
    for (int k; (k = 2 * i + 1) < n; i = k) {
        if (k + 1 < n && flp_less(&flp[k], &flp[k + 1])) k++;
        if (!flp_less(&e, &flp[k])) break;
        flp[i] = flp[k];
    }
    flp[i] = e;
}

int bm_flp_list(void)
{
    flp_zip[0] = 0;
    if (!sd_ok || !flp) return -1;
    nflp = 0;
    if (bm_flp_on_usb() && !usb_there()) scopy(flp_dir, "amiga/adf", sizeof flp_dir);     /* the stick is gone */
    int rc = any_list(flp_dir, flp_cb, NULL);
    if (bm_flp_at_root() && !flp_hdf && usb_there() && (nflp < flp_room || !flp_more())) {   /* v2.05: the USB stick, as a folder on top */
        scopy(flp[nflp].name, lang_en ? "USB stick" : "USB-Stick", sizeof flp[0].name);
        flp[nflp++].dir = 3;
        if (rc < 0) rc = 0;
    }
    if (flp_hdf) {                              /* + the folders of amiga/hdd */
        int r2 = bm_fat_list("amiga/hdd", flp_cb, (void *)1);
        if (rc < 0 && r2 < 0) return rc;
        rc = 0;
    }
    if (rc < 0) return rc;
    for (int i = nflp / 2; i-- > 0;) flp_sift(i, nflp);      /* heap sort: thousands of names in a moment */
    for (int i = nflp; i-- > 1;) { flp_ent_t e = flp[0]; flp[0] = flp[i]; flp[i] = e; flp_sift(0, i); }
    return nflp;
}
int  bm_flp_count(void) { return nflp; }
const char *bm_flp_name(int i) { return i >= 0 && i < nflp ? flp[i].name : ""; }
int  bm_flp_is_dir(int i) { return i >= 0 && i < nflp && (flp[i].dir == 1 || flp[i].dir == 3); }
int  bm_flp_is_usb(int i) { return i >= 0 && i < nflp && flp[i].dir == 3; }
int  bm_flp_on_usb(void) { return any_usb(flp_dir) != NULL; }
int  bm_flp_is_vol(int i) { return i >= 0 && i < nflp && flp[i].dir == 2; }
const char *bm_flp_dir(void)                /* without "amiga/"; "USB", "USB/Games" */
{
    static char d[PATH_N];
    if (bm_flp_in_zip()) return flp_zip;
    const char *u = any_usb(flp_dir);
    if (!u) return flp_dir + 6;
    if (ieqn(u, "amiga/adf", 9) && (!u[9] || u[9] == '/')) u += 9;
    scopy(d, u[0] && u[0] != '/' ? "USB/" : "USB", sizeof d);
    sappend(d, u, sizeof d);
    return d;
}
int  bm_flp_at_root(void) { return !bm_flp_in_zip() && ieq(flp_dir, flp_hdf ? "amiga/hdf" : "amiga/adf"); }
void bm_flp_root(int hdf)
{
    if (!!hdf == flp_hdf) return;
    flp_hdf = !!hdf;
    scopy(flp_dir, flp_hdf ? "amiga/hdf" : "amiga/adf", sizeof flp_dir);
}

/* ---- hard disk images in the .uae (DH0/DH1) ----------------------------- */

/* "hardfile2=rw,DH0:path,..." or "hardfile=..." for unit u? */
static int hdf_line_is(const char *q, int u, const char **path, int *pathn)
{
    int k = ieqn(q, "hardfile2=", 10) ? 10 : ieqn(q, "filesystem2=", 12) ? 12 : 0;
    if (!k) return 0;
    const char *v = q + k;
    while (*v && *v != ',' && *v != '\n') v++;
    if (*v != ',') return 0;
    v++;
    if (!(lc(v[0]) == 'd' && lc(v[1]) == 'h')) return 0;
    v += 2;
    if (u > 9 && *v++ != (char)('0' + u / 10)) return 0;
    if (!(v[0] == (char)('0' + u % 10) && v[1] == ':')) return 0;
    if (path) {
        const char *b = v + 2;
        if (k == 12) {                           /* filesystem2: DH0:Volume:path */
            while (*b && *b != ':' && *b != ',' && *b != '\n') b++;
            if (*b == ':') b++;
        }
        const char *e = b;
        while (*e && *e != ',' && *e != '\n' && *e != '\r') e++;
        *path = b; *pathn = (int)(e - b);
    }
    return k == 12 ? 2 : 1;
}

const char *bm_hdf_drive_name(int u)
{
    static char n[BM_HD_N][2 * NAME_N + 12];
    if (u < 0 || u >= BM_HD_N || cur_cfg < 0) return "";
    n[u][0] = 0;
    for (const char *p = cfgs[cur_cfg].text; p && *p; ) {
        const char *le = p;
        while (*le && *le != '\n') le++;
        const char *q = p, *path; int pn;
        while (q < le && (*q == ' ' || *q == '\t')) q++;
        int kind = hdf_line_is(q, u, &path, &pn);
        if (kind) {
            int b = 0;
            const char *us = kind == 1 && pn > 4 ? any_usb(path) : NULL;         /* v2.05: "USB: FILE.HDF" */
            if (us) b = pn > 14 && ieqn(us, "amiga/hdf/", 10) ? 14 : 4;
            else if (kind == 1 && pn > 10 && ieqn(path, "amiga/hdf/", 10)) b = 10;   /* "SUB/FILE.HDF" */
            else for (int i = 0; i < pn; i++) if (path[i] == '/' || path[i] == '\\' || path[i] == ':') b = i + 1;
            int k = 0;
            if (kind == 2) n[u][k++] = '[';
            if (us) for (const char *s = "USB: "; *s; s++) n[u][k++] = *s;
            for (int i = b; i < pn && k < (int)sizeof n[0] - 2; i++) n[u][k++] = path[i];
            if (kind == 2) n[u][k++] = ']';
            n[u][k] = 0;
        }
        p = *le ? le + 1 : le;
    }
    return n[u];
}

/* ---- hard drives in the F11 menu (like BMCA's "Festplatten" rows) -------
   The choices: off, every .hdf in amiga/hdf, every folder in amiga/hdd.
   Choosing edits the .uae in memory; "Save" writes it and restarts. */
#define HDC_MAX 192
typedef struct { char name[2 * NAME_N]; uint8_t vol, usb; } hdc_t; /* "FOLDER/FILE"; usb: 1 in the stick's amiga/hdf (iso), 2 its top folder */
static hdc_t *hdc;
static int    nhdc;

/* images: amiga/hdf and one folder below it (an unpacked archive such as
   ClassicWB_FULL_v28/System.hdf), the name then "FOLDER/FILE.HDF" */
static char hdc_sub[16][NAME_N];
static int  nhdc_sub;
static const char *hdc_prefix;
static uint8_t hdc_usb;                                            /* what is being listed */
static int hdc_cb(const bm_file_t *f, void *v)
{
    int vol = v == (void *)1;
    if (nhdc >= HDC_MAX || f->name[0] == '.' || f->name[0] == '_') return 0;
    if (!vol && f->is_dir) {                      /* look into it afterwards */
        if (!hdc_prefix && hdc_usb < 2 && nhdc_sub < 16) scopy(hdc_sub[nhdc_sub++], f->name, sizeof hdc_sub[0]);
        return 0;
    }
    if (vol != !!f->is_dir) return 0;
    int l = (int)strlen(f->name);
    if (!vol && (l < 5 || !ieq(f->name + l - 4, ".hdf") || f->size < 64u * 512u)) return 0;
    hdc[nhdc].name[0] = 0;
    if (hdc_prefix) { scopy(hdc[nhdc].name, hdc_prefix, sizeof hdc[0].name); sappend(hdc[nhdc].name, "/", sizeof hdc[0].name); }
    sappend(hdc[nhdc].name, f->name, sizeof hdc[0].name);
    hdc[nhdc].vol = (uint8_t)vol;
    hdc[nhdc].usb = hdc_usb;
    if (hdc_usb == 2)                             /* the same name in its amiga/hdf: that one */
        for (int i = 0; i < nhdc; i++) if (hdc[i].usb == 1 && ieq(hdc[i].name, hdc[nhdc].name)) return 0;
    nhdc++;
    return 0;
}
static int hdc_less(const hdc_t *a, const hdc_t *b)
{
    if (!a->usb != !b->usb) return !a->usb;       /* the card's first */
    for (int i = 0;; i++) {
        char x = lc(a->name[i]), y = lc(b->name[i]);
        if (x != y || !x) return x < y;
    }
}
int bm_osd_cd_scan(void);
int bm_osd_hd_scan(void)
{
    if (!sd_ok) return -1;
    if (!hdc) hdc = bm_alloc(HDC_MAX * sizeof *hdc);
    if (!hdc) return -1;
    nhdc = 0;
    for (hdc_usb = 0; hdc_usb < (usb_there() ? 2 : 1); hdc_usb++) {      /* v2.05: 1 = the USB stick */
        const char *top = hdc_usb ? "usb:amiga/hdf" : "amiga/hdf";
        nhdc_sub = 0; hdc_prefix = NULL;
        any_list(top, hdc_cb, NULL);
        for (int i = 0; i < nhdc_sub; i++) {
            char p[PATH_N];
            scopy(p, top, sizeof p);
            sappend(p, "/", sizeof p);
            sappend(p, hdc_sub[i], sizeof p);
            hdc_prefix = hdc_sub[i];
            any_list(p, hdc_cb, (void *)2);
        }
        hdc_prefix = NULL;
    }
    if (hdc_usb == 2) any_list("usb:", hdc_cb, NULL);
    hdc_usb = 0;
    bm_fat_list("amiga/hdd", hdc_cb, (void *)1);
    for (int i = 1; i < nhdc; i++) {
        hdc_t e = hdc[i];
        int k = i - 1;
        while (k >= 0 && hdc_less(&e, &hdc[k])) { hdc[k + 1] = hdc[k]; k--; }
        hdc[k + 1] = e;
    }
    bm_osd_cd_scan();                                /* v1.42: and the CD images */
    return nhdc;
}
int bm_osd_hd_choices(void) { return nhdc + 1; }               /* 0 = off */
/* "AUS", "WORK.HDF" (with the extension, as files are), "[SPIELE]" */
void bm_osd_hd_choice_text(int i, char *buf, int n)
{
    if (i <= 0 || i > nhdc) { scopy(buf, lang_en ? "Off" : "Aus", n); return; }
    if (hdc[i - 1].vol) { scopy(buf, "[", n); sappend(buf, hdc[i - 1].name, n); sappend(buf, "]", n); }
    else { scopy(buf, hdc[i - 1].usb ? "USB: " : "", n); sappend(buf, hdc[i - 1].name, n); }
}
/* DHu now, as a choice index (0 off), or -1 for something not in the lists */
int bm_osd_hd_get(int u)
{
    const char *n = bm_hdf_drive_name(u);
    if (!n[0]) return 0;
    int vol = n[0] == '[', usb = ieqn(n, "USB: ", 5);
    char nm[2 * NAME_N + 12];
    scopy(nm, n + (usb ? 5 : vol), sizeof nm);
    if (vol && nm[0]) nm[strlen(nm) - 1] = 0;
    for (int i = 0; i < nhdc; i++)
        if (hdc[i].vol == vol && !!hdc[i].usb == usb && ieq(hdc[i].name, nm)) return i + 1;
    return -1;
}
/* v2.05: "USB: Workb...h.hdf (missing)": something the stick does not have, or
   there is no stick. n: the row's room */
static void usb_missing(const char *name, char *buf, int n)
{
    const char *m = bm_lang_tr(lang_en ? " (missing)" : " (fehlt)");
    int l = (int)strlen(name), room = n - 1 - 5 - (int)strlen(m);
    scopy(buf, "USB: ", n);
    if (room < 11) room = 11;
    if (l <= room) sappend(buf, name, n);
    else {
        char h[64];
        int head = room - 10;
        if (head > (int)sizeof h - 1) head = (int)sizeof h - 1;
        scopy(h, name, head + 1);
        sappend(buf, h, n);
        sappend(buf, "...", n);
        sappend(buf, name + l - 7, n);
    }
    sappend(buf, m, n);
}
void bm_osd_hd_text(int u, char *buf, int n)
{
    char t[2 * NAME_N + 12];
    int i = bm_osd_hd_get(u);
    if (i < 0 && ieqn(bm_hdf_drive_name(u), "USB: ", 5)) { usb_missing(bm_hdf_drive_name(u) + 5, buf, n); return; }
    if (i >= 0) bm_osd_hd_choice_text(i, t, sizeof t);
    else scopy(t, bm_hdf_drive_name(u), sizeof t);
    const char *b = t;
    if ((int)strlen(t) >= n)                       /* too long for the row: the file alone */
        for (const char *p = t; *p; p++) if (*p == '/') b = p + 1;
    if (b != t && ieqn(t, "USB: ", 5)) { scopy(buf, "USB: ", n); sappend(buf, b, n); }
    else scopy(buf, b, n);
}
/* How many DH rows the menu shows: DH0-DH3 as ever, and as soon as the last of
   them is in use one more, up to DH15. While the menu stays open a row that
   was there stays, so the line under the bar does not go away when it is set
   to Off. */
int bm_osd_hd_rows(int again)
{
    static int shown;
    int n = 4;
    for (int u = BM_HD_N - 1; u >= 3; u--) if (bm_hdf_drive_name(u)[0]) { n = u + 2; break; }
    if (n > BM_HD_N) n = BM_HD_N;
    if (again || n > shown) shown = n;
    return shown;
}
/* DHu := choice i, in the .uae text only */
int bm_osd_hd_set(int u, int i)
{
    if (!sd_ok || cur_cfg < 0 || u < 0 || u >= BM_HD_N || i < 0 || i > nhdc) return -1;
    cfg_t *c = &cfgs[cur_cfg];
    char *t = bm_alloc(CFG_CAP);
    if (!t) return -2;
    int crlf = strstr(c->text, "\r\n") != NULL;
    uint32_t n = 0;
    for (const char *p = c->text; *p; ) {
        const char *le = p;
        while (*le && *le != '\n') le++;
        const char *q = p;
        while (q < le && (*q == ' ' || *q == '\t')) q++;
        uint32_t ln = (uint32_t)((*le ? le + 1 : le) - p);
        if (!hdf_line_is(q, u, NULL, NULL) && n + ln < CFG_CAP - 1) { memcpy(t + n, p, ln); n += ln; }
        p = *le ? le + 1 : le;
    }
    if (n && t[n - 1] != '\n' && n + 2 < CFG_CAP) { if (crlf) t[n++] = '\r'; t[n++] = '\n'; }
    if (i > 0) {
        /* BMCA's lines: DH0 boots (priority 0), the others do not (-1) */
        const hdc_t *h = &hdc[i - 1];
        char line[480], no[3] = { (char)('0' + u), 0, 0 };
        if (u > 9) { no[0] = (char)('0' + u / 10); no[1] = (char)('0' + u % 10); }
        if (h->vol) {
            scopy(line, "filesystem2=rw,DH", sizeof line);
            sappend(line, no, sizeof line);
            sappend(line, ":", sizeof line);
            sappend(line, h->name, sizeof line);
            sappend(line, ":amiga/hdd/", sizeof line);
            sappend(line, h->name, sizeof line);
            sappend(line, u == 0 ? ",0" : ",-1", sizeof line);
        } else {
            scopy(line, "hardfile2=rw,DH", sizeof line);
            sappend(line, no, sizeof line);
            sappend(line, h->usb == 2 ? ":usb:" : h->usb ? ":usb:amiga/hdf/" : ":amiga/hdf/", sizeof line);
            sappend(line, h->name, sizeof line);
            sappend(line, u == 0 ? ",0,0,0,512,0,,uae" : ",0,0,0,512,-1,,uae", sizeof line);
            sappend(line, no, sizeof line);
        }
        sappend(line, crlf ? "\r\n" : "\n", sizeof line);
        uint32_t l = (uint32_t)strlen(line);
        if (n + l < CFG_CAP - 1) { memcpy(t + n, line, l); n += l; }
    }
    t[n] = 0;
    memcpy(c->text, t, n + 1);
    c->len = n;
    bm_free(t);
    hd_changed = 1;
    return 0;
}
void bm_osd_hd_step(int u, int dir)
{
    int n = bm_osd_hd_choices(), i = bm_osd_hd_get(u);
    i = i < 0 ? (dir > 0 ? 0 : n - 1) : (i + dir + n) % n;
    bm_osd_hd_set(u, i);
}
/* ---- v1.42: the CD drive (CD0, bmhd.device unit 4) ----------------------
   The choices: empty, every .iso / .chd / .cue in amiga/iso and one folder below
   it, and every .bin there without a .cue of the same name. Choosing puts
   the disc in at once (bm_cd.c), as on a real drive, and the .uae's
   cdimage0 follows, so the disc is still in after a restart. */
#define CDC_MAX 128
static hdc_t *cdc;
static int    ncdc;
static char   cd_want[PATH_N];               /* what the menu put in, "" = empty */
static int    cd_want_ok;                 /* cd_want taken from the drive once */
extern void bm_cd_insert(const char *path);
extern const char *bm_cd_path(int which);
static const char *cdc_prefix;
static char   cdc_sub[16][NAME_N];
static int    ncdc_sub;
static int cdc_cb(const bm_file_t *f, void *v)
{
    (void)v;
    if (ncdc >= CDC_MAX || f->name[0] == '.' || f->name[0] == '_') return 0;
    if (f->is_dir) {
        if (!cdc_prefix && hdc_usb < 2 && ncdc_sub < 16) scopy(cdc_sub[ncdc_sub++], f->name, sizeof cdc_sub[0]);
        return 0;
    }
    if (!cdlist_takes(f->name, f->size)) return 0;
    cdc[ncdc].name[0] = 0;
    if (cdc_prefix) { scopy(cdc[ncdc].name, cdc_prefix, sizeof cdc[0].name); sappend(cdc[ncdc].name, "/", sizeof cdc[0].name); }
    sappend(cdc[ncdc].name, f->name, sizeof cdc[0].name);
    cdc[ncdc].vol = 0;
    cdc[ncdc].usb = hdc_usb;
    if (hdc_usb == 2)
        for (int i = 0; i < ncdc; i++) if (cdc[i].usb == 1 && ieq(cdc[i].name, cdc[ncdc].name)) return 0;
    ncdc++;
    return 0;
}
/* "x.bin" has a "x.cue" in the list? (then the .cue is the disc) */
static int cdc_has_cue(const char *bin, int usb)
{
    int l = (int)strlen(bin);
    for (int i = 0; i < ncdc; i++)
        if (cdc[i].usb == usb && (int)strlen(cdc[i].name) == l && cdlist_ext(cdc[i].name, ".cue") && ieqn(cdc[i].name, bin, l - 4)) return 1;
    return 0;
}
int bm_osd_cd_scan(void)
{
    if (!sd_ok) return -1;
    if (!cdc) cdc = bm_alloc(CDC_MAX * sizeof *cdc);
    if (!cdc) return -1;
    if (!cd_want_ok) { scopy(cd_want, bm_cd_path(0), sizeof cd_want); cd_want_ok = 1; }
    ncdc = 0;
    for (hdc_usb = 0; hdc_usb < (usb_there() ? 2 : 1); hdc_usb++) {      /* v2.05: 1 = the USB stick */
        const char *top = hdc_usb ? "usb:amiga/iso" : "amiga/iso";
        ncdc_sub = 0; cdc_prefix = NULL;
        any_list(top, cdc_cb, NULL);
        for (int i = 0; i < ncdc_sub; i++) {
            char p[PATH_N];
            scopy(p, top, sizeof p);
            sappend(p, "/", sizeof p);
            sappend(p, cdc_sub[i], sizeof p);
            cdc_prefix = cdc_sub[i];
            any_list(p, cdc_cb, NULL);
        }
        cdc_prefix = NULL;
    }
    if (hdc_usb == 2) any_list("usb:", cdc_cb, NULL);
    hdc_usb = 0;
    int k = 0;                                     /* a .bin with its .cue: only the .cue */
    for (int i = 0; i < ncdc; i++)
        if (!cdlist_ext(cdc[i].name, ".bin") || !cdc_has_cue(cdc[i].name, cdc[i].usb)) cdc[k++] = cdc[i];
    ncdc = k;
    for (int i = 1; i < ncdc; i++) {
        hdc_t e = cdc[i];
        int j = i - 1;
        while (j >= 0 && hdc_less(&e, &cdc[j])) { cdc[j + 1] = cdc[j]; j--; }
        cdc[j + 1] = e;
    }
    return ncdc;
}
int bm_osd_cd_choices(void) { return ncdc + 1; }              /* 0 = empty */
void bm_osd_cd_choice_text(int i, char *buf, int n)
{
    if (i <= 0 || i > ncdc) { scopy(buf, lang_en ? "Empty" : "Leer", n); return; }
    scopy(buf, cdc[i - 1].usb ? "USB: " : "", n);
    sappend(buf, cdc[i - 1].name, n);
}
static void cdc_path(int i, char *p, int n)
{
    scopy(p, cdc[i].usb == 2 ? "usb:" : cdc[i].usb ? "usb:amiga/iso/" : "amiga/iso/", n);
    sappend(p, cdc[i].name, n);
}
int bm_osd_cd_get(void)
{
    if (!cd_want[0]) return 0;
    for (int i = 0; i < ncdc; i++) {
        char p[PATH_N];
        cdc_path(i, p, sizeof p);
        if (ieq(p, cd_want)) return i + 1;
    }
    return -1;
}
void bm_osd_cd_text(char *buf, int n)
{
    if (!cd_want[0]) { scopy(buf, lang_en ? "Empty" : "Leer", n); return; }
    const char *us = any_usb(cd_want), *b = us ? us : cd_want;
    if (ieqn(b, "amiga/iso/", 10)) b += 10;
    if (us && bm_osd_cd_get() < 0) { usb_missing(b, buf, n); return; }
    if (us) n -= 5;
    if ((int)strlen(b) >= n) for (const char *p = b; *p; p++) if (*p == '/') b = p + 1;
    if (us) { scopy(buf, "USB: ", n + 5); sappend(buf, b, n + 5); }
    else scopy(buf, b, n);
}
/* in the drive at once, and into the .uae */
int bm_osd_cd_set(int i)
{
    if (!sd_ok || i < 0 || i > ncdc) return -1;
    char p[PATH_N] = "";
    if (i > 0) cdc_path(i - 1, p, sizeof p);
    if (ieq(p, cd_want)) return 0;
    scopy(cd_want, p, sizeof cd_want);
    bm_cd_insert(p);
    if (cur_cfg < 0) return 0;
    cfg_t *c = &cfgs[cur_cfg];
    char v[PATH_N + 8] = "";
    if (p[0]) { scopy(v, p, sizeof v); sappend(v, ",image", sizeof v); }
    kv_set(c->text, &c->len, CFG_CAP, "cdimage0", v);
    char f[96];
    bm_file_t e;
    path2(f, sizeof f, "amiga/config/", c->file);
    if (bm_fat_find(f, &e) || bm_fat_rewrite(&e, c->text, c->len))
        kprintf("[BM-CFG] %s: cdimage0 nicht gespeichert\n", c->file);
    else
        kprintf("[BM-CFG] %s: cdimage0 = %s\n", c->file, v[0] ? v : "(leer)");
    return 0;
}
int  bm_osd_nfloppy(void) { return nfloppy; }
void bm_osd_nfloppy_step(int dir) { nfloppy = (nfloppy - 1 + dir + 4) % 4 + 1; }
int  bm_osd_nfloppy_boot(void) { return nfloppy_boot; }
int  bm_osd_hd_changed(void) { return hd_changed; }
int  bm_flp_open(int i)
{
    if (bm_flp_is_usb(i)) {                      /* its amiga/adf, or else its top folder */
        bm_file_t f;
        scopy(flp_dir, any_find("usb:amiga/adf", &f) || !f.is_dir ? "usb:" : "usb:amiga/adf", sizeof flp_dir);
        int r = bm_flp_list();
        if (r < 0) { scopy(flp_dir, "amiga/adf", sizeof flp_dir); bm_flp_list(); }
        return r;
    }
    if (!bm_flp_is_dir(i) || strlen(flp_dir) + strlen(flp[i].name) + 2 > sizeof flp_dir) return -1;
    if (flp_dir[strlen(flp_dir) - 1] != ':') sappend(flp_dir, "/", sizeof flp_dir);
    sappend(flp_dir, flp[i].name, sizeof flp_dir);
    int rc = bm_flp_list();
    if (rc < 0) bm_flp_up();
    return rc;
}
int  bm_flp_up(void)
{
    if (bm_flp_in_zip()) return bm_flp_list();
    if (bm_flp_at_root()) return 0;
    if (ieq(flp_dir, "usb:") || ieq(flp_dir, "usb:amiga/adf") || (bm_flp_on_usb() && !usb_there())) {   /* back to the card */
        scopy(flp_dir, "amiga/adf", sizeof flp_dir);
        return bm_flp_list();
    }
    char *p = flp_dir + strlen(flp_dir);
    while (p > flp_dir && *p != '/' && *p != ':') p--;
    if (*p == ':') p++;
    *p = 0;
    return bm_flp_list();
}

/* Populate F12 without unpacking or changing the mounted image. */
static int flp_zip_list(const char *archive, const fz_archive *z)
{
    if (!flp || z->count > flp_room) return FZ_MEMORY;
    for (int i=0; i<z->count; ++i)
        if (strlen(archive)+1+strlen(z->entries[i].name) >= PATH_N) return FZ_LIMIT;
    scopy(flp_zip,archive,sizeof flp_zip);
    nflp = z->count;
    for (int i=0; i<nflp; ++i) {
        scopy(flp[i].name,z->entries[i].name,sizeof flp[i].name);
        flp[i].dir = 0;
    }
    return 2;
}

/* A single disk opens directly. For multiple disks, leave the current
 * drive untouched and replace only the list displayed in F12. */
static int flp_zip_read(const char *path, int shared, int *ipf, uint32_t *size)
{
    char archive[PATH_N];
    const char *member = fz_member(path);
    if (strlen(path) >= sizeof archive) return FZ_LIMIT;
    scopy(archive,path,sizeof archive);
    if (member) archive[member-path-1] = 0;
    if (!is_zip(archive)) return FZ_INVALID;
    fz_archive *z = bm_alloc(sizeof *z);
    if (!z) return FZ_MEMORY;
    int rc = fz_open(z,archive);
    if (!rc && !member && z->count > 1) {
        rc = shared ? flp_zip_list(archive,z) : FZ_INVALID;
    } else if (!rc) {
        int i = 0;
        if (member) while (i<z->count && strcmp(z->entries[i].name,member)) ++i;
        if (i==z->count) rc = FZ_EMPTY;
        else {
            const fz_entry *e = &z->entries[i];
            rc = fz_unpack(z,e,flp_buf);
            if (!rc) { *ipf = is_ipf(e->name); *size = e->size; }
        }
    }
    bm_free(z);
    return rc;
}

static int load_adf(const char *path, int drive, int shared)
{
    extern int aga_insert_ipf(int, const uint8_t *, uint32_t);
    extern int aga_disk_insert_image(int, const uint8_t *, uint32_t, int);
    extern int aga_boot_insert_adf(int, const uint8_t *, uint32_t, int);
    if (!flp_buf) return -1;
    const int usb = any_usb(path) != NULL;
    const int zip = is_zip(path) || fz_member(path);
    int ipf = is_ipf(path), rc;
    uint32_t size = 0;
    if (zip) {
        rc = flp_zip_read(path,shared,&ipf,&size);
        if (rc) return rc;
    } else {
        bm_file_t f;
        rc = any_find(path,&f);
        if (rc) return rc;
        if (ipf && (f.is_dir || !f.size || f.size > 1802240u)) return -7;
        if (!ipf && (f.is_dir || (f.size != 901120u && f.size != 1802240u))) return -2;
        size = (uint32_t)f.size;
        if (any_file(usb,&f,flp_buf,size) != (int)size) return -3;
    }
    rc = ipf ? aga_insert_ipf(drive,flp_buf,size)
             : shared ? aga_disk_insert_image(drive,flp_buf,size,usb || zip)
             : (aga_boot_insert_adf(drive,flp_buf,size,usb || zip) == 0 ? 1 : 0);
    if (rc == -7) return rc;
    if (rc == 1) scopy(drv_path[drive],path,sizeof drv_path[0]);
    return rc == 1 ? 1 : rc == -2 ? -2 : rc == -3 ? -5 : -4;
}

/* ---- saving what the Amiga wrote to a floppy back into its ADF file ----
   Only the tracks it wrote; in the background (core 2) once the drive's
   motor is off, and at once before a swap, an eject or a restart. */
static uint8_t *wb_buf;                     /* a copy of the image while saving */
static volatile uint32_t wb_busy;

int bm_adf_flush(int drive, int need_idle)
{
    extern int aga_disk_writeback_take(int, int, uint8_t *, uint32_t, uint32_t *, uint8_t *);
    if (!sd_ok || drive < 0 || drive > 3 || !drv_path[drive][0] || any_usb(drv_path[drive])) return 0;
    if (is_zip(drv_path[drive]) || fz_member(drv_path[drive])) return 0;
    if (!wb_buf) return 0;
    if (__atomic_exchange_n(&wb_busy, 1u, __ATOMIC_ACQUIRE)) return -1;
    uint8_t bits[22];
    uint32_t size = 0;
    int r = 0;
    if (aga_disk_writeback_take(drive, need_idle, wb_buf, 1802240u, &size, bits)) {
        bm_file_t f;
        uint32_t tb = size == 1802240u ? 22u * 512u : 11u * 512u, ntr = size / tb, n = 0;
        if (bm_fat_find(drv_path[drive], &f) || f.is_dir || f.size != size) r = -2;
        for (uint32_t t = 0; !r && t < ntr; t++) {
            if (!(bits[t >> 3] & (1u << (t & 7)))) continue;
            uint32_t k = 1;                     /* written tracks in a row: one write */
            while (t + k < ntr && (bits[(t + k) >> 3] & (1u << ((t + k) & 7)))) k++;
            if (bm_fat_write_at(&f, (uint64_t)t * tb, wb_buf + t * tb, k * tb)) r = -3;
            n += k; t += k - 1;
        }
        kprintf("[BM-CFG] DF%d: %u track(s) saved to %s%s\n", drive, n, drv_path[drive], r ? " - FAILED" : "");
    }
    __atomic_store_n(&wb_busy, 0u, __ATOMIC_RELEASE);
    return r;
}
void bm_adf_flush_all(void) { for (int d = 0; d < 4; d++) bm_adf_flush(d, 0); }
/* core 2, every round: once a second, drives whose motor is off */
void bm_adf_service(void)
{
    static uint64_t next;
    uint64_t t, f;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    if (t < next) return;
    next = t + f;
    for (int d = 0; d < 4; d++) bm_adf_flush(d, 1);
}

/* Pi4000, F12 "new blank disk": an empty AmigaDOS (OFS) DD disk called
   "Leer", as LeerN.adf in the folder shown. Returns its list index after
   the folder is read again, <0 on an error. */
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static uint32_t get32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static void block_sum(uint8_t *b, int at)        /* the long at 'at' makes the block's sum 0 */
{
    uint32_t sum = 0;
    put32(b + at, 0);
    for (int i = 0; i < 512; i += 4) sum += get32(b + i);
    put32(b + at, (uint32_t)-sum);
}
int bm_flp_new_blank(void)
{
    if (!sd_ok || !flp_buf || flp_hdf || bm_flp_in_zip() || bm_flp_on_usb()) return -1;
    uint8_t *d = flp_buf;
    memset(d, 0, 901120u);
    d[0] = 'D'; d[1] = 'O'; d[2] = 'S'; d[3] = 0;          /* bootblock: OFS, not bootable */
    put32(d + 8, 880);
    uint8_t *r = d + 880u * 512u;                          /* root block */
    put32(r + 0, 2);                                       /* T_HEADER */
    put32(r + 12, 72);                                     /* hash table size */
    put32(r + 0x138, 0xFFFFFFFFu);                         /* bitmap valid */
    put32(r + 0x13C, 881);                                 /* bitmap block */
    const char *vn = lang_en ? "Empty" : "Leer";
    r[0x1B0] = (uint8_t)strlen(vn);
    for (int i = 0; vn[i]; i++) r[0x1B1 + i] = (uint8_t)vn[i];
    put32(r + 0x1FC, 1);                                   /* ST_ROOT */
    block_sum(r, 20);
    uint8_t *b = d + 881u * 512u;                          /* bitmap: blocks 2..1759, 1 = free */
    for (int k = 0; k < 1758; k++) {
        int blk = k + 2;
        if (blk == 880 || blk == 881) continue;
        b[4 + (k / 32) * 4 + 3 - (k % 32) / 8] |= (uint8_t)(1u << (k % 8));
    }
    block_sum(b, 0);
    /* a free name: Leer1.adf, Leer2.adf ... */
    char name[24];
    bm_file_t f;
    int n = 1;
    for (; n < 1000; n++) {
        char *q = name;
        const char *t = lang_en ? "Empty" : "Leer";
        while (*t) *q++ = *t++;
        q = itoa_s(q, n);
        t = ".adf"; while (*t) *q++ = *t++;
        *q = 0;
        char p[PATH_N + 100];
        path2(p, sizeof p, flp_dir, "/");
        int l = (int)strlen(p);
        scopy(p + l, name, (int)sizeof p - l);
        if (bm_fat_find(p, &f)) break;
    }
    if (n >= 1000) return -2;
    if (bm_fat_create(flp_dir, name, 0, &f)) return -3;
    if (bm_fat_write_at(&f, 0, d, 901120u)) return -4;
    kprintf("[BM-CFG] neue leere Diskette %s/%s\n", flp_dir, name);
    if (bm_flp_list() < 0) return -5;
    for (int i = 0; i < nflp; i++) if (ieq(flp[i].name, name)) return i;
    return -5;
}

/* Pi4000, F11 > Laufwerke > Neue Festplatte: an empty .hdf in amiga/hdf
   (NeuN.hdf), zeros, 8 MB a round on core 2 so nothing stands still for
   long. Then DHn picks it and AmigaOS formats it. */
/* v1.39: the last choice, 0, is a folder in amiga/hdd (NeuN) instead: a hard
   disk that is a folder on the card, made at once. */
#define HDFN_N 7
static const int hdfn_sizes[HDFN_N] = { 50, 100, 250, 500, 1000, 2000, 0 };
static int hdfn_i = 1;
static volatile int hdfn_state;           /* 0 idle, 1 writing, 2 done, <0 error */
static volatile uint32_t hdfn_done_mb;
static bm_file_t hdfn_f;
static char hdfn_name[24];
int  bm_osd_hdfnew_mb(void) { return hdfn_sizes[hdfn_i]; }
void bm_osd_hdfnew_step(int dir) { if (hdfn_state != 1) { hdfn_i = (hdfn_i + HDFN_N + dir) % HDFN_N; hdfn_state = 0; } }
int  bm_osd_hdfnew_state(uint32_t *done_mb, const char **name) { *done_mb = hdfn_done_mb; *name = hdfn_name; return hdfn_state; }
void bm_osd_hdfnew_start(void)            /* core 3 (menu): the file; core 2 fills it */
{
    if (hdfn_state == 1 || !sd_ok) return;
    bm_file_t d, f;
    if (!hdfn_sizes[hdfn_i]) {                    /* v1.39: a folder as a hard disk */
        if (bm_fat_find("amiga/hdd", &d) && bm_fat_create("amiga", "hdd", 1, &d)) { hdfn_state = -1; return; }
        for (int n = 1; n < 1000; n++) {
            char *q = hdfn_name;
            const char *t = "Neu";
            while (*t) *q++ = *t++;
            q = itoa_s(q, n);
            *q = 0;
            char p[64];
            path2(p, sizeof p, "amiga/hdd/", hdfn_name);
            if (!bm_fat_find(p, &f)) continue;
            if (bm_fat_create("amiga/hdd", hdfn_name, 1, &f)) { hdfn_state = -2; return; }
            hdfn_state = 2; osd_hd_rescan_req = 1;
            kprintf("[BM-CFG] neuer Festplatten-Ordner amiga/hdd/%s\n", hdfn_name);
            return;
        }
        hdfn_state = -3;
        return;
    }
    if (bm_fat_find("amiga/hdf", &d) && bm_fat_create("amiga", "hdf", 1, &d)) { hdfn_state = -1; return; }
    for (int n = 1; n < 1000; n++) {
        char *q = hdfn_name;
        const char *t = "Neu";
        while (*t) *q++ = *t++;
        q = itoa_s(q, n);
        t = ".hdf"; while (*t) *q++ = *t++;
        *q = 0;
        char p[64];
        path2(p, sizeof p, "amiga/hdf/", hdfn_name);
        if (!bm_fat_find(p, &f)) continue;
        if (bm_fat_create("amiga/hdf", hdfn_name, 0, &hdfn_f)) { hdfn_state = -2; return; }
        hdfn_done_mb = 0;
        __atomic_store_n(&hdfn_state, 1, __ATOMIC_RELEASE);
        kprintf("[BM-CFG] neue Festplatte %s, %d MB\n", hdfn_name, hdfn_sizes[hdfn_i]);
        return;
    }
    hdfn_state = -3;
}
void bm_hdfnew_service(void)              /* core 2 */
{
    if (__atomic_load_n(&hdfn_state, __ATOMIC_ACQUIRE) != 1) return;
    uint32_t want = (uint32_t)hdfn_sizes[hdfn_i];
    /* v1.32: on exFAT the whole disk at once as one contiguous run, only the
       first MB zeroed - seconds instead of hours */
    if (hdfn_done_mb == 0) {
        int r = bm_fat_alloc_run(&hdfn_f, (uint64_t)want << 20, 1u << 20);
        if (r == 0) {
            hdfn_done_mb = want; hdfn_state = 2; osd_hd_rescan_req = 1;
            kprintf("[BM-CFG] neue Festplatte fertig (am Stueck)\n");
            return;
        }
        if (r != BM_FAT_E_FULL && r != BM_FAT_E_TYPE) {
            kprintf("[BM-CFG] neue Festplatte: Fehler %d\n", r);
            hdfn_state = -4; return;
        }
    }
    uint32_t next = hdfn_done_mb + 8u > want ? want : hdfn_done_mb + 8u;   /* the old way: 8 MB a step */
    if (bm_fat_truncate(&hdfn_f, (uint64_t)next << 20)) {
        kprintf("[BM-CFG] neue Festplatte: Karte voll oder Fehler bei %u MB\n", hdfn_done_mb);
        hdfn_state = -4;
        return;
    }
    hdfn_done_mb = next;
    if (next >= want) { hdfn_state = 2; osd_hd_rescan_req = 1; kprintf("[BM-CFG] neue Festplatte fertig\n"); }
}

/* Pi4000: what is in the drives survives a restart - the .uae's floppyN
   follows every insert and eject at once, not only on Speichern (a disk
   taken out came back after a restart). */
static void flp_remember(int drive)
{
    if (!sd_ok || cur_cfg < 0 || drive < 0 || drive > 3) return;
    cfg_t *c = &cfgs[cur_cfg];
    char k[8] = "floppy0", v[PATH_N];
    k[6] = (char)('0' + drive);
    const char *want = bm_flp_drive_name(drive)[0] ? drv_path[drive] : "";
    kv_get(c->text, k, v, sizeof v);
    if (ieq(v, want)) return;
    kv_set(c->text, &c->len, CFG_CAP, k, want);
    char p[96];
    bm_file_t f;
    path2(p, sizeof p, "amiga/config/", c->file);
    if (bm_fat_find(p, &f) || bm_fat_rewrite(&f, c->text, c->len))
        kprintf("[BM-CFG] %s: %s nicht gespeichert\n", c->file, k);
    else
        kprintf("[BM-CFG] %s: %s = %s\n", c->file, k, want[0] ? want : "(leer)");
}

int bm_flp_insert(int i, int drive)
{
    if (drive < 0 || drive > 3 || drive == real_flp_boot || i < 0 || i >= nflp || flp[i].dir) return -1;
    char p[PATH_N + 100];
    scopy(p, bm_flp_in_zip() ? flp_zip : flp_dir, sizeof p);
    if (bm_flp_in_zip()) sappend(p, "|", sizeof p);
    else if (p[strlen(p) - 1] != ':') sappend(p, "/", sizeof p);
    sappend(p, flp[i].name, sizeof p);
    bm_adf_flush(drive, 0);                     /* what was written to the old one first */
    int rc = load_adf(p, drive, 1);
    if (rc == 1) flp_remember(drive);
    return rc;
}

void bm_flp_eject(int drive)
{
    extern int aga_disk_command(unsigned cmd);
    if (drive < 0 || drive > 3 || drive == real_flp_boot) return;
    bm_adf_flush(drive, 0);
    aga_disk_command(0xE0u | (unsigned)drive);
    drv_path[drive][0] = 0;
    flp_remember(drive);
}

/* v1.28 (bm_net.c): the inserted disk's whole path, "" = none */
const char *bm_flp_path(int drive)
{
    extern int aga_disk_drive_present(int drive);
    if (drive < 0 || drive > 3 || !aga_disk_drive_present(drive)) return "";
    return drv_path[drive];
}

/* Restore the inserted member by its full name, even after a restart
 * or a change of drive. An empty drive can pick another disk from the
 * archive on screen. Re-read the directory in case the media changed. */
int bm_flp_reopen_zip(int drive)
{
    if (!sd_ok || flp_hdf || drive < 0 || drive > 3 || drive == real_flp_boot) return -1;
    const char *path = bm_flp_path(drive);
    const char *member = fz_member(path);
    char archive[PATH_N];
    if (member) {
        scopy(archive,path,sizeof archive);
        archive[member-path-1] = 0;
    } else if (!*path && bm_flp_in_zip()) {
        scopy(archive,flp_zip,sizeof archive);
    } else return -1;

    /* Backspace must return to this archive's parent, including USB roots. */
    char *end = archive + strlen(archive);
    while (end > archive && end[-1] != '/' && end[-1] != ':') --end;
    if (end == archive || !is_zip(archive)) return -1;
    if (end[-1] == '/') --end;
    if (!any_usb(archive) && !ieqn(archive,"amiga/adf/",10)) return -1;
    scopy(flp_dir,archive,sizeof flp_dir);
    flp_dir[end-archive] = 0;

    fz_archive *z = bm_alloc(sizeof *z);
    if (!z) return -1;
    int index = -1;
    if (!fz_open(z,archive)) {
        int i = 0;
        if (member) while (i < z->count && strcmp(z->entries[i].name,member)) ++i;
        if (i < z->count && flp_zip_list(archive,z) == 2) index = i;
    }
    bm_free(z);
    return index;
}

const char *bm_flp_drive_name(int drive)
{
    extern int aga_disk_drive_present(int drive);
    if (drive >= 0 && drive == real_flp_boot) return aga_disk_drive_present(drive) ? (lang_en ? "(real disk)" : "(echte Diskette)") : (lang_en ? "(real drive, empty)" : "(echtes Laufwerk, leer)");
    if (drive < 0 || drive > 3 || !aga_disk_drive_present(drive)) return "";
    const char *p = drv_path[drive], *b = p;
    for (; *p; p++) if (*p == '/' || *p == ':' || *p == '|') b = p + 1;
    return b;
}

/* floppy0/floppy1 of the .uae: "amiga/adf/x.adf", or any path (WinUAE:
   C:\Games\x.adf) - then the file of that name in amiga/adf */
static void boot_floppy(int d, const char *v)
{
    char p[PATH_N + 100];
    if (!v[0]) return;
    if (any_usb(v) || fz_member(v) || (is_zip(v) && ieqn(v, "amiga/adf/", 10))) {
        if (load_adf(v, d, 0) != 1) kprintf("[BM-CFG] floppy%d: %s not found\n", d, v);
        return;
    }
    if (ieqn(v, "amiga/adf/", 10)) { scopy(p, v, sizeof p); if (load_adf(p, d, 0) == 1) return; }
    const char *b = v;
    for (const char *q = v; *q; q++) if (*q == '/' || *q == '\\' || *q == ':') b = q + 1;
    path2(p, sizeof p, "amiga/adf/", b);
    if (load_adf(p, d, 0) != 1)
        kprintf("[BM-CFG] floppy%d: %s not found in amiga/adf\n", d, b);
}

static int usb_late;                        /* v2.05: 1 floppies, 2 hard disks or the CD on the stick */
static int hd_wants_usb(const char *t)
{
    for (int u = 0; u < BM_HD_N; u++) if (ieqn(bm_hdf_drive_name(u), "USB: ", 5)) return 1;
    char v[PATH_N + 8];
    kv_get(t, "cdimage0", v, sizeof v);
    return any_usb(v) != NULL;
}
void bm_osd_turbo_set(int on);
void bm_osd_stereo_set(int i);
void bm_osd_pseudo_step(int dir);
void bm_osd_afilter_set(int m);
void bm_cfg_boot_late(void)
{
    if (first_start_pending) {   /* v0.91: the first start, with the box on the start picture */
        extern int bm_mkfs_first_start(void);
        kprintf("[BM-CFG] first start: making the data partition\n");
        int rc = bm_mkfs_first_start();
        if (!rc) { sd_err = 0; card_load(); if (sd_ok) quick_start(); }
        else sd_err = -100 + rc;
        {   extern void frf_boot_task(const char *text, unsigned pct) __attribute__((weak));
            uint64_t t0, t, f;
            __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t0)); __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
            do __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t)); while (t - t0 < f);   /* "Fertig" a second on screen */
            if (frf_boot_task) frf_boot_task(0, 0);
        }
        first_start_pending = 0;                  /* now core 2 may use the card, core 3 show the Amiga */
    }
    extern void aga_chipset_ecs(int mode);
    if (bm_boot_ecs) aga_chipset_ecs(3);
    {
        extern void aga_pwm_select(int jack);
        aga_pwm_select(audio_jack);
        if (cur_cfg >= 0) bm_kbjoy_layout = kbjoy_from_text(cfgs[cur_cfg].text);
    }
    if (cur_cfg >= 0) {
        extern int aga_disk_ndrives;
        int n = kv_int(cfgs[cur_cfg].text, "nr_floppies", 4);
        nfloppy = nfloppy_boot = n < 1 ? 1 : n > 4 ? 4 : n;
        aga_disk_ndrives = nfloppy;
    }
    bm_osd_turbo_set(floppy_turbo);                       /* Pi4000: floppy turbo from bm-amiga.ini */
    bm_osd_stereo_set(stereo_i);
    bm_osd_pseudo_step(0);
    bm_osd_afilter_set(afilter);
    bm_osd_floppyvol_step(0);
    bm_osd_cdmusic_step(0);
    if (!sd_ok) return;
    flp_more();
    flp_buf = bm_alloc(1802240u);
    wb_buf = bm_alloc(1802240u);
    if (real_flp_boot >= 0) {
        extern int bm_real_setup(int drive) __attribute__((weak));
        extern volatile int bm_gw_state __attribute__((weak));
        extern void bm_real_writable(int on) __attribute__((weak));
        if (bm_real_writable) bm_real_writable(real_flpw_boot);      /* before the drive: the adapter's port is set by it */
        if (!&bm_gw_state || !bm_real_setup || real_flp_boot >= nfloppy_boot || bm_real_setup(real_flp_boot)) real_flp_boot = -1;
    }
    for (int d = 0; d < nfloppy_boot; d++) {
        if (d == real_flp_boot) continue;            /* the ADF of the .uae stays noted there */
        char v[PATH_N], k[8] = "floppy0";
        k[6] = (char)('0' + d);
        kv_get(cfgs[cur_cfg].text, k, v, sizeof v);
        if (any_usb(v)) { usb_late |= 1; continue; }     /* v2.05: once USB runs, below */
        boot_floppy(d, v);
        frf_boot_progress(30u + 2u * (unsigned)d);
    }
    {   /* hard disk images: noted now, handed to the Amiga by bmhd.device */
        extern void bm_hd_boot(const char *uae_text);
        if (hd_wants_usb(cfgs[cur_cfg].text)) usb_late |= 2;
        else bm_hd_boot(cfgs[cur_cfg].text);
    }
    frf_boot_progress(39);
}
/* v2.05: core 0, just before the Amiga is switched on. Only when the .uae has
   a hard disk, the CD or a floppy on the USB stick: USB comes up now, and the
   stick is waited for. Without one the Amiga starts all the same. */
void bm_cfg_boot_usb(void)
{
    if (!usb_late) return;
    extern void bm_hd_boot(const char *uae_text);
    extern void frf_boot_task(const char *text, unsigned pct) __attribute__((weak));
    int in = 0;
    if (bm_usb_host) {
        if (frf_boot_task && bm_usb.state != BM_USB_READY) frf_boot_task(bm_lang_tr(lang_en ? "Waiting for the USB stick" : "Warte auf den USB-Stick"), 0);
        in = bm_usb_boot_wait();
        if (frf_boot_task) frf_boot_task(0, 0);
    }
    kprintf("[BM-CFG] on the USB stick: %s%s%s\n", usb_late & 2 ? "drives " : "", usb_late & 1 ? "floppies " : "", in ? "- it is there" : "- NO STICK");
    if (usb_late & 1)
        for (int d = 0; in && d < nfloppy_boot; d++) {
            char v[PATH_N], k[8] = "floppy0";
            k[6] = (char)('0' + d);
            kv_get(cfgs[cur_cfg].text, k, v, sizeof v);
            if (d != real_flp_boot && any_usb(v)) boot_floppy(d, v);
        }
    if (usb_late & 2) bm_hd_boot(cfgs[cur_cfg].text);
    usb_late = 0;
}

/* ---- F11 menu ---------------------------------------------------------- */

int bm_osd_model_count(void) { return ncfg; }
const char *bm_osd_model_name(int i)
{
    static char n[CFG_MAX][24];
    if (i < 0 || i >= ncfg) return "";
    int k = 0;
    for (; cfgs[i].file[k] && cfgs[i].file[k] != '.' && k < 23; k++) n[i][k] = cfgs[i].file[k];
    n[i][k] = 0;
    return n[i];
}
int  bm_osd_model(void) { return sel_cfg; }
int  bm_osd_model_changed(void) { return sel_cfg != cur_cfg; }
int  bm_osd_hdmi_native(void) { return hdmi_native > 0 ? hdmi_native : 0; }   /* 0 1080p, 1 monitor, 2 720p, 4 auto */
int  bm_osd_hdmi_auto_res(void) { return hdmi_auto_res; }
int  bm_osd_hdmi_changed(void) { return hdmi_native != hdmi_native_boot; }
void bm_osd_hdmi_native_set(int on) { if (hdmi_native >= 0) hdmi_native = on >= 0 && on <= 4 && on != 3 ? on : 4; }
int  bm_osd_needs_restart(void)
{
    return sel_cfg != cur_cfg || hd_changed || real_flp != real_flp_boot || real_flpw != real_flpw_boot || nfloppy != nfloppy_boot || hdmi_native != hdmi_native_boot || bm_osd_fakeid_changed() ||
           msys.kick != msys_boot.kick || msys.ecs != msys_boot.ecs ||
           msys.ntsc != msys_boot.ntsc || msys.chip_kb != msys_boot.chip_kb || msys.z2_mb != msys_boot.z2_mb || msys.z3_mb != msys_boot.z3_mb;
}
void bm_osd_model_set(int i)
{
    if (i < 0 || i >= ncfg) return;
    sel_cfg = i;
    sys_from_text(&msys, cfgs[i].text);
}

void bm_osd_kick_text(char *buf, int n)
{
    const char *t = sel_cfg >= 0 ? cfgs[sel_cfg].text : "";
    int eff = kick_effective(msys.kick, t);
    char b[80];
    const char *name = eff >= 0 ? roms[eff].file : eff == -2 ? "AROS" : (lang_en ? "BUILT-IN" : "EINGEBAUT");
    if (msys.kick == -1) {
        scopy(b, "AUTO ", sizeof b);
        sappend(b, name, sizeof b);
    } else if (msys.kick == -2 && eff != -2) {
        scopy(b, lang_en ? "AROS MISSING" : "AROS FEHLT", sizeof b);
    } else scopy(b, name, sizeof b);
    if (eff >= 0 && roms[eff].enc && !rom_key_len)   /* v1.39: Amiga Forever ROM without its key */
        scopy(b, lang_en ? "ROM.KEY MISSING" : "ROM.KEY FEHLT", sizeof b);
    scopy(buf, b, n);
}

void bm_osd_kick_step(int dir)
{
    /* AUTO, the files, AROS (if there), built-in */
    int list[ROM_MAX + 3], n = 0, at = 0;
    list[n++] = -1;
    for (int i = 0; i < nrom; i++) if (!roms[i].aros) list[n++] = i;
    if (aros_idx >= 0) list[n++] = -2;
    list[n++] = -3;
    for (int i = 0; i < n; i++) if (list[i] == msys.kick) at = i;
    msys.kick = list[(at + dir + n) % n];
}

int  bm_osd_ecs(void) { return msys.ecs; }
void bm_osd_ecs_set(int on) { msys.ecs = !!on; }
int  bm_osd_ntsc(void) { return msys.ntsc; }
int  bm_osd_ntsc_pending(void) { return msys.ntsc != msys_boot.ntsc; }   /* v1.14: HDMI could not follow live - restart */
/* v1.09: PAL/NTSC straight away - HDMI 50/60 Hz and the Amiga (reset into
   the new standard), by core 2 (bm_ntsc_service); when HDMI cannot follow
   without a restart, nothing changes until the restart: PAL never shows on
   anything but 50 Hz */
static volatile int ntsc_live_req;
void bm_osd_ntsc_set(int on) { msys.ntsc = !!on; ntsc_live_req = 1; }
/* v2.08: a Picasso96 screen runs at the machine's rate, or all of it at 60 Hz
   when its mode says so (bm_rtgrate.h) */
#include "bm_rtgrate.h"
#include "bm_hd.h"
static void rtg_rate_service(void)
{
    static struct rtgrate st;
    extern int aga_hdmi_retime(int ntsc), aga_hdmi_was50;
    extern void aga_glue_rtg_beam(int ntsc);
    volatile struct bmhd_rtg *r = bm_hd_rtg();
    if (!r || r->magic != BMHD_RTG_MAGIC) return;
    uint64_t t, f;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t)); __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    uint32_t hz = bm_hd_rtg_hz();
    int todo = rtgrate_step(&st, !bm_boot_ntsc, r->on != 0, hz, t, f);
    if (!todo) return;
    if (todo & (RTGRATE_BEAM50 | RTGRATE_BEAM60)) {
        aga_glue_rtg_beam((todo & RTGRATE_BEAM60) != 0);
        kprintf("[RTG] the Picasso96 mode asks for %u Hz, the Amiga runs at %d\n", hz, todo & RTGRATE_BEAM60 ? 60 : 50);
    }
    /* back to 50 only where HDMI sent 50 before: a monitor without it stays at 60 */
    if (todo & RTGRATE_HDMI60) st.hdmi = aga_hdmi_retime(1) == 0 && aga_hdmi_was50;
    if (todo & RTGRATE_HDMI50) { aga_hdmi_retime(0); st.hdmi = 0; }
}
void bm_ntsc_service(void)                 /* core 2 */
{
    rtg_rate_service();
    if (!ntsc_live_req) return;
    ntsc_live_req = 0;
    if (msys.ntsc == msys_boot.ntsc) return;
    extern int aga_hdmi_retime(int ntsc);
    extern void aga_glue_standard_now(int ntsc);
    extern void frf_vcia_guest_soft_reset_request(void);
    int ntsc = msys.ntsc;
    if (aga_hdmi_retime(ntsc) != 0) return;            /* stays for the restart */
    aga_glue_standard_now(ntsc);
    msys_boot.ntsc = ntsc;
    bm_boot_ntsc = ntsc;
    frf_vcia_guest_soft_reset_request();
    kprintf("[BM-CFG] %s now: HDMI %d Hz, Amiga reset\n", ntsc ? "NTSC" : "PAL", ntsc ? 60 : 50);
}
int  bm_osd_chip_kb(void) { return msys.chip_kb; }
void bm_osd_chip_step(int dir)
{
    static const int v[3] = { 512, 1024, 2048 };
    int i = msys.chip_kb == 512 ? 0 : msys.chip_kb == 1024 ? 1 : 2;
    i += dir;
    msys.chip_kb = v[i < 0 ? 0 : i > 2 ? 2 : i];
}
int  bm_osd_z2_mb(void) { return msys.z2_mb; }
void bm_osd_z2_step(int dir) { (void)dir; msys.z2_mb = msys.z2_mb ? 0 : 8; msys.z3_mb = msys.z2_mb ? 0 : 128; }
int  bm_osd_fakeid(void) { return fakeid; }
void bm_osd_fakeid_step(int dir) { (void)dir; fakeid = !fakeid; }    /* off, UAE */
int  bm_osd_fakeid_changed(void) { return fakeid != (int)bm_boot_fakeid; }
int  bm_osd_z3_mb(void) { return msys.z3_mb; }
void bm_osd_z3_step(int dir)
{
    static const int v[7] = { 0, 16, 32, 64, 128, 256, 512 };
    int i = 0;
    for (int k = 0; k < 7; k++) if (v[k] == msys.z3_mb) i = k;
    i += dir;
    msys.z3_mb = v[i < 0 ? 0 : i > 6 ? 6 : i];
}
int  bm_osd_lang_en(void) { return lang_en; }
void bm_osd_lang_step(int dir)                 /* English, Deutsch, the others; v2.04: back as well (issue #90) */
{
    int n = 2 + nlangs, k = (lang_sel + n + (dir < 0 ? -1 : 1)) % n;
    scopy(lang_want, k == 0 ? "en" : k == 1 ? "de" : langs[k - 2].code, sizeof lang_want);
    lang_sel = k;
}
const char *bm_osd_lang_name(void) { return lang_sel == 0 ? "English" : lang_sel == 1 ? "Deutsch" : langs[lang_sel - 2].name; }
/* a text of the menu in the language from a file; else as it is */
const char *bm_lang_tr(const char *s) { return lang_sel >= 2 ? bm_lang_find(&langs[lang_sel - 2], s) : s; }
int  bm_osd_sd_ok(void) { return sd_ok && !first_start_pending; }
int  bm_first_start_busy(void) { return first_start_pending; }   /* v1.11: aga_hvs.c keeps the start picture */   /* v0.93: not while the first start makes the card */
int  bm_osd_sd_err(void) { return sd_err; }
int  bm_osd_pause(void) { return pause_on; }
/* core 1 (frf_tinyusb_pad.c): a pad's buttons -> Amiga. Returns the logical
   buttons (bit 0 fire, bit 1 fire 2, bit 2 fire 3 as before); *up: the jump
   button is held, *autof: the autofire button is held. first: this is the
   first pad (its buttons are what the menu learns from). */
#include "bm_padmap.h"
static void pm_load(void)
{
    char k[8] = "padmap1", c[64];
    for (int i = 0; i < PM_MAPS; i++) {
        k[6] = (char)('1' + i);
        kv_get(ini_text, k, c, sizeof c);
        if (!pm_parse(c, &padmaps[i])) padmaps[i].key = 0;
    }
    /* v1.71: a setup made with v1.70 has not set the rows yet - once; Save keeps it.
       And v1.70 took fire and fire 2 along from the controller's own buttons 1
       and 2: back to cross and circle */
    kv_get(ini_text, "pad_names", c, sizeof c);
    pm_named = ieq(c, "2") ? 2 : ieq(c, "on") ? 1 : 0;
    for (int i = 0; i < PM_MAPS && pm_named < 2; i++) {
        const uint8_t *s = padmaps[i].src;
        int f = bm_pad_fire, g = bm_pad_fire2;
        if (!padmaps[i].key) continue;
        if (f >= 1 && f <= PM_BUTTONS && g >= 1 && g <= PM_BUTTONS && s[f - 1] == 1 && s[g - 1] == 2 && s[0] && s[1]) { bm_pad_fire = 1; bm_pad_fire2 = 2; }
        if (!pm_named) pm_rows();
        pm_named = 2;
    }
    if (pm_named) pm_rows();          /* v1.76: no rows of their own any more - by the names, whatever was saved */
    pm_count();
}
static void pm_save(void)
{
    char k[8] = "padmap1", c[64];
    for (int i = 0; i < PM_MAPS; i++) {
        k[6] = (char)('1' + i);
        if (!padmaps[i].key && !kv_has(ini_text, k)) continue;
        pm_text(&padmaps[i], c);
        kv_set(ini_text, &ini_len, INI_CAP, k, c);
    }
    if (pm_named || kv_has(ini_text, "pad_names")) kv_set(ini_text, &ini_len, INI_CAP, "pad_names", pm_named ? "2" : "off");
}

/* the controller's part of bm-amiga.ini */
static void pads_to_ini(void)
{
    char b[16];
    static const char *const k[15] = { "pad_fire", "pad_fire2", "pad_up", "pad_auto", "pad_rate", "pad_menu",
                                       "pad_green", "pad_yellow", "pad_rew", "pad_ffw", "pad_play", "pad_l2", "pad_r2", "pad_select", "pad_home" };
    volatile int *v[15] = { &bm_pad_fire, &bm_pad_fire2, &bm_pad_up, &bm_pad_auto, &bm_pad_rate, &bm_pad_menu,
                            &bm_pad_green, &bm_pad_yellow, &bm_pad_rew, &bm_pad_ffw, &bm_pad_play, &bm_pad_l2, &bm_pad_r2, &bm_pad_sel, &bm_pad_home };
    kv_set(ini_text, &ini_len, INI_CAP, "pad_cd32", bm_pad_cd32 ? "on" : "off");
    for (int i = 0; i < 15; i++) { itoa_s(b, *v[i]); kv_set(ini_text, &ini_len, INI_CAP, k[i], b); }
    pm_save();
    kv_set(ini_text, &ini_len, INI_CAP, "pad_port", bm_pad_port1 ? "port1" : "port2");
    pp_to_ini();
}
/* v1.76: that part alone, on the card at once: what else was changed in the
   menu and not saved stays unsaved */
static int pads_store(void)
{
    if (!bm_osd_sd_ok()) return -3;
    if (!ini_text) return -3;
    pads_to_ini();
    bm_fat_invalidate();
    bm_file_t f;
    if (bm_fat_find("amiga/dat/bm-amiga.ini", &f)) return -4;
    return bm_fat_rewrite(&f, ini_text, ini_len) ? -5 : 0;
}
#include "bm_padprof.h"

/* raw as bm_pad_setup() gives it: 28 buttons, above them what is known about the controller */
uint32_t bm_pad_map(uint32_t raw, int first, int *up, int *autof)
{
    const int own = (raw & PM_F_SETUP) != 0, kind = (int)(raw >> 28 & 3u), menu = bm_pad_menu;
    raw &= 0x0fffffffu;
    if (first) bm_pad_raw = raw;
    uint32_t used = 0, l = 0;
    #define HELD(n) ((n) > 0 && (raw >> ((n) - 1)) & 1u)
    if (first) bm_pad_menu_held = HELD(menu);
    if (menu > 0) used |= 1u << (menu - 1);                     /* v1.50: the menu's button is nothing else */
    *up = *autof = 0;
    if (bm_pad_cd32) {                                          /* v1.71: laid out as the CD32's pad, whatever is set below */
        for (int i = 0; i < PM_FIXED; i++) { int n = pm_fixed[kind][i]; if (HELD(n) && !(used & (1u << (n - 1)))) l |= pm_bit[i]; }
        return l;
    }
    int f1 = bm_pad_fire, f2 = bm_pad_fire2, ju = bm_pad_up, au = bm_pad_auto;
    if (HELD(f1)) l |= 1u;
    if (HELD(f2)) l |= 2u;
    if (f1 > 0) used |= 1u << (f1 - 1);
    if (f2 > 0) used |= 1u << (f2 - 1);
    if (ju > 0) used |= 1u << (ju - 1);
    if (au > 0) used |= 1u << (au - 1);
    if ((raw & ~used) & 4u && !(used & 4u)) l |= 4u;           /* button 3: fire 3 as before, when free */
    if (own) {                                                  /* v1.71: a setup: its other buttons arrive too */
        const int x[PM_FIXED] = { 0, 0, bm_pad_green, bm_pad_yellow, bm_pad_ffw, bm_pad_rew, bm_pad_play, bm_pad_l2, bm_pad_r2, bm_pad_sel, bm_pad_home };
        for (int i = 2; i < PM_FIXED; i++) if (HELD(x[i]) && !(used & (1u << (x[i] - 1)))) l |= pm_bit[i];
    }
    *up = HELD(ju);
    *autof = HELD(au);
    #undef HELD
    return l;
}
int  bm_osd_afilter(void) { return afilter; }
void bm_osd_afilter_set(int m)
{
    extern void aga_hdmi_filter(int mode);
    afilter = m < 0 || m > 2 ? 0 : m;
    aga_hdmi_filter(afilter);                 /* HF_OFF 0, HF_A500 1, HF_A1200 2 */
}
int  bm_osd_cdmusic(void) { return cdmusic_vol; }
void bm_osd_cdmusic_step(int dir)
{
    extern void bm_cdda_volume(int pct);
    int v = cdmusic_vol + 10 * dir;
    cdmusic_vol = v < 0 ? 0 : v > 100 ? 100 : v;
    bm_cdda_volume(cdmusic_vol);
}
int  bm_osd_floppyvol(void) { return floppy_vol; }
void bm_osd_floppyvol_step(int dir)
{
    extern void bm_floppysnd_volume(int pct);
    int v = floppy_vol + 10 * dir;
    floppy_vol = v < 0 ? 0 : v > 100 ? 100 : v;
    bm_floppysnd_volume(floppy_vol);
}
int  bm_osd_stereo(void) { return stereo_i; }
void bm_osd_stereo_set(int i)
{
    extern void aga_audio_stereo(int i);
    stereo_i = i < 0 ? 0 : i > 4 ? 4 : i;
    aga_audio_stereo(stereo_i);
}
int  bm_osd_pseudo(void)    { return pseudo_pct; }
int  bm_osd_pseudo_ms(void) { return pseudo_ms; }
void bm_osd_pseudo_step(int dir)
{
    extern void aga_audio_pseudo(int pct, int ms);
    int v = pseudo_pct + 10 * dir;
    pseudo_pct = v < 0 ? 0 : v > 100 ? 100 : v;
    aga_audio_pseudo(pseudo_pct, pseudo_ms);
}
void bm_osd_pseudo_ms_step(int dir)
{
    static const int st[6] = { 1, 3, 6, 12, 18, 23 };
    int k = 0;
    for (int i = 0; i < 6; i++) if (st[i] <= pseudo_ms) k = i;
    k += dir;
    pseudo_ms = st[k < 0 ? 0 : k > 5 ? 5 : k];
    bm_osd_pseudo_step(0);
}
int  bm_osd_mouse_pct(void) { return bm_mouse_pct; }
/* v1.37: CPU speed - full, then from the fastest CPU down to the A500 */
const char *bm_osd_cpuspeed_name(int en)
{
    int cpu_speed_i = bm_cpu_speed_get(NULL);
    return cpu_speeds[cpu_speed_i].name ? cpu_speeds[cpu_speed_i].name : en ? "Full (JIT)" : "Voll (JIT)";
}
void bm_osd_cpuspeed_step(int dir)
{
    int cpu_speed_i = bm_cpu_speed_get(NULL);
    int i = cpu_speed_i + (dir > 0 ? 1 : dir < 0 ? -1 : 0);
    if (i < 0) i = 0;
    if (i >= NCPUSPEED) i = NCPUSPEED - 1;
    if (i == cpu_speed_i) return;
    cpu_speed_apply(i);
    kprintf("[BM-CFG] CPU speed: %s\n", bm_osd_cpuspeed_name(1));
}
/* v1.52: C:CPUSpeed on the Amiga (bm_hd.c). Index as in cpu_speeds[];
   only until power-off - like the menu, it is saved only with "Save". */
int bm_cpu_speed_set(int i)
{
    if (i < 0 || i >= NCPUSPEED) return -1;
    if (i != bm_cpu_speed_get(NULL)) {
        cpu_speed_apply(i);
        kprintf("[BM-CFG] CPU speed from the Amiga (CPUSpeed): %s\n", bm_osd_cpuspeed_name(1));
    }
    return 0;
}
void bm_osd_mouse_step(int dir)
{
    static const int st[7] = { 50, 75, 100, 125, 150, 200, 250 };
    int k = 2;
    for (int i = 0; i < 7; i++) if (st[i] <= bm_mouse_pct) k = i;
    k += dir;
    if (k < 0) k = 0;
    if (k > 6) k = 6;
    bm_mouse_pct = st[k];
}
int  bm_osd_turbo(void) { return floppy_turbo; }
void bm_osd_turbo_set(int on)
{
    extern int aga_disk_turbo;
    floppy_turbo = !!on;
    aga_disk_turbo = floppy_turbo ? 64 : 1;
    kprintf("[IPF] Floppy turbo: DMA x%d\n", aga_disk_turbo);
}
/* Pi4000: the Pi's ARM clock, 100 90 80 70 60 % of the most the firmware
   allows (never below its minimum). Set at once by core 2, kept by Save. */
static volatile uint32_t pi_clock_mhz;
int  bm_osd_clock_pct(void) { return pi_clock_pct; }
int  bm_osd_clock_mhz(void) { return (int)pi_clock_mhz; }
void bm_osd_clock_set(int pct)
{
    if (pct < 60) pct = 60;
    if (pct > 100) pct = 100;
    pi_clock_pct = pct;
    __atomic_store_n(&pi_clock_req, 1, __ATOMIC_RELEASE);
}
void bm_clock_service(void)              /* core 2 */
{
    /* Pi4000: set the clock and watch it - every 2 s the firmware is asked
       what the ARM really runs at, how warm it is and whether it holds the
       clock back (GET_THROTTLED). A Pi 3 that reaches about 80 C is slowed
       down by its firmware whatever was set: Turrican 2 smooth after a cold
       start, stuttering minutes later "even at 100 %". Changes go to the log. */
    extern int aga_arm_clock(uint32_t set_hz, uint32_t *cur, uint32_t *mx, uint32_t *mn,
                             uint32_t *meas, int *temp_c, uint32_t *thr);
    static uint64_t next;
    static uint32_t mx_known, last_thr = ~0u, last_meas;
    static int last_temp_band = -1;
    {   extern volatile int bm_cd32_seen;
        if (bm_cd32_seen == 1) { bm_cd32_seen = 2; kprintf("[BM-CFG] a program reads a CD32 pad's buttons (CD32 pad: %s)\n", bm_pad_cd32 ? "on" : "off"); } }
    uint64_t now, f;
    __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(now));
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
    if (now < 10 * f) return;                          /* boot: core 0 still uses the mailbox */
    int pend = __atomic_load_n(&pi_clock_req, __ATOMIC_ACQUIRE);
    if (!pend && now < next) return;
    next = now + 2 * f;
    uint32_t cur = 0, mx = 0, mn = 0, meas = 0, thr = 0;
    int temp = -1;
    uint32_t want = 0;
    if (pend && mx_known) {
        want = (uint32_t)((uint64_t)mx_known * (uint32_t)pi_clock_pct / 100u);
        want -= want % 1000000u;
        if (want < 600000000u) want = 600000000u;
    }
    if (aga_arm_clock(want, &cur, &mx, &mn, &meas, &temp, &thr)) return;
    if (mx >= 600000000u && mx <= 2000000000u) mx_known = mx;
    else return;                                       /* not a real answer */
    if (pend && want) {
        __atomic_store_n(&pi_clock_req, 0, __ATOMIC_RELEASE);
        kprintf("[BM-CFG] Pi-Takt %d %%: %u MHz eingestellt (hoechstens %u)\n",
                pi_clock_pct, cur / 1000000u, mx / 1000000u);
    }
    pi_clock_mhz = cur / 1000000u;
    int band = temp < 0 ? -1 : temp / 5;
    uint32_t m = (meas + 500000u) / 1000000u;
    int jump = (m > last_meas ? m - last_meas : last_meas - m) >= 50;
    if ((thr & 0xFu) != (last_thr & 0xFu) || jump || (band != last_temp_band && temp >= 70)) {
        kprintf("[BM-CFG] Pi: %u MHz gemessen (eingestellt %u), %d C%s%s%s%s\n",
                m, pi_clock_mhz, temp,
                (thr & 1) ? ", Unterspannung" : "",
                (thr & 2) ? ", Takt begrenzt" : "",
                (thr & 4) ? ", gedrosselt" : "",
                (thr & 8) ? ", Temperaturgrenze" : "");
    }
    last_thr = thr; last_meas = m; last_temp_band = band;
}
void bm_osd_pause_set(int on) { pause_on = !!on; }
int  bm_osd_audio_jack(void) { return audio_jack; }
void bm_osd_audio_jack_set(int on)
{
    extern void aga_pwm_select(int jack);
    audio_jack = !!on;
    if (on) audio_usb = 0;
    aga_pwm_select(audio_jack);
}
/* v1.22: 0 HDMI, 1 jack, 2 USB (USB only while a USB sound device is there) */
int  bm_osd_audio_usb(void) { extern volatile int aga_usb_audio_present; return audio_usb && aga_usb_audio_present; }
int  bm_osd_audio_out(void) { return bm_osd_audio_usb() ? 2 : audio_jack ? 1 : 0; }
void bm_osd_audio_out_set(int v)
{
    extern void aga_pwm_select(int jack);
#ifdef AGA_PI5                  /* the menu's step over the jack goes to the other output */
    extern volatile int aga_usb_audio_present;
    if (v == 1) v = aga_usb_audio_present && !bm_osd_audio_usb() ? 2 : 0;
#endif
    audio_usb = v == 2;
    audio_jack = v == 1;
    aga_pwm_select(audio_jack);
}
int  bm_osd_kbjoy(void) { return bm_kbjoy_layout; }
void bm_osd_kbjoy_set(int l) { bm_kbjoy_layout = (l < 0 || l > 4) ? 0 : l; }

/* joyport1 of the .uae, UAE's names: kbd2 arrows, kbd1 keypad, kbd3 WASD */
static int kbjoy_from_text(const char *t)
{
    char v[24];
    kv_get(t, "joyport1", v, sizeof v);
    if (!v[0]) return 1;                        /* default: arrows + left Ctrl */
    if (ieq(v, "kbd2")) {
        kv_get(t, "joyport1_fire2", v, sizeof v);   /* v1.79, our own: older versions and UAE see plain arrows */
        return ieq(v, "alt") ? 4 : 1;
    }
    if (ieq(v, "kbd1")) return 2;
    if (ieq(v, "kbd3")) return 3;
    return 0;                                   /* none, joy0 ...: no keyboard joystick */
}

static void ini_now(const char *key, int on)
{
    bm_file_t f;
    if (!sd_ok || !ini_text) return;
    kv_set(ini_text, &ini_len, INI_CAP, key, on ? "on" : "off");
    bm_fat_invalidate();
    if (bm_fat_find("amiga/dat/bm-amiga.ini", &f) || bm_fat_rewrite(&f, ini_text, ini_len))
        kprintf("[BM-CFG] %s=%s not written to bm-amiga.ini\n", key, on ? "on" : "off");
}

/* v1.94: F11 -> System -> Log. At once, and noted without "Save": whoever looks
   for a fault restarts next. Only this line changes in the file - ini_text is
   what is on the card. Runs where Save runs. */
void bm_osd_log_set(int on)
{
    extern volatile int bm_log_want;
    bm_log_want = !!on;
    ini_now("log", on);
}
/* v1.98: F11 -> Bluetooth, at the top: at once and noted without "Save", as WLAN */
void bm_osd_bt_set(int on)
{
    extern volatile int bm_bt_enable;
    bm_bt_enable = !!on;
    ini_now("bluetooth", on);
}

void bm_osd_defaults(void)
{
    if (sel_cfg < 0) return;
    sys_from_text(&msys, def_text_for(cfgs[sel_cfg].file, cfgs[sel_cfg].text));
}

/* F11 -> AUSSCHALTEN: wait until the Amiga leaves its drives alone (its
   file systems write their buffers a few seconds after the last change),
   then stop it, save floppies and the clock - and say so. Core 2. */
static volatile int off_state;          /* 0, 1 waiting, 2 safe to switch off */
static uint64_t off_since;
void bm_osd_shutdown(void)
{
    if (off_state) return;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(off_since));
    off_state = 1;
    kprintf("[BM-CFG] switching off: waiting for the drives\n");
}
int bm_osd_off_state(void) { return off_state; }
/* v1.94: before an update (bm_update.c). first: the menu stays, the Amiga runs
   on a moment and writes what it still has. Later: 1 once its drives were quiet
   for 3 s (15 s at most); then it stands still until the restart. */
int bm_upd_drives_quiet(int first)
{
    extern volatile uint64_t bm_hd_last_req;
    extern void frf_osd_set_cpu_pause(int on);
    extern int bm_rtc_save(void);
    static uint64_t since;
    uint64_t t, f;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    if (first) { since = t; frf_osd_set_cpu_pause(0); return 0; }
    uint64_t last = bm_hd_last_req > since ? bm_hd_last_req : since;
    if (t - last < 3 * f && t - since < 15 * f) return 0;
    frf_osd_set_cpu_pause(1);
    bm_adf_flush_all();
    if (sd_ok) bm_rtc_save();
    return 1;
}
void bm_upd_let_go(void) { extern void frf_osd_set_cpu_pause(int on); frf_osd_set_cpu_pause(1); }   /* as in the menu, which is still open */
int bm_cf_going(void); static void cf_change(void);       /* bm_conf.h */
void bm_off_service(void)
{
    extern volatile uint64_t bm_hd_last_req;
    extern void frf_osd_set_cpu_pause(int on);
    extern int bm_rtc_save(void);
    if (off_state != 1) return;
    uint64_t t, f;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    uint64_t last = bm_hd_last_req > off_since ? bm_hd_last_req : off_since;
    if (t - last < 3 * f && t - off_since < 15 * f) return;   /* 3 s quiet, 15 s at most */
    frf_osd_set_cpu_pause(1);
    bm_adf_flush_all();
    if (sd_ok) bm_rtc_save();
    if (bm_cf_going()) { cf_change(); return; }   /* v2.04: not off, but on with another configuration */
    {   /* the access point is told, or the next start's key exchange fails */
        extern void bm_wlan_sign_off(void) __attribute__((weak));
        if (bm_wlan_sign_off) bm_wlan_sign_off();
    }
    off_state = 2;
    kprintf("[BM-CFG] safe to switch off\n");
    {   /* the log (if on) gets its last lines, then the Pi stops for real */
        extern void bm_log_flush(void) __attribute__((weak));
        if (bm_log_flush) bm_log_flush();
        extern void bm_pi_poweroff(void);
        uint64_t t0, f2, t2;
        __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t0)); __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f2));
        do __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t2)); while (t2 - t0 < f2);   /* "JETZT AUSSCHALTEN" a second on screen */
        bm_pi_poweroff();
    }
}

/* the welcome window's "Weiter": willkommen=aus in bm-amiga.ini */
int bm_osd_welcome_done(void)
{
    if (!sd_ok || !ini_text) return -1;
    kv_set(ini_text, &ini_len, INI_CAP, "willkommen", "aus");
    bm_fat_invalidate();
    bm_file_t f;
    if (bm_fat_find("amiga/dat/bm-amiga.ini", &f)) return -2;
    if (bm_fat_rewrite(&f, ini_text, ini_len)) return -3;
    kprintf("[BM-CFG] Willkommensfenster: aus\n");
    return 0;
}

void bm_osd_restart(void)
{
    kprintf("[BM-CFG] restart\n");
    bm_pi_reboot();
}

/* how a setting of bm-amiga.ini reads that a configuration keeps (bm_conf.h) */
static void ini_live(const char *key, char *v)
{
    extern volatile int bm_follow_on, bm_cd_auto, bm_usb_auto, bm_rtg32;
    v[0] = 0;
    if (ieq(key, "cpu")) scopy(v, cpu_speeds[bm_cpu_speed_get(NULL)].key, 16);
    else if (ieq(key, "chipspeed")) scopy(v, (bm_chip_read() & CHIP_FAST) ? "fast" : "real", 16);
    else if (ieq(key, "identify")) scopy(v, fakeid ? "uae" : "off", 16);
    else if (ieq(key, "turbo")) scopy(v, floppy_turbo ? "on" : "off", 16);
    else if (ieq(key, "realfloppy")) scopy(v, real_flp < 0 ? "off" : real_flp ? "df1" : "df0", 16);
    else if (ieq(key, "stereo")) itoa_s(v, stereo_i);
    else if (ieq(key, "pseudostereo")) itoa_s(v, pseudo_pct);
    else if (ieq(key, "stereodelay")) itoa_s(v, pseudo_ms);
    else if (ieq(key, "filter")) scopy(v, afilter == 1 ? "a500" : afilter == 2 ? "a1200" : "off", 16);
    else if (ieq(key, "smoothscroll")) scopy(v, bm_follow_on == 2 ? "hdmi" : bm_follow_on ? "on" : "off", 16);
    else if (ieq(key, "cd0auto")) scopy(v, bm_cd_auto ? "on" : "off", 16);
    else if (ieq(key, "usbauto")) scopy(v, bm_usb_auto ? "on" : "off", 16);
    else if (ieq(key, "rtg32")) scopy(v, bm_rtg32 == 1 ? "argb" : bm_rtg32 == 2 ? "bgra" : "both", 16);
    else if (ieq(key, "pad_setup")) scopy(v, bm_pp_name(bm_pp_current()), 40);
    else if (ieq(key, "pad_named")) itoa_s(v, pm_named != 0);
    else if (ieq(key, "pad_fire")) itoa_s(v, bm_pad_fire);
    else if (ieq(key, "pad_fire2")) itoa_s(v, bm_pad_fire2);
    else if (ieq(key, "pad_up")) itoa_s(v, bm_pad_up);
    else if (ieq(key, "pad_auto")) itoa_s(v, bm_pad_auto);
    else if (ieq(key, "pad_rate")) itoa_s(v, bm_pad_rate);
    else if (ieq(key, "pad_port")) scopy(v, bm_pad_port1 ? "port1" : "port2", 16);
    else if (ieq(key, "pad_cd32")) scopy(v, bm_pad_cd32 ? "on" : "off", 16);
}
/* everything the menu shows into A4000.uae and bm-amiga.ini on the card */
static int save_all(const int disp[BMD_N])
{
    if (!sd_ok || sel_cfg < 0) return -1;
    cfg_t *c = &cfgs[sel_cfg];
    sys_to_text(&msys, c);
    if (sel_cfg == cur_cfg)                      /* the disks in the drives now */
        for (int d = 0; d < 4; d++) {
            if (d == real_flp_boot) continue;    /* a real drive: the ADF noted there is for when it is off again */
            char k[8] = "floppy0";
            k[6] = (char)('0' + d);
            kv_set(c->text, &c->len, CFG_CAP, k, bm_flp_drive_name(d)[0] ? drv_path[d] : "");
        }
    {
        char b[4] = "4";
        b[0] = (char)('0' + nfloppy);
        kv_set(c->text, &c->len, CFG_CAP, "nr_floppies", b);
    }
    if (disp)
        for (int i = 0; i < BMD_N; i++) {
            char b[16];
            itoa_s(b, disp[i]);
            kv_set(c->text, &c->len, CFG_CAP, disp_keys[i], b);
        }
    if (!ini_text) {
        ini_text = bm_alloc(INI_CAP);
        if (!ini_text) return -2;
        ini_len = 0;
    }
    kv_set(ini_text, &ini_len, INI_CAP, "lang", lang_want);       /* of a file that is not there now, too */
    kv_set(ini_text, &ini_len, INI_CAP, "pause", pause_on ? "on" : "off");
    {   char b[16]; itoa_s(b, cdmusic_vol); kv_set(ini_text, &ini_len, INI_CAP, "cdmusic", b); }
    {   char b[16]; itoa_s(b, floppy_vol); kv_set(ini_text, &ini_len, INI_CAP, "floppysound", b); }
    {   char b[16]; itoa_s(b, pseudo_pct); kv_set(ini_text, &ini_len, INI_CAP, "pseudostereo", b);
        itoa_s(b, pseudo_ms); kv_set(ini_text, &ini_len, INI_CAP, "stereodelay", b); }
    kv_set(ini_text, &ini_len, INI_CAP, "quickstart", qs_on ? "on" : "off");
    kv_set(ini_text, &ini_len, INI_CAP, "realfloppy", real_flp < 0 ? "off" : real_flp ? "df1" : "df0");
    kv_set(ini_text, &ini_len, INI_CAP, "realfloppy_write", real_flpw ? "on" : "off");
    kv_set(ini_text, &ini_len, INI_CAP, "turbo", floppy_turbo ? "on" : "off");
    kv_set(ini_text, &ini_len, INI_CAP, "cpu", cpu_speeds[bm_cpu_speed_get(NULL)].key);
    { extern volatile int bm_follow_on; kv_set(ini_text, &ini_len, INI_CAP, "smoothscroll", bm_follow_on == 2 ? "hdmi" : bm_follow_on ? "on" : "off"); }
    kv_set(ini_text, &ini_len, INI_CAP, "chipspeed", (bm_chip_read() & CHIP_FAST) ? "fast" : "real");
    {   char b[16]; b[0] = (char)('0' + stereo_i); b[1] = 0; kv_set(ini_text, &ini_len, INI_CAP, "stereo", b);
        itoa_s(b, bm_mouse_pct); kv_set(ini_text, &ini_len, INI_CAP, "maus", b);
        kv_set(ini_text, &ini_len, INI_CAP, "filter", afilter == 1 ? "a500" : afilter == 2 ? "a1200" : "off"); }
    pads_to_ini();
    {
        kv_set(ini_text, &ini_len, INI_CAP, "kb_auto", bm_kb_auto ? "on" : "off");
        kv_set(ini_text, &ini_len, INI_CAP, "rctrl", bm_rctrl_ramiga ? "amiga" : "ctrl");
        { extern volatile int bm_bt_enable; kv_set(ini_text, &ini_len, INI_CAP, "bluetooth", bm_bt_enable ? "on" : "off"); }
        { extern volatile int bm_anet_lan; kv_set(ini_text, &ini_len, INI_CAP, "amiganet", bm_anet_lan ? "lan" : "nat"); }
        { extern volatile int bm_lan_on; kv_set(ini_text, &ini_len, INI_CAP, "lan", bm_lan_on ? "on" : "off"); }
        { extern volatile int bm_cd_auto; kv_set(ini_text, &ini_len, INI_CAP, "cd0auto", bm_cd_auto ? "on" : "off"); }
        kv_set(ini_text, &ini_len, INI_CAP, "identify", fakeid ? "uae" : "off");
        { extern volatile int bm_usb_auto; kv_set(ini_text, &ini_len, INI_CAP, "usbauto", bm_usb_auto ? "on" : "off"); }
        { extern volatile int bm_rtg32; kv_set(ini_text, &ini_len, INI_CAP, "rtg32", bm_rtg32 == 1 ? "argb" : bm_rtg32 == 2 ? "bgra" : "both"); }
        { char t[USBOWN_TEXT]; usbown_text(bm_usb_own_want, t); kv_set(ini_text, &ini_len, INI_CAP, "usbamiga", t); }
    }
    {   char t[4] = { (char)('0' + pi_clock_pct / 100), (char)('0' + pi_clock_pct / 10 % 10), (char)('0' + pi_clock_pct % 10), 0 };
        kv_set(ini_text, &ini_len, INI_CAP, "takt", pi_clock_pct == 100 ? "100" : t + 1); }
    kv_set(ini_text, &ini_len, INI_CAP, "audio", audio_usb ? "usb" : audio_jack ? "jack" : "hdmi");
    {
        static const char *const jp[5] = { "none", "kbd2", "kbd1", "kbd3", "kbd2" };
        char v[8];
        kv_set(c->text, &c->len, CFG_CAP, "joyport1", jp[bm_kbjoy_layout]);
        kv_get(c->text, "joyport1_fire2", v, sizeof v);
        if (v[0] || bm_kbjoy_layout == 4) kv_set(c->text, &c->len, CFG_CAP, "joyport1_fire2", bm_kbjoy_layout == 4 ? "alt" : "none");
    }

    /* the card belongs to the kernel alone (no Amiga SD driver) */
    bm_fat_invalidate();
    char p[96];
    bm_file_t f;
    path2(p, sizeof p, "amiga/config/", c->file);
    if (bm_fat_find(p, &f)) return -4;          /* built-in only, no file */
    if (bm_fat_rewrite(&f, c->text, c->len)) return -5;
    if (bm_fat_find("amiga/dat/bm-amiga.ini", &f)) return -6;
    if (bm_fat_rewrite(&f, ini_text, ini_len)) return -7;
    sync_hdmi(msys.ntsc);                       /* 50 Hz PAL / 60 Hz NTSC */
    return 0;
}
int bm_osd_save_restart(const int disp[BMD_N])
{
    int rc = save_all(disp);
    if (rc) return rc;
    const cfg_t *c = &cfgs[sel_cfg];
    if (!bm_osd_needs_restart()) {
        kprintf("[BM-CFG] saved %s\n", c->file);
        return 0;
    }
    kprintf("[BM-CFG] saved %s, restarting\n", c->file);
    bm_pi_reboot();
}
#include "bm_conf.h"
