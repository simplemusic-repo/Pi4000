/* ABM-BT 0.0.8: START, the paced SBC test tone, ACL credits, and a speaker that
 * calls while we page it. Real bm_bt.c with a made-up radio.
 * SPDX-License-Identifier: GPL-2.0-only */
#define ABM_BT_TEST_TONE 1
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


static uint8_t last[300]; static int lastn;
static unsigned media, in_radio, ops[0x3000];
static uint16_t seq0; static uint32_t ts0; static int first=1, gap_ok;
static unsigned tone_at;
static int tx(const uint8_t *b, int n)
{
    if (b[0]==1) { ops[(b[1]|b[2]<<8)&0x2fff]++; return 0; }
    assert(b[0]==2 && n<=309 && (b[3]|b[4]<<8)==n-5 && (b[5]|b[6]<<8)==n-9);
    in_radio++;
    if ((b[7]|b[8]<<8)!=0x241) { memcpy(last,b+9,n-9); lastn=n-9; return 0; }
    const uint8_t *p=b+9;
    assert(n-9==251 && p[0]==0x80 && p[1]==0x60 && p[12]==2);
    uint16_t s=(uint16_t)(p[2]<<8|p[3]); uint32_t ts=(uint32_t)p[4]<<24|p[5]<<16|p[6]<<8|p[7];
    if (!first) { assert(s==(uint16_t)(seq0+1)); assert(gap_ok ? ts>ts0 && !((ts-ts0)&255) : ts==ts0+256); }
    else { assert(ts==0); tone_at=0; }
    first=0; seq0=s; ts0=ts;
    for (int i=0;i<2;i++) {
        assert(p[13+i*119]==0x9c && p[14+i*119]==0xbd && p[15+i*119]==53);
        assert(!memcmp(p+13+i*119, av_tone+tone_at*119, 119)); tone_at=(tone_at+1)%64;
    }
    media++; return 0;
}
static void done(int h) { if (!in_radio) return; uint8_t e[7]={0x13,5,1,(uint8_t)h,0,(uint8_t)in_radio,0}; in_radio=0; on_event(e,7); }
static void answer(void)
{
    if (!cmd_wait) return;
    uint8_t s[6]={0x0f,4,0,1,(uint8_t)cmd_wait,(uint8_t)(cmd_wait>>8)}; on_event(s,6);
}
static void run(int n, int h) { while (n--) { ms++; bt_step(); done(h); answer(); } }
static void peer(int h, const uint8_t *p, int n)
{
    uint8_t b[40]={(uint8_t)h,0x20,(uint8_t)(n+4),0,(uint8_t)n,0,(uint8_t)av.lc,(uint8_t)(av.lc>>8)};
    memcpy(b+8,p,n); on_acl(b,n+8);
}
static uint8_t spk[6]={1,2,3,4,5,6};
static conn_t *opened(int h)          /* as the log of 0.0.7 ends: media channel OPEN */
{
    conn_t *c=conn_new(spk); assert(c);
    memset(&av,0,sizeof av); av.owner=c;
    c->audio=1; c->handle=(uint16_t)h; c->encrypted=1; c->audio_phase=AP_PROBE; c->audio_t=ms;
    av.phase=AV_READY; av.lc=0x40; av.rc=0x140; av.cfg=3; av.seid=1;
    av.media.state=AVM_OPEN; av.media.lc=0x42; av.media.rc=0x241; av.media.mtu=895; av.media.peer_seid=1;
    memcpy(av.media.format,(uint8_t[]){0x21,0x15,2,53},4); av.media.t=ms;
    audio_link_state=BT_LINK_READY; first=1; media=0; gap_ok=0; lastn=0;
    return c;
}
static void conn_done(int status, int h)
{
    uint8_t e[13]={3,11,(uint8_t)status,(uint8_t)h,0}; memcpy(e+5,spk,6); e[11]=1; on_event(e,13);
}
static void call_in(void)
{
    uint8_t e[12]={4,10}; memcpy(e+2,spk,6); e[8]=0x14; e[9]=0x04; e[10]=0x24; e[11]=1; on_event(e,12);
}
static conn_t *paging(void)
{
    bm_bt_audio_toggle(); run(3,0); ms+=AUDIO_ACL_LISTEN_MS; run(3,0);
    conn_t *c=conn_by_addr(spk); assert(c && c->audio_phase==AP_CONNECT && c->outgoing); return c;
}
int main(void)
{
    st=ST_READY; acl_mtu=300; acl_credits=acl_credits_max=8;
    memcpy(audio_key.addr,spk,6); strcpy(audio_key.name,"Speaker"); audio_key_valid=audio_key_saved=1;

    /* START after a short wait, nothing before the answer */
    conn_t *c=opened(11);
    run(290,11); assert(!lastn);
    run(20,11); assert(lastn==3 && (last[0]&15)==0 && last[1]==7 && last[2]==4 && av.media.state==AVM_STARTING);
    run(100,11); assert(!media);
    uint8_t ok[2]={(uint8_t)(last[0]|2),7}; peer(11,ok,2);
    assert(av.media.state==AVM_STREAMING);
    /* 60 seconds: 44100 samples a second, no drift, no skips */
    run(60000,11);
    unsigned want=(unsigned)((60000u+AV_LEAD_MS)*441/10/256);
    printf("packets in 60 s: %u, expected %u\n",media,want);
    assert(media>=want-1 && media<=want+1 && !av.media.skipped && av.media.low>=2);

    /* the radio reports nothing for 100 ms: two credits stay free, then it catches up */
    unsigned m=media;
    for (int i=0;i<100;i++) { ms++; bt_step(); assert(acl_credits>=2); }
    assert(media-m<=6); run(400,11);
    want=(unsigned)((60500u+AV_LEAD_MS)*441/10/256); assert(media>=want-1 && media<=want+1 && !av.media.skipped);
    /* and for a second: late sound is left out, not sent in a burst */
    gap_ok=1; for (int i=0;i<1000;i++) { ms++; bt_step(); } m=media; run(100,11);
    assert(av.media.skipped>100 && media-m<60);

    /* SUSPEND and START from the peer */
    uint8_t sus[3]={0x50,9,4}; run(3,11); peer(11,sus,3); m=media; run(1000,11);
    assert(last[0]==0x52 && last[1]==9 && media==m && av.media.state==AVM_OPEN);
    first=1; uint8_t sta[3]={0x60,7,4}; peer(11,sta,3); run(100,11);
    assert(last[0]==0x62 && media>m && av.media.state==AVM_STREAMING);
    peer(11,sta,3); run(5,11); assert(last[0]==0x63 && last[3]==0x31);

    /* packets still in the radio when the link goes: their credits come back */
    for (int i=0;i<50;i++) { ms++; bt_step(); }
    assert(acl_credits<8 && c->acl_out>0);
    uint8_t dis[6]={5,4,0,11,0,0x13}; on_event(dis,6); in_radio=0;
    assert(acl_credits==8 && !av.owner);

    /* START refused, START unanswered, a configuration the tone does not fit */
    opened(12); run(310,12); uint8_t no[4]={(uint8_t)(last[0]|3),7,4,0x31}; peer(12,no,4); run(9000,12);
    assert(!media && av.media.state==AVM_OPEN && av.media.hold); dis[3]=12; on_event(dis,6);
    opened(13); run(9000,13); assert(!media && av.media.hold && av.owner); dis[3]=13; on_event(dis,6);
    c=opened(14); av.media.format[0]=0x11; run(9000,14); assert(!media && !lastn && av.media.hold);
    dis[3]=14; on_event(dis,6); assert(!av.owner && acl_credits==8);

    /* the log of 0.0.7: it calls while we page it. Accept; our page ends 0b */
    c=paging(); unsigned acc=ops[0x0409], rej=ops[0x040a];
    call_in(); run(5,0); assert(ops[0x0409]==acc+1 && ops[0x040a]==rej && !c->outgoing);
    conn_done(0x0b,13); assert(c->used && av.owner==c);
    conn_done(0,15); assert(c->handle==15 && c->audio_phase==AP_AUTH);
    dis[3]=15; on_event(dis,6); assert(!av.owner); run(20,0);
    /* the other order: accepted first, our page's failure later */
    c=paging(); call_in(); run(5,0); conn_done(0,16); conn_done(0x0b,17);
    assert(c->used && c->handle==16); dis[3]=16; on_event(dis,6); run(20,0);
    /* both fail: over */
    c=paging(); call_in(); run(5,0); conn_done(0x0b,13); conn_done(0x0f,13);
    assert(!av.owner && !conn_by_addr(spk) && bm_bt_audio_link_state()==BT_LINK_FAILED);
    puts("Bluetooth audio stream: ok");
    return 0;
}
