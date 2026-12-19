/* bm_romdiag.c — test build for issue #12 (not for a release).
 *
 * On one Pi 4 (Rev 1.5) the Kickstart's bytes at $F800DA/$F800DC change
 * before the 68k runs its first instruction. This keeps a reference copy of
 * the ROM as it came from the card and compares at every step of the start:
 *   load      the file as read from the card (+ Kickstart checksum)
 *   premove   the loaded buffer, just before the kernel moves itself up
 *   postmove  the same buffer after the move
 *   copied    the copy at $F80000 (uncached alias and the 68k's own view)
 *   overlay   after the reset overlay is mapped
 *   go        right before the 68k starts
 * and then, on core 2, every 2 ms for 20 s: the first change and when.
 * Everything goes to the log as "[ROMDIAG] ...".
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include <string.h>
#include <support.h>
#include <tlsf.h>

extern void *tlsf;

static uint8_t *gold;               /* the ROM as read from the card */
static uint32_t gold_size;
static uint32_t gold_f8_off;        /* where the part at $F80000 starts in it */
static volatile int watch_on;
static uint64_t watch_t0, watch_last;
static int watch_said;

static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xffffffffu;
    for (uint32_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
    }
    return ~c;
}

/* Kickstart checksum: the 32-bit words summed with end-around carry give 0xffffffff */
static uint32_t kick_sum(const uint8_t *p, uint32_t n)
{
    uint32_t s = 0;
    for (uint32_t i = 0; i + 3 < n; i += 4) {
        uint32_t w = ((uint32_t)p[i] << 24) | ((uint32_t)p[i + 1] << 16) | ((uint32_t)p[i + 2] << 8) | p[i + 3];
        uint32_t o = s;
        s += w;
        if (s < o) s++;
    }
    return s;
}

static uint64_t now_us(void)
{
    uint64_t t, f;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return f ? t * 1000000u / f : 0;
}

static void dump_around(const char *what, const uint8_t *p, uint32_t off)
{
    kprintf("[ROMDIAG]   %s at +%05x:", what, off);
    for (uint32_t i = 0; i < 16; i++) kprintf(" %02x", p[off + i]);
    kprintf("\n");
}

/* compares n bytes of p with gold+goff; 0 = the same */
static int compare(const char *station, const uint8_t *p, uint32_t goff, uint32_t n)
{
    if (!gold) return 0;
    uint32_t diffs = 0, first = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (p[i] == gold[goff + i]) continue;
        if (diffs < 24) {
            if (!diffs) { first = i; kprintf("[ROMDIAG] %s: CHANGED\n", station); }
            kprintf("[ROMDIAG]   +%05x: %02x -> %02x\n", goff + i, gold[goff + i], p[i]);
        }
        diffs++;
    }
    if (!diffs) { kprintf("[ROMDIAG] %s: ok (%u KB)\n", station, n >> 10); return 0; }
    kprintf("[ROMDIAG] %s: %u byte(s) differ\n", station, diffs);
    uint32_t a = first & ~15u;
    dump_around("card", gold + goff, a);
    dump_around("now ", p, a);
    return (int)diffs;
}

/* bm_cfg.c, right after the ROM came from the card */
void romdiag_keep(const uint8_t *rom, uint32_t size, const char *name, uintptr_t phys)
{
    if (!rom || !size) return;
    gold = tlsf_malloc(tlsf, size);
    if (!gold) { kprintf("[ROMDIAG] no memory for the reference copy\n"); return; }
    memcpy(gold, rom, size);
    gold_size = size;
    gold_f8_off = size == 1048576u ? 524288u : size == 2097152u ? 3u * 524288u : 0;
    kprintf("[ROMDIAG] test build for issue #12: %s, %u KB, CRC32 %08x, buffer %p (phys %08x), reference %p\n",
            name, size >> 10, crc32(rom, size), (void *)rom, (unsigned)phys, (void *)gold);
    for (uint32_t h = 0; h + 262144u <= size; h += 524288u) {
        uint32_t n = size - h >= 524288u ? 524288u : 262144u;
        uint32_t s = kick_sum(rom + h, n);
        kprintf("[ROMDIAG] load: Kickstart checksum of +%06x..: %08x (%s)\n", h, s,
                s == 0xffffffffu ? "right" : "WRONG - the file itself is changed or not a Kickstart");
    }
    dump_around("load", rom, gold_f8_off + 0xd0);
}

/* the loaded buffer (bm_boot_rom) */
void romdiag_buffer(const char *station, const uint8_t *rom)
{
    if (gold && rom) compare(station, rom, 0, gold_size);
}

/* the copy at $F80000: through the kernel's uncached alias and through the
   68k's own (cached) mapping, which is what the JIT reads */
void romdiag_f80000(const char *station)
{
    if (!gold) return;
    char s[48];
    int n = 0;
    for (const char *q = station; *q && n < 30; q++) s[n++] = *q;
    const char *t = " (alias)";
    for (; *t; t++) s[n++] = *t;
    s[n] = 0;
    uint32_t len = gold_size - gold_f8_off >= 524288u ? 524288u : gold_size - gold_f8_off;
    compare(s, (const uint8_t *)0xffffff9000f80000ULL, gold_f8_off, len);
    /* the 68k's view: the part the crash is in */
    n = 0;
    for (const char *q = station; *q && n < 30; q++) s[n++] = *q;
    t = " (68k view)";
    for (; *t; t++) s[n++] = *t;
    s[n] = 0;
    compare(s, (const uint8_t *)0x0000000000f80000ULL, gold_f8_off, 4096);
}

/* right before the 68k starts: and from then on core 2 watches */
void romdiag_go(void)
{
    romdiag_f80000("go");
    watch_t0 = watch_last = now_us();
    watch_on = 1;
}

void romdiag_service(void)            /* core 2 */
{
    if (!watch_on || !gold) return;
    uint64_t t = now_us();
    if (t - watch_last < 2000u) return;
    watch_last = t;
    const uint8_t *p = (const uint8_t *)0xffffff9000f80000ULL;
    uint32_t len = gold_size - gold_f8_off >= 524288u ? 524288u : gold_size - gold_f8_off;
    if (!watch_said && memcmp(p, gold + gold_f8_off, len)) {
        watch_said = 1;
        kprintf("[ROMDIAG] watch: the copy at $F80000 changed %u ms after the 68k started\n",
                (unsigned)((t - watch_t0) / 1000u));
        compare("watch", p, gold_f8_off, len);
    }
    if (t - watch_t0 > 20000000u) {
        watch_on = 0;
        if (!watch_said) kprintf("[ROMDIAG] watch: no change in 20 s after the 68k started\n");
    }
}
