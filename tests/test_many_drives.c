/* 16 hard disks: DH0-DH15 chosen in F11 -> Drives (the real bm_cfg.c), written
 * to the .uae, read back at the next start (the real bm_hd.c), and asked for by
 * unit number as bmhd.device does: 0-3 and 6-17. Unit 4 stays the CD drive, 5
 * the USB stick. SPDX-License-Identifier: MIT */
#include "bm_cfg_host.c"
#include "bm_hd.h"
#include "bm_fat_usb.h"
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
uint32_t frf_card_lo, frf_card_size;       /* the graphics card's code (frf_cpu_speed.h) */
#define SECS 128u                       /* each image, one after the other on the card */
static uint8_t card[18][SECS * 512];
void *tlsf; uintptr_t vid_base; uint32_t vid_memory; uint32_t frf_cpu_ips;
void frf_speed_kick(void) { }
void bm_anet_attach(volatile struct bmhd_net *n) { (void)n; }
void bm_sock_attach(volatile struct bmhd_sock *n) { (void)n; }
int bm_anet_ready(void) { return 1; }
int bm_net_undecided(void) { return 0; } int bm_net_state(void) { return 0; } int bm_net_ip(char *o) { (void)o; return 0; }
extern const char *bm_hd_unit_path(int u);
extern void bm_hd_status(char *buf, int n, int en);
static int cd_reads;
void bm_cd_boot(const char *t) { (void)t; } void bm_cd_attach(volatile struct bmhd_cd *c) { (void)c; } void bm_cd_poll(void) { }
int32_t bm_cd_read(uint32_t lba, uint32_t n, volatile uint8_t *out) { (void)lba; (void)out; cd_reads++; return (int32_t)n; }
int32_t bm_cd_raw(uint32_t lba, uint32_t n, volatile uint8_t *out) { (void)lba; (void)n; (void)out; return -1; }
int32_t bm_cd_play(uint32_t c, uint32_t lba, uint32_t n) { (void)c; (void)lba; (void)n; return -1; }
/* the images of a WinUAE set with many drives (AGS_UAE_v30), in the order of its .uae */
static const char *const ags[11] = { "Workbench", "Work", "Music", "Media", "AGS_Drive", "Games", "Premium", "Emulators", "Emulators2", "WHD_Demos", "WHD_Games" };
static const int ags_dh[11] = { 0, 1, 2, 3, 4, 5, 6, 7, 15, 13, 14 };
/* amiga/hdf/disk0.hdf .. disk17.hdf and the folder amiga/hdd/Work; those of ags[] and amiga/hdd/SHARED */
int bm_fat_find(const char *p, bm_file_t *f)
{
    int k; memset(f, 0, sizeof *f);
    if (!strcmp(p, "amiga/hdd/Work")) { f->is_dir = 1; strcpy(f->name, "Work"); return 0; }
    if (!strcmp(p, "amiga/hdd/SHARED")) { f->is_dir = 1; strcpy(f->name, "SHARED"); return 0; }
    for (k = 0; k < 11; k++) { char s[40]; snprintf(s, sizeof s, "amiga/hdf/%s.hdf", ags[k]); if (!strcmp(p, s)) break; }
    if (k == 11 && (sscanf(p, "amiga/hdf/disk%d.hdf", &k) != 1 || k < 0 || k > 17)) return -1;
    f->clus = (uint32_t)k + 1; f->size = SECS * 512u; return 0;
}
int bm_fat_runs(const bm_file_t *f, uint32_t *st, uint32_t *ct, int max) { if (max) { st[0] = (f->clus - 1) * SECS; ct[0] = SECS; } return 1; }
int bm_fat_read(const bm_file_t *f, void *b, uint32_t n) { (void)f; (void)b; (void)n; return -1; }
int bm_fat_list(const char *d, int (*cb)(const bm_file_t *, void *), void *x) { (void)d; (void)cb; (void)x; return -1; }
int bm_fat_read_at(const bm_file_t *f, uint64_t o, void *b, uint32_t n) { memcpy(b, card[f->clus - 1] + o, n); return (int)n; }
int bm_fat_write_at(bm_file_t *f, uint64_t o, const void *d, uint32_t n) { (void)f; (void)o; (void)d; (void)n; return -1; }
int bm_fat_truncate(bm_file_t *f, uint64_t n) { (void)f; (void)n; return -1; }
int bm_fat_delete(const char *p) { (void)p; return -1; }
int bm_fat_rename(const char *a, const char *b, const char *c) { (void)a; (void)b; (void)c; return -1; }
int bm_sd_read(uint32_t lba, uint32_t n, void *b) { memcpy(b, card[0] + lba * 512u, n * 512u); return 0; }
int bm_sd_write_hold(uint32_t lba, uint32_t n, const void *b) { memcpy(card[0] + lba * 512u, b, n * 512u); return 0; }
/* not asked for here */
void bm_cdda_service(void) { } void bm_sd_service(void) { } void ufat_invalidate(void) { }
int bm_fat_create(const char *d, const char *n, int dir, bm_file_t *o) { (void)d; (void)n; (void)dir; (void)o; return -1; }
int bm_fat_list_dir(const bm_file_t *d, int (*cb)(const bm_file_t *, void *), void *x) { (void)d; (void)cb; (void)x; return -1; }
int bm_fat_space(uint64_t *t, uint64_t *f) { (void)t; (void)f; return -1; }
int ufat_dev_read(uint32_t l, uint32_t n, void *b) { (void)l; (void)n; (void)b; return -1; }
int ufat_find(const char *p, bm_file_t *o) { (void)p; (void)o; return -1; }
int ufat_is_exfat(void) { return 0; } int ufat_mount(int n) { (void)n; return -1; } int ufat_label(char *o, int n) { (void)o; (void)n; return -1; }
int ufat_list_dir(const bm_file_t *d, int (*cb)(const bm_file_t *, void *), void *x) { (void)d; (void)cb; (void)x; return -1; }
int ufat_runs(const bm_file_t *f, uint32_t *s, uint32_t *c, int n) { (void)f; (void)s; (void)c; (void)n; return -1; }
int ufat_space(uint64_t *t, uint64_t *f) { (void)t; (void)f; return -1; }

static volatile struct bmhd_shared *pg;
static int32_t ask(uint32_t cmd, uint32_t unit, uint32_t lba, uint32_t n)
{
    pg->cmd = cmd; pg->unit = unit; pg->lba = lba; pg->count = n; pg->seq++; pg->state = BMHD_REQ;
    bm_hd_service();
    assert(pg->completed == pg->seq && (pg->state == BMHD_DONE || pg->state == BMHD_ERROR));
    return (int32_t)pg->result;
}
static const uint32_t no[16] = { 0, 1, 2, 3, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17 };

/* a start of the Pi with the .uae as it is now; DHn has image want[n] (-1 none, 99 the folder) */
static void start(const int *want)
{
    char s[40]; int i;
    bm_hd_boot(cfgs[0].text);
    bm_hd_map(0x200000, 0); pg = (volatile struct bmhd_shared *)((uintptr_t)bm_hd_rtg() - offsetof(struct bmhd_shared, rtg));
    /* the drives come in the order of the lines in the .uae: find each by its name */
    for (int d = 0; d < 16; d++) {
        int at = -1, n = 0;
        for (i = 0; i < (int)pg->units; i++) {
            volatile struct bmhd_unit *u = bmhd_unit_at(pg, (uint32_t)i);
            assert(u->present);
            snprintf(s, sizeof s, "DH%d", d);
            if (!strcmp((const char *)u->dosname, s)) { at = i; n++; }
        }
        if (want[d] < 0) { assert(!n); continue; }
        assert(n == 1 && (int32_t)bmhd_unit_at(pg, (uint32_t)at)->bootpri == (d ? -1 : 0));
        if (want[d] == 99) { assert(bmhd_unit_at(pg, (uint32_t)at)->flags & BMHD_UF_FOLDER); assert(ask(BMHD_READ, no[at], 0, 1) < 0); continue; }
        assert(ask(BMHD_READ, no[at], 5, 3) == 3 && !memcmp((void *)pg->data, card[want[d]] + 5 * 512, 3 * 512));
        uint8_t was[sizeof card]; memcpy(was, card, sizeof card);
        for (int k = 0; k < 512; k++) pg->data[k] = (uint8_t)(k + d * 7 + 1);
        memcpy(was + (size_t)want[d] * sizeof card[0] + 9 * 512, (void *)pg->data, 512);
        assert(ask(BMHD_WRITE, no[at], 9, 1) == 1 && !memcmp(was, card, sizeof card));      /* there and nowhere else */
        assert(ask(BMHD_READ, no[at], SECS, 1) < 0);
        snprintf(s, sizeof s, "amiga/hdf/disk%d.hdf", want[d]); assert(!strcmp(bm_hd_unit_path(at), s));
    }
    int c = cd_reads; assert(ask(BMHD_CD_READ, BMHD_CD_UNIT, 0, 1) == 1 && cd_reads == c + 1);
    assert(ask(BMHD_READ, BMHD_USB_UNIT, 0, 1) == -226);
    for (uint32_t u = pg->units; u < 16; u++) assert(ask(BMHD_READ, no[u], 0, 1) < 0);
    assert(ask(BMHD_READ, 18, 0, 1) < 0 && ask(BMHD_READ, 19, 0, 1) < 0);
}
static void shows(int d, const char *s) { char b[64]; bm_osd_hd_text(d, b, sizeof b); assert(!strcmp(b, s)); }

int main(void)
{
    /* the numbers, both ways */
    for (uint32_t i = 0; i < 16; i++) assert(bmhd_unit_no(i) == no[i] && bmhd_unit_index(no[i]) == i);
    assert(BM_HD_N == BMHD_UNITS && bmhd_unit_index(4) == BMHD_UNITS && bmhd_unit_index(5) == BMHD_UNITS && bmhd_unit_index(18) == BMHD_UNITS);
    assert(offsetof(struct bmhd_shared, rtg) == 0x140 && offsetof(struct bmhd_shared, data) == 0x200);

    for (int k = 0; k < 18; k++) for (unsigned i = 0; i < SECS * 512; i++) card[k][i] = (uint8_t)(i * 3 + (i >> 9) + k * 41 + 1);
    static char text[CFG_CAP]; static hdc_t list[19];
    for (int k = 0; k < 18; k++) sprintf(list[k].name, "disk%d.hdf", k);
    strcpy(list[18].name, "Work"); list[18].vol = 1;
    hdc = list; nhdc = 19; sd_ok = 1; ncfg = 1; cur_cfg = sel_cfg = 0; cfgs[0].text = text;

    /* an .uae of today with four drives: nothing changes */
    strcpy(text, "cpu_model=68040\r\nhardfile2=rw,DH0:amiga/hdf/disk0.hdf,0,0,0,512,0,,uae0\r\nhardfile2=rw,DH1:amiga/hdf/disk1.hdf,0,0,0,512,-1,,uae1\r\n"
                 "filesystem2=rw,DH2:Work:amiga/hdd/Work,-1\r\nhardfile2=rw,DH3:amiga/hdf/disk3.hdf,0,0,0,512,-1,,uae3\r\n");
    int w[16] = { 0, 1, 99, 3, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
    shows(0, "disk0.hdf"); shows(2, "[Work]"); shows(4, "Off"); shows(9, "Off");
    start(w);

    /* the rows in F11: DH0-DH3 and one behind the last in use; none goes away while the menu is open */
    assert(bm_osd_hd_rows(1) == 5); assert(!bm_osd_hd_set(3, 0)); assert(bm_osd_hd_rows(0) == 5 && bm_osd_hd_rows(1) == 4);
    assert(!bm_osd_hd_set(3, 4) && bm_osd_hd_rows(0) == 5 && !bm_osd_hd_set(4, 6) && bm_osd_hd_rows(0) == 6);
    assert(!bm_osd_hd_set(4, 0) && bm_osd_hd_rows(0) == 6 && bm_osd_hd_rows(1) == 5);
    assert(!bm_osd_hd_set(9, 6) && bm_osd_hd_rows(0) == 11 && !bm_osd_hd_set(9, 0) && !bm_osd_hd_set(15, 6) && bm_osd_hd_rows(1) == 16 && !bm_osd_hd_set(15, 0) && bm_osd_hd_rows(1) == 5);

    /* DH4-DH15 in the menu: all 16 there after a restart */
    for (int d = 4; d < 16; d++) { assert(!bm_osd_hd_set(d, d + 2)); w[d] = d + 1; }
    assert(strstr(text, "\r\nhardfile2=rw,DH9:amiga/hdf/disk10.hdf,0,0,0,512,-1,,uae9\r\n") && strstr(text, "cpu_model=68040\r\n"));
    shows(9, "disk10.hdf"); assert(bm_osd_hd_get(9) == 11);
    assert(strstr(text, "\r\nhardfile2=rw,DH15:amiga/hdf/disk16.hdf,0,0,0,512,-1,,uae15\r\n"));
    shows(1, "disk1.hdf"); shows(15, "disk16.hdf"); assert(bm_osd_hd_get(15) == 17);
    start(w); assert(pg->units == 16);
    pg->reserved[1] = 0x8000u | 13; { char b[40]; bm_hd_status(b, sizeof b, 1); assert(!strcmp(b, "13 MOUNTED")); }

    /* the folder as DH9, DH2 off, DH5 another image */
    assert(!bm_osd_hd_set(2, 0) && !bm_osd_hd_set(9, 19) && !bm_osd_hd_set(5, 18)); w[2] = -1; w[9] = 99; w[5] = 17;
    shows(9, "[Work]"); shows(2, "Off"); start(w); assert(pg->units == 15);
    /* DH1 off leaves DH10-DH15 alone, and the other way round; the folder as DH12 */
    assert(!bm_osd_hd_set(1, 0) && !bm_osd_hd_set(11, 0) && !bm_osd_hd_set(9, 0) && !bm_osd_hd_set(12, 19)); w[1] = w[11] = w[9] = -1; w[12] = 99;
    assert(strstr(text, "\r\nfilesystem2=rw,DH12:Work:amiga/hdd/Work,-1\r\n")); shows(12, "[Work]"); start(w); assert(pg->units == 12);

    /* there is no DH16 */
    assert(bm_osd_hd_set(16, 1) < 0 && bm_osd_hd_set(-1, 1) < 0 && !bm_hdf_drive_name(16)[0]);

    /* a file that is gone is reported by its name */
    strcpy(text, "hardfile2=rw,DH9:amiga/hdf/gone.hdf,0,0,0,512,-1,,uae9\n");
    bm_hd_boot(text); { char b[40]; bm_hd_status(b, sizeof b, 1); assert(!strcmp(b, "DH9: NOT FOUND")); }
    strcpy(text, "hardfile2=rw,DH14:amiga/hdf/gone.hdf,0,0,0,512,-1,,uae14\n");
    bm_hd_boot(text); { char b[40]; bm_hd_status(b, sizeof b, 1); assert(!strcmp(b, "DH14: NOT FOUND")); }

    /* the same image twice, in other letters too: one drive. Both read-only: two */
    strcpy(text, "hardfile2=rw,DH0:amiga/hdf/disk1.hdf,0,0,0,512,0,,uae0\nhardfile2=rw,DH5:x\\DISK1.hdf,0,0,0,512,-1,,uae1\nhardfile2=ro,DH6:amiga/hdf/disk1.hdf,0,0,0,512,-1,,uae2\nhardfile2=rw,DH7:amiga/hdf/disk2.hdf,0,0,0,512,-1,,uae3\n");
    bm_hd_boot(text); bm_hd_map(0x200000, 0); pg = (volatile struct bmhd_shared *)((uintptr_t)bm_hd_rtg() - offsetof(struct bmhd_shared, rtg));
    assert(pg->units == 2 && !strcmp((const char *)bmhd_unit_at(pg, 1)->dosname, "DH7"));
    strcpy(text, "hardfile2=ro,DH0:amiga/hdf/disk1.hdf,0,0,0,512,0,,uae0\nhardfile2=ro,DH5:amiga/hdf/disk1.hdf,0,0,0,512,-1,,uae1\n");
    bm_hd_boot(text); bm_hd_map(0x200000, 0); pg = (volatile struct bmhd_shared *)((uintptr_t)bm_hd_rtg() - offsetof(struct bmhd_shared, rtg));
    assert(pg->units == 2);

    /* a WinUAE .uae with 12 drives (AGS): Windows paths, each line twice (uaehfN=), numbers up to DH15 */
    text[0] = 0;
    for (int k = 0; k < 11; k++) sprintf(text + strlen(text), "hardfile2=rw,DH%d:.\\AGS_UAE\\%s.hdf,0,0,0,512,0,,uae%d\r\nuaehf%d=hdf,rw,DH%d:.\\\\AGS_UAE\\\\%s.hdf,0,0,0,512,0,,uae%d\r\n",
                                       ags_dh[k], ags[k], k, k, ags_dh[k], ags[k], k);
    strcat(text, "filesystem2=rw,DH9:SHARED:.\\AGS_UAE\\SHARED,0\r\nuaehf11=dir,rw,DH9:SHARED:.\\AGS_UAE\\SHARED,0\r\n");
    bm_hd_boot(text); bm_hd_map(0x200000, 0); pg = (volatile struct bmhd_shared *)((uintptr_t)bm_hd_rtg() - offsetof(struct bmhd_shared, rtg));
    assert(pg->units == 12);
    for (int k = 0; k < 11; k++) {
        char s[40], f[40]; volatile struct bmhd_unit *u = bmhd_unit_at(pg, (uint32_t)k);
        snprintf(s, sizeof s, "DH%d", ags_dh[k]); snprintf(f, sizeof f, "amiga/hdf/%s.hdf", ags[k]);
        assert(!strcmp((const char *)u->dosname, s) && !strcmp(bm_hd_unit_path(k), f));
        assert(ask(BMHD_READ, no[k], 5, 3) == 3 && !memcmp((void *)pg->data, card[k] + 5 * 512, 3 * 512));
        shows(ags_dh[k], f + 10);
    }
    { volatile struct bmhd_unit *u = bmhd_unit_at(pg, 11); assert((u->flags & BMHD_UF_FOLDER) && !strcmp((const char *)u->dosname, "DH9") && !strcmp((const char *)u->volname, "SHARED")); }
    shows(9, "[SHARED]"); shows(8, "Off"); shows(10, "Off"); shows(12, "Off");
    { char b[40]; pg->reserved[1] = 0x8000u | 12; bm_hd_status(b, sizeof b, 1); assert(!strcmp(b, "12 MOUNTED")); }
    puts("many drives: ok");
    return 0;
}
