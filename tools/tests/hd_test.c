/* host test for folder drives (bm_hd.c): plays the 68k handler's requests
 *   hd_test fill IMG MANIFEST DIR   create MANIFEST's tree (D/F, size, path) under DIR
 *   hd_test walk IMG UAEFILE        boot the drives of the .uae, then browse
 *                                   every folder unit like Workbench + read all files
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include "../../machine/arm/bm_fat.h"
#include "../../machine/arm/bm_hd.h"
#include "../../machine/arm/bm_chip_speed.h"
extern FILE *sd_img;
void *tlsf;
uintptr_t vid_base;      /* bm_hd_map: no RTG card memory in the test */
uint32_t vid_memory;

static volatile struct bmhd_shared *pg;
/* v1.52: bm_hd.c asks bm_cfg.c for the CPU speed (C:CPUSpeed) */
void bm_anet_attach(volatile struct bmhd_net *n) { (void)n; }   /* v1.43: no network in the test */
void bm_sock_attach(volatile struct bmhd_sock *n) { (void)n; }
int bm_anet_ready(void) { return 1; }
/* v1.54: bm_hd.c asks bm_wlan.c / bm_net.c for C:WaitNet */
static int t_wlan, t_und; static const char *t_ip;
int bm_net_undecided(void) { return t_und; }
int bm_net_state(void) { return t_wlan; }
int bm_net_ip(char *out) { if (!t_ip) return 0; strcpy(out, t_ip); return 1; }
#include "../../machine/arm/frf_cpu_speed.h"
#include "../../machine/arm/bm_cfg.h"
uint32_t frf_cpu_ips, frf_card_lo, frf_card_size;
static int kicks;
void frf_speed_kick(void) { kicks++; }

static void cpu_boundary(void)
{
    static frf_thr_t thr;
    uint32_t r = frf_cpu_ips;
    frf_thr_step(&thr, 100, 100, r & ~FRF_SPEED_PENDING, 54000000);
    if (r & FRF_SPEED_PENDING) frf_speed_ack(r);
}
static unsigned long nreq;
static const char *cur_what = "";

static void on_alarm(int s) { (void)s; printf("HANG in request %lu (%s)\n", nreq, cur_what); fflush(stdout); _exit(3); }

static uint32_t holding[64]; static int nholding, sweeps;      /* v1.98: what the Amiga would hold: the folders on the way down */
static int32_t req1(uint32_t cmd, uint32_t unit, uint32_t lba, uint32_t count, uint32_t arg, const char *name)
{
    pg->cmd = cmd; pg->unit = unit; pg->lba = lba; pg->count = count; pg->arg = arg;
    if (name) { size_t n = strlen(name); memcpy((void *)pg->data, name, n + 1); }
    pg->seq++;
    pg->state = BMHD_REQ;
    nreq++;
    alarm(5);
    bm_hd_service();
    alarm(0);
    if (pg->state != BMHD_DONE && pg->state != BMHD_ERROR) { printf("no answer, state %u\n", pg->state); exit(4); }
    return (int32_t)pg->result;
}

/* as fs_call_in() of tools/bmhd/bmhd.c: no key left, so the Amiga says which it holds */
static int32_t req(uint32_t cmd, uint32_t unit, uint32_t lba, uint32_t count, uint32_t arg, const char *name)
{
    int32_t r = req1(cmd, unit, lba, count, arg, name);
    if (r != -103 || getenv("HD_NOKEEP")) return r;
    sweeps++;
    for (int i = 0; i < nholding; i += 3) {
        int n = nholding - i < 3 ? nholding - i : 3;
        memcpy((void *)pg->data, holding + i, n * 4u);
        if (req1(BMHD_FS_KEEP, unit, i == 0, (uint32_t)n, i + 3 >= nholding, NULL) < 0) printf("keep failed\n");
    }
    return req1(cmd, unit, lba, count, arg, name);
}

static unsigned long nfiles, ndirs, nbytes;
static uint8_t rbuf[BMHD_BUF];

static void walk(uint32_t unit, uint32_t key, const char *path, int depth)
{
    struct { char name[108]; uint32_t type, size; } ents[1200];
    int n = 0;
    holding[nholding++] = key;
    for (uint32_t i = 0;; i++) {
        cur_what = path;
        int32_t r = req(BMHD_FS_NEXT, unit, key, i, 0, NULL);
        if (r < 0) break;
        volatile struct bmhd_fsinfo *fi = (void *)pg->data;
        if (n < 1200) { strcpy(ents[n].name, (const char *)fi->name); ents[n].type = fi->type; ents[n].size = fi->size; n++; }
    }
    for (int i = 0; i < n; i++) {
        char p[600];
        snprintf(p, sizeof p, "%s/%s", path, ents[i].name);
        cur_what = p;
        int32_t k = req(BMHD_FS_LOOKUP, unit, key, 0, 0, ents[i].name);
        if (k <= 0) { printf("lookup %s -> %d\n", p, k); continue; }
        req(BMHD_FS_EXAMINE, unit, (uint32_t)k, 0, 0, NULL);
        int32_t par = req(BMHD_FS_PARENT, unit, (uint32_t)k, 0, 0, NULL);
        if (par != (int32_t)key) printf("parent of %s: %d, not %u\n", p, par, key);
        if (ents[i].type == 1) { ndirs++; walk(unit, (uint32_t)k, p, depth + 1); }
        else {
            nfiles++;
            uint32_t off = 0;
            while (off < ents[i].size) {
                uint32_t want = ents[i].size - off > 65536 ? 65536 : ents[i].size - off;
                int32_t g = req(BMHD_FS_READ, unit, (uint32_t)k, want, off, NULL);
                if (g <= 0) { printf("read %s @%u -> %d\n", p, off, g); break; }
                memcpy(rbuf, (const void *)pg->data, (size_t)g);
                off += (uint32_t)g; nbytes += (uint32_t)g;
            }
        }
    }
    nholding--;
}

static uint8_t fillbuf[1 << 20];
static int fill(const char *man, const char *base)
{
    FILE *m = fopen(man, "r");
    if (!m) return 2;
    char line[1024];
    int pass;
    for (pass = 0; pass < 2; pass++) {             /* directories first, then files */
        rewind(m);
        for (int depth = 0; depth < 12; depth++) {
            rewind(m);
            while (fgets(line, sizeof line, m)) {
                line[strcspn(line, "\n")] = 0;
                char *t1 = strchr(line, '\t'); if (!t1) continue;
                char *t2 = strchr(t1 + 1, '\t'); if (!t2) continue;
                char typ = line[0];
                unsigned long size = strtoul(t1 + 1, NULL, 10);
                char *rel = t2 + 1;
                int d = 0; for (char *q = rel; *q; q++) d += *q == '/';
                if (d != depth || (pass == 0) != (typ == 'D')) continue;
                char dir[900], *slash = strrchr(rel, '/');
                if (slash) { *slash = 0; snprintf(dir, sizeof dir, "%s/%s", base, rel); *slash = '/'; }
                else snprintf(dir, sizeof dir, "%s", base);
                const char *leaf = slash ? slash + 1 : rel;
                bm_file_t f;
                int rc = bm_fat_create(dir, leaf, typ == 'D', &f);
                if (rc) { printf("create %s/%s: %d\n", dir, leaf, rc); continue; }
                for (unsigned long o = 0; typ == 'F' && o < size; ) {
                    unsigned long n = size - o > sizeof fillbuf ? sizeof fillbuf : size - o;
                    for (unsigned long i = 0; i < n; i++) fillbuf[i] = (uint8_t)((o + i) * 13 + 7);
                    if (bm_fat_write_at(&f, o, fillbuf, (uint32_t)n)) { printf("write %s failed\n", leaf); break; }
                    o += n;
                }
            }
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 4) return 2;
    sd_img = fopen(argv[2], "r+b");
    if (!sd_img || bm_fat_mount(1)) { puts("mount failed"); return 2; }
    if (!strcmp(argv[1], "fill")) return fill(argv[3], argv[4]);
    FILE *u = fopen(argv[3], "r");
    static char uae[65536];
    size_t n = fread(uae, 1, sizeof uae - 1, u); uae[n] = 0;
    signal(SIGALRM, on_alarm);
    bm_hd_boot(uae);
    uint32_t a = bm_hd_map(0, 0);
    extern volatile struct bmhd_shared *bm_hd_test_page(void);
    pg = bm_hd_test_page();
    printf("page %x, %u unit(s)\n", a, pg->units);
    {   /* Amiga resets: two pages in turn, but never one still being worked on */
        volatile struct bmhd_shared *p[5];
        p[0] = pg;
        for (int i = 1; i < 4; i++) { bm_hd_map(0, 0); p[i] = bm_hd_test_page(); }
        p[2]->state = BMHD_BUSY;
        bm_hd_map(0, 0); p[4] = bm_hd_test_page();
        int ok = p[1] != p[0] && p[2] == p[0] && p[3] == p[1] && p[4] != p[2] && p[4] != p[3] &&
                 p[2]->state == BMHD_BUSY && p[4]->state == BMHD_IDLE && p[4]->magic == BMHD_MAGIC;
        printf("Amiga resets: %s\n", ok ? "ok" : "FAILED");
        if (!ok) return 1;
        pg = p[4];
    }
    if (!strcmp(argv[1], "cpu")) {                  /* v1.52: C:CPUSpeed, the kernel side */
        int bad = 0;
        {   /* v1.99 (#74): where the graphics card's 68k code is */
            bm_hd_service(); int ok = !frf_card_size;
            pg->card_lo = 0x40019000u; bm_hd_service(); ok &= !frf_card_size;                 /* the end is not there yet */
            pg->card_hi = 0x4001b600u; bm_hd_service(); ok &= frf_card_lo == 0x40019000u && frf_card_size == 0x2600u;
            pg->card_hi = 0x50019000u; bm_hd_service(); ok &= !frf_card_size;                 /* nonsense: no exception for anyone */
            pg->card_hi = 0x40018000u; bm_hd_service(); ok &= !frf_card_size;
            pg->card_lo = pg->card_hi = 0; bm_hd_service(); ok &= !frf_card_size && !frf_card_lo;
            printf("%s the graphics card's code: known, and only when it makes sense\n", ok ? "ok  " : "FAIL"); bad += !ok;
        }
#define CPU(r, want, what) do { pg->cpu_req = (r); bm_hd_service(); \
        if (frf_cpu_ips & FRF_SPEED_PENDING) { \
            if (pg->cpu_req != (r)) bad++; \
            cpu_boundary(); bm_hd_service(); } \
        int ok = pg->cpu_req == 0 && pg->cpu_cur == (BMHD_HAS_CHIP | (uint32_t)(want)); \
        printf("%s %s (cur %05x)\n", ok ? "ok " : "!! ", what, pg->cpu_cur); bad += !ok; } while (0)
        CPU(0, 0, "asked: full");
        pg->cpu_req = 8;
        bm_hd_service();
        bm_hd_service();
        if (pg->cpu_req != 8 || pg->cpu_cur != BMHD_HAS_CHIP || kicks != 1 ||
            frf_cpu_ips != (FRF_SPEED_PENDING | 2800000u)) bad++;
        cpu_boundary();
        CPU(8, 7 | BMHD_CPU_SAVED, "A1200 acknowledged only after CPU boundary");
        CPU(8, 7 | BMHD_CPU_SAVED, "same speed, no new transition");
        if (kicks != 1) bad++;
        CPU(10, 9 | BMHD_CPU_SAVED, "A500 set, still full kept");
        CPU(BMHD_CPU_RESTORE, 0, "RESTORE: full again");
        CPU(BMHD_CPU_RESTORE, 0, "RESTORE twice: stays");
        CPU(99, 0, "unknown speed: nothing changes");
        CPU(8, 7 | BMHD_CPU_SAVED, "A1200 again");
        CPU(BMHD_CPU_RESTORE, 0, "A1200 to RESTORE");
        CPU(8, 7 | BMHD_CPU_SAVED, "Full to A1200");
        CPU(1, BMHD_CPU_SAVED, "A1200 to Full");
        CPU(8, 7 | BMHD_CPU_SAVED, "Full to A1200 again");
        for (int i = 0; i < 4; i++) bm_osd_cpuspeed_step(-1);
        cpu_boundary();
        CPU(0, 3, "changed in the menu: the menu wins, nothing kept");
        CPU(BMHD_CPU_RESTORE, 3, "RESTORE after the menu: stays");
        pg->cpu_req = 8;
        bm_hd_service();
        uint32_t stale = frf_cpu_ips;
        bm_osd_cpuspeed_step(1);
        frf_speed_ack(stale);
        bm_hd_service();
        if (pg->cpu_req != 8 || frf_cpu_ips != (FRF_SPEED_PENDING | 1400000u)) bad++;
        cpu_boundary();
        CPU(8, 8, "menu supersedes a pending command");
        CPU(BMHD_CPU_RESTORE, 8, "no stale restore");
        CPU(BMHD_SET_FAST, 8 | BMHD_CHIP_FAST | BMHD_CHIP_SAVED, "Chip only");
        CPU(BMHD_SET_REAL, 8 | BMHD_CHIP_SAVED, "keep first Chip restore point");
        CPU(BMHD_CPU_RESTORE, 8, "Chip restore");
        bm_chip_toggle();
        CPU(8 | BMHD_SET_REAL, 7 | BMHD_CPU_SAVED | BMHD_CHIP_SAVED, "A1200 + real");
        CPU(BMHD_CPU_RESTORE, 8 | BMHD_CHIP_FAST, "restore both");
        CPU(BMHD_CPU_RESTORE, 8 | BMHD_CHIP_FAST, "repeat restore");
        CPU(8 | BMHD_SET_REAL, 7 | BMHD_CPU_SAVED | BMHD_CHIP_SAVED, "both pending restore");
        bm_chip_toggle();
        bm_chip_toggle();
        CPU(BMHD_CPU_RESTORE, 8, "Chip menu wins, restore CPU");
        CPU(1 | BMHD_SET_FAST, BMHD_CPU_SAVED | BMHD_CHIP_FAST | BMHD_CHIP_SAVED, "Full + fast");
        bm_osd_cpuspeed_step(1);
        cpu_boundary();
        CPU(BMHD_CPU_RESTORE, 1, "CPU menu wins, restore Chip");
        CPU(99 | BMHD_SET_FAST, 1, "invalid CPU leaves Chip unchanged");
        CPU(8 | BMHD_SET_REAL | BMHD_SET_FAST, 1, "invalid Chip leaves CPU unchanged");
#define NET(w, ip, want, wantip, what) do { t_wlan = (w); t_ip = (ip); pg->net_req = 1; bm_hd_service(); \
        int ok = pg->net_req == 0 && pg->net_state == (want) && pg->net_ip == (uint32_t)(wantip); \
        printf("%s %s (state %u ip %08x)\n", ok ? "ok " : "!! ", what, pg->net_state, pg->net_ip); bad += !ok; } while (0)
        NET(0, NULL, BMHD_NET_OFF, 0, "WaitNet: WLAN off");
        t_und = 1; NET(0, NULL, BMHD_NET_WAIT, 0, "WaitNet: just started, WLAN not switched on yet"); t_und = 0;      /* v1.84, issue #59 */
        NET(1, NULL, BMHD_NET_WAIT, 0, "WaitNet: WLAN starting");
        NET(3, NULL, BMHD_NET_WAIT, 0, "WaitNet: joining");
        NET(4, NULL, BMHD_NET_WAIT, 0, "WaitNet: connected, no address yet");
        NET(4, "192.168.178.95", BMHD_NET_READY, 0xc0a8b25f, "WaitNet: connected with address");
        NET(5, NULL, BMHD_NET_WAIT, 0, "WaitNet: failed - keeps waiting (it tries again)");
        pg->net_req = 0; t_wlan = 4; t_ip = "10.0.0.1"; bm_hd_service();
        { int ok = pg->net_state == BMHD_NET_WAIT; printf("%s WaitNet: nothing asked, nothing answered\n", ok ? "ok " : "!! "); bad += !ok; }
        printf("%s\n", bad ? "FAILED" : "PASS");
        return bad ? 1 : 0;
    }
    for (uint32_t i = 0; i < pg->units; i++) {
        uint32_t un = bmhd_unit_no(i);
        volatile struct bmhd_unit *ui = bmhd_unit_at(pg, i);
        if (!(ui->flags & BMHD_UF_FOLDER)) { printf("unit %u: image %s\n", un, (const char *)ui->dosname); continue; }
        int32_t root = req(BMHD_FS_LOOKUP, un, 0, 0, 0, "");
        req(BMHD_FS_INFO, un, 0, 0, 0, NULL);
        printf("unit %u: folder %s (%s:) root key %d\n", un, (const char *)ui->dosname, (const char *)ui->volname, root);
        nfiles = ndirs = nbytes = 0;
        walk(un, (uint32_t)root, (const char *)ui->volname, 0);
        printf("  %lu dirs, %lu files, %lu bytes, %lu requests, list made free %d times\n", ndirs, nfiles, nbytes, nreq, sweeps);
        if (getenv("HD_ASSIGN")) {                   /* v1.38: names as DOS sends them through assigns */
            int32_t c = req(BMHD_FS_LOOKUP, un, (uint32_t)root, 0, 0, "C");
            int32_t s = req(BMHD_FS_LOOKUP, un, (uint32_t)root, 0, 0, "S");
            int32_t lb = req(BMHD_FS_LOOKUP, un, (uint32_t)root, 0, 0, "Libs");
            int32_t sp = req(BMHD_FS_LOOKUP, un, (uint32_t)root, 0, 0, "C/SetPatch");
            int32_t ss = req(BMHD_FS_LOOKUP, un, (uint32_t)root, 0, 0, "S/Startup-Sequence");
            int32_t xl = req(BMHD_FS_LOOKUP, un, (uint32_t)root, 0, 0, "Libs/x.library");
            struct { const char *what; uint32_t key; const char *name; int32_t want; } t[] = {
                { "assign C:",             (uint32_t)c,    "C:SetPatch",           sp },
                { "assign S:",             (uint32_t)s,    "S:Startup-Sequence",   ss },
                { "assign LIBS:",          (uint32_t)lb,   "LIBS:x.library",       xl },
                { "assign SYS: (root)",    (uint32_t)root, "SYS:C/SetPatch",       sp },
                { "device, no lock",       0,              "DH0:C/SetPatch",       sp },
                { "volume, no lock",       0,              "OS31:S/Startup-Sequence", ss },
                { "colon first, root",     (uint32_t)root, ":S/Startup-Sequence",  ss },
                { "colon first from C",    (uint32_t)c,    ":S/Startup-Sequence",  ss },
                { "assign, then up",       (uint32_t)c,    "C:/S/Startup-Sequence", ss },
                { "relative, no colon",    (uint32_t)c,    "SetPatch",             sp },
                { "assign, missing",       (uint32_t)c,    "C:Nope",               -205 },
                { "assign, not in C",      (uint32_t)c,    "C:Startup-Sequence",   -205 },
            };
            int bad = 0;
            for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
                int32_t r = req(BMHD_FS_LOOKUP, un, t[i].key, 0, 0, t[i].name);
                int ok = r == t[i].want;
                bad += !ok;
                printf("  %-22s %-26s -> %d%s\n", t[i].what, t[i].name, r, ok ? "" : "  FAIL");
            }
            printf("  assigns: %s\n", bad ? "FAIL" : "ok");
            if (bad) return 1;
        }
        if (getenv("HD_WRITE")) {                    /* writing, as Workbench and copies do */
            char nm[64];
            for (int i = 0; i < 150; i++) {
                snprintf(nm, sizeof nm, "Neue Datei %03d.info", i);
                cur_what = nm;
                int32_t k = req(BMHD_FS_CREATE, un, (uint32_t)root, 0, 0, nm);
                if (k <= 0) { printf("create %s -> %d\n", nm, k); break; }
                memset((void *)pg->data, i, 3000);
                int32_t w = req(BMHD_FS_WRITE, un, (uint32_t)k, 3000, 0, NULL);
                if (w != 3000) printf("write %s -> %d\n", nm, w);
            }
            int32_t d = req(BMHD_FS_MKDIR, un, (uint32_t)root, 0, 0, "Neuer Ordner");
            int32_t sub = req(BMHD_FS_LOOKUP, un, (uint32_t)root, 0, 0, "Dune2");
            if (sub > 0) {
                int32_t k = req(BMHD_FS_CREATE, un, (uint32_t)sub, 0, 0, "save.dat");
                memset((void *)pg->data, 0x55, 70000);
                printf("  sub write %d\n", req(BMHD_FS_WRITE, un, (uint32_t)k, 70000, 0, NULL));
            }
            char two[64]; memcpy(two, "Neue Datei 001.info\0Umbenannt.info", 35);
            memcpy((void *)pg->data, two, 35);
            pg->cmd = BMHD_FS_RENAME; 
            int32_t r = req(BMHD_FS_RENAME, un, (uint32_t)root, 0, (uint32_t)d, NULL);
            int32_t del = req(BMHD_FS_DELETE, un, (uint32_t)root, 0, 0, "Neue Datei 002.info");
            printf("  write phase: mkdir %d rename %d delete %d\n", d, r, del);
        }
    }
    puts("walk OK");
    return 0;
}
