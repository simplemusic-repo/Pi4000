/* Which USB sockets are the Amiga's (bm_usbown.h): the text of the setting,
 * what a board can do of it, the socket of a device - and bm-amiga.ini through
 * the real card_load() and "Save" of bm_cfg.c, on a made-up card.
 * SPDX-License-Identifier: MIT */
#include "bm_cfg_host.c"
#include <assert.h>
#include <stdio.h>

/* ---- the card: bm-amiga.ini, and a file for every settings file ---------- */
static char card[INI_CAP + 1]; static int saved;
enum { F_INI = 1, F_OTHER };
int bm_fat_find(const char *p, bm_file_t *f)
{
    memset(f, 0, sizeof *f);
    if (!strcmp(p, "amiga/dat/bm-amiga.ini")) { f->clus = F_INI; f->size = (uint32_t)strlen(card); return 0; }
    if (!strncmp(p, "amiga/config/", 13)) { f->clus = F_OTHER; return 0; }
    return -1;
}
int bm_fat_read(const bm_file_t *f, void *b, uint32_t m)
{
    if (f->clus != F_INI) return 0;
    if (m > f->size) m = f->size;
    memcpy(b, card, m); return (int)m;
}
int bm_fat_rewrite(bm_file_t *f, const void *d, uint32_t n)
{ if (f->clus == F_INI) { assert(n < sizeof card); memcpy(card, d, n); card[n] = 0; saved++; } return 0; }
int bm_fat_list(const char *p, int (*cb)(const bm_file_t *, void *), void *v) { (void)p; (void)cb; (void)v; return 0; }
int bm_fat_create(const char *d, const char *n, int dir, bm_file_t *f) { (void)d; (void)n; (void)dir; (void)f; return -1; }
int bm_fat_rename(const char *p, const char *d, const char *n) { (void)p; (void)d; (void)n; return -1; }
int bm_fat_mount(int n) { (void)n; return 0; }
int bm_fat_space(uint64_t *a, uint64_t *b) { *a = *b = 0; return 0; }
void bm_fat_invalidate(void) {}

/* ---- the rest of Pi4000 -------------------------------------------------- */
volatile int bm_lan_on = 1, bm_anet_lan, bm_bt_enable, bm_cd_auto, bm_follow_on, bm_log_want, bm_usb_auto, bm_rtg32;
volatile uint32_t bm_data_mb, bm_first_start_mb;
uint32_t frf_cpu_ips;
int aga_composite(void) { return 0; }
int aga_disk_drive_present(int d) { (void)d; return 0; }
int get_edid_block(uint32_t b, uint8_t *o) { (void)b; (void)o; return -1; }
void bm_rtc_boot(void) {}
void bm_pi_reboot(void) { assert(!"a restart"); }

/* a start with this bm-amiga.ini: the sockets asked for */
static uint32_t start(const char *ini)
{
    strcpy(card, ini); bm_usb_own_want = 0;
    card_load();
    return bm_usb_own_want;
}
/* Save, then the next start */
static uint32_t save(uint32_t want)
{
    static int disp[BMD_N];
    bm_usb_own_want = want; saved = 0;
    int r = bm_osd_save_restart(disp);
    if (r || !saved) { printf("save: %d\n", r); assert(0); }
    static char again[INI_CAP + 1]; strcpy(again, card);
    return start(again);
}

static void texts(void)
{
    static const struct { const char *s; uint32_t m; } t[] = {
        { "", 0 }, { "off", 0 }, { "none", 0 }, { "3", 4 }, { "3,4", 12 }, { "4,3", 12 }, { "3 4", 12 }, { " 1 ,\t2,", 3 },
        { "2,2,2", 2 }, { "1,2,3,4,5,6,7,8", 255 },
        { "eth", 256 }, { "ETH", 256 }, { "eth,1,2,3", 263 }, { "1 Eth 3", 261 }, { "eth,eth", 256 },
        /* a typing error: none at all, never a part of it */
        { "34", 0 }, { "0", 0 }, { "9", 0 }, { "3,9", 0 }, { "3,x", 0 }, { "3;4", 0 }, { "-1", 0 }, { "3,4off", 0 }, { "\xff", 0 },
        { "e", 0 }, { "et", 0 }, { "1,et", 0 }, { "ethe", 0 }, { "eth1", 0 }, { "1eth", 0 }, { "eth;1", 0 }, { "1,2,eht", 0 } };
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++)
        if (usbown_parse(t[i].s) != t[i].m) { printf("\"%s\": %x\n", t[i].s, usbown_parse(t[i].s)); assert(0); }
    char b[USBOWN_TEXT + 1];
    for (uint32_t m = 0; m < 512; m++) {
        b[USBOWN_TEXT] = 0x5a; usbown_text(m, b);
        assert(b[USBOWN_TEXT] == 0x5a && strlen(b) < USBOWN_TEXT && usbown_parse(b) == m);
    }
    usbown_text(0, b); assert(!strcmp(b, "off"));
    usbown_text(12, b); assert(!strcmp(b, "3,4"));
    usbown_text(256, b); assert(!strcmp(b, "eth"));
    usbown_text(511, b); assert(!strcmp(b, "1,2,3,4,5,6,7,8,eth"));
}

static void limits(void)
{
    assert(usbown_limit(12, 4, 1) == 12);
    assert(usbown_limit(15, 4, 1) == 14);                  /* all of them: socket 1 stays */
    assert(usbown_limit(255, 4, 1) == 14);                 /* those the board lacks do not count */
    assert(usbown_limit(0xf8, 3, 1) == 0);
    assert(usbown_limit(256 + 15, 4, 1) == 14);            /* with Ethernet too: a socket stays all the same */
    assert(usbown_limit(256, 4, 1) == 0 && usbown_limit(256 + 1, 1, 1) == 0 && usbown_limit(511, 8, 1) == 254);
    assert(usbown_limit(7, 3, 0) == 7);                    /* a keyboard of its own: all may go */
    assert(usbown_limit(1, 1, 1) == 0 && usbown_limit(1, 1, 0) == 1);
    assert(usbown_limit(255, 0, 1) == 0 && usbown_limit(255, -1, 0) == 0);
    assert(usbown_limit(255, 8, 0) == 255 && usbown_limit(255, 20, 0) == 255);
}

/* Made-up boards, not the numbers of a real one */
static void sockets(void)
{
    static const struct usbown_socket blue[4] = { { 1, 1, 3 }, { 1, 2, 2 }, { 1, 3, 0 }, { 1, 4, 0 } };
    assert(usbown_socket(blue, 4, 1, 0x3, 1) == 3);        /* straight in socket 3 */
    assert(usbown_socket(blue, 4, 1, 0x23, 2) == 3);       /* on a hub's port 2 in it */
    assert(usbown_socket(blue, 4, 1, 0x123, 3) == 3);      /* and one more hub */
    assert(usbown_socket(blue, 4, 1, 0x32, 2) == 2);       /* the lowest four bits count, not the others */
    assert(usbown_socket(blue, 4, 3, 0, 0) == 1);          /* USB 3: both sides are the one socket */
    assert(usbown_socket(blue, 4, 1, 0x1, 1) == 1);
    assert(usbown_socket(blue, 4, 2, 0, 0) == 2);
    assert(usbown_socket(blue, 4, 1, 0, 0) == 0);          /* the hub on the board */
    assert(usbown_socket(blue, 4, 0, 0, 0) == 0);          /* "no USB 3 side" is no port 0 */
    assert(usbown_socket(blue, 4, 1, 0x5, 1) == 0 && usbown_socket(blue, 4, 4, 0, 0) == 0);
    assert(usbown_socket(0, 0, 1, 0x1, 1) == 0);           /* a board not known */
    /* something soldered on is on the hub too, and in no socket */
    static const struct usbown_socket plain[4] = { { 1, 2, 0 }, { 1, 3, 0 }, { 1, 4, 0 }, { 1, 5, 0 } };
    assert(usbown_socket(plain, 4, 1, 0x1, 1) == 0 && usbown_socket(plain, 4, 1, 0x2, 1) == 1 && usbown_socket(plain, 4, 1, 0x5, 1) == 4);
}

static void ini(void)
{
    /* a machine to save, running as it is set: Save has nothing to restart for */
    assert(add_cfg("A4000.uae", "", 0) >= 0); sel_cfg = cur_cfg = 0;
    assert(start("lang=en\n") == 0);                       /* a card from before: as it was */
    assert(start("lang=en\nusbamiga=off\n") == 0);
    assert(start("usbauto=on\r\nusbamiga=3,4\r\nlog=off\r\n") == 12 && bm_usb_auto && !bm_log_want);
    assert(start("; usbamiga=2\nusbamiga = 1\n") == 1);    /* a comment is none */
    assert(start("usbamiga=3 and 4\n") == 0);
    assert(start("usbamiga=eth,1,2,3\r\n") == 263);
    assert(save(263) == 263 && strstr(card, "usbamiga=1,2,3,eth\r\n"));
    assert(save(511) == 511);                              /* the longest there is */
    start("lang=en\r\nmine=kept\r\nusbauto=on\r\nusbamiga=2\r\n");
    assert(save(12) == 12 && strstr(card, "usbamiga=3,4\r\n") && !strstr(card, "usbamiga=2"));
    assert(strstr(card, "mine=kept\r\n") && strstr(card, "usbauto=on\r\n"));
    assert(save(0) == 0 && strstr(card, "usbamiga=off\r\n"));
    start("lang=en\n");
    assert(save(0) == 0 && save(1) == 1 && strstr(card, "usbamiga=1\n"));
}

int main(void)
{
    texts(); limits(); sockets(); ini();
    puts("USB sockets for the Amiga: ok");
    return 0;
}
