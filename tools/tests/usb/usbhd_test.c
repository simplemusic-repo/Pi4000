/* Pi4000 v2.05: hard disk images, CDs and floppies on a USB stick - the F11 and
   F12 lists, the .uae's lines, the start, reading and writing, a stick pulled,
   put back, or another in its place. bm_cfg.c, bm_hd.c, bm_cd.c and both FATs
   are the real ones; the stick is an image file.
     usbhd_test sd.img stick.img other.img        (the sticks empty, formatted) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bm_cfg_host.c"
#include "bm_hd.h"
extern FILE *sd_img;
void *tlsf;
/* the rest of the machine */
uintptr_t vid_base; uint32_t vid_memory, frf_card_lo, frf_card_size, frf_cpu_ips;
void bm_anet_attach(volatile struct bmhd_net *n) { (void)n; }
int bm_anet_ready(void) { return 1; } int bm_net_state(void) { return 0; } int bm_net_undecided(void) { return 0; }
int bm_net_ip(char *o) { (void)o; return 0; } void frf_speed_kick(void) { }
int ufat_create(const char *dir, const char *name, int is_dir, bm_file_t *out);
int ufat_write_at(bm_file_t *f, uint64_t off, const void *data, uint32_t len);
int ufat_delete(const char *path);

/* ---- the stick ------------------------------------------------------------ */
volatile struct bm_usb_stick bm_usb;
volatile int bm_usb_host = 1;
static FILE *stick; static int allow_all, nsync, nwrites, waits; static const char *late;
static uint32_t ok_lo, ok_hi;                      /* writes are allowed here (sectors of an image), else the test ends */
int bm_usb_io(uint32_t gen, uint32_t lba, uint32_t n, void *buf, int op)
{
    if (bm_usb.state != BM_USB_READY || !stick || (gen && gen != bm_usb.gen)) return -1;
    if (op == BM_USB_SYNC) { nsync++; return 0; }
    if (fseeko(stick, (off_t)lba * 512, SEEK_SET)) return -1;
    if (op == BM_USB_WR) {
        if (!allow_all && (!gen || lba < ok_lo || lba + n > ok_hi)) { printf("FAIL: a write outside of the image, sector %u + %u\n", lba, n); exit(5); }
        nwrites++;
        return fwrite(buf, 512, n, stick) == n ? 0 : -2;
    }
    return fread(buf, 512, n, stick) == n ? 0 : -2;
}
static void plug(const char *img)
{
    if (stick) fclose(stick);
    stick = img ? fopen(img, "r+b") : NULL;
    if (stick) { fseeko(stick, 0, SEEK_END); bm_usb.blocks = (uint32_t)(ftello(stick) / 512); } else bm_usb.blocks = 0;
    bm_usb.state = stick ? BM_USB_READY : BM_USB_NONE;
    bm_usb.gen += 3;
}
int bm_usb_boot_wait(void) { waits++; if (late) plug(late); return bm_usb.state == BM_USB_READY; }

/* ---- the floppy drives ----------------------------------------------------- */
static struct { int in, wp; uint8_t first; } df[4];
int aga_insert_ipf(int d, const uint8_t *b, uint32_t n) { (void)d; (void)b; (void)n; return -7; }
int aga_disk_insert_image(int d, const uint8_t *b, uint32_t n, int wp) { (void)n; df[d].in = 1; df[d].wp = wp; df[d].first = b[5000]; return 1; }
int aga_boot_insert_adf(int d, const uint8_t *b, uint32_t n, int wp) { (void)n; df[d].in = 1; df[d].wp = wp; df[d].first = b[5000]; return 0; }
int aga_disk_drive_present(int d) { return df[d].in; }
int aga_disk_command(unsigned c) { if ((c & 0xf0u) == 0xe0u) df[c & 3].in = 0; return 0; }
int aga_disk_writeback_take(int d, int i, uint8_t *o, uint32_t m, uint32_t *s, uint8_t *b) { (void)d; (void)i; (void)o; (void)m; (void)s; (void)b; return 0; }

static int fails, checks;
#define ok(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint8_t pat(uint32_t i, int k) { return (uint8_t)(i * 7u + (i >> 9) * 13u + (uint32_t)k); }
static void put(const char *dir, const char *name, uint32_t size, int k)
{
    static uint8_t b[65536];
    bm_file_t f;
    if (ufat_create(dir, name, 0, &f)) { printf("setup: %s/%s\n", dir, name); exit(2); }
    for (uint32_t o = 0; o < size; o += sizeof b) {
        uint32_t n = size - o < sizeof b ? size - o : sizeof b;
        for (uint32_t i = 0; i < n; i++) b[i] = pat(o + i, k);
        if (ufat_write_at(&f, o, b, n)) { printf("setup: write %s\n", name); exit(2); }
    }
}
static void text(const char *dir, const char *name, const char *t) { bm_file_t f; ufat_create(dir, name, 0, &f); ufat_write_at(&f, 0, t, (uint32_t)strlen(t)); }
static void fill(const char *img, int k)
{
    bm_file_t d;
    allow_all = 1;
    plug(img);
    ok(!bm_usb_fs(), "%s mounts", img);
    ufat_create("", "amiga", 1, &d); ufat_create("amiga", "hdf", 1, &d); ufat_create("amiga", "iso", 1, &d); ufat_create("amiga", "adf", 1, &d);
    ufat_create("amiga/hdf", "ClassicWB", 1, &d); ufat_create("amiga/adf", "Games", 1, &d); ufat_create("", "System Volume Information", 1, &d);
    put("", "hole1", 300000, 0); put("", "hole2", 200000, 0); put("", "hole3", 900000, 0);
    ufat_delete("hole1"); ufat_delete("hole3");                /* so that the image comes in pieces */
    put("amiga/hdf", "Work.hdf", 5u << 20, k); put("amiga/hdf/ClassicWB", "System.hdf", 1u << 20, k + 1);
    put("", "Work.hdf", 1u << 20, k + 2); put("", "Root.hdf", 1u << 20, k + 3); put("", "notes.txt", 100, 0);
    put("amiga/iso", "disc.iso", 2048u * 40, k + 4); put("", "Game.bin", 2352u * 30, k + 5);
    text("", "Game.cue", "FILE \"Game.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n");
    put("amiga/adf", "Turrican.adf", 901120, k + 6); put("amiga/adf/Games", "Apidya.adf", 901120, k + 7);
    allow_all = 0;
}
static volatile struct bmhd_shared *pg;
static int32_t req(uint32_t cmd, uint32_t unit, uint32_t lba, uint32_t n)
{
    pg->cmd = cmd; pg->unit = unit; pg->lba = lba; pg->count = n; pg->seq++; pg->state = BMHD_REQ;
    bm_hd_service();
    return (int32_t)pg->result;
}
static void idle(void) { pg->state = BMHD_IDLE; bm_hd_service(); }
static int reads(uint32_t u, uint32_t blocks, int k)
{
    for (uint32_t l = 0; l < blocks; l += 50) {
        uint32_t n = blocks - l < 50 ? blocks - l : 50;
        if (req(BMHD_READ, u, l, n) != (int32_t)n) return 0;
        for (uint32_t i = 0; i < n * 512; i++) if (pg->data[i] != pat(l * 512 + i, k)) return 0;
    }
    return 1;
}
static int find_hd(const char *want)
{
    char b[300];
    for (int i = 0; i < bm_osd_hd_choices(); i++) { bm_osd_hd_choice_text(i, b, sizeof b); if (!strcmp(b, want)) return i; }
    return -1;
}
static int find_cd(const char *want)
{
    char b[300];
    for (int i = 0; i < bm_osd_cd_choices(); i++) { bm_osd_cd_choice_text(i, b, sizeof b); if (!strcmp(b, want)) return i; }
    return -1;
}
static int find_adf(const char *want) { for (int i = 0; i < bm_flp_count(); i++) if (!strcmp(bm_flp_name(i), want)) return i; return -1; }
static const char *hd_text(int u) { static char b[4][64]; bm_osd_hd_text(u, b[u], 27); return b[u]; }
static const char *cd_text(void) { static char b[64]; bm_osd_cd_text(b, 27); return b; }
static void start(void)                            /* the Pi starts: as bm_cfg_boot_late() does it */
{
    for (int d = 0; d < 4; d++) { df[d].in = 0; drv_path[d][0] = 0; }
    usb_late = 0; waits = 0; cd_want_ok = 0; nfloppy_boot = 2;
    for (int d = 0; d < 2; d++) {
        char v[PATH_N], k[8] = "floppy0"; k[6] = (char)('0' + d);
        kv_get(cfgs[0].text, k, v, sizeof v);
        if (any_usb(v)) { usb_late |= 1; continue; }
        boot_floppy(d, v);
    }
    if (hd_wants_usb(cfgs[0].text)) usb_late |= 2; else bm_hd_boot(cfgs[0].text);
    bm_cfg_boot_usb();
    bm_hd_map(0, 0);
    extern volatile struct bmhd_shared *bm_hd_test_page(void);
    pg = bm_hd_test_page();
    idle();
}
static void all(const char *a, const char *b)
{
    static char cfg[CFG_CAP];
    fill(b, 100); fill(a, 0);
    plug(NULL);
    strcpy(cfg, "chipset=aga\nfloppy0=\nfloppy1=\n");
    memset(&cfgs[0], 0, sizeof cfgs[0]); cfgs[0].text = cfg; cfgs[0].len = (uint32_t)strlen(cfg); strcpy(cfgs[0].file, "A4000.uae");
    ncfg = 1; cur_cfg = sel_cfg = 0; sd_ok = 1; lang_sel = 0; real_flp_boot = -1; scopy(flp_dir, "amiga/adf", sizeof flp_dir); flp_hdf = 0;
    if (!flp_buf) { flp_buf = malloc(1802240); flp_more(); }

    /* without a stick everything is as it was */
    start();
    ok(!waits, "no USB in the .uae: nothing is waited for");
    bm_osd_hd_scan();
    ok(bm_osd_hd_choices() == 3 && find_hd("Card.hdf") > 0 && find_hd("[Folder]") > 0, "no stick: the card's two (%d)", bm_osd_hd_choices());
    ok(bm_osd_cd_choices() == 2 && find_cd("card.iso") == 1, "no stick: one CD (%d)", bm_osd_cd_choices());
    ok(bm_flp_list() == 1 && find_adf("Card.adf") == 0, "no stick: one floppy");

    /* the lists with it */
    plug(a); osd_hd_rescan_req = 0; idle();
    ok(osd_hd_rescan_req == 1, "a stick came: the lists are read again");
    bm_osd_hd_scan();
    ok(bm_osd_hd_choices() == 6 && find_hd("Card.hdf") == 1 && find_hd("[Folder]") == 2 && find_hd("USB: ClassicWB/System.hdf") == 3 &&
       find_hd("USB: Root.hdf") == 4 && find_hd("USB: Work.hdf") == 5, "hard disks: the card's first, then the stick's (%d)", bm_osd_hd_choices());
    ok(bm_osd_cd_choices() == 4 && find_cd("card.iso") == 1 && find_cd("USB: disc.iso") > 0 && find_cd("USB: Game.cue") > 0, "CDs (%d)", bm_osd_cd_choices());

    /* chosen, written into the .uae, started from */
    ok(!bm_osd_hd_set(0, find_hd("USB: Work.hdf")) && strstr(cfg, "\nhardfile2=rw,DH0:usb:amiga/hdf/Work.hdf,0,0,0,512,0,,uae0\n"), "DH0 in the .uae:\n%s", cfg);
    bm_osd_hd_set(1, find_hd("USB: Root.hdf")); bm_osd_hd_set(2, find_hd("Card.hdf")); bm_osd_hd_set(3, find_hd("USB: ClassicWB/System.hdf"));
    ok(strstr(cfg, "DH1:usb:Root.hdf,") && strstr(cfg, "DH2:amiga/hdf/Card.hdf,") && strstr(cfg, "DH3:usb:amiga/hdf/ClassicWB/System.hdf,"), "DH1-DH3:\n%s", cfg);
    ok(!strcmp(hd_text(0), "USB: Work.hdf") && !strcmp(hd_text(1), "USB: Root.hdf") && !strcmp(hd_text(2), "Card.hdf") && !strcmp(hd_text(3), "USB: ClassicWB/System.hdf"), "rows: %s", hd_text(3));
    plug(NULL); late = a; start(); late = NULL;
    ok(waits == 1 && pg->units == 4, "started: waited for the stick, %u drives", pg->units);
    ok(!strcmp((const char *)bmhd_unit_at(pg, 0)->dosname, "DH0") && bmhd_unit_at(pg, 0)->blocks == 10240 && !bmhd_unit_at(pg, 0)->bootpri && !bmhd_unit_at(pg, 0)->readonly, "DH0 boots, 5 MB");
    ok(reads(0, 10240, 0), "DH0 reads"); ok(reads(1, 2048, 3), "DH1 reads"); ok(reads(3, 2048, 1), "DH3 reads");
    ok(req(BMHD_READ, 2, 0, 1) == 1 && pg->data[0] == 0xca, "DH2 is the card's");

    /* writing: only inside the image; nothing else on the stick changes */
    bm_file_t f; uint32_t st[64], ct[64];
    ufat_find("amiga/hdf/Work.hdf", &f);
    int nr = ufat_runs(&f, st, ct, 64);
    ok(nr > 1, "the image is in %d pieces", nr);
    ok_lo = st[0]; ok_hi = st[0];
    for (int i = 0; i < nr; i++) { if (st[i] < ok_lo) ok_lo = st[i]; if (st[i] + ct[i] > ok_hi) ok_hi = st[i] + ct[i]; }
    uint32_t edge = ct[0] - 3;                     /* across two pieces */
    for (uint32_t i = 0; i < 8 * 512; i++) pg->data[i] = (uint8_t)(0xa5 ^ i);
    ok(req(BMHD_WRITE, 0, edge, 8) == 8, "written across two pieces");
    memset((void *)pg->data, 0, 4096); req(BMHD_READ, 0, edge, 8);
    { int same = 1; for (uint32_t i = 0; i < 8 * 512; i++) same &= pg->data[i] == (uint8_t)(0xa5 ^ i); ok(same, "... and read back"); }
    ok(req(BMHD_WRITE, 0, 10239, 2) < 0, "past its end: refused");
    req(BMHD_READ, 0, edge - 1, 1); ok(pg->data[7] == pat((edge - 1) * 512 + 7, 0), "the sector before is as it was");
    req(BMHD_READ, 0, edge + 8, 1); ok(pg->data[7] == pat((edge + 8) * 512 + 7, 0), "the sector behind too");
    idle(); ok(nsync > 0, "the stick was told to keep it");
    ok(reads(1, 2048, 3) && reads(3, 2048, 1), "the other images are as they were");

    /* USB0: beside it: cannot be ejected while a disk is on the stick */
    bm_usbd_mount(); idle(); ok(bm_usbd_state() == BM_USBD_BUSY, "USB0: in use");
    bm_usbd_eject(); idle(); ok(bm_usbd_state() == BM_USBD_BUSY, "... it stays");

    /* pulled, another one in, the right one back */
    plug(NULL); idle();
    int w = nwrites;
    ok(req(BMHD_READ, 0, 5, 1) < 0 && req(BMHD_WRITE, 0, 5, 1) < 0, "pulled: errors");
    plug(b); idle();
    ok(req(BMHD_READ, 0, 5, 1) < 0 && req(BMHD_WRITE, 0, 5, 1) < 0 && nwrites == w, "another stick with the same files: nothing is read or written");
    plug(a); idle();
    ok(req(BMHD_READ, 0, 5, 1) == 1 && pg->data[3] == pat(5 * 512 + 3, 0), "the right one back: goes on");
    ok(req(BMHD_WRITE, 0, 5, 1) == 1, "... writing too");
    allow_all = 1; ufat_delete("amiga/hdf/Work.hdf"); put("amiga/hdf", "Work.hdf", 5u << 20, 50); allow_all = 0;
    plug(NULL); idle(); plug(a); idle(); w = nwrites;
    { bm_file_t g; uint32_t s2[64], c2[64]; ufat_find("amiga/hdf/Work.hdf", &g); int n2 = ufat_runs(&g, s2, c2, 64);
      if (n2 != nr || memcmp(st, s2, sizeof(uint32_t) * (size_t)nr) || memcmp(ct, c2, sizeof(uint32_t) * (size_t)nr))
          ok(req(BMHD_WRITE, 0, 5, 1) < 0 && nwrites == w, "the file lies elsewhere now: refused"); }

    /* started without the stick */
    plug(NULL); start(); bm_osd_hd_scan();
    ok(waits == 1 && pg->units == 1, "no stick at the start: DH2 alone (%u)", pg->units);
    ok(!strcmp(hd_text(0), "USB: Work.hdf (missing)") && !strcmp(hd_text(3), "USB: C...tem.hdf (missing)"), "rows: %s | %s", hd_text(0), hd_text(3));
    ok(strstr(cfg, "DH0:usb:amiga/hdf/Work.hdf,") != 0, "the .uae keeps it");

    /* the CD */
    for (int u = 0; u < 4; u++) bm_osd_hd_set(u, 0);
    plug(a); start(); bm_osd_hd_scan();
    bm_osd_cd_set(find_cd("USB: disc.iso")); idle();
    ok(strstr(cfg, "cdimage0=usb:amiga/iso/disc.iso,image") && !strcmp(cd_text(), "USB: disc.iso"), "CD in the .uae, row %s:\n%s", cd_text(), cfg);
    ok(req(BMHD_CD_READ, BMHD_CD_UNIT, 7, 2) == 2 && pg->data[9] == pat(7 * 2048 + 9, 4), "the CD reads");
    uint32_t ch = pg->cd.changes;
    plug(NULL); idle();
    ok(!pg->cd.present && pg->cd.changes != ch && req(BMHD_CD_READ, BMHD_CD_UNIT, 7, 2) < 0, "pulled: the drive is empty"); idle();
    bm_osd_cd_scan(); ok(!strcmp(cd_text(), "USB: disc.iso (missing)"), "row: %s", cd_text());
    plug(a); idle();
    ok(pg->cd.present && req(BMHD_CD_READ, BMHD_CD_UNIT, 7, 2) == 2, "back: the disc is in again"); idle();
    bm_osd_cd_scan(); bm_osd_cd_set(find_cd("USB: Game.cue")); idle();
    ok(pg->cd.present && pg->cd.blocks == 30 && pg->cd.ntracks == 1 && !pg->cd.ctl[0], "a .cue in the top folder");
    ok(req(BMHD_CD_RAW, BMHD_CD_UNIT, 3, 1) == 1 && pg->data[11] == pat(3 * 2352 + 11, 5), "... its music reads"); idle();
    plug(NULL); late = a; start(); late = NULL;
    ok(waits == 1 && pg->cd.present && pg->cd.blocks == 30, "the CD is in after a restart");
    bm_osd_cd_scan(); bm_osd_cd_set(find_cd("card.iso")); idle();
    ok(pg->cd.present && !strcmp(cd_text(), "card.iso"), "the card's CD again");
    plug(NULL); idle(); plug(a); idle();
    ok(pg->cd.present && !strcmp(bm_cd_path(0), "amiga/iso/card.iso"), "... and the stick no longer matters");
    bm_osd_cd_set(0); idle(); ok(!pg->cd.present, "empty");

    /* floppies: F12 */
    ok(bm_flp_list() == 2 && bm_flp_is_usb(0) && bm_flp_is_dir(0) && !bm_flp_is_usb(1) && bm_flp_at_root(), "F12: the stick on top (%d)", bm_flp_count());
    ok(bm_flp_open(0) == 2 && !strcmp(bm_flp_dir(), "USB") && !bm_flp_at_root() && bm_flp_on_usb() && find_adf("Games") == 0 && find_adf("Turrican.adf") == 1, "its amiga/adf (%s)", bm_flp_dir());
    ok(bm_flp_insert(1, 0) == 1 && df[0].in && df[0].wp && df[0].first == pat(5000, 6), "in DF0, write-protected");
    ok(strstr(cfg, "floppy0=usb:amiga/adf/Turrican.adf") && !strcmp(bm_flp_drive_name(0), "Turrican.adf"), "noted in the .uae:\n%s", cfg);
    ok(bm_flp_new_blank() < 0, "no blank disk onto the stick");
    ok(bm_flp_open(0) == 1 && !strcmp(bm_flp_dir(), "USB/Games") && bm_flp_insert(0, 1) == 1 && df[1].first == pat(5000, 7), "a folder in there (%s)", bm_flp_dir());
    ok(bm_flp_up() == 2 && !strcmp(bm_flp_dir(), "USB"), "one up"); ok(bm_flp_up() == 2 && bm_flp_at_root(), "and back to the card");
    ok(bm_flp_insert(find_adf("Card.adf"), 1) == 1 && !df[1].wp && df[1].first == 0xcb, "the card's: writable, as ever");
    plug(NULL); late = a; start(); late = NULL;
    ok(waits == 1 && df[0].in && df[0].wp && df[0].first == pat(5000, 6) && df[1].in && !df[1].wp, "both in after a restart");
    bm_flp_list(); bm_flp_open(0); plug(NULL); idle();
    ok(bm_flp_list() == 1 && bm_flp_at_root(), "pulled while its list is open: the card's list");
    start(); ok(waits == 1 && !df[0].in && df[1].in, "started without it: DF0 empty");
    plug(a); allow_all = 1; ufat_delete("amiga/adf/Games/Apidya.adf"); ufat_delete("amiga/adf/Games"); ufat_delete("amiga/adf/Turrican.adf"); ufat_delete("amiga/adf"); allow_all = 0; idle();
    bm_flp_list();
    ok(bm_flp_open(0) == 1 && !strcmp(bm_flp_dir(), "USB") && !strcmp(bm_flp_name(0), "amiga"), "a stick without amiga/adf: its top folder, without Windows' own (%d %s)", bm_flp_count(), bm_flp_name(0));
    ok(bm_flp_up() >= 0 && bm_flp_at_root(), "back");
    bm_flp_eject(0); plug(NULL); idle();
}
int main(int c, char **v)
{
    if (c < 6) return 2;
    sd_img = fopen(v[1], "r+b");
    ok(!bm_fat_mount(0), "the card mounts");
    all(v[2], v[3]);                               /* FAT32 */
    all(v[4], v[5]);                               /* exFAT */
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
