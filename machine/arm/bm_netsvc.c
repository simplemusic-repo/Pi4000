/* bm_netsvc.c — Pi4000: the network services beside the file page (v1.28).
 *
 *  - SMB on TCP 445: the share \\PI4000\amiga for the Windows Explorer and
 *    the Mac Finder (the protocol itself is bm_smb.c; here is only the
 *    NetBIOS framing on lwIP's raw TCP);
 *  - WS-Discovery (UDP 3702 + HTTP 5357): the Pi appears under "Netzwerk"
 *    in the Windows Explorer, the way wsdd does it for Samba;
 *  - LLMNR (UDP 5355): Windows finds the name "PI4000" itself.
 * The Mac finds the Pi through mDNS (_smb._tcp, in bm_net.c).
 *
 * Runs on core 2 with the rest of the network, like every card access.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <support.h>
#include <tlsf.h>
#include "bm_fat.h"
#include "bm_wlan.h"
#include "bm_smb.h"

#include "lwip/tcp.h"
#include "lwip/udp.h"
#include "lwip/igmp.h"
#include "lwip/netif.h"
#include "lwip/priv/tcp_priv.h"

extern void kprintf(const char *fmt, ...);
extern int snprintf(char *buf, size_t size, const char *fmt, ...);
extern uint32_t bm_net_rand(void);
extern int bm_net_ip(char *out);

#define ALLOC(n) tlsf_malloc(tlsf, (n))
#define FREE(p)  tlsf_free(tlsf, (p))

static int str_has(const char *s, int n, const char *w)
{
    int l = (int)strlen(w);
    for (int i = 0; i + l <= n; i++) if (!memcmp(s + i, w, (size_t)l)) return i;
    return -1;
}

/* ===================================================================== SMB */

#define SMB_INCAP (100 * 1024)
#define SMB_MAXCONN 4

typedef struct {
    struct tcp_pcb *pcb;
    smb_conn_t *s;
    uint8_t *in;  uint32_t inlen;
    uint8_t *out; uint32_t olen, opos;
} sc_t;

static sc_t *sconn[SMB_MAXCONN];

static void sc_free(sc_t *c)
{
    for (int i = 0; i < SMB_MAXCONN; i++) if (sconn[i] == c) sconn[i] = 0;
    if (c->s) bm_smb_free(c->s);
    if (c->in) FREE(c->in);
    if (c->out) FREE(c->out);
    FREE(c);
}
static void sc_close(sc_t *c)
{
    struct tcp_pcb *p = c->pcb;
    if (p) {
        tcp_arg(p, 0); tcp_recv(p, 0); tcp_sent(p, 0); tcp_err(p, 0); tcp_poll(p, 0, 0);
        if (tcp_close(p) != ERR_OK) tcp_abort(p);
    }
    c->pcb = 0;
    sc_free(c);
}
static void sc_push(sc_t *c)
{
    while (c->opos < c->olen) {
        uint32_t room = tcp_sndbuf(c->pcb), n = c->olen - c->opos;
        if (n > room) n = room;
        if (n > 0xffff) n = 0xffff;
        if (!n) break;
        if (tcp_write(c->pcb, c->out + c->opos, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK) break;
        c->opos += n;
    }
    tcp_output(c->pcb);
    if (c->opos >= c->olen) c->opos = c->olen = 0;
}
/* answer every whole message in the input, as long as the answers go out */
static int sc_work(sc_t *c)
{
    while (!c->olen && c->inlen >= 4) {
        uint32_t len = ((uint32_t)c->in[1] << 16) | ((uint32_t)c->in[2] << 8) | c->in[3];
        if (c->in[0] != 0) {                               /* not a session message: keep-alive etc. */
            if (c->in[0] != 0x85) return -1;
        }
        if (len + 4 > SMB_INCAP) return -1;
        if (c->inlen < len + 4) break;
        if (c->in[0] == 0 && len) {
            uint32_t r = bm_smb_process(c->s, c->in + 4, len, c->out, BM_SMB_OUTCAP);
            c->olen = r; c->opos = 0;
        }
        memmove(c->in, c->in + 4 + len, c->inlen - 4 - len);
        c->inlen -= 4 + len;
        if (c->olen) sc_push(c);
    }
    return 0;
}
static err_t sc_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    sc_t *c = arg;
    (void)err;
    if (!c) { if (p) pbuf_free(p); return ERR_OK; }
    if (!p) { sc_close(c); return ERR_OK; }
    /* still answering, or no room: lwIP keeps it and offers it again (bm_netsvc_poll) */
    if (c->olen || c->inlen + p->tot_len > SMB_INCAP) return ERR_MEM;
    pbuf_copy_partial(p, c->in + c->inlen, p->tot_len, 0);
    c->inlen += p->tot_len;
    tcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    if (sc_work(c)) {
        tcp_arg(pcb, 0); tcp_recv(pcb, 0); tcp_sent(pcb, 0); tcp_err(pcb, 0);
        tcp_abort(pcb);
        c->pcb = 0;
        sc_free(c);
        return ERR_ABRT;
    }
    return ERR_OK;
}
static err_t sc_sent(void *arg, struct tcp_pcb *pcb, u16_t len)
{
    sc_t *c = arg;
    (void)pcb; (void)len;
    if (!c) return ERR_OK;
    if (c->olen) sc_push(c);
    return ERR_OK;
}
static void sc_err(void *arg, err_t err)
{
    sc_t *c = arg;
    (void)err;
    if (!c) return;
    c->pcb = 0;                                          /* already gone */
    sc_free(c);
}
static err_t sc_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg;
    if (err != ERR_OK || !pcb) return ERR_VAL;
    int slot = -1;
    for (int i = 0; i < SMB_MAXCONN; i++) if (!sconn[i]) { slot = i; break; }
    sc_t *c = slot < 0 ? 0 : ALLOC(sizeof *c);
    if (c) {
        memset(c, 0, sizeof *c);
        c->in = ALLOC(SMB_INCAP);
        c->out = ALLOC(BM_SMB_OUTCAP);
        c->s = bm_smb_new();
        if (!c->in || !c->out || !c->s) { sc_free(c); c = 0; }
    }
    if (!c) { tcp_abort(pcb); return ERR_ABRT; }
    c->pcb = pcb;
    sconn[slot] = c;
    tcp_arg(pcb, c);
    tcp_recv(pcb, sc_recv);
    tcp_sent(pcb, sc_sent);
    tcp_err(pcb, sc_err);
    tcp_nagle_disable(pcb);
    return ERR_OK;
}

/* ============================================================ WS-Discovery */

#define WSD_PORT 3702
#define WSD_HTTP 5357

static struct udp_pcb *wsd_udp, *llmnr_udp;
static char dev_uuid[40];
static uint32_t wsd_instance, wsd_msgno;
static int wsd_hello_left;
static uint32_t wsd_hello_at;
static ip4_addr_t wsd_group, llmnr_group;

static void new_uuid(char *o)
{
    uint32_t a = bm_net_rand(), b = bm_net_rand(), c = bm_net_rand(), d = bm_net_rand();
    snprintf(o, 40, "%08x-%04x-4%03x-%04x-%04x%08x", a, b & 0xffff, (b >> 16) & 0xfff,
             (c & 0x3fff) | 0x8000, (c >> 16) & 0xffff, d);
}

static const char ns_head[] =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
    "<soap:Envelope xmlns:soap=\"http://www.w3.org/2003/05/soap-envelope\""
    " xmlns:wsa=\"http://schemas.xmlsoap.org/ws/2004/08/addressing\""
    " xmlns:wsd=\"http://schemas.xmlsoap.org/ws/2005/04/discovery\""
    " xmlns:wsx=\"http://schemas.xmlsoap.org/ws/2004/09/mex\""
    " xmlns:wsdp=\"http://schemas.xmlsoap.org/ws/2006/02/devprof\""
    " xmlns:pnpx=\"http://schemas.microsoft.com/windows/pnpx/2005/10\""
    " xmlns:pub=\"http://schemas.microsoft.com/windows/pub/2005/07\">";

/* a whole SOAP message: header (To, Action, MessageID, RelatesTo?, AppSequence?) + body */
static int soap(char *o, int cap, const char *to, const char *action, const char *relates, int appseq, const char *body)
{
    char mid[40];
    new_uuid(mid);
    char rel[120] = "", seq[160] = "";
    if (relates && relates[0]) snprintf(rel, sizeof rel, "<wsa:RelatesTo>%s</wsa:RelatesTo>", relates);
    if (appseq) snprintf(seq, sizeof seq, "<wsd:AppSequence InstanceId=\"%u\" SequenceId=\"urn:uuid:%s\" MessageNumber=\"%u\"/>",
                         wsd_instance, dev_uuid, ++wsd_msgno);
    int n = snprintf(o, (size_t)cap, "%s<soap:Header><wsa:To>%s</wsa:To><wsa:Action>%s</wsa:Action>"
                    "<wsa:MessageID>urn:uuid:%s</wsa:MessageID>%s%s</soap:Header><soap:Body>%s</soap:Body></soap:Envelope>",
                    ns_head, to, action, mid, rel, seq, body);
    return n < cap ? n : cap - 1;
}

#define WSD_NS "http://schemas.xmlsoap.org/ws/2005/04/discovery/"
#define ANON   "http://schemas.xmlsoap.org/ws/2004/08/addressing/role/anonymous"
#define TYPES  "wsdp:Device pub:Computer"

static void udp_out(struct udp_pcb *u, const char *m, int n, const ip_addr_t *to, u16_t port)
{
    if (n <= 0) return;
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)n, PBUF_RAM);
    if (!p) return;
    memcpy(p->payload, m, (size_t)n);
    udp_sendto(u, p, to, port);
    pbuf_free(p);
}

static char *xbuf;                                       /* 4 KB, for one message at a time */
#define XCAP 4096

static void wsd_hello(void)
{
    char ip[16], body[600];
    if (!wsd_udp || !bm_net_ip(ip)) return;
    snprintf(body, sizeof body, "<wsd:Hello><wsa:EndpointReference><wsa:Address>urn:uuid:%s</wsa:Address>"
             "</wsa:EndpointReference><wsd:Types>" TYPES "</wsd:Types><wsd:XAddrs>http://%s:%d/%s</wsd:XAddrs>"
             "<wsd:MetadataVersion>1</wsd:MetadataVersion></wsd:Hello>", dev_uuid, ip, WSD_HTTP, dev_uuid);
    int n = soap(xbuf, XCAP, "urn:schemas-xmlsoap-org:ws:2005:04:discovery", WSD_NS "Hello", 0, 1, body);
    ip_addr_t g; ip_addr_copy_from_ip4(g, wsd_group);
    udp_out(wsd_udp, xbuf, n, &g, WSD_PORT);
}

/* the text inside the first element whose name ends in tag ("Action", ...) */
static int x_text(const char *m, int n, const char *tag, char *out, int max)
{
    char k[40];
    snprintf(k, sizeof k, ":%s", tag);
    int kl = (int)strlen(k);
    for (int i = 0; i + kl < n; i++) {
        if (m[i] != ':' || memcmp(m + i, k, (size_t)kl)) continue;
        int j = i + kl;
        if (m[j] != '>' && m[j] != ' ') continue;
        int s = i; while (s > 0 && m[s] != '<') s--;
        if (m[s + 1] == '/') continue;                   /* a closing tag */
        while (j < n && m[j] != '>') j++;
        if (j >= n || m[j - 1] == '/') { out[0] = 0; return 0; }
        j++;
        int o = 0;
        while (j < n && m[j] != '<' && o < max - 1) out[o++] = m[j++];
        while (o && (out[o - 1] == ' ' || out[o - 1] == '\n' || out[o - 1] == '\r' || out[o - 1] == '\t')) o--;
        int b = 0; while (b < o && (out[b] == ' ' || out[b] == '\n' || out[b] == '\r' || out[b] == '\t')) b++;
        memmove(out, out + b, (size_t)(o - b));
        out[o - b] = 0;
        return 1;
    }
    out[0] = 0;
    return 0;
}

static void wsd_recv(void *arg, struct udp_pcb *u, struct pbuf *p, const ip_addr_t *from, u16_t port)
{
    (void)arg;
    char ip[16];
    if (!p) return;
    if (p->tot_len > XCAP - 1 || !bm_net_ip(ip)) { pbuf_free(p); return; }
    char *m = ALLOC(XCAP);
    if (!m) { pbuf_free(p); return; }
    int n = pbuf_copy_partial(p, m, p->tot_len, 0);
    m[n] = 0;
    pbuf_free(p);
    char action[120], mid[100], body[700];
    x_text(m, n, "Action", action, sizeof action);
    x_text(m, n, "MessageID", mid, sizeof mid);
    int a = (int)strlen(action);
    if (a > 6 && !strcmp(action + a - 6, "/Probe")) {
        char types[160];
        int has = x_text(m, n, "Types", types, sizeof types);
        if (!has || !types[0] || str_has(types, (int)strlen(types), "Device") >= 0 || str_has(types, (int)strlen(types), "Computer") >= 0) {
            snprintf(body, sizeof body, "<wsd:ProbeMatches><wsd:ProbeMatch><wsa:EndpointReference><wsa:Address>urn:uuid:%s</wsa:Address>"
                     "</wsa:EndpointReference><wsd:Types>" TYPES "</wsd:Types><wsd:XAddrs>http://%s:%d/%s</wsd:XAddrs>"
                     "<wsd:MetadataVersion>1</wsd:MetadataVersion></wsd:ProbeMatch></wsd:ProbeMatches>", dev_uuid, ip, WSD_HTTP, dev_uuid);
            int k = soap(xbuf, XCAP, ANON, WSD_NS "ProbeMatches", mid, 1, body);
            udp_out(u, xbuf, k, from, port);
        }
    } else if (a > 8 && !strcmp(action + a - 8, "/Resolve")) {
        char addr[100];
        x_text(m, n, "Address", addr, sizeof addr);
        if (str_has(addr, (int)strlen(addr), dev_uuid) >= 0) {
            snprintf(body, sizeof body, "<wsd:ResolveMatches><wsd:ResolveMatch><wsa:EndpointReference><wsa:Address>urn:uuid:%s</wsa:Address>"
                     "</wsa:EndpointReference><wsd:Types>" TYPES "</wsd:Types><wsd:XAddrs>http://%s:%d/%s</wsd:XAddrs>"
                     "<wsd:MetadataVersion>1</wsd:MetadataVersion></wsd:ResolveMatch></wsd:ResolveMatches>", dev_uuid, ip, WSD_HTTP, dev_uuid);
            int k = soap(xbuf, XCAP, ANON, WSD_NS "ResolveMatches", mid, 1, body);
            udp_out(u, xbuf, k, from, port);
        }
    }
    FREE(m);
}

/* the device's description, asked by HTTP POST to :5357/<uuid> (WS-Transfer Get) */
typedef struct { struct tcp_pcb *pcb; char *b; int n; char *out; int olen, opos; } wh_t;

static void wh_close(wh_t *h)
{
    if (h->pcb) {
        tcp_arg(h->pcb, 0); tcp_recv(h->pcb, 0); tcp_sent(h->pcb, 0); tcp_err(h->pcb, 0);
        if (tcp_close(h->pcb) != ERR_OK) tcp_abort(h->pcb);
    }
    if (h->b) FREE(h->b);
    if (h->out) FREE(h->out);
    FREE(h);
}
static void wh_push(wh_t *h)
{
    int n = h->olen - h->opos, room = (int)tcp_sndbuf(h->pcb);
    if (n > room) n = room;
    if (n > 0 && tcp_write(h->pcb, h->out + h->opos, (u16_t)n, TCP_WRITE_FLAG_COPY) == ERR_OK) h->opos += n;
    tcp_output(h->pcb);
}
static void wh_answer(wh_t *h)
{
    char mid[100], body[1800];
    x_text(h->b, h->n, "MessageID", mid, sizeof mid);
    snprintf(body, sizeof body,
        "<wsx:Metadata>"
        "<wsx:MetadataSection Dialect=\"http://schemas.xmlsoap.org/ws/2006/02/devprof/ThisDevice\"><wsdp:ThisDevice>"
        "<wsdp:FriendlyName>Pi4000</wsdp:FriendlyName><wsdp:FirmwareVersion>1.0</wsdp:FirmwareVersion>"
        "<wsdp:SerialNumber>4000</wsdp:SerialNumber></wsdp:ThisDevice></wsx:MetadataSection>"
        "<wsx:MetadataSection Dialect=\"http://schemas.xmlsoap.org/ws/2006/02/devprof/ThisModel\"><wsdp:ThisModel>"
        "<wsdp:Manufacturer>Pi4000</wsdp:Manufacturer><wsdp:ModelName>Pi4000</wsdp:ModelName>"
        "<pnpx:DeviceCategory>Computers</pnpx:DeviceCategory></wsdp:ThisModel></wsx:MetadataSection>"
        "<wsx:MetadataSection Dialect=\"http://schemas.xmlsoap.org/ws/2006/02/devprof/Relationship\">"
        "<wsdp:Relationship Type=\"http://schemas.xmlsoap.org/ws/2006/02/devprof/host\"><wsdp:Host>"
        "<wsa:EndpointReference><wsa:Address>urn:uuid:%s</wsa:Address></wsa:EndpointReference>"
        "<wsdp:Types>pub:Computer</wsdp:Types><wsdp:ServiceId>urn:uuid:%s</wsdp:ServiceId>"
        "<pub:Computer>PI4000/Workgroup:WORKGROUP</pub:Computer></wsdp:Host></wsdp:Relationship></wsx:MetadataSection>"
        "</wsx:Metadata>", dev_uuid, dev_uuid);
    char *x = ALLOC(XCAP);
    if (!x) { wh_close(h); return; }
    int n = soap(x, XCAP, ANON, "http://schemas.xmlsoap.org/ws/2004/09/transfer/GetResponse", mid, 0, body);
    h->out = ALLOC((size_t)n + 200);
    if (!h->out) { FREE(x); wh_close(h); return; }
    h->olen = snprintf(h->out, (size_t)n + 200, "HTTP/1.1 200 OK\r\nContent-Type: application/soap+xml\r\n"
                       "Content-Length: %d\r\nConnection: close\r\n\r\n", n);
    memcpy(h->out + h->olen, x, (size_t)n);
    h->olen += n;
    FREE(x);
    wh_push(h);
}
static err_t wh_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    wh_t *h = arg;
    (void)err;
    if (!p) { if (h) wh_close(h); return ERR_OK; }
    if (!h || h->out) { tcp_recved(pcb, p->tot_len); pbuf_free(p); return ERR_OK; }
    int k = p->tot_len;
    if (h->n + k > 16383) {
        pbuf_free(p);
        tcp_arg(pcb, 0); tcp_recv(pcb, 0); tcp_sent(pcb, 0); tcp_err(pcb, 0);
        tcp_abort(pcb);
        h->pcb = 0;
        wh_close(h);
        return ERR_ABRT;
    }
    pbuf_copy_partial(p, h->b + h->n, (u16_t)k, 0);
    h->n += k;
    h->b[h->n] = 0;
    tcp_recved(pcb, (u16_t)k);
    pbuf_free(p);
    int e = str_has(h->b, h->n, "\r\n\r\n");
    if (e < 0) return ERR_OK;
    int cl = 0, c = str_has(h->b, e, "ength:");               /* Content-Length / content-length */
    if (c >= 0) { c += 6; while (h->b[c] == ' ') c++; while (h->b[c] >= '0' && h->b[c] <= '9') cl = cl * 10 + (h->b[c++] - '0'); }
    if (h->n < e + 4 + cl) return ERR_OK;
    wh_answer(h);
    return ERR_OK;
}
static err_t wh_sent(void *arg, struct tcp_pcb *pcb, u16_t len)
{
    wh_t *h = arg;
    (void)pcb; (void)len;
    if (!h || !h->out) return ERR_OK;
    if (h->opos < h->olen) wh_push(h);
    else if (tcp_sndqueuelen(h->pcb) == 0) wh_close(h);
    return ERR_OK;
}
static void wh_err(void *arg, err_t err) { wh_t *h = arg; (void)err; if (h) { h->pcb = 0; wh_close(h); } }
static err_t wh_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg;
    if (err != ERR_OK || !pcb) return ERR_VAL;
    wh_t *h = ALLOC(sizeof *h);
    if (h) { memset(h, 0, sizeof *h); h->b = ALLOC(16384); if (!h->b) { FREE(h); h = 0; } }
    if (!h) { tcp_abort(pcb); return ERR_ABRT; }
    h->pcb = pcb;
    tcp_arg(pcb, h); tcp_recv(pcb, wh_recv); tcp_sent(pcb, wh_sent); tcp_err(pcb, wh_err);
    return ERR_OK;
}

/* ================================================================== LLMNR */

static void llmnr_recv(void *arg, struct udp_pcb *u, struct pbuf *p, const ip_addr_t *from, u16_t port)
{
    (void)arg;
    uint8_t q[300], ipb[4];
    char ip[16];
    if (!p) return;
    int n = p->tot_len > sizeof q ? 0 : pbuf_copy_partial(p, q, p->tot_len, 0);
    pbuf_free(p);
    if (n < 12 + 1 + 4 || (q[2] & 0x80) || q[4] || q[5] != 1 || !bm_net_ip(ip)) return;
    /* one label: "pi4000" */
    int l = q[12];
    if (l != 6 || 13 + l + 1 + 4 > n || q[13 + l] != 0) return;
    const char *me = "pi4000";
    for (int i = 0; i < 6; i++) { char c = (char)q[13 + i]; if (c >= 'A' && c <= 'Z') c += 32; if (c != me[i]) return; }
    int qe = 13 + l + 1;
    uint16_t qt = (uint16_t)(q[qe] << 8 | q[qe + 1]);
    if (qt != 1 && qt != 255) return;                         /* A or ANY */
    ip4_addr_t a;
    if (!ip4addr_aton(ip, &a)) return;
    memcpy(ipb, &a.addr, 4);
    uint8_t r[320];
    int k = qe + 4;
    memcpy(r, q, (size_t)k);
    r[2] = 0x80; r[3] = 0;                                    /* response */
    r[6] = 0; r[7] = 1; r[8] = r[9] = r[10] = r[11] = 0;      /* one answer */
    r[k++] = 0xc0; r[k++] = 12;                               /* the name above */
    r[k++] = 0; r[k++] = 1; r[k++] = 0; r[k++] = 1;           /* A, IN */
    r[k++] = 0; r[k++] = 0; r[k++] = 0; r[k++] = 30;          /* TTL 30 s */
    r[k++] = 0; r[k++] = 4;
    memcpy(r + k, ipb, 4); k += 4;
    udp_out(u, (const char *)r, k, from, port);
}

/* ================================================================= glue */

static int started;

void bm_netsvc_start(void)
{
    if (started) return;
    started = 1;
    xbuf = ALLOC(XCAP);
    struct tcp_pcb *p = tcp_new();
    if (p && tcp_bind(p, IP_ANY_TYPE, 445) == ERR_OK) {
        p = tcp_listen(p);
        tcp_accept(p, sc_accept);
        kprintf("[NET] SMB on port 445 (\\\\PI4000\\amiga)\n");
    } else if (p) tcp_close(p);
    /* WS-Discovery */
    new_uuid(dev_uuid);
    {   /* the same UUID every time for the same Pi: from its MAC */
        const uint8_t *m = bm_wlan_mac();
        snprintf(dev_uuid, sizeof dev_uuid, "50340000-4000-4000-8000-%02x%02x%02x%02x%02x%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
    }
    wsd_instance = bm_net_rand() & 0x7fffffff;
    IP4_ADDR(&wsd_group, 239, 255, 255, 250);
    IP4_ADDR(&llmnr_group, 224, 0, 0, 252);
    wsd_udp = udp_new_ip_type(IPADDR_TYPE_V4);
    if (wsd_udp && udp_bind(wsd_udp, IP_ANY_TYPE, WSD_PORT) == ERR_OK) udp_recv(wsd_udp, wsd_recv, 0);
    llmnr_udp = udp_new_ip_type(IPADDR_TYPE_V4);
    if (llmnr_udp && udp_bind(llmnr_udp, IP_ANY_TYPE, 5355) == ERR_OK) udp_recv(llmnr_udp, llmnr_recv, 0);
    p = tcp_new();
    if (p && tcp_bind(p, IP_ANY_TYPE, WSD_HTTP) == ERR_OK) { p = tcp_listen(p); tcp_accept(p, wh_accept); }
    else if (p) tcp_close(p);
}

/* an address from DHCP: join the groups, say hello (three times, a second apart) */
void bm_netsvc_addr(void)
{
    if (!started) return;
    struct netif *n = netif_default;
    if (n) { igmp_joingroup_netif(n, &wsd_group); igmp_joingroup_netif(n, &llmnr_group); }
    wsd_hello_left = 3;
    wsd_hello_at = bm_wlan_ms();
}

void bm_netsvc_poll(void)
{
    if (!started) return;
    /* SMB: data lwIP still holds for a connection that has finished answering */
    for (int i = 0; i < SMB_MAXCONN; i++) {
        sc_t *c = sconn[i];
        if (!c || !c->pcb) continue;
        if (!c->olen && c->inlen >= 4) {
            if (sc_work(c)) { sc_close(c); continue; }
        }
        if (!c->olen && c->pcb->refused_data) tcp_process_refused_data(c->pcb);
    }
    if (wsd_hello_left && bm_wlan_ms() - wsd_hello_at >= 1000) {
        wsd_hello_at = bm_wlan_ms();
        wsd_hello_left--;
        wsd_hello();
    }
}
