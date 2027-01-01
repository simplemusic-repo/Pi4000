/* ABM-BT 0.1.0: the saved speaker calls by itself (the Pi was restarted under it).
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


static unsigned ops[0x3000]; static int in_radio;
static struct { int cid,n; uint8_t d[300]; } w[64]; static unsigned nw, rd;
static int tx(const uint8_t *b, int n)
{
    if (b[0]==1) { ops[(b[1]|b[2]<<8)&0x2fff]++; return 0; }
    in_radio++;
    if ((b[7]|b[8]<<8)==0x241) return 0;
    assert(nw<64); w[nw].cid=b[7]|b[8]<<8; w[nw].n=n-9; memcpy(w[nw++].d,b+9,(size_t)(n-9)); return 0;
}
static uint8_t spk[6]={1,2,3,4,5,6};
static int H;
static void run(int n)
{
    while (n--) {
        ms++; bt_step();
        if (cmd_wait) { uint8_t s[6]={0x0f,4,0,1,(uint8_t)cmd_wait,(uint8_t)(cmd_wait>>8)}; on_event(s,6); }
        if (in_radio) { uint8_t e[7]={0x13,5,1,(uint8_t)H,0,(uint8_t)in_radio,0}; in_radio=0; on_event(e,7); }
    }
}
static void l2(int cid,const uint8_t *p,int n)
{
    uint8_t b[80]={(uint8_t)H,0x20,(uint8_t)(n+4),0,(uint8_t)n,0,(uint8_t)cid,(uint8_t)(cid>>8)};
    memcpy(b+8,p,(size_t)n); on_acl(b,n+8); run(5);
}
static const uint8_t *got(int cid,int n) { assert(rd<nw && w[rd].cid==cid && w[rd].n==n); return w[rd++].d; }
static void call_in(const uint8_t *a) { uint8_t e[12]={4,10}; memcpy(e+2,a,6); e[8]=0x14; e[9]=4; e[10]=0x24; e[11]=1; on_event(e,12); run(5); }
static void up(int h) { uint8_t e[13]={3,11,0,(uint8_t)h,0}; memcpy(e+5,spk,6); e[11]=1; H=h; on_event(e,13); run(5); }
static void authd(int st) { uint8_t e[5]={6,3,(uint8_t)st,(uint8_t)H,0}; on_event(e,5); run(5); }
static void encd(void) { uint8_t e[6]={8,4,0,(uint8_t)H,0,1}; on_event(e,6); run(5); }
static void gone(void) { uint8_t e[6]={5,4,0,(uint8_t)H,0,0x13}; on_event(e,6); in_radio=0; run(5); assert(!av.owner && !conn_by_addr(spk)); }
int main(void)
{
    st=ST_READY; acl_mtu=300; acl_credits=acl_credits_max=8;
    memcpy(audio_key.addr,spk,6); strcpy(audio_key.name,"Speaker"); audio_key_valid=audio_key_saved=1;
    /* a stranger, and the speaker with Bluetooth switched off: refused, as before */
    uint8_t other[6]={9,9,9,9,9,9}; call_in(other); assert(ops[0x040a]==1 && !ops[0x0409] && !av.owner);
    /* the call is taken; we place none */
    call_in(spk); conn_t *c=conn_by_addr(spk);
    assert(c && av.owner==c && ops[0x0409]==1 && !ops[0x0405] && c->audio_phase==AP_CONNECT && !c->outgoing);
    up(11); assert(c->audio_phase==AP_AUTH);
    /* it is quicker than our authentication: AVDTP and SDP have to wait, not to fail */
    l2(1,(uint8_t[]){2,7,4,0,0x19,0,0x71,0},8);
    const uint8_t *p=got(1,12); assert(p[0]==3 && p[1]==7 && p[6]==0x71 && p[8]==1 && p[10]==1);
    l2(1,(uint8_t[]){2,8,4,0,1,0,0x75,0},8);
    p=got(1,12); assert(p[0]==3 && p[1]==8 && p[8]==1);
    authd(0x2a); assert(c->audio_phase==AP_AUTH && ops[0x0411]==2);          /* both authenticate at once: again */
    authd(0); encd(); assert(c->audio_phase==AP_PROBE);
    /* now both are answered, and we open no second AVDTP channel */
    p=got(1,12); assert(p[0]==3 && p[1]==7 && av_le16(p+4)==av.lc && p[6]==0x71 && !p[8]);
    p=got(1,12); assert(p[0]==4 && p[4]==0x71); uint8_t cf=p[1];
    p=got(1,12); assert(p[0]==3 && p[1]==8 && av_le16(p+4)==av.sdps.lc && p[6]==0x75 && !p[8]);
    p=got(1,12); assert(p[0]==4 && p[4]==0x75); uint8_t cs=p[1];
    assert(rd==nw);
    uint8_t cr[8]={4,20,4,0}, ok[10]={5,cf,6,0}; av_put16(cr+4,av.lc); l2(1,cr,8); got(1,10);
    av_put16(ok+4,av.lc); l2(1,ok,10); assert(av.phase==AV_DISCOVER && !av.discover_sent);
    av_put16(cr+4,av.sdps.lc); l2(1,cr,8); got(1,10); ok[1]=cs; av_put16(ok+4,av.sdps.lc); l2(1,ok,10);
    uint8_t q[20]={6,0,1,0,15,0x35,3,0x19,0x11,0x0a,0,200,0x35,5,0x0a,0,0,0xff,0xff,0}; l2(av.sdps.lc,q,20);
    assert(w[rd].cid==0x75); rd++;
    p=got(0x71,2); assert(p[1]==1);
    l2(av.lc,(uint8_t[]){(uint8_t)(p[0]|2),1,4,8},4); p=got(0x71,3); assert(p[1]==2);
    l2(av.lc,(uint8_t[]){(uint8_t)(p[0]|2),2,1,0,7,6,0,0,0xff,0xff,2,53},12);
    assert(av.phase==AV_READY && !audio_calls);
    l2(av.lc,(uint8_t[]){0x30,3,4,4,1,0,7,6,0,0,0x21,0x15,2,53},14); p=got(0x71,2); assert(p[0]==0x32);
    l2(av.lc,(uint8_t[]){0x40,6,4},3); got(0x71,2);
    l2(1,(uint8_t[]){2,9,4,0,0x19,0,0x41,2},8); got(1,12); p=got(1,12); cf=p[1];
    av_put16(cr+4,av.media.lc); l2(1,cr,8); got(1,10); ok[1]=cf; av_put16(ok+4,av.media.lc); l2(1,ok,10);
    assert(av.media.state==AVM_OPEN); run(400); p=got(0x71,3); assert(p[1]==7);
    l2(av.lc,(uint8_t[]){(uint8_t)(p[0]|2),7},2); run(1000); assert(av.media.state==AVM_STREAMING && av.media.packets>150);
    /* the link is lost: nobody is called; it may call again */
    gone(); run(20000); assert(!ops[0x0405]);
    call_in(spk); assert(ops[0x0409]==2); up(12);
    /* switched off in the menu: its calls are refused until it is switched on */
    bm_bt_audio_toggle(); run(5); gone(); unsigned r=ops[0x040a];
    call_in(spk); assert(ops[0x040a]==r+1 && ops[0x0409]==2 && !av.owner);
    bm_bt_audio_toggle(); run(5); assert(av.owner && av.owner->audio_phase==AP_LISTEN);
    call_in(spk); assert(ops[0x0409]==3); up(13); gone();
    /* a speaker that calls and never gets anywhere: three times, then the menu */
    for (int i=0;i<3;i++) { call_in(spk); up(14+i); gone(); }
    assert(ops[0x0409]==6); r=ops[0x040a]; call_in(spk); assert(ops[0x040a]==r+1 && !av.owner);
    puts("Bluetooth audio, the speaker calls: ok");
    return 0;
}
