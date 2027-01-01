/* Separate Classic Audio/Video discovery; never pair these as HID devices.
 * Real bm_bt.c with a made-up radio, as in test_v183_btpair.c.
 * SPDX-License-Identifier: GPL-2.0-only */
#include <stdint.h>
static uint64_t now_ms(void);
static int tx(const uint8_t *b, int n);
#include "bm_bt_host.c"
#include <assert.h>
#include <stdio.h>

static uint64_t ms = 100000;
static uint64_t now_ms(void) { return ms; }
volatile int bm_pad_port1, bm_gpio_joy_mode;
uint32_t bm_pad_setup(uint32_t k, int kind, int first, uint32_t raw, uint16_t *j) { return raw; }
uint32_t bm_pad_map(uint32_t raw, int f, int *u, int *a) { *u = *a = 0; return raw; }
void aga_virtual_joy_set(int p, uint16_t j, int f) { }
void aga_virtual_pad_buttons(int p, uint32_t b) { }
void aga_virtual_pad_auto(int p, int h) { }
void bm_log_ev(int a, int b, int c, uint32_t d) { }
int bm_fat_find(const char *p, bm_file_t *f) { return 1; }
int bm_fat_rewrite(bm_file_t *f, const void *d, uint32_t n) { assert(0); return -1; }
int bm_fat_create(const char *d, const char *n, int s, bm_file_t *f) { assert(0); return -1; }
int bm_fat_read(const bm_file_t *f, void *d, uint32_t n) { return 0; }
int bm_dat_dir(void) { return 0; }
void emu68_serial_off(void) { }
int aga_fw_gpio_out(uint32_t g, uint32_t v) { return 0; }
int aga_fw_gpio_set(uint32_t g, uint32_t v) { return 0; }
uint32_t aga_fw_clock(uint32_t c) { return 0; }

static uint16_t sent[128];
static unsigned nsent, acl_sent;
static int tx(const uint8_t *b, int n)
{
    if (b[0] == 2) { acl_sent++; acl_credits++; return 0; }
    assert(b[0] == 1 && n >= 4 && nsent < sizeof sent / sizeof sent[0]);
    sent[nsent++] = (uint16_t)(b[1] | b[2] << 8);
    return 0;
}
static unsigned count(uint16_t op)
{
    unsigned n = 0;
    for (unsigned i = 0; i < nsent; i++) n += sent[i] == op;
    return n;
}
static void ev(uint8_t code, const uint8_t *p, int n)
{
    uint8_t e[260] = { code, (uint8_t)n };
    memcpy(e + 2, p, (size_t)n);
    on_event(e, n + 2);
}
static void run(int rounds)
{
    while (rounds--) {
        ms += 10;
        bt_step();
        if (!cmd_wait) continue;
        uint16_t op = cmd_wait;
        uint8_t s[4] = { 0, 1, (uint8_t)op, (uint8_t)(op >> 8) };
        uint8_t c[4] = { 1, (uint8_t)op, (uint8_t)(op >> 8), 0 };
        if (op == 0x0401 || op == 0x0419 || op == 0x0405 || op == 0x040a)
            ev(0x0f, s, 4);
        else ev(0x0e, c, 4);
    }
}
static void classic(uint8_t id, uint32_t cod, const char *name)
{
    /* Extended inquiry result: address, Class of Device and optional name. */
    uint8_t p[255] = { 1, id, 2, 3, 4, 5, 6, 1, 0,
                       (uint8_t)cod, (uint8_t)(cod >> 8), (uint8_t)(cod >> 16),
                       0, 0, 0xb0 };
    if (name) {
        size_t n = strlen(name);
        assert(n <= 31);
        p[15] = (uint8_t)(n + 1); p[16] = 9;
        memcpy(p + 17, name, n);
    }
    ev(0x2f, p, sizeof p);
}
static void inquiry_done(void) { uint8_t z = 0; ev(1, &z, 1); run(5); }
static void named(uint8_t id, const char *name)
{
    uint8_t p[255] = { 0, id, 2, 3, 4, 5, 6 };
    strcpy((char *)p + 7, name);
    ev(7, p, sizeof p);
    run(5);
}
static void no_audio_link(void)
{
    assert(!count(0x0405) && !count(0x0409) && !count(0x0411) && !acl_sent);
    assert(!nkeys && !keys_dirty && !pick_t);
    for (int i = 0; i < MAXCONN; i++) assert(!conns[i].used);
}

int main(void)
{
    st = ST_READY; le_ok = 1;
    bm_bt_scan_audio(); run(5);
    assert(scanning && scan_audio && count(0x0401) == 1);
    classic(1, 0x240414, "Speaker");
    classic(2, 0x240418, NULL);
    classic(3, 0x002508, "Controller");
    classic(4, 0x00020c, "Phone");
    classic(1, 0x240414, "Speaker");                 /* duplicate, same address */
    assert(nfound == 2 && bm_bt_found_audio(0) && bm_bt_found_audio(1));
    assert(!bm_bt_found_audio(-1) && !bm_bt_found_audio(2));
    inquiry_done();
    assert(!scanning && !le_phase && !count(0x200b) && !count(0x200c));
    assert(!strcmp(bm_bt_found_name(0), "Speaker") && count(0x0419) == 1);
    named(2, "Headphones");
    assert(!strcmp(bm_bt_found_name(1), "Headphones"));
    assert(!name_busy);

    /* A stale or direct menu action cannot send a Create Connection or HID. */
    bm_bt_pair(0); run(5); bm_bt_pair(1); run(5);
    no_audio_link();
    uint8_t request[10] = { 1, 2, 3, 4, 5, 6, 0x14, 0x04, 0x24, 1 };
    ev(4, request, sizeof request); run(5);
    assert(count(0x040a) == 1);                    /* unpaired speaker calls: refused */
    no_audio_link();

    /* Capacity and next scan: audio candidates do not fill the pad list. */
    bm_bt_scan_audio(); run(5);
    for (uint8_t i = 1; i < MAXDEV + 3; i++) classic(i, 0x240414, "Speaker");
    assert(nfound == MAXDEV);
    inquiry_done(); no_audio_link();
    bm_bt_scan(); run(5);
    assert(!scan_audio && !nfound);
    classic(1, 0x240414, "Speaker");
    classic(3, 0x002508, "Controller");
    assert(nfound == 1 && !bm_bt_found_audio(0));
    inquiry_done();
    assert(scanning && le_phase && le_scan == 2);
    /* Existing LE controller search may still produce a controller. */
    uint8_t leaddr[6] = { 8, 2, 3, 4, 5, 6 };
    const uint8_t adv[] = { 3, 0x19, 0xc4, 0x03 };
    le_here(0, 0, leaddr, adv, sizeof adv);
    assert(nfound == 2 && found[1].le && !bm_bt_found_audio(1));
    run(450);
    assert(!scanning && !le_phase);
    bm_bt_pair(0); run(5);
    assert(count(0x0405) == 1 && conn_by_addr(found[0].addr));

    puts("Bluetooth audio discovery: ok");
    return 0;
}
