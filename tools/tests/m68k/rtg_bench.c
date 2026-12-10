/* rtg_bench.c — Pi4000: runs the real bmhd.device 68k code (uaegfx.card part)
 * on Musashi, with just enough of exec to install and drive the card the way
 * rtg.library does: Open, FindCard, InitCard, then the BoardInfo hooks.
 * Checks the bmhd page (what the kernel reads) and that every call keeps
 * d2-d7/a2-a6. Run: ./run_rtg_bench.sh
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "m68k.h"

#define MEMSZ   (32u << 20)
#define EXEC    0x8000u          /* ExecBase; LVOs below it */
#define STOPPC  0x7000u          /* return address of every call: ILLEGAL there */
#define LOADAT  0x100000u
#define PAGE    0x200000u
#define BI      0x300000u
#define HEAP    0x400000u
#define VRAM    0x38e00000u

static uint8_t *mem;
static uint32_t heap = HEAP, lib_added, fails;
static int done;

static uint32_t rd(uint32_t a, int n) { uint32_t v = 0; for (int i = 0; i < n; i++) v = v << 8 | (a + i < MEMSZ ? mem[a + i] : 0); return v; }
static void wr(uint32_t a, uint32_t v, int n)
{
    if (a == 0xdeadbeef && n == 1) { putchar((int)v); return; }
    for (int i = n - 1; i >= 0; i--, v >>= 8) if (a + i < MEMSZ) mem[a + i] = (uint8_t)v;
    if (a >= MEMSZ) { printf("!! write %08x outside RAM\n", a); fails++; }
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

static uint32_t alloc(uint32_t n) { uint32_t a = heap; heap = (heap + n + 7) & ~7u; memset(mem + a, 0, n); return a; }

static int illg(int op)
{
    uint32_t pc = R(M68K_REG_PC) - 2;
    (void)op;
    if (pc == STOPPC) { done = 1; m68k_end_timeslice(); return 1; }
    if (pc > EXEC - 1024 && pc < EXEC) {
        int lvo = (int)pc - (int)EXEC;
        switch (lvo) {
        case -84: {                                  /* MakeLibrary(a0 vectors, d0 size) */
            uint32_t v = R(M68K_REG_A0), n = 0;
            while (rd(v + 4 * n, 4) != 0xffffffffu) n++;
            uint32_t neg = n * 6, base = alloc(neg + R(M68K_REG_D0)) + neg;
            for (uint32_t i = 0; i < n; i++) { wr(base - 6 * (i + 1), 0x4ef9, 2); wr(base - 6 * (i + 1) + 2, rd(v + 4 * i, 4), 4); }
            wr(base + 16, neg, 2); wr(base + 18, R(M68K_REG_D0), 2);
            S(M68K_REG_D0, base); return 1; }
        case -396: lib_added = R(M68K_REG_A1); return 1;                 /* AddLibrary */
        case -198: S(M68K_REG_D0, alloc(R(M68K_REG_D0))); return 1;       /* AllocMem */
        case -246: {                                                     /* AddTail(a0 list, a1 node) */
            uint32_t l = R(M68K_REG_A0), n = R(M68K_REG_A1), tp = rd(l + 8, 4);
            wr(n, l + 4, 4); wr(n + 4, tp, 4); wr(tp, n, 4); wr(l + 8, n, 4); return 1; }
        case -132: case -138: return 1;                                  /* Forbid, Permit */
        }
        printf("!! exec LVO %d not in the bench\n", lvo); fails++;
        done = 1; m68k_end_timeslice(); return 1;
    }
    printf("!! illegal %04x at %08x\n", op, pc); fails++;
    done = 1; m68k_end_timeslice(); return 1;
}

/* call: registers as given, a6 as given; returns d0. Checks d2-d7/a2-a5 kept
   (a6 too when keep_a6). */
static uint32_t call(const char *what, uint32_t pc, const uint32_t regs[16])
{
    static const int ids[16] = { M68K_REG_D0, M68K_REG_D1, M68K_REG_D2, M68K_REG_D3, M68K_REG_D4, M68K_REG_D5, M68K_REG_D6, M68K_REG_D7,
                                 M68K_REG_A0, M68K_REG_A1, M68K_REG_A2, M68K_REG_A3, M68K_REG_A4, M68K_REG_A5, M68K_REG_A6, M68K_REG_A7 };
    uint32_t sp = 0x7f00;
    for (int i = 0; i < 15; i++) S(ids[i], regs[i]);
    sp -= 4; wr(sp, STOPPC, 4);
    S(M68K_REG_A7, sp); S(M68K_REG_SP, sp);
    S(M68K_REG_PC, pc);
    done = 0;
    for (int k = 0; k < 2000 && !done; k++) m68k_execute(100000);
    if (!done) { printf("!! %s: did not return\n", what); fails++; return 0; }
    for (int i = 2; i < 15; i++) if (i != 8 && i != 9 && R(ids[i]) != regs[i]) {
        printf("!! %s: %c%d changed %08x -> %08x\n", what, i < 8 ? 'd' : 'a', i & 7, regs[i], R(ids[i])); fails++; }
    if (R(M68K_REG_A7) != sp + 4) { printf("!! %s: stack off by %d\n", what, (int)(R(M68K_REG_A7) - sp - 4)); fails++; }
    return R(M68K_REG_D0);
}

static void check(int ok, const char *what) { printf("%s %s\n", ok ? "ok " : "!! ", what); if (!ok) fails++; }

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "rtg_bench image.bin symbols.txt\n"); return 2; }
    mem = calloc(1, MEMSZ);
    FILE *f = fopen(argv[1], "rb"); size_t n = fread(mem + LOADAT, 1, 1 << 20, f); fclose(f);
    uint32_t sym_install = 0, sym_page = 0;
    char line[256]; f = fopen(argv[2], "r");
    while (fgets(line, sizeof line, f)) {
        unsigned a; char t, nm[200];
        if (sscanf(line, "%x %c %199s", &a, &t, nm) == 3) {
            if (!strcmp(nm, "rtg_install")) sym_install = a;
            if (!strcmp(nm, "bmhd_page")) sym_page = a;
        }
    }
    fclose(f);
    printf("image %zu bytes, rtg_install %08x, bmhd_page %08x\n", n, sym_install, sym_page);
    wr(sym_page, PAGE, 4);
    wr(4, EXEC, 4);
    for (int lvo = 6; lvo < 1024; lvo += 6) wr(EXEC - lvo, 0x4afc, 2), wr(EXEC - lvo + 2, 0x4e75, 2);
    wr(STOPPC, 0x4afc, 2);
    /* the page as the kernel leaves it */
    wr(PAGE + 0, 0x424d4844u, 4);
    wr(PAGE + 0x140, 0x52544731u, 4); wr(PAGE + 0x144, VRAM, 4); wr(PAGE + 0x148, 16u << 20, 4);
    wr(PAGE + 0x14c, 1920, 4); wr(PAGE + 0x150, 1080, 4);
    wr(PAGE + 0x15c, 1, 4);                       /* left on by the session before a reset */
    /* BoardInfo, ResolutionsList empty */
    wr(BI + 158, BI + 162, 4); wr(BI + 162, 0, 4); wr(BI + 166, BI + 158, 4);

    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68020);
    m68k_set_illg_instr_callback(illg);
    m68k_pulse_reset();

    uint32_t r[16] = { 0, 0, 0xd2d2d2d2, 0xd3d3d3d3, 0xd4d4d4d4, 0xd5d5d5d5, 0xd6d6d6d6, 0xd7d7d7d7,
                       0, 0, 0xa2a2a2a2, 0xa3a3a3a3, 0xa4a4a4a4, 0xa5a5a5a5, 0xa6a6a6a6, 0 };
    /* rtg_install(page): C, argument on the stack */
    {
        uint32_t sp = 0x7f00 - 4; wr(sp, PAGE, 4);
        S(M68K_REG_A7, sp - 4); wr(sp - 4, STOPPC, 4); S(M68K_REG_PC, sym_install); done = 0;
        for (int k = 0; k < 100 && !done; k++) m68k_execute(100000);
    }
    check(lib_added != 0, "uaegfx.card in die Bibliotheksliste");
    check(rd(PAGE + 0x15c, 4) == 0, "on nach Reset 0");
    uint32_t base = lib_added;
    char name[40] = {0}; for (int i = 0; i < 39; i++) name[i] = (char)rd(rd(base + 10, 4) + i, 1);
    check(!strcmp(name, "uaegfx.card"), name);

    r[14] = base;
    check(call("Open", base - 6, r) == base, "OpenLibrary -> Basis");
    r[8] = BI;
    check(call("FindCard", base - 30, r) != 0, "FindCard TRUE");
    check(rd(BI + 4, 4) == VRAM && rd(BI + 12, 4) == (16u << 20), "MemoryBase/MemorySize");
    check(call("FindCard", base - 30, r) == 0, "FindCard 2. Mal FALSE");
    check(call("InitCard", base - 36, r) != 0, "InitCard TRUE");
    check(rd(BI + 170, 4) == 14, "BoardType BT_uaegfx");
    check(rd(BI + 200, 2) == 0x72, "RGBFormats CLUT|R5G6B5PC|R5G5B5PC|A8R8G8B8");
    check((rd(BI + 186, 4) & ((1u << 26) | (1u << 20) | 2u)) == ((1u << 26) | (1u << 20) | 2u), "Flags");
    check(rd(PAGE + 0x148 + 0x10, 4) == 0x55474658u, "card = UGFX");

    /* the resolutions */
    uint32_t mi720 = 0, cnt = 0;
    for (uint32_t lr = rd(BI + 158, 4); rd(lr, 4); lr = rd(lr, 4)) {
        char nm[23] = {0}; for (int i = 0; i < 22; i++) nm[i] = (char)rd(lr + 20 + i, 1);
        uint32_t w = rd(lr + 46, 2), h = rd(lr + 48, 2), m16 = rd(lr + 52 + 8, 4), m32 = rd(lr + 52 + 16, 4), m8 = rd(lr + 52 + 4, 4);
        if (!m8 || rd(m8 + 22, 1) != 8) { printf("!! 8-Bit-Modus fehlt\n"); fails++; }
        printf("    %-16s id %08x %4ux%-4u  16:%ux%u/%u  32:%ux%u/%u  clk %u\n", nm, rd(lr + 42, 4), w, h,
               rd(m16 + 18, 2), rd(m16 + 20, 2), rd(m16 + 22, 1), rd(m32 + 18, 2), rd(m32 + 20, 2), rd(m32 + 22, 1), rd(m32 + 44, 4));
        if (rd(rd(lr + 10, 4), 4) != 0x5039362d) { printf("!! ln_Name\n"); fails++; }
        if (rd(lr + 72, 4) != BI) { printf("!! BoardInfo\n"); fails++; }
        if (w == 1280 && h == 720) mi720 = m32;
        cnt++;
    }
    check(cnt >= 15 && mi720, "Aufloesungen bis 1920x1080, 1280x720 dabei");

    /* rtg.library opening a 1280x720x32 screen */
    uint32_t hooks = BI;
    uint32_t q[16]; memcpy(q, r, sizeof q); q[14] = 0x12345678;    /* a6 unset in hooks */
    q[8] = hooks; q[9] = mi720; q[0] = 0;
    call("SetGC", rd(BI + 294, 4), q);
    check(rd(PAGE + 0x168, 4) == 1280 && rd(PAGE + 0x16c, 4) == 720, "SetGC -> 1280x720");
    q[0] = 1280; q[7] = 6;
    check(call("BytesPerRow", rd(BI + 302, 4), q) == 5120, "CalculateBytesPerRow 1280x32 = 5120");
    q[7] = 4; check(call("BytesPerRow", rd(BI + 302, 4), q) == 2560, "CalculateBytesPerRow 1280x16 = 2560");
    q[9] = VRAM + 0x1000; q[0] = 1280; q[1] = 0; q[2] = 10; q[7] = 6;
    call("SetPanning", rd(BI + 298, 4), q);
    check(rd(PAGE + 0x160, 4) == VRAM + 0x1000 + 10 * 5120 && rd(PAGE + 0x164, 4) == 5120 && rd(PAGE + 0x170, 4) == 6,
          "SetPanning: Start, Bytes je Zeile, Format");
    check(rd(BI + 568, 2) == 10, "YOffset");
    q[0] = 1; check(call("SetSwitch", rd(BI + 282, 4), q) == 0, "SetSwitch(1) -> alt 0");
    check(rd(PAGE + 0x15c, 4) == 1, "on = 1");
    q[0] = 1; call("SetDisplay", rd(BI + 314, 4), q);
    q[9] = mi720; q[0] = 123456; call("ResolvePixelClock", rd(BI + 318, 4), q);
    check(rd(mi720 + 44, 4) == 123456, "ResolvePixelClock");
    check(call("GetPixelClock", rd(BI + 322, 4), q) == 123456, "GetPixelClock");
    q[9] = 0xabcd00; check(call("CalculateMemory", rd(BI + 306, 4), q) == 0xabcd00, "CalculateMemory");
    wr(PAGE + 0x14c, 0, 4); call("WaitVerticalSync", rd(BI + 346, 4), q); wr(PAGE + 0x14c, 1920, 4);   /* v1.22: no HDMI -> back at once */
    wr(PAGE + 0x188, 1, 4); check(call("GetVSyncState", rd(BI + 486, 4), q) == 1, "GetVSyncState: im Austastbereich");
    wr(PAGE + 0x188, 0, 4); check(call("GetVSyncState", rd(BI + 486, 4), q) == 0, "GetVSyncState: im Bild");
    wr(BI + 578 + 3 * 5, 0x12, 1); wr(BI + 578 + 3 * 5 + 1, 0x34, 1); wr(BI + 578 + 3 * 5 + 2, 0x56, 1);
    q[0] = 5; q[1] = 1; call("SetColorArray", rd(BI + 286, 4), q);
    check(rd(PAGE + 0x20200 + 4 * 5, 4) == 0x123456 && rd(PAGE + 0x180, 4) == 1, "SetColorArray -> Farbe 5 auf der Seite, clut_seq 1");
    /* v1.21: the hardware sprite */
    check(rd(BI + 186, 4) & 1u, "BIF_HARDWARESPRITE");
    {
        uint32_t C = PAGE + 0x20600, img = alloc(64);
        wr(img + 4, 0x8000, 2); wr(img + 6, 0x4000, 2);          /* row 0: pixel 0 = 1, pixel 1 = 2 */
        wr(img + 8, 0xc000, 2); wr(img + 10, 0xc000, 2);         /* row 1: pixels 0, 1 = 3 */
        wr(BI + 1386, 16, 1); wr(BI + 1387, 2, 1); wr(BI + 1390, img, 4);
        q[0] = 1; check(call("SetSprite", rd(BI + 518, 4), q) == 1, "SetSprite(1) TRUE");
        check(rd(C + 4, 4) == 1 && rd(C + 8, 4) == 16 && rd(C + 12, 4) == 2, "Sprite an, 16x2");
        check(mem[C + 48] == 1 && mem[C + 49] == 2 && mem[C + 50] == 0 && mem[C + 48 + 64] == 3 && mem[C + 49 + 64] == 3,
              "Sprite-Bild: Pixel 1, 2, 0 / 3, 3");
        wr(BI + 1382, 100, 2); wr(BI + 1384, 50, 2);
        call("SetSpritePosition", rd(BI + 522, 4), q);
        check(rd(C + 16, 4) == 100 && rd(C + 20, 4) == 40, "SetSpritePosition: 100, 50 - YOffset 10");
        q[0] = 0; q[1] = 0x11; q[2] = 0x22; q[3] = 0x33;
        check(call("SetSpriteColor", rd(BI + 530, 4), q) == 1 && rd(C + 36, 4) == 0x112233, "SetSpriteColor 0 -> Farbe 1");
        q[0] = 0; call("SetSprite", rd(BI + 518, 4), q);
        check(rd(C + 4, 4) == 0, "SetSprite(0) -> aus");
    }
    q[0] = 0; check(call("SetSwitch", rd(BI + 282, 4), q) == 1, "SetSwitch(0) -> alt 1");
    check(call("Close", base - 12, r) == 0, "Close");

    printf("%s: %u Fehler\n", fails ? "FEHLER" : "alles gut", fails);
    return fails ? 1 : 0;
}
