/* bm_wlan.h — Pi4000: the Pi's WLAN chip (bm_wlan.c) and the network on it
 * (bm_net.c). SPDX-License-Identifier: MIT
 */
#ifndef BM_WLAN_H
#define BM_WLAN_H

#include <stdint.h>

enum { BM_WLAN_OFF, BM_WLAN_STARTING, BM_WLAN_READY, BM_WLAN_JOINING, BM_WLAN_CONNECTED, BM_WLAN_FAILED };

#define BM_WLAN_MAXNETS 32

typedef struct {
    char ssid[33];
    int  rssi;          /* dBm */
    int  secure;        /* needs a password */
    int  channel;
    unsigned char rsn[64];  /* the access point's RSN element (WPA2), for our own */
    int  rsn_len;
    unsigned char bssid[6]; /* the strongest access point with this name */
    int  aps;           /* how many access points send this name */
} bm_wlan_net_t;

/* the chip (core 2) */
void bm_wlan_service(void);
void bm_wlan_request_on(int on);
void bm_wlan_request_scan(void);
void bm_wlan_request_join(const char *ssid, const char *pw, int secure);
int  bm_wlan_state(void);
int  bm_wlan_scanning(void);
int  bm_wlan_count(void);
const bm_wlan_net_t *bm_wlan_net(int i);
const char *bm_wlan_error(void);
const char *bm_wlan_chip(void);
const char *bm_wlan_ssid(void);
const uint8_t *bm_wlan_mac(void);
uint32_t bm_wlan_ms(void);
void bm_wlan_stats(uint32_t *rx, uint32_t *tx, uint32_t *errs);
int  bm_wlan_tx(const uint8_t *eth, uint32_t len);
void bm_wlan_set_rx(void (*cb)(const uint8_t *, uint32_t));

/* the network (core 2): lwIP, DHCP, the names, the file page */
void bm_net_service(void);
void bm_net_link(int up);
int  bm_net_ip(char *out16);          /* "192.168.1.23", 0 = none yet */
uint32_t bm_net_kb(void);             /* KB moved by the file page */

/* the settings: on/off and the last network (amiga/sys/wlan.txt) */
int  bm_wlan_cfg_on(void);
void bm_wlan_cfg_set_on(int on);
int  bm_wlan_cfg_saved(char *ssid33, char *pw65);
void bm_wlan_cfg_save(const char *ssid, const char *pw);

#endif
