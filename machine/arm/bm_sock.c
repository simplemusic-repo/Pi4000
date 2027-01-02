/* bm_sock.c — Pi4000: sockets for the Amiga's programs, on the Pi's own lwIP.
 *
 * With F11 -> System -> Compatibility on UAE the Amiga has a bsdsocket.library
 * from the start, as in WinUAE and Amiberry: no TCP/IP stack and no network
 * driver on the Amiga, its programs use the Pi's connection and address. The
 * library is tools/bmhd/bsdsock.c; this is the other half, on core 2 with the
 * rest of the network (bm_net.c). What the two share: bm_sock.h.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <support.h>
#include <tlsf.h>
#include "bm_sock.h"

#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "lwip/udp.h"
#include "lwip/raw.h"
#include "lwip/dns.h"

extern void kprintf(const char *fmt, ...);
extern struct netif *bm_net_nif(void);
extern void bm_net_lwip_start(void);
extern uint32_t bm_wlan_ms(void);

#ifndef BM_SOCK_HOST_TEST
void aga_virtual_cia_irq(uint16_t bit, int active);  /* aga_glue.c: latches it in INTREQ, any core */
static void sock_irq(void) { aga_virtual_cia_irq(0x0008u, 1); }   /* PORTS, level 2 */
#define BARRIER() __asm__ volatile("dmb ish" ::: "memory")
#else
void sock_irq(void);
#define BARRIER() __asm__ volatile("" ::: "memory")
#endif

#define RING 32768u                      /* received, not read yet: more than TCP_WND */
#define MASK (RING - 1u)
_Static_assert(RING > TCP_WND, "a whole window has room");

struct sock {
    uint8_t used;
    uint8_t udp;                         /* datagrams: UDP, or with raw ICMP */
    uint8_t raw;
    uint8_t listening, connecting, connected, fin, shut_rd, shut_wr;
    uint8_t embryo;                      /* came in, accept() has not taken it */
    uint8_t stuck;                       /* lwIP had no memory: not writable for a moment */
    uint8_t err;                         /* for SO_ERROR or the next call */
    uint8_t backlog;
    uint8_t keep, nodelay, reuse;
    int16_t parent;
    uint32_t born;                       /* order of arrival */
    struct tcp_pcb *tcp;
    struct udp_pcb *u;
    struct raw_pcb *r;
    uint8_t *ring;
    uint32_t wr, rd;                     /* counting on */
    uint32_t la, ra;                     /* both addresses, once lwIP has let go of it */
    uint16_t lp, rp;
    uint32_t st;                         /* as st[] says */
};
static struct sock S[BSK_MAX];
static struct { uint8_t busy; uint32_t gen; } D[BSK_DNS];
static volatile struct bmhd_sock *volatile next_page;
static volatile uint32_t next_gen;
static volatile struct bmhd_sock *m;
static uint32_t cur_gen, births, dns_gen, stuck_ms;
static int changed;

static void event(struct sock *s, int e)
{
    m->ev[s - S][e]++;
    changed = 1;
}

/* ---- the ring ---- */
static uint32_t fill(const struct sock *s) { return s->wr - s->rd; }
static void put(struct sock *s, const void *d, uint32_t n)
{
    uint32_t o = s->wr & MASK, k = n < RING - o ? n : RING - o;
    memcpy(s->ring + o, d, k);
    memcpy(s->ring, (const uint8_t *)d + k, n - k);
    s->wr += n;
}
static void get(const struct sock *s, uint32_t at, void *d, uint32_t n)
{
    uint32_t o = at & MASK, k = n < RING - o ? n : RING - o;
    memcpy(d, s->ring + o, k);
    memcpy((uint8_t *)d + k, s->ring, n - k);
}
struct dgram { uint32_t addr; uint16_t port, len; };

static void unhook(struct tcp_pcb *p) { tcp_arg(p, 0); tcp_recv(p, 0); tcp_sent(p, 0); tcp_err(p, 0); }
/* Closed in both directions: lwIP ends it alone now, and frees it without a word. */
static void let_go(struct sock *s)
{
    struct tcp_pcb *p = s->tcp;
    s->la = lwip_ntohl(ip_addr_get_ip4_u32(&p->local_ip));  s->lp = p->local_port;
    s->ra = lwip_ntohl(ip_addr_get_ip4_u32(&p->remote_ip)); s->rp = p->remote_port;
    s->tcp = 0;
    unhook(p);
    if (fill(s)) tcp_recved(p, (u16_t)fill(s));                /* else lwIP resets it */
    if (tcp_close(p) != ERR_OK) tcp_abort(p);
}

/* ---- lwIP calls us ---- */
static err_t t_recv(void *a, struct tcp_pcb *p, struct pbuf *b, err_t e)
{
    struct sock *s = a;
    (void)e;
    if (!b) {
        s->fin = 1;
        event(s, BEV_CLOSE);
        if (s->shut_wr) let_go(s);
        return ERR_OK;
    }
    if (s->shut_rd) { tcp_recved(p, b->tot_len); pbuf_free(b); return ERR_OK; }
    if (RING - fill(s) < b->tot_len) return ERR_MEM;           /* lwIP keeps it and comes again */
    for (struct pbuf *q = b; q; q = q->next) put(s, q->payload, q->len);
    pbuf_free(b);
    event(s, BEV_READ);
    return ERR_OK;
}
static void t_err(void *a, err_t e)                            /* the pcb is gone already */
{
    struct sock *s = a;
    s->tcp = 0;
    s->err = s->connecting ? (e == ERR_RST ? BE_CONNREFUSED : BE_TIMEDOUT) : e == ERR_RST ? BE_CONNRESET : BE_CONNABORTED;
    event(s, BEV_ERROR);
    event(s, s->connecting ? BEV_CONNECT : BEV_CLOSE);
    s->connecting = s->connected = 0;
}
static err_t t_connected(void *a, struct tcp_pcb *p, err_t e)
{
    struct sock *s = a;
    (void)p; (void)e;
    s->connecting = 0;
    s->connected = 1;
    event(s, BEV_CONNECT);
    return ERR_OK;
}
static err_t t_sent(void *a, struct tcp_pcb *p, u16_t n) { (void)p; (void)n; ((struct sock *)a)->stuck = 0; return ERR_OK; }

static void datagram(struct sock *s, const struct pbuf *b, const ip_addr_t *from, u16_t port)
{
    struct dgram d = { lwip_ntohl(ip_addr_get_ip4_u32(from)), port, b->tot_len };
    if (!s->shut_rd && RING - fill(s) >= sizeof d + b->tot_len) {   /* no room: lost, as UDP may */
        put(s, &d, sizeof d);
        for (const struct pbuf *q = b; q; q = q->next) put(s, q->payload, q->len);
        event(s, BEV_READ);
    }
}
static void u_recv(void *a, struct udp_pcb *p, struct pbuf *b, const ip_addr_t *from, u16_t port)
{
    (void)p;
    datagram(a, b, from, port);
    pbuf_free(b);
}
/* ICMP, from its IP header on, as on BSD. lwIP goes on with it: it answers a
 * ping from outside itself, and as on BSD no program sees that question. */
static u8_t r_recv(void *a, struct raw_pcb *p, struct pbuf *b, const ip_addr_t *from)
{
    (void)p;
    if (pbuf_get_at(b, (u16_t)((pbuf_get_at(b, 0) & 15) * 4)) != 8) datagram(a, b, from, 0);
    return 0;
}

static struct sock *fresh(void)
{
    for (int h = 0; h < (int)BSK_MAX; h++) {
        struct sock *s = &S[h];
        if (s->used) continue;
        memset(s, 0, sizeof *s);
        s->ring = tlsf_malloc(tlsf, RING);
        if (!s->ring) return 0;
        s->used = 1;
        s->parent = -1;
        m->st[h] = 0;
        return s;
    }
    return 0;
}
static void hook(struct sock *s)
{
    tcp_arg(s->tcp, s);
    tcp_recv(s->tcp, t_recv);
    tcp_sent(s->tcp, t_sent);
    tcp_err(s->tcp, t_err);
}

static err_t t_accept(void *a, struct tcp_pcb *p, err_t e)
{
    struct sock *l = a;
    if (e != ERR_OK || !p) return ERR_VAL;
    int n = 0;
    for (uint32_t h = 0; h < BSK_MAX; h++) n += S[h].used && S[h].embryo && S[h].parent == l - S;
    struct sock *s = n < l->backlog ? fresh() : 0;
    if (!s) { tcp_abort(p); return ERR_ABRT; }
    s->tcp = p;
    s->connected = s->embryo = 1;
    s->parent = (int16_t)(l - S);
    s->born = ++births;
    hook(s);
    event(l, BEV_ACCEPT);
    return ERR_OK;
}

static void drop(struct sock *s, int hard)
{
    if (!s->used) return;
    if (s->tcp && s->listening) {
        for (uint32_t h = 0; h < BSK_MAX; h++) if (S[h].embryo && S[h].parent == s - S) drop(&S[h], 1);
        tcp_arg(s->tcp, 0);
        tcp_accept(s->tcp, 0);
        tcp_close(s->tcp);
    } else if (s->tcp) {
        unhook(s->tcp);
        if (hard) tcp_abort(s->tcp);
        else {
            if (s->connected && fill(s)) tcp_recved(s->tcp, (u16_t)fill(s));   /* else lwIP resets, and what was sent last is lost */
            if (tcp_close(s->tcp) != ERR_OK) tcp_abort(s->tcp);
        }
    }
    if (s->u) udp_remove(s->u);
    if (s->r) raw_remove(s->r);
    tlsf_free(tlsf, s->ring);
    memset(s, 0, sizeof *s);
}

/* ---- names ---- */
static void found(const char *name, const ip_addr_t *ip, void *a)
{
    (void)name;
    uint32_t g = (uint32_t)(uintptr_t)a, i = g % BSK_DNS;
    if (!m || !D[i].busy || D[i].gen != g) return;             /* nobody waits for it any more */
    if (ip) m->dns[i].ip = lwip_ntohl(ip_addr_get_ip4_u32(ip));
    BARRIER();
    m->dns[i].state = ip ? BDNS_OK : BDNS_NO;
    changed = 1;
}

/* ---- the requests ---- */
static int bad(int e) { m->err = (uint32_t)e; return -1; }
static int lwip_bad(err_t e)
{
    switch (e) {
    case ERR_USE: return bad(BE_ADDRINUSE);
    case ERR_MEM: case ERR_BUF: return bad(BE_NOBUFS);
    case ERR_RTE: return bad(BE_NETUNREACH);
    case ERR_ISCONN: return bad(BE_ISCONN);
    case ERR_CONN: case ERR_CLSD: return bad(BE_NOTCONN);
    default: return bad(BE_INVAL);
    }
}
/* 127.x is this machine: its own address in the network (bm_sock_poll brings such packets back in) */
static ip_addr_t host(uint32_t a)
{
    ip_addr_t ip;
    struct netif *n = bm_net_nif();
    ip_addr_set_ip4_u32(&ip, a >> 24 == 127 && n ? ip4_addr_get_u32(netif_ip4_addr(n)) : lwip_htonl(a));
    return ip;
}
static int pcb(struct sock *s)                                 /* 1 = it has one */
{
    if (s->raw) {
        if (!s->r) {
            s->r = raw_new(IP_PROTO_ICMP);
            if (!s->r) return 0;
            raw_recv(s->r, r_recv, s);
        }
        return 1;
    }
    if (s->udp) {
        if (!s->u) {
            s->u = udp_new();
            if (!s->u) return 0;
            udp_recv(s->u, u_recv, s);
        }
        if (s->reuse) ip_set_option(s->u, SOF_REUSEADDR);
        return 1;
    }
    if (!s->tcp) {
        s->tcp = tcp_new();
        if (!s->tcp) return 0;
        hook(s);
    }
    if (s->reuse) ip_set_option(s->tcp, SOF_REUSEADDR);
    if (s->keep) ip_set_option(s->tcp, SOF_KEEPALIVE);
    if (s->nodelay) tcp_nagle_disable(s->tcp);
    return 1;
}
static int over(const struct sock *s) { return !s->udp && !s->tcp && (s->fin || s->err || s->shut_wr); }

static int do_connect(struct sock *s)
{
    ip_addr_t ip = host(m->addr);
    if (!s->udp) {
        if (s->connecting) return bad(BE_ALREADY);
        if (s->connected) return bad(BE_ISCONN);
        if (s->listening) return bad(BE_OPNOTSUPP);
        s->err = s->fin = 0;                                    /* once more after a failure */
    }
    if (s->udp && !m->addr) { if (s->u) udp_disconnect(s->u); if (s->r) raw_disconnect(s->r); s->connected = 0; return 0; }
    if (!m->addr || (!m->port && !s->raw)) return bad(BE_ADDRNOTAVAIL);
    if (!bm_net_nif()) return bad(BE_NETUNREACH);
    if (!pcb(s)) return bad(BE_NOBUFS);
    if (s->udp) {
        err_t e = s->raw ? raw_connect(s->r, &ip) : udp_connect(s->u, &ip, (u16_t)m->port);
        if (e != ERR_OK) return lwip_bad(e);
        s->connected = 1;
        return 0;
    }
    err_t e = tcp_connect(s->tcp, &ip, (u16_t)m->port, t_connected);
    if (e != ERR_OK) return lwip_bad(e);
    s->connecting = 1;
    return bad(BE_INPROGRESS);
}

static int do_bind(struct sock *s)
{
    if (s->connected || s->connecting || s->listening) return bad(BE_INVAL);
    if (!pcb(s)) return bad(BE_NOBUFS);
    ip_addr_t ip = host(m->addr);
    struct netif *n = bm_net_nif();
    if (m->addr && !(n && ip_addr_get_ip4_u32(&ip) == ip4_addr_get_u32(netif_ip4_addr(n))) &&
        !(s->udp && (m->addr == 0xffffffffu || m->addr >> 28 == 14))) return bad(BE_ADDRNOTAVAIL);
    err_t e = s->raw ? raw_bind(s->r, m->addr ? &ip : IP4_ADDR_ANY)
            : s->udp ? udp_bind(s->u, m->addr ? &ip : IP4_ADDR_ANY, (u16_t)m->port)
                     : tcp_bind(s->tcp, m->addr ? &ip : IP4_ADDR_ANY, (u16_t)m->port);
    return e == ERR_OK ? 0 : lwip_bad(e);
}

static int do_listen(struct sock *s)
{
    uint32_t b = m->a[0];
    if (s->udp) return bad(BE_OPNOTSUPP);
    if (s->connected || s->connecting) return bad(BE_INVAL);
    s->backlog = (uint8_t)(b < 1 || b > 0x7fffffffu ? 1 : b > 16 ? 16 : b);
    if (s->listening) return 0;
    if (!pcb(s)) return bad(BE_NOBUFS);
    if (!s->tcp->local_port) {
        err_t e = tcp_bind(s->tcp, IP4_ADDR_ANY, 0);
        if (e != ERR_OK) return lwip_bad(e);
    }
    err_t e;
    struct tcp_pcb *l = tcp_listen_with_backlog_and_err(s->tcp, s->backlog, &e);
    if (!l) return lwip_bad(e);
    s->tcp = l;
    s->listening = 1;
    tcp_arg(l, s);
    tcp_accept(l, t_accept);
    return 0;
}

static struct sock *oldest(const struct sock *l)
{
    struct sock *b = 0;
    for (uint32_t h = 0; h < BSK_MAX; h++)
        if (S[h].used && S[h].embryo && S[h].parent == l - S && (!b || (int32_t)(S[h].born - b->born) < 0)) b = &S[h];
    return b;
}
static void peer(const struct sock *s, int other)
{
    m->addr = m->port = 0;
    if (s->r) m->addr = lwip_ntohl(ip_addr_get_ip4_u32(other ? &s->r->remote_ip : &s->r->local_ip));
    else if (s->udp && s->u) {
        m->addr = lwip_ntohl(ip_addr_get_ip4_u32(other ? &s->u->remote_ip : &s->u->local_ip));
        m->port = other ? s->u->remote_port : s->u->local_port;
    } else if (s->tcp) {
        m->addr = lwip_ntohl(ip_addr_get_ip4_u32(other ? &s->tcp->remote_ip : &s->tcp->local_ip));   /* a listening one: no remote_ip */
        m->port = other ? s->tcp->remote_port : s->tcp->local_port;
    }
    else if (!s->udp) { m->addr = other ? s->ra : s->la; m->port = other ? s->rp : s->lp; }
    struct netif *n = bm_net_nif();
    if (!other && !m->addr && s->connected && n) m->addr = lwip_ntohl(ip4_addr_get_u32(netif_ip4_addr(n)));
}
static int do_accept(struct sock *s)
{
    if (!s->listening) return bad(BE_INVAL);
    for (struct sock *c; (c = oldest(s)) != 0; ) {
        if (!c->tcp && !fill(c)) { drop(c, 1); continue; }     /* gone again already */
        c->embryo = 0;
        c->parent = -1;
        peer(c, 1);
        return (int)(c - S);
    }
    return bad(BE_WOULDBLOCK);
}

static int do_send(struct sock *s)
{
    uint32_t n = m->a[0];
    if (n > BSK_BUF) return bad(BE_MSGSIZE);
    if (s->udp) {
        if (n > BSK_UDPMAX) return bad(BE_MSGSIZE);
        int to = m->a[1] != 0;
        if (!to && !s->connected) return bad(BE_DESTADDRREQ);
        if (!bm_net_nif()) return bad(BE_NETUNREACH);
        if (!pcb(s)) return bad(BE_NOBUFS);
        struct pbuf *b = pbuf_alloc(s->raw ? PBUF_IP : PBUF_TRANSPORT, (u16_t)n, PBUF_RAM);
        if (!b) return bad(BE_NOBUFS);
        memcpy(b->payload, (const void *)m->buf, n);
        ip_addr_t ip = host(m->addr);
        err_t e = s->raw ? (to ? raw_sendto(s->r, b, &ip) : raw_send(s->r, b))
                : to ? udp_sendto(s->u, b, &ip, (u16_t)m->port) : udp_send(s->u, b);
        pbuf_free(b);
        return e == ERR_OK ? (int)n : lwip_bad(e);
    }
    if (s->err) { int e = s->err; s->err = 0; s->fin = 1; return bad(e); }
    if (s->shut_wr || over(s)) return bad(BE_PIPE);
    if (s->connecting) return bad(BE_WOULDBLOCK);
    if (!s->connected || !s->tcp) return bad(BE_NOTCONN);
    if (!n) return 0;
    uint32_t room = tcp_sndbuf(s->tcp);
    if (n > room) n = room;
    if (!n) return bad(BE_WOULDBLOCK);
    err_t e = tcp_write(s->tcp, (const void *)m->buf, (u16_t)n, TCP_WRITE_FLAG_COPY);
    if (e == ERR_MEM && n > TCP_MSS) { n = TCP_MSS; e = tcp_write(s->tcp, (const void *)m->buf, (u16_t)n, TCP_WRITE_FLAG_COPY); }
    tcp_output(s->tcp);
    if (e == ERR_MEM) { s->stuck = 1; return bad(BE_WOULDBLOCK); }
    return e == ERR_OK ? (int)n : lwip_bad(e);
}

static int do_recv(struct sock *s)
{
    uint32_t n = m->a[0], f = fill(s);
    int peek = m->a[1] != 0;
    if (n > BSK_BUF) n = BSK_BUF;
    m->a[2] = 0;
    if (s->udp) {
        if (!f) return s->shut_rd ? 0 : bad(BE_WOULDBLOCK);
        struct dgram d;
        get(s, s->rd, &d, sizeof d);
        if (n > d.len) n = d.len;
        get(s, s->rd + sizeof d, (void *)m->buf, n);
        if (!peek) s->rd += sizeof d + d.len;
        m->addr = d.addr; m->port = d.port; m->a[2] = d.len;
        return (int)n;
    }
    if (s->listening) return bad(BE_NOTCONN);
    if (f) {
        if (n > f) n = f;
        get(s, s->rd, (void *)m->buf, n);
        if (!peek) { s->rd += n; if (s->tcp) tcp_recved(s->tcp, (u16_t)n); }
        m->a[2] = n;
        peer(s, 1);
        return (int)n;
    }
    if (s->err) { int e = s->err; s->err = 0; s->fin = 1; return bad(e); }
    if (s->fin || s->shut_rd) return 0;
    if (s->connecting) return bad(BE_WOULDBLOCK);
    return bad(s->connected ? BE_WOULDBLOCK : BE_NOTCONN);
}

static int do_shutdown(struct sock *s)
{
    uint32_t how = m->a[0];
    if (how > 2) return bad(BE_INVAL);
    if (!s->connected) return bad(BE_NOTCONN);
    if (how != 1) {
        s->shut_rd = 1;
        if (!s->udp && s->tcp && fill(s)) tcp_recved(s->tcp, (u16_t)fill(s));
        s->rd = s->wr;
    }
    if (how != 0 && !s->shut_wr) {
        s->shut_wr = 1;
        if (!s->udp && s->tcp) {
            if (s->fin) let_go(s); else tcp_shutdown(s->tcp, 0, 1);
        }
    }
    return 0;
}

static int do_setopt(struct sock *s)
{
    uint8_t v = m->a[1] != 0;
    switch (m->a[0]) {
    case BSO_KEEPALIVE: s->keep = v; break;
    case BSO_NODELAY:   s->nodelay = v; break;
    case BSO_REUSE:     s->reuse = v; break;
    default: return bad(BE_NOPROTOOPT);
    }
    if (s->listening) return 0;
    if (s->tcp) {
        if (s->keep) ip_set_option(s->tcp, SOF_KEEPALIVE); else ip_reset_option(s->tcp, SOF_KEEPALIVE);
        if (s->nodelay) tcp_nagle_disable(s->tcp); else tcp_nagle_enable(s->tcp);
    }
    return 0;
}
static int do_getopt(struct sock *s)
{
    uint32_t e;
    switch (m->a[0]) {
    case BSO_ERROR:     e = s->err; s->err = 0; if (e && !s->udp) s->fin = 1; return (int)e;
    case BSO_TYPE:      return s->raw ? 3 : s->udp ? 2 : 1;
    case BSO_KEEPALIVE: return s->keep;
    case BSO_NODELAY:   return s->nodelay;
    case BSO_REUSE:     return s->reuse;
    case BSO_LISTENS:   return s->listening;
    case BSO_RCVBUF:    return s->udp ? (int)RING : TCP_WND;
    case BSO_SNDBUF:    return s->udp ? (int)BSK_UDPMAX : TCP_SND_BUF;
    case BSO_AVAIL:
        if (s->udp && fill(s)) { struct dgram d; get(s, s->rd, &d, sizeof d); return d.len; }
        return (int)fill(s);
    }
    return bad(BE_NOPROTOOPT);
}

static int do_resolve(void)
{
    static char name[256];
    memcpy(name, (const void *)m->buf, sizeof name);
    name[sizeof name - 1] = 0;
    if (!bm_net_nif()) return bad(BE_NETDOWN);
    for (uint32_t i = 0; i < BSK_DNS; i++) {
        if (D[i].busy) continue;
        ip_addr_t ip;
        do dns_gen += BSK_DNS; while (!dns_gen);
        D[i].gen = dns_gen | i;                                /* dns_gen: a multiple of BSK_DNS */
        err_t e = dns_gethostbyname(name, &ip, found, (void *)(uintptr_t)D[i].gen);
        if (e == ERR_OK) { m->addr = lwip_ntohl(ip_addr_get_ip4_u32(&ip)); return BSK_DNS; }
        if (e != ERR_INPROGRESS) return bad(e == ERR_MEM ? BE_NOBUFS : BE_INVAL);
        D[i].busy = 1;
        m->dns[i].state = BDNS_BUSY;
        return (int)i;
    }
    return bad(BE_NOBUFS);
}

static int request(void)
{
    uint32_t op = m->op, h = m->h;
    if (op == BSK_OPEN) {
        bm_net_lwip_start();
        struct sock *s = fresh();
        if (!s) return bad(BE_NOBUFS);
        s->udp = m->a[0] != 1;
        s->raw = m->a[0] == 3;
        if (s->raw && !pcb(s)) { drop(s, 1); return bad(BE_NOBUFS); }   /* it hears from the start */
        return (int)(s - S);
    }
    if (op == BSK_RESOLVE) return do_resolve();
    if (op == BSK_FORGET) {
        uint32_t i = m->a[0];
        if (i < BSK_DNS) { D[i].busy = 0; m->dns[i].state = BDNS_FREE; }
        return 0;
    }
    if (h >= BSK_MAX || !S[h].used || S[h].embryo) return bad(BE_BADF);
    struct sock *s = &S[h];
    switch (op) {
    case BSK_CLOSE:    drop(s, 0); m->st[h] = 0; return 0;
    case BSK_CONNECT:  return do_connect(s);
    case BSK_BIND:     return do_bind(s);
    case BSK_LISTEN:   return do_listen(s);
    case BSK_ACCEPT:   return do_accept(s);
    case BSK_SEND:     return do_send(s);
    case BSK_RECV:     return do_recv(s);
    case BSK_SHUTDOWN: return do_shutdown(s);
    case BSK_NAME:
        if (m->a[0] && !s->connected) return bad(BE_NOTCONN);
        peer(s, m->a[0] != 0);
        return 0;
    case BSK_SETOPT:   return do_setopt(s);
    case BSK_GETOPT:   return do_getopt(s);
    }
    return bad(BE_OPNOTSUPP);
}

/* ---- every round ---- */
static uint32_t state_of(const struct sock *s)
{
    uint32_t st = 0;
    if (s->udp) return BST_WRITE | (fill(s) || s->shut_rd ? BST_READ : 0) | (s->connected ? BST_CONNECTED : 0);
    if (s->listening) return oldest(s) ? BST_READ : 0;
    if (s->connecting) return BST_CONNECTING;
    if (s->connected) st = BST_CONNECTED;
    if (fill(s) || s->fin || s->err || s->shut_rd) st |= BST_READ;
    if (s->err || s->shut_wr || over(s) ||
        (s->connected && s->tcp && !s->stuck && tcp_sndbuf(s->tcp) >= TCP_MSS && tcp_sndqueuelen(s->tcp) < TCP_SND_QUEUELEN - 16)) st |= BST_WRITE;
    return st;
}

static void all_gone(void)
{
    for (uint32_t h = 0; h < BSK_MAX; h++) if (S[h].listening) drop(&S[h], 1);
    for (uint32_t h = 0; h < BSK_MAX; h++) drop(&S[h], 1);
    memset(D, 0, sizeof D);
}

void bm_sock_attach(volatile struct bmhd_sock *p)
{
    BARRIER();
    p->magic = BSK_MAGIC;
    next_page = p;
    BARRIER();
    next_gen++;
}

void bm_sock_poll(void)
{
    uint32_t g = next_gen;
    if (g != cur_gen) {                                        /* the Amiga starts: what it had is closed */
        cur_gen = g;
        BARRIER();
        if (m) all_gone();
        m = next_page;
    }
    if (!m) return;
    uint32_t t = bm_wlan_ms();
    if (m->ms != t) m->ms = t;
    struct netif *n = bm_net_nif();
    uint32_t ip = n ? lwip_ntohl(ip4_addr_get_u32(netif_ip4_addr(n))) : 0;
    if (m->ip != ip) m->ip = ip;
#if LWIP_NETIF_LOOPBACK
    if (n) netif_poll(n);
#endif
    int asked = m->state == BSK_REQ;
    if (asked) { BARRIER(); m->res = request(); }
    int again = t - stuck_ms >= 20;
    if (again) stuck_ms = t;
    for (uint32_t h = 0; h < BSK_MAX; h++) {
        struct sock *s = &S[h];
        if (!s->used || s->embryo) continue;
        if (again) s->stuck = 0;
        uint32_t st = state_of(s);
        if (st == s->st) continue;
        if (st & ~s->st & BST_WRITE) event(s, BEV_WRITE);
        s->st = st;
        m->st[h] = st;
        changed = 1;
    }
    if (asked) {                                               /* after st[]: what was read away is not there any more */
        BARRIER();
        m->state = BSK_DONE;
        changed = 1;
    }
    if (changed) {
        changed = 0;
        BARRIER();
        m->seq++;
        BARRIER();
        if (m->want) { m->want = 0; m->pend = 1; BARRIER(); sock_irq(); }
    }
}
