/* hd_bench.c — Pi4000 v1.51: SCSI commands (HD_SCSICMD) on the hard disks,
 * and the log lines for an RDB's partitions (issue #23).
 * The real bmhd.device (68k, on Musashi); the kernel side is a disk in RAM.
 * Run: ./run.sh
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "m68k.h"
#include "bm_hd.h"


#define MEMSZ   (32u << 20)
#define EXEC    0x10000u
#define STOPPC  0x7000u
#define LOADAT  0x100000u
#define PAGE    0x200000u
#define HEAP    0x600000u
#define HD_SCSICMD_ 28

static uint8_t *mem;
static char logbuf[1 << 16]; static size_t nlog;
static uint32_t heap = HEAP, fails, oks, n_cause, last_cause, n_intsrv, n_reply;
#define EXPB    0x12000u                       /* v1.47: expansion.library, for CD0 automatic */
static uint32_t n_openlib, n_boot, boot_dn, boot_pri, boot_cd, mk_pp;
static int done;

static uint32_t rd(uint32_t a, int n) { uint32_t v = 0; for (int i = 0; i < n; i++) v = v << 8 | (a + i < MEMSZ ? mem[a + i] : 0); return v; }
static void service(void);
static void cpu_kernel(uint32_t r);
static void net_kernel(void);
static void wr(uint32_t a, uint32_t v, int n)
{
    if (a == 0xdeadbeef && n == 1) { putchar((int)v); if (nlog < sizeof logbuf - 1) logbuf[nlog++] = (char)v; return; }
    uint32_t v0 = v;
    for (int i = n - 1; i >= 0; i--, v >>= 8) if (a + i < MEMSZ) mem[a + i] = (uint8_t)v;
    if (a >= MEMSZ) { printf("!! write %08x outside RAM\n", a); fails++; }
    if (a == PAGE + 0x10 && n == 4 && v0 == BMHD_REQ) service();
    if (a == PAGE + offsetof(struct bmhd_shared, cpu_req) && n == 4 && v0) cpu_kernel(v0);
    if (a == PAGE + offsetof(struct bmhd_shared, net_req) && n == 4 && v0) net_kernel();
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

/* ---- the kernel side: the disk in RAM ------------------------------------ */
#define NBLK 20480u                             /* 10 MB */
static uint8_t *disk;
static uint8_t *disks[BMHD_UNIT_NOS];          /* by unit number; 0 is disk */
static struct { char name[32]; uint32_t unit; } nodes[64]; static int n_nodes;   /* MakeDosNode */
static void service(void)
{
    uint32_t seq = rd(PAGE + 0x14, 4), cmd = rd(PAGE + 0x18, 4), un = rd(PAGE + 0x1c, 4);
    uint32_t lba = rd(PAGE + 0x20, 4), n = rd(PAGE + 0x24, 4);
    int32_t res = -9;
    uint8_t *disk = un < BMHD_UNIT_NOS ? disks[un] : NULL;
    if (disk && (cmd == BMHD_READ || cmd == BMHD_WRITE) && lba <= NBLK && n <= NBLK - lba && n * 512 <= BMHD_BUF) {
        if (cmd == BMHD_READ) memcpy(mem + PAGE + 0x200, disk + (size_t)lba * 512, (size_t)n * 512);
        else memcpy(disk + (size_t)lba * 512, mem + PAGE + 0x200, (size_t)n * 512);
        res = (int32_t)n;
    } else printf("!! kernel: request %x unit %u lba %u n %u\n", cmd, un, lba, n);
    wr(PAGE + 0x28, (uint32_t)res, 4);
    wr(PAGE + 0x2c, seq, 4);
    for (int i = 3; i >= 0; i--) mem[PAGE + 0x10 + (3 - i)] = (uint8_t)((res < 0 ? BMHD_ERROR : BMHD_DONE) >> (i * 8));
}
/* v1.52: what bm_hd.c does with C:CPUSpeed's wish (tested there itself: hd_test cpu) */
static int k_speed, k_saved = -1, k_ncpu;
static void cpu_kernel(uint32_t r)
{
    k_ncpu++;
    if (r == BMHD_CPU_RESTORE) { if (k_saved >= 0) k_speed = k_saved; k_saved = -1; }
    else if (r - 1 < 10) { if (k_saved < 0) k_saved = k_speed; k_speed = (int)r - 1; }
    uint32_t o = PAGE + offsetof(struct bmhd_shared, cpu_cur), c = (uint32_t)k_speed | (k_saved >= 0 ? BMHD_CPU_SAVED : 0);
    for (int i = 0; i < 4; i++) mem[o + i] = (uint8_t)(c >> (24 - 8 * i));
    o = PAGE + offsetof(struct bmhd_shared, cpu_req);
    for (int i = 0; i < 4; i++) mem[o + i] = 0;
}
/* v1.54: the kernel's answer for C:WaitNet (tested there itself: hd_test cpu) */
static uint32_t k_net_state, k_net_ip; static int k_nnet;
static void net_kernel(void)
{
    k_nnet++;
    uint32_t o = PAGE + offsetof(struct bmhd_shared, net_state);
    for (int i = 0; i < 4; i++) mem[o + i] = (uint8_t)(k_net_state >> (24 - 8 * i));
    o = PAGE + offsetof(struct bmhd_shared, net_ip);
    for (int i = 0; i < 4; i++) mem[o + i] = (uint8_t)(k_net_ip >> (24 - 8 * i));
    o = PAGE + offsetof(struct bmhd_shared, net_req);
    for (int i = 0; i < 4; i++) mem[o + i] = 0;
}
static void put32be(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static uint32_t sum_fix(uint8_t *blk, uint32_t longs)    /* RDB checksum in long 2 */
{
    put32be(blk + 8, 0);
    uint32_t s = 0; for (uint32_t i = 0; i < longs; i++) s += (uint32_t)blk[4*i] << 24 | blk[4*i+1] << 16 | blk[4*i+2] << 8 | blk[4*i+3];
    put32be(blk + 8, (uint32_t)-s); return s;
}
/* an RDB like AmigaVision's: PDS\3 partitions; the second one claims more than the file has */
static void make_rdb(void)
{
    uint8_t *r = disk;
    memset(r, 0, 512);
    memcpy(r, "RDSK", 4); put32be(r + 4, 64); put32be(r + 16, 7); put32be(r + 20, 0);
    put32be(r + 24, 0xffffffffu); put32be(r + 28, 1); put32be(r + 32, 0xffffffffu);
    put32be(r + 64, NBLK / 32); put32be(r + 68, 32); put32be(r + 72, 1);
    sum_fix(r, 64);
    for (int k = 0; k < 2; k++) {
        uint8_t *p = disk + (1 + k) * 512;
        memset(p, 0, 512);
        memcpy(p, "PART", 4); put32be(p + 4, 64); put32be(p + 16, k ? 0xffffffffu : 2); put32be(p + 20, k ? 0 : 1);
        const char *nm = k ? "Games" : "DH0";
        p[36] = (uint8_t)strlen(nm); memcpy(p + 37, nm, strlen(nm));
        uint32_t *e = NULL; (void)e;
        uint32_t env[20] = { 16, 128, 0, 1, 1, 32, 2, 0, 0, k ? 300u : 2u, k ? 700u : 299u, 30, 1, 0x1fe00, 0x7ffffffe,
                             k ? (uint32_t)-128 : 0, 0x50445303u, 0, 0, 0 };
        for (int i = 0; i < 20; i++) put32be(p + 128 + 4 * i, env[i]);
        sum_fix(p, 64);
    }
}

/* the driver's own task (AddTask) and the request BeginIO queued for it (PutMsg) */
static uint32_t task, queued, s_do;
static int n_queued;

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
        case -282: task = R(M68K_REG_A1); S(M68K_REG_D0, task); return 1;  /* AddTask */
        case -366: queued = R(M68K_REG_A1); n_queued++; return 1;        /* PutMsg */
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
            wr(dn + 40, rd(mk_pp, 4), 4); S(M68K_REG_D0, dn);
            if (n_nodes < 64) { snprintf(nodes[n_nodes].name, 32, "%s", (char *)mem + rd(mk_pp, 4)); nodes[n_nodes++].unit = rd(mk_pp + 8, 4); }
            return 1; }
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
    queued = 0;
    call("BeginIO", s_beginio, r, 0, NULL);
    if (queued) {                                       /* the driver's task does it: unit_do(d, io) */
        uint32_t a[2] = { D, queued };
        if (queued != io || rd(io + 30, 1) & 1) { printf("!! BeginIO queued the wrong request, or left IOF_QUICK set\n"); fails++; }
        call("unit_do", s_do, R0, 2, a);
    }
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

static void sense_check(struct sres s, int key, int asc, const char *what)
{
    check(s.err == 45 && s.status == 2 && s.key == key && s.asc == asc, what);
}

/* 16 hard disks (DH0-DH15 of F11): units 0-3 and 6-17, 4 stays the CD drive and
   5 the USB stick. fold = the one that is a folder; the fifth has an RDB with
   the same names as the first */
static int node(const char *name, uint32_t unit)
{
    int n = 0, hit = 0;
    for (int i = 0; i < n_nodes; i++) if (!strcmp(nodes[i].name, name)) { n++; hit = nodes[i].unit == unit; }
    return n == 1 && hit;
}
static int open_unit(uint32_t unit)
{
    uint32_t r[16]; memcpy(r, R0, sizeof r);
    r[9] = IO; r[0] = unit; r[1] = 0; r[14] = D;
    call("Open", s_open, r, 0, NULL);
    return (int8_t)rd(IO + 31, 1);
}
static void many(uint32_t s_init, uint32_t fold)
{
    static const uint32_t no[16] = { 0, 1, 2, 3, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17 };
    char what[96];
    memset(mem + PAGE, 0, sizeof(struct bmhd_shared));
    wr(PAGE + 0, BMHD_MAGIC, 4); wr(PAGE + 4, BMHD_VERSION, 4); wr(PAGE + 8, 16, 4); wr(PAGE + 12, BMHD_BUF, 4);
    for (uint32_t i = 0; i < 16; i++) {
        uint32_t u = PAGE + (i < 4 ? 0x40 + i * (uint32_t)sizeof(struct bmhd_unit)
                                   : (uint32_t)offsetof(struct bmhd_shared, unit_more) + (i - 4) * (uint32_t)sizeof(struct bmhd_unit));
        if (i) {
            if (!disks[no[i]]) disks[no[i]] = malloc((size_t)NBLK * 512);
            if (i == 4) memcpy(disks[no[i]], disk, (size_t)NBLK * 512);
            else for (size_t k = 0; k < (size_t)NBLK * 512; k++) disks[no[i]][k] = (uint8_t)(k * 5 + (k >> 9) + i * 31);
        }
        wr(u + 0, 1, 4); wr(u + 8, i == fold ? 0 : NBLK, 4); wr(u + 12, i ? (uint32_t)-1 : 0, 4); wr(u + 16, 32, 4); wr(u + 20, 1, 4);
        if (i == fold) wr(u + (uint32_t)offsetof(struct bmhd_unit, flags), BMHD_UF_FOLDER, 4);
        snprintf((char *)mem + u + 32, 16, "DH%u", i);
    }
    n_nodes = 0;
    D = alloc(16384);
    { uint32_t a[2] = { D, 0 }; uint32_t r[16]; memcpy(r, R0, sizeof r); check(call("dev_init", s_init, r, 2, a) == D, "16 disks: dev_init"); }
    check(node("DH0", 0) && node("Games", 0) && node("DH0_1", 6) && node("Games_1", 6), "two RDBs with the same names: DH0, DH0_1");
    for (uint32_t i = 1; i < 16; i++) if (i != 4) {
        snprintf(what, sizeof what, "DH%u%s is unit %u", i, i == fold ? " (folder)" : "", no[i]);
        char nm[8]; snprintf(nm, sizeof nm, "DH%u", i);
        check(node(nm, no[i]), what);
    }
    check((rd(PAGE + offsetof(struct bmhd_shared, reserved) + 4, 4) & 0x80ff) == (0x8000 | 18), "18 drives mounted");
    for (uint32_t i = 0; i < 16; i++) {
        if (i == fold) { check(open_unit(no[i]) == 0 && beginio(IO, 2, DATA, 512, 0, 0) != 0, "the folder's unit opens, but reads no blocks"); continue; }
        int ok = open_unit(no[i]) == 0;
        uint8_t *dk = disks[no[i]];
        ok = ok && !beginio(IO, 2, DATA, 65536, 3000 * 512, 0) && !memcmp(mem + DATA, dk + 3000 * 512, 65536);
        uint8_t *was[BMHD_UNIT_NOS]; memset(was, 0, sizeof was);
        for (int k = 0; k < (int)BMHD_UNIT_NOS; k++) if (disks[k]) { was[k] = malloc((size_t)NBLK * 512); memcpy(was[k], disks[k], (size_t)NBLK * 512); }
        for (int k = 0; k < 1024; k++) mem[DATA + k] = (uint8_t)(k * 3 + i + 1);
        ok = ok && !beginio(IO, 3, DATA, 1024, (NBLK - 2) * 512, 0);
        memcpy(was[no[i]] + (size_t)(NBLK - 2) * 512, mem + DATA, 1024);
        for (int k = 0; k < (int)BMHD_UNIT_NOS; k++) if (disks[k]) { ok = ok && !memcmp(was[k], disks[k], (size_t)NBLK * 512); free(was[k]); }
        snprintf(what, sizeof what, "unit %u: reads its own disk, writes to no other", no[i]);
        check(ok, what);
    }
    check(open_unit(5) != 0 && open_unit(18) != 0 && open_unit(99) != 0, "units 5, 18 and 99 are no hard disks");
    size_t before = nlog;
    check(open_unit(4) == 0 && strstr(logbuf + before, "CD0: OpenDevice unit 4") != NULL, "unit 4 is still the CD drive");
    wr(PAGE + 8, 5, 4);
    check(open_unit(6) == 0 && open_unit(7) != 0, "five disks: unit 6 is there, 7 is not");
    wr(PAGE + 8, 16, 4);
}

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "hd_bench bmhd.bin bmhd.sym\n"); return 2; }
    disk = malloc((size_t)NBLK * 512);
    for (size_t i = 0; i < (size_t)NBLK * 512; i++) disk[i] = (uint8_t)(i * 7 + (i >> 9));
    make_rdb();
    disks[0] = disk;
    uint8_t *orig = malloc((size_t)NBLK * 512); memcpy(orig, disk, (size_t)NBLK * 512);

    mem = calloc(1, MEMSZ);
    FILE *f = fopen(argv[1], "rb"); size_t n = fread(mem + LOADAT, 1, 1 << 20, f); fclose(f);
    printf("bmhd.device %zu bytes, disk %u sectors\n", n, NBLK);
    wr(sym(argv[2], "bmhd_page"), PAGE, 4);
    s_open = sym(argv[2], "open_stub"); s_beginio = sym(argv[2], "beginio_stub"); s_do = sym(argv[2], "unit_do");
    uint32_t s_init = sym(argv[2], "dev_init");
    wr(4, EXEC, 4);
    for (int lvo = 6; lvo < 1024; lvo += 6) wr(EXEC - lvo, 0x4afc, 2), wr(EXEC - lvo + 2, 0x4e75, 2);
    for (int lvo = 6; lvo < 1024; lvo += 6) wr(EXPB - lvo, 0x4afc, 2), wr(EXPB - lvo + 2, 0x4e75, 2);
    wr(STOPPC, 0x4afc, 2);
    wr(PAGE + 0, BMHD_MAGIC, 4); wr(PAGE + 4, BMHD_VERSION, 4); wr(PAGE + 8, 1, 4); wr(PAGE + 12, BMHD_BUF, 4);
    uint32_t U0 = PAGE + 0x40;
    wr(U0 + 0, 1, 4); wr(U0 + 4, 0, 4); wr(U0 + 8, NBLK, 4); wr(U0 + 16, 32, 4); wr(U0 + 20, 1, 4);
    memcpy(mem + U0 + 32, "DH0", 4);

    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68040);
    m68k_set_illg_instr_callback(illg);
    m68k_pulse_reset();

    D = alloc(16384); IO = alloc(64); IO2 = alloc(64); SC = alloc(64); CDB = alloc(32); SENSE = alloc(64);
    DATA = alloc(1u << 20);
    { uint32_t a[2] = { D, 0 }; uint32_t r[16]; memcpy(r, R0, sizeof r); check(call("dev_init", s_init, r, 2, a) == D, "dev_init"); }
    check(strstr(logbuf, "partition DH0 type 50445303 sectors 00000040-0000257f") != NULL, "Log: Partition DH0 mit Typ und Sektoren");
    check(strstr(logbuf, "partition Games type 50445303 sectors 00002580-0000579f") != NULL, "Log: Partition Games");
    { char *g = strstr(logbuf, "partition Games"); char *dh = strstr(logbuf, "partition DH0");
      char *w1 = dh ? strstr(dh, "! this partition ends") : NULL;
      check(g && w1 && w1 > g, "Log: Warnung nur bei Games (endet hinter dem Dateiende)"); }
    check(strstr(logbuf, "RDB at block 00000000") != NULL, "Log: RDB-Kopf");
    {
        uint32_t r[16]; memcpy(r, R0, sizeof r);
        r[9] = IO; r[0] = 0; r[1] = 0; r[14] = D;
        check(call("Open", s_open, r, 0, NULL) == 0 && rd(IO + 31, 1) == 0, "OpenDevice Einheit 0");
    }
    /* Kickstart's file system calls BeginIO on a stack of 512 bytes, from deep
       inside: a transfer there and a task switch ran over its end */
    {
        const uint32_t top = 0x7f00;
        int before = n_queued, low;
        memset(mem + top - 1024, 0xa5, 1024);
        beginio(IO, 2, DATA, 65536, 0, 0);
        wr(IO + 28, 2, 2); wr(IO + 30, 1, 1); wr(IO + 36, 65536, 4); wr(IO + 40, DATA, 4); wr(IO + 44, 0, 4);
        memset(mem + top - 1024, 0xa5, 1024);
        uint32_t r[16]; memcpy(r, R0, sizeof r); r[9] = IO; r[14] = D;
        call("BeginIO", s_beginio, r, 0, NULL);
        for (low = 0; low < 1024 && mem[top - 1024 + low] == 0xa5; low++) ;
        printf("    BeginIO: %d bytes of the caller's stack\n", 1024 - low);
        check(task && n_queued == before + 2, "a read goes to the driver's own task");
        check(1024 - low <= 64, "BeginIO needs at most 64 bytes of the caller's stack");
        check(rd(task + 62, 4) - rd(task + 58, 4) >= 4096 && rd(task + 54, 4) == rd(task + 62, 4), "the task's own stack");
    }
    struct sres s;
    /* NSD: HD_SCSICMD is listed */
    {
        uint32_t q = alloc(32);
        int e = beginio(IO, 0x4000, q, 32, 0, 0);
        uint32_t lst = rd(q + 12, 4); int seen = 0;
        for (int i = 0; i < 40 && rd(lst + 2 * i, 2); i++) if (rd(lst + 2 * i, 2) == 28) seen = 1;
        check(!e && seen, "NSCMD_DEVICEQUERY nennt HD_SCSICMD");
    }
    /* pfs3aio's GetDriveGeometry over SCSI, in its order */
    { uint8_t c[6] = { 0 }; s = scsi(c, 6, 0); check(!s.err && !s.status, "TEST UNIT READY"); }
    { uint8_t c[6] = { 0x12, 0, 0, 0, 36, 0 }; s = scsi(c, 6, 36);
      check(!s.err && s.actual == 36 && mem[DATA] == 0 && mem[DATA + 1] == 0 && !memcmp(mem + DATA + 8, "PI4000  HARDFILE", 16), "INQUIRY: feste Platte"); }
    { uint8_t c[6] = { 0x1a, 0, 0x3f, 0, 254, 0 }; s = scsi(c, 6, 254);
      uint32_t ml = mem[DATA], bdl = mem[DATA + 3], nb = rd(DATA + 4, 4) & 0xffffff, bl = rd(DATA + 8, 4) & 0xffffff;
      uint32_t p3 = DATA + 12, p4 = p3 + 24;
      check(!s.err && bdl == 8 && nb == NBLK && bl == 512 && ml == s.actual - 1 && mem[p3] == 3 && rd(p3 + 10, 2) == 32 &&
            mem[p4] == 4 && (rd(p4 + 2, 4) >> 8) == NBLK / 32 && mem[p4 + 5] == 1, "MODE SENSE alle Seiten: Blockbeschreibung, Seite 3 und 4"); }
    { uint8_t c[10] = { 0x25 }; s = scsi(c, 10, 8);
      check(!s.err && rd(DATA, 4) == NBLK - 1 && rd(DATA + 4, 4) == 512, "READ CAPACITY(10)"); }
    { uint8_t c[6] = { 0x1a, 0x08, 0x04, 0, 254, 0 }; s = scsi(c, 6, 254);
      uint32_t cylhead = rd(DATA + 4 + 2, 4);
      check(!s.err && mem[DATA + 3] == 0 && (mem[DATA + 4] & 0x3f) == 4 && (cylhead >> 8) == NBLK / 32 && (cylhead & 255) == 1,
            "MODE SENSE Seite 4 ohne Blockbeschreibung (wie pfs3aio sie liest)"); }
    { uint8_t c[16] = { 0x9e, 0x10 }; s = scsi(c, 16, 32);
      check(!s.err && rd(DATA, 4) == 0 && rd(DATA + 4, 4) == NBLK - 1 && rd(DATA + 8, 4) == 512, "READ CAPACITY(16)"); }
    /* reading: the whole disk in pieces, like testread_ds and pfs3 do */
    {
        int ok = 1;
        for (uint32_t l = 0; l < NBLK && ok; l += 509) {
            uint32_t k = NBLK - l < 509 ? NBLK - l : 509;
            uint8_t c[10] = { 0x28, 0, l >> 24, l >> 16, l >> 8, l, 0, k >> 8, k, 0 };
            s = scsi(c, 10, k * 512);
            if (s.err || s.status || s.actual != k * 512 || memcmp(mem + DATA, disk + (size_t)l * 512, k * 512)) ok = 0;
        }
        check(ok, "READ(10) ganze Platte in 509er Stücken = Datei");
    }
    { uint32_t l = NBLK - 1; uint8_t c[10] = { 0x28, 0, l >> 24, l >> 16, l >> 8, l, 0, 0, 1, 0 }; s = scsi(c, 10, 512);
      check(!s.err && !memcmp(mem + DATA, disk + (size_t)l * 512, 512), "READ(10) letzter Sektor"); }
    { uint8_t c[6] = { 0x08, 0, 0x01, 0x02, 3, 0 }; s = scsi(c, 6, 3 * 512);
      check(!s.err && s.actual == 1536 && !memcmp(mem + DATA, disk + 258 * 512, 1536), "READ(6)"); }
    { uint8_t c[16] = { 0x88, 0, 0, 0, 0, 0, 0, 0, 0x30, 0x00, 0, 0, 0, 4 }; s = scsi(c, 16, 4 * 512);
      check(!s.err && !memcmp(mem + DATA, disk + 0x3000 * 512, 2048), "READ(16)"); }
    { uint8_t c[10] = { 0x28, 0, 0, 0, 0x50, 0, 0, 0, 0, 0 }; s = scsi(c, 10, 0);
      check(!s.err && !s.status && s.actual == 0, "READ(10) mit 0 Sektoren"); }
    /* refusals */
    { uint32_t l = NBLK - 1; uint8_t c[10] = { 0x28, 0, l >> 24, l >> 16, l >> 8, l, 0, 0, 2, 0 }; s = scsi(c, 10, 1024);
      sense_check(s, 5, 0x21, "READ über das Ende: 5/21"); }
    { uint8_t c[10] = { 0x28, 0, 0, 0, 0, 0, 0, 0, 4, 0 }; s = scsi(c, 10, 1024);
      sense_check(s, 5, 0x24, "READ mit zu kleinem Puffer: 5/24, nichts geschrieben"); }
    { uint8_t c[6] = { 0x03, 0, 0, 0, 18, 0 }; s = scsi(c, 6, 18);
      check(!s.err && mem[DATA] == 0x70 && (mem[DATA + 2] & 15) == 5 && mem[DATA + 12] == 0x24, "REQUEST SENSE: die letzte"); }
    { uint8_t c[10] = { 0xd5 }; s = scsi(c, 10, 0); sense_check(s, 5, 0x20, "unbekannter Befehl: 5/20"); }
    /* writing */
    {
        for (int i = 0; i < 3 * 512; i++) mem[DATA + i] = (uint8_t)(0xa5 ^ i);
        uint8_t keep[1536]; memcpy(keep, mem + DATA, 1536);
        uint8_t c[10] = { 0x2a, 0, 0, 0, 0x40, 0x10, 0, 0, 3, 0 };
        wr(SC + 0, DATA, 4);
        for (int i = 0; i < 10; i++) wr(CDB + i, c[i], 1);
        wr(SC + 4, 1536, 4); wr(SC + 12, CDB, 4); wr(SC + 16, 10, 2); wr(SC + 20, 0 | 2, 1); wr(SC + 22, SENSE, 4); wr(SC + 26, 20, 2);
        int e = beginio(IO, HD_SCSICMD_, SC, 30, 0, 0);
        check(!e && rd(SC + 21, 1) == 0 && !memcmp(disk + 0x4010 * 512, keep, 1536) &&
              !memcmp(disk + 0x400f * 512, orig + 0x400f * 512, 512) && !memcmp(disk + 0x4013 * 512, orig + 0x4013 * 512, 512),
              "WRITE(10) landet genau dort in der Datei");
        uint8_t r6[6] = { 0x08, 0, 0x40, 0x10, 3, 0 }; s = scsi(r6, 6, 1536);
        check(!s.err && !memcmp(mem + DATA, keep, 1536), "... und liest sich so zurück");
    }
    wr(U0 + 4, 1, 4);                                   /* write protected */
    {
        uint8_t c[10] = { 0x2a, 0, 0, 0, 0x40, 0x10, 0, 0, 1, 0 };
        uint8_t before[512]; memcpy(before, disk + 0x4010 * 512, 512);
        s = scsi(c, 10, 512);
        sense_check(s, 7, 0x27, "WRITE auf schreibgeschützte Platte: 7/27");
        check(!memcmp(before, disk + 0x4010 * 512, 512), "... und nichts geändert");
        uint8_t m6[6] = { 0x1a, 0x08, 0, 0, 4, 0 }; s = scsi(m6, 6, 4);
        check(!s.err && (mem[DATA + 2] & 0x80), "MODE SENSE meldet den Schreibschutz");
    }
    wr(U0 + 4, 0, 4);
    /* the log line for a refused trackdisk request */
    {
        size_t before = nlog;
        int e = beginio(IO, 2, DATA, 1024, (NBLK - 1) * 512, 0);   /* CMD_READ over the end */
        check(e != 0 && strstr(logbuf + before, "unit 00000000 command 00000002 offset 00000000:") != NULL &&
              strstr(logbuf + before, "-> error") != NULL, "Log: abgelehnter CMD_READ mit Offset und Fehler");
        before = nlog;
        e = beginio(IO, 24, DATA, 1024, (NBLK - 1) * 512, 0);      /* TD_READ64, high half 0 */
        check(e != 0 && strstr(logbuf + before, "command 00000018") != NULL, "Log: abgelehnter TD_READ64");
    }
    /* still the trackdisk way, unchanged */
    { int e = beginio(IO, 2, DATA, 2048, 100 * 512, 0);
      check(!e && rd(IO + 32, 4) == 2048 && !memcmp(mem + DATA, disk + 100 * 512, 2048), "CMD_READ wie bisher"); }
    /* v1.52: the control unit for C:CPUSpeed */
    {
        uint32_t io = alloc(64), r[16]; memcpy(r, R0, sizeof r);
        size_t before = nlog;
        r[9] = io; r[0] = BMHD_CTL_UNIT; r[1] = 0; r[14] = D;
        check(call("Open", s_open, r, 0, NULL) == 0 && rd(io + 31, 1) == 0 && nlog == before, "OpenDevice Steuer-Einheit, ohne Log-Zeile");
        int e = beginio(io, BMHD_CMD_CPUSPEED, 0, 0, 0, 0);
        check(!e && rd(io + 32, 4) == 0 && k_ncpu == 0, "CPUSpeed fragen: voll, nichts an den Kernel");
        e = beginio(io, BMHD_CMD_CPUSPEED, 0, 8, 0, 0);
        check(!e && rd(io + 32, 4) == (7 | BMHD_CPU_SAVED) && k_speed == 7, "CPUSpeed A1200: gesetzt, Antwort mit dem Merker");
        e = beginio(io, BMHD_CMD_CPUSPEED, 0, BMHD_CPU_RESTORE, 0, 0);
        check(!e && rd(io + 32, 4) == 0 && k_speed == 0, "CPUSpeed RESTORE: wieder voll");
        e = beginio(io, 2, DATA, 512, 0, 0);
        check(e == -3, "Steuer-Einheit: Lesen geht nicht (IOERR_NOCMD)");
        check(rd(PAGE + offsetof(struct bmhd_shared, cpu_req), 4) == 0, "cpu_req danach leer");
        k_net_state = BMHD_NET_WAIT; k_net_ip = 0;
        e = beginio(io, BMHD_CMD_NETSTATE, 0, 0, 0, 0);
        check(!e && rd(io + 32, 4) == BMHD_NET_WAIT && k_nnet == 1, "WaitNet: noch kein Netz");
        k_net_state = BMHD_NET_READY; k_net_ip = 0xc0a8b25f;
        e = beginio(io, BMHD_CMD_NETSTATE, 0, 0, 0, 0);
        check(!e && rd(io + 32, 4) == BMHD_NET_READY && rd(io + 44, 4) == 0xc0a8b25f, "WaitNet: Netz da, mit Adresse in io_Offset");
        check(rd(PAGE + offsetof(struct bmhd_shared, net_req), 4) == 0, "net_req danach leer");
    }
    many(s_init, 9);
    many(s_init, 15);
    printf("\n%s: %u ok, %u Fehler\n", fails ? "FAILED" : "PASS", oks, fails);
    return fails ? 1 : 0;
}
