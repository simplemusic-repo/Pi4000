/* net_host.h — Pi4000: a small network for the tests of bsdsocket.library: the
 * real bm_sock.c on the real lwIP, whose one interface leads back to itself.
 * In it a name server (pi.test = ME, slow.test = no answer, else unknown), an
 * echo on TCP 7 and UDP 7, and TCP 9, which reads nothing for a while.
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../../machine/arm/bm_sock.c"
#include "lwip/init.h"
#include "lwip/inet_chksum.h"
#include "lwip/timeouts.h"

#define ME 0xC0A80132u                   /* 192.168.1.50 */
static struct netif nif;
static uint32_t T = 1;
static int online, irqs;
void kprintf(const char *f, ...) { (void)f; }
uint32_t sys_now(void) { return T; }
uint32_t bm_wlan_ms(void) { return T; }
uint32_t bm_net_rand(void) { return (uint32_t)rand(); }
void bm_net_sntp_set(unsigned long s) { (void)s; }
struct netif *bm_net_nif(void) { return online ? &nif : 0; }
void bm_net_lwip_start(void) { static int up; if (!up) { up = 1; lwip_init(); } }
void sock_irq(void) { irqs++; }
static err_t h_out(struct netif *n, struct pbuf *p, const ip4_addr_t *a) { (void)n; (void)p; (void)a; return ERR_OK; }   /* into the void */
static err_t h_init(struct netif *n) { n->output = h_out; n->mtu = 1500; n->flags = NETIF_FLAG_LINK_UP; return ERR_OK; }

static err_t e_recv(void *a, struct tcp_pcb *p, struct pbuf *b, err_t e)
{
    (void)a; (void)e;
    if (!b) { tcp_close(p); return ERR_OK; }
    if (tcp_sndbuf(p) < b->tot_len) return ERR_MEM;
    for (struct pbuf *q = b; q; q = q->next) if (tcp_write(p, q->payload, q->len, TCP_WRITE_FLAG_COPY)) { puts("echo: no memory"); exit(1); }
    tcp_recved(p, b->tot_len); pbuf_free(b); tcp_output(p);
    return ERR_OK;
}
static err_t e_accept(void *a, struct tcp_pcb *p, err_t e) { (void)a; (void)e; tcp_recv(p, e_recv); return ERR_OK; }
static int sink_open; static uint32_t sunk;
static err_t s_recv(void *a, struct tcp_pcb *p, struct pbuf *b, err_t e)
{
    (void)a; (void)e;
    if (!b) { tcp_close(p); return ERR_OK; }
    if (!sink_open) return ERR_MEM;
    sunk += b->tot_len; tcp_recved(p, b->tot_len); pbuf_free(b);
    return ERR_OK;
}
static err_t s_accept(void *a, struct tcp_pcb *p, err_t e) { (void)a; (void)e; tcp_recv(p, s_recv); return ERR_OK; }
static void eu_recv(void *a, struct udp_pcb *u, struct pbuf *b, const ip_addr_t *from, u16_t port) { (void)a; udp_sendto(u, b, from, port); pbuf_free(b); }
static void dns_srv(void *a, struct udp_pcb *u, struct pbuf *b, const ip_addr_t *from, u16_t port)
{
    (void)a;
    uint8_t q[512]; int n = pbuf_copy_partial(b, q, sizeof q - 32, 0); pbuf_free(b);
    int yes = !memcmp(q + 12, "\2pi\4test", 9);
    if (!memcmp(q + 12, "\4slow\4test", 11)) return;
    q[2] = 0x81; q[3] = yes ? 0x80 : 0x83; q[7] = (uint8_t)yes;
    if (yes) { static const uint8_t r[16] = { 0xc0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, ME >> 24, ME >> 16 & 255, ME >> 8 & 255, ME & 255 }; memcpy(q + n, r, 16); n += 16; }
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)n, PBUF_RAM); memcpy(p->payload, q, n); udp_sendto(u, p, from, port); pbuf_free(p);
}
static void net_up(void)
{
    bm_net_lwip_start();
    ip4_addr_t ip, mask, gw;
    IP4_ADDR(&ip, 192, 168, 1, 50); IP4_ADDR(&mask, 255, 255, 255, 0); IP4_ADDR(&gw, 192, 168, 1, 1);
    netif_add(&nif, &ip, &mask, &gw, 0, h_init, ip4_input); netif_set_default(&nif); netif_set_up(&nif); netif_set_link_up(&nif);
    ip_addr_t d; ip_addr_copy_from_ip4(d, ip); dns_setserver(0, &d);
    struct udp_pcb *u = udp_new(); udp_bind(u, IP4_ADDR_ANY, 53); udp_recv(u, dns_srv, 0);
    u = udp_new(); udp_bind(u, IP4_ADDR_ANY, 7); udp_recv(u, eu_recv, 0);
    struct tcp_pcb *p = tcp_new(); tcp_bind(p, IP4_ADDR_ANY, 7); p = tcp_listen(p); tcp_accept(p, e_accept);
    p = tcp_new(); tcp_bind(p, IP4_ADDR_ANY, 9); p = tcp_listen(p); tcp_accept(p, s_accept);
    online = 1;
}
/* one round of core 2, ms later */
static void round_(uint32_t ms) { T += ms; bm_sock_poll(); sys_check_timeouts(); }
