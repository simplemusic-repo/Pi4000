/* CPUSpeed - Pi4000's CPU speed from the Shell (v1.52, issue #26).
 *
 *   CPUSpeed              the speed in use
 *   CPUSpeed A1200 CHIP=REAL  set both (LIST shows them all)
 *   CPUSpeed RESTORE      restore each setting changed from the Shell
 *
 * The same speeds as F11 -> System -> CPU speed, in the same order: the
 * table below must match cpu_speeds[] in machine/arm/bm_cfg.c (build.sh
 * checks it). The speed holds until power-off or a change in the menu; it
 * is saved on the card only with the menu's "Save".
 * Talks to the kernel through bmhd.device, unit BMHD_CTL_UNIT.
 *
 * Made for WHDLoad:  ExecuteStartup="CPUSpeed A1200"  ExecuteCleanup="CPUSpeed RESTORE"
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include "../../machine/arm/bm_hd.h"

typedef uint32_t ULONG;
typedef int32_t LONG;
typedef void *APTR;

ULONG lib_call(APTR base, LONG lvo, ULONG d0, ULONG d1, ULONG d2, ULONG d3, APTR a0, APTR a1);

static const struct { const char *key, *alias, *name; } speeds[] = {
    { "full",   "JIT",   "Full (JIT)" },
    { "060-75", "",      "68060 75 MHz" },
    { "060-50", "",      "68060 50 MHz" },
    { "040-40", "",      "68040 40 MHz" },
    { "040-25", "A4000", "68040 25 MHz A4000" },
    { "030-50", "",      "68030 50 MHz" },
    { "030-25", "A3000", "68030 25 MHz A3000" },
    { "020-14", "A1200", "68020 14 MHz A1200" },
    { "000-14", "",      "68000 14 MHz" },
    { "000-7",  "A500",  "68000 7 MHz A500" },
};
#define NSPEED ((int)(sizeof speeds / sizeof speeds[0]))

static const char version[] __attribute__((used)) = "$VER: CPUSpeed 1.66 (25.12.2026) Pi4000";

static APTR sysb, dosb;
static ULONG out;

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void put(const char *s) { if (dosb && out) lib_call(dosb, -48, 0, out, (ULONG)s, (ULONG)slen(s), 0, 0); }
static char up(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }
static int ieq(const char *a, const char *b)
{
    if (!*b) return 0;
    while (*a && *b) if (up(*a++) != up(*b++)) return 0;
    return !*a && !*b;
}

enum action { SET, HELP, LIST, INVALID };

static enum action parse(const char *arg, ULONG len, ULONG *req)
{
    ULONG i = 0, cpu = 0, chip = 0;
    enum action act = SET;
    while (i < len) {
        char w[24];
        int n = 0;
        while (i < len && (unsigned char)arg[i] <= ' ') i++;
        if (i == len) break;
        if (act != SET) return INVALID;
        int quoted = arg[i] == '"';
        if (quoted) i++;
        while (i < len && (unsigned char)arg[i] > ' ' && arg[i] != '"') {
            if (n == 23) return INVALID;
            w[n++] = arg[i++];
        }
        if (!n || (quoted && (i == len || arg[i++] != '"')) ||
            (i < len && (unsigned char)arg[i] > ' ')) return INVALID;
        w[n] = 0;
        if (ieq(w, "CHIP=FAST") || ieq(w, "CHIP=REAL") || ieq(w, "CHIP=7MHZ")) {
            if (chip) return INVALID;
            chip = ieq(w, "CHIP=FAST") ? BMHD_SET_FAST : BMHD_SET_REAL;
        } else if (ieq(w, "RESTORE") || ieq(w, "LIST") || ieq(w, "?") || ieq(w, "HELP")) {
            if (chip || cpu) return INVALID;
            if (ieq(w, "RESTORE")) {
                while (i < len && (unsigned char)arg[i] <= ' ') i++;
                if (i != len) return INVALID;
                cpu = BMHD_CPU_RESTORE;
            } else act = ieq(w, "LIST") ? LIST : HELP;
        } else {
            if (cpu) return INVALID;
            int k = 0;
            for (; k < NSPEED; k++) if (ieq(w, speeds[k].key) || ieq(w, speeds[k].alias)) break;
            if (ieq(w, "MAX") || ieq(w, "FULLSPEED")) k = 0;
            if (k == NSPEED) return INVALID;
            cpu = (ULONG)k + 1;
        }
    }
    *req = cpu | chip;
    return act;
}

#ifndef CPUSPEED_HOST_TEST
static void usage(void)
{
    put("Usage: CPUSpeed [<speed>] [CHIP=REAL|FAST|7MHZ] or RESTORE or LIST\n"
        "  no argument: show CPU and Chip RAM speeds\n"
        "  <speed>:     set it, e.g. A1200, A500, 030-50, FULL (see LIST)\n"
        "  RESTORE:     restore each setting changed from the Shell\n"
        "Until power-off; F11 -> System -> CPU speed shows it as well.\n");
}

static void show(ULONG cur)
{
    int i = (int)(cur & 0xffffu);
    put("CPU speed: ");
    put(i < NSPEED ? speeds[i].name : "?");
    if (cur & BMHD_CPU_SAVED) put("  (RESTORE goes back)");
    put("\n");
    if (cur & BMHD_HAS_CHIP) {
        put((cur & BMHD_CHIP_FAST) ? "Chip RAM: Fast" : "Chip RAM: Real (7 MHz)");
        if (cur & BMHD_CHIP_SAVED) put("  (RESTORE goes back)");
        put("\n");
    }
}

LONG cmain(const char *arg, ULONG len)
{
    __asm__ volatile("move.l 4.w,%0" : "=a"(sysb));                      /* SysBase */
    dosb = (APTR)lib_call(sysb, -552, 36, 0, 0, 0, 0, (APTR)"dos.library");   /* OpenLibrary */
    if (!dosb) return 20;
    out = lib_call(dosb, -60, 0, 0, 0, 0, 0, 0);                              /* Output */

    LONG rc = 0;
    ULONG req = 0;
    enum action act = parse(arg, len, &req);
    if (act == INVALID) {                                     /* say what was not understood */
        char w[64]; int n = 0;
        for (ULONG i = 0; i < len && n < 63 && (unsigned char)arg[i] >= ' '; i++) w[n++] = arg[i];
        while (n && w[n - 1] == ' ') n--;
        w[n] = 0;
        put("CPUSpeed: unknown speed or option \""); put(w); put("\"\n");
    }
    if (act == INVALID || act == HELP) { usage(); rc = act == INVALID ? 10 : 0; goto done; }
    if (act == LIST) {
        put("Speeds (name, or the short one):\n");
        for (int k = 0; k < NSPEED; k++) {
            put("  "); put(speeds[k].key);
            if (*speeds[k].alias) { put(" / "); put(speeds[k].alias); }
            put("  - "); put(speeds[k].name); put("\n");
        }
        put("Chip RAM: CHIP=REAL (7 MHz), CHIP=FAST\n");
        goto done;
    }

    APTR port = (APTR)lib_call(sysb, -666, 0, 0, 0, 0, 0, 0);                    /* CreateMsgPort */
    APTR io = port ? (APTR)lib_call(sysb, -654, 48, 0, 0, 0, port, 0) : 0;      /* CreateIORequest */
    if (!io) { put("CPUSpeed: no memory\n"); rc = 20; goto free; }
    if (lib_call(sysb, -444, BMHD_CTL_UNIT, 0, 0, 0, (APTR)"bmhd.device", io)) {   /* OpenDevice */
        put("CPUSpeed: this is not Pi4000 (v1.52 or newer)\n");
        rc = 20;
        goto free;
    }
    {
        volatile uint8_t *r = io;
        *(volatile uint16_t *)(r + 28) = BMHD_CMD_CPUSPEED;     /* io_Command */
        r[30] = 0;                                              /* io_Flags */
        *(volatile ULONG *)(r + 36) = req;                      /* io_Length */
        LONG e = (int8_t)lib_call(sysb, -456, 0, 0, 0, 0, 0, io);   /* DoIO */
        ULONG cur = *(volatile ULONG *)(r + 32);                /* io_Actual */
        if (e) { put("CPUSpeed: Pi4000 did not answer\n"); rc = 20; }
        else if ((req & (BMHD_SET_REAL | BMHD_SET_FAST)) && !(cur & BMHD_HAS_CHIP)) {
            put("CPUSpeed: this kernel does not support CHIP\n");
            rc = 20;
        } else show(cur);
        lib_call(sysb, -450, 0, 0, 0, 0, 0, io);                /* CloseDevice */
    }
free:
    if (io) lib_call(sysb, -660, 0, 0, 0, 0, io, 0);            /* DeleteIORequest */
    if (port) lib_call(sysb, -672, 0, 0, 0, 0, port, 0);        /* DeleteMsgPort */
done:
    lib_call(sysb, -414, 0, 0, 0, 0, 0, dosb);                  /* CloseLibrary */
    return rc;
}
#endif
