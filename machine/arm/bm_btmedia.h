/* ABM-BT: one negotiated SBC Source media transport; plays Paula, or a ready-made tone.
 * Included by bm_btavdtp.h after the common L2CAP signaling helpers.
 * SPDX-License-Identifier: GPL-2.0-only */
#ifndef ABM_BT_TONE
#define ABM_BT_TONE 1                 /* 0: open the channel, but never START (signaling tests) */
#endif
#ifndef ABM_BT_TEST_TONE
#define ABM_BT_TEST_TONE 0            /* 1: the tone of 0.0.8 instead of Paula */
#endif
#include "bm_bttone.h"
#include "bm_btsbc.h"
#include "bm_btpcm.h"
static struct sbc_enc av_enc;
enum { AV_START_DELAY_MS = 300, AV_START_WAIT_MS = 5000,
       AV_LEAD_MS = 40,               /* the speaker is kept this far ahead */
       AV_LATE_SAMPLES = 8820,        /* 200 ms behind: skip instead of a burst */
       AV_CREDITS_KEPT = 2,           /* for signaling and controllers */
       AV_RTP_LEN = 13 };             /* RTP 12 + SBC payload header 1 */
static int av_one_bit(unsigned x) { return x && !(x & (x-1)); }

static int av_media_codec_ok(const uint8_t *f)
{
    /* A configuration selects precisely one value in every bit field.
       All selected bits and bitpool limits must fit both advertised caps. */
    return av_one_bit(f[0]&0xf0) && av_one_bit(f[0]&0x0f) &&
           av_one_bit(f[1]&0xf0) && av_one_bit(f[1]&0x0c) && av_one_bit(f[1]&3) &&
           !(f[0]&~(av_local_sbc[0]&av.sbc[0])) &&
           !(f[1]&~(av_local_sbc[1]&av.sbc[1])) &&
           f[2]>=av_local_sbc[2] && f[2]>=av.sbc[2] &&
           f[2]<=f[3] && f[3]<=av_local_sbc[3] && f[3]<=av.sbc[3];
}
static void av_media_reset(void)
{
    memset(&av.media,0,sizeof av.media);
}
static void av_media_close(conn_t *c)
{
    if (av.media.state==AVM_CLOSING) return;
    if (!av.media.lc) { av_media_reset(); return; }
    uint8_t d[4]; av_put16(d,av.media.rc); av_put16(d+2,av.media.lc);
    av.media.state=AVM_CLOSING; av.media.t=now_ms(); av.media.close_id=av_id();
    av_sig(c,6,av.media.close_id,d,4);
}
static int av_bitpool(void) { return av.media.format[3]<SBC_BITPOOL_MAX ? av.media.format[3] : SBC_BITPOOL_MAX; }
static void av_stream_begin(conn_t *c)
{
    av.media.state=AVM_STREAMING; av.media.hold=0;
    av.media.t0=av.media.said=now_ms(); av.media.sent=0; av.media.pos=0;
    av.media.packets=av.media.skipped=0; av.media.low=acl_credits;
    av.media.enc_us=0; av.media.last=now_ms(); av.media.gap=0;
    memset(&av_enc,0,sizeof av_enc);
    if (!ABM_BT_TEST_TONE) pcm_start();
    kprintf("[BT] AVDTP media: STREAMING, %s to %s, bitpool %d\n",
            ABM_BT_TEST_TONE?"test tone 441/662 Hz":"Paula",c->name,av_bitpool());
    say("Ton laeuft","playing",-1);
}
static int av_format_fits(void)
{
    const uint8_t *f=av.media.format;
    return f[0]==0x21 && f[1]==0x15 && f[2]<=53 && f[3]>=(ABM_BT_TEST_TONE?53:2);
}
static void av_start_answer(conn_t *c,unsigned type,const uint8_t *p,int n)
{
    if (type==2) { av_stream_begin(c); return; }
    av.media.state=AVM_OPEN; av.media.hold=1;
    kprintf("[BT] AVDTP START refused type=%u seid=%02x error=%02x\n",type,n>0?p[0]>>2:0,n>1?p[1]:0);
    say("START abgelehnt","START refused",n>1?p[1]:-1);
}
/* Paced by the clock, not by counting steps: the sample position that should
   have gone out by now decides, so nothing drifts. */
static void av_media_pump(conn_t *c)
{
    uint64_t t=now_ms(), due=(t-av.media.t0+AV_LEAD_MS)*441u/10u;
    int room=acl_mtu-4;
    if (room>av.media.mtu) room=av.media.mtu;
    int bp=av_bitpool(), fl=sbc_len(bp), nf=(room-AV_RTP_LEN)/fl;
    if (nf>2) nf=2;
    if (nf<1) { av_fail(c,"media MTU too small"); return; }
    unsigned step=(unsigned)nf*TONE_FRAME_SAMPLES;
    if (acl_credits<av.media.low) av.media.low=acl_credits;
    if (t-av.media.last>av.media.gap) av.media.gap=(uint32_t)(t-av.media.last);
    av.media.last=t;
    if (due>av.media.sent+AV_LATE_SAMPLES) {
        uint64_t k=(due-av.media.sent)/step;
        av.media.sent+=k*step; av.media.skipped+=(uint32_t)k;
    }
    for (int burst=0; burst<3 && av.media.sent<due && acl_credits>AV_CREDITS_KEPT; burst++) {
        uint8_t b[AV_RTP_LEN+2*TONE_FRAME_LEN]={0x80,0x60};
        uint32_t ts=(uint32_t)av.media.sent;
        uint64_t u0=now_us();
        av_putbe16(b+2,av.media.seq);
        av_putbe16(b+4,ts>>16); av_putbe16(b+6,ts);
        b[8]='A'; b[9]='B'; b[10]='M'; b[11]='1'; b[12]=(uint8_t)nf;
        for (int i=0;i<nf;i++) {
            if (ABM_BT_TEST_TONE) {
                memcpy(b+AV_RTP_LEN+i*fl,av_tone+((av.media.pos+(unsigned)i)%TONE_FRAMES)*TONE_FRAME_LEN,TONE_FRAME_LEN);
                continue;
            }
            int16_t pcm16[2*SBC_SAMPLES];
            pcm_take(pcm16,SBC_SAMPLES);
            sbc_encode(&av_enc,pcm16,bp,b+AV_RTP_LEN+i*fl);
        }
        uint32_t us=(uint32_t)(now_us()-u0);
        if (us>av.media.enc_us) av.media.enc_us=us;
        if (acl_send(c,av.media.rc,b,AV_RTP_LEN+nf*fl)) { av.media.sent+=step; av.media.skipped++; break; }
        av.media.seq++; av.media.packets++;
        av.media.sent+=step; av.media.pos=(av.media.pos+(unsigned)nf)%TONE_FRAMES;
    }
    if (t-av.media.said>=(t-av.media.t0<30000?5000u:30000u)) {       /* the log keeps 16 KB of Bluetooth */
        av.media.said=t;
        kprintf("[BT] media: %u packets, %u skipped, credits low=%d now=%d, tx blocked %u\n",
                av.media.packets,av.media.skipped,av.media.low,acl_credits,tx_fail);
        if (!ABM_BT_TEST_TONE) {
            kprintf("[BT] media: Paula %u Hz, ring %d of %d (least %u), dry %u, over %u, lost %u, packet %u us, longest wait %u ms\n",
                    pcm_rate,(int)(pcm.level>>6),PCM_TARGET,pcm.least,pcm.dry,pcm.over,pcm_lost,av.media.enc_us,av.media.gap);
            pcm.least=PCM_RING; av.media.gap=0;
            av.media.enc_us=0;
        }
        av.media.low=acl_credits;
    }
}
static void av_media_service(conn_t *c)
{
    if (av.media.state!=AVM_STREAMING && pcm_on) pcm_stop();
    if (av.media.state==AVM_STREAMING) { if (av.qr==av.qw) av_media_pump(c); return; }
    if (!ABM_BT_TONE || av.phase!=AV_READY || av.media.hold) return;
    if (av.media.state==AVM_OPEN && now_ms()-av.media.t>=AV_START_DELAY_MS) {
        if (!av_format_fits()) {
            av.media.hold=1;
            kprintf("[BT] AVDTP media: no encoder for this configuration, no START\n");
            return;
        }
        av.media.state=AVM_STARTING; av.media.t=now_ms();
        kprintf("[BT] AVDTP TX START seid=%u\n",av.media.peer_seid);
        av_command(c,7,av.media.peer_seid);
    } else if (av.media.state==AVM_STARTING && now_ms()-av.media.t>=AV_START_WAIT_MS) {
        av.media.state=AVM_OPEN; av.media.hold=1;
        kprintf("[BT] AVDTP START: no answer\n");
        say("START ohne Antwort","START: no answer",-1);
    }
}
static int av_stream_command(conn_t *c,unsigned label,unsigned sig,const uint8_t *p,int n)
{
    uint8_t b[12]={(uint8_t)((label<<4)|2),(uint8_t)sig};
    unsigned err=0,category=0;
    if (sig==3) { /* SET_CONFIGURATION: ACP SEID, INT SEID, services */
        uint8_t format[4]={0};
        unsigned have=0;
        if (n>=2) kprintf("[BT] AVDTP SET_CONFIGURATION request ACP=%u INT=%u len=%d\n",
                         p[0]>>2,p[1]>>2,n);
        if (n<2) err=0x11;
        else if (p[0]!=(AV_LOCAL_SEID<<2)) err=0x12;
        else if (av.media.state!=AVM_FREE) err=0x13;
        else if (av.phase!=AV_READY) err=0x31;
        else if ((p[1]&3) || !(p[1]>>2) || (p[1]>>2)>=63 || (p[1]>>2)!=av.seid) err=0x29;
        else {
            const uint8_t *q=p+2; int left=n-2;
            while (left>=2) {
                unsigned cat=q[0], sz=q[1]; q+=2; left-=2;
                category=cat;
                if (sz>(unsigned)left) { err=0x18; break; }
                if (cat==1) {
                    if (sz) { err=0x23; break; }
                    if (have&1) { err=0x1a; break; }
                    have|=1;
                } else if (cat==7) {
                    if (have&2) { err=0x1a; break; }
                    if (sz==6) kprintf("[BT] AVDTP proposed codec media=%02x codec=%02x SBC %02x %02x bitpool %u..%u\n",
                                        q[0],q[1],q[2],q[3],q[4],q[5]);
                    if (sz!=6 || q[0]!=0 || q[1]!=0 || !av_media_codec_ok(q+2)) {
                        err=0x29; break;
                    }
                    have|=2; memcpy(format,q+2,4);
                } else { err=0x17; break; }
                q+=sz; left-=(int)sz;
            }
            if (!err && left) err=0x18;
            if (!err && have!=3) { category=have&1?7:1; err=0x1a; }
        }
        if (!err) {
            if (av_queue(c,av.rc,b,2)) {
                av.media.state=AVM_CONFIGURED; av.media.peer_seid=p[1]>>2;
                memcpy(av.media.format,format,4);
                kprintf("[BT] AVDTP SET_CONFIGURATION accepted local=%u remote=%u SBC %02x %02x bitpool %u..%u\n",
                        AV_LOCAL_SEID,av.media.peer_seid,format[0],format[1],format[2],format[3]);
            }
        } else {
            b[0]|=1; b[2]=(uint8_t)category; b[3]=(uint8_t)err;
            kprintf("[BT] AVDTP SET_CONFIGURATION rejected category=%02x error=%02x\n",category,err);
            av_queue(c,av.rc,b,4);
        }
        return 1;
    }
    if ((sig==7 || sig==9) && ABM_BT_TONE) { /* the peer may START and SUSPEND too */
        err=n!=1?0x11:p[0]!=(AV_LOCAL_SEID<<2)?0x12:0;
        if (!err && sig==7 && ((av.media.state!=AVM_OPEN && av.media.state!=AVM_STARTING) || !av_format_fits())) err=0x31;
        if (!err && sig==9 && av.media.state!=AVM_STREAMING) err=0x31;
        if (err) { b[0]|=1; b[2]=n?p[0]:0; b[3]=(uint8_t)err; }
        kprintf("[BT] AVDTP %s from the peer: %s\n",sig==7?"START":"SUSPEND",err?"rejected":"accepted");
        if (!av_queue(c,av.rc,b,err?4:2) || err) return 1;
        if (sig==7) av_stream_begin(c);
        else { av.media.state=AVM_OPEN; av.media.hold=1; }
        return 1;
    }
    if (sig==7 || sig==9) { /* built without the tone: no media payload */
        err=n<1?0x11:p[0]!=(AV_LOCAL_SEID<<2)?0x12:0x31;
        b[0]|=1; b[2]=n?p[0]:0; b[3]=(uint8_t)err;
        kprintf("[BT] AVDTP %s rejected (no encoder/pacer yet)\n",sig==7?"START":"SUSPEND");
        av_queue(c,av.rc,b,4);
        return 1;
    }
    if (sig!=4 && sig!=6 && sig!=8 && sig!=10) return 0;
    if (n!=1) err=0x11;
    else if (p[0]!=(AV_LOCAL_SEID<<2)) err=0x12;
    else if (sig==4 && av.media.state==AVM_FREE) err=0x14;
    else if (sig==6 && av.media.state!=AVM_CONFIGURED) err=0x31;
    else if (sig==8 && (av.media.state<AVM_OPEN || av.media.state>AVM_STREAMING)) err=0x31;
    if (err) {
        b[0]|=1; b[2]=(uint8_t)err;
        av_queue(c,av.rc,b,3);
        return 1;
    }
    if (sig==4) { /* GET_CONFIGURATION returns selected values, not masks */
        b[2]=1; b[3]=0; b[4]=7; b[5]=6; b[6]=0; b[7]=0;
        memcpy(b+8,av.media.format,4);
        av_queue(c,av.rc,b,12);
    } else if (sig==6) { /* OPEN: initiating peer is expected to open PSM 0019 */
        if (av_queue(c,av.rc,b,2)) {
            av.media.state=AVM_OPENING; av.media.t=now_ms();
            kprintf("[BT] AVDTP OPEN accepted; waiting for media PSM 0019\n");
        }
    } else if (av_queue(c,av.rc,b,2)) {
        kprintf("[BT] AVDTP %s accepted\n",sig==8?"CLOSE":"ABORT");
        av_media_close(c);
    }
    return 1;
}
static void av_media_accept(conn_t *c,uint8_t id,uint16_t rc)
{
    if (!c->encrypted || av.media.state!=AVM_OPENING || av.media.lc ||
        rc<0x40 || rc==av.rc || rc==av.sdps.rc || rc==av.pending_rc) {
        av_conn_response(c,id,0,rc,4); return;
    }
    av.media.lc=av_cid(); av.media.rc=rc; av.media.mtu=672; av.media.cfg=0;
    av.media.cfg_id=av_id(); av.media.t=now_ms();
    kprintf("[BT] AVDTP media: accepting PSM 0019 scid=%04x dcid=%04x\n",rc,av.media.lc);
    uint8_t d[8]={0,0,0,0,1,2,0xa0,2}; av_put16(d,rc);
    if (av_conn_response(c,id,av.media.lc,rc,0))
        av_sig(c,4,av.media.cfg_id,d,8);
}
static int av_media_signal(conn_t *c,unsigned code,unsigned id,const uint8_t *d,unsigned len)
{
    if (!av.media.lc) return 0;
    if (code==4 && len>=4 && av_le16(d)==av.media.lc) {
        uint8_t r[6]={0}; av_put16(r,av.media.rc);
        if (av_le16(d+2)) { av_fail(c,"media continued config"); return 1; }
        for (unsigned k=4;k<len;) {
            if (len-k<2 || d[k+1]>len-k-2) { av_fail(c,"media invalid config"); return 1; }
            unsigned opt=d[k], size=d[k+1];
            if (opt==1 && size==2 && av_le16(d+k+2)>=48) av.media.mtu=av_le16(d+k+2);
            else if (opt==2 && size==2) { /* flush timeout */ }
            else if (opt==4 && size==9 && d[k+2]==0) { /* basic mode */ }
            else if (!(opt&0x80)) { av_fail(c,"media unsupported config"); return 1; }
            k+=2+size;
        }
        if (av_sig(c,5,(uint8_t)id,r,6)) av.media.cfg|=2;
    } else if (code==5 && len>=6 && id==av.media.cfg_id && av_le16(d)==av.media.lc) {
        if (av_le16(d+4)==4) return 1;
        if (av_le16(d+2) || av_le16(d+4)) { av_fail(c,"media config refused"); return 1; }
        av.media.cfg|=1;
    } else if (code==6 && len==4 && av_le16(d)==av.media.lc && av_le16(d+2)==av.media.rc) {
        av_sig(c,7,(uint8_t)id,d,4);
        av_media_reset();
        kprintf("[BT] AVDTP media: peer closed transport\n");
        return 1;
    } else if (code==7 && len==4 && av.media.state==AVM_CLOSING &&
               id==av.media.close_id && av_le16(d)==av.media.rc && av_le16(d+2)==av.media.lc) {
        av_media_reset();
        kprintf("[BT] AVDTP media: transport closed\n");
        return 1;
    } else if (code==1 && ((id==av.media.cfg_id && av.media.cfg!=3) ||
                (id==av.media.close_id && av.media.state==AVM_CLOSING))) {
        av_fail(c,"media command rejected"); return 1;
    } else return 0;
    if (av.media.cfg==3 && av.media.state==AVM_OPENING) {
        av.media.state=AVM_OPEN; av.media.t=now_ms();
        int budget=acl_mtu-4;
        if (budget>av.media.mtu) budget=av.media.mtu;
        kprintf("[BT] AVDTP media: channel OPEN local=%04x remote=%04x MTU=%u single-ACL payload=%d credits=%d\n",
                av.media.lc,av.media.rc,av.media.mtu,budget,acl_credits);
        say("Media bereit", "media ready", -1);
    }
    return 1;
}
