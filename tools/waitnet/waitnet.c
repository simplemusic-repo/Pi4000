/* WaitNet - waits until Pi4000's WLAN is connected (v1.54, issue #21).
 *
 *   WaitNet          waits up to 30 seconds
 *   WaitNet 60       waits up to 60 seconds
 *
 * The Amiga is at the Workbench after a few seconds, the Pi's WLAN needs 5
 * to 15 to connect. Put WaitNet into S:User-Startup before anything that
 * needs the network - mounting an SMB share, a time server:
 *
 *   WaitNet
 *   IF NOT WARN
 *     ... mount the share ...
 *   ENDIF
 *
 * It returns at once when the network is already there. Return codes: 0 the
 * network is there, 5 (WARN) not within the time / the Pi's WLAN is off /
 * Ctrl-C, 20 not Pi4000 (needs v1.54 or newer).
 * Talks to the kernel through bmhd.device, unit BMHD_CTL_UNIT.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include "../../machine/arm/bm_hd.h"

typedef uint32_t ULONG;
typedef int32_t LONG;
typedef void *APTR;

ULONG lib_call(APTR base, LONG lvo, ULONG d0, ULONG d1, ULONG d2, ULONG d3, APTR a0, APTR a1);

static const char version[] __attribute__((used)) = "$VER: WaitNet 1.54 (22.12.2026) Pi4000";

static APTR sysb, dosb;
static ULONG out;

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void put(const char *s) { if (dosb && out) lib_call(dosb, -48, 0, out, (ULONG)s, (ULONG)slen(s), 0, 0); }
static void putn(ULONG v)
{
    char b[12]; int i = 11; b[i] = 0;
    do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v && i);
    put(b + i);
}
static void putip(ULONG a)
{
    for (int k = 3; k >= 0; k--) { putn((a >> (8 * k)) & 255); if (k) put("."); }
}

LONG cmain(const char *arg, ULONG len)
{
    __asm__ volatile("move.l 4.w,%0" : "=a"(sysb));                      /* SysBase */
    dosb = (APTR)lib_call(sysb, -552, 36, 0, 0, 0, 0, (APTR)"dos.library");   /* OpenLibrary */
    if (!dosb) return 20;
    out = lib_call(dosb, -60, 0, 0, 0, 0, 0, 0);                              /* Output */

    ULONG secs = 30, i = 0;                                   /* the argument: seconds */
    while (i < len && (arg[i] == ' ' || arg[i] == '\t')) i++;
    if (i < len && arg[i] == '?') {
        put("Usage: WaitNet [<seconds>]  - waits until Pi4000's WLAN is connected (default 30 s)\n");
        lib_call(sysb, -414, 0, 0, 0, 0, 0, dosb);
        return 0;
    }
    if (i < len && arg[i] >= '0' && arg[i] <= '9') {
        secs = 0;
        while (i < len && arg[i] >= '0' && arg[i] <= '9') secs = secs * 10 + (ULONG)(arg[i++] - '0');
        if (secs > 600) secs = 600;
    }

    LONG rc = 0;
    APTR port = (APTR)lib_call(sysb, -666, 0, 0, 0, 0, 0, 0);                    /* CreateMsgPort */
    APTR io = port ? (APTR)lib_call(sysb, -654, 48, 0, 0, 0, port, 0) : 0;      /* CreateIORequest */
    if (!io) { put("WaitNet: no memory\n"); rc = 20; goto free; }
    if (lib_call(sysb, -444, BMHD_CTL_UNIT, 0, 0, 0, (APTR)"bmhd.device", io)) {   /* OpenDevice */
        put("WaitNet: this is not Pi4000 (v1.54 or newer)\n");
        rc = 20;
        goto free;
    }
    {
        volatile uint8_t *r = io;
        int said = 0;
        for (ULONG t = 0; ; t++) {                            /* a look every half second */
            *(volatile uint16_t *)(r + 28) = BMHD_CMD_NETSTATE; /* io_Command */
            r[30] = 0;
            LONG e = (int8_t)lib_call(sysb, -456, 0, 0, 0, 0, 0, io);   /* DoIO */
            ULONG st = *(volatile ULONG *)(r + 32), ip = *(volatile ULONG *)(r + 44);
            if (e) { put("WaitNet: Pi4000 did not answer (older than v1.54?)\n"); rc = 20; break; }
            if (st == BMHD_NET_READY) {
                if (said) put("\n");
                put("Network ready (Pi4000 at "); putip(ip); put(")\n");
                break;
            }
            if (st == BMHD_NET_OFF) { put("WaitNet: Pi4000's WLAN is off (F11 -> WLAN)\n"); rc = 5; break; }
            if (t >= secs * 2) {
                if (said) put("\n");
                put("WaitNet: no network after "); putn(secs); put(" s\n");
                rc = 5; break;
            }
            if (!said) { put("Waiting for the network ..."); said = 1; }
            ULONG sig = lib_call(sysb, -306, 0, 1u << 12, 0, 0, 0, 0);   /* SetSignal(0, Ctrl-C) */
            if (sig & (1u << 12)) { put("\n*** Break\n"); rc = 5; break; }
            lib_call(dosb, -198, 0, 25, 0, 0, 0, 0);            /* Delay(25): half a second */
        }
        lib_call(sysb, -450, 0, 0, 0, 0, 0, io);                /* CloseDevice */
    }
free:
    if (io) lib_call(sysb, -660, 0, 0, 0, 0, io, 0);            /* DeleteIORequest */
    if (port) lib_call(sysb, -672, 0, 0, 0, 0, port, 0);        /* DeleteMsgPort */
    lib_call(sysb, -414, 0, 0, 0, 0, 0, dosb);                  /* CloseLibrary */
    return rc;
}
