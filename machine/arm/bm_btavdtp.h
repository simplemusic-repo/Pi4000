/* ABM-BT: A2DP source/sink signaling probe over an authenticated Classic ACL.
 * Included by bm_bt.c (radio core). Media: START and Paula as SBC (bm_btmedia.h).
 * SPDX-License-Identifier: GPL-2.0-only */
enum { AV_NONE, AV_SDP_CONN, AV_SDP_CFG, AV_SDP_QUERY, AV_SDP_CLOSE,
       AV_SIG_WAIT, AV_SIG_CONN, AV_SIG_CFG, AV_DISCOVER, AV_CAPS, AV_READY };
enum { AVM_FREE, AVM_CONFIGURED, AVM_OPENING, AVM_OPEN, AVM_STARTING, AVM_STREAMING, AVM_CLOSING };
static struct {
    conn_t *owner;
    uint8_t phase, cfg, conn_id, cfg_id, close_id, label, seid;
    uint16_t lc, rc, tid;
    uint16_t pending_lc, pending_rc; /* incoming signaling request while SDP finishes */
    uint8_t pending_id;
    uint64_t candidates;
    uint8_t sbc[4], discover_sent;
    struct {
        uint16_t lc, rc, mtu;
        uint8_t state, peer_seid, format[4], cfg, cfg_id, close_id;
        uint64_t t;
        /* the stream */
        uint8_t hold;                /* no START of our own (refused, or the peer suspended) */
        uint16_t seq;
        uint32_t pos, packets, skipped;
        uint64_t t0, sent, said;     /* start, samples sent since, last note in the log */
        int low;                     /* fewest credits seen */
        uint64_t last;               /* when the stream was served last, and the longest wait */
        uint32_t gap;
        uint32_t enc_us;             /* the longest a packet took to make */
    } media;
    /* The peer's SDP server channel is independent of our AVDTP channel
       (and of the optional outgoing SDP client). */
    struct {
        uint16_t lc, rc, mtu, next, query_len;
        uint8_t cfg, cfg_id, replied, query_pdu;
        uint8_t query[256];
    } sdps;
    /* Queue only signaling and SDP packets, never audio. ACL credit flow is
       shared with HID; send at most one packet per radio service step. */
    struct { uint16_t cid; uint8_t n, data[192]; } q[8];
    unsigned qr, qw;
} av;
static volatile int audio_link_state = BT_LINK_IDLE;
static void pcm_stop(void);
static void audio_close(conn_t *c, int success);

static void av_gone(conn_t *c)
{
    if (av.owner != c) return;
    pcm_stop();
    if (audio_link_state == BT_LINK_CLOSING || audio_link_state == BT_LINK_READY)
        audio_link_state = BT_LINK_IDLE;
    else audio_link_state = BT_LINK_FAILED;
    memset(&av, 0, sizeof av);
}
static void av_fail(conn_t *c, const char *why)
{
    if (av.owner != c || c->audio_phase == AP_CLOSE) return;
    kprintf("[BT] A2DP probe failed: %s (phase=%u lc=%04x rc=%04x queued=%u credits=%d)\n",
            why, av.phase, av.lc, av.rc, av.qw - av.qr, acl_credits);
    audio_close(c, 0);
}
static void av_phase(conn_t *c, int phase)
{
    av.phase = (uint8_t)phase;
    c->audio_t = now_ms();
}
static int av_queue(conn_t *c, uint16_t cid, const uint8_t *p, int n)
{
    if (av.owner != c || c->audio_phase != AP_PROBE || n < 1 ||
        n > (int)sizeof av.q[0].data || av.qw - av.qr >= 8) {
        av_fail(c, "signal queue full or invalid");
        return 0;
    }
    unsigned i = av.qw++ & 7;
    av.q[i].cid = cid; av.q[i].n = (uint8_t)n;
    memcpy(av.q[i].data, p, (size_t)n);
    return 1;
}
static uint8_t av_id(void)
{
    uint8_t id = sig_id++;
    if (!id) id = sig_id++;
    return id;
}
static uint16_t av_le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint16_t av_be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static void av_put16(uint8_t *p, uint16_t x) { p[0] = (uint8_t)x; p[1] = (uint8_t)(x >> 8); }
static void av_putbe16(uint8_t *p, unsigned x) { p[0] = (uint8_t)(x >> 8); p[1] = (uint8_t)x; }
static int av_sig(conn_t *c, int code, uint8_t id, const uint8_t *d, int n)
{
    uint8_t b[40] = { (uint8_t)code, id, (uint8_t)n, 0 };
    if (n < 0 || n > 36) { av_fail(c, "oversize signal"); return 0; }
    memcpy(b + 4, d, (size_t)n);
    if (code == 2 && n == 4)
        kprintf("[BT] audio L2CAP TX queue code=%02x id=%u PSM=%04x SCID=%04x\n", code, id, av_le16(d), av_le16(d + 2));
    else if (code == 3 && n == 8)
        kprintf("[BT] audio L2CAP TX queue code=%02x id=%u DCID=%04x SCID=%04x result=%04x status=%04x\n",
                code, id, av_le16(d), av_le16(d + 2), av_le16(d + 4), av_le16(d + 6));
    else kprintf("[BT] audio L2CAP TX queue code=%02x id=%u len=%d\n", code, id, n);
    return av_queue(c, 1, b, 4 + n);
}
static uint16_t av_cid(void)
{
    if (next_cid < 0x40) next_cid = 0x40;
    return next_cid++;
}
/* Diagnostic build: try the standard AVDTP PSM directly on the user-selected,
   already bonded speaker. Rebuild with 0 to repeat SDP before AVDTP.
   Neither path advertises a full playable audio service yet. */
#ifndef ABM_BT_DIRECT_AVDTP
#define ABM_BT_DIRECT_AVDTP 1
#endif
enum { AV_LOCAL_SEID = 1 };
static const uint8_t av_local_sbc[4] = { 0x33, 0x15, 2, 53 }; /* 44.1/48k, stereo/joint, 16 blocks, 8 subbands, loudness */
static void av_open(conn_t *c, uint16_t psm)
{
    av.lc = av_cid(); av.rc = 0; av.cfg = 0;
    av.conn_id = av_id();
    uint8_t d[4]; av_put16(d, psm); av_put16(d + 2, av.lc);
    av_phase(c, psm == 1 ? AV_SDP_CONN : AV_SIG_CONN);
    audio_link_state = psm == 1 ? BT_LINK_SDP : BT_LINK_AVDTP;
    if (av_sig(c, 2, av.conn_id, d, 4))
        kprintf("[BT] audio L2CAP: opening PSM %04x\n", psm);
}
static void av_incoming(conn_t *c, uint8_t id, uint16_t psm, uint16_t rc);
static void av_start(conn_t *c)
{
    c->audio_phase = AP_PROBE;
    kprintf("[BT] AVDTP: local diagnostic SBC Source SEID %u, %s\n",
            AV_LOCAL_SEID, ABM_BT_DIRECT_AVDTP ? "direct active connection" : "SDP first");
    int asked = 0;
    for (int i = 0; i < c->early_n; i++) asked |= c->early[i].psm == 0x19;
    if (asked) { av_phase(c, AV_SIG_WAIT); audio_link_state = BT_LINK_AVDTP; }   /* it opens the channel: one is enough */
    else av_open(c, ABM_BT_DIRECT_AVDTP ? 0x19 : 1);
    for (int i = 0; i < c->early_n && c->audio_phase == AP_PROBE; i++)
        av_incoming(c, c->early[i].id, c->early[i].psm, c->early[i].scid);
    c->early_n = 0;
}
static void av_config(conn_t *c)
{
    uint8_t d[8] = { 0, 0, 0, 0, 1, 2, 0xa0, 2 };  /* MTU 672, basic mode */
    av_put16(d, av.rc); av.cfg_id = av_id();
    av_phase(c, av.phase == AV_SDP_CONN ? AV_SDP_CFG : AV_SIG_CFG);
    av_sig(c, 4, av.cfg_id, d, 8);
}
/* SDP-first builds open signaling as soon as the SDP close is drained.
   Prefer any peer request already pending; no arbitrary wait timer. */
static void av_sig_wait(conn_t *c)
{
    av.lc = av.rc = 0; av.cfg = 0;
    audio_link_state = BT_LINK_AVDTP;
    av_phase(c, AV_SIG_WAIT);
    kprintf("[BT] audio AVDTP: active open after SDP close\n");
}
static int av_conn_response(conn_t *c, uint8_t id, uint16_t lc, uint16_t rc, uint16_t res)
{
    uint8_t d[8] = { 0 };
    av_put16(d, lc); av_put16(d + 2, rc); av_put16(d + 4, res);
    return av_sig(c, 3, id, d, 8);
}
static void av_command(conn_t *c, uint8_t sig, int seid);
#include "bm_btmedia.h"

static void av_finish_pending(conn_t *c, int accept)
{
    if (!av.pending_rc) return;
    uint16_t lc = av.pending_lc, rc = av.pending_rc;
    uint8_t id = av.pending_id;
    av.pending_lc = av.pending_rc = 0; av.pending_id = 0;
    if (!accept) {
        av_conn_response(c, id, 0, rc, 4);
        return;
    }
    av.lc = lc; av.rc = rc; av.cfg = 0; av.conn_id = 0;
    av_phase(c, AV_SIG_CONN);
    kprintf("[BT] audio L2CAP: accepting incoming AVDTP scid=%04x dcid=%04x\n", rc, lc);
    if (av_conn_response(c, id, lc, rc, 0)) av_config(c);
}
static void av_sdp_accept(conn_t *c, uint8_t id, uint16_t rc);
static void av_incoming(conn_t *c, uint8_t id, uint16_t psm, uint16_t rc)
{
    kprintf("[BT] audio L2CAP: incoming PSM %04x scid=%04x phase=%u\n", psm, rc, av.phase);
    if (psm == 1) { av_sdp_accept(c, id, rc); return; }
    if (psm == 0x19 && av.media.state == AVM_OPENING) {
        av_media_accept(c, id, rc); return;
    }
    /* Before OPEN only the signaling channel is permitted. */
    if (psm != 0x19 || rc < 0x40 ||
        av.phase < AV_SDP_CONN || av.phase > AV_SIG_CONN) {
        av_conn_response(c, id, 0, rc, psm == 0x19 ? 4 : 2);
        return;
    }
    if (av.pending_rc && (av.pending_rc != rc || av.pending_id != id)) {
        av_conn_response(c, id, 0, rc, 4);
        return;
    }
    if (!av.pending_rc) {
        av.pending_lc = av_cid(); av.pending_rc = rc; av.pending_id = id;
    }
    if (av.phase == AV_SIG_WAIT) av_finish_pending(c, 1);
    else av_conn_response(c, id, av.pending_lc, rc, 1); /* pending until SDP or outgoing signaling completes */
}
static void av_command(conn_t *c, uint8_t sig, int seid)
{
    av.label = (uint8_t)((av.label + 1) & 15);
    uint8_t b[3] = { (uint8_t)(av.label << 4), sig, (uint8_t)(seid << 2) };
    av_queue(c, av.rc, b, sig == 1 ? 2 : 3);
}
static void av_try_discover(conn_t *c)
{
    if (av.phase != AV_DISCOVER || av.discover_sent) return;
    if (av.sdps.lc && !av.sdps.replied) {
        kprintf("[BT] AVDTP: waiting for peer SDP query before Discover\n");
        return;
    }
    av.discover_sent = 1;
    c->audio_t = now_ms();
    av_command(c, 1, 0);
    kprintf("[BT] AVDTP TX Discover\n");
}
#include "bm_btsdp.h"

static void av_cfg_ready(conn_t *c)
{
    if (av.cfg != 3) return;
    if (av.phase == AV_SDP_CFG) {
        /* SDP ServiceSearchRequest: UUID Audio Sink (0x110b), max 4 handles. */
        ++av.tid;
        uint8_t b[13] = { 2, (uint8_t)(av.tid >> 8), (uint8_t)av.tid, 0, 8,
                          0x35, 3, 0x19, 0x11, 0x0b, 0, 4, 0 };
        av_phase(c, AV_SDP_QUERY);
        av_queue(c, av.rc, b, sizeof b);
    } else if (av.phase == AV_SIG_CFG) {
        av_phase(c, AV_DISCOVER);
        av_try_discover(c);
    }
}
static void av_sdp_response(conn_t *c, const uint8_t *p, int n)
{
    if (av.phase != AV_SDP_QUERY || n < 5 || av_be16(p + 1) != av.tid) return;
    if (p[0] != 3 || av_be16(p + 3) != n - 5 || n < 10) {
        av_fail(c, "SDP response"); return;
    }
    unsigned total = av_be16(p + 5), count = av_be16(p + 7);
    if (!total || !count || count > total || count > 4 ||
        10 + 4 * count > (unsigned)n) {
        av_fail(c, "no Audio Sink SDP record"); return;
    }
    unsigned pos = 9 + 4 * count;
    if (p[pos] > 16 || pos + 1u + p[pos] != (unsigned)n) {
        av_fail(c, "invalid SDP continuation"); return;
    }
    /* A matching handle suffices, even if SDP offers more records later. */
    kprintf("[BT] SDP: Audio Sink found (%u record(s))\n", total);
    uint8_t d[4]; av_put16(d, av.rc); av_put16(d + 2, av.lc);
    av.close_id = av_id();
    av_phase(c, AV_SDP_CLOSE);
    av_sig(c, 6, av.close_id, d, 4);
}
static void av_next_endpoint(conn_t *c)
{
    for (unsigned i = 1; i < 63; ++i) if (av.candidates & (UINT64_C(1) << i)) {
        av.candidates &= ~(UINT64_C(1) << i);
        av.seid = (uint8_t)i;
        av_phase(c, AV_CAPS);
        av_command(c, 2, (int)i); /* GetCapabilities */
        return;
    }
    av_fail(c, "no free SBC audio sink endpoint");
}
static void av_caps(conn_t *c, const uint8_t *p, int n)
{
    int transport = 0, sbc_ok = 0;
    uint8_t sbc[4] = { 0 };
    while (n >= 2) {
        int cat = p[0], k = p[1];
        p += 2; n -= 2;
        if (k > n) { av_fail(c, "truncated AVDTP capabilities"); return; }
        if (cat == 1 && !k) transport = 1;
        if (cat == 7 && k == 6 && (p[0] >> 4) == 0 && p[1] == 0) {
            /* SBC codec info: frequency/channel modes, blocks/subbands/
               allocation, minimum and maximum bitpool. */
            if ((p[2] & av_local_sbc[0] & 0xf0) && (p[2] & av_local_sbc[0] & 0x0f) &&
                (p[3] & av_local_sbc[1] & 0xf0) && (p[3] & av_local_sbc[1] & 0x0c) &&
                (p[3] & av_local_sbc[1] & 3) &&
                p[4] >= 2 && p[4] <= av_local_sbc[3] && p[4] <= p[5] && p[5] <= 250) {
                memcpy(sbc, p + 2, 4); sbc_ok = 1;
            }
        }
        p += k; n -= k;
    }
    if (n) { av_fail(c, "truncated category header"); return; }
    if (!transport || !sbc_ok) { av_next_endpoint(c); return; }
    memcpy(av.sbc, sbc, 4);
    av_phase(c, AV_READY);
    audio_link_state = BT_LINK_READY;
    audio_calls = 0;
    kprintf("[BT] AVDTP: SBC sink SEID %u caps %02x %02x bitpool %u..%u\n",
            av.seid, sbc[0], sbc[1], sbc[2], sbc[3]);
    say("SBC bereit (kein Stream)", "SBC ready (no stream)", -1);
}
/* Peer commands are independent of our outstanding transaction label.
   Negotiate a single media transport but never START without a data plane. */
static void av_peer_command(conn_t *c, unsigned label, unsigned sig, const uint8_t *p, int n)
{
    uint8_t b[12] = { (uint8_t)((label << 4) | 2), (uint8_t)sig };
    kprintf("[BT] AVDTP RX command signal=%02x label=%u len=%d\n", sig, label, n);
    if (sig == 1 && n == 0) { /* Discover: free audio Source SEP */
        b[2] = (AV_LOCAL_SEID << 2) | (av.media.state != AVM_FREE ? 2 : 0);
        b[3] = 0; /* media type audio, TSEP Source */
        av_queue(c, av.rc, b, 4);
        return;
    }
    if ((sig == 2 || sig == 0x0c) && n == 1 && p[0] == (AV_LOCAL_SEID << 2)) {
        b[2] = 1; b[3] = 0; /* Media Transport */
        b[4] = 7; b[5] = 6; /* Media Codec, 6 bytes */
        b[6] = 0; b[7] = 0; /* Audio, SBC */
        memcpy(b + 8, av_local_sbc, 4);
        av_queue(c, av.rc, b, 12);
        kprintf("[BT] AVDTP TX local SBC Source capabilities SEID %u\n", AV_LOCAL_SEID);
        return;
    }
    if (av_stream_command(c, label, sig, p, n)) return;
    b[0] = (uint8_t)((label << 4) | 3); /* response reject */
    if (sig == 1 || sig == 2 || sig == 0x0c) {
        b[2] = (sig == 1 || n != 1) ? 0x11 : 0x12; /* BAD_LENGTH / BAD_ACP_SEID */
        av_queue(c, av.rc, b, 3);
    } else if (sig == 3 || sig == 5 || sig == 7 || sig == 9) {
        /* configuration reject: service category; start/suspend: ACP SEID */
        b[2] = (sig == 7 || sig == 9) && n ? p[0] : 0;
        b[3] = 0x19; /* NOT_SUPPORTED_COMMAND */
        av_queue(c, av.rc, b, 4);
    } else if (sig >= 4 && sig <= 0x0b) {
        b[2] = 0x19;
        av_queue(c, av.rc, b, 3);
    } else {
        b[0] = (uint8_t)((label << 4) | 1); /* General Reject: unknown signal */
        av_queue(c, av.rc, b, 2);
    }
}
static void av_response(conn_t *c, const uint8_t *p, int n)
{
    if (n < 2) return;
    unsigned type = p[0] & 3, packet = (p[0] >> 2) & 3, label = p[0] >> 4;
    if (packet) { /* protocol-level fragments are deliberately not implemented */
        if (type && label == av.label && av.phase != AV_READY)
            av_fail(c, "fragmented AVDTP signaling");
        return;
    }
    unsigned sig = p[1] & 63;
    if (!type) {
        av_peer_command(c, label, sig, p + 2, n - 2);
        return;
    }
    if (label != av.label) return;
    if (sig == 7 && av.media.state == AVM_STARTING) { av_start_answer(c, type, p + 2, n - 2); return; }
    if (av.phase == AV_DISCOVER && av.discover_sent && sig == 1) {
        if (type != 2 || n < 4 || (n & 1)) { av_fail(c, "AVDTP Discover response"); return; }
        av.candidates = 0;
        for (int i = 2; i < n; i += 2) {
            unsigned seid = p[i] >> 2;
            if (seid && seid < 63 && !(p[i] & 2) &&
                (p[i + 1] >> 4) == 0 && (p[i + 1] & 8))
                av.candidates |= UINT64_C(1) << seid;
        }
        av_next_endpoint(c);
    } else if (av.phase == AV_CAPS && sig == 2) {
        if (type == 2) av_caps(c, p + 2, n - 2);
        else av_next_endpoint(c);
    }
}
static void av_signal(conn_t *c, const uint8_t *p, int n)
{
    while (n >= 4 && c->audio_phase == AP_PROBE) {
        unsigned code = p[0], id = p[1], len = av_le16(p + 2);
        const uint8_t *d = p + 4;
        if (len > (unsigned)(n - 4)) return;
        if (av_media_signal(c, code, id, d, len) || av_sdp_signal(c, code, id, d, len)) {
            p += 4 + len; n -= (int)(4 + len);
            continue;
        }
        switch (code) {
        case 2: /* incoming connection request */
            if (len == 4) av_incoming(c, (uint8_t)id, av_le16(d), av_le16(d + 2));
            break;
        case 3: /* connection response */
            if (len >= 8) {
                unsigned rc = av_le16(d), scid = av_le16(d + 2);
                unsigned res = av_le16(d + 4), status = av_le16(d + 6);
                kprintf("[BT] audio L2CAP: response id=%u dcid=%04x scid=%04x result=%04x status=%04x phase=%u\n",
                        id, rc, scid, res, status, av.phase);
                if (id != av.conn_id || scid != av.lc ||
                    (av.phase != AV_SDP_CONN && av.phase != AV_SIG_CONN)) break;
                if (res == 1) break; /* pending */
                if (res || rc < 0x40) {
                    if (av.phase == AV_SIG_CONN && av.pending_rc) av_finish_pending(c, 1);
                    else av_fail(c, "L2CAP connection refused");
                    break;
                }
                if (av.phase == AV_SIG_CONN && av.pending_rc) av_finish_pending(c, 0);
                if (c->audio_phase != AP_PROBE) break;
                av.rc = (uint16_t)rc; av_config(c);
            }
            break;
        case 4: /* configuration request */
            if (len >= 4 && av.rc && av_le16(d) == av.lc) {
                uint8_t r[6] = { 0 };
                av_put16(r, av.rc);
                if (av_le16(d + 2)) { av_fail(c, "continued L2CAP configuration"); break; }
                for (unsigned k = 4; k < len;) {
                    if (len - k < 2 || d[k + 1] > len - k - 2) {
                        av_fail(c, "invalid L2CAP option"); break;
                    }
                    unsigned opt = d[k], size = d[k + 1];
                    if (opt == 1 && size == 2 && av_le16(d + k + 2) >= 48) { /* MTU */ }
                    else if (opt == 2 && size == 2) { /* flush timeout */ }
                    else if (opt == 4 && size == 9 && d[k + 2] == 0) { /* explicitly basic mode */ }
                    else if (!(opt & 0x80)) { av_fail(c, "unsupported L2CAP option"); break; }
                    k += 2 + size;
                }
                if (c->audio_phase != AP_PROBE) break;
                if (av_sig(c, 5, (uint8_t)id, r, 6)) {
                    av.cfg |= 2; av_cfg_ready(c);
                }
            }
            break;
        case 5: /* configuration response */
            if (len >= 6 && av.rc && id == av.cfg_id && av_le16(d) == av.lc &&
                (av.phase == AV_SDP_CFG || av.phase == AV_SIG_CFG)) {
                if (av_le16(d + 4) == 4) break; /* pending */
                if (av_le16(d + 2) || av_le16(d + 4)) {
                    av_fail(c, "L2CAP configuration refused"); break;
                }
                av.cfg |= 1; av_cfg_ready(c);
            }
            break;
        case 6: /* remote disconnect */
            if (len == 4 && av.rc && av_le16(d) == av.lc && av_le16(d + 2) == av.rc) {
                if (!av_sig(c, 7, (uint8_t)id, d, 4)) break;
                if (av.phase == AV_SDP_CLOSE) av_sig_wait(c);
                else av_fail(c, "remote closed channel");
            }
            break;
        case 7: /* response to SDP channel close */
            if (len == 4 && id == av.close_id && av.phase == AV_SDP_CLOSE &&
                av_le16(d) == av.rc && av_le16(d + 2) == av.lc) {
                kprintf("[BT] audio L2CAP: SDP closed, starting AVDTP\n");
                av_sig_wait(c);
            }
            break;
        case 0x0a: /* standard information query; basic mode only */
            if (len == 2) {
                uint16_t type = av_le16(d);
                uint8_t r[12] = { d[0], d[1], 0, 0 };
                kprintf("[BT] audio L2CAP: information request type=%04x\n", type);
                if (type == 2) av_sig(c, 0x0b, (uint8_t)id, r, 8); /* features mask 0 */
                else {
                    r[2] = 1; /* not supported; no optional fixed channels advertised */
                    av_sig(c, 0x0b, (uint8_t)id, r, 4);
                }
            }
            break;
        case 1:
            if ((id == av.conn_id && (av.phase == AV_SDP_CONN || av.phase == AV_SIG_CONN)) ||
                (id == av.cfg_id && (av.phase == AV_SDP_CFG || av.phase == AV_SIG_CFG)) ||
                (id == av.close_id && av.phase == AV_SDP_CLOSE))
                av_fail(c, "L2CAP command rejected");
            break;
        default: break;
        }
        p += 4 + len; n -= (int)(4 + len);
    }
}
static void audio_probe_rx(conn_t *c, uint16_t cid, const uint8_t *p, int n)
{
    if (av.owner != c || c->audio_phase != AP_PROBE) return;
    if (cid == 1) av_signal(c, p, n);
    else if (cid && cid == av.sdps.lc) {
        if (av.sdps.cfg == 3) av_sdp_request(c, p, n);
        else kprintf("[BT] SDP server: request before channel configuration\n");
    }
    else if (cid && cid == av.media.lc) {
        /* Source only; no recording or playback of unexpected media. */
    }
    else if (cid && cid == av.lc && av.cfg == 3) {
        if (av.phase == AV_SDP_QUERY) av_sdp_response(c, p, n);
        else if (av.phase == AV_DISCOVER || av.phase == AV_CAPS || av.phase == AV_READY)
            av_response(c, p, n);
    }
}
static void av_service(void)
{
    conn_t *c = av.owner;
    if (!c) return;
    if (!c->used || !c->audio) { av_gone(c); return; }
    if (c->audio_phase != AP_PROBE) return;
    if ((av.media.state == AVM_OPENING || av.media.state == AVM_CLOSING) &&
        now_ms() - av.media.t >= 10000) {
        av_fail(c, "media channel timeout");
        return;
    }
    if (av.phase == AV_SIG_WAIT && av.qr == av.qw) {
        if (av.pending_rc) av_finish_pending(c, 1);
        else av_open(c, 0x19);
    }
    if (c->audio_phase == AP_PROBE) av_media_service(c);
    if (c->audio_phase != AP_PROBE || av.qr == av.qw || acl_credits <= 0) return;
    unsigned i = av.qr & 7;
    if (av.q[i].n + 4 > acl_mtu) { av_fail(c, "ACL MTU too small"); return; }
    if (acl_send(c, av.q[i].cid, av.q[i].data, av.q[i].n) == 0) av.qr++;
}
