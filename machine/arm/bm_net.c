/* bm_net.c — Pi4000: the network on the Pi's WLAN (v1.28).
 *
 * lwIP (BSD licence, machine/arm/ext/lwip) without an OS, polled from core 2:
 * one Ethernet interface on bm_wlan.c, DHCP, the names "pi4000" (mDNS, for
 * http://pi4000.local) and "PI4000" (NetBIOS, for http://pi4000 on Windows),
 * the clock from the internet (SNTP -> the A4000's clock, German time),
 * and a small web page to put files into amiga/rom, adf, hdf, hdd and config - and
 * nowhere else on the card.
 * The SMB share and the Windows / Mac network visibility: bm_netsvc.c.
 *
 * Everything here runs on core 2, the core that already does every other
 * card access - so a file from the network and the Amiga's own disk
 * requests never meet on the card at the same time. A file the Amiga has
 * in use (a mounted HDF, an inserted ADF) is not overwritten or deleted.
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
#include "bm_lan.h"
#include "bm_update.h"

#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "lwip/dhcp.h"
#include "lwip/timeouts.h"
#include "lwip/etharp.h"
#include "netif/ethernet.h"
#include "lwip/apps/mdns.h"
#include "lwip/apps/netbiosns.h"
#include "lwip/apps/sntp.h"

extern void kprintf(const char *fmt, ...);
extern int  bm_osd_sd_ok(void);
extern int  bm_osd_lang_en(void);
extern const char *bm_hd_unit_path(int u);
extern const char *bm_flp_path(int drive);

/* ---- lwIP's needs ----------------------------------------------------------- */

/* the two C library functions lwIP wants that the kernel lacks */
#ifndef BM_NET_HOST_TEST
#include <stdarg.h>
typedef struct { char *p; size_t left; int n; } snp_t;
static void snp_putc(void *d, char c)
{
    snp_t *s = d;
    if (s->left > 1) { *s->p++ = c; *s->p = 0; s->left--; }
    s->n++;
}
int snprintf(char *buf, size_t size, const char *fmt, ...)
{
    snp_t s = { buf, size, 0 };
    if (size) buf[0] = 0;
    va_list v;
    va_start(v, fmt);
    vkprintf_pc(snp_putc, &s, fmt, v);
    va_end(v);
    return s.n;
}
long strtol(const char *s, char **end, int base)
{
    long v = 0; int neg = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-' || *s == '+') neg = *s++ == '-';
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] | 32) == 'x') { s += 2; base = 16; }
    else if (base == 0) base = s[0] == '0' ? 8 : 10;
    for (;;) {
        int d = *s >= '0' && *s <= '9' ? *s - '0' : (*s | 32) >= 'a' && (*s | 32) <= 'z' ? (*s | 32) - 'a' + 10 : 99;
        if (d >= base) break;
        v = v * base + d; s++;
    }
    if (end) *end = (char *)s;
    return neg ? -v : v;
}
long __isoc23_strtol(const char *s, char **end, int base) { return strtol(s, end, base); }
#endif

uint32_t sys_now(void) { return bm_wlan_ms(); }
uint32_t bm_net_rand(void)
{
    static uint32_t x;
    uint64_t c;
#ifndef BM_NET_HOST_TEST
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(c));
#else
    c = (uint64_t)rand();
#endif
    x ^= (uint32_t)c ^ (uint32_t)(c >> 29);
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return x;
}

/* the clock: SNTP gives UTC; the A4000's clock runs on German time */
extern void bm_rtc_set_unix(uint64_t unix_secs);
static int last_sunday(int y, int m)
{
    /* day of month of the last Sunday of March / October (Zeller) */
    int d = 31;
    int yy = y, mm = m;
    if (mm < 3) { mm += 12; yy--; }
    int k = yy % 100, j = yy / 100;
    int h = (d + 13 * (mm + 1) / 5 + k + k / 4 + j / 4 + 5 * j) % 7;   /* 0 = Saturday */
    int dow = (h + 6) % 7;                                          /* 0 = Sunday */
    return d - dow;
}
static uint64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (uint64_t)((int64_t)era * 146097 + doe - 719468);
}
static uint64_t utc_base;                    /* UTC seconds at utc_ms, 0 = not known yet */
static uint32_t utc_ms;
void bm_net_sntp_set(unsigned long sec)
{
    uint64_t u = (uint64_t)sec;
    /* year of u */
    int y = 1970 + (int)(u / 31556952u);
    uint64_t s_start = days_from_civil(y, 3, last_sunday(y, 3)) * 86400u + 3600u;    /* 01:00 UTC */
    uint64_t s_end = days_from_civil(y, 10, last_sunday(y, 10)) * 86400u + 3600u;
    int off = (u >= s_start && u < s_end) ? 7200 : 3600;
    kprintf("[NET] time from the internet: %u (UTC+%d h)\n", (uint32_t)u, off / 3600);
    utc_base = u; utc_ms = bm_wlan_ms();
    bm_rtc_set_unix(u + (uint64_t)off);
}

/* ---- the interface ------------------------------------------------------------ */

static struct netif nif;
static int lwip_up, nif_added, link_is_up;

/* v2.05: which of the two it runs on */
enum { VIA_NONE, VIA_WLAN, VIA_LAN };
static volatile int via;
volatile int bm_lan_on = 1;
int bm_net_cable(void) { return via == VIA_LAN; }
int bm_net_tx(const uint8_t *e, uint32_t n) { return via == VIA_LAN ? bm_lan_tx(e, n) : bm_wlan_tx(e, n); }
const uint8_t *bm_net_mac(void) { return via == VIA_LAN ? bm_lan_mac() : bm_wlan_mac(); }
int bm_net_state(void)
{
    if (via == VIA_LAN) return BM_WLAN_CONNECTED;
    int w = bm_wlan_state();
    return w == BM_WLAN_OFF && bm_lan_state() == BM_LAN_STARTING ? BM_WLAN_STARTING : w;
}
static uint8_t frame[1600];

/* the first frames in and out, in a line each: what reaches the Pi and
   what it answers (ARP, DHCP, TCP to 80/445, mDNS, WS-Discovery) */
static int log_in = 80, log_out = 40;
static void frame_log(const char *dir, const uint8_t *e, uint32_t n)
{
    if (n < 14) return;
    uint32_t et = ((uint32_t)e[12] << 8) | e[13];
    const char *to = (e[0] == 0xff) ? "broadcast" : (e[0] & 1) ? "multicast" : "unicast";
    if (et == 0x0806 && n >= 42) {
        kprintf("[NET] %s %s ARP %s %u.%u.%u.%u -> %u.%u.%u.%u\n", dir, to, e[21] == 1 ? "who-has" : "reply",
                e[28], e[29], e[30], e[31], e[38], e[39], e[40], e[41]);
    } else if (et == 0x0800 && n >= 34) {
        const uint8_t *ip = e + 14;
        uint32_t hl = (ip[0] & 15) * 4u, pr = ip[9];
        uint32_t sp = 0, dp = 0, fl = 0;
        if ((pr == 6 || pr == 17) && n >= 14 + hl + 4) { sp = ((uint32_t)ip[hl] << 8) | ip[hl + 1]; dp = ((uint32_t)ip[hl + 2] << 8) | ip[hl + 3]; }
        if (pr == 6 && n >= 14 + hl + 14) fl = ip[hl + 13];
        kprintf("[NET] %s %s %s %u.%u.%u.%u:%u -> %u.%u.%u.%u:%u%s\n", dir, to, pr == 6 ? "TCP" : pr == 17 ? "UDP" : pr == 1 ? "ICMP" : "IP",
                ip[12], ip[13], ip[14], ip[15], sp, ip[16], ip[17], ip[18], ip[19], dp,
                pr == 6 ? ((fl & 0x12) == 0x02 ? " SYN" : (fl & 0x12) == 0x12 ? " SYN-ACK" : "") : "");
        if (pr == 17 && sp == 67)
            kprintf("[NET]     DHCP answer from hardware address %02x:%02x:%02x:%02x:%02x:%02x\n",
                    e[6], e[7], e[8], e[9], e[10], e[11]);
    } else {
        kprintf("[NET] %s %s type %04x, %u bytes\n", dir, to, et, n);
    }
}

static err_t linkout(struct netif *n, struct pbuf *p)
{
    (void)n;
    if (p->tot_len > sizeof frame) return ERR_BUF;
    pbuf_copy_partial(p, frame, p->tot_len, 0);
    if (log_out > 0) { log_out--; frame_log("out", frame, p->tot_len); }
    return bm_net_tx(frame, p->tot_len) ? ERR_MEM : ERR_OK;
}
static err_t nif_init(struct netif *n)
{
    n->name[0] = 'w'; n->name[1] = 'l';
    n->output = etharp_output;
    n->linkoutput = linkout;
    n->mtu = 1500;
    n->hwaddr_len = 6;
    memcpy(n->hwaddr, bm_net_mac(), 6);
    n->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET | NETIF_FLAG_IGMP;
    return ERR_OK;
}
uint32_t bm_net_nobuf;                       /* dropped, no buffer: for bm_netsvc.c's lines in log.txt */
static void eth_in(const uint8_t *d, uint32_t n)
{
    if (!nif_added) return;
    if (log_in > 0) { log_in--; frame_log("in ", d, n); }
    { extern int bm_anet_from_wlan(const uint8_t *eth, uint32_t n);   /* v1.43: answers for the Amiga */
      if (bm_anet_from_wlan(d, n)) return; }
    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)n, PBUF_POOL);
    if (!p) { bm_net_nobuf++; return; }
    pbuf_take(p, d, (u16_t)n);
    if (nif.input(p, &nif) != ERR_OK) pbuf_free(p);
}

static void wlan_in(const uint8_t *d, uint32_t n) { if (via != VIA_LAN) eth_in(d, n); }
static void lan_in(const uint8_t *d, uint32_t n) { if (via == VIA_LAN) eth_in(d, n); }

static void http_start(void);
static int sntp_on, mdns_on;
extern void bm_netsvc_start(void);           /* bm_netsvc.c: SMB, WS-Discovery, LLMNR */
extern void bm_netsvc_addr(void);
extern void bm_netsvc_poll(void);

static void devinfo_txt(struct mdns_service *s, void *u)
{
    (void)u;
    mdns_resp_add_service_txtitem(s, "model=Xserve", 12);   /* the Finder's server icon */
}

static void status_cb(struct netif *n)
{
    if (ip4_addr_isany_val(*netif_ip4_addr(n))) kprintf("[NET] %u s: address gone (DHCP starts over)\n", sys_now() / 1000);
    if (!ip4_addr_isany_val(*netif_ip4_addr(n))) {
        {
            struct dhcp *d = netif_dhcp_data(n);
            kprintf("[NET] %u s: address %s (lease %u s)\n", sys_now() / 1000, ip4addr_ntoa(netif_ip4_addr(n)),
                    d ? (unsigned)d->offered_t0_lease : 0u);
        }
        if (mdns_on) mdns_resp_announce(n);
        bm_netsvc_addr();
        if (!sntp_on) {
            sntp_setoperatingmode(SNTP_OPMODE_POLL);
            sntp_setservername(0, "pool.ntp.org");
            sntp_init();
            sntp_on = 1;
        }
    }
}

static volatile int link_req = -1;
void bm_net_link(int up) { link_req = up; }

static void link_apply(int up)
{
    if (up == link_is_up) return;
    link_is_up = up;
    if (up) {
        if (!nif_added) {
            ip4_addr_t z; ip4_addr_set_zero(&z);
            netif_add(&nif, &z, &z, &z, 0, nif_init, ethernet_input);
            netif_set_default(&nif);
            netif_set_hostname(&nif, "pi4000");
            netif_set_status_callback(&nif, status_cb);
            nif_added = 1;
            mdns_resp_init();
            if (mdns_resp_add_netif(&nif, "pi4000") == ERR_OK) {
                mdns_resp_add_service(&nif, "Pi4000", "_http", DNSSD_PROTO_TCP, 80, 0, 0);
                mdns_resp_add_service(&nif, "Pi4000", "_smb", DNSSD_PROTO_TCP, 445, 0, 0);
                mdns_resp_add_service(&nif, "Pi4000", "_device-info", DNSSD_PROTO_TCP, 0, devinfo_txt, 0);
                mdns_on = 1;
            }
            netbiosns_init();
            http_start();
            bm_netsvc_start();
        }
        memcpy(nif.hwaddr, bm_net_mac(), 6);              /* the socket's and the WLAN's are not the same */
        netif_set_up(&nif);
        netif_set_link_up(&nif);
        dhcp_start(&nif);
        kprintf("[NET] link up (%s), asking for an address (DHCP)\n", via == VIA_LAN ? "cable" : "WLAN");
    } else if (nif_added) {
        if (sntp_on) { sntp_stop(); sntp_on = 0; }
        dhcp_release_and_stop(&nif);
        netif_set_link_down(&nif);
        netif_set_down(&nif);
        kprintf("[NET] link down\n");
    }
}

/* v1.43 (bm_anet.c): the WLAN interface, while it has an address */
struct netif *bm_net_nif(void)
{
    if (!nif_added || !link_is_up || ip4_addr_isany_val(*netif_ip4_addr(&nif))) return 0;
    return &nif;
}

int bm_upd_online(void) { return bm_net_nif() != 0; }       /* v1.94 (bm_update.c) */

int bm_net_ip(char *out)
{
    if (!nif_added || !link_is_up || ip4_addr_isany_val(*netif_ip4_addr(&nif))) { out[0] = 0; return 0; }
    const char *s = ip4addr_ntoa(netif_ip4_addr(&nif));
    int i = 0;
    while (s[i] && i < 15) { out[i] = s[i]; i++; }
    out[i] = 0;
    return 1;
}

/* ---- settings: amiga/dat/wlan.txt ------------------------------------------- */

static volatile int cfg_on = -1;
static char cfg_ssid[33], cfg_pw[65], cfg_smbpw[65] = "amiga";
static volatile int cfg_dirty;

static void cfg_load(void)
{
    bm_file_t f;
    cfg_on = 0;
    if (bm_fat_find("amiga/dat/wlan.txt", &f) || f.is_dir || f.size > 1024) return;
    char b[1025];
    int n = bm_fat_read(&f, b, (uint32_t)f.size);
    if (n <= 0) return;
    b[n] = 0;
    char *p = b;
    while (*p) {
        char *e = p;
        while (*e && *e != '\n') e++;
        char *l = p;
        p = *e ? e + 1 : e;
        *e = 0;
        if (e > l && e[-1] == '\r') e[-1] = 0;
        /* English keys (v1.28) and the older German ones */
        if (!strncmp(l, "on=", 3) || !strncmp(l, "an=", 3)) cfg_on = l[3] == '1' || l[3] == 'j' || l[3] == 'y';
        else if (!strncmp(l, "ssid=", 5)) { int i = 0; while (l[5 + i] && i < 32) { cfg_ssid[i] = l[5 + i]; i++; } cfg_ssid[i] = 0; }
        else if (!strncmp(l, "password=", 9) || !strncmp(l, "passwort=", 9)) { int i = 0; while (l[9 + i] && i < 64) { cfg_pw[i] = l[9 + i]; i++; } cfg_pw[i] = 0; }
        else if ((!strncmp(l, "smb_password=", 13) || !strncmp(l, "smb_passwort=", 13)) && l[13]) { int i = 0; while (l[13 + i] && i < 64) { cfg_smbpw[i] = l[13 + i]; i++; } cfg_smbpw[i] = 0; }
    }
}
static void cfg_write(void)
{
    char b[384];
    int n = 0;
    const char *parts[] = { "on=", cfg_on > 0 ? "1" : "0", "\r\nssid=", cfg_ssid, "\r\npassword=", cfg_pw,
                            "\r\nsmb_password=", cfg_smbpw, "\r\n" };
    for (unsigned k = 0; k < sizeof parts / sizeof parts[0]; k++)
        for (const char *s = parts[k]; *s && n < (int)sizeof b - 1; s++) b[n++] = *s;
    bm_file_t f;
    extern int bm_sys_dir(void), bm_dat_dir(void);
    if (bm_fat_find("amiga/dat/wlan.txt", &f) && (bm_dat_dir(), bm_fat_create("amiga/dat", "wlan.txt", 0, &f))) {
        kprintf("[NET] amiga/dat/wlan.txt: could not create\n");
        return;
    }
    if (bm_fat_rewrite(&f, b, (uint32_t)n)) kprintf("[NET] amiga/dat/wlan.txt: could not write\n");
}
int bm_wlan_cfg_on(void) { return cfg_on > 0; }
const char *bm_net_smb_password(void) { return cfg_smbpw; }
void bm_wlan_cfg_set_on(int on)
{
    cfg_on = on ? 1 : 0;
    cfg_dirty = 1;
    bm_wlan_request_on(on);
    if (on && cfg_ssid[0]) bm_wlan_request_join_saved(cfg_ssid, cfg_pw, cfg_pw[0] != 0);
}
int bm_wlan_cfg_saved(char *ssid, char *pw)
{
    if (!cfg_ssid[0]) return 0;
    memcpy(ssid, cfg_ssid, 33);
    memcpy(pw, cfg_pw, 65);
    return 1;
}
void bm_wlan_cfg_save(const char *ssid, const char *pw)
{
    int i;
    for (i = 0; ssid[i] && i < 32; i++) cfg_ssid[i] = ssid[i];
    cfg_ssid[i] = 0;
    for (i = 0; pw[i] && i < 64; i++) cfg_pw[i] = pw[i];
    cfg_pw[i] = 0;
    cfg_on = 1;
    cfg_dirty = 1;
}

/* ---- the file page ----------------------------------------------------------- */

static const char page_html[] =
"<!DOCTYPE html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
"<title>Pi4000</title><style>"
"body{margin:0;font:15px/1.4 Verdana,Arial,sans-serif;background:#0055aa;color:#fff}"
"header{background:#fff;color:#0055aa;padding:10px 16px;border-bottom:4px solid #ff8800}"
"header b{font-size:20px}main{padding:12px 16px;max-width:900px;margin:auto}"
".tabs button{background:#0055aa;color:#fff;border:2px solid #fff;padding:6px 14px;margin:0 6px 8px 0;font:inherit;cursor:pointer}"
".tabs button.on{background:#fff;color:#0055aa}"
"#path{margin:6px 0;color:#ffd08a}#path a{color:#ffd08a}"
"table{width:100%;border-collapse:collapse;background:#fff;color:#003366}"
"td,th{padding:5px 8px;border-bottom:1px solid #c8d8ea;text-align:left}th{background:#ff8800;color:#fff}"
"td.r{text-align:right;white-space:nowrap}a{color:#0055aa}button.x{background:none;border:0;color:#c00;cursor:pointer;font:inherit}"
"#drop{border:3px dashed #fff;padding:18px;text-align:center;margin:12px 0;cursor:pointer}#drop.over{background:#3377cc}"
".bar{height:10px;background:#fff;margin-top:6px}.bar div{height:10px;background:#ff8800;width:0}"
"#msg{min-height:1.4em;margin:6px 0;color:#ffd08a}small{color:#cfe0f3}"
"</style></head><body><header><b>Pi4000</b> &nbsp; <span id=\"t0\"></span></header><main>"
"<div class=\"tabs\" id=\"tabs\"></div><div id=\"path\"></div>"
"<div id=\"drop\"><span id=\"t1\"></span><input type=\"file\" id=\"fi\" multiple style=\"display:none\"><div class=\"bar\"><div id=\"bar\"></div></div></div>"
"<div id=\"msg\"></div><p><button id=\"mk\"></button> <small id=\"free\"></small></p>"
"<table><thead><tr><th id=\"h1\"></th><th id=\"h2\"></th><th></th></tr></thead><tbody id=\"list\"></tbody></table>"
"</main><script>"
"var en=false,root='adf',dir='adf';"
"var T={de:['Dateien auf der SD-Karte','Dateien hierher ziehen oder hier klicken','Name','Gr\xC3\xB6" "\xC3\x9F" "e','Neuer Ordner','Ordnername:','frei','l\xC3\xB6" "schen','Wirklich l\xC3\xB6" "schen: ','hochgeladen','Fehler: ','wird vom Amiga benutzt','Kickstart-ROMs','Disketten','Festplatten-Images','Festplatten-Ordner','Einstellungen','CD-Abbilder','Screenshots'],"
"en:['Files on the SD card','Drop files here or click','Name','Size','New folder','Folder name:','free','delete','Really delete: ','uploaded','Error: ','in use by the Amiga','Kickstart ROMs','Floppies','Hard disk images','Hard disk folders','Settings','CD images','Screenshots']};"
"function t(i){return T[en?'en':'de'][i]}"
"function sz(n){return n>=1073741824?(n/1073741824).toFixed(2)+' GB':n>=1048576?(n/1048576).toFixed(1)+' MB':n>=1024?Math.round(n/1024)+' KB':n+' B'}"
"function q(s){return encodeURIComponent(s)}"
"function msg(s){document.getElementById('msg').textContent=s}"
"function tabs(){var r=[['rom',12],['adf',13],['hdf',14],['hdd',15],['iso',17],['config',16],['scr',18]],h='';r.forEach(function(x){h+='<button class=\"'+(root==x[0]?'on':'')+'\" onclick=\"go(\\''+x[0]+'\\',\\''+x[0]+'\\')\">'+t(x[1])+'</button>'});document.getElementById('tabs').innerHTML=h}"
"function go(r,d){root=r;dir=d;tabs();load()}"
"function load(){fetch('/api/list?dir='+q(dir)).then(function(r){return r.json()}).then(function(j){"
"var p=dir.split('/'),h='',acc='';p.forEach(function(s,i){acc+=(i?'/':'')+s;h+=(i?' / ':'')+'<a href=\"#\" onclick=\"go(root,\\''+acc.replace(/'/g,\"\\\\'\")+'\\');return false\">'+s+'</a>'});"
"document.getElementById('path').innerHTML='amiga / '+h;"
"var b='';j.files.sort(function(a,c){return (c.d-a.d)||a.n.localeCompare(c.n)});j.files.forEach(function(f){if(f.n[0]=='.'||f.n=='_info.txt')return;var full=dir+'/'+f.n;"
"b+='<tr><td>'+(f.d?'&#128193; <a href=\"#\" onclick=\"go(root,this.dataset.p);return false\" data-p=\"'+full.replace(/\"/g,'&quot;')+'\">'+esc(f.n)+'</a>':'<a href=\"/api/get?path='+q(full)+'\">'+esc(f.n)+'</a>')+'</td><td class=\"r\">'+(f.d?'':sz(f.s))+'</td>'"
"+'<td class=\"r\"><button class=\"x\" data-p=\"'+full.replace(/\"/g,'&quot;')+'\" onclick=\"del(this.dataset.p)\">'+t(7)+'</button></td></tr>'});"
"document.getElementById('list').innerHTML=b;document.getElementById('free').textContent=j.free?sz(j.free)+' '+t(6):''})}"
"function esc(s){return s.replace(/&/g,'&amp;').replace(/</g,'&lt;')}"
"function del(p){if(!confirm(t(8)+p))return;fetch('/api/del?path='+q(p),{method:'POST'}).then(function(r){return r.text()}).then(function(s){if(s!='ok')msg(t(10)+s);load()})}"
"document.getElementById('mk').onclick=function(){var n=prompt(t(5));if(!n)return;fetch('/api/mkdir?path='+q(dir+'/'+n),{method:'POST'}).then(function(r){return r.text()}).then(function(s){if(s!='ok')msg(t(10)+s);load()})};"
"var queue=[],busy=false;"
"function up(){if(busy||!queue.length)return;busy=true;var f=queue.shift(),x=new XMLHttpRequest();"
"x.open('PUT','/api/up?path='+q(dir+'/'+f.name));x.upload.onprogress=function(e){document.getElementById('bar').style.width=(e.loaded*100/e.total)+'%';msg(f.name+' '+Math.round(e.loaded*100/e.total)+'%')};"
"x.onload=function(){busy=false;msg(x.responseText=='ok'?f.name+' '+t(9):t(10)+f.name+': '+x.responseText);document.getElementById('bar').style.width='0';load();up()};"
"x.onerror=function(){busy=false;msg(t(10)+f.name);up()};x.send(f)}"
"function add(fl){for(var i=0;i<fl.length;i++)queue.push(fl[i]);up()}"
"var d=document.getElementById('drop'),fi=document.getElementById('fi');d.onclick=function(){fi.click()};fi.onchange=function(){add(fi.files);fi.value=''};"
"d.ondragover=function(e){e.preventDefault();d.className='over'};d.ondragleave=function(){d.className=''};"
"d.ondrop=function(e){e.preventDefault();d.className='';add(e.dataTransfer.files)};"
"fetch('/api/info').then(function(r){return r.json()}).then(function(j){en=j.en;['t0','t1','h1','h2','mk'].forEach(function(id,i){document.getElementById(id).textContent=t([0,1,2,3,4][i])});tabs();load()});"
"</script></body></html>";

static uint32_t moved_kb;
uint32_t bm_net_kb(void) { return moved_kb; }

/* is path (amiga/...) in use by the Amiga: a mounted image, an inserted disk */
static int ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return *a == *b;
}
static int in_use(const char *path)
{
    for (int u = 0; u < 16; u++) { const char *p = bm_hd_unit_path(u); if (p && p[0] && ieq(p, path)) return 1; }
    for (int d = 0; d < 4; d++) { const char *p = bm_flp_path(d); if (p && p[0] && ieq(p, path)) return 1; }
    { extern int bm_cd_in_use(const char *path); if (bm_cd_in_use(path)) return 1; }   /* v1.42 */
    return 0;
}

/* what the SMB server (bm_smb.c) asks of us */
int bm_smb_in_use(const char *path) { return in_use(path); }
uint32_t bm_smb_random(void) { return bm_net_rand(); }
uint32_t bm_smb_ms(void) { return bm_wlan_ms(); }
const char *bm_smb_password(void) { return cfg_smbpw; }
uint64_t bm_smb_unix_now(void)
{
    return utc_base ? utc_base + (uint32_t)(bm_wlan_ms() - utc_ms) / 1000u : 0;
}

/* "adf/Games/x.adf" -> "amiga/adf/Games/x.adf", only below rom, adf, hdf, hdd, iso, config, scr */
static int safe_path(const char *in, char *out, int max)
{
    static const char *const roots[] = { "rom", "adf", "hdf", "hdd", "iso", "config", "scr" };
    int ok = 0;
    for (int r = 0; r < 7; r++) {
        int l = (int)strlen(roots[r]);
        if (!strncmp(in, roots[r], (size_t)l) && (in[l] == 0 || in[l] == '/')) ok = 1;
    }
    if (!ok) return -1;
    int o = 0;
    const char *pre = "amiga/";
    while (*pre) out[o++] = *pre++;
    for (const char *s = in; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c < 32 || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return -1;
        if (c == '/' && (s[1] == '/' || s[1] == 0)) return -1;
        if (c == '.' && (s == in || s[-1] == '/') && (s[1] == '.' || s[1] == '/' || s[1] == 0)) return -1;
        if (o >= max - 1) return -1;
        out[o++] = (char)c;
    }
    out[o] = 0;
    return 0;
}
static void split(char *full, char **dir, char **name)
{
    char *s = full, *last = 0;
    for (; *s; s++) if (*s == '/') last = s;
    *last = 0;
    *dir = full;
    *name = last + 1;
}

/* ---- HTTP on raw TCP ---- */

#define UPBUF (64 * 1024)

typedef struct {
    struct tcp_pcb *pcb;
    int phase;                       /* 0 headers, 1 body, 2 answering, 3 closing */
    char hdr[2048];
    int hlen;
    char method[8];
    char target[600];
    uint64_t clen, got;
    /* upload */
    int up;
    bm_file_t f;
    uint8_t *wbuf;
    uint32_t wlen;
    uint64_t woff;
    int werr;
    /* answer */
    uint8_t *out;                    /* tlsf, freed when sent */
    uint32_t olen, opos;
    int dl;                          /* a file download */
    bm_file_t rf;
    uint64_t rpos, rsize;
    uint8_t *rbuf;
    uint32_t rn, ro;                    /* rbuf: bytes from the card, of these handed to lwIP */
} hc_t;

static void hc_free(hc_t *c)
{
    if (c->wbuf) tlsf_free(tlsf, c->wbuf);
    if (c->out) tlsf_free(tlsf, c->out);
    if (c->rbuf) tlsf_free(tlsf, c->rbuf);
    tlsf_free(tlsf, c);
}
static void hc_close(hc_t *c)
{
    struct tcp_pcb *p = c->pcb;
    if (p) {
        tcp_arg(p, 0); tcp_recv(p, 0); tcp_sent(p, 0); tcp_err(p, 0); tcp_poll(p, 0, 0);
        if (tcp_close(p) != ERR_OK) tcp_abort(p);
    }
    c->pcb = 0;
    hc_free(c);
}

static void hc_push(hc_t *c)
{
    struct tcp_pcb *p = c->pcb;
    if (!p) return;
    for (;;) {
        uint32_t room = tcp_sndbuf(p);
        if (room < 512) break;
        if (c->out && c->opos < c->olen) {
            uint32_t n = c->olen - c->opos;
            if (n > room) n = room;
            if (tcp_write(p, c->out + c->opos, (u16_t)(n > 0xffff ? 0xffff : n), TCP_WRITE_FLAG_COPY) != ERR_OK) break;
            c->opos += n > 0xffff ? 0xffff : n;
            continue;
        }
        if (c->dl && c->rpos < c->rsize) {
            /* the card in whole pieces of 16 KB; before, each acknowledged
               packet asked it for just as many bytes */
            if (c->ro >= c->rn) {
                uint32_t k = c->rsize - c->rpos > 16384 ? 16384 : (uint32_t)(c->rsize - c->rpos);
                int r = bm_fat_read_at(&c->rf, c->rpos, c->rbuf, k);
                if (r <= 0) { c->dl = 0; break; }
                c->rn = (uint32_t)r; c->ro = 0;
                moved_kb += (uint32_t)r >> 10;
            }
            uint32_t n = c->rn - c->ro;
            if (n > room) n = room;
            if (tcp_write(p, c->rbuf + c->ro, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK) break;
            c->ro += n;
            c->rpos += n;
            continue;
        }
        break;
    }
    tcp_output(p);
}

static int answer_done(hc_t *c)
{
    return (!c->out || c->opos >= c->olen) && (!c->dl || c->rpos >= c->rsize);
}

static void reply(hc_t *c, int code, const char *type, const char *body, uint32_t blen, uint64_t extra_len)
{
    char h[256];
    const char *msg = code == 200 ? "OK" : code == 404 ? "Not Found" : code == 403 ? "Forbidden" : code == 409 ? "Conflict" : "Error";
    uint64_t total = blen + extra_len;
    int n = 0;
    const char *parts[] = { "HTTP/1.1 ", 0, " ", msg, "\r\nContent-Type: ", type, "\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: ", 0, "\r\n\r\n" };
    char codes[8], lens[24];
    { int v = code, k = 0; char t[8]; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); for (int i = 0; i < k; i++) codes[i] = t[k - 1 - i]; codes[k] = 0; }
    { uint64_t v = total; int k = 0; char t[24]; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); for (int i = 0; i < k; i++) lens[i] = t[k - 1 - i]; lens[k] = 0; }
    parts[1] = codes; parts[7] = lens;
    for (unsigned k = 0; k < sizeof parts / sizeof parts[0]; k++)
        for (const char *s = parts[k]; *s && n < (int)sizeof h - 1; s++) h[n++] = *s;
    c->out = tlsf_malloc(tlsf, (uint32_t)n + blen + 1);
    if (!c->out) { hc_close(c); return; }
    memcpy(c->out, h, (uint32_t)n);
    if (blen) memcpy(c->out + n, body, blen);
    c->olen = (uint32_t)n + blen;
    c->opos = 0;
    c->phase = 2;
    hc_push(c);
}
static void reply_text(hc_t *c, int code, const char *s) { reply(c, code, "text/plain; charset=utf-8", s, (uint32_t)strlen(s), 0); }

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static int query(const char *target, const char *key, char *out, int max)
{
    const char *q = target;
    while (*q && *q != '?') q++;
    if (!*q) return -1;
    q++;
    int kl = (int)strlen(key);
    while (*q) {
        if (!strncmp(q, key, (size_t)kl) && q[kl] == '=') {
            q += kl + 1;
            int o = 0;
            while (*q && *q != '&' && o < max - 1) {
                if (*q == '%' && hexv(q[1]) >= 0 && hexv(q[2]) >= 0) { out[o++] = (char)(hexv(q[1]) * 16 + hexv(q[2])); q += 3; }
                else if (*q == '+') { out[o++] = ' '; q++; }
                else out[o++] = *q++;
            }
            out[o] = 0;
            /* the browser sends UTF-8, the card keeps Latin-1 names (bm_fat) */
            unsigned char *u = (unsigned char *)out;
            int r = 0, w = 0;
            while (u[r]) {
                unsigned c = u[r];
                if (c < 0x80) { u[w++] = (unsigned char)c; r++; }
                else if ((c & 0xe0) == 0xc0 && (u[r + 1] & 0xc0) == 0x80) {
                    unsigned v = ((c & 0x1f) << 6) | (u[r + 1] & 0x3f);
                    u[w++] = v < 0x100 ? (unsigned char)v : '_';
                    r += 2;
                } else {                                     /* beyond Latin-1 */
                    r++;
                    while ((u[r] & 0xc0) == 0x80) r++;
                    u[w++] = '_';
                }
            }
            u[w] = 0;
            return 0;
        }
        while (*q && *q != '&') q++;
        if (*q) q++;
    }
    return -1;
}

/* JSON list of a directory */
typedef struct { char *b; uint32_t n, cap; int first; } jb_t;
static void jput(jb_t *j, const char *s, int len)
{
    if (len < 0) len = (int)strlen(s);
    if (j->n + (uint32_t)len + 8 > j->cap) return;
    memcpy(j->b + j->n, s, (uint32_t)len);
    j->n += (uint32_t)len;
}
static int list_cb(const bm_file_t *f, void *ctx)
{
    jb_t *j = ctx;
    if (!strcmp(f->name, ".") || !strcmp(f->name, "..")) return 0;
    jput(j, j->first ? "{\"n\":\"" : ",{\"n\":\"", -1);
    j->first = 0;
    for (const char *s = f->name; *s; s++) {
        if (*s == '"' || *s == '\\') { char e[2] = { '\\', *s }; jput(j, e, 2); }
        else if ((unsigned char)*s < 32) jput(j, " ", 1);
        else if ((unsigned char)*s >= 0x80) {               /* Latin-1 on the card -> UTF-8 */
            unsigned char c = (unsigned char)*s;
            char e[2] = { (char)(0xc0 | (c >> 6)), (char)(0x80 | (c & 0x3f)) };
            jput(j, e, 2);
        }
        else jput(j, s, 1);
    }
    char num[40];
    uint64_t v = f->is_dir ? 0 : f->size;
    int k = 0; char t[24];
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    int o = 0;
    const char *a = "\",\"s\":";
    while (*a) num[o++] = *a++;
    while (k) num[o++] = t[--k];
    a = f->is_dir ? ",\"d\":1}" : ",\"d\":0}";
    while (*a) num[o++] = *a++;
    jput(j, num, o);
    return 0;
}

static void handle_request(hc_t *c)
{
    char arg[300], path[320];
    const char *t = c->target;
    kprintf("[NET] %s %s\n", c->method, t);
    if (!strcmp(c->method, "GET") && (!strcmp(t, "/") || !strncmp(t, "/?", 2) || !strcmp(t, "/index.html"))) {
        reply(c, 200, "text/html; charset=utf-8", page_html, sizeof page_html - 1, 0);
        return;
    }
    if (!strcmp(c->method, "GET") && !strncmp(t, "/api/info", 9)) {
        const char *s = bm_osd_lang_en() ? "{\"en\":true}" : "{\"en\":false}";
        reply(c, 200, "application/json", s, (uint32_t)strlen(s), 0);
        return;
    }
    if (!strcmp(c->method, "GET") && !strncmp(t, "/api/list", 9)) {
        if (query(t, "dir", arg, sizeof arg) || safe_path(arg, path, sizeof path)) { reply_text(c, 403, "path"); return; }
        jb_t j;
        j.cap = 64 * 1024;
        j.b = tlsf_malloc(tlsf, j.cap);
        if (!j.b) { reply_text(c, 500, "memory"); return; }
        j.n = 0; j.first = 1;
        jput(&j, "{\"files\":[", -1);
        int rc = bm_fat_list(path, list_cb, &j);
        jput(&j, "],\"free\":", -1);
        uint64_t tot = 0, fr = 0;
        bm_fat_space(&tot, &fr);
        char nb[24]; int k = 0; char tt[24]; uint64_t v = fr;
        do { tt[k++] = (char)('0' + v % 10); v /= 10; } while (v);
        int o = 0; while (k) nb[o++] = tt[--k];
        jput(&j, nb, o);
        jput(&j, "}", 1);
        if (rc < 0) reply_text(c, 404, "not found");
        else reply(c, 200, "application/json", j.b, j.n, 0);
        tlsf_free(tlsf, j.b);
        return;
    }
    if (!strcmp(c->method, "GET") && !strncmp(t, "/api/get", 8)) {
        if (query(t, "path", arg, sizeof arg) || safe_path(arg, path, sizeof path)) { reply_text(c, 403, "path"); return; }
        if (bm_fat_find(path, &c->rf) || c->rf.is_dir) { reply_text(c, 404, "not found"); return; }
        c->rbuf = tlsf_malloc(tlsf, 16384);
        if (!c->rbuf) { reply_text(c, 500, "memory"); return; }
        c->dl = 1; c->rpos = 0; c->rn = c->ro = 0; c->rsize = c->rf.size;
        reply(c, 200, "application/octet-stream", 0, 0, c->rsize);
        return;
    }
    if (!strcmp(c->method, "POST") && (!strncmp(t, "/api/del", 8) || !strncmp(t, "/api/mkdir", 10))) {
        int mk = !strncmp(t, "/api/mkdir", 10);
        if (query(t, "path", arg, sizeof arg) || safe_path(arg, path, sizeof path)) { reply_text(c, 403, "path"); return; }
        int depth = 0;
        for (const char *s = path; *s; s++) if (*s == '/') depth++;
        if (depth < 2) { reply_text(c, 403, "path"); return; }       /* not amiga/adf itself */
        if (!mk && in_use(path)) { reply_text(c, 409, bm_osd_lang_en() ? "in use by the Amiga" : "wird vom Amiga benutzt"); return; }
        int rc;
        if (mk) {
            char *d, *n;
            split(path, &d, &n);
            bm_file_t f;
            rc = bm_fat_create(d, n, 1, &f);
        } else rc = bm_fat_delete(path);
        if (rc) { char e[40] = "error "; int k = 6; int v = -rc; char tt[8]; int m = 0; do { tt[m++] = (char)('0' + v % 10); v /= 10; } while (v); while (m) e[k++] = tt[--m]; e[k] = 0; reply_text(c, 500, rc == BM_FAT_E_NOTEMPTY ? "not empty" : rc == BM_FAT_E_EXISTS ? "exists" : e); }
        else reply_text(c, 200, "ok");
        return;
    }
    reply_text(c, 404, "not found");
}

static int start_upload(hc_t *c)
{
    char arg[300], path[320];
    if (query(c->target, "path", arg, sizeof arg) || safe_path(arg, path, sizeof path)) { reply_text(c, 403, "path"); return -1; }
    int depth = 0;
    for (const char *s = path; *s; s++) if (*s == '/') depth++;
    if (depth < 2) { reply_text(c, 403, "path"); return -1; }
    if (in_use(path)) { reply_text(c, 409, bm_osd_lang_en() ? "in use by the Amiga" : "wird vom Amiga benutzt"); return -1; }
    uint64_t tot = 0, fr = 0;
    if (bm_fat_space(&tot, &fr) == 0 && fr < c->clen + 1024 * 1024) { reply_text(c, 500, bm_osd_lang_en() ? "card full" : "Karte voll"); return -1; }
    if (bm_fat_find(path, &c->f) == 0) {
        if (c->f.is_dir) { reply_text(c, 409, "folder"); return -1; }
        if (bm_fat_truncate(&c->f, 0)) { reply_text(c, 500, "truncate"); return -1; }
    } else {
        char *d, *n;
        char p2[320];
        memcpy(p2, path, sizeof p2);
        split(p2, &d, &n);
        int rc = bm_fat_create(d, n, 0, &c->f);
        if (rc) { reply_text(c, 500, "create"); return -1; }
    }
    c->wbuf = tlsf_malloc(tlsf, UPBUF);
    if (!c->wbuf) { reply_text(c, 500, "memory"); return -1; }
    c->up = 1; c->wlen = 0; c->woff = 0; c->werr = 0;
    kprintf("[NET] upload %s (%u KB)\n", path, (uint32_t)(c->clen >> 10));
    return 0;
}
static void flush_upload(hc_t *c)
{
    if (!c->wlen || c->werr) { c->wlen = 0; return; }
    int rc = bm_fat_write_at(&c->f, c->woff, c->wbuf, c->wlen);
    if (rc < 0) { c->werr = rc; kprintf("[NET] write error %d\n", rc); }
    c->woff += c->wlen;
    moved_kb += c->wlen >> 10;
    c->wlen = 0;
}

static err_t hc_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    hc_t *c = arg;
    (void)err;
    if (!c) { if (p) pbuf_free(p); return ERR_OK; }
    if (!p) { hc_close(c); return ERR_OK; }                       /* the other side closed */
    uint32_t used = p->tot_len;
    struct pbuf *q = p;
    uint32_t qoff = 0;
    if (c->phase == 0) {
        /* headers */
        uint32_t take = p->tot_len;
        if (take > sizeof c->hdr - 1 - (uint32_t)c->hlen) take = sizeof c->hdr - 1 - (uint32_t)c->hlen;
        pbuf_copy_partial(p, c->hdr + c->hlen, (u16_t)take, 0);
        int old = c->hlen;
        c->hlen += (int)take;
        c->hdr[c->hlen] = 0;
        char *end = 0;
        for (int i = old > 3 ? old - 3 : 0; i + 3 < c->hlen; i++)
            if (c->hdr[i] == '\r' && c->hdr[i + 1] == '\n' && c->hdr[i + 2] == '\r' && c->hdr[i + 3] == '\n') { end = c->hdr + i; break; }
        if (!end) {
            if (c->hlen >= (int)sizeof c->hdr - 1) { tcp_recved(pcb, (u16_t)used); pbuf_free(p); reply_text(c, 500, "header too long"); return ERR_OK; }
            tcp_recved(pcb, (u16_t)used); pbuf_free(p);
            return ERR_OK;
        }
        *end = 0;
        uint32_t body_at = (uint32_t)(end + 4 - c->hdr) - (uint32_t)old;   /* in this pbuf */
        /* request line */
        int i = 0, o = 0;
        while (c->hdr[i] && c->hdr[i] != ' ' && o < 7) c->method[o++] = c->hdr[i++];
        c->method[o] = 0;
        while (c->hdr[i] == ' ') i++;
        o = 0;
        while (c->hdr[i] && c->hdr[i] != ' ' && c->hdr[i] != '\r' && o < (int)sizeof c->target - 1) c->target[o++] = c->hdr[i++];
        c->target[o] = 0;
        c->clen = 0;
        for (char *h = c->hdr; *h; h++) {
            if ((h == c->hdr || h[-1] == '\n') && (h[0] == 'C' || h[0] == 'c')) {
                const char *k = "content-length:";
                int m = 0;
                while (k[m] && (h[m] | 32) == k[m]) m++;
                if (!k[m]) { const char *v = h + m; while (*v == ' ') v++; uint64_t n = 0; while (*v >= '0' && *v <= '9') n = n * 10 + (uint64_t)(*v++ - '0'); c->clen = n; }
            }
        }
        c->got = 0;
        if (!strcmp(c->method, "PUT") && !strncmp(c->target, "/api/up", 7)) {
            tcp_recved(pcb, (u16_t)(body_at < used ? body_at : used));
            if (start_upload(c)) { pbuf_free(p); return ERR_OK; }
            c->phase = 1;
            qoff = body_at;
            used -= body_at < used ? body_at : used;
        } else {
            tcp_recved(pcb, (u16_t)used);
            pbuf_free(p);
            handle_request(c);
            return ERR_OK;
        }
    }
    if (c->phase == 1) {
        /* the upload's bytes: into the buffer, out to the card when full */
        uint32_t n = p->tot_len - qoff;
        uint32_t pos = qoff;
        while (n) {
            uint32_t k = UPBUF - c->wlen;
            if (k > n) k = n;
            if (c->got + k > c->clen) k = (uint32_t)(c->clen - c->got);
            if (!k) break;
            pbuf_copy_partial(q, c->wbuf + c->wlen, (u16_t)k, (u16_t)pos);
            c->wlen += k; c->got += k; pos += k; n -= k;
            if (c->wlen == UPBUF) flush_upload(c);
        }
        tcp_recved(pcb, (u16_t)used);
        pbuf_free(p);
        if (c->got >= c->clen) {
            flush_upload(c);
            kprintf("[NET] upload done: %u KB%s\n", (uint32_t)(c->got >> 10), c->werr ? " - WRITE ERROR" : "");
            c->up = 0;
            if (c->werr) reply_text(c, 500, bm_osd_lang_en() ? "write error" : "Schreibfehler");
            else reply_text(c, 200, "ok");
        }
        return ERR_OK;
    }
    tcp_recved(pcb, (u16_t)used);
    pbuf_free(p);
    return ERR_OK;
}

static err_t hc_sent(void *arg, struct tcp_pcb *pcb, u16_t len)
{
    hc_t *c = arg;
    (void)pcb; (void)len;
    if (!c) return ERR_OK;
    hc_push(c);
    if (c->phase == 2 && answer_done(c) && tcp_sndqueuelen(c->pcb) == 0) hc_close(c);
    return ERR_OK;
}
static err_t hc_poll(void *arg, struct tcp_pcb *pcb)
{
    hc_t *c = arg;
    (void)pcb;
    if (!c) return ERR_OK;
    if (c->phase == 2) {
        hc_push(c);
        if (answer_done(c) && tcp_sndqueuelen(c->pcb) == 0) hc_close(c);
    }
    return ERR_OK;
}
static void hc_err(void *arg, err_t err)
{
    hc_t *c = arg;
    (void)err;
    if (!c) return;
    if (c->up) { flush_upload(c); kprintf("[NET] upload broken off at %u KB\n", (uint32_t)(c->got >> 10)); }
    c->pcb = 0;                                                  /* already freed by lwIP */
    hc_free(c);
}
static err_t hc_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg;
    if (err != ERR_OK || !pcb) return ERR_VAL;
    if (bm_upd_busy()) { tcp_abort(pcb); return ERR_ABRT; }   /* v1.94: nobody else writes to the card now */
    hc_t *c = tlsf_malloc(tlsf, sizeof *c);
    if (!c) { tcp_abort(pcb); return ERR_ABRT; }
    memset(c, 0, sizeof *c);
    c->pcb = pcb;
    tcp_arg(pcb, c);
    tcp_recv(pcb, hc_recv);
    tcp_sent(pcb, hc_sent);
    tcp_err(pcb, hc_err);
    tcp_poll(pcb, hc_poll, 2);
    tcp_setprio(pcb, TCP_PRIO_MIN);
    return ERR_OK;
}
static void http_start(void)
{
    struct tcp_pcb *p = tcp_new();
    if (!p) return;
    if (tcp_bind(p, IP_ANY_TYPE, 80) != ERR_OK) { tcp_close(p); return; }
    p = tcp_listen(p);
    tcp_accept(p, hc_accept);
    kprintf("[NET] file page on port 80\n");
}

/* ---- core 2, every round ---- */

/* v1.84 (issue #59): the WLAN is switched on a while after the start. Until
   then its state says "off", and C:WaitNet gave up at once ("the WLAN is off")
   when the Amiga was quicker. 1 = not decided yet: wait. */
static int net_booted;
static uint32_t net_t0;
#define NET_START_MS 9000u
int bm_net_undecided(void)
{
    if (net_booted) return (bm_wlan_state() == BM_WLAN_OFF && bm_wlan_turning_on()) || bm_lan_state() == BM_LAN_STARTING;
    return bm_osd_sd_ok() || !net_t0 || bm_wlan_ms() - net_t0 < NET_START_MS;     /* no card: no WLAN either */
}

void bm_net_lwip_start(void)               /* also from bm_sock.c: a socket before there is a network */
{
    if (lwip_up) return;
    lwip_init();
    bm_wlan_set_rx(wlan_in);
    bm_lan_set_rx(lan_in);
    lwip_up = 1;
}

void bm_net_service(void)
{
    uint32_t t = bm_wlan_ms();
    { extern void bm_anet_poll(void); bm_anet_poll(); }   /* v1.43: the Amiga's frames - from the start,
                                                            so its DHCP is answered at once (no WLAN needed) */
    { extern void bm_sock_poll(void); bm_sock_poll(); }   /* the sockets of its bsdsocket.library */
    if (!net_booted) {
        if (!net_t0) net_t0 = t ? t : 1;
        if (t - net_t0 < NET_START_MS || !bm_osd_sd_ok()) return;           /* after the start's own card work */
        net_booted = 1;
        cfg_load();
        if (cfg_on > 0) {
            kprintf("[NET] WLAN on (amiga/dat/wlan.txt)%s%s\n", cfg_ssid[0] ? ", network " : "", cfg_ssid);
            bm_wlan_request_on(1);
            if (cfg_ssid[0]) bm_wlan_request_join_saved(cfg_ssid, cfg_pw, cfg_pw[0] != 0);
        }
    }
    if (cfg_dirty) { cfg_dirty = 0; cfg_write(); }
    bm_wlan_service();
    bm_lan_service(bm_lan_on);
    if (bm_wlan_state() == BM_WLAN_OFF && bm_lan_state() != BM_LAN_UP && !lwip_up) return;
    bm_net_lwip_start();
    int lr = link_req;
    static int wl_up;
    if (lr >= 0) { link_req = -1; wl_up = lr; }
    static uint32_t lan_ms;
    int to = wl_up ? VIA_WLAN : VIA_NONE, ls = bm_lan_state();
    if (ls == BM_LAN_UP) { lan_ms = t; to = VIA_LAN; }
    else if (ls == BM_LAN_NOCABLE && via == VIA_LAN && t - lan_ms < 3000u) to = VIA_LAN;   /* a short gap: what is running goes on */
    if (to != via) {
        link_apply(0);                                   /* over the old one: the address is given back */
        via = to;
        if (to) link_apply(1);
    }
    static uint32_t tt;
    if (t - tt >= 5) { tt = t; sys_check_timeouts(); }
    bm_netsvc_poll();
}
