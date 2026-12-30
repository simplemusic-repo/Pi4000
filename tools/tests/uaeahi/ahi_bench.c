/* ahi_bench.c - Pi4000: uae.resource and the sound that goes through it.
 * The real tools/bmhd/ahi.c (68k, on Musashi) is called as uae.audio calls it;
 * with the driver's file as third argument, uae.audio itself is loaded and
 * driven as ahi.device does it: AllocAudio, Start, Update, Stop. This file
 * plays exec, timer.device and the kernel's HDMI feed (aga_hdmi.c: starts
 * 40 ms ahead, reads one frame for every one the screen gets).
 * "uaelib_demux" (uaecfg.h) is called with what launchers' scripts set, and by
 * C:uae-configuration itself with its file as fourth argument.
 * Run: ./run.sh [uae.audio [uae-configuration]]
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <math.h>
#include "m68k.h"
#include "bm_hd.h"
#include "bm_ahi_port.h"

#define MEMSZ  (32u << 20)
#define EXEC   0x10000u
#define TIMER  0x14000u
#define DOS    0x18000u
#define STOPPC 0x7000u
#define PLAYER 0x7010u
#define MIXER  0x7020u
#define PRE    0x7030u
#define POST   0x7040u
#define SAMPLR 0x7050u
#define LOADAT 0x100000u
#define PAGE   0x300000u
#define DRV    0x400000u
#define HEAP   0x600000u

static uint8_t *mem;
static uint32_t heap = HEAP, fails, oks, resource, server, tmr, resbase_opened;
static int done, extern_irq, disabled, timer_running, timers_open, nmix, nplayer, inter;
static uint32_t soft[8]; static int nsoft;

static int32_t tleft;

/* ---- the kernel's side ---- */
static uint32_t offer = 0x3, latch, live, k_rd, k_primed, kernel_dead, stat_wait, attach, detach, rate_now;
static uint64_t under;
static uint32_t diag; static int diag_n;
static int32_t *out; static uint32_t nout; static double credit;

static void wr(uint32_t a, uint32_t v, int n);
/* the CPU's speed, as cpu_service() in bm_hd.c: index of F11's list */
static int k_speed, k_saved = -1, cpu_reqs, cpu_deaf;
static void cpu_show(void) { wr(PAGE + offsetof(struct bmhd_shared, cpu_cur), BMHD_HAS_CHIP | (uint32_t)k_speed | (k_saved >= 0 ? BMHD_CPU_SAVED : 0), 4); }
static void cpu_kernel(uint32_t r)
{
    cpu_reqs++;
    if (cpu_deaf) { for (int i = 0; i < 4; i++) mem[PAGE + offsetof(struct bmhd_shared, cpu_req) + i] = (uint8_t)(r >> (24 - 8 * i)); return; }
    if (r == BMHD_CPU_RESTORE) { if (k_saved >= 0) k_speed = k_saved; k_saved = -1; }
    else if (r <= 10) { if (k_saved < 0) k_saved = k_speed; k_speed = (int)r - 1; }
    else { printf("!! cpu_req %x\n", r); fails++; }
    cpu_show();
}
static void cpu_f11(int i) { k_speed = i; k_saved = -1; cpu_show(); }

static char con[4096]; static int ncon;          /* what the program wrote */
static uint32_t rd(uint32_t a, int n)
{
    if (a == 0xDFF1EA) {
        if (!bm_ahi_read()) return 0;
        uint32_t v = 1u | (live ? 2u : 0) | offer << 4;
        return diag_n++ ? v & 0xffff : v >> 16;
    }
    uint32_t v = 0; for (int i = 0; i < n; i++) v = v << 8 | (a + i < MEMSZ ? mem[a + i] : 0); return v;
}
static int check(int ok, const char *what) { printf("%s %s\n", ok ? "ok " : "!! ", what); if (ok) oks++; else fails++; return ok; }
static void wr(uint32_t a, uint32_t v, int n)
{
    if (a == 0xdeadbeef) { putchar((int)v); return; }
    if (a == 0xDFF1E8) { if (bm_ahi_select(v)) diag_n = 0; return; }
    if (a == 0xDFF09C) { if ((v & 0xA000) == 0xA000) extern_irq = 1; return; }
    if (a == 0xDFF1F2) {
        int k = bm_ahi_nibble(v);
        if (k >= 0) latch = latch << 4 | (uint32_t)k;
        else if (v == 0x5894) { live = 0; detach++; }
        else if (v == 0x5895) {
            uint32_t r = rd(latch + 16, 4), f = rd(latch + 4, 4);
            int ok = rd(latch, 4) == 0x41484931 && !(latch & 3) && latch >= 0x200000 && !(f & (f - 1)) && f >= 256 && f <= 65536 && !rd(latch + 20, 4)
                  && ((offer & 1 && r == 44100) || (offer & 2 && r == 48000) || (offer & 4 && r == 88200) || (offer & 8 && r == 96000));
            if (ok) { live = latch; k_rd = rd(live + 12, 4); k_primed = 0; stat_wait = 0; rate_now = r; attach++; }
        }
        return;
    }
    if (a == PAGE + offsetof(struct bmhd_shared, cpu_req) && n == 4 && v) { cpu_kernel(v); return; }
    for (int i = n - 1; i >= 0; i--, v >>= 8) if (a + i < MEMSZ) mem[a + i] = (uint8_t)v;
}
unsigned int m68k_read_memory_8(unsigned int a) { return rd(a, 1); }
unsigned int m68k_read_memory_16(unsigned int a) { return rd(a, 2); }
unsigned int m68k_read_memory_32(unsigned int a) { return rd(a, 4); }
unsigned int m68k_read_disassembler_16(unsigned int a) { return rd(a, 2); }
unsigned int m68k_read_disassembler_32(unsigned int a) { return rd(a, 4); }
void m68k_write_memory_8(unsigned int a, unsigned int v) { wr(a, v, 1); }
void m68k_write_memory_16(unsigned int a, unsigned int v) { wr(a, v, 2); }
void m68k_write_memory_32(unsigned int a, unsigned int v) { wr(a, v, 4); }
#define R(r) m68k_get_reg(NULL, r)
#define S(r, v) m68k_set_reg(r, v)

static void feed(double ms)                    /* the HDMI feed for so long */
{
    if (!live || kernel_dead) return;
    uint32_t w = rd(live + 8, 4), f = rd(live + 4, 4), fill = w - k_rd;
    if (fill > f) { printf("!! ring overrun %u\n", fill); fails++; k_rd = w; return; }
    if (!k_primed) { stat_wait = fill ? stat_wait + (uint32_t)ms : 0; if (fill >= rate_now / 25 || (fill && stat_wait >= 100)) k_primed = 1; else return; }
    credit += rate_now * ms / 1000;
    for (; credit >= 1; credit -= 1) {
        if (k_rd == w) { under++; k_primed = 0; credit = 0; break; }
        if (nout < 4000000) out[nout++] = (int32_t)rd(live + 32 + 4 * (k_rd & (f - 1)), 4);
        k_rd++;
    }
    wr(live + 12, k_rd, 4);
}

/* ---- the sound AHI mixes: a sine, 32 bits, the left one an octave lower ---- */
static double t_mix; static uint32_t mixrate, actrl; static int record_calls;
static void mix(uint32_t buf)
{
    uint32_t n = rd(actrl + 0x34, 4);
    for (uint32_t i = 0; i < n; i++, t_mix += 1) {
        double p = 2 * M_PI * t_mix / mixrate;
        wr(buf + 8 * i, (uint32_t)((int32_t)lrint(12000 * sin(500 * p)) << 16), 4);
        wr(buf + 8 * i + 4, (uint32_t)((int32_t)lrint(12000 * sin(1000 * p)) << 16), 4);
    }
    nmix++;
}

static uint32_t alloc(uint32_t n) { uint32_t a = heap; heap = (heap + n + 15) & ~7u; if (heap > MEMSZ) { printf("!! bench memory\n"); exit(2); } memset(mem + a, 0, n); return a; }
static void str(uint32_t a, char *b) { int i = 0; for (; i < 39 && (b[i] = (char)rd(a + i, 1)); i++) ; b[i] = 0; }
static int illg(int op)
{
    uint32_t pc = R(M68K_REG_PC) - 2; char nm[40];
    if (pc == STOPPC) { done = 1; m68k_end_timeslice(); return 1; }
    if (pc == PLAYER) { nplayer++; return 1; }
    if (pc == MIXER) { mix(R(M68K_REG_A1)); return 1; }
    if (pc == PRE) { S(M68K_REG_D0, 0); return 1; }
    if (pc == POST) return 1;
    if (pc == SAMPLR) { record_calls++; return 1; }
    if (pc == TIMER - 30) {
        if (timer_running) { printf("!! timer request sent twice\n"); fails++; }
        tmr = R(M68K_REG_A1); timer_running = 1; tleft = (int32_t)rd(tmr + 36, 4) + (tleft < 0 ? tleft : 0);
        if (rd(tmr + 28, 2) != 9 || rd(tmr + 32, 4) || rd(tmr + 36, 4) < 700 || rd(tmr + 36, 4) > 4000) { printf("!! timer request wrong\n"); fails++; }
        return 1;
    }
    if (pc == DOS - 60) { S(M68K_REG_D0, 0x1234); return 1; }          /* Output */
    if (pc == DOS - 48) {                                              /* Write */
        uint32_t a = R(M68K_REG_D2), n = R(M68K_REG_D3);
        for (uint32_t i = 0; i < n && ncon < (int)sizeof con - 1; i++) con[ncon++] = (char)rd(a + i, 1);
        con[ncon] = 0; S(M68K_REG_D0, n); return 1;
    }
    if (pc == DOS - 906) { S(M68K_REG_D0, 0xffffffff); return 1; }     /* GetVar: not set */
    if (pc > EXEC - 1024 && pc < EXEC) {
        int lvo = (int)pc - (int)EXEC;
        switch (lvo) {
        case -84: {                                    /* MakeLibrary */
            uint32_t v = R(M68K_REG_A0), n = 0;
            while (rd(v + 4 * n, 4) != 0xffffffffu) n++;
            uint32_t neg = (n * 6 + 3) & ~3u, base = alloc(neg + R(M68K_REG_D0)) + neg;
            for (uint32_t i = 0; i < n; i++) { wr(base - 6 * (i + 1), 0x4ef9, 2); wr(base - 6 * (i + 1) + 2, rd(v + 4 * i, 4), 4); }
            S(M68K_REG_D0, base); return 1; }
        case -486: resource = R(M68K_REG_A1); return 1;                     /* AddResource */
        case -498: str(R(M68K_REG_A1), nm);                                 /* OpenResource */
            S(M68K_REG_D0, resource && !strcmp(nm, "uae.resource") ? resource : 0); return 1;
        case -552: str(R(M68K_REG_A1), nm); S(M68K_REG_D0, DOS); return 1;  /* OpenLibrary */
        case -198: case -684: S(M68K_REG_D0, alloc(R(M68K_REG_D0))); return 1;
        case -210: case -690: case -414: return 1;
        case -168: server = R(M68K_REG_A1); return 1;
        case -174: server = 0; return 1;
        case -180: if (nsoft < 8) soft[nsoft++] = R(M68K_REG_A1); return 1; /* Cause */
        case -372: S(M68K_REG_D0, tmr && !timer_running ? tmr : 0); return 1;
        case -444: str(R(M68K_REG_A0), nm); timers_open++;                  /* OpenDevice */
            if (inter) { printf("!! OpenDevice in an interrupt\n"); fails++; }
            wr(R(M68K_REG_A1) + 20, TIMER, 4); S(M68K_REG_D0, strcmp(nm, "timer.device") ? 1 : 0); return 1;
        case -306: S(M68K_REG_D0, 0); return 1;                             /* SetSignal: no Ctrl-C */
        case -120: disabled++; return 1;
        case -126: disabled--; return 1;
        case -636: return 1;
        case -108: printf("!! the driver's Alert %08x\n", R(M68K_REG_D7)); fails++; return 1;
        }
        printf("!! exec LVO %d not in the bench\n", lvo); fails++; done = 1; m68k_end_timeslice(); return 1;
    }
    printf("!! illegal %04x at %08x\n", op, pc); fails++; done = 1; m68k_end_timeslice(); return 1;
}
static const int ids[16] = { M68K_REG_D0, M68K_REG_D1, M68K_REG_D2, M68K_REG_D3, M68K_REG_D4, M68K_REG_D5, M68K_REG_D6, M68K_REG_D7,
                             M68K_REG_A0, M68K_REG_A1, M68K_REG_A2, M68K_REG_A3, M68K_REG_A4, M68K_REG_A5, M68K_REG_A6, M68K_REG_A7 };
static uint32_t R0[16] = { 0, 0xd1, 0xd2d2d2d2, 0xd3d3d3d3, 0xd4d4d4d4, 0xd5d5d5d5, 0xd6d6d6d6, 0xd7d7d7d7,
                           0xa0, 0xa1, 0xa2a2a2a2, 0xa3a3a3a3, 0xa4a4a4a4, 0xa5a5a5a5, EXEC, 0 };
static uint32_t call(const char *what, uint32_t pc, const uint32_t *regs, int all)
{
    uint32_t sp = 0x7000 - 0x100;
    for (int i = 0; i < 15; i++) S(ids[i], regs[i]);
    sp -= 4; wr(sp, STOPPC, 4); S(M68K_REG_A7, sp); S(M68K_REG_PC, pc);
    done = 0;
    for (int k = 0; k < 20000 && !done; k++) m68k_execute(100000);
    if (!done) { printf("!! %s: did not return\n", what); exit(1); }
    for (int i = 1; i < 15; i++) if ((all || (i > 1 && i != 8 && i != 9)) && R(ids[i]) != regs[i]) { printf("!! %s: register %d changed\n", what, i); fails++; }
    if (R(M68K_REG_A7) != 0x7000 - 0x100) { printf("!! %s: stack %08x\n", what, R(M68K_REG_A7)); fails++; }
    if (disabled) { printf("!! %s: Disable %d\n", what, disabled); fails++; disabled = 0; }
    return R(M68K_REG_D0);
}
static void softints(void)
{
    while (nsoft) {
        uint32_t s = soft[0], r[16]; memmove(soft, soft + 1, sizeof soft - 4); nsoft--;
        memcpy(r, R0, sizeof r); r[9] = rd(s + 14, 4); inter++; call("soft interrupt", rd(s + 18, 4), r, 0); inter--;
    }
}
static uint32_t trap;
static uint32_t sfn(uint32_t fn, uint32_t a0, uint32_t d2, uint32_t d3)
{
    uint32_t r[16]; memcpy(r, R0, sizeof r); r[0] = fn; r[2] = d2; r[3] = d3; r[8] = a0; r[9] = trap;
    return call("ahi_winuae", trap, r, 1);
}
static uint32_t own_buf, own_blk; static double own_t; static uint32_t own_rate, own_f; static int own;
static void own_server(void)                   /* what uae.audio's interrupt does */
{
    if ((int32_t)sfn(4, 0, 0, 0) <= 0) return;
    for (uint32_t i = 0; i < own_blk; i++, own_t += 1) {
        int l = (int)lrint(12000 * sin(2 * M_PI * 500 * own_t / own_rate)), r = (int)lrint(12000 * sin(2 * M_PI * 1000 * own_t / own_rate));
        wr(own_buf + 4 * i, (uint32_t)l << 16 | (r & 0xffff), 4);
    }
    sfn(2, own_buf, 0, 0);
}
static void run(double ms)                     /* 1 ms at a time: timer, interrupts, HDMI */
{
    for (double t = 0; t < ms; t += 1) {
        for (tleft -= 1000; timer_running && tleft <= 0; softints()) { timer_running = 0; soft[nsoft++] = rd(rd(tmr + 14, 4) + 16, 4); }
        softints();
        if (extern_irq) {
            extern_irq = 0; inter++;
            if (own) own_server();
            else if (server) { uint32_t r[16]; memcpy(r, R0, sizeof r); r[9] = rd(server + 14, 4); call("EXTER", rd(server + 18, 4), r, 0); }
            inter--;
        }
        softints();
        feed(1);
    }
}
/* how much of what came out is not the two sines: rms, against 12000 */
static double wrong(uint32_t from, uint32_t n, double rate, int right)
{
    double w = 2 * M_PI * (right ? 1000 : 500) / rate, a = 0, b = 0, e = 0;
    for (uint32_t i = 0; i < n; i++) { double s = right ? (int16_t)out[from + i] : out[from + i] >> 16; a += s * sin(w * i); b += s * cos(w * i); }
    a = 2 * a / n; b = 2 * b / n;
    for (uint32_t i = 0; i < n; i++) { double s = right ? (int16_t)out[from + i] : out[from + i] >> 16, d = s - a * sin(w * i) - b * cos(w * i); e += d * d; }
    if (hypot(a, b) < 11000) return 99999;
    return sqrt(e / n);
}
static uint32_t skip(void) { uint32_t i = 0; while (i < nout && !out[i]) i++; return i + 64; }

static void quality(const char *what, uint32_t rate, double lim)
{
    char t[160]; uint32_t s = skip(), n = nout > s + rate ? rate : 0;
    double l = n ? wrong(s, n, rate_now, 0) : 99999, r = n ? wrong(s, n, rate_now, 1) : 99999;
    snprintf(t, sizeof t, "%s: one second clean, HDMI %u Hz, error %.1f / %.1f, ran dry %d times", what, rate_now, l, r, (int)under);
    check(l < lim && r < lim && under == 0, t);
}
static uint32_t sym(const char *file, const char *name)
{
    FILE *f = fopen(file, "r"); char line[256]; uint32_t r = 0;
    while (fgets(line, sizeof line, f)) { unsigned a; char t, nm[200]; if (sscanf(line, "%x %c %199s", &a, &t, nm) == 3 && !strcmp(nm, name)) r = a; }
    fclose(f); if (!r) { printf("!! symbol %s\n", name); exit(2); } return r;
}
static void install(uint32_t at)
{
    uint32_t sp = 0x6f00; wr(sp, PAGE, 4); sp -= 4; wr(sp, STOPPC, 4);
    S(M68K_REG_A7, sp); S(M68K_REG_PC, at); done = 0;
    for (int k = 0; k < 100 && !done; k++) m68k_execute(100000);
}
static uint32_t lookup(const char *name)
{
    uint32_t a = alloc(40), r[16]; strcpy((char *)mem + a, name);
    memcpy(r, R0, sizeof r); r[8] = a;
    return call("resource function", rd(resource - 4, 4), r, 0);
}
static void idle(void) { run(600); nout = 0; under = 0; }

static void driver(const char *file)
{
    static uint8_t f[65536]; FILE *h = fopen(file, "rb");
    if (!h) { check(0, "uae.audio opened"); return; }
    fread(f, 1, sizeof f, h); fclose(h);
#define G(o) ((uint32_t)f[o] << 24 | f[(o) + 1] << 16 | f[(o) + 2] << 8 | f[(o) + 3])
    uint32_t len = (G(0x1c) & 0x3fffffff) * 4, o = 0x20 + len;
    memcpy(mem + DRV, f + 0x20, len);
    if ((G(o) & 0x3fffffff) == 0x3ec) { o += 4; uint32_t n; while ((n = G(o))) { o += 8; while (n--) { uint32_t at = G(o); wr(DRV + at, rd(DRV + at, 4) + DRV, 4); o += 4; } } }
    uint32_t r[16], tab = rd(DRV + 0x7c, 4), base;
    /* RTF_AUTOINIT: size, functions, structure, init */
    tab = DRV + 0x78;
    uint32_t size = rd(tab, 4), fn = rd(tab + 4, 4), init = rd(tab + 12, 4), n = 0;
    if (size > 4096 || fn < DRV || init < DRV) { check(0, "uae.audio: not the driver this bench knows"); return; }
    while (rd(fn + 4 * n, 4) != 0xffffffffu) n++;
    base = alloc(n * 6 + 4 + size) + n * 6 + 4;
    base &= ~3u;
    for (uint32_t i = 0; i < n; i++) { wr(base - 6 * (i + 1), 0x4ef9, 2); wr(base - 6 * (i + 1) + 2, rd(fn + 4 * i, 4), 4); }
    memcpy(r, R0, sizeof r); r[0] = base; r[8] = 0;
    check(call("uae.audio init", init, r, 0) == base, "uae.audio 4.4 starts and finds uae.resource");
    actrl = alloc(256);
    uint32_t hk = alloc(64);
    wr(hk + 8, PLAYER, 4); wr(hk + 40, MIXER, 4); wr(hk + 24, SAMPLR, 4);
#define A(o, v) wr(actrl + (o), v, 4)
#define LV(name, k, d0) (memcpy(r, R0, sizeof r), r[0] = (d0), r[9] = 0, r[10] = actrl, r[14] = base, call(name, base - 6 * (k), r, 0))
    static const uint32_t hz[] = { 44100, 48000, 22050, 32000, 96000 };
    for (int i = 0; i < 5; i++) {
        char t[64]; mixrate = hz[i]; t_mix = 0; idle(); record_calls = 0;
        memset(mem + actrl, 0, 256);
        A(0x0c, hk); A(0x28, hk + 32); A(0x2c, hk + 16); A(0x1c, mixrate); A(0x34, mixrate / 50); A(0x38, 16); A(0x3c, mixrate / 25); A(0x40, 8 * mixrate / 25);
        A(0x48, PRE); A(0x4c, POST);
        uint32_t a = LV("AllocAudio", 5, 0);
        if (i == 0) check(!(a & 1) && (a & 2), "AllocAudio: no error, AHI does the mixing");
        LV("Update", 10, 0);
        uint32_t e = LV("Start", 9, 1);
        if (e || !server) { check(0, "Start"); return; }
        run(2500);
        snprintf(t, sizeof t, "uae.audio at %u Hz", mixrate);
        quality(t, rate_now, hz[i] < 40000 ? 60 : 3);
        if (i == 0) {
            int before = nmix; run(1000); snprintf(t, sizeof t, "AHI's mixer runs at the pace of the sound: %d of 50 buffers", nmix - before);
            check(nmix - before >= 48 && nmix - before <= 53, t);
            /* a player that changes its rate: shorter buffers, no gap */
            uint32_t at = attach; nout = 0; under = 0;
            A(0x34, mixrate / 60); inter++; LV("Update", 10, 0); inter--;
            run(1500);
            check(attach == at && under == 0, "Update with another buffer length: the ring goes on, never dry");
        }
        LV("Stop", 11, 1); LV("FreeAudio", 6, 0);
        run(400);
        if (i == 0) check(!live && !timer_running && !server, "Stop: the ring is let go once played out, the timer stops");
    }
    /* recording and playing: no data, the program is not called with any */
    idle(); mixrate = 44100;
    A(0x1c, mixrate); A(0x34, 882); A(0x3c, 1764); A(0x40, 8 * 1764);
    LV("AllocAudio", 5, 0); LV("Update", 10, 0); LV("Start", 9, 3); run(500);
    check(record_calls == 0 && nout > 10000, "Start for playing and recording: plays, nothing recorded");
    LV("Stop", 11, 3); LV("FreeAudio", 6, 0); run(400);
    /* a screen without sound: an error, no crash */
    offer = 0; LV("AllocAudio", 5, 0); LV("Update", 10, 0);
    check(LV("Start", 9, 1) != 0, "no rate on the screen: Start gives an error");
    offer = 3;
}

/* ---- uaelib_demux ---- */
static uint32_t demux, cfg_out, cfg_txt;
static int32_t cfg(uint32_t index, const char *text, uint32_t len, uint32_t size)
{
    strcpy((char *)mem + cfg_txt, text); memset(mem + cfg_out, 0x55, 256);
    uint32_t a[6] = { 82, index, cfg_txt, len, cfg_out, size };
    for (int i = 0; i < 6; i++) wr(0x6f00 + 4 * i, a[i], 4);
    return (int32_t)call("uaelib_demux", demux, R0, 1);
}
#define OUT ((char *)mem + cfg_out)
static const struct { int from; const char *text; int to, back; } sets[] = {    /* F11's speed, a script's line, speed after it, and after "max" */
    { 0, "cachesize 0 cpu_speed real cpu_multiplier 2\n", 9, 0 }, { 0, "cpu_speed real cpu_multiplier 4\n", 7, 0 },
    { 0, "cpu_speed real cpu_multiplier 8 cycle_exact false\n", 4, 0 }, { 1, "CPU_SPEED \"Real\"  cpu_multiplier 4", 7, 1 },
    { 0, "finegrain_cpu_speed 1024\n", 7, 0 }, { 5, "cpu_speed max cpu_multiplier 16 cycle_exact false\n", 5, 5 },
    { 0, "ntsc false immediate_blits false\n", 0, 0 }, { 0, "cycle_exact true cpu_memory_exact true blitter_cycle_exact true\n", 0, 0 },
    { 0, "cpu_multiplier 4\n", 0, 0 }, { 0, "cpu_speed\tnonsense", 0, 0 }, { 0, "x cpu_speed real", 0, 0 } };

static void config(const char *file)
{
    cfg_out = alloc(256); cfg_txt = alloc(16384); demux = lookup("uaelib_demux");
    if (!check(demux && rd(demux, 4), "uaelib_demux: an address with code")) return;
    cpu_f11(0);
    check(cfg(0, "", 0, 100) == 20, "a value before anything was asked: 20");
    check(cfg(-1, "cpu_speed real\n", 15, 100) == 0 && k_speed == 9, "cpu_speed real, no multiplier yet: A500");
    cpu_f11(5); cpu_reqs = 0;
    check(cfg(-1, "cpu_speed real\n", 15, 100) == 0 && k_speed == 5 && !cpu_reqs, "... but a slower speed from F11 stays");
    for (unsigned i = 0; i < sizeof sets / sizeof *sets; i++) {
        char t[160]; cpu_f11(sets[i].from);
        int32_t e = cfg(-1, sets[i].text, strlen(sets[i].text), 1000); int to = k_speed;
        cfg(-1, "cachesize 16384 cpu_speed max\n", 30, 1000);
        snprintf(t, sizeof t, "%.*s: speed %d, max: %d", (int)strcspn(sets[i].text, "\n"), sets[i].text, to, k_speed);
        check(!e && to == sets[i].to && k_speed == sets[i].back && OUT[0] == 0, t);
    }
    cpu_f11(7);
    check(cfg(-1, "cpu_speed\n", 10, 100) == -1 && !OUT[0] && cfg(0, "", 0, 100) == -1 && !strcmp(OUT, "real") && cfg(1, "", 0, 100) == 0 && !OUT[0], "cpu_speed asked: real, once");
    check(cfg(-1, "cachesize", 0, 100) == -1 && cfg(0, "", 0, 4) == -1 && !strcmp(OUT, "163") && OUT[4] == 0x55, "cachesize: 16384, no longer than the buffer");
    check(cfg(-1, "cpu_spee", 8, 100) == -1 && cfg(0, "", 0, 100) == 10 && !OUT[0], "an unknown option: 10");
    check(cfg(-1, "cpu*", 4, 100) == -1 && cfg(0, "", 0, 100) == -1 && !strcmp(OUT, "cpu_speed=real") && cfg(1, "", 0, 100) == -1 && !strcmp(OUT, "cpu_multiplier=4") && cfg(2, "", 0, 100) == 0, "cpu*: a list");
    check(cfg(-1, "\n", 1, 100) == -1 && cfg(2, "", 0, 100) == -1 && !strcmp(OUT, "cachesize=16384") && cfg(3, "", 0, 100) == 0, "no option: all of them");
    char lng[12000]; memset(lng, 'a', sizeof lng); lng[11999] = 0;
    check(cfg(-1, lng, 11999, 100) == 10 && cfg(-1, lng, 9000, 100) == -1 && cfg(0, "", 0, 100) == 10 && cfg(-1, "cpu_speed", 9, 40000) == 0, "too long: refused, nothing overwritten");
    cfg(-1, "cpu_speed", 9, 100); wr(0x6f00 + 4, 0, 4); wr(0x6f00 + 16, 0, 4); check(call("no buffer", demux, R0, 1) == 0, "no buffer: 0");
    wr(0x6f00, 3, 4); check(call("another function", demux, R0, 1) == 0, "another function's number: 0");
    cpu_f11(0); cpu_deaf = 1; check(cfg(-1, "cpu_speed real cpu_multiplier 4", 31, 100) == 0 && !rd(PAGE + offsetof(struct bmhd_shared, cpu_req), 4), "the kernel does not answer: goes on, no request left"); cpu_deaf = 0;
    if (!file) { printf("--  uae-configuration itself: not run (give its file)\n"); return; }
    static uint8_t f[4096]; FILE *h = fopen(file, "rb");
    if (!h) { check(0, "uae-configuration opened"); return; }
    fread(f, 1, sizeof f, h); fclose(h);
    /* two hunks: code, and memory without contents; one relocation, to the second */
    uint32_t len = G(0x20) * 4, o = 0x24 + len + 4, bss = alloc(G(0x18) * 4 + 8), code = alloc(len);
    if (G(0) != 0x3f3 || G(0x1c) != 0x3e9 || G(o - 4) != 0x3ec || G(o) != 1 || G(o + 4) != 1) { check(0, "uae-configuration: not the program this bench knows"); return; }
    memcpy(mem + code, f + 0x24, len); wr(code + G(o + 8), rd(code + G(o + 8), 4) + bss, 4);
    static const struct { int from; const char *arg; int to, rc; const char *says; } run[] = {
        { 0, "cachesize 0 cpu_speed real cpu_multiplier 2\n", 9, 0, "" }, { 0, "cpu_speed real cpu_multiplier 4\n", 7, 0, "" }, { 3, "cpu_speed max\n", 3, 0, "" },
        { 0, "ntsc true\n", 0, 0, "" }, { 0, "cachesize\n", 0, 0, "16384\n" }, { 7, "cpu_speed\n", 7, 0, "real\n" }, { 0, "gfx_width\n", 0, 10, "" },
        { 0, "\n", 0, 0, "cpu_speed=max\ncpu_multiplier=0\ncachesize=16384\n" } };
    for (unsigned i = 0; i < sizeof run / sizeof *run; i++) {
        char t[160]; uint32_t r[16]; memcpy(r, R0, sizeof r);
        strcpy((char *)mem + cfg_txt, run[i].arg); r[0] = strlen(run[i].arg); r[8] = cfg_txt;
        cpu_f11(run[i].from); ncon = 0; con[0] = 0;
        uint32_t sp = 0x7000 - 0x100; for (int k = 0; k < 15; k++) S(ids[k], r[k]);
        sp -= 4; wr(sp, STOPPC, 4); S(M68K_REG_A7, sp); S(M68K_REG_PC, code); done = 0;
        for (int k = 0; k < 2000 && !done; k++) m68k_execute(100000);
        int rc = (int)R(M68K_REG_D0);
        snprintf(t, sizeof t, "uae-configuration %.*s: %d, speed %d", (int)strlen(run[i].arg) - 1, run[i].arg, rc, k_speed);
        if (!check(done && rc == run[i].rc && k_speed == run[i].to && !strcmp(con, run[i].says) && R(M68K_REG_A7) == 0x7000 - 0x100, t)) printf("    wrote: \"%s\"\n", con);
    }
}

int main(int argc, char **argv)
{
    mem = calloc(1, MEMSZ); out = malloc(4000000 * 4);
    FILE *f = fopen(argv[1], "rb"); fread(mem + LOADAT, 1, 1 << 20, f); fclose(f);
    wr(4, EXEC, 4);
    for (int lvo = 6; lvo < 1024; lvo += 6) wr(EXEC - lvo, 0x4afc, 2), wr(EXEC - lvo + 2, 0x4e75, 2), wr(DOS - lvo, 0x4afc, 2), wr(DOS - lvo + 2, 0x4e75, 2);
    wr(TIMER - 30, 0x4afc4e75, 4); wr(STOPPC, 0x4afc, 2);
    for (uint32_t a = PLAYER; a <= SAMPLR; a += 16) wr(a, 0x4afc4e75, 4);
    m68k_init(); m68k_set_cpu_type(M68K_CPU_TYPE_68040); m68k_set_illg_instr_callback(illg); m68k_pulse_reset();
    uint32_t ins = sym(argv[2], "uahi_install");
    install(ins);
    check(!resource, "Compatibility off: no uae.resource");
    wr(PAGE + offsetof(struct bmhd_shared, reserved), BMHD_OPT_UAE, 4);
    install(ins);
    if (!check(resource != 0, "Compatibility UAE: uae.resource is there")) return 1;
    char nm[40]; str(rd(resource + 10, 4), nm); check(!strcmp(nm, "uae.resource") && rd(resource + 8, 1) == 8, "its name and type");
    check(!lookup("ahi_v2") && !lookup("ahi_winua") && !lookup("ahi_winuae2") && !lookup(""), "other names: 0, not there");
    uint32_t rom = rd(resource + 42, 4) + 0xFF60;   /* UAE-Control: uae_rombase + $FF60, 0 = version, 1 = configuration */
    wr(0x6f00, 1, 4); wr(0x6f04, HEAP + 0x100000, 4);
    check(rom >= HEAP && rom < MEMSZ && rd(rom, 4) && call("rombase + $FF60", rom, R0, 1) == 0 && rom == lookup("uaelib_demux"), "rombase + $FF60: uaelib_demux, 0 for what it does not know");
    config(argc > 4 ? argv[4] : NULL);
    trap = lookup("ahi_winuae");
    check(trap && rd(trap, 4) != 0, "ahi_winuae: an address with code (the driver looks at its first long)");

    check(sfn(4, 0, 0, 0) == 0 && sfn(2, HEAP, 0, 0) == 0 && sfn(1, 0, 0, 0) == 0 && (int32_t)sfn(3, 0, 0, 0) == -1 && sfn(100, 0, 0, 0) == 0, "closed: nothing wanted, nothing played, no crash");
    check(!sfn(0, 0, 0, 882) && !sfn(0, 0, 44100, 0) && !sfn(0, 0, 44100, 0xffffffff) && !sfn(0, 0, 1000000, 882), "open with nonsense: refused");
    own = 1; own_buf = alloc(4 * 32768);
    static const struct { uint32_t rate, blk, offer, out; double lim; } t[] = {
        { 44100, 1764, 3, 44100, 2 }, { 48000, 1920, 3, 48000, 2 }, { 44100, 1764, 2, 48000, 10 }, { 22050, 882, 3, 44100, 60 },
        { 96000, 3840, 3, 48000, 5 }, { 96000, 3840, 15, 96000, 2 }, { 10000, 400, 2, 48000, 160 }, { 44100, 64, 3, 44100, 2 }, { 63000, 2520, 15, 88200, 10 } };
    for (unsigned i = 0; i < sizeof t / sizeof *t; i++) {
        char b[96]; idle(); offer = t[i].offer; own_rate = t[i].rate; own_blk = t[i].blk; own_t = 0;
        uint32_t e = sfn(0, 0, t[i].rate, t[i].blk);
        snprintf(b, sizeof b, "%u Hz, %u frames a block", t[i].rate, t[i].blk);
        if (e != t[i].rate || rate_now != t[i].out) { printf("!! %s: open %u, HDMI %u\n", b, e, rate_now); fails++; continue; }
        run(2500); quality(b, t[i].out, t[i].lim);
        sfn(1, 0, 0, 0); run(300);
        if (live || timer_running) { printf("!! %s: not let go\n", b); fails++; }
    }
    /* HDMI stops reading: the program must go on, and be heard again afterwards */
    idle(); offer = 3; own_rate = 44100; own_blk = 1764; own_t = 0; sfn(0, 0, 44100, 1764); run(500);
    kernel_dead = 1; run(400); double a = own_t; run(1000);
    char b[96]; snprintf(b, sizeof b, "HDMI stands still: %.0f of 44100 frames taken in a second", own_t - a);
    check(own_t - a > 40000 && own_t - a < 48000, b);
    kernel_dead = 0; run(300); nout = 0; under = 0; run(1500); quality("HDMI is back", 44100, 2);
    kernel_dead = 1; run(400); sfn(1, 0, 0, 0); run(100); check(!timer_running, "closed while HDMI stands still: the timer stops");
    kernel_dead = 0; idle(); own_t = 0; sfn(0, 0, 44100, 1764); run(1500); quality("opened again after that", 44100, 2); sfn(1, 0, 0, 0); run(400);
    check(timers_open == 1, "timer.device is opened once");
    own = 0;
    if (argc > 3) driver(argv[3]); else printf("--  uae.audio itself: not run (give its file)\n");
    printf("%u ok, %u failed\n", oks, fails);
    return fails != 0;
}
