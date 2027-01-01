/* ABM-BT 0.0.9: Paula's mix through the ring, the resampler and the SBC encoder,
 * as core 3 and core 2 do it. With a file name it writes the SBC stream there.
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

#include <math.h>
static unsigned media, in_radio; static uint8_t start_label; static FILE *out;
static int tx(const uint8_t *b, int n)
{
    if (b[0]!=2) return 0;
    in_radio++;
    if ((b[7]|b[8]<<8)!=0x241) { if (b[10]==7) start_label=b[9]; return 0; }
    assert(n-9==251 && b[21]==2 && b[22]==0x9c && b[23]==0xbd && b[24]==53);
    if (out) fwrite(b+22,1,238,out);
    media++; return 0;
}
static double fed, phase; static uint64_t blocks;
static double made;                          /* frames the Amiga has made */
static void amiga(double rate)               /* one ms of core 3 */
{
    made+=rate/1000;
    while (made-fed>=64) {
        int16_t p[128];
        for (int i=0;i<64;i++) { p[2*i]=(int16_t)(9000*sin(phase)); p[2*i+1]=(int16_t)(6000*sin(phase*1.5)); phase+=2*M_PI*1000/27928; }
        bm_bt_audio_feed(p,64,27928,65536); fed+=64; blocks++;
    }
}
static void radio(void)
{
    ms++; bt_step();
    if (in_radio) { uint8_t e[7]={0x13,5,1,11,0,(uint8_t)in_radio,0}; in_radio=0; on_event(e,7); }
}
int main(int argc,char **argv)
{
    static uint8_t spk[6]={1,2,3,4,5,6};
    if (argc>1) out=fopen(argv[1],"wb");
    st=ST_READY; acl_mtu=300; acl_credits=acl_credits_max=8;
    bm_bt_audio_feed((int16_t[128]){0},64,27928,65536); assert(!pcm_w);      /* no stream: nothing is kept */
    conn_t *c=conn_new(spk); av.owner=c; c->audio=1; c->handle=11; c->encrypted=1; c->audio_phase=AP_PROBE;
    av.phase=AV_READY; av.lc=0x40; av.rc=0x140; av.cfg=3;
    av.media.state=AVM_OPEN; av.media.lc=0x42; av.media.rc=0x241; av.media.mtu=895; av.media.peer_seid=1;
    memcpy(av.media.format,(uint8_t[]){0x21,0x15,2,53},4); av.media.t=ms;
    for (int i=0;i<310;i++) { amiga(27928); radio(); }
    assert(av.media.state==AVM_STARTING);
    uint8_t ok[10]={11,0x20,6,0,2,0,0x40,0,(uint8_t)(start_label|2),7}; on_acl(ok,10);
    assert(av.media.state==AVM_STREAMING && pcm_on);
    for (int i=0;i<20000;i++) { amiga(27928); radio(); }                     /* a plain 20 s */
    assert(pcm.primed && !pcm.dry && !pcm.over && !pcm_lost && !av.media.skipped);
    if (out) { fclose(out); out=0; }
    printf("level after 20 s: %d of %d\n",(int)(pcm.level>>6),PCM_TARGET);
    /* ten minutes each, the Amiga following a display 0.3 % off; core 2 held up now and then */
    for (int s=-1;s<=1;s+=2) {
        for (int i=0;i<600000;i++) { amiga(27928*(1+s*.003)); if (i%5000<12) ms++; else radio(); }
        printf("%+.1f %%: level %d, dry %u, over %u, lost %u, skipped %u\n",s*.3,(int)(pcm.level>>6),pcm.dry,pcm.over,pcm_lost,av.media.skipped);
        assert(!pcm.dry && !pcm.over && !pcm_lost && !av.media.skipped);
    }
    /* the chipset is parked for 2 s and comes back: silence between, the stream goes on */
    unsigned m=media; for (int i=0;i<2000;i++) radio();
    assert(pcm.dry==1 && !pcm.primed && media-m>330);
    for (int i=0;i<500;i++) { amiga(27928); radio(); } assert(pcm.primed && pcm.dry==1);
    /* core 2 away for half a second: one jump, no noise from an overrun ring */
    for (int i=0;i<500;i++) { amiga(27928); ms++; } for (int i=0;i<500;i++) { amiga(27928); radio(); }
    assert(pcm.primed && (int)(pcm_w-pcm_r)<PCM_MOST);
    uint8_t dis[6]={5,4,0,11,0,0x13}; on_event(dis,6); assert(!pcm_on && !av.owner);
    uint32_t w=pcm_w; bm_bt_audio_feed((int16_t[128]){0},64,27928,65536); assert(pcm_w==w);
    /* volume and full scale */
    pcm_start(); int16_t loud[2048], o[256]; for (int i=0;i<1024;i++) loud[2*i]=32767, loud[2*i+1]=-32768;
    for (int i=0;i<16;i++) bm_bt_audio_feed(loud,64,27928,32768); pcm_take(o,128); assert(o[200]==16383 && o[201]==-16384);
    pcm_gain=131072; pcm_take(o,128); assert(o[200]==32767 && o[201]==-32768);
    puts("Bluetooth audio from Paula: ok");
    return 0;
}
