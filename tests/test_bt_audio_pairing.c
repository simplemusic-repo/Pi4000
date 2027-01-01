/* Classic audio pairing: authenticate, encrypt, persist separately, disconnect.
 * Real bm_bt.c with a made-up radio, as in test_v183_btpair.c.
 * SPDX-License-Identifier: GPL-2.0-only */
#define ABM_BT_TAKE_CALLS 0  /* unasked calls have test_bt_audio_call.c */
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
static char card[2048];
static unsigned cardn;
static int write_fail;
int bm_fat_find(const char *p, bm_file_t *f) { f->size = cardn; f->is_dir = 0; return !cardn; }
int bm_fat_rewrite(bm_file_t *f, const void *d, uint32_t n) {
    if (write_fail) return -1;
    assert(n < sizeof card); memcpy(card, d, n); card[n] = 0; cardn = n; return 0;
}
int bm_fat_create(const char *d, const char *n, int s, bm_file_t *f) { f->size = 0; f->is_dir = 0; return 0; }
int bm_fat_read(const bm_file_t *f, void *d, uint32_t n) {
    assert(n <= cardn); memcpy(d, card, n); return n;
}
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
        if (op == 0x0401 || op == 0x0419 || op == 0x0405 || op == 0x040a || op == 0x0411 || op == 0x0413 || op == 0x0406)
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

static uint8_t padaddr[] = { 9, 2, 3, 4, 5, 6 };
static uint8_t speaker[] = { 1, 2, 3, 4, 5, 6 };
static uint8_t second[] = { 2, 2, 3, 4, 5, 6 };
static conn_t *start(int i, uint8_t handle)
{
    unsigned before = count(0x0405), auth = count(0x0411);
    bm_bt_pair_audio(i); run(5);
    assert(count(0x0405) == before + 1);
    conn_t *c = conn_by_addr(found[i].addr);
    assert(c && c->audio && c->audio_phase == AP_CONNECT);
    assert(bm_bt_found_audio_state(i) == BT_AUDIO_BUSY);
    uint8_t p[11] = { 0, handle, 0 };
    memcpy(p + 3, found[i].addr, 6); p[9] = 1;
    ev(3, p, sizeof p); run(5);
    assert(c->handle == handle && c->audio_phase == AP_AUTH && count(0x0411) == auth + 1);
    assert(bm_bt_pads() == 1 && !acl_sent);
    return c;
}
static void notify_key(const uint8_t *addr, uint8_t val)
{
    uint8_t p[23] = { 0 };
    memcpy(p, addr, 6); memset(p + 6, val, 16); p[22] = 4;
    ev(0x18, p, sizeof p); run(5);
}
static void auth(uint8_t h, uint8_t status)
{
    uint8_t p[] = { status, h, 0 }; ev(6, p, sizeof p); run(5);
}
static void enc(uint8_t h, uint8_t status, uint8_t enabled)
{
    uint8_t p[] = { status, h, 0, enabled }; ev(8, p, sizeof p); run(5);
}
static void gone(uint8_t h)
{
    uint8_t p[] = { 0, h, 0, 0x13 }; ev(5, p, sizeof p); run(5);
    assert(!conn_by_handle(h));
}
int main(void)
{
    st = ST_READY;
    nkeys = 1;
    memcpy(keys[0].addr, padaddr, 6); memset(keys[0].key, 0xab, 16);
    keys[0].type = 4; strcpy(keys[0].name, "Pad");
    lkey_t original = keys[0];
    conn_t *pad = conn_new(padaddr); pad->handle = 11; pad->hello = 1;
    keys_save();
    bm_bt_scan_audio(); run(5);
    classic(1, 0x240414, "Speaker");
    classic(2, 0x240418, "Headphones");
    inquiry_done();
    assert(nfound == 2 && !name_busy);
    conn_t *c = start(0, 12);
    notify_key(speaker, 0x5a);
    assert(c->audio_have_key && !audio_key_valid && !strstr(card, "AUDIO "));
    auth(12, 0);
    assert(count(0x0413) == 1 && c->audio_phase == AP_ENCRYPT && !audio_key_valid);
    enc(12, 0, 1);
    assert(c->audio_phase == AP_CLOSE && count(0x0406) == 1);
    assert(audio_key_valid && audio_key_saved && audio_key.key[0] == 0x5a);
    assert(bm_bt_found_audio_state(0) == BT_AUDIO_SAVED && strstr(card, "AUDIO "));
    assert(nkeys == 1 && !memcmp(&keys[0], &original, sizeof original));
    assert(!acl_sent && bm_bt_pads() == 1 && bm_bt_paired() == 2);
    gone(12);
    nkeys = 0; memset(keys, 0, sizeof keys);
    keys_load();
    assert(nkeys == 1 && !memcmp(&keys[0], &original, sizeof original));
    assert(audio_key_valid && audio_key_saved && key_find(speaker) == &audio_key);

    /* A saved speaker is not an incoming HID device. */
    uint8_t request[10] = { 1, 2, 3, 4, 5, 6, 0x14, 0x04, 0x24, 1 };
    ev(4, request, sizeof request); run(5);
    assert(count(0x040a) == 1 && !conn_by_addr(speaker));
    c = start(0, 13);
    ev(0x17, speaker, 6); run(5);
    assert(count(0x040b) == 1);
    auth(13, 0); enc(13, 0, 1);
    assert(c->audio_phase == AP_CLOSE && audio_key_saved);
    gone(13);

    /* Failure must not replace the previous bond or touch the controller. */
    c = start(1, 14); notify_key(second, 0x33); auth(14, 0); enc(14, 5, 0);
    assert(bm_bt_found_audio_state(1) == BT_AUDIO_FAILED);
    assert(audio_key_saved && key_find(speaker) == &audio_key && !key_find(second));
    gone(14);
    notify_key(second, 0x44);      /* late event cannot become a controller bond */
    assert(nkeys == 1 && !key_find(second));

    /* Timeout cancels the outstanding page, then frees the unused slot. */
    bm_bt_pair_audio(1); run(5); assert(conn_by_addr(second));
    ms += 21000; run(5);
    assert(count(0x0408) == 1 && bm_bt_found_audio_state(1) == BT_AUDIO_FAILED);
    ms += 5100; run(5); assert(!conn_by_addr(second));

    /* Encryption may precede the key notification. Report storage errors
       separately; a later successful retry writes the bond. */
    c = start(1, 15); auth(15, 0); enc(15, 0, 1);
    assert(c->audio_phase == AP_ENCRYPT && key_find(speaker) == &audio_key);
    write_fail = 1; notify_key(second, 0x33);
    assert(c->audio_phase == AP_CLOSE && audio_key_valid && !audio_key_saved);
    assert(bm_bt_found_audio_state(1) == BT_AUDIO_UNSAVED && strstr(card, "Speaker"));
    gone(15);
    write_fail = 0; c = start(1, 16); auth(16, 0); enc(16, 0, 1);
    assert(audio_key_saved && bm_bt_found_audio_state(1) == BT_AUDIO_SAVED);
    gone(16);
    assert(strstr(card, "Headphones") && !strstr(card, "Speaker") && !acl_sent);
    assert(nkeys == 1 && !memcmp(&keys[0], &original, sizeof original));
    bm_bt_forget(); run(5);
    assert(!nkeys && !audio_key_valid && !strstr(card, "AUDIO "));
    puts("Bluetooth audio pairing: ok");
    return 0;
}
