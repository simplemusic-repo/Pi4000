/* Pi4000 v1.57: the drive USB0: on the kernel side (bm_hd.c + the stick's
   own FAT, bm_fat_usb.c), as the 68k handler and the F11 menu use it:
   mount, read, eject, pull, change, auto mount, an Amiga reset. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include "../../../machine/arm/bm_fat.h"
#include "../../../machine/arm/bm_fat_usb.h"
#include "../../../machine/arm/bm_hd.h"
#include "../../../machine/arm/bm_usb.h"
extern FILE *sd_img;
void *tlsf;
uintptr_t vid_base; uint32_t vid_memory;
void bm_anet_attach(volatile struct bmhd_net *n) { (void)n; }
void bm_sock_attach(volatile struct bmhd_sock *n) { (void)n; }
int bm_anet_ready(void) { return 1; }
int bm_cpu_speed_get(int *pending) { if (pending) *pending = 0; return 0; }
unsigned bm_chip_state;
void frf_speed_kick(void) { }
uint32_t frf_card_lo, frf_card_size;
int bm_cpu_speed_set(int i) { (void)i; return 0; }
int bm_net_state(void) { return 0; }
int bm_boot_ntsc; uint32_t bm_boot_fakeid;
int bm_net_undecided(void) { return 0; }
int bm_net_ip(char *out) { (void)out; return 0; }
int ufat_create(const char *dir, const char *name, int is_dir, bm_file_t *out);
int ufat_write_at(bm_file_t *f, uint64_t off, const void *data, uint32_t len);

/* ---- the stick (what bm_xhci.c gives on the Pi) --------------------------- */
volatile struct bm_usb_stick bm_usb;
volatile int bm_usb_host = 1;
static FILE *stick; static int stick_fail, allow_write, nreads;
int bm_usb_io(uint32_t gen, uint32_t lba, uint32_t n, void *buf, int wr)
{
    if (gen && gen != bm_usb.gen) return -1;
    if (bm_usb.state != BM_USB_READY || !stick || stick_fail) return -1;
    if (wr && !allow_write) return -1;
    if (fseeko(stick, (off_t)lba * 512, SEEK_SET)) return -1;
    nreads++;
    if (wr) return fwrite(buf, 512, n, stick) == n ? 0 : -2;
    return fread(buf, 512, n, stick) == n ? 0 : -2;
}
static void plug(const char *img)
{
    if (stick) fclose(stick);
    stick = img ? fopen(img, "r+b") : NULL;
    if (stick) { fseeko(stick, 0, SEEK_END); bm_usb.blocks = (uint32_t)(ftello(stick) / 512); }
    else bm_usb.blocks = 0;
    bm_usb.state = stick ? BM_USB_READY : BM_USB_NONE;
    strcpy((char *)bm_usb.name, stick ? "SanDisk Cruzer Blade" : "");
    bm_usb.gen += 3;
}

static volatile struct bmhd_shared *pg;
static int fails, checks;
static void ok(int c, const char *w) { checks++; if (!c) { fails++; printf("FAIL: %s\n", w); } else printf("ok   %s\n", w); }
static void on_alarm(int s) { (void)s; puts("HANG"); _exit(3); }
static int32_t req(uint32_t cmd, uint32_t unit, uint32_t lba, uint32_t count, uint32_t arg, const char *name)
{
    pg->cmd = cmd; pg->unit = unit; pg->lba = lba; pg->count = count; pg->arg = arg;
    if (name) { size_t n = strlen(name); memcpy((void *)pg->data, name, n + 1); }
    pg->seq++;
    pg->state = BMHD_REQ;
    alarm(5); bm_hd_service(); alarm(0);
    if (pg->state != BMHD_DONE && pg->state != BMHD_ERROR) { printf("no answer\n"); exit(4); }
    return (int32_t)pg->result;
}
static void idle(void) { pg->state = BMHD_IDLE; bm_hd_service(); }
static uint32_t U(void) { return BMHD_USB_UNIT | (pg->usb.mgen << 8); }
/* v1.63, issue #43: the CD drive's requests are its own, with and without a stick */
static int cd_ok(void)
{
    for (uint32_t l = 16; l < 100; l += 27) {
        memset((void *)pg->data, 0xee, 4096);
        if (req(BMHD_CD_READ, BMHD_CD_UNIT, l, 1, 0, NULL) != 1 || pg->state != BMHD_DONE) return 0;
        for (int i = 0; i < 2048; i++) if (pg->data[i] != (uint8_t)l) return 0;
    }
    return req(BMHD_CD_READ, BMHD_CD_UNIT, 100, 1, 0, NULL) < 0 && pg->state == BMHD_ERROR;   /* past its end */
}
static int has_entry(uint32_t key, const char *want)
{
    for (uint32_t i = 0; i < 100; i++) {
        if (req(BMHD_FS_NEXT, U(), key, i, 0, NULL) < 0) return 0;
        if (!strcmp((const char *)((volatile struct bmhd_fsinfo *)pg->data)->name, want)) return 1;
    }
    return 0;
}
static int read_all(const char *path, const uint8_t *want, uint32_t size)
{
    int32_t root = req(BMHD_FS_LOOKUP, U(), 0, 0, 0, "");
    int32_t k = req(BMHD_FS_LOOKUP, U(), (uint32_t)root, 0, 0, path);
    if (k <= 0) { printf("  lookup %s -> %d\n", path, k); return 0; }
    if (((volatile struct bmhd_fsinfo *)pg->data)->size != size) { printf("  size %u\n", ((volatile struct bmhd_fsinfo *)pg->data)->size); return 0; }
    uint32_t off = 0;
    static uint8_t got[1 << 20];
    while (off < size) {
        uint32_t n = size - off > 32768 ? 32768 : size - off;
        int32_t g = req(BMHD_FS_READ, U(), (uint32_t)k, n, off, NULL);
        if (g <= 0) { printf("  read @%u -> %d\n", off, g); return 0; }
        memcpy(got + off, (const void *)pg->data, (size_t)g); off += (uint32_t)g;
    }
    return !memcmp(got, want, size);
}

int main(int argc, char **argv)
{
    if (argc < 5) return 2;                          /* sd.img fat32.img exfat.img empty.img + data file */
    signal(SIGALRM, on_alarm);
    sd_img = fopen(argv[1], "r+b");
    static uint8_t game[300000], ex[200000];
    FILE *g = fopen(argv[5], "rb"); fread(game, 1, sizeof game, g); fclose(g);
    for (uint32_t i = 0; i < sizeof ex; i++) ex[i] = (uint8_t)(i * 31 + 5);
    /* the exFAT stick's files: written through the stick's own FAT */
    plug(argv[3]); allow_write = 1;
    { int r = ufat_mount(0); bm_file_t f, d;
      ok(r == 0, "exFAT stick with a partition table mounts (test setup)");
      ufat_create("", "Spiele", 1, &d); ufat_create("Spiele", "Turrican.lha", 0, &f); ufat_write_at(&f, 0, ex, sizeof ex); }
    allow_write = 0; plug(NULL);

    ok(bm_fat_mount(0) == 0, "the card mounts (test setup)");
    bm_cd_boot("cdimage0=amiga/iso/test.iso,image\n");
    bm_hd_boot("");
    bm_hd_map(0, 0);
    extern volatile struct bmhd_shared *bm_hd_test_page(void);
    pg = bm_hd_test_page();
    ok(pg->usb.present == 1 && pg->usb.mounted == 0 && !strcmp((const char *)pg->usb.ui.dosname, "USB0"), "page: USB0 there, nothing mounted");
    ok(__builtin_offsetof(struct bmhd_shared, usb) == 0x1a4 && __builtin_offsetof(struct bmhd_shared, data) == 0x200, "page layout: usb at 0x1a4, data still at 0x200");
    ok(req(BMHD_FS_LOOKUP, BMHD_USB_UNIT | (pg->usb.mgen << 8), 0, 0, 0, "") == -226, "no stick: ERROR_NO_DISK");
    ok(cd_ok(), "CD0 reads its disc, no stick in");

    plug(argv[2]); idle();
    ok(bm_usbd_state() == BM_USBD_IN && pg->usb.mounted == 0, "stick in, usbauto off: not mounted by itself");
    ok(bm_usbd_mb() == 64, "menu: 64 MB");
    bm_usbd_mount(); idle();
    ok(bm_usbd_state() == BM_USBD_MOUNTED && pg->usb.mounted == 1, "menu Mount: mounted");
    ok(!strcmp((const char *)pg->usb.ui.volname, "MYSTICK") && !strcmp(bm_usbd_label(), "MYSTICK"), "volume name = the stick's label");
    ok(pg->usb.ui.readonly == 1, "read-only");
    int32_t root = req(BMHD_FS_LOOKUP, U(), 0, 0, 0, "");
    ok(root > 0 && ((volatile struct bmhd_fsinfo *)pg->data)->type == 3, "root of a FAT32 superfloppy");
    ok(has_entry((uint32_t)root, "readme.txt") && has_entry((uint32_t)root, "Games"), "root listing");
    ok(read_all("Games/game.lha", game, sizeof game), "Games/game.lha: 300000 bytes, all equal");
    ok(read_all("USB0:readme.txt", (const uint8_t *)"Hello from the stick\n", 21), "readme.txt through the device name");
    ok(req(BMHD_FS_INFO, U(), 0, 0, 0, NULL) == 0 && ((uint32_t *)(void *)pg->data)[0] > 100000, "INFO: the stick's size");
    ok(req(BMHD_FS_CREATE, U(), (uint32_t)root, 0, 0, "new.txt") == -214, "writing: write protected");
    uint32_t oldU = U();
    int32_t k = req(BMHD_FS_LOOKUP, U(), (uint32_t)root, 0, 0, "readme.txt");
    bm_usbd_eject(); idle();
    ok(pg->usb.mounted == 0 && bm_usbd_state() == BM_USBD_IN, "menu Eject: not mounted, stick still in");
    ok(req(BMHD_FS_READ, oldU, (uint32_t)k, 100, 0, NULL) == -226, "a file handle from before the eject: no disk");
    bm_usbd_mount(); idle();
    ok(pg->usb.mounted == 1 && U() != oldU, "mounted again: a new mount number");
    ok(req(BMHD_FS_READ, U(), (uint32_t)k, 100, 0, NULL) < 0, "an old key on the new mount: refused");
    ok(read_all("readme.txt", (const uint8_t *)"Hello from the stick\n", 21), "and new lookups work");
    /* pulled without ejecting */
    plug(NULL); idle();
    ok(pg->usb.mounted == 0 && bm_usbd_state() == BM_USBD_NONE, "pulled: ejected by itself");
    ok(req(BMHD_FS_LOOKUP, U(), 0, 0, 0, "") == -226, "after pulling: no disk");
    /* automatic */
    bm_usb_auto = 1;
    plug(argv[3]); idle();
    ok(pg->usb.mounted == 1 && !strcmp((const char *)pg->usb.ui.volname, "EXSTICK"), "usbauto=on: plugged in, mounted (exFAT, label EXSTICK)");
    ok(read_all("Spiele/Turrican.lha", ex, sizeof ex), "exFAT: Spiele/Turrican.lha, all equal");
    ok(cd_ok(), "CD0 reads its disc, a stick mounted");
    ok(read_all("Spiele/Turrican.lha", ex, sizeof ex), "... and the stick still reads");
    /* changed for another stick, quickly */
    uint32_t before = U();
    plug(argv[2]); idle();
    ok(pg->usb.mounted == 1 && U() != before && !strcmp((const char *)pg->usb.ui.volname, "MYSTICK"), "stick changed: the new one, new mount number");
    /* the Amiga resets while it is mounted */
    uint32_t mg = pg->usb.mgen;
    bm_hd_map(0, 0); pg = bm_hd_test_page();
    ok(pg->usb.mounted == 1 && pg->usb.mgen == mg && !strcmp((const char *)pg->usb.ui.volname, "MYSTICK"), "Amiga reset: still mounted on the new page");
    /* a stick that stops answering */
    stick_fail = 1;
    root = req(BMHD_FS_LOOKUP, U(), 0, 0, 0, "");
    ok(req(BMHD_FS_LOOKUP, U(), (uint32_t)root, 0, 0, "Games/game.lha") < 0, "a stick that fails: errors, no hang");
    stick_fail = 0;
    /* no file system */
    bm_usb_auto = 0;
    plug(argv[4]); idle();
    bm_usbd_mount(); idle();
    ok(bm_usbd_state() == BM_USBD_NOFS && pg->usb.mounted == 0, "a stick without FAT32/exFAT: shown as such, not mounted");
    plug(argv[2]); idle();
    ok(bm_usbd_state() == BM_USBD_IN, "the next stick: fine again");
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
