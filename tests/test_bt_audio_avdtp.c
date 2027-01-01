/* ABM-BT: saved speaker reconnect, SDP and read-only AVDTP probe.
 * Real bm_bt.c with a made-up radio, as in test_v183_btpair.c.
 * SPDX-License-Identifier: GPL-2.0-only */
#define ABM_BT_TONE 0        /* signaling only; the stream has test_bt_audio_stream.c */
#define ABM_BT_TAKE_CALLS 0  /* calls it was not armed for have test_bt_audio_call.c */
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

static uint16_t sent[256];
static unsigned nsent, acl_sent;
static struct { uint16_t handle, cid; int n; uint8_t bytes[192]; } wire[256];
static int tx(const uint8_t *b, int n)
{
    if (b[0] == 2) {
        assert(acl_sent < sizeof wire / sizeof wire[0] && n >= 9 && n - 9 <= (int)sizeof wire[0].bytes);
        unsigned i = acl_sent++;
        wire[i].handle = (uint16_t)((b[1] | b[2] << 8) & 0x0fff);
        wire[i].cid = (uint16_t)(b[7] | b[8] << 8); wire[i].n = n - 9;
        memcpy(wire[i].bytes, b + 9, n - 9);
        acl_credits++; return 0;
    }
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
        if (op == 0x0401 || op == 0x0419 || op == 0x0405 || op == 0x040a || op == 0x0409 || op == 0x0411 || op == 0x0413 || op == 0x0406)
            ev(0x0f, s, 4);
        else ev(0x0e, c, 4);
    }
}

static uint8_t padaddr[] = { 9, 2, 3, 4, 5, 6 };
static uint8_t speaker[] = { 1, 2, 3, 4, 5, 6 };
static unsigned rd;
static const uint8_t *take(uint8_t h, uint16_t cid, int n)
{
    assert(rd < acl_sent && wire[rd].handle == h && wire[rd].cid == cid && wire[rd].n == n);
    return wire[rd++].bytes;
}
static void l2(uint8_t h, uint16_t cid, const uint8_t *p, int n)
{
    uint8_t b[128] = { h, 0x20, (uint8_t)(n + 4), 0, (uint8_t)n, 0,
                        (uint8_t)cid, (uint8_t)(cid >> 8) };
    assert(n >= 0 && n <= 120); memcpy(b + 8, p, n);
    on_acl(b, n + 8); run(5);
}
static void signal_in(uint8_t h, uint8_t code, uint8_t id, const uint8_t *p, int n)
{
    uint8_t b[64] = { code, id, (uint8_t)n, 0 };
    assert(n <= 60); memcpy(b + 4, p, n); l2(h, 1, b, n + 4);
}
static void auth(uint8_t h, uint8_t status)
{
    uint8_t b[3] = { status, h, 0 }; ev(6, b, sizeof b); run(5);
}
static void enc(uint8_t h, uint8_t status, uint8_t enable)
{
    uint8_t b[4] = { status, h, 0, enable }; ev(8, b, sizeof b); run(5);
}
static void gone(uint8_t h)
{
    uint8_t b[4] = { 0, h, 0, 0x13 }; ev(5, b, sizeof b); run(5);
    assert(!conn_by_handle(h) && !av.owner);
}
static conn_t *reconnect(uint8_t h)
{
    unsigned prev = count(0x0405), a = count(0x0411), k = count(0x040b);
    bm_bt_audio_toggle(); run(5);
    conn_t *c = conn_by_addr(speaker);
    assert(c && av.owner == c && c->audio && c->audio_phase == AP_LISTEN);
    assert(count(0x0405) == prev && bm_bt_audio_link_state() == BT_LINK_CONNECTING);
    ms += AUDIO_ACL_LISTEN_MS; run(5);
    assert(count(0x0405) == prev + 1 && c->audio_phase == AP_CONNECT);
    uint8_t b[11] = { 0, h, 0 };
    memcpy(b + 3, speaker, 6); b[9] = 1;
    ev(3, b, sizeof b); run(5);
    assert(count(0x0411) == a + 1 && c->audio_phase == AP_AUTH);
    ev(0x17, speaker, 6); run(5);
    assert(count(0x040b) == k + 1 && bm_bt_pads() == 1);
    return c;
}
static void channel(uint8_t h, uint16_t psm, uint16_t remote)
{
    const uint8_t *q = take(h, 1, 8);
    assert(q[0] == 2 && av_le16(q + 4) == psm);
    uint8_t id = q[1];
    uint16_t local = av_le16(q + 6);
    assert(local == av.lc);
    uint8_t r[8] = { 0 };
    av_put16(r, remote); av_put16(r + 2, local);
    av_put16(r + 4, 1); av_put16(r + 6, 2); /* authorization pending */
    signal_in(h, 3, id, r, 8); assert(rd == acl_sent);
    av_put16(r + 4, 0); av_put16(r + 6, 0);
    signal_in(h, 3, id, r, 8);
    q = take(h, 1, 12);
    assert(q[0] == 4 && av_le16(q + 4) == remote);
    uint8_t cfg = q[1];
    uint8_t cr[8] = { 0, 0, 0, 0, 1, 2, 0xa0, 2 };
    av_put16(cr, local);
    signal_in(h, 4, 17, cr, sizeof cr);
    q = take(h, 1, 10);
    assert(q[0] == 5 && q[1] == 17 && av_le16(q + 4) == remote && av_le16(q + 8) == 0);
    uint8_t ok[6] = { 0 }; av_put16(ok, local);
    signal_in(h, 5, cfg, ok, sizeof ok);
}
static void sdp_ok(uint8_t h)
{
    if (ABM_BT_DIRECT_AVDTP) {
        assert(av.phase == AV_SIG_CONN && bm_bt_audio_link_state() == BT_LINK_AVDTP);
        return;
    }
    channel(h, 1, 0x70);
    const uint8_t *p = take(h, 0x70, 13);
    const uint8_t search[] = { 0x35, 3, 0x19, 0x11, 0x0b, 0, 4, 0 };
    assert(p[0] == 2 && av_be16(p + 3) == 8 && !memcmp(p + 5, search, sizeof search));
    uint8_t r[] = { 3, p[1], p[2], 0, 9, 0, 1, 0, 1, 0, 1, 0, 7, 0 };
    l2(h, av.lc, r, sizeof r);
    p = take(h, 1, 8);
    assert(p[0] == 6 && av_le16(p + 4) == 0x70);
    uint8_t d[4]; memcpy(d, p + 4, 4); signal_in(h, 7, p[1], d, sizeof d);
    assert(bm_bt_audio_link_state() == BT_LINK_AVDTP && av.phase == AV_SIG_CONN);
}
static const uint8_t inc[4] = { 0x19, 0, 0x71, 0 };
static void incoming_config(uint8_t h, uint8_t id)
{
    const uint8_t *p = take(h, 1, 12);
    assert(p[0] == 3 && p[1] == id && av_le16(p + 4) == av.lc &&
           av_le16(p + 6) == 0x71 && av_le16(p + 8) == 0);
    uint16_t local = av.lc;
    p = take(h, 1, 12); assert(p[0] == 4 && av_le16(p + 4) == 0x71);
    uint8_t cfg = p[1], cr[4] = { 0 }, ok[6] = { 0 };
    av_put16(cr, local); av_put16(ok, local);
    signal_in(h, 4, 21, cr, sizeof cr);
    p = take(h, 1, 10); assert(p[0] == 5 && p[1] == 21 && av_le16(p + 8) == 0);
    signal_in(h, 5, cfg, ok, sizeof ok);
}
static void discover(uint8_t h)
{
    channel(h, 0x19, 0x71);
    const uint8_t *p = take(h, 0x71, 2);
    assert((p[0] & 15) == 0 && p[1] == 1);
    uint8_t own_label = p[0];
    /* Independently answer peer-initiated read-only commands even with our
       own Discover pending, including an identical transaction label. */
    uint8_t peer_disc[] = { own_label, 1 };
    l2(h, av.lc, peer_disc, sizeof peer_disc);
    const uint8_t *reply = take(h, 0x71, 4);
    assert(reply[0] == (own_label | 2) && reply[1] == 1 && reply[2] == 4 && reply[3] == 0);
    uint8_t peer_caps[] = { 0x70, 2, 4 };
    l2(h, av.lc, peer_caps, sizeof peer_caps);
    reply = take(h, 0x71, 12);
    const uint8_t expected[] = { 0x72, 2, 1, 0, 7, 6, 0, 0, 0x33, 0x15, 2, 53 };
    assert(!memcmp(reply, expected, sizeof expected));
    peer_caps[1] = 0x0c;
    l2(h, av.lc, peer_caps, sizeof peer_caps);
    reply = take(h, 0x71, 12); assert(reply[0] == 0x72 && reply[1] == 0x0c && !memcmp(reply + 2, expected + 2, 10));
    peer_caps[2] = 8; l2(h, av.lc, peer_caps, sizeof peer_caps);
    reply = take(h, 0x71, 3); assert(reply[0] == 0x73 && reply[2] == 0x12);
    l2(h, av.lc, peer_caps, 2);
    reply = take(h, 0x71, 3); assert(reply[0] == 0x73 && reply[2] == 0x11);
    uint8_t config[] = { 0x80, 3, 4, 8, 1, 0 };
    l2(h, av.lc, config, sizeof config);
    reply = take(h, 0x71, 4); assert(reply[0] == 0x83 && reply[1] == 3 && reply[3] == 0x31);
    assert(av.phase == AV_DISCOVER && (av.label << 4) == own_label);
    /* SEID 1: source, 2: in-use sink, 3 + 4: free audio sinks. */
    uint8_t r[] = { (uint8_t)(own_label | 2), 1, 4, 0, 10, 8, 12, 8, 16, 8 };
    l2(h, av.lc, r, sizeof r);
    assert(av.seid == 3 && av.phase == AV_CAPS);
}
int main(void)
{
    st = ST_READY;
    /* HCI Read Buffer Size: retain existing 300-byte effective cap. */
    cmd_wait=0x1005;
    uint8_t buffers[]={1,5,0x10,0,0xff,3,0,8,0,0,0};
    ev(0x0e,buffers,sizeof buffers);
    assert(acl_mtu==300 && acl_credits==8);
    assert(bm_bt_audio_link_state() == BT_LINK_NO_BOND);
    bm_bt_audio_toggle(); run(5); assert(!count(0x0405));
    nkeys = 1; memcpy(keys[0].addr, padaddr, 6); keys[0].type = 4;
    strcpy(keys[0].name, "Pad"); memset(keys[0].key, 0xab, 16);
    lkey_t original = keys[0];
    conn_t *pad = conn_new(padaddr); pad->handle = 11; pad->hello = 1;
    pad->ctl_l = 0x80; pad->ctl_r = 0x81; pad->ctl_cfg = 3;
    memcpy(audio_key.addr, speaker, 6); strcpy(audio_key.name, "Speaker");
    audio_key.type = 4; memset(audio_key.key, 0x5a, 16);
    audio_key_valid = 1; keys_save(); assert(audio_key_saved);

    conn_t *c = reconnect(12);
    auth(12, 0); acl_credits = 0; enc(12, 0, 1);
    assert(c->audio_phase == AP_PROBE && bm_bt_audio_link_state() == (ABM_BT_DIRECT_AVDTP ? BT_LINK_AVDTP : BT_LINK_SDP));
    assert(!acl_sent && av.qw - av.qr == 1);         /* no credit: do not drop request */
    uint8_t malformed_completed[]={2,12,0,4,0}; ev(0x13,malformed_completed,sizeof malformed_completed);
    assert(!acl_credits && !acl_sent);
    uint8_t completed[]={1,12,0,4,0}; ev(0x13,completed,sizeof completed); run(5);
    assert(acl_credits==4);
    sdp_ok(12); discover(12);

    /* Endpoint 3 advertises AAC, endpoint 4 advertises SBC. */
    const uint8_t *p = take(12, 0x71, 3);
    assert(p[1] == 2 && p[2] == 12);
    uint8_t aac[] = { (uint8_t)(p[0] | 2), 2, 1, 0, 7, 2, 0, 2 };
    l2(12, av.lc, aac, sizeof aac);
    p = take(12, 0x71, 3); assert(p[1] == 2 && p[2] == 16);
    uint8_t sbc[] = { (uint8_t)(p[0] | 2), 2, 1, 0, 7, 6, 0, 0, 0x3f, 0xff, 2, 53 };
    l2(12, av.lc, sbc, sizeof sbc);
    assert(bm_bt_audio_link_state() == BT_LINK_READY && av.seid == 4 && av.sbc[3] == 53);
    assert(c->audio_phase == AP_PROBE && av.phase == AV_READY && rd == acl_sent);
    assert(!count(0x0406) && audio_key_saved && bm_bt_pads() == 1 && pad->ctl_cfg == 3);
    /* Real peer-initiated stream configuration followed by OPEN and
       separate media channel. Never accept START before a data plane. */
    uint8_t open_cmd[]={0x70,6,4};
    l2(12,av.lc,open_cmd,sizeof open_cmd);
    p=take(12,0x71,3); assert(p[0]==0x73 && p[2]==0x31);
    uint8_t media_req[]={0x19,0,0x77,0};
    signal_in(12,2,41,media_req,4);
    p=take(12,1,12); assert(p[0]==3 && av_le16(p+8)==4);
    uint8_t set_cfg[]={0x30,3,4,16,1,0,7,6,0,0,0x31,0x15,2,53};
    l2(12,av.lc,set_cfg,sizeof set_cfg); /* dual frequency is invalid */
    p=take(12,0x71,4); assert(p[0]==0x33 && p[2]==7 && p[3]==0x29 && av.media.state==AVM_FREE);
    set_cfg[10]=0x21; set_cfg[13]=54; l2(12,av.lc,set_cfg,sizeof set_cfg);
    p=take(12,0x71,4); assert(p[3]==0x29 && av.media.state==AVM_FREE);
    set_cfg[13]=53; set_cfg[2]=8; l2(12,av.lc,set_cfg,sizeof set_cfg);
    p=take(12,0x71,4); assert(p[3]==0x12 && av.media.state==AVM_FREE);
    set_cfg[2]=4; set_cfg[3]=16; l2(12,av.lc,set_cfg,sizeof set_cfg);
    p=take(12,0x71,2); assert(p[0]==0x32 && p[1]==3 && av.media.state==AVM_CONFIGURED);
    assert(av.media.peer_seid==4 && !memcmp(av.media.format,set_cfg+10,4));
    l2(12,av.lc,set_cfg,sizeof set_cfg);
    p=take(12,0x71,4); assert(p[3]==0x13);
    uint8_t get_cfg[]={0x40,4,4}; l2(12,av.lc,get_cfg,sizeof get_cfg);
    p=take(12,0x71,12); assert(p[0]==0x42 && p[1]==4 && !memcmp(p+2,set_cfg+4,10));
    uint8_t in_use[]={0x50,1}; l2(12,av.lc,in_use,sizeof in_use);
    p=take(12,0x71,4); assert(p[0]==0x52 && p[2]==6); /* source in use */
    l2(12,av.lc,open_cmd,sizeof open_cmd);
    p=take(12,0x71,2); assert(p[0]==0x72 && p[1]==6 && av.media.state==AVM_OPENING);

    signal_in(12,2,42,media_req,4);
    p=take(12,1,12); assert(p[0]==3 && p[1]==42 && av_le16(p+8)==0 && av_le16(p+6)==0x77);
    uint16_t ml=av_le16(p+4);
    assert(ml==av.media.lc && ml!=av.lc && av.rc==0x71);
    p=take(12,1,12); uint8_t mid=p[1]; assert(p[0]==4 && av_le16(p+4)==0x77);
    uint8_t mc[8]={0,0,0,0,1,2,0x7f,3}; /* peer MTU 895 */
    av_put16(mc,ml); signal_in(12,4,43,mc,8);
    p=take(12,1,10); assert(p[0]==5 && p[1]==43 && av_le16(p+4)==0x77);
    uint8_t m_ok[6]={0}; av_put16(m_ok,ml);
    signal_in(12,5,mid,m_ok,sizeof m_ok);
    assert(av.media.state==AVM_OPEN && av.media.cfg==3 && av.media.mtu==895 && av.phase==AV_READY);
    uint8_t start_cmd[]={0x80,7,4};
    l2(12,av.lc,start_cmd,sizeof start_cmd);
    p=take(12,0x71,4); assert(p[0]==0x83 && p[1]==7 && p[2]==4 && p[3]==0x31 && av.media.state==AVM_OPEN);
    media_req[2]=0x78; signal_in(12,2,44,media_req,4);
    p=take(12,1,12); assert(p[0]==3 && av_le16(p+8)==4 && av.media.lc==ml);
    /* OPEN stays quiescent; no media traffic even after a minute. */
    ms += 60000; run(10); assert(!count(0x0406) && rd == acl_sent);
    uint8_t close_cmd[]={0x90,8,4}; l2(12,av.lc,close_cmd,sizeof close_cmd);
    p=take(12,0x71,2); assert(p[0]==0x92 && p[1]==8);
    p=take(12,1,8); assert(p[0]==6 && av_le16(p+4)==0x77 && av_le16(p+6)==ml);
    uint8_t close_media[4]; memcpy(close_media,p+4,4);
    signal_in(12,7,p[1],close_media,4);
    assert(av.media.state==AVM_FREE && !av.media.lc && av.phase==AV_READY);
    /* Reconfigure then abort while waiting for the media L2CAP channel. */
    set_cfg[10]=0x12; l2(12,av.lc,set_cfg,sizeof set_cfg); /* 48k stereo */
    p=take(12,0x71,2); assert(p[0]==0x32 && av.media.state==AVM_CONFIGURED);
    l2(12,av.lc,open_cmd,sizeof open_cmd); take(12,0x71,2);
    uint8_t abort_cmd[]={0xa0,10,4}; l2(12,av.lc,abort_cmd,sizeof abort_cmd);
    p=take(12,0x71,2); assert(p[0]==0xa2 && av.media.state==AVM_FREE);
    assert(rd==acl_sent && !count(0x0406));
    bm_bt_audio_toggle(); run(5);
    assert(count(0x0406) == 1 && bm_bt_audio_link_state() == BT_LINK_CLOSING);
    gone(12); assert(bm_bt_audio_link_state() == BT_LINK_IDLE);

    /* Explicit refusal, or missing SDP sink in the alternate build. */
    c = reconnect(13); auth(13, 0); enc(13, 0, 1);
    if (ABM_BT_DIRECT_AVDTP) {
        p = take(13, 1, 8); assert(av_le16(p + 4) == 0x19);
        uint8_t refusal[8] = { 0 }; av_put16(refusal + 2, av.lc); av_put16(refusal + 4, 4);
        signal_in(13, 3, p[1], refusal, sizeof refusal);
    } else {
        channel(13, 1, 0x70);
        p = take(13, 0x70, 13);
        uint8_t none[] = { 3, p[1], p[2], 0, 5, 0, 0, 0, 0, 0 };
        l2(13, av.lc, none, sizeof none);
    }
    assert(bm_bt_audio_link_state() == BT_LINK_FAILED && count(0x0406) == 2);
    gone(13);

    /* Rejected old key on reconnect must not erase the existing bond. */
    c = reconnect(14); auth(14, 5);
    assert(c->audio_phase == AP_CLOSE && audio_key_saved && key_find(speaker) == &audio_key);
    gone(14);

    /* Wrong transaction fragments cannot be mistaken for successful caps. */
    c = reconnect(15); auth(15, 0); enc(15, 0, 1);
    sdp_ok(15); channel(15, 0x19, 0x71);
    p = take(15, 0x71, 2);
    uint8_t fragment[] = { (uint8_t)(p[0] | 6), 2, 1, 0 };
    l2(15, av.lc, fragment, sizeof fragment);
    assert(bm_bt_audio_link_state() == BT_LINK_FAILED);
    gone(15);

    /* Initial L2CAP timeout cannot pin a connection slot. */
    c = reconnect(16); auth(16, 0); enc(16, 0, 1);
    take(16, 1, 8); ms += 11000; run(5);
    assert(c->audio_phase == AP_CLOSE && bm_bt_audio_link_state() == BT_LINK_FAILED);
    gone(16);

    /* Some radios report encryption before Authentication Complete. */
    c = reconnect(17);
    unsigned before_enc = count(0x0413);
    enc(17, 0, 1); assert(c->audio_phase == AP_AUTH && c->encrypted);
    auth(17, 0);
    assert(c->audio_phase == AP_PROBE && count(0x0413) == before_enc);
    take(17, 1, 8);
    bm_bt_audio_toggle(); run(5); gone(17);
    assert(bm_bt_audio_link_state() == BT_LINK_IDLE);

    /* Outgoing signaling pending; a peer request collides. When ours is
       refused, complete the peer request instead without a second channel. */
    c = reconnect(18); auth(18, 0); enc(18, 0, 1); sdp_ok(18);
    p = take(18, 1, 8); assert(av_le16(p + 4) == 0x19);
    uint8_t outgoing_id = p[1];
    uint16_t outgoing_lc = av.lc;
    signal_in(18, 2, 22, inc, sizeof inc);
    p = take(18, 1, 12); assert(p[0] == 3 && p[1] == 22 && av_le16(p + 8) == 1);
    uint8_t refused[8] = { 0 }; av_put16(refused + 2, outgoing_lc); av_put16(refused + 4, 4);
    signal_in(18, 3, outgoing_id, refused, sizeof refused);
    incoming_config(18, 22);
    p = take(18, 0x71, 2); assert(p[1] == 1);
    bm_bt_audio_toggle(); run(5); gone(18);

    /* AVDTP request during SDP is held pending until it closes. */
    if (!ABM_BT_DIRECT_AVDTP) {
        c = reconnect(19); auth(19, 0); enc(19, 0, 1);
        channel(19, 1, 0x70);
        p = take(19, 0x70, 13);
        uint8_t search_ok[] = { 3, p[1], p[2], 0, 9, 0, 1, 0, 1, 0, 1, 0, 7, 0 };
        signal_in(19, 2, 22, inc, sizeof inc);
        p = take(19, 1, 12); assert(p[0] == 3 && p[1] == 22 && av_le16(p + 8) == 1);
        assert(av.pending_rc == 0x71 && av.phase == AV_SDP_QUERY);
        l2(19, av.lc, search_ok, sizeof search_ok);
        p = take(19, 1, 8); assert(p[0] == 6);
        uint8_t close[4]; memcpy(close, p + 4, 4);
        signal_in(19, 7, p[1], close, sizeof close);
        incoming_config(19, 22);
        p = take(19, 0x71, 2); assert(p[1] == 1);
        assert(av.phase == AV_DISCOVER && !av.pending_rc);
        bm_bt_audio_toggle(); run(5); gone(19);
    }

    /* Peer-initiated ACL only during the menu-armed window. */
    uint8_t req[10] = { 1, 2, 3, 4, 5, 6, 0x14, 4, 0x24, 1 };
    unsigned rejects = count(0x040a), accepts = count(0x0409), pages = count(0x0405);
    ev(4, req, sizeof req); run(5);
    assert(count(0x040a) == rejects + 1 && !conn_by_addr(speaker));
    bm_bt_audio_toggle(); run(5);
    assert(av.owner && av.owner->audio_phase == AP_LISTEN);
    req[0] = 8; ev(4, req, sizeof req); run(5); req[0] = 1;
    assert(count(0x040a) == rejects + 2 && count(0x0409) == accepts);
    req[9] = 0; ev(4, req, sizeof req); run(5); req[9] = 1;
    assert(count(0x040a) == rejects + 3 && count(0x0409) == accepts);
    ev(4, req, sizeof req); run(5);
    c = conn_by_addr(speaker);
    assert(c && c->audio && c == av.owner && c->audio_phase == AP_CONNECT && !c->outgoing);
    assert(count(0x0409) == accepts + 1 && count(0x0405) == pages);
    uint8_t connected[11] = { 0, 20, 0 };
    memcpy(connected + 3, speaker, 6); connected[9] = 1;
    ev(3, connected, sizeof connected); run(5);
    assert(c->audio_phase == AP_AUTH);
    auth(20, 0); enc(20, 0, 1); sdp_ok(20); channel(20, 0x19, 0x71);
    p = take(20, 0x71, 2); assert(p[1] == 1);
    bm_bt_audio_toggle(); run(5); gone(20);
    assert(count(0x0405) == pages && bm_bt_audio_link_state() == BT_LINK_IDLE);

    /* Real Edifier ordering: AVDTP accepted, peer asks for SDP during
       configuration. Keep CIDs independent; send Discover AFTER SDP. */
    c = reconnect(21); auth(21, 0); enc(21, 0, 1); sdp_ok(21);
    p = take(21, 1, 8); assert(p[0]==2 && av_le16(p+4)==0x19);
    uint8_t c_rsp[8]={0}; av_put16(c_rsp,0x71); av_put16(c_rsp+2,av.lc);
    signal_in(21,3,p[1],c_rsp,8);
    p=take(21,1,12); uint8_t av_cfg_id=p[1];
    uint16_t av_local=av.lc;
    uint8_t conf[8]={0,0,0,0,1,2,0xa0,2};
    av_put16(conf,av_local); signal_in(21,4,30,conf,sizeof conf);
    p=take(21,1,10); assert(p[0]==5 && p[1]==30);
    uint8_t peer_sdp[4]={1,0,0x75,0};
    signal_in(21,2,31,peer_sdp,sizeof peer_sdp);
    p=take(21,1,12);
    assert(p[0]==3 && p[1]==31 && av_le16(p+8)==0 && av_le16(p+6)==0x75);
    uint16_t sdp_local=av_le16(p+4);
    assert(sdp_local==av.sdps.lc && sdp_local!=av_local && av.rc==0x71);
    p=take(21,1,12); uint8_t sdp_cfg_id=p[1];
    assert(p[0]==4 && av_le16(p+4)==0x75 && sdp_cfg_id!=av_cfg_id);
    uint8_t conf_ok[6]={0}; av_put16(conf_ok,av_local);
    signal_in(21,5,av_cfg_id,conf_ok,sizeof conf_ok);
    assert(av.phase==AV_DISCOVER && !av.discover_sent && rd==acl_sent);
    av_put16(conf,sdp_local); av_put16(conf+6,48);
    signal_in(21,4,32,conf,sizeof conf);
    p=take(21,1,10); assert(p[0]==5 && p[1]==32 && av_le16(p+4)==0x75);
    av_put16(conf_ok,sdp_local); signal_in(21,5,sdp_cfg_id,conf_ok,sizeof conf_ok);
    assert(av.sdps.cfg==3 && av.sdps.mtu==48 && av.cfg==3 && !av.discover_sent);

    /* A ServiceSearch handle alone does not release our Discover yet. */
    uint8_t first_search[]={2,0,1,0,8,0x35,3,0x19,0x11,0x0a,0,1,0};
    l2(21,sdp_local,first_search,sizeof first_search);
    p=take(21,0x75,14); assert(p[0]==3 && av_be16(p+5)==1 && !av.discover_sent && rd==acl_sent);

    /* ServiceSearchAttributeRequest for ALL Audio Source attributes,
       a small max count to force multiple continuation transactions. */
    uint8_t req_attr[22]={6,0,1,0,15,0x35,3,0x19,0x11,0x0a,0,20,
                          0x35,5,0x0a,0,0,0xff,0xff,0};
    uint8_t joined[128]; unsigned total=0, pieces=0;
    int req_len=20;
    do {
        l2(21,sdp_local,req_attr,req_len);
        assert(rd<acl_sent && wire[rd].n<=48 && wire[rd].n>=8);
        int n=wire[rd].n; p=take(21,0x75,n);
        assert(p[0]==7 && p[1]==req_attr[1] && p[2]==req_attr[2] && av_be16(p+3)==n-5);
        unsigned bytes=av_be16(p+5);
        assert(bytes<=20 && total+bytes<=sizeof joined && 7+bytes<(unsigned)n);
        memcpy(joined+total,p+7,bytes); total+=bytes; ++pieces;
        if (!p[7+bytes]) { assert(8+bytes==(unsigned)n); break; }
        assert(p[7+bytes]==2 && av_be16(p+8+bytes)==total && 10+bytes==(unsigned)n);
        assert(!av.discover_sent && rd==acl_sent);
        req_attr[4]=17; req_attr[19]=2; av_sdp_putbe(req_attr+20,total);
        ++req_attr[2]; req_len=22;
    } while (pieces<10);
    assert(pieces>1 && av.sdps.replied && av.discover_sent);
    const uint8_t expected_record[]={
        0x35,0x65,0x35,0x63,
        0x09,0,0,0x0a,0,1,0,0,
        0x09,0,1,0x35,3,0x19,0x11,0x0a,
        0x09,0,4,0x35,16,0x35,6,0x19,1,0,0x09,0,0x19,0x35,6,0x19,0,0x19,0x09,1,3,
        0x09,0,5,0x35,3,0x19,0x10,0x02,
        0x09,0,6,0x35,9,0x09,0x65,0x6e,0x09,0,0x6a,0x09,1,0,
        0x09,0,9,0x35,8,0x35,6,0x19,0x11,0x0d,0x09,1,3,
        0x09,1,0,0x25,16,'A','B','M',' ','A','u','d','i','o',' ','S','o','u','r','c','e',
        0x09,3,0x11,0x09,0,1
    };
    assert(total==sizeof expected_record && !memcmp(joined,expected_record,total));
    p=take(21,0x71,2); assert(p[1]==1);
    uint8_t disc_label=p[0]; assert(av.lc==av_local && rd==acl_sent);

    /* SDP ServiceSearch and ServiceAttribute; empty match for AVRCP.
       A stale continuation and malformed DataElements yield error PDUs. */
    uint8_t search_req[]={2,0,30,0,8,0x35,3,0x19,0x11,0x0a,0,1,0};
    l2(21,sdp_local,search_req,sizeof search_req);
    p=take(21,0x75,14);
    assert(p[0]==3 && av_be16(p+5)==1 && av_be16(p+7)==1 && av_sdp_be32(p+9)==0x10000 && !p[13]);
    search_req[9]=0x0c; ++search_req[2]; l2(21,sdp_local,search_req,sizeof search_req);
    p=take(21,0x75,10); assert(p[0]==3 && !av_be16(p+5) && !av_be16(p+7) && !p[9]);
    uint8_t attr_req[]={4,0,32,0,12,0,1,0,0,0,48,0x35,3,0x09,0,1,0};
    l2(21,sdp_local,attr_req,sizeof attr_req);
    p=take(21,0x75,18); assert(p[0]==5 && av_be16(p+5)==10);
    /* attribute list: seq length 8, AttrID 0001, UUID Audio Source */
    const uint8_t attr_expected[]={0x35,8,0x09,0,1,0x35,3,0x19,0x11,0x0a};
    assert(!memcmp(p+7,attr_expected,sizeof attr_expected) && !p[17]);
    req_attr[2]++; l2(21,sdp_local,req_attr,22);
    p=take(21,0x75,7); assert(p[0]==1 && av_be16(p+5)==5);

    /* Peer can use full Bluetooth UUIDs, and a single response larger
       than the previous 40-byte queue limit. */
    uint8_t uuid128[]={2,0,33,0,22,0x35,17,0x1c,0,0,0x11,0x0a,0,0,0x10,0,
                       0x80,0,0,0x80,0x5f,0x9b,0x34,0xfb,0,1,0};
    l2(21,sdp_local,uuid128,sizeof uuid128);
    p=take(21,0x75,14); assert(p[0]==3 && av_be16(p+5)==1);
    av_put16(conf+6,672); signal_in(21,4,34,conf,sizeof conf);
    p=take(21,1,10); assert(p[0]==5 && p[1]==34 && av.sdps.mtu==672);
    req_attr[2]++; req_attr[4]=15; req_attr[10]=0xff; req_attr[11]=0xff; req_attr[19]=0;
    l2(21,sdp_local,req_attr,20);
    p=take(21,0x75,(int)sizeof expected_record+8);
    assert(p[0]==7 && av_be16(p+5)==sizeof expected_record &&
           !memcmp(p+7,expected_record,sizeof expected_record) && p[sizeof expected_record+7]==0);
    search_req[6]=100; l2(21,sdp_local,search_req,sizeof search_req);
    p=take(21,0x75,7); assert(p[0]==1 && av_be16(p+5)==3);
    uint8_t sdp_close[4]; av_put16(sdp_close,sdp_local); av_put16(sdp_close+2,0x75);
    signal_in(21,6,33,sdp_close,4);
    p=take(21,1,8); assert(p[0]==7 && p[1]==33 && !av.sdps.lc && av.lc==av_local);
    uint8_t disc_reply[]={ (uint8_t)(disc_label|2),1,4,8 };
    l2(21,av_local,disc_reply,sizeof disc_reply);
    p=take(21,0x71,3); assert(p[1]==2 && p[2]==4);
    uint8_t cap_reply[]={ (uint8_t)(p[0]|2),2,1,0,7,6,0,0,0x33,0x15,2,53 };
    l2(21,av_local,cap_reply,sizeof cap_reply);
    assert(av.phase==AV_READY && bm_bt_audio_link_state()==BT_LINK_READY);
    bm_bt_audio_toggle(); run(5); gone(21);

    /* The other observed ordering: SDP arrives AFTER our Discover.
       Serve it without overwriting our AVDTP transaction or CID. */
    c=reconnect(22); auth(22,0); enc(22,0,1); sdp_ok(22); channel(22,0x19,0x71);
    p=take(22,0x71,2); disc_label=p[0]; av_local=av.lc;
    ms+=1900;
    signal_in(22,2,31,peer_sdp,sizeof peer_sdp);
    p=take(22,1,12); assert(p[0]==3 && av_le16(p+8)==0); sdp_local=av_le16(p+4);
    p=take(22,1,12); sdp_cfg_id=p[1];
    av_put16(conf,sdp_local); signal_in(22,4,32,conf,sizeof conf);
    p=take(22,1,10); assert(p[0]==5);
    av_put16(conf_ok,sdp_local); signal_in(22,5,sdp_cfg_id,conf_ok,sizeof conf_ok);
    l2(22,sdp_local,req_attr,20);
    p=take(22,0x75,(int)sizeof expected_record+8); assert(p[0]==7);
    assert(av.lc==av_local && av.phase==AV_DISCOVER && (av.label<<4)==disc_label && rd==acl_sent);
    disc_reply[0]=(uint8_t)(disc_label|2);
    l2(22,av_local,disc_reply,sizeof disc_reply);
    p=take(22,0x71,3); assert(p[1]==2);
    cap_reply[0]=(uint8_t)(p[0]|2);
    l2(22,av_local,cap_reply,sizeof cap_reply);
    assert(av.phase==AV_READY);
    set_cfg[3]=4; set_cfg[10]=0x21;
    l2(22,av.lc,set_cfg,sizeof set_cfg);
    p=take(22,0x71,2); assert(p[0]==0x32);
    l2(22,av.lc,open_cmd,sizeof open_cmd);
    p=take(22,0x71,2); assert(p[0]==0x72 && av.media.state==AVM_OPENING);
    ms+=11000; run(5);
    assert(c->audio_phase==AP_CLOSE && bm_bt_audio_link_state()==BT_LINK_FAILED && rd==acl_sent);
    gone(22);

    /* Cancel an armed window before paging, with no bogus HCI cancel. */
    pages=count(0x0405);
    unsigned cancels = count(0x0408);
    bm_bt_audio_toggle(); run(5); assert(av.owner && av.owner->audio_phase == AP_LISTEN);
    bm_bt_audio_toggle(); run(5);
    ms += AUDIO_ACL_LISTEN_MS; run(5);
    assert(!av.owner && !conn_by_addr(speaker) && count(0x0408) == cancels && count(0x0405) == pages);
    /* Incoming ACL can disappear before the controller acknowledges accept. */
    bm_bt_audio_toggle(); run(5);
    ev(4, req, sizeof req);
    uint8_t failed_accept[4] = { 0x0d, 1, 0x09, 0x04 };
    bt_step();
    assert(cmd_wait == 0x0409);
    ev(0x0f, failed_accept, sizeof failed_accept); run(5);
    assert(!av.owner && !conn_by_addr(speaker) && bm_bt_audio_link_state() == BT_LINK_FAILED);
    /* Untracked HCI disconnection is logged, not attached to any peer. */
    uint8_t orphan[4] = { 0, 0x45, 0, 0x16 }; ev(5, orphan, sizeof orphan);
    assert(rd == acl_sent);
    assert(nkeys == 1 && !memcmp(&keys[0], &original, sizeof original) &&
           audio_key_valid && audio_key_saved && bm_bt_pads() == 1);
    puts("Bluetooth audio SDP/AVDTP: ok");
    return 0;
}
