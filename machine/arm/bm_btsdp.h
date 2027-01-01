/* ABM-BT: tiny SDP server for the selected, authenticated audio peer.
 * One diagnostic Audio Source record; bounded parsing and continuation.
 * Included by bm_btavdtp.h. No SDP/HID changes for other devices.
 * SPDX-License-Identifier: GPL-2.0-only */
enum { SDP_SOURCE_HANDLE = 0x10000 };
/* Value DataElements only, in attribute-ID order. Advertise the intended
 * A2DP 1.3 Source interface for signaling diagnostics; no stream support yet. */
static const struct {
    uint16_t id; uint8_t n; uint8_t val[18];
} av_sdp_record[] = {
    { 0x0000, 5, { 0x0a, 0, 1, 0, 0 } },
    { 0x0001, 5, { 0x35, 3, 0x19, 0x11, 0x0a } },
    { 0x0004, 18, { 0x35, 16, 0x35, 6, 0x19, 0x01, 0x00, 0x09, 0, 0x19,
                                 0x35, 6, 0x19, 0x00, 0x19, 0x09, 1, 3 } },
    { 0x0005, 5, { 0x35, 3, 0x19, 0x10, 0x02 } },
    { 0x0006, 11, { 0x35, 9, 0x09, 0x65, 0x6e, 0x09, 0, 0x6a, 0x09, 1, 0 } },
    { 0x0009, 10, { 0x35, 8, 0x35, 6, 0x19, 0x11, 0x0d, 0x09, 1, 3 } },
    { 0x0100, 18, { 0x25, 16, 'A','B','M',' ','A','u','d','i','o',' ','S','o','u','r','c','e' } },
    { 0x0311, 3, { 0x09, 0, 1 } }, /* Player feature, diagnostic */
};

static uint32_t av_sdp_be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static void av_sdp_putbe(uint8_t *p, unsigned v)
{
    p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v;
}
/* Read one bounded DataElement; never walk beyond the enclosing sequence. */
static int av_sdp_de(const uint8_t **p, int *n, unsigned *type, const uint8_t **body, int *size)
{
    if (*n < 1) return 0;
    unsigned h = **p, idx = h & 7, extra = 0;
    uint32_t len = 0;
    *type = h >> 3;
    if (idx < 5) len = 1u << idx;
    else {
        extra = 1u << (idx - 5);
        if (*n < (int)(1 + extra)) return 0;
        for (unsigned i = 0; i < extra; ++i) len = (len << 8) | (*p)[1+i];
    }
    if (!*type || (*type == 6 && idx < 5) ||
        len > (uint32_t)(*n - (int)(1 + extra))) return 0;
    *body = *p + 1 + extra; *size = (int)len;
    *p = *body + len; *n -= (int)(1 + extra + len);
    return 1;
}
static int av_sdp_uuid_match(const uint8_t *p, int n)
{
    uint32_t id;
    static const uint8_t base[12] = { 0,0,0x10,0x00,0x80,0x00,0x00,0x80,0x5f,0x9b,0x34,0xfb };
    if (n == 2) id = av_be16(p);
    else if (n == 4) id = av_sdp_be32(p);
    else if (n == 16) {
        if (memcmp(p + 4, base, 12)) return 0;
        id = av_sdp_be32(p);
    } else return -1;
    return id == 0x110a || id == 0x110d || id == 0x0100 || id == 0x0019 || id == 0x1002;
}
static int av_sdp_pattern(const uint8_t **p, int *n, int *match)
{
    unsigned type; int size; const uint8_t *q, *v;
    if (!av_sdp_de(p,n,&type,&q,&size) || type != 6 || !size) return 0;
    *match = 1;
    unsigned count = 0;
    while (size) {
        int k;
        if (++count > 12 || !av_sdp_de(&q,&size,&type,&v,&k) || type != 3) return 0;
        int m = av_sdp_uuid_match(v,k);
        if (m < 0) return 0;
        *match &= m;
    }
    return 1;
}
static int av_sdp_attrmask(const uint8_t **p, int *n, unsigned *mask)
{
    unsigned type; int size; const uint8_t *q, *v;
    if (!av_sdp_de(p,n,&type,&q,&size) || type != 6 || !size) return 0;
    *mask = 0;
    while (size) {
        int k; unsigned lo,hi;
        if (!av_sdp_de(&q,&size,&type,&v,&k) || type != 1) return 0;
        if (k == 2) lo = hi = av_be16(v);
        else if (k == 4) { lo = av_be16(v); hi = av_be16(v+2); }
        else return 0;
        if (lo > hi) return 0;
        for (unsigned i=0; i<sizeof av_sdp_record/sizeof av_sdp_record[0]; ++i)
            if (av_sdp_record[i].id >= lo && av_sdp_record[i].id <= hi) *mask |= 1u<<i;
    }
    return 1;
}
/* At most 101 bytes from the fixed record; wrapping adds four bytes. */
static int av_sdp_attributes(uint8_t out[128], unsigned mask, int wrapped, int match)
{
    int pos = 0, start;
    if (wrapped) { out[pos++] = 0x35; out[pos++] = 0; }
    if (match || !wrapped) {
        start = pos; out[pos++] = 0x35; out[pos++] = 0;
        for (unsigned i=0; i<sizeof av_sdp_record/sizeof av_sdp_record[0]; ++i) {
            if (!(mask & (1u<<i))) continue;
            if (pos+3+av_sdp_record[i].n > 128) return 0;
            out[pos++] = 0x09; av_sdp_putbe(out+pos,av_sdp_record[i].id); pos += 2;
            memcpy(out+pos,av_sdp_record[i].val,av_sdp_record[i].n); pos += av_sdp_record[i].n;
        }
        out[start+1] = (uint8_t)(pos-start-2);
    }
    if (wrapped) out[1] = (uint8_t)(pos-2);
    return pos;
}
static int av_sdp_send(conn_t *c, unsigned id, uint16_t tid, const uint8_t *params, int n)
{
    uint8_t b[192];
    if (n < 0 || n > (int)sizeof b-5 || n+5 > av.sdps.mtu || n+9 > acl_mtu) {
        av_fail(c,"SDP response MTU"); return 0;
    }
    b[0] = (uint8_t)id; av_sdp_putbe(b+1,tid); av_sdp_putbe(b+3,(unsigned)n);
    memcpy(b+5,params,(size_t)n);
    kprintf("[BT] SDP server TX pdu=%02x tid=%04x len=%d\n",id,tid,n);
    return av_queue(c,av.sdps.rc,b,n+5);
}
static void av_sdp_error(conn_t *c, uint16_t tid, unsigned err)
{
    uint8_t p[2]; av_sdp_putbe(p,err);
    kprintf("[BT] SDP server error %04x\n",err);
    av_sdp_send(c,1,tid,p,2);
}
static void av_sdp_replied(conn_t *c)
{
    if (!av.sdps.replied) {
        av.sdps.replied = 1;
        if (av.phase == AV_DISCOVER) c->audio_t = now_ms();
        /* A pending Discover is enqueued AFTER the SDP response. */
        av_try_discover(c);
    }
}
static void av_sdp_request(conn_t *c, const uint8_t *p, int n)
{
    if (n < 5) return;
    unsigned id=p[0], mask=0;
    uint16_t tid=av_be16(p+1);
    const uint8_t *body=p+5, *q=body;
    int left=n-5, match=1;
    kprintf("[BT] SDP server RX pdu=%02x tid=%04x len=%d\n",id,tid,left);
    if (av_be16(p+3) != left) { av_sdp_error(c,tid,4); return; }
    if (id==2 || id==6) {
        if (!av_sdp_pattern(&q,&left,&match)) { av_sdp_error(c,tid,3); return; }
    } else if (id==4) {
        if (left<4) { av_sdp_error(c,tid,3); return; }
        if (av_sdp_be32(q)!=SDP_SOURCE_HANDLE) { av_sdp_error(c,tid,2); return; }
        q+=4; left-=4;
    } else { av_sdp_error(c,tid,3); return; }
    if (left<2) { av_sdp_error(c,tid,3); return; }
    unsigned max=av_be16(q); q+=2; left-=2;
    if (!max || (id!=2 && max<7)) { av_sdp_error(c,tid,3); return; }
    if (id!=2 && !av_sdp_attrmask(&q,&left,&mask)) { av_sdp_error(c,tid,3); return; }
    int prefix=(int)(q-body);
    if (left<1 || prefix>(int)sizeof av.sdps.query) { av_sdp_error(c,tid,3); return; }
    unsigned off=0;
    if (*q==0 && left==1) {
        av.sdps.next=0;
        av.sdps.query_pdu=(uint8_t)id; av.sdps.query_len=(uint16_t)prefix;
        memcpy(av.sdps.query,body,(size_t)prefix);
    } else if (*q==2 && left==3 && id!=2) {
        off=av_be16(q+1);
        if (!off || off!=av.sdps.next || av.sdps.query_pdu!=id ||
            av.sdps.query_len!=prefix || memcmp(av.sdps.query,body,(size_t)prefix)) {
            av_sdp_error(c,tid,5); return;
        }
    } else { av_sdp_error(c,tid,5); return; }
    kprintf("[BT] SDP server query match=%d attributes=%02x max=%u offset=%u\n",match,mask,max,off);
    if (id==2) {
        /* Only one record exists; no handle-list continuation needed. */
        uint8_t r[9]={0,0,0,0,0,1,0,0,0};
        r[1]=r[3]=(uint8_t)match;
        if (!match) r[4]=0;
        /* ServiceSearch may be followed by ServiceAttribute: wait until
           a matching attribute response or SDP close to start Discover. */
        av_sdp_send(c,3,tid,r,match?9:5);
        return;
    }
    uint8_t attrs[128], r[136];
    int total=av_sdp_attributes(attrs,mask,id==6,match);
    if (!total) { av_sdp_error(c,tid,6); return; }
    if (off>=(unsigned)total) { av_sdp_error(c,tid,5); return; }
    /* 5-byte PDU header, 2-byte count, up to 3-byte continuation state. */
    int lim=av.sdps.mtu-10;
    if (acl_mtu-14<lim) lim=acl_mtu-14;
    if (lim<1) { av_sdp_error(c,tid,6); return; }
    if (max<(unsigned)lim) lim=(int)max;
    unsigned k=(unsigned)total-off;
    if (k>(unsigned)lim) k=(unsigned)lim;
    av_sdp_putbe(r,k); memcpy(r+2,attrs+off,k);
    if (off+k<(unsigned)total) {
        r[2+k]=2; av_sdp_putbe(r+3+k,off+k);
        av.sdps.next=(uint16_t)(off+k);
        av_sdp_send(c,id+1,tid,r,(int)k+5);
    } else {
        r[2+k]=0; av.sdps.next=0;
        if (av_sdp_send(c,id+1,tid,r,(int)k+3)) {
            if (match) {
                kprintf("[BT] SDP server: Audio Source record served\n");
                av_sdp_replied(c);
            }
        }
    }
}

static void av_sdp_accept(conn_t *c, uint8_t id, uint16_t rc)
{
    /* Only the audio probe dispatcher calls this, after auth/encryption. */
    if (!c->encrypted || rc<0x40 || rc==av.rc || rc==av.pending_rc || rc==av.media.rc || av.sdps.lc) {
        av_conn_response(c,id,0,rc,4); return;
    }
    memset(&av.sdps,0,sizeof av.sdps);
    av.sdps.lc=av_cid(); av.sdps.rc=rc; av.sdps.mtu=672;
    av.sdps.cfg_id=av_id();
    kprintf("[BT] SDP server: accepting PSM 0001 scid=%04x dcid=%04x\n",rc,av.sdps.lc);
    uint8_t d[8]={0,0,0,0,1,2,0xa0,2}; av_put16(d,rc);
    if (av_conn_response(c,id,av.sdps.lc,rc,0))
        av_sig(c,4,av.sdps.cfg_id,d,8);
}
/* Consume only signaling belonging to the incoming SDP channel.
 * Other CIDs, configuration IDs and AVDTP state remain independent. */
static int av_sdp_signal(conn_t *c, unsigned code, unsigned id, const uint8_t *d, unsigned len)
{
    if (!av.sdps.lc) return 0;
    if (code==4 && len>=4 && av_le16(d)==av.sdps.lc) {
        uint8_t r[6]={0}; av_put16(r,av.sdps.rc);
        if (av_le16(d+2)) { av_fail(c,"SDP continued config"); return 1; }
        for (unsigned k=4;k<len;) {
            if (len-k<2 || d[k+1]>len-k-2) { av_fail(c,"SDP invalid config"); return 1; }
            unsigned opt=d[k], size=d[k+1];
            if (opt==1 && size==2 && av_le16(d+k+2)>=48) av.sdps.mtu=av_le16(d+k+2);
            else if (opt==2 && size==2) { /* flush timeout */ }
            else if (opt==4 && size==9 && d[k+2]==0) { /* basic mode */ }
            else if (!(opt&0x80)) { av_fail(c,"SDP unsupported config"); return 1; }
            k+=2+size;
        }
        if (av_sig(c,5,(uint8_t)id,r,6)) av.sdps.cfg|=2;
    } else if (code==5 && len>=6 && id==av.sdps.cfg_id && av_le16(d)==av.sdps.lc) {
        if (av_le16(d+4)==4) return 1;
        if (av_le16(d+2) || av_le16(d+4)) { av_fail(c,"SDP config refused"); return 1; }
        av.sdps.cfg|=1;
    } else if (code==6 && len==4 && av_le16(d)==av.sdps.lc && av_le16(d+2)==av.sdps.rc) {
        av_sig(c,7,(uint8_t)id,d,4);
        memset(&av.sdps,0,sizeof av.sdps);
        kprintf("[BT] SDP server: peer closed SDP channel\n");
        av_try_discover(c);
        return 1;
    } else if (code==1 && id==av.sdps.cfg_id && av.sdps.cfg!=3) {
        av_fail(c,"SDP config command rejected"); return 1;
    } else return 0;
    if (av.sdps.cfg==3) kprintf("[BT] SDP server: channel configured\n");
    return 1;
}
