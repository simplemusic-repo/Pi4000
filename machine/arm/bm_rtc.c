/* bm_rtc.c — Pi4000: the A4000's clock (Ricoh RP5C01 at $DC0000).
 *
 * The Pi has no clock of its own. The time lives here as seconds since
 * 1 Jan 1978 plus the ARM timer; it is saved to amiga/uhr.txt once a minute
 * and whenever the Amiga sets the clock (Prefs/Time, SetClock), and read
 * back at the next start - so the time goes on from where it stood when
 * the Pi was switched off.
 *
 * The chip: 16 four-bit registers at $DC0003, $DC0007, ... (address bits
 * 5..2), four banks chosen by the mode register (13):
 *   bank 0  seconds, minutes, hours, weekday, day, month, year (BCD digits)
 *   bank 1  alarm; register 10 bit 0 = 24-hour mode, 11 = leap year counter
 *   bank 2,3 13 nibbles of RAM each
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include <string.h>
#include "bm_fat.h"
extern int bm_sys_dir(void);
#include <support.h>

static uint64_t base_secs;           /* seconds since 1978-01-01 at base_tick */
static uint64_t base_tick;
static uint8_t  mode;                /* register 13 */
static uint8_t  bank1[13], ram[2][13];
static volatile int dirty;           /* the Amiga set the clock: save soon */

static uint64_t tick(void) { uint64_t t; __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t)); return t; }
static uint64_t hz(void)   { uint64_t f; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f)); return f; }

static uint64_t now_secs(void) { return base_secs + (tick() - base_tick) / hz(); }
static void set_secs(uint64_t s) { base_secs = s; base_tick = tick(); }

/* ---- calendar, 1978 .. 2099 ---------------------------------------------- */
struct tm6 { int year, mon, day, hour, min, sec, wday; };

static int leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
static int mdays(int y, int m)
{
    static const uint8_t d[12] = { 31,28,31,30,31,30,31,31,30,31,30,31 };
    return m == 2 && leap(y) ? 29 : d[m - 1];
}
static void to_tm(uint64_t s, struct tm6 *t)
{
    uint32_t days = (uint32_t)(s / 86400u), r = (uint32_t)(s % 86400u);
    t->hour = (int)(r / 3600u); t->min = (int)(r / 60u % 60u); t->sec = (int)(r % 60u);
    t->wday = (int)((days + 0) % 7u);              /* 1 Jan 1978 was a Sunday: 0 */
    int y = 1978;
    while (days >= (uint32_t)(leap(y) ? 366 : 365)) { days -= leap(y) ? 366 : 365; y++; }
    int m = 1;
    while (days >= (uint32_t)mdays(y, m)) { days -= (uint32_t)mdays(y, m); m++; }
    t->year = y; t->mon = m; t->day = (int)days + 1;
}
static uint64_t from_tm(const struct tm6 *t)
{
    uint64_t days = 0;
    for (int y = 1978; y < t->year; y++) days += leap(y) ? 366 : 365;
    for (int m = 1; m < t->mon; m++) days += (uint64_t)mdays(t->year, m);
    days += (uint64_t)(t->day - 1);
    return days * 86400u + (uint64_t)t->hour * 3600u + (uint64_t)t->min * 60u + (uint64_t)t->sec;
}
static void clamp(struct tm6 *t)
{
    if (t->year < 1978) t->year = 1978;
    if (t->year > 2099) t->year = 2099;
    if (t->mon < 1) t->mon = 1;
    if (t->mon > 12) t->mon = 12;
    if (t->day < 1) t->day = 1;
    if (t->day > mdays(t->year, t->mon)) t->day = mdays(t->year, t->mon);
    if (t->hour > 23) t->hour = 23;
    if (t->min > 59) t->min = 59;
    if (t->sec > 59) t->sec = 59;
}

static int h24(void) { return bank1[10] & 1; }

/* ---- the registers ------------------------------------------------------- */

static uint8_t time_reg(int r)
{
    struct tm6 t;
    to_tm(now_secs(), &t);
    int y2 = t.year % 100, hour = t.hour, pm = 0;
    if (!h24()) { pm = hour >= 12; hour %= 12; if (!hour) hour = 12; }
    switch (r) {
    case 0:  return (uint8_t)(t.sec % 10);
    case 1:  return (uint8_t)(t.sec / 10);
    case 2:  return (uint8_t)(t.min % 10);
    case 3:  return (uint8_t)(t.min / 10);
    case 4:  return (uint8_t)(hour % 10);
    case 5:  return (uint8_t)(hour / 10 | (pm ? 2 : 0));
    case 6:  return (uint8_t)t.wday;
    case 7:  return (uint8_t)(t.day % 10);
    case 8:  return (uint8_t)(t.day / 10);
    case 9:  return (uint8_t)(t.mon % 10);
    case 10: return (uint8_t)(t.mon / 10);
    case 11: return (uint8_t)(y2 % 10);
    case 12: return (uint8_t)(y2 / 10);
    default: return 0;
    }
}

/* the digits as the Amiga writes them, one after another: kept unchecked
   here (31 February may be a step on the way to 31 March), the clock runs
   from the checked copy */
static struct tm6 shadow;
static uint64_t last_write;

static void time_write(int r, uint8_t v)
{
    if (tick() - last_write > hz() / 2) to_tm(now_secs(), &shadow);   /* a new round of writes */
    last_write = tick();
    struct tm6 t = shadow;
    int y2 = t.year % 100, hour = t.hour;
    switch (r) {
    case 0:  t.sec = t.sec / 10 * 10 + v; break;
    case 1:  t.sec = (v & 7) * 10 + t.sec % 10; break;
    case 2:  t.min = t.min / 10 * 10 + v; break;
    case 3:  t.min = (v & 7) * 10 + t.min % 10; break;
    case 4:  hour = hour / 10 * 10 + v; t.hour = hour; break;
    case 5:
        if (h24()) t.hour = (v & 3) * 10 + t.hour % 10;
        else {                                       /* 12 h: bit 1 = PM */
            int h = (v & 1) * 10 + t.hour % 12 % 10;
            if (h == 12) h = 0;
            t.hour = h + ((v & 2) ? 12 : 0);
        }
        break;
    case 6:  return;                                 /* the weekday follows from the date */
    case 7:  t.day = t.day / 10 * 10 + v; break;
    case 8:  t.day = (v & 3) * 10 + t.day % 10; break;
    case 9:  t.mon = t.mon / 10 * 10 + v; break;
    case 10: t.mon = (v & 1) * 10 + t.mon % 10; break;
    case 11: y2 = y2 / 10 * 10 + v; t.year = y2 < 78 ? 2000 + y2 : 1900 + y2; break;
    case 12: y2 = v * 10 + y2 % 10; t.year = y2 < 78 ? 2000 + y2 : 1900 + y2; break;
    default: return;
    }
    shadow = t;
    clamp(&t);
    uint64_t keep = (tick() - base_tick) % hz();     /* keep the running fraction of a second */
    set_secs(from_tm(&t));
    base_tick -= keep;
    dirty = 1;
}

uint32_t bm_rtc_read(uint32_t addr, int size)
{
    int r = (int)((addr >> 2) & 15);
    uint8_t v;
    if (r == 13) v = mode;
    else if (r >= 14) v = 0;
    else switch (mode & 3) {
        case 0:  v = time_reg(r); break;
        case 1:  v = bank1[r]; break;
        default: v = ram[(mode & 3) - 2][r]; break;
    }
    v &= 15;
    if (size == 2) return v;                         /* word: the nibble in the low byte */
    if (size == 4) return v;
    return v;
}

void bm_rtc_write(uint32_t addr, int size, uint32_t value)
{
    (void)size;
    int r = (int)((addr >> 2) & 15);
    uint8_t v = (uint8_t)(value & 15);
    if (r == 13) { mode = v; return; }
    if (r >= 14) return;                             /* test, reset */
    switch (mode & 3) {
    case 0:  time_write(r, v); break;
    case 1:  bank1[r] = v; break;
    default: ram[(mode & 3) - 2][r] = v; break;
    }
}

/* now as a DOS date/time (date << 16 | time), for files written by bm_fat */
uint32_t bm_rtc_dos(void)
{
    if (!base_tick) return ((uint32_t)(((2026 - 1980) << 9) | (12 << 5) | 6) << 16) | (12u << 11);
    struct tm6 t;
    to_tm(now_secs(), &t);
    int y = t.year < 1980 ? 1980 : t.year;
    return ((uint32_t)(((y - 1980) << 9) | (t.mon << 5) | t.day) << 16) |
           (uint32_t)((t.hour << 11) | (t.min << 5) | (t.sec / 2));
}

/* ---- keeping it on the card ----------------------------------------------- */

static int num(const char *p, int n)
{
    int v = 0;
    for (int i = 0; i < n; i++) { if (p[i] < '0' || p[i] > '9') return -1; v = v * 10 + (p[i] - '0'); }
    return v;
}

/* core 0 at boot, after the data partition is mounted */
void bm_rtc_boot(void)
{
    struct tm6 t = { 2026, 12, 6, 12, 0, 0, 0 };    /* no file yet: the build's date */
    bm_file_t f;
    char b[40];
    if (bm_fat_find("amiga/sys/uhr.txt", &f) == 0 && !f.is_dir && f.size >= 19) {
        int n = bm_fat_read(&f, b, sizeof b - 1);
        if (n >= 19) {
            int y = num(b, 4), mo = num(b + 5, 2), d = num(b + 8, 2);
            int h = num(b + 11, 2), mi = num(b + 14, 2), s = num(b + 17, 2);
            if (y > 0 && mo > 0 && d > 0 && h >= 0 && mi >= 0 && s >= 0) {
                t.year = y; t.mon = mo; t.day = d; t.hour = h; t.min = mi; t.sec = s;
            }
        }
    }
    clamp(&t);
    set_secs(from_tm(&t));
    bank1[10] = 1;                                   /* 24-hour mode */
    kprintf("[BM-RTC] clock: %04d-%02d-%02d %02d:%02d:%02d\n", t.year, t.mon, t.day, t.hour, t.min, t.sec);
}

/* v1.28: the time from the internet (bm_net.c, SNTP), already local */
void bm_rtc_set_unix(uint64_t unix_local)
{
    if (unix_local < 252460800u) return;              /* before 1978 */
    set_secs(unix_local - 252460800u);
    dirty = 1;
}

int bm_rtc_save(void)
{
    struct tm6 t;
    to_tm(now_secs(), &t);
    char b[64];
    int k = 0;
    int v[6] = { t.year, t.mon, t.day, t.hour, t.min, t.sec };
    static const char sep[6] = { '-', '-', ' ', ':', ':', '\r' };
    for (int i = 0; i < 6; i++) {
        int w = i ? 2 : 4, x = v[i];
        for (int j = w - 1; j >= 0; j--) { b[k + j] = (char)('0' + x % 10); x /= 10; }
        k += w;
        b[k++] = sep[i];
    }
    b[k++] = '\n';
    const char *tail = "; Pi4000: die Uhr des Amiga, beim letzten Ausschalten (ungefaehr)\r\n";
    while (*tail && k < (int)sizeof b - 1) b[k++] = *tail++;
    bm_file_t f;
    if (bm_fat_find("amiga/sys/uhr.txt", &f)) {
        if ((bm_sys_dir(), bm_fat_create("amiga/sys", "uhr.txt", 0, &f))) return -1;
    }
    return bm_fat_rewrite(&f, b, (uint32_t)k);
}

/* core 2, every round: once a minute, or a few seconds after the Amiga set it */
void bm_rtc_service(void)
{
    extern int bm_osd_sd_ok(void);
    static uint64_t next, set_at;
    if (!base_tick || !bm_osd_sd_ok()) return;
    uint64_t t = tick(), f = hz();
    if (dirty) { dirty = 0; set_at = t + 3 * f; }    /* all its registers are written by then */
    if ((set_at && t >= set_at) || t >= next) {
        set_at = 0;
        next = t + 60 * f;
        bm_rtc_save();
    }
}
