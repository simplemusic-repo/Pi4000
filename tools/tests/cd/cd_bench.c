/* cd_bench.c — Pi4000 v1.42: the CD drive end to end.
 * The real bmhd.device (68k, on Musashi) asks with SCSI and trackdisk
 * commands; the real kernel side (bm_cd.c, bm_fat.c on a card image) reads
 * the disc images. Checks what a CD file system would see against the
 * image files. Run: ./run.sh
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "m68k.h"
#include "bm_fat.h"
#include "bm_hd.h"

extern FILE *sd_img;
void *tlsf;

#define MEMSZ   (32u << 20)
#define EXEC    0x10000u
#define STOPPC  0x7000u
#define LOADAT  0x100000u
#define PAGE    0x200000u
#define HEAP    0x600000u
#define HD_SCSICMD_ 28

static uint8_t *mem;
static uint32_t heap = HEAP, fails, oks, n_cause, last_cause, n_intsrv, n_reply;
#define EXPB    0x12000u                       /* v1.47: expansion.library, for CD0 automatic */
static uint32_t n_openlib, n_boot, boot_dn, boot_pri, boot_cd, mk_pp;
static int done;

static uint32_t rd(uint32_t a, int n) { uint32_t v = 0; for (int i = 0; i < n; i++) v = v << 8 | (a + i < MEMSZ ? mem[a + i] : 0); return v; }
static void service(void);
static void wr(uint32_t a, uint32_t v, int n)
{
    if (a == 0xdeadbeef && n == 1) { putchar((int)v); return; }
    uint32_t v0 = v;
    for (int i = n - 1; i >= 0; i--, v >>= 8) if (a + i < MEMSZ) mem[a + i] = (uint8_t)v;
    if (a >= MEMSZ) { printf("!! write %08x outside RAM\n", a); fails++; }
    if (a == PAGE + 0x10 && n == 4 && v0 == BMHD_REQ) service();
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

/* ---- the kernel side --------------------------------------------------- */
static uint64_t clk = 1000000;                    /* v1.68: the Pi's clock, 1 MHz */
uint64_t cdda_now(void) { return clk; }
uint64_t cdda_hz(void) { return 1000000; }
static struct bmhd_cd hcd;
static uint8_t hbuf[BMHD_BUF];
static void sync_cd(void)
{
    uint32_t o = PAGE + offsetof(struct bmhd_shared, cd);
    wr(o + offsetof(struct bmhd_cd, present), hcd.present, 4);
    wr(o + offsetof(struct bmhd_cd, blocks), hcd.blocks, 4);
    wr(o + offsetof(struct bmhd_cd, changes), hcd.changes, 4);
    wr(o + offsetof(struct bmhd_cd, ntracks), hcd.ntracks, 4);
    for (int i = 0; i <= (int)BMHD_CD_TRACKS; i++) {
        wr(o + offsetof(struct bmhd_cd, start) + 4 * i, hcd.start[i], 4);
        wr(o + offsetof(struct bmhd_cd, ctl) + i, hcd.ctl[i], 1);
    }
    wr(o + offsetof(struct bmhd_cd, play_state), hcd.play_state, 4);
    wr(o + offsetof(struct bmhd_cd, play_lba), hcd.play_lba, 4);
    wr(o + offsetof(struct bmhd_cd, play_seq), hcd.play_seq, 4);
}
static void service(void)
{
    uint32_t seq = rd(PAGE + 0x14, 4), cmd = rd(PAGE + 0x18, 4), un = rd(PAGE + 0x1c, 4);
    uint32_t lba = rd(PAGE + 0x20, 4), n = rd(PAGE + 0x24, 4);
    int32_t res = -9;
    if (un == BMHD_CD_UNIT && cmd == BMHD_CD_READ) {
        res = bm_cd_read(lba, n, hbuf);
        if (res > 0) memcpy(mem + PAGE + 0x200, hbuf, (size_t)res * 2048);
    }
    if (un == BMHD_CD_UNIT && cmd == BMHD_CD_RAW) {
        res = bm_cd_raw(lba, n, hbuf);
        if (res > 0) memcpy(mem + PAGE + 0x200, hbuf, (size_t)res * 2352);
    }
    if (un == BMHD_CD_UNIT && cmd >= BMHD_CD_PLAY) res = bm_cd_play(cmd, lba, n);
    if (un == BMHD_CD_UNIT) sync_cd();
    wr(PAGE + 0x28, (uint32_t)res, 4);
    wr(PAGE + 0x2c, seq, 4);
    for (int i = 3; i >= 0; i--) mem[PAGE + 0x10 + (3 - i)] = (uint8_t)((res < 0 ? BMHD_ERROR : BMHD_DONE) >> (i * 8));
}
static void disc(const char *path)
{
    bm_cd_insert(path);
    bm_cd_poll();
    sync_cd();
}

/* ---- exec ---------------------------------------------------------------- */
static int illg(int op)
{
    uint32_t pc = R(M68K_REG_PC) - 2;
    if (pc == STOPPC) { done = 1; m68k_end_timeslice(); return 1; }
    if (pc > EXEC - 1024 && pc < EXEC) {
        int lvo = (int)pc - (int)EXEC;
        switch (lvo) {
        case -198: S(M68K_REG_D0, alloc(R(M68K_REG_D0))); return 1;      /* AllocMem */
        case -210: return 1;                                            /* FreeMem */
        case -624: memmove(mem + R(M68K_REG_A1), mem + R(M68K_REG_A0), R(M68K_REG_D0)); return 1;   /* CopyMem */
        case -246: {                                                    /* AddTail */
            uint32_t l = R(M68K_REG_A0), n = R(M68K_REG_A1), tp = rd(l + 8, 4);
            wr(n, l + 4, 4); wr(n + 4, tp, 4); wr(tp, n, 4); wr(l + 8, n, 4); return 1; }
        case -252: {                                                    /* Remove */
            uint32_t n = R(M68K_REG_A1), s = rd(n, 4), p = rd(n + 4, 4);
            wr(p, s, 4); wr(s + 4, p, 4); return 1; }
        case -168: n_intsrv++; return 1;                                /* AddIntServer */
        case -180: n_cause++; last_cause = R(M68K_REG_A1); return 1;     /* Cause */
        case -378: n_reply++; return 1;                                 /* ReplyMsg */
        case -132: case -138: case -120: case -126:                     /* Forbid Permit Disable Enable */
        case -558: case -564: case -570: return 1;                      /* semaphores */
        }
        if (lvo == -552) { n_openlib++; S(M68K_REG_D0, EXPB); return 1; }   /* OpenLibrary: expansion */
        if (lvo == -414 || lvo == -636) return 1;                          /* CloseLibrary, CacheClearU */
        if (lvo == -498) { S(M68K_REG_D0, 0); return 1; }                   /* OpenResource: none */
        printf("!! exec LVO %d not in the bench\n", lvo); fails++;
        done = 1; m68k_end_timeslice(); return 1;
    }
    if (pc > EXPB - 1024 && pc < EXPB) {
        int lvo = (int)pc - (int)EXPB;
        switch (lvo) {
        case -48: S(M68K_REG_D0, alloc(80)); return 1;                  /* AllocConfigDev */
        case -30: return 1;                                             /* AddConfigDev */
        case -72: S(M68K_REG_D0, 0); return 1;                          /* FindConfigDev */
        case -144: { mk_pp = R(M68K_REG_A0); uint32_t dn = alloc(44);     /* MakeDosNode */
            wr(dn + 40, rd(mk_pp, 4), 4); S(M68K_REG_D0, dn); return 1; }
        case -36: n_boot++; boot_pri = R(M68K_REG_D0); boot_dn = R(M68K_REG_A0); boot_cd = R(M68K_REG_A1);   /* AddBootNode */
            S(M68K_REG_D0, 1); return 1;
        }
        printf("!! expansion LVO %d not in the bench\n", lvo); fails++;
        done = 1; m68k_end_timeslice(); return 1;
    }
    printf("!! illegal %04x at %08x\n", op, pc); fails++;
    done = 1; m68k_end_timeslice(); return 1;
}

static uint32_t call(const char *what, uint32_t pc, const uint32_t regs[16], int nargs, const uint32_t *args)
{
    static const int ids[16] = { M68K_REG_D0, M68K_REG_D1, M68K_REG_D2, M68K_REG_D3, M68K_REG_D4, M68K_REG_D5, M68K_REG_D6, M68K_REG_D7,
                                 M68K_REG_A0, M68K_REG_A1, M68K_REG_A2, M68K_REG_A3, M68K_REG_A4, M68K_REG_A5, M68K_REG_A6, M68K_REG_A7 };
    uint32_t sp = 0x7f00;
    for (int i = nargs - 1; i >= 0; i--) { sp -= 4; wr(sp, args[i], 4); }
    uint32_t top = sp;
    for (int i = 0; i < 15; i++) S(ids[i], regs[i]);
    sp -= 4; wr(sp, STOPPC, 4);
    S(M68K_REG_A7, sp); S(M68K_REG_SP, sp);
    S(M68K_REG_PC, pc);
    done = 0;
    for (int k = 0; k < 20000 && !done; k++) m68k_execute(100000);
    if (!done) { printf("!! %s: did not return\n", what); fails++; return 0; }
    for (int i = 2; i < 15; i++) if (i != 8 && i != 9 && R(ids[i]) != regs[i]) {
        printf("!! %s: %c%d changed %08x -> %08x\n", what, i < 8 ? 'd' : 'a', i & 7, regs[i], R(ids[i])); fails++; }
    if (R(M68K_REG_A7) != top) { printf("!! %s: stack off\n", what); fails++; }
    return R(M68K_REG_D0);
}
static void check(int ok, const char *what) { printf("%s %s\n", ok ? "ok " : "!! ", what); if (ok) oks++; else fails++; }

static uint32_t sym(const char *file, const char *name)
{
    FILE *f = fopen(file, "r");
    char line[256]; uint32_t r = 0;
    while (fgets(line, sizeof line, f)) {
        unsigned a; char t, nm[200];
        if (sscanf(line, "%x %c %199s", &a, &t, nm) == 3 && !strcmp(nm, name)) r = a;
    }
    fclose(f);
    if (!r) { printf("!! symbol %s missing\n", name); exit(2); }
    return r;
}

static uint32_t D, IO, IO2, SC, CDB, DATA, SENSE, s_open, s_beginio, s_vbl;
static uint32_t R0[16] = { 0, 0, 0xd2d2d2d2, 0xd3d3d3d3, 0xd4d4d4d4, 0xd5d5d5d5, 0xd6d6d6d6, 0xd7d7d7d7,
                           0, 0, 0xa2a2a2a2, 0xa3a3a3a3, 0xa4a4a4a4, 0xa5a5a5a5, 0, 0 };

/* IOStdReq: io_Command 28, io_Flags 30, io_Error 31, io_Actual 32, io_Length 36, io_Data 40, io_Offset 44 */
static int beginio(uint32_t io, uint32_t cmd, uint32_t data, uint32_t len, uint32_t off, uint32_t actual)
{
    wr(io + 28, cmd, 2); wr(io + 30, 1, 1); wr(io + 31, 0, 1);
    wr(io + 32, actual, 4); wr(io + 36, len, 4); wr(io + 40, data, 4); wr(io + 44, off, 4);
    uint32_t r[16]; memcpy(r, R0, sizeof r);
    r[9] = io; r[14] = D;
    call("BeginIO", s_beginio, r, 0, NULL);
    return (int8_t)rd(io + 31, 1);
}

struct sres { int err, status, key, asc; uint32_t actual; };
static struct sres scsi(const uint8_t *cdb, int cl, uint32_t datalen)
{
    for (int i = 0; i < cl; i++) wr(CDB + i, cdb[i], 1);
    memset(mem + DATA, 0xee, datalen + 16);
    memset(mem + SENSE, 0, 32);
    wr(SC + 0, DATA, 4); wr(SC + 4, datalen, 4); wr(SC + 8, 0, 4); wr(SC + 12, CDB, 4);
    wr(SC + 16, cl, 2); wr(SC + 18, 0, 2); wr(SC + 20, 1 | 2, 1); wr(SC + 21, 0, 1);
    wr(SC + 22, SENSE, 4); wr(SC + 26, 20, 2); wr(SC + 28, 0, 2);
    struct sres s;
    s.err = beginio(IO, HD_SCSICMD_, SC, 30, 0, 0);
    s.status = (int)rd(SC + 21, 1);
    s.actual = rd(SC + 8, 4);
    s.key = (int)(rd(SENSE + 2, 1) & 15);
    s.asc = (int)rd(SENSE + 12, 1);
    if (mem[DATA + datalen] != 0xee) { printf("!! wrote past the buffer\n"); fails++; }
    return s;
}
static uint8_t *load_file(const char *p, size_t *n)
{
    FILE *f = fopen(p, "rb"); if (!f) { printf("!! %s\n", p); exit(2); }
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*n); if (fread(b, 1, *n, f) != *n) exit(2); fclose(f); return b;
}

static int read10_all(const uint8_t *iso, uint32_t nsec, uint32_t step)
{
    for (uint32_t l = 0; l < nsec; l += step) {
        uint32_t k = nsec - l < step ? nsec - l : step;
        uint8_t c[10] = { 0x28, 0, l >> 24, l >> 16, l >> 8, l, 0, k >> 8, k, 0 };
        struct sres s = scsi(c, 10, k * 2048);
        if (s.err || s.status || s.actual != k * 2048 || memcmp(mem + DATA, iso + (size_t)l * 2048, k * 2048)) {
            printf("    READ(10) %u+%u: err %d status %d key %d asc %02x actual %u\n", l, k, s.err, s.status, s.key, s.asc, s.actual);
            return 0;
        }
    }
    return 1;
}
static void tur_clear(void) { uint8_t c[6] = { 0 }; scsi(c, 6, 0); }

/* ---- v1.68: music ---- */
static int16_t snd[2u << 20][2];
static int32_t s_gain;
static uint32_t listen(uint32_t rate, uint32_t frames)   /* core 3 and core 2 in turn; returns the frames with music on */
{
    uint32_t n = 0, on = 0;
    while (n < frames) {
        uint32_t k = frames - n < 110 ? frames - n : 110;
        bm_cdda_service();
        if (bm_cdda_begin(rate, 0x10000, &s_gain)) {
            for (uint32_t i = 0; i < k; i++) { int32_t l, r; bm_cdda_next(&l, &r); snd[n + i][0] = (int16_t)l; snd[n + i][1] = (int16_t)r; }
            on += k;
        } else memset(snd[n], 0, k * 4);
        n += k; clk += (uint64_t)k * 1000000 / rate;
    }
    bm_cdda_service(); sync_cd();
    return on;
}
static int same(const uint8_t *pcm, uint32_t at, uint32_t frames)      /* two frames late: the curve's */
{
    for (uint32_t i = 0; i < frames; i++) for (int c = 0; c < 2; c++) {
        int16_t want = pcm ? (int16_t)(pcm[4 * i + 2 * c] | pcm[4 * i + 2 * c + 1] << 8) : 0;
        if (snd[at + 2 + i][c] != want) { printf("    frame %u/%d: %d, not %d\n", at + i, c, snd[at + 2 + i][c], want); return 0; }
    }
    return 1;
}
struct sq { int st, track; uint32_t abs, rel; };
static struct sq subq(int msf_)
{
    uint8_t c[10] = { 0x42, (uint8_t)(msf_ ? 2 : 0), 0x40, 1, 0, 0, 0, 0, 16, 0 };
    struct sres s = scsi(c, 10, 16);
    struct sq q = { s.err ? -1 : (int)mem[DATA + 1], (int)mem[DATA + 6], rd(DATA + 8, 4), rd(DATA + 12, 4) };
    return q;
}
static struct sres play10(uint32_t l, uint32_t n) { uint8_t c[10] = { 0x45, 0, l >> 24, l >> 16, l >> 8, l, 0, n >> 8, n, 0 }; return scsi(c, 10, 0); }

static void music(const char *dir, uint32_t nsec)
{
    char p[300]; size_t z;
    struct sres s;
    snprintf(p, sizeof p, "%s/Music/music.bin", dir);
    uint8_t *bin = load_file(p, &z), *a2 = bin + (size_t)nsec * 2352, *a3 = a2 + 300 * 2352;
    snprintf(p, sizeof p, "%s/Mixed/audio.bin", dir);
    uint8_t *au = load_file(p, &z);

    disc("amiga/iso/Music/music.cue"); tur_clear();
    uint32_t t2 = nsec, t3 = nsec + 300 + 75, end = t3 + 200;
    check(hcd.ntracks == 3 && hcd.start[1] == t2 && hcd.start[2] == t3 && hcd.blocks == end, "music.cue: drei Spuren, eine mit PREGAP");
    check(listen(44100, 2000) == 0 && subq(0).st == 0x15, "still: am Ton wird nichts geaendert");
    { uint8_t c[10] = { 0x4b, 0, 0, 0, 0, 0, 0, 0, 0, 0 }; s = scsi(c, 10, 0); check(s.err == 45 && s.key == 5 && s.asc == 0x2c, "PAUSE ohne Musik: 5/2C"); }

    s = play10(t2, 300);
    check(!s.err && subq(0).st == 0x11, "PLAY AUDIO(10): spielt");
    listen(44100, 588 * 100);
    check(same(a2, 0, 588 * 100 - 2) && s_gain == 0xC000, "100 Sektoren: jedes Sample wie im Image");
    { struct sq q = subq(0); check(q.st == 0x11 && q.track == 2 && q.abs == t2 + 100 && q.rel == 100, "Position: Spur 2, 100 Sektoren weiter"); }
    { struct sq q = subq(1); uint32_t l = t2 + 100 + 150; check(q.abs == (l / 4500 << 16 | l / 75 % 60 << 8 | l % 75) && q.rel == (1 << 8 | 25), "Position in Minute/Sekunde/Frame"); }
    { uint8_t c[10] = { 0x4b, 0, 0, 0, 0, 0, 0, 0, 0, 0 }; s = scsi(c, 10, 0); check(!s.err && subq(0).st == 0x12, "PAUSE"); }
    listen(44100, 4000);
    check(snd[3999][0] == 0 && snd[3999][1] == 0 && listen(44100, 500) == 0 && subq(0).abs == t2 + 100, "... still, und bleibt stehen");
    { uint8_t c[10] = { 0x4b, 0, 0, 0, 0, 0, 0, 0, 1, 0 }; s = scsi(c, 10, 0); check(!s.err && subq(0).st == 0x11, "RESUME"); }
    listen(44100, 588 * 205);
    check(subq(0).st == 0x13 && subq(0).st == 0x15, "am Ende: einmal 13 (fertig), dann 15");

    /* the PREGAP between the tracks is silence, then track 3; the end is the disc's */
    s = play10(t2 + 290, 0xffff);
    listen(44100, 588 * 285 + 2);
    check(!s.err && same(a2 + 290 * 2352, 0, 588 * 10) && same(NULL, 588 * 10, 588 * 75) && same(a3, 588 * 85, 588 * 200), "ueber die Spurgrenze: PREGAP still, Spur 3 ganz");
    listen(44100, 3000);
    check(subq(0).st == 0x13 && snd[2999][0] == 0, "... und Schluss am Ende der CD");

    { uint32_t m0 = t3 + 150, m1 = t3 + 50 + 150; uint8_t c[10] = { 0x47, 0, 0, m0 / 4500, m0 / 75 % 60, m0 % 75, m1 / 4500, m1 / 75 % 60, m1 % 75, 0 };
      s = scsi(c, 10, 0); listen(44100, 588 * 50 + 200);
      check(!s.err && same(a3, 0, 588 * 50) && subq(0).st == 0x13, "PLAY AUDIO MSF"); }
    { uint8_t c[10] = { 0x48, 0, 0, 0, 2, 1, 0, 2, 1, 0 }; s = scsi(c, 10, 0); listen(44100, 588 * 20);
      struct sq q = subq(0); check(!s.err && same(a2, 0, 588 * 20 - 2) && q.track == 2 && q.rel == 20, "PLAY TRACK INDEX"); }
    { uint8_t c[12] = { 0xa5, 0, t3 >> 24, t3 >> 16, t3 >> 8, t3, 0, 0, 0, 30, 0, 0 }; s = scsi(c, 12, 0); listen(44100, 588 * 31);
      check(!s.err && same(a3, 0, 588 * 30) && subq(0).st == 0x13, "PLAY AUDIO(12), mitten im Spielen neu gestartet"); }
    s = play10(5, 10); check(s.err == 45 && s.key == 5 && s.asc == 0x64, "PLAY auf der Datenspur: 5/64");
    s = play10(end, 1); check(s.err == 45 && s.key == 5 && s.asc == 0x21, "PLAY hinter dem Ende: 5/21");

    /* one head: reading ends the music; so do STOP, START STOP and the menu */
    play10(t2, 300); listen(44100, 588);
    { uint8_t c[10] = { 0x28, 0, 0, 0, 0, 16, 0, 0, 1, 0 }; s = scsi(c, 10, 2048); check(!s.err && subq(0).st == 0x15, "READ beendet die Musik"); }
    play10(t2, 300); { uint8_t c[10] = { 0x4e }; s = scsi(c, 10, 0); check(!s.err && subq(0).st == 0x15, "STOP PLAY"); }
    play10(t2, 300); { uint8_t c[6] = { 0x1b, 0, 0, 0, 0, 0 }; s = scsi(c, 6, 0); check(!s.err && subq(0).st == 0x15, "START STOP UNIT: Stopp"); }
    play10(t2, 300); { uint8_t c[6] = { 0 }; s = scsi(c, 6, 0); check(!s.err && subq(0).st == 0x11, "TEST UNIT READY stoert nicht"); }
    listen(44100, 588 * 3);
    { bm_cd_attach(&hcd); uint32_t on = listen(44100, 2000); check(on < 500 && hcd.play_state == 0x15 && listen(44100, 500) == 0, "Amiga-Reset: Musik aus"); }

    /* the volume of mode page 0E, left and right swapped */
    { uint8_t c[6] = { 0x15, 0x10, 0, 0, 20, 0 };
      for (int i = 0; i < 6; i++) wr(CDB + i, c[i], 1);
      uint8_t pg_[20] = { 0, 0, 0, 0, 0x0e, 14, 4, 0, 0, 0, 0, 75, 2, 255, 1, 128, 0, 0, 0, 0 };
      memcpy(mem + DATA, pg_, 20);
      wr(SC + 0, DATA, 4); wr(SC + 4, 20, 4); wr(SC + 12, CDB, 4); wr(SC + 16, 6, 2); wr(SC + 20, 2, 1); wr(SC + 21, 0, 1);
      check(beginio(IO, HD_SCSICMD_, SC, 30, 0, 0) == 0, "MODE SELECT Seite 0E");
      play10(t2, 300); listen(44100, 1000);
      int ok = 1; for (int i = 0; i < 900; i++) { int16_t l = (int16_t)(a2[4 * i] | a2[4 * i + 1] << 8), r = (int16_t)(a2[4 * i + 2] | a2[4 * i + 3] << 8);
          if (snd[i + 2][0] != r || snd[i + 2][1] != l * 128 / 255) ok = 0; }
      check(ok, "... links/rechts getauscht, rechts halb so laut");
      uint8_t q[6] = { 0x1a, 8, 0x0e, 0, 255, 0 }; s = scsi(q, 6, 255);
      check(!s.err && mem[DATA + 12] == 2 && mem[DATA + 13] == 255 && mem[DATA + 14] == 1 && mem[DATA + 15] == 128, "MODE SENSE sagt es zurueck");
      bm_cd_play(BMHD_CD_VOLUME, 0x01ff02ff, 0); }

    /* other rates: the length holds, and the volume of the menu */
    static const uint32_t rates[] = { 27928, 32000, 48000, 96000, 192000 };
    for (int i = 0; i < 5; i++) { play10(t2, 300); listen(rates[i], rates[i] * 3); uint32_t a = subq(0).abs - t2;
        char t[60]; snprintf(t, sizeof t, "%u Hz: nach 3 s bei Sektor %u", rates[i], a); check(a >= 224 && a <= 226, t); }
    bm_cdda_volume(0); play10(t2, 75); { uint32_t on = listen(48000, 24000); check(on == 24000 && s_gain == 0 && subq(0).abs - t2 >= 37, "Menue 0 %: stumm, die CD laeuft weiter"); }
    bm_cdda_volume(100);

    /* no sound output at all: it still comes to its end */
    play10(t2, 75); clk += 300000;
    for (int i = 0; i < 600; i++) { clk += 1000; bm_cdda_service(); } sync_cd();
    check(subq(0).st == 0x11, "ohne Tonausgabe: laeuft nach der Uhr");
    for (int i = 0; i < 400; i++) { clk += 1000; bm_cdda_service(); } sync_cd();
    check(subq(0).st == 0x13, "... und wird fertig");

    { uint8_t c[12] = { 0xbe, 1 << 2, t2 >> 24, t2 >> 16, t2 >> 8, t2, 0, 0, 40, 0x10, 0, 0 }; s = scsi(c, 12, 40 * 2352);
      check(!s.err && s.actual == 40 * 2352 && !memcmp(mem + DATA, a2, 40 * 2352), "READ CD: Audiospur als Daten (40 Sektoren)"); }
    { uint8_t c[12] = { 0xbe, 1 << 2, 0, 0, 0, 16, 0, 0, 1, 0x10, 0, 0 }; s = scsi(c, 12, 2352); check(s.err == 45 && s.asc == 0x64, "READ CD Audio auf der Datenspur: 5/64"); }

    /* two files: the audio file begins with the track's INDEX 00 */
    disc("amiga/iso/Mixed/mixed.cue"); tur_clear();
    s = play10(nsec, 600); listen(44100, 588 * 601);
    check(!s.err && same(au, 0, 588 * 600) && subq(0).st == 0x13, "mixed.cue: aus der Luecke (INDEX 00) bis zum Ende");
    play10(nsec + 150, 100); listen(44100, 588 * 2); disc("");
    check(hcd.play_state == 0x15 && listen(44100, 588) < 588, "CD im Menue herausgenommen: Musik aus");
    free(bin); free(au);
}

int main(int argc, char **argv)
{
    if (argc < 5) { fprintf(stderr, "cd_bench card.img bmhd.bin bmhd.sym test.iso\n"); return 2; }
    sd_img = fopen(argv[1], "r+b");
    if (!sd_img || bm_fat_mount(1)) { puts("mount failed"); return 2; }
    size_t isz; uint8_t *iso = load_file(argv[4], &isz);
    uint32_t nsec = (uint32_t)(isz / 2048);

    mem = calloc(1, MEMSZ);
    FILE *f = fopen(argv[2], "rb"); size_t n = fread(mem + LOADAT, 1, 1 << 20, f); fclose(f);
    printf("bmhd.device %zu bytes, disc %u sectors\n", n, nsec);
    wr(sym(argv[3], "bmhd_page"), PAGE, 4);
    s_open = sym(argv[3], "open_stub"); s_beginio = sym(argv[3], "beginio_stub"); s_vbl = sym(argv[3], "cd_vbl_stub");
    uint32_t s_init = sym(argv[3], "dev_init");
    wr(4, EXEC, 4);
    for (int lvo = 6; lvo < 1024; lvo += 6) wr(EXEC - lvo, 0x4afc, 2), wr(EXEC - lvo + 2, 0x4e75, 2);
    wr(STOPPC, 0x4afc, 2);
    wr(PAGE + 0, BMHD_MAGIC, 4); wr(PAGE + 4, BMHD_VERSION, 4); wr(PAGE + 8, 0, 4); wr(PAGE + 12, BMHD_BUF, 4);

    /* the .uae's disc, before the Amiga starts */
    bm_cd_boot("cpu_model=68040\ncdimage0=C:\\Amiga\\CDs\\test.iso,image\n");
    bm_cd_attach(&hcd);
    sync_cd();
    check(hcd.present && hcd.blocks == nsec && hcd.ntracks == 1 && hcd.ctl[0] == 4, "cdimage0 (WinUAE-Pfad) -> amiga/iso/test.iso");

    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68040);
    m68k_set_illg_instr_callback(illg);
    m68k_pulse_reset();

    D = alloc(8192); IO = alloc(64); IO2 = alloc(64); SC = alloc(64); CDB = alloc(32); SENSE = alloc(64);
    DATA = alloc(1u << 20);
    { uint32_t a[2] = { D, 0 }; uint32_t r[16]; memcpy(r, R0, sizeof r); check(call("dev_init", s_init, r, 2, a) == D, "dev_init"); }
    {
        uint32_t r[16]; memcpy(r, R0, sizeof r);
        r[9] = IO; r[0] = 4; r[1] = 0; r[14] = D;
        check(call("Open", s_open, r, 0, NULL) == 0 && rd(IO + 31, 1) == 0, "OpenDevice bmhd.device Einheit 4");
        r[9] = IO2;
        call("Open", s_open, r, 0, NULL);
        r[9] = IO; r[0] = 3;
        uint32_t io3 = alloc(64); r[9] = io3;
        check(call("Open", s_open, r, 0, NULL) != 0, "Einheit 3 ohne Festplatte: geht nicht auf");
    }

    struct sres s;
    { uint8_t c[6] = { 0x12, 0, 0, 0, 36, 0 }; s = scsi(c, 6, 96);
      check(!s.err && s.actual == 36 && mem[DATA] == 5 && mem[DATA + 1] == 0x80 && !memcmp(mem + DATA + 8, "PI4000  CD-ROM", 14), "INQUIRY: CD-ROM, wechselbar"); }
    { uint8_t c[6] = { 0 }; s = scsi(c, 6, 0); check(!s.err && !s.status, "TEST UNIT READY: bereit"); }
    { uint8_t c[10] = { 0x25 }; s = scsi(c, 10, 8);
      check(!s.err && rd(DATA, 4) == nsec - 1 && rd(DATA + 4, 4) == 2048, "READ CAPACITY"); }
    check(read10_all(iso, nsec, 40), "READ(10) ganze Scheibe = test.iso (40er)");
    check(read10_all(iso, nsec, 7), "READ(10) ganze Scheibe = test.iso (7er)");
    { uint8_t c[6] = { 0x08, 0, 0, 5, 3, 0 }; s = scsi(c, 6, 3 * 2048);
      check(!s.err && !memcmp(mem + DATA, iso + 5 * 2048, 3 * 2048), "READ(6)"); }
    { uint8_t c[12] = { 0xbe, 0, 0, 0, 0, 16, 0, 0, 2, 0x10, 0, 0 }; s = scsi(c, 12, 2 * 2048);
      check(!s.err && !memcmp(mem + DATA, iso + 16 * 2048, 2 * 2048), "READ CD (Nutzdaten)"); }
    { uint8_t c[10] = { 0x28, 0, 0, 0, 0, 0, 0, 0, 4, 0 }; s = scsi(c, 10, 2 * 2048 + 100);
      check(!s.err && s.actual == 2 * 2048, "READ(10) mit zu kleinem Puffer: nur was passt"); }
    { uint32_t l = nsec - 1; uint8_t c[10] = { 0x28, 0, l >> 24, l >> 16, l >> 8, l, 0, 0, 2, 0 }; s = scsi(c, 10, 4096);
      check(s.err == 45 && s.status == 2 && s.key == 5 && s.asc == 0x21, "READ hinter dem Ende: 5/21"); }
    { uint8_t c[10] = { 0x43, 0, 0, 0, 0, 0, 1, 0, 100, 0 }; s = scsi(c, 10, 100);
      check(!s.err && s.actual == 20 && rd(DATA, 2) == 18 && mem[DATA + 2] == 1 && mem[DATA + 3] == 1 &&
            mem[DATA + 5] == 0x14 && mem[DATA + 6] == 1 && rd(DATA + 8, 4) == 0 &&
            mem[DATA + 14] == 0xaa && rd(DATA + 16, 4) == nsec, "READ TOC (LBA)"); }
    { uint8_t c[10] = { 0x43, 2, 0, 0, 0, 0, 0, 0, 100, 0 }; s = scsi(c, 10, 100);
      uint32_t lo = nsec + 150;
      check(!s.err && mem[DATA + 9] == 0 && mem[DATA + 10] == 2 && mem[DATA + 11] == 0 &&
            mem[DATA + 17] == lo / 4500 && mem[DATA + 18] == lo / 75 % 60 && mem[DATA + 19] == lo % 75, "READ TOC (MSF)"); }
    { uint8_t c[10] = { 0x43, 0, 1, 0, 0, 0, 0, 0, 12, 0 }; s = scsi(c, 10, 12);
      check(!s.err && s.actual == 12 && mem[DATA + 6] == 1, "READ TOC Sitzungen"); }
    { uint8_t c[6] = { 0x1a, 0, 0x3f, 0, 255, 0 }; s = scsi(c, 6, 255);
      check(!s.err && mem[DATA + 3] == 8 && rd(DATA + 8, 4) == 2048 && mem[DATA + 12] == 0x01 && mem[DATA + 20] == 0x0e &&
            mem[DATA + 36] == 0x2a && s.actual == (uint32_t)mem[DATA] + 1, "MODE SENSE(6) alle Seiten"); }
    { uint8_t c[10] = { 0x5a, 8, 0x2a, 0, 0, 0, 0, 0, 255, 0 }; s = scsi(c, 10, 255);
      check(!s.err && mem[DATA + 7] == 0 && mem[DATA + 8] == 0x2a, "MODE SENSE(10) Seite 2A ohne Blockbeschreibung"); }
    { uint8_t c[10] = { 0x2a }; s = scsi(c, 10, 0); check(s.err == 45 && s.key == 5 && s.asc == 0x20, "WRITE(10): nicht unterstuetzt"); }
    { uint8_t c[6] = { 0x03, 0, 0, 0, 18, 0 }; s = scsi(c, 6, 18);
      check(!s.err && mem[DATA] == 0x70 && (mem[DATA + 2] & 15) == 5 && mem[DATA + 12] == 0x20, "REQUEST SENSE"); }

    /* trackdisk: any byte offset and length */
    check(beginio(IO, 2, DATA, 100001, 3000, 0) == 0 && rd(IO + 32, 4) == 100001 && !memcmp(mem + DATA, iso + 3000, 100001), "CMD_READ bei Byte 3000, 100001 Bytes");
    check(beginio(IO, 2, DATA, 2048 * 33, 2048 * 17, 0) == 0 && !memcmp(mem + DATA, iso + 2048 * 17, 2048 * 33), "CMD_READ ganze Sektoren");
    check(beginio(IO, 24, DATA, 4096, 2048, 0) == 0 && !memcmp(mem + DATA, iso + 2048, 4096), "TD_READ64");
    check(beginio(IO, 3, DATA, 2048, 0, 0) == 28, "CMD_WRITE: schreibgeschuetzt");
    check(beginio(IO, 2, DATA, 4096, nsec * 2048 - 2048, 0) != 0, "CMD_READ hinter dem Ende");
    { uint32_t g = DATA; check(beginio(IO, 22, g, 32, 0, 0) == 0 && rd(g, 4) == 2048 && rd(g + 4, 4) == nsec &&
                               rd(g + 28, 1) == 5 && rd(g + 29, 1) == 1, "TD_GETGEOMETRY: 2048, CD-ROM, wechselbar"); }
    check(beginio(IO, 15, 0, 0, 0, 0) == 0 && rd(IO + 32, 4) == 1, "TD_PROTSTATUS: geschuetzt");
    check(beginio(IO, 14, 0, 0, 0, 0) == 0 && rd(IO + 32, 4) == 0, "TD_CHANGESTATE: Scheibe drin");
    uint32_t cn0 = (beginio(IO, 13, 0, 0, 0, 0), rd(IO + 32, 4));

    /* a change interrupt, then the disc changes in the menu */
    uint32_t rep0 = n_reply;
    beginio(IO2, 20, 0xabc000, 0, 0, 0);
    check(n_intsrv == 1 && n_reply == rep0 && !(rd(IO2 + 30, 1) & 1), "TD_ADDCHANGEINT: behalten, VBlank-Server an");
    { uint32_t r[16]; memcpy(r, R0, sizeof r); r[9] = D; call("vbl", s_vbl, r, 0, NULL); }
    check(n_cause == 0, "VBlank ohne Wechsel: keine Meldung");
    disc("amiga/iso/Raw/raw.cue");
    { uint32_t r[16]; memcpy(r, R0, sizeof r); r[9] = D; call("vbl", s_vbl, r, 0, NULL); call("vbl", s_vbl, r, 0, NULL); }
    check(n_cause == 1 && last_cause == 0xabc000, "Wechsel: Cause() einmal");
    check(beginio(IO, 13, 0, 0, 0, 0) == 0 && rd(IO + 32, 4) == cn0 + 1, "TD_CHANGENUM +1");
    { uint8_t c[6] = { 0 }; s = scsi(c, 6, 0);
      check(s.err == 45 && s.key == 6 && s.asc == 0x28 && rd(SC + 28, 2) == 18, "TUR nach Wechsel: UNIT ATTENTION, Autosense"); }
    { uint8_t c[6] = { 0 }; s = scsi(c, 6, 0); check(!s.err, "TUR danach: bereit"); }
    check(hcd.blocks == nsec && read10_all(iso, nsec, 16), "raw.cue (MODE1/2352) = test.iso");
    check(beginio(IO, 2, DATA, 50000, 12345, 0) == 0 && !memcmp(mem + DATA, iso + 12345, 50000), "raw.cue: CMD_READ krumm");

    disc("amiga/iso/xa.bin"); tur_clear();
    check(hcd.present && read10_all(iso, nsec, 13), "xa.bin (MODE2/2352, ohne .cue) = test.iso");
    disc("amiga/iso/plain.bin"); tur_clear();
    check(hcd.present && read10_all(iso, nsec, 16), "plain.bin (2048) = test.iso");

    disc("amiga/iso/Mixed/mixed.cue"); tur_clear();
    check(hcd.present && hcd.ntracks == 2 && hcd.start[1] == nsec + 150 && hcd.blocks == nsec + 600 && hcd.ctl[1] == 0,
          "mixed.cue: Daten + Audio, zwei Dateien, INDEX 01 bei 2 s");
    check(read10_all(iso, nsec, 16), "mixed.cue Spur 1 = test.iso");
    { uint8_t c[10] = { 0x43, 0, 0, 0, 0, 0, 0, 0, 100, 0 }; s = scsi(c, 10, 100);
      check(!s.err && mem[DATA + 3] == 2 && mem[DATA + 13] == 0x10 && mem[DATA + 14] == 2 && rd(DATA + 16, 4) == nsec + 150 &&
            mem[DATA + 22] == 0xaa && rd(DATA + 24, 4) == nsec + 600, "mixed.cue TOC: Spur 2 Audio"); }
    { uint8_t c[10] = { 0x43, 0, 0, 0, 0, 0, 2, 0, 100, 0 }; s = scsi(c, 10, 100);
      check(!s.err && mem[DATA + 6] == 2 && rd(DATA, 2) == 18, "READ TOC ab Spur 2"); }
    { uint32_t l = nsec + 200; uint8_t c[10] = { 0x28, 0, l >> 24, l >> 16, l >> 8, l, 0, 0, 1, 0 }; s = scsi(c, 10, 2048);
      check(s.err == 45 && s.key == 5 && s.asc == 0x64, "READ auf Audiospur: 5/64"); }

    /* out */
    disc("");
    { uint8_t c[6] = { 0 }; s = scsi(c, 6, 0); check(s.key == 6, "leer: erst UNIT ATTENTION"); s = scsi(c, 6, 0);
      check(s.err == 45 && s.key == 2 && s.asc == 0x3a, "leer: TUR -> 2/3A (keine Scheibe)"); }
    { uint8_t c[10] = { 0x25 }; s = scsi(c, 10, 8); check(s.key == 2 && s.asc == 0x3a, "leer: READ CAPACITY -> 2/3A"); }
    check(beginio(IO, 2, DATA, 2048, 0, 0) == 29, "leer: CMD_READ -> TDERR_DiskChanged");
    check(beginio(IO, 14, 0, 0, 0, 0) == 0 && rd(IO + 32, 4) == 1, "leer: TD_CHANGESTATE 1");
    disc("amiga/iso/gibtsnicht.iso"); tur_clear();
    check(!hcd.present, "fehlende Datei: Laufwerk leer");
    disc("amiga/iso/Raw/raw.bin"); tur_clear();
    check(hcd.present && read10_all(iso, nsec, 16), "raw.bin ohne .cue = test.iso");
    check(bm_cd_in_use("amiga/iso/raw/RAW.BIN") && !bm_cd_in_use("amiga/iso/test.iso"), "in Benutzung: raw.bin, test.iso nicht");
    disc("amiga/iso/Mixed/mixed.cue");
    check(bm_cd_in_use("amiga/iso/Mixed/audio.bin") && bm_cd_in_use("amiga/iso/Mixed/data.bin"), "mixed.cue: beide .bin in Benutzung");

    if (argc > 5) music(argv[5], nsec);
    disc("amiga/iso/Mixed/mixed.cue");

    uint32_t c1 = n_cause;
    beginio(IO2, 21, 0, 0, 0, 0);
    disc("amiga/iso/test.iso");
    { uint32_t r[16]; memcpy(r, R0, sizeof r); r[9] = D; call("vbl", s_vbl, r, 0, NULL); }
    printf("    Cause %u -> %u\n", c1, n_cause);
    check(n_cause == c1 && rd(IO2 + 31, 1) == 0, "TD_REMCHANGEINT: keine Meldung mehr");

    /* v1.47: CD0 automatic - the driver mounts CD0 with its own ODFileSystem */
    for (int lvo = 6; lvo < 1024; lvo += 6) wr(EXPB - lvo, 0x4afc, 2), wr(EXPB - lvo + 2, 0x4e75, 2);
    {   uint32_t a[2] = { alloc(8192), 0 }, r[16]; memcpy(r, R0, sizeof r);
        wr(PAGE + offsetof(struct bmhd_shared, reserved), 0, 4);
        n_openlib = n_boot = 0;
        call("dev_init", s_init, r, 2, a);
        check(n_openlib == 0 && n_boot == 0, "CD0 automatisch aus, keine Laufwerke: nichts angemeldet (wie bisher)"); }
    {   uint32_t a[2] = { alloc(8192), 0 }, r[16]; memcpy(r, R0, sizeof r);
        wr(PAGE + offsetof(struct bmhd_shared, reserved), BMHD_OPT_CD0, 4);
        n_openlib = n_boot = 0;
        call("dev_init", s_init, r, 2, a);
        uint32_t nm = rd(mk_pp, 4), seg = rd(boot_dn + 32, 4) << 2;
        char name[8] = { 0 }; for (int i = 0; i < 4; i++) name[i] = (char)rd(nm + i, 1);
        check(n_boot == 1 && !strcmp(name, "CD0") && (int32_t)boot_pri == -128 && boot_cd == 0,
              "CD0 automatisch an: CD0 angemeldet, nie Boot-Laufwerk");
        check(rd(mk_pp + 8, 4) == BMHD_CD_UNIT && rd(mk_pp + 16 + 4, 4) == 512 && rd(mk_pp + 16 + 64, 4) == 0x43443031,
              "... Einheit 4, 2048-Byte-Bloecke, Dateisystem CD01");
        size_t osz; uint8_t *odfs = load_file(ODFS_FILE, &osz);
        /* the code hunk: after the hunk header (4 + 4 + 4 + 4 + 4 + 4*1) and the HUNK_CODE type and length */
        check(seg && rd(seg, 4) == 0 && rd(boot_dn + 36, 4) == 0xffffffffu && rd(boot_dn + 20, 4) == 16384 &&
              !memcmp(mem + seg + 4, odfs + 32, 64), "... ODFileSystem aus dem Treiber geladen (Seglist, Stack, GlobVec)");
        free(odfs); }

    printf("%s: %u ok, %u Fehler\n", fails ? "FAIL" : "PASS", oks, fails);
    return fails ? 1 : 0;
}
