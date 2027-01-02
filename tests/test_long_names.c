/* #77: ADF, HDF and CD images with long names, with the real lists of
 * bm_cfg.c and a card made up here. SPDX-License-Identifier: MIT */
#include "bm_cfg_host.c"
#ifdef TEST_ZIP_FIXTURE
#include "flp_menu_host.h"
#endif
#include <assert.h>
#include <stdio.h>
static struct { const char *dir, *name; uint32_t size; int isdir; } c[40]; static int nc, many;
static char last[512], cfgtext[CFG_CAP], cd_now[300];
static void put(const char *d, const char *n, uint32_t s, int dir) { c[nc].dir = d; c[nc].name = n; c[nc].size = s; c[nc++].isdir = dir; }
static void fill(bm_file_t *f, int i) { memset(f, 0, sizeof *f); strncpy(f->name, c[i].name, sizeof f->name - 1); f->size = c[i].size; f->is_dir = (uint8_t)c[i].isdir; }
int bm_fat_list(const char *p, int (*cb)(const bm_file_t *, void *), void *v)
{
    int n = 0;
    for (int i = 0; i < many; i++) {
        bm_file_t f; memset(&f, 0, sizeof f); f.size = 901120;
        snprintf(f.name, sizeof f.name, "%c%c game %d.adf", (i & 1 ? 'a' : 'A') + i * 7 % 26, 'a' + i * 11 % 26, i); if (cb(&f, v)) return n; n++;
    }
    if (many) return n;
    for (int i = 0; i < nc; i++) if (!strcmp(c[i].dir, p)) { bm_file_t f; fill(&f, i); n++; if (cb(&f, v)) break; }
    return n;
}
int bm_fat_find(const char *p, bm_file_t *f)
{
    snprintf(last, sizeof last, "%s", p);
    if (strstr(p, "amiga/config/")) { memset(f, 0, sizeof *f); return 0; }
    for (int i = 0; i < nc; i++) { char q[512]; snprintf(q, sizeof q, "%s/%s", c[i].dir, c[i].name); if (!strcmp(p, q)) { fill(f, i); return 0; } }
    return -1;
}
int bm_fat_read(const bm_file_t *f, void *b, uint32_t n) { (void)f; (void)b; return (int)n; }
int bm_fat_write_at(bm_file_t *f, uint64_t o, const void *d, uint32_t n) { (void)f; (void)o; (void)d; (void)n; return 0; }
int bm_fat_rewrite(bm_file_t *f, const void *d, uint32_t n) { (void)f; (void)d; (void)n; return 0; }
#ifndef TEST_CUSTOM_FLOPPY
int bm_fat_read_at(const bm_file_t *f, uint64_t off, void *b, uint32_t n)
{
    FILE *fp = fopen(f->name, "rb");
    if (!fp) return -1;
    assert(off + n <= f->size && fseek(fp, (long)off, SEEK_SET) == 0);
    int got = (int)fread(b, 1, n, fp);
    fclose(fp);
    return got;
}
int aga_insert_ipf(int d, const uint8_t *b, uint32_t n) { (void)d; (void)b; (void)n; return -7; }
static int zip_check;
int aga_disk_insert_image(int d, const uint8_t *b, uint32_t n, int wp) {
    (void)d;
    if (zip_check) assert(wp && n == 901120 && b[0] == zip_check && b[n-1] == zip_check);
    return 1;
}
int aga_boot_insert_adf(int d, const uint8_t *b, uint32_t n, int r) { return aga_disk_insert_image(d,b,n,r)-1; }
#endif
int aga_disk_drive_present(int d) { (void)d; return 1; }
int aga_disk_writeback_take(int a, int b, uint8_t *p, uint32_t n, uint32_t *s, uint8_t *x) { (void)a; (void)b; (void)p; (void)n; (void)s; (void)x; return 0; }
void bm_cd_insert(const char *p) { snprintf(cd_now, sizeof cd_now, "%s", p); }
const char *bm_cd_path(int w) { (void)w; return cd_now; }

int main(void)
{
    static const char *const wb[6] = { "Disk 1 of 6)(Install", "Disk 2 of 6)(Workbench", "Disk 3 of 6)(Extras", "Disk 4 of 6)(Storage", "Disk 5 of 6)(Locale", "Disk 6 of 6)(Fonts" };
    static char nm[6][96], big[96], hdf[96], dir[96], iso[96];
    for (int i = 0; i < 6; i++) { snprintf(nm[i], 96, "Workbench v3.1 rev 40.42 (1994)(Commodore)(M10)(%s)[!].adf", wb[i]); put("amiga/adf", nm[i], 901120, 0); }
    memset(dir, 'd', 95); put("amiga/adf", dir, 0, 1);
    static char sub[200]; snprintf(sub, sizeof sub, "amiga/adf/%s", dir);
    memset(big, 'x', 91); strcpy(big + 91, ".adf"); put(sub, big, 901120, 0);
    memset(hdf, 'h', 91); strcpy(hdf + 91, ".hdf"); put("amiga/hdf", hdf, 1 << 20, 0); put("amiga/hdf", dir, 0, 1);
    static char hsub[200]; snprintf(hsub, sizeof hsub, "amiga/hdf/%s", dir); put(hsub, hdf, 1 << 20, 0);
    memset(iso, 'i', 91); strcpy(iso + 91, ".iso"); put("amiga/iso", dir, 0, 1);
    static char isub[200]; snprintf(isub, sizeof isub, "amiga/iso/%s", dir); put(isub, iso, 1 << 20, 0);

    sd_ok = 1; cur_cfg = 0; ncfg = 1; cfgs[0].text = cfgtext; scopy(cfgs[0].file, "A4000.uae", sizeof cfgs[0].file);
    strcpy(cfgtext, "floppy0=\r\nhardfile2=rw,DH1:amiga/hdf/b.hdf,0,0,0,512,-1,,uae1\r\n"); cfgs[0].len = (uint32_t)strlen(cfgtext);
    assert(!flp_more()); flp_buf = bm_alloc(1802240); wb_buf = bm_alloc(1802240);

    /* the six Workbench disks of the report, and what the .uae then says starts with it again */
    assert(bm_flp_list() == 7 && bm_flp_is_dir(0));
    for (int i = 0; i < 6; i++) {
        assert(!strcmp(bm_flp_name(i + 1), nm[i]) && bm_flp_insert(i + 1, 0) == 1 && !strcmp(bm_flp_drive_name(0), nm[i]));
        char v[PATH_N]; kv_get(cfgtext, "floppy0", v, sizeof v); assert(!strcmp(v, drv_path[0]));
        drv_path[0][0] = 0; boot_floppy(0, v); assert(!strcmp(bm_flp_drive_name(0), nm[i]));
    }
    /* the longest name there is, in a folder with the longest name */
    assert(bm_flp_open(0) == 1 && bm_flp_insert(0, 1) == 1 && !strcmp(bm_flp_drive_name(1), big));
    { char v[PATH_N]; kv_get(cfgtext, "floppy1", v, sizeof v); assert(!strcmp(v, bm_flp_path(1)) && strlen(v) == 10 + 95 + 1 + 95); }
    assert(bm_flp_up() == 7 && strstr(cfgtext, "hardfile2=rw,DH1:amiga/hdf/b.hdf,0,0,0,512,-1,,uae1\r\n"));

    /* hard disk images: chosen, written, and found again */
    assert(bm_osd_hd_scan() == 2);
    for (int i = 1; i <= 2; i++) {
        char t[400]; assert(bm_osd_hd_set(0, i) == 0 && bm_osd_hd_get(0) == i);
        bm_osd_hd_choice_text(i, t, sizeof t); char l[600]; snprintf(l, sizeof l, "hardfile2=rw,DH0:amiga/hdf/%s,0,0,0,512,0,,uae0\r\n", t);
        assert(strstr(cfgtext, l) && !strcmp(t + strlen(t) - 95, hdf));
    }
    /* a CD image in a folder */
    assert(bm_osd_cd_choices() == 2 && bm_osd_cd_set(1) == 0 && bm_osd_cd_get() == 1);
    { char l[400]; snprintf(l, sizeof l, "%s/%s", isub, iso); assert(!strcmp(cd_now, l)); strcat(l, ",image"); assert(strstr(cfgtext, l)); }
    /* #84: a folder with thousands of ADFs is listed whole, in order; more than there is room for: what fits */
    bm_flp_root(0);
    for (int want = 5321; want; want = want == 5321 ? 9000 : 0) {
        many = want;
        int n = bm_flp_list(), all = want < FLP_MAX ? want : FLP_MAX;
        assert(n == all && bm_flp_count() == all);
        for (int i = 1; i < n; i++) assert(flp_less(&flp[i - 1], &flp[i]));
    }
    many = 0; assert(bm_flp_list() == 7);
#ifdef TEST_ZIP_FIXTURE
    nc = 0;
    for (int i=0; i<3; ++i) {
        const char *name = i==0 ? "a.zip" : i==1 ? "b.ZIP" : "c.zip";
        FILE *fp = fopen(name,"rb");
        assert(fp && fseek(fp,0,SEEK_END)==0);
        put("amiga/adf",name,(uint32_t)ftell(fp),0);
        fclose(fp);
    }
    assert(bm_flp_list()==3);
    zip_check = 'A';
    assert(bm_flp_insert(0,0)==1 && !strcmp(bm_flp_drive_name(0),"a.zip"));
    assert(bm_flp_insert(1,0)==2 && bm_flp_in_zip() && bm_flp_count()==2);
    assert(!strcmp(bm_flp_drive_name(0),"a.zip"));
    zip_check = 'B';
    assert(bm_flp_insert(1,0)==1 && !strcmp(bm_flp_drive_name(0),"B.adf"));
    char saved[PATH_N];
    kv_get(cfgtext,"floppy0",saved,sizeof saved);
    assert(!strcmp(saved,"amiga/adf/b.ZIP|disks/B.adf"));
    drv_path[0][0]=0;
    boot_floppy(0,saved);
    assert(!strcmp(drv_path[0],saved));
    /* Reopen through the actual F12 menu. A subfolder is part of the
     * member name, even though the drive label only shows the basename. */
    assert(bm_flp_list()==3 && !bm_flp_in_zip());
    flp_drive=0;
    flp_open();
    assert(bm_flp_in_zip() && flp_entry(flp_row)==1 && !strcmp(flp_in(),"B.adf"));
    flp_drive=3;
    flp_open();
    assert(bm_flp_in_zip() && flp_entry(flp_row)==0);
    zip_check='A';
    assert(bm_flp_insert(0,3)==1);
    flp_open();
    assert(flp_entry(flp_row)==0 && !strcmp(flp_in(),"A.adf"));
    flp_drive=0;
    flp_open();
    assert(flp_entry(flp_row)==1 && !strcmp(flp_in(),"B.adf"));
    flp_drive=FT_RESET;
    flp_open();
    assert(flp_drive==0 && flp_entry(flp_row)==1);
    assert(bm_flp_up()==3 && !bm_flp_in_zip());
    /* Archive removed since insertion: return to the parent safely. */
    c[1].name="missing.zip";
    flp_open();
    assert(!bm_flp_in_zip() && !strcmp(drv_path[0],saved));
    c[1].name="b.ZIP";
    assert(bm_flp_list()==3);
    assert(bm_flp_insert(2,0)==FZ_INVALID && !strcmp(drv_path[0],saved));
#endif
    puts("ok");
    return 0;
}
