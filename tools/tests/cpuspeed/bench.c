/* bench.c - Pi4000 v1.52: C:CPUSpeed itself, the hunk file as it ships,
 * on Musashi. exec and dos are played here; OpenDevice/DoIO answer as
 * bmhd.device's control unit and the kernel do (both tested on their own:
 * tools/tests/hd). Run: ./run.sh
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "m68k.h"
#include "bm_hd.h"

#define MEMSZ  (4u << 20)
#define EXEC   0x10000u
#define DOSB   0x12000u
#define STOPPC 0x7000u
#define LOADAT 0x100000u
#define ARGS   0x80000u
static uint8_t *mem;
static uint32_t heap = 0x200000, fails, oks;
static int done, pi4000 = 1, k_speed, k_saved = -1, k_chip, k_csaved = -1, k_old, n_open, n_close, n_ports;
static char outbuf[8192]; static size_t nout;

static uint32_t rd(uint32_t a, int n) { uint32_t v = 0; for (int i = 0; i < n; i++) v = v << 8 | (a + i < MEMSZ ? mem[a + i] : 0); return v; }
static void wr(uint32_t a, uint32_t v, int n) { for (int i = n - 1; i >= 0; i--, v >>= 8) if (a + i < MEMSZ) mem[a + i] = (uint8_t)v; }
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
static uint32_t alloc(uint32_t n) { uint32_t a = heap; heap = (heap + n + 7) & ~7u; memset(mem + a, 0, n); return a; }
static void cstr(uint32_t a, char *b, int max) { int i = 0; while (i < max - 1 && mem[a + i]) { b[i] = (char)mem[a + i]; i++; } b[i] = 0; }

static int illg(int op)
{
    uint32_t pc = R(M68K_REG_PC) - 2;
    if (pc == STOPPC) { done = 1; m68k_end_timeslice(); return 1; }
    char nm[64];
    if (pc > EXEC - 1024 && pc < EXEC) {
        switch ((int)pc - (int)EXEC) {
        case -552: cstr(R(M68K_REG_A1), nm, sizeof nm); S(M68K_REG_D0, strcmp(nm, "dos.library") ? 0 : DOSB); return 1;
        case -414: return 1;
        case -666: n_ports++; S(M68K_REG_D0, alloc(34)); return 1;            /* CreateMsgPort */
        case -672: n_ports--; return 1;
        case -654: S(M68K_REG_D0, alloc(R(M68K_REG_D0))); return 1;           /* CreateIORequest */
        case -660: return 1;
        case -444: {                                                          /* OpenDevice */
            cstr(R(M68K_REG_A0), nm, sizeof nm);
            int ok = pi4000 && !strcmp(nm, "bmhd.device") && R(M68K_REG_D0) == BMHD_CTL_UNIT;
            if (ok) n_open++;
            wr(R(M68K_REG_A1) + 31, ok ? 0 : 0xff, 1);
            S(M68K_REG_D0, ok ? 0 : 0xffffffffu); return 1; }
        case -450: n_close++; return 1;
        case -456: {                                                          /* DoIO */
            uint32_t io = R(M68K_REG_A1), c = rd(io + 28, 2), r = rd(io + 36, 4);
            int e = 0;
            if (c != BMHD_CMD_CPUSPEED) e = -3;
            else if (r == BMHD_CPU_RESTORE) { if (k_saved >= 0) k_speed = k_saved; k_saved = -1; if (k_csaved >= 0) k_chip = k_csaved; k_csaved = -1; }
            else if (!k_old && (r >> 16) && (r >> 16) < 3 && (r & 0xffffu) <= 10) {   /* v1.66: Chip RAM too */
                if (k_csaved < 0) k_csaved = k_chip;
                k_chip = (r & BMHD_SET_FAST) != 0;
                if (r & 0xffffu) { if (k_saved < 0) k_saved = k_speed; k_speed = (int)(r & 0xffffu) - 1; }
            }
            else if (r && r - 1 < 10) { if (k_saved < 0) k_saved = k_speed; k_speed = (int)r - 1; }
            wr(io + 32, (uint32_t)k_speed | (k_saved >= 0 ? BMHD_CPU_SAVED : 0) |
               (k_old ? 0 : BMHD_HAS_CHIP | (k_chip ? BMHD_CHIP_FAST : 0) | (k_csaved >= 0 ? BMHD_CHIP_SAVED : 0)), 4);
            wr(io + 31, (uint32_t)e, 1);
            S(M68K_REG_D0, (uint32_t)e); return 1; }
        }
    }
    if (pc > DOSB - 1024 && pc < DOSB) {
        switch ((int)pc - (int)DOSB) {
        case -60: S(M68K_REG_D0, 0x1234); return 1;                            /* Output */
        case -48: { uint32_t b = R(M68K_REG_D2), n = R(M68K_REG_D3);           /* Write */
            if (R(M68K_REG_D1) != 0x1234) { printf("!! Write to %x\n", R(M68K_REG_D1)); fails++; }
            for (uint32_t i = 0; i < n && nout < sizeof outbuf - 1; i++) outbuf[nout++] = (char)mem[b + i];
            outbuf[nout] = 0; S(M68K_REG_D0, n); return 1; }
        }
    }
    printf("!! call %08x not in the bench\n", pc); fails++;
    done = 1; m68k_end_timeslice(); return 1;
}

/* the hunk file: HUNK_HEADER, one HUNK_CODE, HUNK_RELOC32 to itself, HUNK_END */
static const uint8_t *hb;
static uint32_t L(uint32_t i) { return (uint32_t)hb[4*i] << 24 | hb[4*i+1] << 16 | hb[4*i+2] << 8 | hb[4*i+3]; }
static uint32_t load_hunk(const char *path)
{
    FILE *f = fopen(path, "rb"); if (!f) { printf("!! %s\n", path); exit(2); }
    static uint8_t b[65536]; size_t n = fread(b, 1, sizeof b, f); fclose(f); hb = b;
    uint32_t i = 0;
    if (L(i++) != 0x3F3 || L(i++) != 0) { puts("!! no hunk header"); exit(2); }
    uint32_t nh = L(i++); i += 2; i += nh;
    if (nh != 1 || L(i++) != 0x3E9) { puts("!! one code hunk expected"); exit(2); }
    uint32_t sz = L(i++);
    memcpy(mem + LOADAT, b + 4 * i, sz * 4); i += sz;
    while (4 * i < n) {
        uint32_t t = L(i++);
        if (t == 0x3EC) for (;;) { uint32_t k = L(i++); if (!k) break; i++; for (uint32_t j = 0; j < k; j++) { uint32_t o = L(i++); wr(LOADAT + o, rd(LOADAT + o, 4) + LOADAT, 4); } }
        else if (t == 0x3F2) break;
        else { printf("!! hunk %x\n", t); exit(2); }
    }
    return sz * 4;
}

static uint32_t run(const char *args)
{
    size_t n = strlen(args);
    memcpy(mem + ARGS, args, n + 1);
    nout = 0; outbuf[0] = 0;
    uint32_t sp = 0x7f00;
    sp -= 4; wr(sp, STOPPC, 4);
    S(M68K_REG_A7, sp); S(M68K_REG_SP, sp);
    S(M68K_REG_A0, ARGS); S(M68K_REG_D0, (uint32_t)n);
    S(M68K_REG_D2, 0xd2d2d2d2); S(M68K_REG_A5, 0xa5a5a5a5);
    S(M68K_REG_PC, LOADAT);
    done = 0;
    for (int k = 0; k < 2000 && !done; k++) m68k_execute(100000);
    if (!done) { printf("!! did not return\n"); fails++; }
    if (R(M68K_REG_D2) != 0xd2d2d2d2 || R(M68K_REG_A5) != 0xa5a5a5a5 || R(M68K_REG_A7) != 0x7f00) { printf("!! registers not kept\n"); fails++; }
    return R(M68K_REG_D0);
}
static void check(int ok, const char *what) { printf("%s %s\n", ok ? "ok " : "!! ", what); if (ok) oks++; else fails++; }

int main(int argc, char **argv)
{
    if (argc < 2) return 2;
    mem = calloc(1, MEMSZ);
    uint32_t sz = load_hunk(argv[1]);
    printf("CPUSpeed: %u bytes of code\n", sz);
    wr(4, EXEC, 4);
    for (int lvo = 6; lvo < 1024; lvo += 6) { wr(EXEC - lvo, 0x4afc, 2); wr(EXEC - lvo + 2, 0x4e75, 2); wr(DOSB - lvo, 0x4afc, 2); wr(DOSB - lvo + 2, 0x4e75, 2); }
    wr(STOPPC, 0x4afc, 2);
    m68k_init(); m68k_set_cpu_type(M68K_CPU_TYPE_68040); m68k_set_illg_instr_callback(illg); m68k_pulse_reset();

    uint32_t rc = run("\n");
    check(rc == 0 && strstr(outbuf, "CPU speed: Full (JIT)\n") && !strstr(outbuf, "RESTORE"), "CPUSpeed: zeigt \"Full (JIT)\"");
    rc = run("A1200\n");
    check(rc == 0 && k_speed == 7 && strstr(outbuf, "68020 14 MHz A1200") && strstr(outbuf, "RESTORE goes back"), "CPUSpeed A1200");
    rc = run("  a500 \n");
    check(rc == 0 && k_speed == 9 && strstr(outbuf, "68000 7 MHz A500"), "CPUSpeed a500 (klein, Leerzeichen)");
    rc = run("\"030-50\"\n");
    check(rc == 0 && k_speed == 5, "CPUSpeed \"030-50\" (in Anführungszeichen)");
    rc = run("RESTORE\n");
    check(rc == 0 && k_speed == 0 && strstr(outbuf, "Full (JIT)"), "CPUSpeed RESTORE: zurück auf voll");
    rc = run("full\n");
    check(rc == 0 && k_speed == 0, "CPUSpeed full");
    rc = run("A2000\n");
    check(rc == 10 && k_speed == 0 && strstr(outbuf, "unknown speed or option \"A2000\"\n") && strstr(outbuf, "Usage"), "unbekannt: RC 10, Hilfe, nichts geändert");
    rc = run("LIST\n");
    check(rc == 0 && strstr(outbuf, "020-14 / A1200") && strstr(outbuf, "000-7 / A500") && strstr(outbuf, "060-75"), "LIST nennt alle");
    rc = run("?\n");
    check(rc == 0 && strstr(outbuf, "Usage"), "? zeigt die Hilfe");
    rc = run("RESTORE\n");
    rc = run("CHIP=FAST\n");
    check(rc == 0 && k_chip == 1 && k_speed == 0 && strstr(outbuf, "Chip RAM: Fast  (RESTORE goes back)\n"), "CHIP=FAST: nur das Chip RAM");
    rc = run("a1200 chip=7mhz\n");
    check(rc == 0 && k_chip == 0 && k_speed == 7 && strstr(outbuf, "A1200") && strstr(outbuf, "Chip RAM: Real (7 MHz)"), "A1200 CHIP=7MHz: beides");
    rc = run("RESTORE\n");
    check(rc == 0 && k_chip == 0 && k_speed == 0 && !strstr(outbuf, "goes back"), "RESTORE: beides zurück");
    rc = run("A1200 CHIP=SLOW\n");
    check(rc == 10 && k_speed == 0 && k_chip == 0 && strstr(outbuf, "\"A1200 CHIP=SLOW\""), "falsches CHIP: RC 10, nichts geändert");
    k_old = 1;                                    /* the new command on a Pi4000 before v1.66 */
    rc = run("A1200\n");
    check(rc == 0 && k_speed == 7 && !strstr(outbuf, "Chip RAM"), "altes Pi4000: Tempo geht weiter");
    rc = run("A500 CHIP=REAL\n");
    check(rc == 20 && k_speed == 7 && strstr(outbuf, "does not support CHIP"), "altes Pi4000: CHIP gemeldet, nichts geändert");
    run("RESTORE\n"); k_old = 0;
    check(n_open == n_close && n_ports == 0, "Gerät geschlossen, Ports freigegeben");
    pi4000 = 0;
    rc = run("A1200\n");
    check(rc == 20 && strstr(outbuf, "not Pi4000"), "ohne Pi4000: RC 20 und eine Meldung");
    printf("\n%s: %u ok, %u Fehler\n", fails ? "FAILED" : "PASS", oks, fails);
    return fails ? 1 : 0;
}
