/* v2.05 (issue #98): the network socket and the WLAN - the real bm_net.c and
   lwIP, with a router made up on each of the two. The cable comes first, one
   at a time, each with its own hardware address and its own address from the
   router; a short gap at the cable keeps what is running.
   SPDX-License-Identifier: MIT */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../machine/arm/bm_net.c"

static uint32_t T = 1;
static int w_state, l_state = BM_LAN_NONE, bad, n_chk;
static void (*w_rx)(const uint8_t *, uint32_t), (*l_rx)(const uint8_t *, uint32_t);
static const uint8_t wmac[6] = { 0xdc, 0xa6, 0x32, 1, 1, 1 }, lmac[6] = { 0xdc, 0xa6, 0x32, 2, 2, 2 };
static char klog[1 << 20]; static int kn;
void kprintf(const char *f, ...) { va_list v; va_start(v, f); kn += vsnprintf(klog + kn, sizeof klog - kn, f, v); va_end(v); }

/* ---- the two sides: 0 = WLAN, 1 = cable; each with its router (DHCP) ---- */
static uint8_t q[64][1600]; static int ql[64], qs[64], qh, qt;
static int n_out[2], n_disc[2], n_rel[2], wrong_mac;
static void to_pi(int side, const uint8_t *e, int n) { memcpy(q[qh % 64], e, n); ql[qh % 64] = n; qs[qh++ % 64] = side; }
static void w16(uint8_t *p, unsigned v) { p[0] = v >> 8; p[1] = v; }
static int wire(int side, const uint8_t *e, uint32_t n)
{
    n_out[side]++;
    if (memcmp(e + 6, side ? lmac : wmac, 6)) wrong_mac++;
    if (e[12] == 8 && e[13] == 6 && e[21] == 1 && e[40] == 1 + side && e[41] == 1) {      /* who has the router? */
        uint8_t r[60] = { 0 };
        memcpy(r, e + 6, 6); r[6] = 2; r[11] = (uint8_t)(0x80 + side); memcpy(r + 12, e + 12, 8); r[21] = 2;
        memcpy(r + 22, r + 6, 6); memcpy(r + 28, e + 38, 4); memcpy(r + 32, e + 22, 10);
        to_pi(side, r, sizeof r);
    }
    if (n < 282 || e[12] != 8 || e[13] || e[23] != 17 || e[37] != 67) return 0;
    const uint8_t *d = e + 42;
    if (memcmp(d + 28, side ? lmac : wmac, 6)) wrong_mac++;
    int t = d[242];
    if (t == 7) { n_rel[side]++; return 0; }
    if (t == 1) n_disc[side]++;
    uint8_t r[342] = { 0 };
    memset(r, 0xff, 6); r[6] = 2; r[11] = (uint8_t)(0x80 + side); r[12] = 8;
    uint8_t *ip = r + 14; ip[0] = 0x45; w16(ip + 2, 328); ip[8] = 64; ip[9] = 17;
    ip[12] = 192; ip[13] = 168; ip[14] = (uint8_t)(1 + side); ip[15] = 1; memset(ip + 16, 0xff, 4);
    unsigned s = 0; for (int i = 0; i < 20; i += 2) s += ip[i] << 8 | ip[i + 1];
    while (s >> 16) s = (s & 0xffff) + (s >> 16);
    w16(ip + 10, ~s & 0xffff);
    uint8_t *u = ip + 20; w16(u, 67); w16(u + 2, 68); w16(u + 4, 308);
    uint8_t *o = u + 8; memcpy(o, d, 236); o[0] = 2;
    o[16] = 192; o[17] = 168; o[18] = (uint8_t)(1 + side); o[19] = 50;
    static const uint8_t ck[4] = { 99, 130, 83, 99 };
    memcpy(o + 236, ck, 4);
    uint8_t *p = o + 240;
    *p++ = 53; *p++ = 1; *p++ = t == 1 ? 2 : 5;
    *p++ = 54; *p++ = 4; memcpy(p, ip + 12, 4); p += 4;
    *p++ = 51; *p++ = 4; *p++ = 0; *p++ = 1; *p++ = 0x51; *p++ = 0x80;
    *p++ = 1; *p++ = 4; *p++ = 255; *p++ = 255; *p++ = 255; *p++ = 0;
    *p++ = 6; *p++ = 4; memcpy(p, ip + 12, 4); p += 4;       /* the router is the name server too: soon known by ARP */
    *p++ = 255;
    to_pi(side, r, sizeof r);
    return 0;
}

int  bm_wlan_tx(const uint8_t *e, uint32_t n) { return w_state == BM_WLAN_CONNECTED ? wire(0, e, n) : -1; }
int  bm_lan_tx(const uint8_t *e, uint32_t n) { return l_state == BM_LAN_UP ? wire(1, e, n) : -1; }
const uint8_t *bm_wlan_mac(void) { return wmac; }
const uint8_t *bm_lan_mac(void) { return lmac; }
void bm_wlan_set_rx(void (*cb)(const uint8_t *, uint32_t)) { w_rx = cb; }
void bm_lan_set_rx(void (*cb)(const uint8_t *, uint32_t)) { l_rx = cb; }
int  bm_wlan_state(void) { return w_state; }
int  bm_lan_state(void) { return l_state; }
uint32_t bm_wlan_ms(void) { return T; }
int  bm_wlan_turning_on(void) { return 0; }
static int w_on, lan_asked = -1;
void bm_wlan_request_on(int on) { w_on = on; }
void bm_wlan_request_join_saved(const char *a, const char *b, int c) { (void)a; (void)b; (void)c; }
static void deliver(void)
{
    while (qt < qh) {
        int i = qt++ % 64;
        static uint8_t f[1600]; memcpy(f, q[i], ql[i]);
        if (qs[i] ? l_state == BM_LAN_UP : w_state == BM_WLAN_CONNECTED) (qs[i] ? l_rx : w_rx)(f, ql[i]);
    }
}
void bm_lan_service(int on) { lan_asked = on; deliver(); }
void bm_wlan_service(void) { }
/* ---- the rest of Pi4000 ---- */
int bm_osd_sd_ok(void) { return 1; } int bm_osd_lang_en(void) { return 1; }
const char *bm_hd_unit_path(int u) { (void)u; return 0; } const char *bm_flp_path(int d) { (void)d; return 0; }
void bm_rtc_set_unix(uint64_t s) { (void)s; }
static int n_anet; int bm_anet_from_wlan(const uint8_t *e, uint32_t n) { (void)e; (void)n; n_anet++; return 0; }
void bm_anet_poll(void) { }
void bm_sock_poll(void) { }
void bm_netsvc_start(void) { } static int n_addr; void bm_netsvc_addr(void) { n_addr++; } void bm_netsvc_poll(void) { }
int bm_upd_busy(void) { return 0; } int bm_cd_in_use(const char *p) { (void)p; return 0; }
int bm_sys_dir(void) { return 0; } int bm_dat_dir(void) { return 0; }
/* no card: no amiga/dat/wlan.txt */
int bm_sd_read(uint32_t l, uint32_t n, void *b) { (void)l; (void)n; (void)b; return -1; } int bm_sd_write(uint32_t l, uint32_t n, const void *b) { (void)l; (void)n; (void)b; return -1; }
int bm_sd_init(void) { return -1; } void bm_sd_set_shared(int on) { (void)on; } uint32_t bm_sd_sectors(void) { return 0; }

#define CHK(c, ...) do { n_chk++; if (!(c)) { bad++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static void run(uint32_t ms) { for (uint32_t e = T + ms; T < e; T += 5) bm_net_service(); }
static const char *ip(void) { static char b[16]; bm_net_ip(b); return b; }

int main(void)
{
    /* 1. neither: nothing starts */
    run(12000);
    CHK(!lwip_up && !bm_net_state() && !bm_net_undecided(), "a Pi without a socket, WLAN off");
    CHK(lan_asked == 1, "the socket is asked, on by default");

    /* 2. the socket while it negotiates: WaitNet is to wait */
    l_state = BM_LAN_STARTING; run(100);
    CHK(bm_net_undecided() && bm_net_state() == BM_WLAN_STARTING && !lwip_up, "negotiating");
    l_state = BM_LAN_NOCABLE; run(100);
    CHK(!bm_net_undecided() && !bm_net_state() && !lwip_up, "no cable, no WLAN: off");

    /* 3. WLAN alone, as before v2.05 */
    w_state = BM_WLAN_CONNECTED; bm_net_link(1); run(8000);
    CHK(!strcmp(ip(), "192.168.1.50") && !bm_net_cable() && !wrong_mac, "WLAN: %s", ip());
    CHK(!n_out[1], "nothing on the cable");

    /* 4. the cable comes: over to it, the WLAN's address given back */
    l_state = BM_LAN_UP; run(8000);
    CHK(!strcmp(ip(), "192.168.2.50") && bm_net_cable() && bm_net_state() == BM_WLAN_CONNECTED, "cable: %s", ip());
    CHK(n_rel[0] == 1 && n_disc[1] == 1 && !wrong_mac, "released %d, asked %d, wrong %d", n_rel[0], n_disc[1], wrong_mac);
    CHK(!memcmp(bm_net_mac(), lmac, 6) && !memcmp(nif.hwaddr, lmac, 6), "the socket's own hardware address");

    /* 5. what still comes over the WLAN is not looked at, and nothing goes out there */
    int a = n_anet, o = n_out[0];
    uint8_t f[60]; memset(f, 0xff, 6); memcpy(f + 6, "\2\0\0\0\0\1", 6); f[12] = 8; f[13] = 6;
    w_rx(f, 60); CHK(n_anet == a, "a WLAN frame got in");
    l_rx(f, 60); CHK(n_anet == a + 1, "a cable frame did not get in");
    run(3000); CHK(n_out[0] == o, "a frame went out over the WLAN");

    /* 6. a loose cable, 2 s: nothing starts afresh */
    int d = n_disc[1];
    l_state = BM_LAN_NOCABLE; run(2000); CHK(bm_net_cable() && !strcmp(ip(), "192.168.2.50"), "short gap: %s", ip());
    l_state = BM_LAN_UP; run(6000); CHK(n_disc[1] == d && !strcmp(ip(), "192.168.2.50") && bm_net_cable(), "after it");

    /* 7. pulled: back to the WLAN, which was there all the time */
    l_state = BM_LAN_NOCABLE; run(3500 + 8000);
    CHK(!bm_net_cable() && !strcmp(ip(), "192.168.1.50") && !memcmp(nif.hwaddr, wmac, 6) && !wrong_mac, "back on the WLAN: %s", ip());

    /* 8. the WLAN goes meanwhile, and with it all */
    w_state = BM_WLAN_READY; bm_net_link(0); run(500);
    CHK(!ip()[0] && !bm_net_nif() && bm_net_state() == BM_WLAN_READY, "all gone");

    /* 9. only the cable, WLAN off */
    w_state = BM_WLAN_OFF; l_state = BM_LAN_UP; run(8000);
    CHK(!strcmp(ip(), "192.168.2.50") && bm_net_state() == BM_WLAN_CONNECTED && bm_upd_online(), "cable without WLAN: %s", ip());

    /* 10. the WLAN comes and goes while the cable is in: nobody notices */
    d = n_disc[1];
    w_state = BM_WLAN_CONNECTED; bm_net_link(1); run(3000); w_state = BM_WLAN_READY; bm_net_link(0); run(3000);
    CHK(n_disc[1] == d && bm_net_cable() && !strcmp(ip(), "192.168.2.50"), "the cable undisturbed");

    /* 11. switched off in the menu: at once, no 3 s */
    w_state = BM_WLAN_CONNECTED; bm_net_link(1); run(50);
    bm_lan_on = 0; run(5); CHK(lan_asked == 0, "the setting gets there");
    l_state = BM_LAN_OFF; run(8000);
    CHK(!bm_net_cable() && !strcmp(ip(), "192.168.1.50"), "off: %s", ip());
    printf("%d checks, %d failed\n", n_chk, bad);
    return bad != 0;
}
