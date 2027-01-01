/* bm_bt.c — Pi4000: Bluetooth game controllers on the Pi's own radio.
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * A small host stack of our own, only as much as a game controller needs:
 *
 *   radio      BCM43438 (Pi 3) / BCM4345 (Pi 3+, Pi 4): its Bluetooth half
 *              talks HCI over UART0 (GPIO 32/33, RTS/CTS on 30/31). Power
 *              via the firmware's GPIO expander (BT_ON = 128). At power-on it
 *              runs from ROM; the patch RAM (amiga/bt/<chip>.hcd) goes in
 *              with Broadcom's vendor commands, then it resets.
 *              Pi 500: the same radio on another UART (pi500_btuart.h),
 *              started another way (pi500_btstart.h).
 *   HCI        commands one at a time, events, ACL with the radio's credits.
 *   pairing    Secure Simple Pairing, "just works": the radio does the
 *              cryptography, we answer its questions and keep the link key
 *              (amiga/bluetooth.txt), so the controller comes back by itself.
 *   L2CAP      basic mode, signalling, two channels per device: HID control
 *              (PSM 0x11) and HID interrupt (PSM 0x13).
 *   HID        input reports of PS4 pads (0x01 / 0x11) and Switch Pro pads
 *              (0x3F / 0x30), with their clones; any other controller is
 *              asked over SDP how its reports are laid out (bm_btpad.h).
 *
 * Runs on core 2 from bm_bt_service(), never blocking for long: a state
 * machine plus the receive FIFO, which RTS/CTS keeps from overflowing.
 */
#include <stdint.h>
#include <string.h>
#include <support.h>
#include "bm_fat.h"
#include "bm_btaudio.h"
extern int bm_sys_dir(void), bm_dat_dir(void);

#define PERI        0xf2000000ul            /* Emu68 mapping of the peripherals */
#define GPIO_BASE   (PERI + 0x200000ul)
#define UART0       (PERI + 0x201000ul)

/* PL011 */
#define U_DR    0x00
#define U_FR    0x18
#define U_IBRD  0x24
#define U_FBRD  0x28
#define U_LCRH  0x2c
#define U_CR    0x30
#define U_IFLS  0x34
#define U_IMSC  0x38
#define U_ICR   0x44
#define FR_BUSY 0x08u
#define FR_RXFE 0x10u
#define FR_TXFF 0x20u
#define FR_TXFE 0x80u

#define BT_ON_GPIO 128u                     /* firmware expander line 0 */
#ifdef AGA_PI5
#define BAUD_FAST  1000000u                 /* 96 MHz / 16 / 6; 921600 would be 7 % off */
#else
#define BAUD_FAST  921600u
#endif

extern int aga_fw_gpio_set(uint32_t gpio, uint32_t state);
extern uint32_t aga_fw_clock(uint32_t id);
extern int aga_fw_gpio_out(uint32_t gpio, uint32_t state);
extern void emu68_serial_off(void);
extern void aga_virtual_joy_set(int port, uint16_t joydat, int fire);
extern void aga_virtual_pad_buttons(int port, uint32_t buttons);
extern void aga_virtual_pad_auto(int port, int held);
extern uint32_t bm_pad_map(uint32_t raw, int first, int *up, int *autof);
extern uint32_t bm_pad_setup(uint32_t key, int kind, int first, uint32_t raw, uint16_t *joy);
extern volatile int bm_pad_port1;

/* ---- registers, time ------------------------------------------------------ */

static inline uint32_t sw32(uint32_t v)
{
#ifdef __AARCH64EB__
    v = __builtin_bswap32(v);
#endif
    return v;
}
#ifndef AGA_PI5                             /* the Pi 500 has its own: pi500_btuart.h */
static inline uint32_t ur(uint32_t off) { return sw32(*(volatile uint32_t *)(UART0 + off)); }
static inline void uw(uint32_t off, uint32_t v) { *(volatile uint32_t *)(UART0 + off) = sw32(v); __asm__ volatile("dsb sy" ::: "memory"); }
static inline uint32_t gr(uint32_t off) { return sw32(*(volatile uint32_t *)(GPIO_BASE + off)); }
static inline void gw(uint32_t off, uint32_t v) { *(volatile uint32_t *)(GPIO_BASE + off) = sw32(v); __asm__ volatile("dsb sy" ::: "memory"); }
#endif

static uint64_t now_ms(void)
{
    uint64_t c, f;
    __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(c));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return f ? c * 1000ull / f : c;
}
static uint64_t now_us(void)
{
    uint64_t c = 0, f = 1000000;
    __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(c));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return c * 1000ull / (f / 1000u);
}
static void spin_us(uint32_t us)
{
    uint64_t c0, c, f;
    __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(c0));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    uint64_t n = f * us / 1000000ull;
    do __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(c)); while (c - c0 < n);
}

/* ---- state, for the menu ---------------------------------------------------- */

enum { ST_IDLE, ST_PWR_OFF, ST_PWR_ON, ST_RESET, ST_VERSION, ST_PREBAUD, ST_MINI, ST_MINI_WAIT, ST_FW,
       ST_FW_WAIT, ST_RESET2, ST_BAUD, ST_CONFIG, ST_READY, ST_FAIL };
static int st = ST_IDLE;
static uint64_t st_t;                 /* when the current state began / its deadline */
static int retries;
static char fail_why[40];
static uint8_t bdaddr[6];
static char chip[16];
#ifndef AGA_PI5
static uint32_t uart_clk;
#endif

volatile int bm_bt_enable = 1;        /* bm-amiga.ini bluetooth= (bm_cfg.c); v1.98: F11 > Bluetooth too, at once */
static uint64_t boot_t;               /* the first round */

#define MAXDEV 6
typedef struct {
    uint8_t  addr[6];
    uint8_t  psrm;
    uint16_t clkoff;
    uint32_t cod;
    char     name[32];
    int8_t   rssi;
    uint8_t  le, atype;               /* v1.85: found over Bluetooth LE; the kind of its address */
    uint8_t  audio_result;            /* BT_AUDIO_* (only for Audio/Video candidates) */
} found_t;
static found_t found[MAXDEV];
static int nfound;
static int scanning;                  /* inquiry running */
/* Audio discovery uses Classic inquiry, not LE/HID discovery.
   Only core 2 changes this mode; the menu requests it through req_scan. */
static int scan_audio;
static uint64_t scan_end;
static int name_busy;                 /* v1.83: a name is being asked for: whose, since when */
static uint8_t name_addr[6];
static uint64_t name_t;
static uint8_t pick_addr[6];          /* the controller picked in the menu, and when: it may call us first */
static uint64_t pick_t;

#define MAXKEY 8
typedef struct { uint8_t addr[6]; uint8_t key[16]; uint8_t type; char name[32];
                 uint8_t le, atype, ediv[2], rnd[8], irk[16], hung; } lkey_t;      /* v1.85: for Bluetooth LE */
static lkey_t keys[MAXKEY];
static int nkeys, keys_loaded, keys_dirty;
/* One audio bond, separate from the eight controller slots. Old Pi4000
   versions ignore the AUDIO-prefixed line; the controller format is unchanged. */
static lkey_t audio_key;
static int audio_key_valid, audio_key_saved;
enum { AP_NONE, AP_CONNECT, AP_AUTH, AP_ENCRYPT, AP_CLOSE, AP_PROBE, AP_LISTEN };
enum { AUDIO_ACL_LISTEN_MS = 3000 };
/* ABM-BT 0.1.0: the saved speaker calls by itself after the Pi was restarted
   under it. Take that call, never place one unasked: who plays on a speaker
   that several devices share is up to the speaker and its owner. */
#ifndef ABM_BT_TAKE_CALLS
#define ABM_BT_TAKE_CALLS 1
#endif
static int audio_off;                 /* switched off in the menu: no calls either, until on again */
static int audio_calls;               /* calls taken that led to nothing yet: three at most */

#include "bm_btpad.h"
/* The Pi 500 takes one controller at a time. Two of them, each with its own
   Amiga port, are on the roadmap: docs/PI500.md, "Ideas for later". */
#ifdef AGA_PI5
#define MAXCONN 1
#else
#define MAXCONN 4
#endif
enum { PAD_UNKNOWN, PAD_DS4, PAD_SWITCH };
typedef struct {
    int      used;
    int      le;                      /* v1.85: over Bluetooth LE, the rest of it in les[] (bm_btle.h) */
    uint16_t handle;
    uint8_t  addr[6];
    int      outgoing;                /* we paged it (pairing from the menu) */
    int      encrypted;
    int      auth_retried;            /* v1.12: an old link key was refused, paired anew once */
    uint8_t  audio, audio_phase, audio_have_key;
    uint64_t audio_t;
    uint8_t  audio_pending_key[16], audio_key_type;
    struct { uint8_t id; uint16_t psm, scid; } early[2];   /* channels it asked for before the link was encrypted */
    uint8_t  early_n;
    uint8_t  audio_crossed;           /* it called while we were paging it: one failure is expected */
    int      acl_out;                 /* ACL packets in the radio, not reported as sent yet */
    uint16_t ctl_l, ctl_r, int_l, int_r;   /* local / remote CIDs */
    uint8_t  ctl_cfg, int_cfg;        /* bit 0: our config answered, bit 1: theirs answered */
    int      pad;
    int      hello;                   /* controller-specific start sent */
    uint32_t reports;
    uint8_t  sw_count;
    uint8_t  ds4_set;                 /* DS4: report rate and lamp sent */
    uint8_t  sw_full;                 /* Switch: times full mode (0x30) asked for */
    uint64_t sw_t;
    /* v1.99: a Switch controller that answers, but sends nothing (sw_watch) */
    uint8_t  sw_live;                 /* a report of its own came since full mode was asked for */
    uint8_t  sw_step, sw_ack, sw_miss, sw_logged;
    uint32_t crc_ok, crc_bad;         /* DS4 0x11: reports whose CRC-32 matched / did not (16 bits were full after 17 minutes) */
    uint32_t want;                    /* buttons (bit 0-12) and directions (bit 16-19) it holds now */
    char     name[32];
    int      name_ask;                /* v1.83: 1 its name is to be asked for */
    /* v1.80: any other controller is asked for its report descriptor (bm_btpad.h) */
    uint16_t sdp_l, sdp_r;
    uint8_t  sdp_cfg, ask;            /* ask: 1 to be asked, 2 asked, 3 known, 4 it does not say */
    uint64_t ask_t;
    struct btpad bp;
    uint64_t in_t;                    /* it came by itself, then; 0: we called it, or its channels are open */
    uint64_t enc_t;                   /* encrypted since */
    uint8_t  took;                    /* it opened no channels, so we do: 1 encryption asked for, 2 channels */
    uint16_t l2_have, l2_need;        /* an L2CAP packet that comes in pieces */
    uint8_t  l2[4 + 700];
} conn_t;
/* one is asked at a time; what was learned stays until the Pi is off */
static struct btp_sdp sdp;
static conn_t *sdp_who;
static struct { uint8_t addr[6]; struct btpad bp; } known[MAXCONN];
static unsigned known_n;
static conn_t conns[MAXCONN];

static int acl_mtu = 300, acl_credits = 4, acl_credits_max;   /* max 0: not known yet */

/* the last thing that happened, for the menu (German / English) */
static char msg_de[40], msg_en[40];
static void say(const char *de, const char *en, int code)
{
    char *o[2] = { msg_de, msg_en };
    const char *s2[2] = { de, en };
    for (int k = 0; k < 2; k++) {
        int i = 0;
        for (const char *p = s2[k]; *p && i < 32; p++) o[k][i++] = *p;
        if (code >= 0) { o[k][i++] = ' '; o[k][i++] = '('; o[k][i++] = "0123456789ABCDEF"[(code >> 4) & 15]; o[k][i++] = "0123456789ABCDEF"[code & 15]; o[k][i++] = ')'; }
        o[k][i] = 0;
    }
}
static uint8_t sig_id = 1;
static uint16_t next_cid = 0x0040;

/* ---- UART ----------------------------------------------------------------- */

static int use_flow = 0;              /* RTS/CTS: the Pi 3 B has no such wires; tried on the second attempt */
static uint32_t rx_total, tx_fail, rx_resync;    /* for the log */

#ifdef AGA_PI5
#include "pi500_btuart.h"
#else
static void uart_baud(uint32_t baud)
{
    uint32_t clk = uart_clk ? uart_clk : 48000000u;
    uint32_t div64 = (uint32_t)(((uint64_t)clk * 4u + baud / 2u) / baud);   /* clk / (16 baud) in 1/64 */
    for (int k = 0; k < 20000 && (ur(U_FR) & FR_BUSY); k++) spin_us(1);   /* never for ever: CTS may hold it */
    uw(U_CR, 0);
    uw(U_IMSC, 0);                                    /* polled: no interrupts */
    uw(U_ICR, 0x7ff);
    uw(U_IBRD, div64 >> 6);
    uw(U_FBRD, div64 & 63u);
    uw(U_LCRH, (3u << 5) | (1u << 4));              /* 8N1, FIFOs */
    uw(U_CR, (1u << 0) | (1u << 8) | (1u << 9) | (1u << 11) | (use_flow ? (1u << 14) | (1u << 15) : 0u));   /* on, TX, RX, RTS; RTS/CTS flow control */
}

static void pins_to_bt(void)
{
    /* GPIO 14/15 back to inputs: Emu68 had UART0 there for its messages */
    uint32_t f1 = gr(0x04);
    f1 &= ~((7u << 12) | (7u << 15));
    gw(0x04, f1);
    /* GPIO 30-33 ALT3: CTS0, RTS0, TXD0, RXD0 */
    uint32_t f3 = gr(0x0c);
    f3 &= ~0xfffu;
    f3 |= (7u << 0) | (7u << 3) | (7u << 6) | (7u << 9);
    gw(0x0c, f3);
#ifdef AGA_PI3
    /* pull-ups on CTS (30) and RXD (33), none on RTS (31) and TXD (32):
       GPPUD, wait, the pins' clock bits (bank 0: 0-31, bank 1: 32-53), release */
    gw(0x94, 2); spin_us(5);
    gw(0x98, 1u << 30); gw(0x9c, 1u << 1); spin_us(5);
    gw(0x94, 0); gw(0x98, 0); gw(0x9c, 0);
    gw(0x94, 0); spin_us(5);
    gw(0x98, 1u << 31); gw(0x9c, 1u << 0); spin_us(5);
    gw(0x94, 0); gw(0x98, 0); gw(0x9c, 0);
#else
    /* BCM2711: two bits per pin, 01 = pull-up. Pins 16-31 in 0xe8, 32-47 in 0xec */
    uint32_t p1 = gr(0xe8), p2 = gr(0xec);
    p1 &= ~((3u << 28) | (3u << 30)); p1 |= (1u << 28);              /* 30 up, 31 none */
    p2 &= ~((3u << 0) | (3u << 2));   p2 |= (1u << 2);               /* 32 none, 33 up */
    gw(0xe8, p1); gw(0xec, p2);
#endif
}
#endif  /* AGA_PI5 */

#ifndef AGA_PI5
/* ABM-BT 0.0.8: once the radio runs, packets go into this ring and the FIFO is
   filled from it by whoever comes by (core 3 every ~20 us, core 2). A media
   packet takes 2.8 ms on the wire, 172 times a second: waiting for that would
   take half of core 2, which also feeds HDMI. Whole packets only, so the
   H4 framing never breaks. */
#define TXRING 4096u
static uint8_t txr[TXRING];
static volatile uint32_t txr_w, txr_r;
static volatile char tx_lock;
static void tx_drain(void)
{
    if (txr_r == __atomic_load_n(&txr_w, __ATOMIC_ACQUIRE)) return;
    if (__atomic_test_and_set(&tx_lock, __ATOMIC_ACQUIRE)) return;
    uint32_t r = txr_r, w = __atomic_load_n(&txr_w, __ATOMIC_ACQUIRE), fr = ur(U_FR);
    int k = (fr & FR_TXFE) ? 16 : (fr & FR_TXFF) ? 0 : 1;      /* empty: 16 bytes fit on every Pi */
    for (; k && r != w; k--) *(volatile uint32_t *)(UART0 + U_DR) = sw32(txr[r++ & (TXRING - 1)]);
    __asm__ volatile("dsb sy" ::: "memory");                  /* there before the next one reads the flags */
    __atomic_store_n(&txr_r, r, __ATOMIC_RELEASE);
    __atomic_clear(&tx_lock, __ATOMIC_RELEASE);
}
static int tx_queue(const uint8_t *b, int n)
{
    uint64_t end = now_ms() + 20;
    while (TXRING - (txr_w - txr_r) < (uint32_t)n) {
        tx_drain();
        if (now_ms() > end) { tx_fail++; return -1; }
    }
    uint32_t w = txr_w;
    for (int i = 0; i < n; i++) txr[w++ & (TXRING - 1)] = b[i];
    __atomic_store_n(&txr_w, w, __ATOMIC_RELEASE);
    tx_drain();
    return 0;
}
#endif

static int tx(const uint8_t *b, int n)
{
#ifndef AGA_PI5
    if (st == ST_READY) return tx_queue(b, n);
#endif
    for (int i = 0; i < n; i++) {
        uint64_t end = now_ms() + 20;               /* per byte: a 255-byte record takes 22 ms at 115200 */
        while (ur(U_FR) & FR_TXFF) if (now_ms() > end) { tx_fail++; return -1; }
        uw(U_DR, b[i]);
    }
    return 0;
}

/* ---- receive: H4 framing ---------------------------------------------------- */

static uint8_t rx[1100];
static int rxn, rxneed;

static void on_event(const uint8_t *e, int n);
static void on_acl(const uint8_t *a, int n);

static conn_t *conn_by_handle(uint16_t h);

/* After a lost byte the stream is out of step: a header that cannot be
   right (an event code that does not exist, an ACL handle no connection
   has) costs one byte and parsing goes on from the next. */
static int hdr_ok(void)
{
    if (rx[0] == 0x04) {
        uint8_t code = rx[1];
        return (code >= 0x01 && code <= 0x3f) || code == 0xff;
    }
    uint16_t h = (uint16_t)((rx[1] | rx[2] << 8) & 0x0fff);
    int len = rx[3] | rx[4] << 8;
    return conn_by_handle(h) != NULL && len <= 1021;
}

static void rx_byte(uint8_t c)
{
    uint8_t redo[8];
    int nredo = 0;
    for (;;) {
        if (!rxn) {
            if (c == 0x04 || c == 0x02) { rx[0] = c; rxn = 1; rxneed = c == 0x04 ? 3 : 5; }
        } else if (rxn >= (int)sizeof rx) {
            rxn = 0;
        } else {
            rx[rxn++] = c;
            if (rxn == rxneed && rxneed <= 5 && (rxneed == 3) == (rx[0] == 0x04)) {
                if (!hdr_ok()) {                          /* drop the type byte, look again */
                    rx_resync++;
                    nredo = rxn - 1;
                    for (int i = 0; i < nredo; i++) redo[i] = rx[1 + i];
                    rxn = 0;
                    goto next;
                }
                rxneed = rx[0] == 0x04 ? 3 + rx[2] : 5 + (rx[3] | rx[4] << 8);
                if (rxneed > (int)sizeof rx) { rxn = 0; goto next; }
            }
            if (rxn == rxneed) {
                if (rx[0] == 0x04) on_event(rx + 1, rxn - 1);
                else on_acl(rx + 1, rxn - 1);
                rxn = 0;
            }
        }
    next:
        if (!nredo) return;
        c = redo[0];
        for (int i = 1; i < nredo; i++) redo[i - 1] = redo[i];
        nredo--;
    }
}

/* The Pi 3 B's radio has no RTS/CTS wires, so nothing stops it while the
   16-byte receive FIFO is full: at 921600 baud that is 170 us. Core 3's
   chipset loop empties it every ~20 us into this ring (bm_bt_rx_drain),
   core 2 too when it comes by; core 2 parses. */
#define RING 32768u
static uint8_t ring[RING];
static volatile uint32_t ring_w, ring_r;
static volatile int drain_on;
static volatile char drain_lock;
static volatile uint32_t rx_overrun, rx_ringfull;

void bm_bt_rx_drain(void)
{
    if (!drain_on) return;
#ifndef AGA_PI5
    tx_drain();
#endif
    if (__atomic_test_and_set(&drain_lock, __ATOMIC_ACQUIRE)) return;
    uint32_t w = ring_w;
    for (int k = 0; k < 64 && !(ur(U_FR) & FR_RXFE); k++) {
        uint32_t d = ur(U_DR);
        if (d & 0x800u) rx_overrun++;               /* OE: bytes were lost */
        if (w - ring_r < RING) ring[w++ & (RING - 1)] = (uint8_t)d;
        else rx_ringfull++;
    }
    __atomic_store_n(&ring_w, w, __ATOMIC_RELEASE);
    __atomic_clear(&drain_lock, __ATOMIC_RELEASE);
}

static void rx_flush(void)
{
    bm_bt_rx_drain();
    for (int k = 0; k < 64 && !(ur(U_FR) & FR_RXFE); k++) (void)ur(U_DR);
    ring_r = __atomic_load_n(&ring_w, __ATOMIC_ACQUIRE);
    rxn = 0;
}

static void rx_poll(void)
{
    bm_bt_rx_drain();
    uint32_t w = __atomic_load_n(&ring_w, __ATOMIC_ACQUIRE), r = ring_r;
    for (int k = 0; k < 2048 && r != w; k++) { rx_byte(ring[r & (RING - 1)]); r++; rx_total++; }
    ring_r = r;
}

/* ---- HCI commands: one in flight -------------------------------------------- */

static uint16_t cmd_wait;             /* opcode we wait for, 0 = free */
static uint64_t cmd_t;
static uint8_t  cmd_status;           /* status of the last completion */
static uint8_t  cmd_ret[64];          /* its return parameters */
static int      cmd_retn;
static int      cmd_done;

typedef struct { uint16_t op; uint8_t n; uint8_t p[40]; } qcmd_t;
static qcmd_t q[24];
static int qh, qt;

static int cmd_send_now(uint16_t op, const uint8_t *p, int n)
{
    uint8_t b[4 + 255];
    b[0] = 0x01; b[1] = (uint8_t)op; b[2] = (uint8_t)(op >> 8); b[3] = (uint8_t)n;
    if (n) memcpy(b + 4, p, (size_t)n);
    cmd_wait = op; cmd_t = now_ms(); cmd_done = 0;
    return tx(b, 4 + n);
}

static void cmd(uint16_t op, const uint8_t *p, int n)
{
    if (((qt + 1) % 24) == qh) return;
    q[qt].op = op; q[qt].n = (uint8_t)n;
    if (n) memcpy(q[qt].p, p, (size_t)n);
    qt = (qt + 1) % 24;
}
static void cmd0(uint16_t op) { cmd(op, NULL, 0); }

static void cmd_pump(void)
{
    if (cmd_wait) {
        if (now_ms() - cmd_t > 2000) { kprintf("[BT] command %04x: no answer\n", cmd_wait); cmd_wait = 0; }
        return;
    }
    if (qh == qt) return;
    qcmd_t *c = &q[qh];
    qh = (qh + 1) % 24;
    cmd_send_now(c->op, c->p, c->n);
}

/* ---- link keys: amiga/bluetooth.txt ------------------------------------------ */

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static const char hexd[] = "0123456789ABCDEF";

static void addr_text(char *o, const uint8_t *a)       /* a[] is little-endian, as on the wire */
{
    for (int i = 5; i >= 0; i--) { *o++ = hexd[a[i] >> 4]; *o++ = hexd[a[i] & 15]; if (i) *o++ = ':'; }
    *o = 0;
}

static void keys_load(void)
{
    keys_loaded = 1;
    audio_key_valid = audio_key_saved = 0;
    memset(&audio_key, 0, sizeof audio_key);
    bm_file_t f;
    static char t[2048];
    if (bm_fat_find("amiga/dat/bluetooth.txt", &f) || f.is_dir || f.size >= sizeof t) return;
    int n = bm_fat_read(&f, t, (uint32_t)f.size);
    if (n <= 0) return;
    t[n] = 0;
    char *p = t;
    while (*p) {
        char *l = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = 0;
        /* AA:BB:CC:DD:EE:FF <32 hex key> <type> <name>
           Audio bonds use the same Classic fields with a distinct prefix. */
        int audio = !strncmp(l, "AUDIO ", 6);
        if (audio) l += 6;
        if (strlen(l) < 52 || (!audio && nkeys >= MAXKEY)) continue;
        lkey_t tmp = { 0 }, *k = &tmp;
        int ok = 1;
        for (int i = 0; i < 6 && ok; i++) {
            int h = hexv(l[i * 3]), g = hexv(l[i * 3 + 1]);
            if (h < 0 || g < 0) ok = 0; else k->addr[5 - i] = (uint8_t)(h << 4 | g);
        }
        if (!ok || l[17] != ' ') continue;
        char *s = l + 18;
        for (int i = 0; i < 16 && ok; i++) {
            int h = hexv(s[i * 2]), g = hexv(s[i * 2 + 1]);
            if (h < 0 || g < 0) ok = 0; else k->key[i] = (uint8_t)(h << 4 | g);
        }
        if (!ok || s[32] != ' ') continue;
        int type = hexv(s[33]);
        if (audio && (type < 0 || type > 8 || s[34] != ' ')) continue;
        k->type = (uint8_t)type;
        char *nm = s + 34;
        while (*nm == ' ') nm++;
        if (k->type == 14 || k->type == 15) {          /* v1.85, LE: E or F, then <4 hex> <16 hex> <32 hex> <name> */
            uint8_t *o[3] = { k->ediv, k->rnd, k->irk }; static const int w[3] = { 2, 8, 16 };
            for (int v = 0; v < 3 && ok; v++) {
                for (int i = 0; i < w[v] && ok; i++) {
                    int h = hexv(nm[0]), g = h < 0 ? -1 : hexv(nm[1]);
                    if (g < 0) ok = 0; else { o[v][i] = (uint8_t)(h << 4 | g); nm += 2; }
                }
                if (ok && *nm++ != ' ') ok = 0;
            }
            if (!ok) continue;
            k->le = 1; k->atype = k->type & 1;
        } else k->le = 0;
        int j = 0;
        while (nm[j] && nm[j] != '\r' && j < 31) { k->name[j] = nm[j]; j++; }
        k->name[j] = 0;
        if (audio) {
            audio_key = tmp; audio_key_valid = audio_key_saved = 1;
        } else keys[nkeys++] = tmp;
    }
    kprintf("[BT] %d paired controller(s), %d audio bond(s) in amiga/bluetooth.txt\n", nkeys, audio_key_valid);
}

static void keys_save(void)
{
    static char t[2048];
    int n = 0;
    const char *hd = "# Pi4000 Bluetooth: paired devices (address key type name)\r\n";
    while (*hd) t[n++] = *hd++;
    for (int i = audio_key_valid ? -1 : 0; i < nkeys; i++) {
        lkey_t *k = i < 0 ? &audio_key : &keys[i];
        if (i < 0) { memcpy(t + n, "AUDIO ", 6); n += 6; }
        addr_text(t + n, k->addr); n += 17;
        t[n++] = ' ';
        for (int j = 0; j < 16; j++) { t[n++] = hexd[k->key[j] >> 4]; t[n++] = hexd[k->key[j] & 15]; }
        t[n++] = ' ';
        t[n++] = hexd[k->type & 15];
        t[n++] = ' ';
        if (k->le) {
            const uint8_t *o[3] = { k->ediv, k->rnd, k->irk }; static const int w[3] = { 2, 8, 16 };
            for (int v = 0; v < 3; v++) { for (int j = 0; j < w[v]; j++) { t[n++] = hexd[o[v][j] >> 4]; t[n++] = hexd[o[v][j] & 15]; } t[n++] = ' '; }
        }
        for (int j = 0; k->name[j]; j++) t[n++] = k->name[j];
        t[n++] = '\r'; t[n++] = '\n';
    }
    bm_file_t f;
    if (bm_fat_find("amiga/dat/bluetooth.txt", &f) && (bm_dat_dir(), bm_fat_create("amiga/dat", "bluetooth.txt", 0, &f))) {
        audio_key_saved = 0;
        kprintf("[BT] amiga/bluetooth.txt: cannot create\n");
        return;
    }
    if (bm_fat_rewrite(&f, t, (uint32_t)n)) {
        audio_key_saved = 0;
        kprintf("[BT] amiga/bluetooth.txt: cannot write\n");
    } else audio_key_saved = audio_key_valid;
}

static lkey_t *key_find(const uint8_t *a)
{
    if (audio_key_valid && !memcmp(audio_key.addr, a, 6)) return &audio_key;
    for (int i = 0; i < nkeys; i++) if (!keys[i].le && !memcmp(keys[i].addr, a, 6)) return &keys[i];
    return NULL;
}

/* ---- connections, ACL, L2CAP ------------------------------------------------ */

static conn_t *conn_by_handle(uint16_t h)
{
    for (int i = 0; i < MAXCONN; i++) if (conns[i].used && conns[i].handle == h) return &conns[i];
    return NULL;
}
static conn_t *conn_by_addr(const uint8_t *a)
{
    for (int i = 0; i < MAXCONN; i++) if (conns[i].used && !memcmp(conns[i].addr, a, 6)) return &conns[i];
    return NULL;
}
/* v1.83 (issue #56): a name is known if it is one - "?" stood for "did not say" */
static int name_ok(const char *n) { return n[0] && !(n[0] == '?' && !n[1]); }

static conn_t *conn_new(const uint8_t *a)
{
    conn_t *c = conn_by_addr(a);
    if (c) return c;
    for (int i = 0; i < MAXCONN; i++) if (!conns[i].used) {
        memset(&conns[i], 0, sizeof conns[i]);
        conns[i].used = 1;
        memcpy(conns[i].addr, a, 6);
        conns[i].handle = 0xffff;
        lkey_t *k = key_find(a);
        if (k) memcpy(conns[i].name, k->name, sizeof conns[i].name);
        for (int j = 0; j < nfound; j++) if (!memcmp(found[j].addr, a, 6) && name_ok(found[j].name))
            memcpy(conns[i].name, found[j].name, sizeof conns[i].name);
        return &conns[i];
    }
    return NULL;
}

#ifdef AGA_PI5
/* its one place is taken: the menu says so for 5 seconds */
static uint64_t full_t;
static int full(void) { return conns[0].used && conns[0].handle != 0xffff; }
static void say_full(const char *who)
{
    kprintf("[BT] %s refused: only one controller at once\n", who);
    full_t = now_ms() + 5000;
}
#endif

static int acl_send(conn_t *c, uint16_t cid, const uint8_t *p, int n)
{
    if (!c || c->handle == 0xffff || n + 4 > acl_mtu) return -1;
    if (acl_credits <= 0) { kprintf("[BT] no ACL credits, packet dropped\n"); return -1; }
    uint8_t b[5 + 4 + 300];
    int len = n + 4;
    b[0] = 0x02;
    b[1] = (uint8_t)c->handle; b[2] = (uint8_t)((c->handle >> 8) & 0x0f) | 0x20;   /* PB = first, flushable */
    b[3] = (uint8_t)len; b[4] = (uint8_t)(len >> 8);
    b[5] = (uint8_t)n; b[6] = (uint8_t)(n >> 8);
    b[7] = (uint8_t)cid; b[8] = (uint8_t)(cid >> 8);
    memcpy(b + 9, p, (size_t)n);
    if (tx(b, 9 + n) != 0) return -1;
    acl_credits--;
    c->acl_out++;
    return 0;
}

static void sig_send(conn_t *c, uint8_t code, uint8_t id, const uint8_t *d, int n)
{
    uint8_t b[64];
    b[0] = code; b[1] = id; b[2] = (uint8_t)n; b[3] = 0;
    memcpy(b + 4, d, (size_t)n);
    acl_send(c, 0x0001, b, 4 + n);
}

static void l2_connect(conn_t *c, uint16_t psm)
{
    uint16_t lc = next_cid++;
    if (psm == 0x11) c->ctl_l = lc; else if (psm == 0x01) c->sdp_l = lc; else c->int_l = lc;
    uint8_t d[4] = { (uint8_t)psm, (uint8_t)(psm >> 8), (uint8_t)lc, (uint8_t)(lc >> 8) };
    sig_send(c, 0x02, sig_id++, d, 4);
    kprintf("[BT] L2CAP: opening PSM %02x\n", psm);
}

static void l2_config(conn_t *c, uint16_t rcid)
{
    uint8_t d[8] = { (uint8_t)rcid, (uint8_t)(rcid >> 8), 0, 0, 0x01, 0x02, (uint8_t)(672 & 0xff), (uint8_t)(672 >> 8) };
    sig_send(c, 0x04, sig_id++, d, 8);
}

static void hid_out(conn_t *c, const uint8_t *p, int n)    /* on the interrupt channel */
{
    if (c->int_r && c->int_cfg == 3) acl_send(c, c->int_r, p, n);
}

static void pad_hello(conn_t *c);

/* a PS4's or a Switch controller is read as ever; any other is asked */
static int bt_unknown(const conn_t *c)
{
    if (!c->name[0] || strstr(c->name, "Pro Controller") || strstr(c->name, "Joy-Con")) return 0;
    return !strstr(c->name, "Wireless Controller") || strstr(c->name, "Xbox") != NULL;
}
static void sdp_send(conn_t *c)
{
    uint8_t q[40];
    int n = btp_ask(&sdp, q);
    acl_send(c, c->sdp_r, q, n);
}
static void sdp_end(conn_t *c, int res)
{
    c->ask = (uint8_t)res;
    if (c->sdp_l && c->sdp_r) {
        uint8_t d[4] = { (uint8_t)c->sdp_r, (uint8_t)(c->sdp_r >> 8), (uint8_t)c->sdp_l, (uint8_t)(c->sdp_l >> 8) };
        sig_send(c, 0x06, sig_id++, d, 4);
    }
    c->sdp_l = c->sdp_r = 0; c->sdp_cfg = 0;
    if (sdp_who == c) sdp_who = NULL;
    if (res == 4) for (unsigned i = 0; i < known_n; i++) if (!memcmp(known[i].addr, c->addr, 6)) {      /* no answer now, but it had one before */
        c->bp = known[i].bp; c->ask = 3; return;
    }
    if (res == 4) kprintf("[BT] %s: does not say how its reports are laid out - read as a PS4 controller's\n", c->name);
}
static void sdp_data(conn_t *c, const uint8_t *p, int n)
{
    if (c != sdp_who || c->ask != 2) return;
    int r = btp_answer(&sdp, p, (unsigned)n);
    if (r == 0) { sdp_send(c); return; }
    unsigned l = 0;
    const uint8_t *d = r > 0 ? btp_desc(&sdp, &l) : NULL;
    if (d) for (unsigned i = 0; i < l; i += 32) {              /* for the log: what it said */
        char t[72]; int k = 0;
        for (unsigned j = i; j < l && j < i + 32; j++) { t[k++] = "0123456789abcdef"[d[j] >> 4]; t[k++] = "0123456789abcdef"[d[j] & 15]; }
        t[k] = 0;
        kprintf("[BT] descriptor %s\n", t);
    }
    int nin = (c->name[0] == '8' && (c->name[1] | 32) == 'b');    /* 8BitDo, 8Bitdo */
    if (!d || !btp_parse(&c->bp, d, l, nin)) { c->bp.ok = 0; sdp_end(c, 4); return; }
    kprintf("[BT] %s: %d buttons, %s\n", c->name, c->bp.nb, c->bp.ok == 2 ? "laid out as a PS4 controller's" : "read as it says");
    unsigned k = 0;
    while (k < known_n && memcmp(known[k].addr, c->addr, 6)) k++;
    if (k == MAXCONN) k = 0;
    if (k == known_n) known_n++;
    memcpy(known[k].addr, c->addr, 6); known[k].bp = c->bp;
    sdp_end(c, 3);
}
/* from the loop: ask, and do not wait for ever */
static void sdp_service(void)
{
    uint64_t t = now_ms();
    if (sdp_who && !sdp_who->used) sdp_who = NULL;
    if (sdp_who) { if (t - sdp_who->ask_t > 3000) sdp_end(sdp_who, 4); return; }
    for (int i = 0; i < MAXCONN; i++) {
        conn_t *c = &conns[i];
        if (!c->used || c->ask != 1 || t - c->ask_t < 100) continue;
        memset(&sdp, 0, sizeof sdp);
        sdp_who = c; c->ask = 2; c->ask_t = t; c->sdp_cfg = 0; c->sdp_r = 0;
        l2_connect(c, 0x01);
        return;
    }
}

static void chan_ready(conn_t *c)
{
    if (c->audio) return;
    if (c->sdp_l && c->sdp_cfg == 3 && c->ask == 2 && !sdp.tid) sdp_send(c);
    if (c->outgoing && c->ctl_cfg == 3 && !c->int_l) l2_connect(c, 0x13);
    if (c->ctl_cfg == 3 && c->int_cfg == 3 && !c->hello) {
        c->hello = 1;
        kprintf("[BT] %s: HID channels open\n", c->name[0] ? c->name : "controller");
        say("Controller bereit", "controller ready", -1);
        pad_hello(c);
        if (bt_unknown(c)) {
            c->ask = 1; c->ask_t = now_ms();          /* every time: the same controller can be switched to another mode */
        }
    }
}

static void on_signal(conn_t *c, const uint8_t *s, int n)
{
    while (n >= 4) {
        uint8_t code = s[0], id = s[1];
        int len = s[2] | s[3] << 8;
        const uint8_t *d = s + 4;
        if (len + 4 > n) return;
        switch (code) {
        case 0x02: {                                 /* connection request */
            if (len != 4) break;
            uint16_t psm = (uint16_t)(d[0] | d[1] << 8), scid = (uint16_t)(d[2] | d[3] << 8);
            uint16_t lc = next_cid++;
            uint16_t res = 0;
            if (!c->audio && psm == 0x11) { c->ctl_l = lc; c->ctl_r = scid; c->ctl_cfg = 0; }
            else if (!c->audio && psm == 0x13) { c->int_l = lc; c->int_r = scid; c->int_cfg = 0; }
            else res = 2;                            /* PSM not supported */
            uint8_t r[8] = { (uint8_t)lc, (uint8_t)(lc >> 8), (uint8_t)scid, (uint8_t)(scid >> 8),
                             (uint8_t)res, 0, 0, 0 };
            if (res) r[0] = r[1] = 0;
            sig_send(c, 0x03, id, r, 8);
            if (!res) l2_config(c, scid);
            kprintf("[BT] L2CAP: device opens PSM %02x%s\n", psm, res ? " - refused" : "");
            break;
        }
        case 0x03: {                                 /* connection response */
            uint16_t dcid = (uint16_t)(d[0] | d[1] << 8), scid = (uint16_t)(d[2] | d[3] << 8);
            uint16_t res = (uint16_t)(d[4] | d[5] << 8);
            if (res == 1) break;                     /* pending */
            if (res && scid == c->sdp_l && scid) { c->sdp_l = 0; sdp_end(c, 4); break; }
            if (res) { kprintf("[BT] L2CAP: refused (%d)\n", res); say("Kanal abgelehnt", "channel refused", res); break; }
            if (scid == c->ctl_l) { c->ctl_r = dcid; l2_config(c, dcid); }
            else if (scid == c->int_l) { c->int_r = dcid; l2_config(c, dcid); }
            else if (scid && scid == c->sdp_l) { c->sdp_r = dcid; l2_config(c, dcid); }
            break;
        }
        case 0x04: {                                 /* configuration request: take theirs */
            uint16_t dcid = (uint16_t)(d[0] | d[1] << 8);
            uint16_t rc = dcid == c->ctl_l ? c->ctl_r : dcid == c->int_l ? c->int_r : dcid == c->sdp_l ? c->sdp_r : 0;
            uint8_t r[6] = { (uint8_t)rc, (uint8_t)(rc >> 8), 0, 0, 0, 0 };
            sig_send(c, 0x05, id, r, 6);
            if (dcid == c->ctl_l) c->ctl_cfg |= 2;
            else if (dcid == c->int_l) c->int_cfg |= 2;
            else if (dcid && dcid == c->sdp_l) c->sdp_cfg |= 2;
            chan_ready(c);
            break;
        }
        case 0x05: {                                 /* configuration response */
            uint16_t scid = (uint16_t)(d[0] | d[1] << 8);
            if (scid == c->ctl_l) c->ctl_cfg |= 1;
            else if (scid == c->int_l) c->int_cfg |= 1;
            else if (scid && scid == c->sdp_l) c->sdp_cfg |= 1;
            chan_ready(c);
            break;
        }
        case 0x06: {                                 /* disconnection request */
            uint8_t r[4] = { d[0], d[1], d[2], d[3] };
            sig_send(c, 0x07, id, r, 4);
            uint16_t dcid = (uint16_t)(d[0] | d[1] << 8);
            if (dcid == c->ctl_l) { c->ctl_l = c->ctl_r = 0; c->ctl_cfg = 0; }
            if (dcid == c->int_l) { c->int_l = c->int_r = 0; c->int_cfg = 0; }
            if (dcid && dcid == c->sdp_l) { c->sdp_l = c->sdp_r = 0; sdp_end(c, c->ask == 2 ? 4 : c->ask); }
            break;
        }
        case 0x0a: {                                 /* information request: nothing extra */
            uint8_t r[4] = { d[0], d[1], 1, 0 };
            sig_send(c, 0x0b, id, r, 4);
            break;
        }
        case 0x07: case 0x0b: case 0x01: break;
        default: {
            uint8_t r[2] = { 0, 0 };                 /* command not understood */
            sig_send(c, 0x01, id, r, 2);
        }
        }
        s += 4 + len; n -= 4 + len;
    }
}

/* ---- the controllers ---------------------------------------------------------- */

/* Every controller's state is kept apart and the Amiga port gets them all
   together (two pads connected no longer overwrite each other).

   Core 2 reads what came in over the radio in bursts: when it was busy for
   a while (the card, the menu), a press and its release can be read in the
   same round, microseconds apart - the Amiga, which looks once a picture,
   never saw the press. So a press is held for at least HOLD_MS on the Amiga
   side, whatever comes after it; the release follows from bm_bt_service. */
#define D_L (1u << 16)
#define D_R (1u << 17)
#define D_U (1u << 18)
#define D_D (1u << 19)
#define HOLD_MS 60u
static conn_t *pad_cur;                           /* the controller being read */
static uint32_t pad_shown;                        /* what the Amiga sees */
static uint32_t pad_on_t[20];                     /* when each bit came on */
static uint32_t bt_rep_n, bt_chg_n;               /* for the log, per second */
extern void bm_log_ev(int type, int code, int aux, uint32_t val);

static void pad_out(void)
{
    uint32_t want = 0;
    for (int i = 0; i < MAXCONN; i++) if (conns[i].used) want |= conns[i].want;
    uint32_t t = (uint32_t)now_ms(), sh = pad_shown;
    uint32_t on = want & ~sh;
    /* a new direction ends a held opposite one at once */
    if (on & D_L) sh &= ~(D_R & ~want);
    if (on & D_R) sh &= ~(D_L & ~want);
    if (on & D_U) sh &= ~(D_D & ~want);
    if (on & D_D) sh &= ~(D_U & ~want);
    for (int b = 0; b < 20; b++) {
        uint32_t m = 1u << b;
        if (on & m) { sh |= m; pad_on_t[b] = t; }
        else if ((sh & m) && !(want & m) && t - pad_on_t[b] >= HOLD_MS) sh &= ~m;
    }
    if (sh == pad_shown) return;
    pad_shown = sh;
    bt_chg_n++;
    bm_log_ev(10, 0, (int)(sh >> 16), sh & 0xffffu);

    uint32_t raw = sh & 0x1fffu;
    int left = !!(sh & D_L), right = !!(sh & D_R), up = !!(sh & D_U), down = !!(sh & D_D);
    int jump = 0, autof = 0;
    {   /* v1.70: F11 -> Controller setup, by the controller's name */
        uint32_t id = 2166136261u;
        for (const char *n = pad_cur ? pad_cur->name : ""; *n; n++) id = (id ^ (uint8_t)*n) * 16777619u;
        uint16_t j = (uint16_t)((left ? 0x0200u : 0u) | ((left ^ up) ? 0x0100u : 0u) |
                                (right ? 0x0002u : 0u) | ((right ^ down) ? 0x0001u : 0u));
        raw = bm_pad_setup(id | 1u, 2, 1, raw, &j);          /* 2: BM_PADKIND_NAMED */
        left = !!(j & 0x0200u); right = !!(j & 0x0002u);
        up = left ^ !!(j & 0x0100u); down = right ^ !!(j & 0x0001u);
    }
    uint32_t l = bm_pad_map(raw, 1, &jump, &autof);
    if (jump) up = 1, down = 0;
    int p2 = bm_pad_port1 ? 0 : 1;               /* like the first USB pad */
    uint16_t joy = (uint16_t)((left ? 0x0200u : 0u) | ((left ^ up) ? 0x0100u : 0u) |
                              (right ? 0x0002u : 0u) | ((right ^ down) ? 0x0001u : 0u));
    {   /* v1.57: a port with a GPIO joystick on it is the stick's (PR #33) -
           autofire and the menu-button path too: they could clear its
           JOY1DAT and fire while the menu is open */
        extern volatile int bm_gpio_joy_mode;
        int g = __atomic_load_n(&bm_gpio_joy_mode, __ATOMIC_ACQUIRE);
        if (g && (p2 == 1 || g == 2)) return;
    }
    aga_virtual_joy_set(p2, joy, (l & 1u) != 0u);
    aga_virtual_pad_auto(p2, autof);
    aga_virtual_pad_buttons(p2, l);
}

static void pad_publish(uint32_t raw, int left, int right, int up, int down)
{
    bt_rep_n++;
    if (!pad_cur) return;
    pad_cur->want = (raw & 0x1fffu) | (left ? D_L : 0u) | (right ? D_R : 0u) | (up ? D_U : 0u) | (down ? D_D : 0u);
    pad_out();
}

/* the log's per-second line: reports, changes, bytes lost */
void bm_bt_logcounts(uint32_t out[4])
{
    out[0] = bt_rep_n; out[1] = bt_chg_n; out[2] = rx_overrun; out[3] = rx_ringfull;
    bt_rep_n = 0; bt_chg_n = 0;
}

static void hat_dirs(int hat, int *l, int *r, int *u, int *d)
{
    /* 0 up, 1 up-right ... 7 up-left, else none */
    static const uint8_t m[8] = { 0x1, 0x9, 0x8, 0xa, 0x2, 0x6, 0x4, 0x5 };   /* bit0 up, 1 down, 2 left, 3 right */
    if (hat < 0 || hat > 7) return;
    if (m[hat] & 1) *u = 1;
    if (m[hat] & 2) *d = 1;
    if (m[hat] & 4) *l = 1;
    if (m[hat] & 8) *r = 1;
}

/* raw button numbers (bit n-1), the same for every pad:
   1 south (Cross / B), 2 east (Circle / A), 3 west (Square / Y), 4 north
   (Triangle / X), 5 L1, 6 R1, 7 L2, 8 R2, 9 Share / -, 10 Options / +,
   11 L3, 12 R3, 13 PS / Home */
static void pad_ds4(conn_t *c, const uint8_t *r, int n)
{
    if (n < 7) return;
    int lx = r[0], ly = r[1];
    uint8_t b0 = r[4], b1 = r[5], b2 = r[6];
    int L = 0, R = 0, U = 0, D = 0;
    hat_dirs(b0 & 15, &L, &R, &U, &D);
    if (lx < 64) L = 1;
    if (lx > 192) R = 1;
    if (ly < 64) U = 1;
    if (ly > 192) D = 1;
    uint32_t raw = 0;
    if (b0 & 0x20) raw |= 1u << 0;               /* cross */
    if (b0 & 0x40) raw |= 1u << 1;               /* circle */
    if (b0 & 0x10) raw |= 1u << 2;               /* square */
    if (b0 & 0x80) raw |= 1u << 3;               /* triangle */
    for (int i = 0; i < 8; i++) if (b1 & (1u << i)) raw |= 1u << (4 + i);   /* L1 R1 L2 R2 share options L3 R3 */
    if (b2 & 1) raw |= 1u << 12;                 /* PS */
    (void)c;
    pad_publish(raw, L, R, U, D);
}

static void pad_switch_simple(const uint8_t *r, int n)   /* report 0x3F */
{
    if (n < 11) return;
    uint8_t b0 = r[0], b1 = r[1];
    int L = 0, R = 0, U = 0, D = 0;
    hat_dirs(r[2] & 15, &L, &R, &U, &D);
    int lx = r[3] | r[4] << 8, ly = r[5] | r[6] << 8;
    if (lx < 0x4000) L = 1;
    if (lx > 0xc000) R = 1;
    if (ly < 0x4000) U = 1;
    if (ly > 0xc000) D = 1;
    uint32_t raw = 0;
    if (b0 & 0x01) raw |= 1u << 0;               /* B (south) */
    if (b0 & 0x02) raw |= 1u << 1;               /* A (east) */
    if (b0 & 0x04) raw |= 1u << 2;               /* Y (west) */
    if (b0 & 0x08) raw |= 1u << 3;               /* X (north) */
    if (b0 & 0x10) raw |= 1u << 4;               /* L */
    if (b0 & 0x20) raw |= 1u << 5;               /* R */
    if (b0 & 0x40) raw |= 1u << 6;               /* ZL */
    if (b0 & 0x80) raw |= 1u << 7;               /* ZR */
    if (b1 & 0x01) raw |= 1u << 8;               /* - */
    if (b1 & 0x02) raw |= 1u << 9;               /* + */
    if (b1 & 0x04) raw |= 1u << 10;              /* L stick */
    if (b1 & 0x08) raw |= 1u << 11;              /* R stick */
    if (b1 & 0x10) raw |= 1u << 12;              /* Home */
    pad_publish(raw, L, R, U, D);
}

static void pad_switch_full(const uint8_t *r, int n)     /* report 0x30 / 0x21 */
{
    if (n < 11) return;
    uint8_t br = r[2], bm = r[3], bl = r[4];     /* right, middle, left button bytes */
    int L = !!(bl & 0x08), R = !!(bl & 0x04), U = !!(bl & 0x02), D = !!(bl & 0x01);
    int lx = r[5] | (r[6] & 0x0f) << 8, ly = r[6] >> 4 | r[7] << 4;   /* 12 bit, up = high */
    if (lx < 0x500) L = 1;
    if (lx > 0xb00) R = 1;
    if (ly > 0xb00) U = 1;
    if (ly < 0x500) D = 1;
    uint32_t raw = 0;
    if (br & 0x04) raw |= 1u << 0;               /* B */
    if (br & 0x08) raw |= 1u << 1;               /* A */
    if (br & 0x01) raw |= 1u << 2;               /* Y */
    if (br & 0x02) raw |= 1u << 3;               /* X */
    if (bl & 0x40) raw |= 1u << 4;               /* L */
    if (br & 0x40) raw |= 1u << 5;               /* R */
    if (bl & 0x80) raw |= 1u << 6;               /* ZL */
    if (br & 0x80) raw |= 1u << 7;               /* ZR */
    if (bm & 0x01) raw |= 1u << 8;               /* - */
    if (bm & 0x02) raw |= 1u << 9;               /* + */
    if (bm & 0x08) raw |= 1u << 10;
    if (bm & 0x04) raw |= 1u << 11;
    if (bm & 0x10) raw |= 1u << 12;              /* Home */
    pad_publish(raw, L, R, U, D);
}

static void pad_hello(conn_t *c)
{
    /* Without knowing yet what it is, ask for what both kinds like:
       DS4: reading feature report 0x05 switches it to the full report 0x11.
       Switch Pro: player 1 lamp on (subcommand 0x30), so it stops blinking. */
    int is_sw = strstr(c->name, "Pro Controller") || strstr(c->name, "Joy-Con");
    int is_ds4 = strstr(c->name, "Wireless Controller") != NULL;
    uint8_t ds4[2] = { 0x43, 0x05 };              /* GET_REPORT, feature, id 5 */
    if (!is_sw && c->ctl_r && c->ctl_cfg == 3) acl_send(c, c->ctl_r, ds4, 2);
    if (is_ds4) return;
    uint8_t sw[12] = { 0xa2, 0x01, c->sw_count++ & 15, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40, 0x30 };
    uint8_t swl[13];
    memcpy(swl, sw, 12); swl[12] = 0x01;
    hid_out(c, swl, 13);
}

static uint32_t crc32_bt(const uint8_t *p, int n, uint32_t crc)
{
    for (int i = 0; i < n; i++) {
        crc ^= p[i];
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return crc;
}

/* DS4 over Bluetooth: output report 0x11 with a CRC-32 - the lamp blue,
   player 1. The report rate is left to the controller: asking a clone for
   4 ms (v0.68) made it worse. */
static void ds4_setup(conn_t *c)
{
    uint8_t b[79];
    memset(b, 0, sizeof b);
    b[0] = 0xa2;
    uint8_t *r = b + 1;
    r[0] = 0x11;
    r[1] = 0xc0;                                  /* HID + CRC, its own report rate */
    r[3] = 0x07;                                  /* motors, lamp, blink */
    r[8] = 0x00; r[9] = 0x00; r[10] = 0x40;       /* blue */
    uint32_t crc = ~crc32_bt(b, 1 + 74, 0xffffffffu);
    r[74] = (uint8_t)crc; r[75] = (uint8_t)(crc >> 8); r[76] = (uint8_t)(crc >> 16); r[77] = (uint8_t)(crc >> 24);
    hid_out(c, b, 79);
    c->ds4_set = 1;
    kprintf("[BT] %s: DS4 - lamp blue\n", c->name[0] ? c->name : "controller");
}

/* Switch Pro: the simple report 0x3F comes only when something changes, so
   one lost report loses a button press for good. Full mode 0x30 sends the
   whole state 60 times a second: a lost one is replaced 16 ms later. */
static void sw_full_mode(conn_t *c)
{
    uint8_t b[13] = { 0xa2, 0x01, (uint8_t)(c->sw_count++ & 15), 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40, 0x03, 0x30 };
    hid_out(c, b, 13);
    c->sw_full++;
    c->sw_t = now_ms();
    kprintf("[BT] %s: Switch - full reports (0x30) asked for\n", c->name[0] ? c->name : "controller");
}

/* v1.99: some copies of the Switch Pro Controller take the lamp and full mode,
   answer both - and then never send a report. They seem to wait for more of what
   the console says. So, only when nothing at all came for a second: the longer
   start as Linux does it, each step after the answer to the one before; still
   nothing: the simple mode 0x3F, and besides we keep asking for its state.
   Every answer (0x21) carries the buttons. As soon as it sends reports by itself
   the asking ends. */
#define SW_POLL 9
static void sw_cmd(conn_t *c, const uint8_t *d, int n)
{
    uint8_t b[24] = { 0xa2, 0x01, (uint8_t)(c->sw_count++ & 15), 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40 };
    memcpy(b + 11, d, (size_t)n);
    hid_out(c, b, 11 + n);
    c->sw_ack = 0;
    c->sw_t = now_ms();
}
static void sw_watch(uint64_t t)
{
    static const struct { uint8_t n, d[6]; } k[SW_POLL] = {
        { 1, { 0x02 } },                               /* who are you */
        { 2, { 0x08, 0x00 } },                         /* no shipping mode */
        { 6, { 0x10, 0x3d, 0x60, 0x00, 0x00, 0x12 } }, /* the sticks' calibration */
        { 2, { 0x40, 0x01 } },                         /* motion sensor on */
        { 2, { 0x48, 0x01 } },                         /* rumble on */
        { 2, { 0x03, 0x30 } },                         /* full reports */
        { 2, { 0x30, 0x01 } },                         /* player 1 */
        { 0, { 0 } },                                  /* a second for it to begin */
        { 2, { 0x03, 0x3f } },                         /* simple reports */
    };
    for (int i = 0; i < MAXCONN; i++) {
        conn_t *c = &conns[i];
        if (!c->used || c->le || c->pad != PAD_SWITCH || !c->sw_full || c->sw_live || !c->int_r || c->int_cfg != 3 || acl_credits < 2) continue;
        uint64_t d = t - c->sw_t;
        const char *nm = c->name[0] ? c->name : "controller";
        if (c->sw_step == SW_POLL) {
            static const uint8_t ask = 0x00;           /* "only your state" */
            if (c->sw_ack) { if (d < 15) continue; c->sw_miss = 0; }
            else { if (d < (c->sw_miss < 10 ? 100u : 1000u)) continue; if (c->sw_miss < 200) c->sw_miss++; }
            sw_cmd(c, &ask, 1);
            continue;
        }
        if (!c->sw_step ? d < 1000 : k[c->sw_step - 1].n ? d < (c->sw_ack ? 60u : 400u) : d < 1000) continue;
        if (!c->sw_step) kprintf("[BT] %s: answers, but sends no reports - the longer start\n", nm);
        const uint8_t *q = k[c->sw_step].d; int n = k[c->sw_step].n;
        if (n) sw_cmd(c, q, n); else c->sw_t = t;
        if (q[0] == 0x03 && q[1] == 0x3f) { c->sw_full = 3; kprintf("[BT] %s: still none - simple reports, and its state is asked for\n", nm); }
        c->sw_step++;
    }
}

static void on_hid(conn_t *c, const uint8_t *p, int n)
{
    if (c->audio || n < 2 || p[0] != 0xa1) return;           /* DATA | INPUT */
    uint8_t id = p[1];
    const uint8_t *r = p + 2;
    int m = n - 2;
    if (c->reports++ < 3 || (id == 0x21 && c->sw_step && c->sw_logged < 14 && ++c->sw_logged)) {
        char t[80]; int k = 0;
        for (int i = 0; i < n && i < 20; i++) { t[k++] = hexd[p[i] >> 4]; t[k++] = hexd[p[i] & 15]; t[k++] = ' '; }
        t[k] = 0;
        kprintf("[BT] %s: report %02x, %d bytes: %s\n", c->name[0] ? c->name : "controller", id, m, t);
    }
    pad_cur = c;
    /* DS4 0x11 carries a CRC-32 over A1 + the report. A report that bytes
       went missing from (receive overrun) had all buttons pressed at once in
       the v0.69 log: drop it, the next comes a few ms later. Some clones may
       get the CRC wrong: then it is not checked for that controller. */
    if (id == 0x11 && n >= 79) {
        uint32_t want = (uint32_t)p[75] | (uint32_t)p[76] << 8 | (uint32_t)p[77] << 16 | (uint32_t)p[78] << 24;
        uint32_t got = ~crc32_bt(p, 75, 0xffffffffu);
        if (got == want) { if (!c->crc_ok++) kprintf("[BT] %s: reports checked by CRC\n", c->name[0] ? c->name : "controller"); }
        else {
            c->crc_bad++;
            if (c->crc_ok) {
                static uint32_t said;
                if (++said <= 20 || said % 100 == 0)
                    kprintf("[BT] %s: damaged report dropped (%u so far)\n", c->name[0] ? c->name : "controller", (unsigned)said);
                return;
            }
            if (c->crc_bad == 20 && !c->crc_ok) kprintf("[BT] %s: its reports carry no valid CRC - not checked\n", c->name[0] ? c->name : "controller");
        }
    }
    else if (id == 0x11 && c->crc_ok) return;    /* cut short: damaged too */
    if (c->pad == PAD_UNKNOWN && ((c->ask == 3 && !c->bp.ids) || (id != 0x11 && id != 0x3f && id != 0x21 && id != 0x30))) {
        if (c->ask == 3 && c->bp.ok == 1) {      /* v1.80: as it said itself */
            uint32_t raw; int dir;
            int nid = !c->bp.ids;                /* no report ids: the data begins at once */
            if (btp_read(&c->bp, id, nid ? p + 1 : r, (unsigned)(nid ? n - 1 : m), &raw, &dir)) pad_publish(raw, dir & 1, dir >> 1 & 1, dir >> 2 & 1, dir >> 3 & 1);
            return;
        }
        if (c->ask == 1 || c->ask == 2) return;  /* it will say in a moment */
    }
    if (id == 0x21) c->sw_ack = 1;
    if ((id == 0x30 || id == 0x3f) && c->sw_full && !c->sw_live) {
        c->sw_live = 1;
        if (c->sw_step) kprintf("[BT] %s: sends reports now (%02x, step %d)\n", c->name[0] ? c->name : "controller", id, c->sw_step);
    }
    switch (id) {
    case 0x01: if (c->pad != PAD_SWITCH) { c->pad = PAD_DS4; pad_ds4(c, r, m); } break;
    case 0x11: c->pad = PAD_DS4; if (m > 2) pad_ds4(c, r + 2, m - 2); if (!c->ds4_set) ds4_setup(c); break;
    case 0x3f:
        c->pad = PAD_SWITCH; pad_switch_simple(r, m);
        if (c->sw_full < 3 && now_ms() - c->sw_t > 500) sw_full_mode(c);   /* still simple: ask (again) */
        break;
    case 0x21:
        c->pad = PAD_SWITCH; pad_switch_full(r, m);
        if (!c->sw_full) sw_full_mode(c);         /* the lamp was taken: now full mode */
        break;
    case 0x30: c->pad = PAD_SWITCH; pad_switch_full(r, m); break;
    default: break;
    }
}

static void next_name_request(void);
#include "bm_btle.h"

static void audio_probe_rx(conn_t *c, uint16_t cid, const uint8_t *p, int n);
static int audio_early(conn_t *c, const uint8_t *p, int n);

/* one whole L2CAP packet: length, channel, data */
static void on_l2cap(conn_t *c, const uint8_t *q)
{
    int len = q[0] | q[1] << 8;
    uint16_t cid = (uint16_t)(q[2] | q[3] << 8);
    const uint8_t *p = q + 4;
    /* Log before the phase-specific dispatcher, even during auth/close.
       Walk a compound signaling packet with checked lengths. */
    if (cid == 1) {
        const uint8_t *s = p;
        int n = len;
        while (n >= 4) {
            unsigned k = s[2] | s[3] << 8;
            if (k > (unsigned)(n - 4)) break;
            if (s[0] == 2 && k == 4)
                kprintf("[BT] L2CAP RX code=02 id=%u PSM=%04x SCID=%04x handle=%03x audio=%u phase=%u %s\n",
                        s[1], s[4] | s[5] << 8, s[6] | s[7] << 8,
                        c->handle, c->audio, c->audio_phase, c->name);
            else if (c->audio)
                kprintf("[BT] L2CAP RX code=%02x id=%u len=%u handle=%03x audio_phase=%u\n",
                        s[0], s[1], k, c->handle, c->audio_phase);
            s += 4 + k; n -= (int)(4 + k);
        }
    }
    if (c->audio) {
        if (c->audio_phase == AP_PROBE) audio_probe_rx(c, cid, p, len);
        else if (cid == 1 && c->audio_phase != AP_CLOSE && !audio_early(c, p, len)) on_signal(c, p, len);
        return;
    }
    if (cid && cid == c->sdp_l) sdp_data(c, p, len);
    else if (cid == 0x0001) on_signal(c, p, len);
    else if (cid == c->int_l) on_hid(c, p, len);
    else if (cid == c->ctl_l) { /* control answers (DS4 feature report): nothing to do */ }
}

/* The radio may pass on an L2CAP packet in pieces, as they came over the air:
   a first one, then continuations. Whether it does can change while a
   controller is connected. */
static void on_acl(const uint8_t *a, int n)
{
    if (n < 4) return;
    uint16_t h = (uint16_t)((a[0] | a[1] << 8) & 0x0fff);
    int pb = (a[1] >> 4) & 3;
    conn_t *c = conn_by_handle(h);
    if (c && c->le) { le_acl(c, a, n); return; }
    if (!c) return;
    const uint8_t *p = a + 4;
    int len = n - 4;
    if (pb != 1) {                                /* a new packet; an unfinished one is lost */
        c->l2_have = c->l2_need = 0;
        if (len < 4) return;
        int need = 4 + (p[0] | p[1] << 8);
        if (len >= need) { on_l2cap(c, p); return; }
        if (need > (int)sizeof c->l2) return;
        c->l2_need = (uint16_t)need;
        static int said;
        if (!said) { said = 1; kprintf("[BT] %s: packets come in pieces (%d of %d bytes)\n", c->name[0] ? c->name : "controller", len, need); }
    } else if (!c->l2_need) return;               /* a piece without a beginning */
    if (c->l2_have + len > c->l2_need) { c->l2_have = c->l2_need = 0; return; }
    memcpy(c->l2 + c->l2_have, p, (size_t)len);
    c->l2_have = (uint16_t)(c->l2_have + len);
    if (c->l2_have == c->l2_need) { c->l2_have = c->l2_need = 0; on_l2cap(c, c->l2); }
}

/* ---- events ------------------------------------------------------------------ */

static void found_add(const uint8_t *a, uint8_t psrm, uint32_t cod, uint16_t clk, int8_t rssi, const uint8_t *eir, int eirn)
{
    if (!scanning) return;                          /* old news, or bytes out of step */
    unsigned major = (cod >> 8) & 0x1f;
    /* Audio/Video is a candidate, not proof of A2DP Sink support. Keep the
       controller scan unchanged and give audio candidates their own scan. */
    if (major != (scan_audio ? 0x04u : 0x05u)) {
        char t[20]; addr_text(t, a);
        kprintf("[BT] skipped %s class %06x\n", t, cod);
        return;
    }
    found_t *f = NULL;
    for (int i = 0; i < nfound; i++) if (!memcmp(found[i].addr, a, 6)) f = &found[i];
    if (!f) {
        if (nfound >= MAXDEV) return;
        f = &found[nfound++];
        memset(f, 0, sizeof *f);
        memcpy(f->addr, a, 6);
    }
    f->psrm = psrm; f->cod = cod; f->clkoff = clk; f->rssi = rssi;
    for (int i = 0; eir && i + 1 < eirn; ) {
        int l = eir[i];
        if (!l || i + 1 + l > eirn) break;
        if (eir[i + 1] == 0x09 || eir[i + 1] == 0x08) {
            int k = l - 1 < 31 ? l - 1 : 31;
            memcpy(f->name, eir + i + 2, (size_t)k); f->name[k] = 0;
        }
        i += 1 + l;
    }
    char t[20]; addr_text(t, a);
    kprintf("[BT] found %s class %06x \"%s\"\n", t, cod, f->name);
}

/* names are asked for one at a time: those found first, then connected
   controllers. One that came back by itself was never asked: it showed as "?",
   and one switched to another mode (8BitDo) kept its old name. */
static void next_name_request(void)
{
    if (name_busy || scanning) return;                 /* the radio does one of these at a time */
    for (int i = 0; i < MAXCONN; i++) if (conns[i].used && conns[i].outgoing && conns[i].handle == 0xffff) return;
    uint8_t p[10] = { 0 };
    int have = 0;
    for (int i = 0; i < nfound && !have; i++) if (!found[i].name[0] && !found[i].le) {
        memcpy(p, found[i].addr, 6);
        p[6] = found[i].psrm; p[8] = (uint8_t)found[i].clkoff; p[9] = (uint8_t)(found[i].clkoff >> 8);
        have = 1;
    }
    for (int i = 0; i < MAXCONN && !have; i++) if (conns[i].used && conns[i].handle != 0xffff && conns[i].name_ask) {
        conns[i].name_ask = 0;
        memcpy(p, conns[i].addr, 6);
        p[6] = 1;
        have = 1;
    }
    if (!have) return;
    memcpy(name_addr, p, 6);
    name_busy = 1; name_t = now_ms();
    cmd(0x0419, p, 10);
}

static int bt_unknown(const conn_t *c);
static void pad_hello(conn_t *c);

/* a connected controller's name has come: for the menu, the list, and for how
   it is read */
static void conn_named(conn_t *c, const char *n)
{
    if (!strcmp(c->name, n)) return;
    int was = c->name[0] ? bt_unknown(c) : -1;
    memcpy(c->name, n, sizeof c->name);
    lkey_t *k = key_find(c->addr);
    if (k && strcmp(k->name, n)) { memcpy(k->name, n, sizeof k->name); keys_dirty = 1; }
    if (!c->hello || was == bt_unknown(c)) return;
    if (bt_unknown(c)) {                               /* taken for a PS4's or a Switch one: ask it */
        c->pad = PAD_UNKNOWN; c->want = 0;
        c->ask = 1; c->ask_t = now_ms();
    } else if (c->ask != 2) { c->ask = 0; c->bp.ok = 0; c->want = 0; }
    pad_hello(c);
}

static void name_done(const uint8_t *addr, const char *raw)      /* raw: 0 = no answer */
{
    if (!name_busy || memcmp(addr, name_addr, 6)) return;
    name_busy = 0;
    char n[32];
    int k = 0;
    while (raw && k < 31 && raw[k]) { n[k] = (uint8_t)raw[k] < 32 ? ' ' : raw[k]; k++; }
    memset(n + k, 0, sizeof n - (size_t)k);
    kprintf("[BT] name: \"%s\"\n", k ? n : "?");
    for (int i = 0; i < nfound; i++) if (!memcmp(found[i].addr, addr, 6)) {
        if (k) memcpy(found[i].name, n, sizeof n);
        else if (!found[i].name[0]) { found[i].name[0] = '?'; found[i].name[1] = 0; }
    }
    conn_t *c = conn_by_addr(addr);
    if (c && k) conn_named(c, n);
    next_name_request();
}

static void auth_start(conn_t *c)
{
    uint8_t p[2] = { (uint8_t)c->handle, (uint8_t)(c->handle >> 8) };
    cmd(0x0411, p, 2);                            /* authentication requested */
}

/* Read-only A2DP probe, separate from the pairing and HID paths. */
#include "bm_btavdtp.h"

/* A new key is kept in the
   connection until authentication AND encryption succeeded. */
static void audio_result_set(const uint8_t *a, int result)
{
    for (int i = 0; i < nfound; i++)
        if (!found[i].le && !memcmp(found[i].addr, a, 6)) found[i].audio_result = (uint8_t)result;
}
static void audio_close(conn_t *c, int success)
{
    if (c->audio_phase == AP_CLOSE) return;
    audio_result_set(c->addr, success ? BT_AUDIO_IDLE : BT_AUDIO_FAILED);
    if (c->audio_phase == AP_LISTEN) {
        /* No HCI command or ACL handle yet: cancel the listening window. */
        audio_link_state = success ? BT_LINK_CLOSING : BT_LINK_FAILED;
        av_gone(c);
        memset(c, 0, sizeof *c);
        kprintf("[BT] audio ACL: listen cancelled\n");
        return;
    }
    c->audio_phase = AP_CLOSE;
    c->audio_t = now_ms();
    c->audio_have_key = 0;
    memset(c->audio_pending_key, 0, sizeof c->audio_pending_key);
    if (c->handle == 0xffff) {
        if (c->outgoing) cmd(0x0408, c->addr, 6);  /* cancel outgoing page only */
    } else {
        uint8_t d[3] = { (uint8_t)c->handle, (uint8_t)(c->handle >> 8), 0x13 };
        cmd(0x0406, d, 3);
    }
    if (av.owner == c) {
        av.qr = av.qw = 0;
        audio_link_state = success ? BT_LINK_CLOSING : BT_LINK_FAILED;
        kprintf("[BT] audio link closing: %s\n", c->name);
        say("Audio: trennen", "audio link closing", -1);
    } else if (success) {
        kprintf("[BT] audio paired and encrypted: %s (no stream yet)\n", c->name);
        say("Audio gekoppelt", "audio paired", -1);
    } else {
        kprintf("[BT] audio pairing failed: %s\n", c->name);
        say("Audio: Koppeln fehlgeschlagen", "audio pairing failed", -1);
    }
}
static void audio_finish(conn_t *c)
{
    if (c->audio_phase != AP_ENCRYPT || !c->encrypted) return;
    if (c->audio_have_key) {
        memset(&audio_key, 0, sizeof audio_key);
        memcpy(audio_key.addr, c->addr, 6);
        memcpy(audio_key.key, c->audio_pending_key, 16);
        if (name_ok(c->name)) {
            for (int i = 0; i < 31 && c->name[i]; i++)
                audio_key.name[i] = (uint8_t)c->name[i] < 32 ? ' ' : c->name[i];
        } else audio_key.name[0] = '?';
        audio_key.type = c->audio_key_type;
        audio_key_valid = 1;
    } else if (key_find(c->addr) != &audio_key) return;     /* wait for new key notification */
    if (av.owner == c) {
        if (c->audio_have_key || !audio_key_saved) { audio_key_saved = 0; keys_dirty = 1; }
        c->audio_have_key = 0; memset(c->audio_pending_key, 0, sizeof c->audio_pending_key);
        kprintf("[BT] audio link authenticated and encrypted: %s\n", c->name);
        audio_result_set(c->addr, BT_AUDIO_IDLE);
        av_start(c);
    } else {
        audio_key_saved = 0; keys_dirty = 1;
        audio_close(c, 1);                               /* pairing-only action (0.0.3) */
    }
}
/* A speaker that called us may open SDP or AVDTP before we are through with
   authentication: ask it to wait, av_start answers. */
static int audio_early(conn_t *c, const uint8_t *p, int n)
{
    if (av.owner != c || (c->audio_phase != AP_AUTH && c->audio_phase != AP_ENCRYPT)) return 0;
    if (n != 8 || p[0] != 2 || p[2] != 4 || p[3] || c->early_n >= 2) return 0;
    unsigned psm = p[4] | p[5] << 8;
    if (psm != 1 && psm != 0x19) return 0;
    unsigned i = c->early_n++;
    c->early[i].id = p[1]; c->early[i].psm = (uint16_t)psm; c->early[i].scid = (uint16_t)(p[6] | p[7] << 8);
    uint8_t r[8] = { 0, 0, p[6], p[7], 1, 0, 1, 0 };          /* pending: authentication */
    sig_send(c, 0x03, p[1], r, 8);
    kprintf("[BT] audio L2CAP: PSM %04x before encryption, asked to wait\n", psm);
    return 1;
}
static void audio_page_saved(conn_t *c)
{
    /* No incoming ACL arrived during the explicit menu-armed window.
       Initiate an ACL by saved address, but remain passive for AVDTP. */
    uint8_t p[13] = { 0 };
    memcpy(p, c->addr, 6); p[6] = 0x18; p[7] = 0xcc; p[8] = 2; p[12] = 1;
    c->outgoing = 1; c->audio_phase = AP_CONNECT; c->audio_t = now_ms();
    cmd(0x0405, p, 13);
    kprintf("[BT] audio reconnect: %s (outgoing ACL after listen)\n", c->name);
}
static void audio_watch(uint64_t t)
{
    for (int i = 0; i < MAXCONN; i++) {
        conn_t *c = &conns[i];
        if (!c->used || !c->audio) continue;
        if (c->audio_phase != AP_CLOSE) {
            if (c->audio_phase == AP_LISTEN) {
                if (t - c->audio_t >= AUDIO_ACL_LISTEN_MS) audio_page_saved(c);
            } else if (c->audio_phase == AP_PROBE) {
                if (av.phase != AV_READY && t - c->audio_t >= 10000) av_fail(c, "timeout");
            } else if (t - c->audio_t >= 20000) audio_close(c, 0);
        } else if (t - c->audio_t >= 5000) {
            if (c->handle == 0xffff) { av_gone(c); c->used = 0; } /* cancel timed out */
            else {
                uint8_t d[3] = { (uint8_t)c->handle, (uint8_t)(c->handle >> 8), 0x13 };
                cmd(0x0406, d, 3); c->audio_t = t;       /* never free a live handle */
            }
        }
    }
}
static void on_event(const uint8_t *e, int n)
{
    if (n < 2) return;
    uint8_t code = e[0];
    const uint8_t *p = e + 2;
    int len = e[1];
    if (len + 2 > n) return;
    switch (code) {
    case 0x0e:                                    /* command complete */
        if (len >= 3) {
            uint16_t op = (uint16_t)(p[1] | p[2] << 8);
            if (op && op == cmd_wait) {
                cmd_status = len > 3 ? p[3] : 0;
                cmd_retn = len - 4 > 0 ? (len - 4 < 64 ? len - 4 : 64) : 0;
                if (cmd_retn) memcpy(cmd_ret, p + 4, (size_t)cmd_retn);
                cmd_wait = 0; cmd_done = 1;
                if (op == 0x1009 && cmd_retn >= 6) memcpy(bdaddr, cmd_ret, 6);
                if (op == 0x1005 && !cmd_status && cmd_retn >= 7) {
                    unsigned raw_mtu = cmd_ret[0] | cmd_ret[1] << 8;
                    acl_mtu = (int)raw_mtu;
                    acl_credits = cmd_ret[3] | cmd_ret[4] << 8;
                    acl_credits_max = acl_credits;
                    if (acl_mtu > 300) acl_mtu = 300;
                    kprintf("[BT] ACL buffer controller=%u usable=%d credits=%d\n",
                            raw_mtu, acl_mtu, acl_credits);
                }
                if (op == 0x2002 && !cmd_status && cmd_retn >= 3) {      /* v1.85: LE */
                    le_ok = 1;
                    le_mtu = cmd_ret[0] | cmd_ret[1] << 8; le_credits = cmd_ret[2];
                    if (!le_credits) le_mtu = 0;
                }
                if (op == 0x2018 && !cmd_status && cmd_retn >= 8 && le_pooln + 8 <= (int)sizeof le_pool) { memcpy(le_pool + le_pooln, cmd_ret, 8); le_pooln += 8; }
                if (cmd_status && st == ST_READY) kprintf("[BT] command %04x: error %02x\n", op, cmd_status);
            }
        }
        break;
    case 0x0f:                                    /* command status */
        if (len >= 4) {
            uint16_t op = (uint16_t)(p[2] | p[3] << 8);
            if (op == cmd_wait) { cmd_status = p[0]; cmd_wait = 0; cmd_done = 1; }
            if (p[0]) kprintf("[BT] command %04x: status %02x\n", op, p[0]);
            if (op == 0x0401 && p[0]) scanning = 0;
            if (op == 0x0419 && p[0]) name_done(name_addr, NULL);
            if (op == 0x200d && p[0]) { conn_t *c = le_pending(); if (c) { if (c->outgoing) say("Verbinden abgelehnt", "connect refused", p[0]); c->used = 0; } }
            if (op == 0x0409 && p[0]) {           /* it called and was gone before we said yes: free its place */
                conn_t *c = conn_by_addr(q[(qh + 23) % 24].p);        /* the command just sent */
                if (c && c->audio && c->audio_crossed && c->handle == 0xffff) {
                    c->audio_crossed = 0; c->outgoing = 1;        /* our own page goes on */
                    kprintf("[BT] audio: accept refused (%02x), our page goes on\n", p[0]);
                } else if (c && !c->le && !c->outgoing && c->handle == 0xffff) {
                    if (c->audio) {
                        audio_result_set(c->addr, BT_AUDIO_FAILED);
                        av_gone(c);
                    }
                    c->used = 0;
                }
            }
            if (op == 0x0405 && p[0]) {
                say("Verbinden abgelehnt", "connect refused", p[0]);
                for (int i = 0; i < MAXCONN; i++) if (conns[i].used && !conns[i].le && conns[i].outgoing && conns[i].handle == 0xffff) {
                    if (conns[i].audio) { audio_result_set(conns[i].addr, BT_AUDIO_FAILED); av_gone(&conns[i]); }
                    conns[i].used = 0;
                }
            }
        }
        break;
    case 0x13: {                                  /* number of completed packets */
        if (len < 1 || p[0] > (len-1)/4) {
            kprintf("[BT] malformed completed-packets event\n");
            break;
        }
        int k = p[0];
        for (int i = 0; i < k; i++) {
            conn_t *c = conn_by_handle((uint16_t)((p[1 + 4 * i] | p[1 + 4 * i + 1] << 8) & 0x0fff));
            int done = p[1 + 4 * i + 2] | p[1 + 4 * i + 3] << 8;
            *(c && c->le && le_mtu ? &le_credits : &acl_credits) += done;
            if (c) c->acl_out = c->acl_out > done ? c->acl_out - done : 0;
        }
        if (acl_credits_max && acl_credits > acl_credits_max) acl_credits = acl_credits_max;
        break;
    }
    case 0x01:                                    /* inquiry complete */
        if (le_ok && scanning && !le_phase && !scan_audio) { le_search(); break; }     /* v1.85: now those with Bluetooth LE */
        scanning = 0;
        kprintf("[BT] search done: %d device(s)\n", nfound);
        say(nfound ? "Suche fertig" : "nichts gefunden", nfound ? "search done" : "nothing found", -1);
        next_name_request();
        break;
    case 0x02: {                                  /* inquiry result */
        int k = p[0];
        for (int i = 0; i < k; i++) {
            const uint8_t *a = p + 1 + 6 * i;
            uint8_t psrm = p[1 + 6 * k + i];
            const uint8_t *cd = p + 1 + 9 * k + 3 * i;
            uint16_t clk = (uint16_t)(p[1 + 12 * k + 2 * i] | p[1 + 12 * k + 2 * i + 1] << 8);
            found_add(a, psrm, (uint32_t)(cd[0] | cd[1] << 8 | cd[2] << 16), clk, 0, NULL, 0);
        }
        break;
    }
    case 0x22: {                                  /* inquiry result with RSSI */
        int k = p[0];
        for (int i = 0; i < k; i++) {
            const uint8_t *r = p + 1 + 14 * i;
            found_add(r, r[6], (uint32_t)(r[8] | r[9] << 8 | r[10] << 16), (uint16_t)(r[11] | r[12] << 8), (int8_t)r[13], NULL, 0);
        }
        break;
    }
    case 0x2f:                                    /* extended inquiry result */
        found_add(p + 1, p[7], (uint32_t)(p[9] | p[10] << 8 | p[11] << 16), (uint16_t)(p[12] | p[13] << 8),
                  (int8_t)p[14], p + 15, len - 15);
        break;
    case 0x07:                                    /* remote name */
        name_done(p + 1, p[0] ? NULL : (const char *)p + 7);
        break;
    case 0x04: {                                  /* connection request: a pad coming back */
        if (len < 10) break;
        const uint8_t *a = p;
        uint8_t r[7];
        memcpy(r, a, 6); r[6] = 0x00;            /* we become master */
        char t[20]; addr_text(t, a);
        /* v1.83 (issue #56): only one we know - paired, or picked in the menu
           just now. Any other was let in too and paired itself anew, so a
           removed controller was back at the press of a button. */
        conn_t *existing = conn_by_addr(a);
        kprintf("[BT] HCI RX Connection Request %s CoD=%02x%02x%02x link=%02x audio_phase=%u\n",
                t, p[8], p[7], p[6], p[9], existing && existing->audio ? existing->audio_phase : 0);
        /* Only the saved audio peer, explicitly armed via Audio link: while
           we listen, or while our own page is still out. The speaker calls
           back at the very moment we page it; refusing it then made both
           attempts fail (0b, 0f). Our page then ends with 0b, which is
           ignored once. Never accept unpaired audio, or route it to HID. */
        if (key_find(a) == &audio_key || (existing && existing->audio) || (p[7] & 0x1f) == 0x04) {
            if (ABM_BT_TAKE_CALLS && bm_bt_enable && p[9] == 1 && key_find(a) == &audio_key &&
                !existing && !av.owner && !audio_off && audio_calls < 3 && !scanning &&
                (existing = conn_new(a)) != NULL) {
                audio_calls++;
                memset(&av, 0, sizeof av); av.owner = existing;
                existing->audio = 1; existing->audio_phase = AP_LISTEN;
                audio_link_state = BT_LINK_CONNECTING;
                audio_result_set(a, BT_AUDIO_BUSY);
                kprintf("[BT] audio: the saved speaker calls by itself\n");
                say("Audio verbindet", "audio connecting", -1);
            }
            if (bm_bt_enable && p[9] == 1 && key_find(a) == &audio_key &&
                existing && existing == av.owner && existing->audio &&
                (existing->audio_phase == AP_LISTEN ||
                 (existing->audio_phase == AP_CONNECT && existing->outgoing)) && existing->handle == 0xffff) {
                existing->audio_crossed = existing->audio_phase == AP_CONNECT;
                existing->outgoing = 0;
                existing->audio_phase = AP_CONNECT; existing->audio_t = now_ms();
                r[6] = 1;  /* remain peripheral on a peer-initiated ACL */
                cmd(0x0409, r, 7);
                kprintf("[BT] audio incoming ACL accepted: %s%s\n", existing->name, existing->audio_crossed ? " (crossed with our page)" : "");
            } else {
                uint8_t rj[7]; memcpy(rj, a, 6); rj[6] = 0x0f; cmd(0x040a, rj, 7);
                kprintf("[BT] audio incoming ACL refused: %s (not armed or page/link busy)\n", t);
            }
            break;
        }
        int known_one = key_find(a) || existing || (pick_t && now_ms() - pick_t < 60000u && !memcmp(pick_addr, a, 6));
        if (!known_one) {
            uint8_t rj[7]; memcpy(rj, a, 6); rj[6] = 0x0f; cmd(0x040a, rj, 7);
            kprintf("[BT] %s wants to connect: not paired - refused\n", t);
            say("nicht gekoppelt: erst suchen", "not paired: search first", -1);
            break;
        }
        if (p[9] == 0x01 && conn_new(a)) { cmd(0x0409, r, 7); kprintf("[BT] %s wants to connect\n", t); }
        else {
            uint8_t rj[7]; memcpy(rj, a, 6); rj[6] = 0x0d; cmd(0x040a, rj, 7);
#ifdef AGA_PI5
            if (p[9] == 0x01) say_full(t);
#endif
        }
        break;
    }
    case 0x03: {                                  /* connection complete */
        if (len < 11) break;
        conn_t *c = conn_by_addr(p + 3);
        char t[20]; addr_text(t, p + 3);
        kprintf("[BT] HCI RX Connection Complete %s status=%02x handle=%03x link=%02x tracked=%u\n",
                t, p[0], (p[1] | p[2] << 8) & 0x0fff, p[9], c != NULL);
        /* Ignore an unexpected completion during the listen window; there
           is no approved connection procedure yet. */
        if (c && c->audio && c->audio_phase == AP_LISTEN) {
            if (!p[0]) { uint8_t d[3] = { p[1], (uint8_t)(p[2] & 0x0f), 0x13 }; cmd(0x0406, d, 3); }
            break;
        }
        if (!c) {                                 /* nobody we know of (it called twice, and one call was refused): not left hanging */
            if (!p[0]) { uint8_t d[3] = { p[1], (uint8_t)(p[2] & 0x0f), 0x13 }; cmd(0x0406, d, 3); }
            break;
        }
        if (p[0] && c->audio && (c->audio_crossed || c->handle != 0xffff)) {
            c->audio_crossed = 0;                 /* one of the two calls; the other one counts */
            kprintf("[BT] audio: crossed call ended (%02x), the other one goes on\n", p[0]);
            break;
        }
        if (p[0]) {
            if (c->audio) { audio_result_set(c->addr, BT_AUDIO_FAILED); av_gone(c); }
            kprintf("[BT] %s: connection failed (%02x)\n", t, p[0]);
            say("Verbindung fehlgeschlagen", "connection failed", p[0]); c->used = 0; break;
        }
        c->handle = (uint16_t)((p[1] | p[2] << 8) & 0x0fff);
        if (c->audio) {
            c->encrypted = p[10] != 0;       /* radio may already have enabled encryption */
            if (c->audio_phase == AP_CLOSE) {
                uint8_t d[3] = { (uint8_t)c->handle, (uint8_t)(c->handle >> 8), 0x13 };
                cmd(0x0406, d, 3);
            } else {
                c->audio_phase = AP_AUTH; c->audio_t = now_ms();
                auth_start(c);
                kprintf("[BT] audio ACL connected, authenticating: %s\n", c->name);
            }
            break;
        }
        kprintf("[BT] %s connected\n", t);
        say(c->outgoing ? "verbunden, koppelt..." : "verbunden", c->outgoing ? "connected, pairing..." : "connected", -1);
        if (c->outgoing) auth_start(c);
        else c->in_t = now_ms();
        c->name_ask = !c->outgoing || !name_ok(c->name);
        next_name_request();
        break;
    }
    case 0x05: {                                  /* disconnection complete */
        if (len < 4) break;
        uint16_t handle = (uint16_t)((p[1] | p[2] << 8) & 0x0fff);
        conn_t *c = conn_by_handle(handle);
        kprintf("[BT] HCI RX Disconnect Complete handle=%03x status=%02x reason=%02x audio_phase=%u tracked=%u\n",
                handle, p[0], p[3], c && c->audio ? c->audio_phase : 0, c != NULL);
        if (c) {
            if (c->audio && p[0]) break;
            if (!p[0] && c->acl_out) {            /* what it still held is gone, and never reported */
                acl_credits += c->acl_out; c->acl_out = 0;
                if (acl_credits_max && acl_credits > acl_credits_max) acl_credits = acl_credits_max;
            }
            kprintf("[BT] %s: disconnected (%02x)\n", c->name[0] ? c->name : "controller", p[3]);
            if (c->le && le_gone(c, p[3])) break;
            if (c->audio && c->audio_phase != AP_CLOSE) {
                audio_result_set(c->addr, BT_AUDIO_FAILED);
                say("Audio: getrennt", "audio disconnected", -1);
            }
            c->used = 0;
            if (c->audio) { av_gone(c); memset(c, 0, sizeof *c); break; }
            c->want = 0;
            if (pad_cur == c) pad_cur = 0;
            pad_out();
        }
        break;
    }
    case 0x17: {                                  /* link key request */
        if (len < 6) break;
        lkey_t *k = key_find(p);
        if (k) { uint8_t r[22]; memcpy(r, p, 6); memcpy(r + 6, k->key, 16); cmd(0x040b, r, 22); }
        else cmd(0x040c, p, 6);
        break;
    }
    case 0x16: {                                  /* PIN code request (old pads): 0000 */
        if (len < 6) break;
        uint8_t r[23];
        memset(r, 0, sizeof r);
        memcpy(r, p, 6); r[6] = 4; r[7] = r[8] = r[9] = r[10] = '0';
        cmd(0x040d, r, 23);
        break;
    }
    case 0x31: {                                  /* IO capability request */
        if (len < 6) break;
        uint8_t r[9];
        memcpy(r, p, 6); r[6] = 0x03; r[7] = 0x00; r[8] = 0x04;   /* no input/output, no OOB, general bonding */
        cmd(0x042b, r, 9);
        break;
    }
    case 0x33: if (len >= 10) cmd(0x042c, p, 6); break;         /* user confirmation: just works */
    case 0x18: {                                  /* link key notification: keep it */
        if (len < 23) break;
        conn_t *ac = conn_by_addr(p);
        if (ac && ac->audio) {
            if ((ac->audio_phase == AP_AUTH || ac->audio_phase == AP_ENCRYPT) && p[22] <= 8) {
                memcpy(ac->audio_pending_key, p + 6, 16);
                ac->audio_key_type = p[22]; ac->audio_have_key = 1;
                audio_finish(ac);
            }
            break;
        }
        lkey_t *k = key_find(p);
        if (k == &audio_key || (!ac && !k)) break; /* ignore late/unsolicited new keys */
        if (!k) {
            if (nkeys >= MAXKEY) { memmove(&keys[0], &keys[1], sizeof keys[0] * (MAXKEY - 1)); nkeys--; }
            k = &keys[nkeys++];
            memset(k, 0, sizeof *k);
            memcpy(k->addr, p, 6);
        }
        memcpy(k->key, p + 6, 16);
        k->type = p[22];
        conn_t *c = conn_by_addr(p);
        if (c && c->name[0]) memcpy(k->name, c->name, sizeof k->name);
        if (c && c->in_t) c->in_t = now_ms();     /* just paired: its time to open the channels begins now */
        if (!k->name[0]) { k->name[0] = '?'; k->name[1] = 0; }
        if (c && !name_ok(k->name)) { c->name_ask = 1; next_name_request(); }
        keys_dirty = 1;
        kprintf("[BT] paired: \"%s\"\n", k->name);
        say("gekoppelt", "paired", -1);
        break;
    }
    case 0x06: {                                  /* authentication complete */
        if (len < 3) break;
        conn_t *c = conn_by_handle((uint16_t)((p[1] | p[2] << 8) & 0x0fff));
        if (!c) break;
        if (c->audio) {
            if (c->audio_phase != AP_AUTH) break;
            if (p[0]) {
                if (av.owner != c && (p[0] == 0x05 || p[0] == 0x06) && key_find(c->addr) == &audio_key && !c->auth_retried) {
                    audio_key_valid = audio_key_saved = 0; keys_dirty = 1;
                    memset(&audio_key, 0, sizeof audio_key);
                    c->auth_retried = 1; c->audio_have_key = 0; c->audio_t = now_ms();
                    auth_start(c);
                } else if ((p[0] == 0x23 || p[0] == 0x2a) && !c->auth_retried) {
                    c->auth_retried = 1;                     /* both asked at once: again, after it */
                    auth_start(c);
                } else audio_close(c, 0);
            } else {
                c->audio_phase = AP_ENCRYPT; c->audio_t = now_ms();
                if (c->encrypted) audio_finish(c);
                else {
                    uint8_t r[3] = { (uint8_t)c->handle, (uint8_t)(c->handle >> 8), 1 };
                    cmd(0x0413, r, 3);
                }
            }
            break;
        }
        if (p[0]) {
            /* v1.12: 05 authentication failure / 06 key missing - the pad
               forgot us (paired elsewhere, reset): our stored key is stale.
               Drop it and pair anew once, Secure Simple Pairing as for a
               new pad. Else hang up, so the pad does not stay half-connected
               (blinking) while the menu says "connected". */
            lkey_t *k = key_find(c->addr);
            if ((p[0] == 0x05 || p[0] == 0x06) && k && k != &audio_key && !c->auth_retried) {
                int i = (int)(k - keys);
                memmove(&keys[i], &keys[i + 1], sizeof keys[0] * (size_t)(nkeys - i - 1));
                nkeys--; keys_dirty = 1;
                c->auth_retried = 1;
                kprintf("[BT] old key refused (%02x) - pairing anew\n", p[0]);
                say("koppelt neu...", "pairing anew...", -1);
                auth_start(c);
                break;
            }
            kprintf("[BT] pairing failed (%02x)\n", p[0]);
            if (c->took && c->in_t && p[0] != 0x05 && p[0] != 0x06) break;   /* it came by itself and may be doing the same just now: back_watch goes on */
            say("Koppeln fehlgeschlagen", "pairing failed", p[0]);
            uint8_t d[3] = { (uint8_t)c->handle, (uint8_t)(c->handle >> 8), 0x13 };   /* remote user ended */
            cmd(0x0406, d, 3);
            break;
        }
        uint8_t r[3] = { (uint8_t)c->handle, (uint8_t)(c->handle >> 8), 1 };
        cmd(0x0413, r, 3);                        /* encryption on */
        break;
    }
    case 0x08: {                                  /* encryption change */
        if (len < 4) break;
        conn_t *c = conn_by_handle((uint16_t)((p[1] | p[2] << 8) & 0x0fff));
        if (c && c->le) { le_encrypted(c, p[0], p[3]); break; }
        if (c && c->audio) {
            if (c->audio_phase == AP_AUTH) {
                if (!p[0]) c->encrypted = p[3];
                break;                       /* wait for Authentication Complete */
            }
            if (c->audio_phase == AP_PROBE) {
                if (p[0] || !p[3]) av_fail(c, "encryption lost");
                break;
            }
            if (c->audio_phase != AP_ENCRYPT) break;
            if (p[0] || !p[3]) audio_close(c, 0);
            else { c->encrypted = p[3]; audio_finish(c); }
            break;
        }
        if (!c || p[0]) break;
        c->encrypted = p[3];
        c->enc_t = now_ms();
        if (c->outgoing && c->encrypted && !c->ctl_l) l2_connect(c, 0x11);
        break;
    }
    case 0x3e: le_meta(p, len); break;            /* v1.85: LE */
    default: break;
    }
}

/* ---- start-up ------------------------------------------------------------------ */

static uint8_t fw[70000];
static int fwn, fwpos;

static const char *fw_name(uint16_t subver)
{
    switch (subver) {
    case 0x2209: return "BCM43430A1";             /* Pi 3 B, Zero W */
    case 0x6119: return "BCM4345C0";              /* Pi 3 B+, Pi 4 */
    case 0x6606: return "BCM4345C5";              /* Pi 400, CM4 */
    case 0x2122: return "BCM4343A2";
    case 0x2219: return "BCM43430B0";             /* Zero 2 W */
    default:     return NULL;
    }
}

static void fail(const char *why)
{
    int i = 0;
    while (why[i] && i < (int)sizeof fail_why - 1) { fail_why[i] = why[i]; i++; }
    fail_why[i] = 0;
    kprintf("[BT] off: %s\n", why);
    st = ST_FAIL;
}

static void go(int s) { st = s; st_t = now_ms(); }
static void bm_bt_menu_service(void);
static int bt_quiet(uint64_t t);

/* A paired controller that came back opens its two channels itself. Some
   clones ask for our service list first (PSM 1), get none and then wait,
   blinking: open the channels for them. When that does not help either, hang
   up, so that the menu does not say "connected" for ever. */
static void back_watch(uint64_t t)
{
    for (int i = 0; i < MAXCONN; i++) {
        conn_t *c = &conns[i];
        if (!c->used || c->audio || !c->in_t || c->handle == 0xffff) continue;
        if (c->hello || c->reports) { c->in_t = 0; continue; }
        int waits = !c->ctl_l && t - c->in_t > 700 && key_find(c->addr);            /* no key yet: it is just pairing */
        if (waits && c->encrypted && c->took < 2) {
            if (t - c->enc_t < 300) continue;     /* only just encrypted: it may be about to open them itself */
            c->took = 2;
            c->outgoing = 1;
            kprintf("[BT] %s: opens no channels, so we do (encrypted)\n", c->name[0] ? c->name : "controller");
            l2_connect(c, 0x11);
        } else if (waits && !c->encrypted && !c->took) {
            c->took = 1;
            kprintf("[BT] %s: opens no channels, so we do (not encrypted yet)\n", c->name[0] ? c->name : "controller");
            auth_start(c);
        } else if (t - c->in_t > 10000) {
            uint8_t d[3] = { (uint8_t)c->handle, (uint8_t)(c->handle >> 8), 0x13 };
            kprintf("[BT] %s: no channels after 10 s - hanging up\n", c->name[0] ? c->name : "controller");
            c->in_t = 0;
            cmd(0x0406, d, 3);
        }
    }
}

static void bt_step(void);
/* core 2: one step, and a note in the log when one ever took long */
void bm_bt_service(void)
{
    uint64_t a = now_ms();
    bt_step();
    if (st == ST_READY) sdp_service();
    if (pad_shown) pad_out();                     /* held presses run out */
    uint64_t d = now_ms() - a;
    static uint64_t worst;
    if (d > 50 && d > worst) { worst = d; kprintf("[BT] one step took %u ms (state %d)\n", (unsigned)d, st); }
}

#ifdef AGA_PI5
#include "pi500_btstart.h"
#endif

static void bt_step(void)
{
    if (!boot_t) boot_t = now_ms();
    if (!bm_bt_enable && st == ST_IDLE) return;
    if (st == ST_FAIL) return;
    if (st >= ST_RESET) { rx_poll(); cmd_pump(); }
    uint64_t t = now_ms();

    switch (st) {
#ifdef AGA_PI5
    case ST_IDLE: case ST_PWR_OFF: case ST_PWR_ON: case ST_RESET: pi500_bt_start(t); break;
#else
    case ST_IDLE: {
        /* a few seconds after boot: the rest of the start comes first */
        /* well after the start: the Amiga runs, USB and the boot code are
           done with the mailbox */
        if (t - boot_t < 12000) return;
        keys_load();
        uart_clk = 48000000u;                      /* the firmware's UART clock on Pi 3 and Pi 4 */
        kprintf("[BT] starting: UART clock %u Hz, messages leave the serial port\n", uart_clk);
        emu68_serial_off();
        spin_us(2000);
        {   /* v1.08: the firmware leaves the radio on - keep it on (output, high)
               and only switch it off and on again when it does not answer.
               Since the mailbox works on the Pi 4 the old off-50-ms-on cut it
               mid-boot: "no version" */
            int rc = aga_fw_gpio_out(BT_ON_GPIO, 1);
            kprintf("[BT] BT_ON as output (on): %s\n", rc ? "firmware said no" : "ok");
        }
        go(ST_PWR_ON);
        break;
    }
    case ST_PWR_OFF:
        if (t - st_t < 500) return;                /* really off */
        { int rc = aga_fw_gpio_set(BT_ON_GPIO, 1); kprintf("[BT] radio on%s\n", rc ? " - the firmware said no" : ""); }
        go(ST_PWR_ON);
        break;
    case ST_PWR_ON:
        if (t - st_t < 250u) return;
        pins_to_bt();
        uart_baud(115200);
        drain_on = 1;
        kprintf("[BT] UART0 on GPIO 30-33, 115200 baud\n");
        rx_flush();
        cmd_send_now(0x0c03, NULL, 0);            /* reset */
        go(ST_RESET);
        break;
    case ST_RESET:
        if (cmd_done) { cmd_done = 0; cmd_send_now(0x1001, NULL, 0); go(ST_VERSION); }
        else if (t - st_t > 1500) {
            kprintf("[BT] no answer: %u bytes came in, %u sends blocked, UART flags %03x, flow control %s\n",
                    rx_total, tx_fail, ur(U_FR), use_flow ? "on" : "off");
            if (++retries < 4) {
                if (retries == 2) use_flow = 1;                 /* Pi 3+ / Pi 4: with RTS/CTS */
                if (retries == 3) { use_flow = 0; uint32_t c = aga_fw_clock(2); kprintf("[BT] UART clock from the firmware: %u Hz\n", c); if (c) uart_clk = c; }
                go(ST_PWR_ON);   /* v1.10: radio stays on - a power cut left it without a version */ kprintf("[BT] again (%d)\n", retries);
            }
            else fail("no answer from the radio");
        }
        break;
#endif
    case ST_VERSION:
        if (!cmd_done) {
            if (t - st_t > 1500) {
#ifdef AGA_PI5
                again("no version");
#else
                if (++retries < 4) { go(ST_PWR_ON);   /* v1.10: radio stays on - a power cut left it without a version */ kprintf("[BT] no version - again (%d)\n", retries); }
                else fail("no version");
#endif
            }
            return;
        }
        cmd_done = 0;
        {
            uint16_t sub = cmd_retn >= 8 ? (uint16_t)(cmd_ret[6] | cmd_ret[7] << 8) : 0;
            const char *nm = fw_name(sub);
            int k = 0;
            const char *s = nm ? nm : "?";
            while (k < 15 && s[k]) { chip[k] = s[k]; k++; }
            chip[k] = 0;
            kprintf("[BT] radio: LMP subversion %04x (%s)\n", sub, chip);
            fwn = 0;
            if (nm) {
                char path[48] = "amiga/bt/";
                int j = 9;
                for (k = 0; nm[k]; k++) path[j++] = nm[k];
                path[j++] = '.'; path[j++] = 'h'; path[j++] = 'c'; path[j++] = 'd'; path[j] = 0;
                bm_file_t f;
                if (bm_fat_find(path, &f) == 0 && !f.is_dir && f.size < sizeof fw)
                    fwn = bm_fat_read(&f, fw, (uint32_t)f.size);
                if (fwn <= 0) { fwn = 0; kprintf("[BT] %s missing - running the radio's own firmware\n", path); }
            }
            if (fwn) {
                /* download fast: 921600 for the patch, the radio comes back at 115200 */
                uint8_t bp[6] = { 0, 0, (uint8_t)BAUD_FAST, (uint8_t)(BAUD_FAST >> 8), (uint8_t)(BAUD_FAST >> 16), (uint8_t)(BAUD_FAST >> 24) };
                cmd_send_now(0xfc18, bp, 6);
                go(ST_PREBAUD);
            }
            else go(ST_CONFIG);
        }
        break;
    case ST_PREBAUD:
        if (!cmd_done && t - st_t < 1000) return;
        if (cmd_done && !cmd_status) { spin_us(1000); uart_baud(BAUD_FAST); spin_us(5000); kprintf("[BT] patch download at %u baud\n", BAUD_FAST); }
        else { cmd_wait = 0; kprintf("[BT] patch download at 115200 baud\n"); }
        cmd_done = 0;
        cmd_send_now(0xfc2e, NULL, 0);
        go(ST_MINI);
        break;
    case ST_MINI:
        if (!cmd_done) { if (t - st_t > 1500) fail("download mode"); return; }
        cmd_done = 0; go(ST_MINI_WAIT);
        break;
    case ST_MINI_WAIT:
        if (t - st_t < 60) return;
        fwpos = 0; go(ST_FW);
        break;
    case ST_FW:
        if (cmd_wait) { if (t - st_t > 1500) { kprintf("[BT] patch: no answer at byte %d of %d (%u sends blocked)\n", fwpos, fwn, tx_fail); fail("firmware download"); } return; }
        if (fwpos + 3 > fwn) { go(ST_FW_WAIT); break; }
        {
            uint16_t op = (uint16_t)(fw[fwpos] | fw[fwpos + 1] << 8);
            int n = fw[fwpos + 2];
            if (fwpos + 3 + n > fwn) { go(ST_FW_WAIT); break; }
            cmd_send_now(op, fw + fwpos + 3, n);
            fwpos += 3 + n;
            st_t = t;
            if (op == 0xfc4e) { kprintf("[BT] firmware %s loaded (%d bytes)\n", chip, fwn); go(ST_FW_WAIT); }
        }
        break;
    case ST_FW_WAIT:
        if (t - st_t < 300) return;               /* the radio restarts with the patch, at 115200 */
        uart_baud(115200);
        cmd_wait = 0; rxn = 0;
        rx_flush();
        cmd_send_now(0x0c03, NULL, 0);
        go(ST_RESET2);
        break;
    case ST_RESET2:
        if (!cmd_done) { if (t - st_t > 1500) fail("no answer after firmware"); return; }
#ifdef AGA_PI5
        if (!rested(t)) return;
#endif
        cmd_done = 0;
        {
            uint8_t p[6] = { 0, 0, (uint8_t)BAUD_FAST, (uint8_t)(BAUD_FAST >> 8), (uint8_t)(BAUD_FAST >> 16), (uint8_t)(BAUD_FAST >> 24) };
            cmd_send_now(0xfc18, p, 6);
        }
        go(ST_BAUD);
        break;
    case ST_BAUD:
        if (!cmd_done) {
            if (t - st_t > 1000) { cmd_wait = 0; kprintf("[BT] staying at 115200 baud\n"); go(ST_CONFIG); }
            return;
        }
        cmd_done = 0;
        if (!cmd_status) { spin_us(1000); uart_baud(BAUD_FAST); spin_us(5000); kprintf("[BT] %u baud\n", BAUD_FAST); }
        go(ST_CONFIG);
        break;
    case ST_CONFIG: {
#if !defined(AGA_PI5) && !defined(BM_FAT_HOST_TEST)
        uint32_t cr = ur(U_CR);
        kprintf("[BT] UART hardware flow control RTS=%u CTS=%u CR=%04x\n",
                (cr >> 14) & 1u, (cr >> 15) & 1u, cr);
#endif
#ifdef AGA_PI5
        {   /* the patch brings an address that every Pi 500 would share */
            const uint8_t *own = pi500_bt_addr();
            if (own) cmd(0xfc01, own, 6);
            kprintf("[BT] Pi 500: own address %s\n", own ? "from the device tree" : "not in the device tree");
        }
#endif
        cmd0(0x1009);                              /* BD_ADDR */
        cmd0(0x1005);                              /* buffer sizes */
        uint8_t ev[8] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x3f };
        cmd(0x0c01, ev, 8);                        /* every event */
        uint8_t one = 1; cmd(0x0c56, &one, 1);     /* Secure Simple Pairing */
        uint8_t im = 2; cmd(0x0c45, &im, 1);       /* inquiry with names (EIR) */
        uint8_t cod[3] = { 0x0c, 0x01, 0x00 };     /* computer, laptop */
        cmd(0x0c24, cod, 3);
        uint8_t lp[2] = { 0x05, 0x00 };            /* role switch + sniff */
        cmd(0x080f, lp, 2);
        uint8_t se = 0x02; cmd(0x0c1a, &se, 1);    /* page scan: paired pads may come back */
        le_start();                                /* v1.85: Bluetooth LE besides */
        go(ST_READY);
        break;
    }
    case ST_READY: {
        static int said;
        if (!said && qh == qt && !cmd_wait) {
            said = 1;
            char a[20]; addr_text(a, bdaddr);
            kprintf("[BT] ready: %s, address %s\n", chip, a);
        }
        if (bt_quiet(t)) { audio_watch(t); break; }
        le_service();
        back_watch(t);
        audio_watch(t);
        av_service();
        sw_watch(t);
#ifdef AGA_PI5
        rx_watch(t);
#endif
        if (scanning && t > scan_end + 2000) { le_search_end(); scanning = 0; }
        {   static uint32_t ov_said;
            if (rx_overrun != ov_said && t % 1000 < 20) { ov_said = rx_overrun; kprintf("[BT] receive overruns so far: %u, headers dropped %u\n", ov_said, rx_resync); } }
        if (name_busy && t - name_t > 12000u) name_done(name_addr, NULL);     /* never for ever */
        next_name_request();
        if (keys_dirty && !cmd_wait) { keys_dirty = 0; keys_save(); }
        bm_bt_menu_service();
        break;
    }
    default: break;
    }
}

/* ---- the menu (core 3 reads, core 2 acts on flags) ------------------------------ */

static volatile int req_scan, req_pair = -1, req_forget, req_audio_link;

/* v1.98: Bluetooth switched off in the menu while the radio runs: the search
   stops, everyone is hung up, and it listens for nobody. The radio itself keeps
   its power - after a cut it did not always come back (v1.10), and WLAN is in
   the same chip. Switched on again it listens as before. 1: off, nothing else to do */
static int bt_quiet(uint64_t t)
{
    static int quiet;
    static uint64_t last;
    if (bm_bt_enable) {
        if (!quiet) return 0;
        quiet = 0;
        uint8_t se = 0x02; cmd(0x0c1a, &se, 1);          /* paired pads may come back; LE: le_service */
        kprintf("[BT] switched on\n");
        say("bereit", "ready", -1);
        return 0;
    }
    if (!quiet) {
        quiet = 1; last = 0;
        req_scan = 0; req_pair = -1; req_audio_link = 0; nfound = 0; pick_t = 0; scan_audio = 0;
        if (scanning && !le_phase) cmd0(0x0402);         /* inquiry cancel */
        le_search_end(); scanning = 0;
        le_scan_set(0);
        uint8_t se = 0x00; cmd(0x0c1a, &se, 1);
        kprintf("[BT] switched off\n");
    }
    if (last && t - last < 1000) return 1;               /* again: one may have been just connecting */
    last = t;
    for (int i = 0; i < MAXCONN; i++) {
        conn_t *c = &conns[i];
        if (!c->used) continue;
        if (c->audio) {
            if (c->audio_phase != AP_CLOSE) audio_close(c, 0);
            continue;  /* audio_watch handles the close timeout */
        }
        if (c->handle == 0xffff) {
            if (c->le) cmd0(0x200e);
            else if (c->outgoing) cmd(0x0408, c->addr, 6);
        } else if (c->le) le_hangup(c, 0x13);
        else {
            uint8_t d[3] = { (uint8_t)c->handle, (uint8_t)(c->handle >> 8), 0x13 };
            cmd(0x0406, d, 3);
        }
    }
    return 1;
}

static int found_is_audio(int i)
{
    return i >= 0 && i < nfound && !found[i].le && ((found[i].cod >> 8) & 0x1f) == 0x04;
}
static void audio_pair_request(int i)
{
    if (!scan_audio || scanning || !found_is_audio(i)) return;
    if (name_busy) { say("Audio: bitte warten", "audio: wait for names", -1); return; }
    for (int j = 0; j < MAXCONN; j++) if (conns[j].used && (conns[j].audio || conns[j].handle == 0xffff)) {
        say("Audio: bitte warten", "audio: connection busy", -1); return;
    }
    lkey_t *k = key_find(found[i].addr);
    if ((k && k != &audio_key) || conn_by_addr(found[i].addr)) {
        say("Audio: Controller-Adresse", "audio: controller address", -1); return;
    }
    conn_t *c = conn_new(found[i].addr);
    if (!c) { say("Audio: keine freien Plaetze", "audio: no free slot", -1); return; }
    c->audio = c->outgoing = 1;
    c->audio_phase = AP_CONNECT; c->audio_t = now_ms();
    found[i].audio_result = BT_AUDIO_BUSY;
    uint8_t p[13];
    memcpy(p, c->addr, 6);
    p[6] = 0x18; p[7] = 0xcc; p[8] = found[i].psrm; p[9] = 0;
    p[10] = (uint8_t)found[i].clkoff; p[11] = (uint8_t)((found[i].clkoff >> 8) | 0x80);
    p[12] = 1;
    cmd(0x0405, p, 13);
    kprintf("[BT] audio pairing with %s\n", c->name);
    say("Audio koppelt...", "audio pairing...", -1);
}
static void audio_link_request(void)
{
    if (av.owner && av.owner->used && av.owner->audio) {
        audio_off = 1;
        if (av.owner->audio_phase != AP_CLOSE) audio_close(av.owner, 1);
        return;
    }
    audio_off = 0; audio_calls = 0;
    if (!audio_key_valid || scanning || name_busy) return;
    /* Do not race an earlier pairing/page or evict a live controller. */
    for (int i = 0; i < MAXCONN; i++) if (conns[i].used &&
        (conns[i].audio || conns[i].handle == 0xffff || !memcmp(conns[i].addr, audio_key.addr, 6))) {
        say("Audio: bitte warten", "audio: connection busy", -1); return;
    }
    conn_t *c = conn_new(audio_key.addr);
    if (!c) { say("Audio: keine freien Plaetze", "audio: no free slot", -1); return; }
    memset(&av, 0, sizeof av); av.owner = c;
    audio_link_state = BT_LINK_CONNECTING;
    c->audio = 1; c->outgoing = 0; c->audio_phase = AP_LISTEN; c->audio_t = now_ms();
    audio_result_set(c->addr, BT_AUDIO_BUSY);
    kprintf("[BT] audio ACL: listening for %s for %u ms (menu armed)\n", c->name, AUDIO_ACL_LISTEN_MS);
    say("Audio verbindet", "audio connecting", -1);
}
static void bm_bt_menu_service(void)
{
    if (st != ST_READY) return;
    if (req_audio_link) { req_audio_link = 0; audio_link_request(); }
    if (req_scan) {
        for (int i = 0; i < MAXCONN; i++) if (conns[i].used && conns[i].audio &&
            !(av.owner == &conns[i] && av.phase == AV_READY)) {
            req_scan = 0; scanning = 0; say("Audio: bitte warten", "audio: connection busy", -1); break;
        }
    }
    if (req_scan) {
        scan_audio = req_scan == 2;
        req_scan = 0;
        nfound = 0;
        le_search_end(); le_scan_set(0);
        uint8_t p[5] = { 0x33, 0x8b, 0x9e, 8, 0 };   /* GIAC, 8 x 1.28 s */
        cmd(0x0401, p, 5);
        scanning = 1; scan_end = now_ms() + 10240;
        kprintf("[BT] searching%s\n", scan_audio ? " for audio devices" : "");
        say("sucht", "searching", -1);
    }
    if (req_pair >= 0) {
        int i = req_pair; req_pair = -1;
        /* The two requests are deliberately distinct even if a menu row
           changed while the selection travelled to core 2. */
        if (i >= MAXDEV) { audio_pair_request(i - MAXDEV); return; }
        if (scan_audio || found_is_audio(i)) return;
        for (int j = 0; j < MAXCONN; j++) if (conns[j].used && conns[j].audio && conns[j].handle == 0xffff) {
            say("Audio: bitte warten", "audio: connection busy", -1); return;
        }
        if (i < nfound && key_find(found[i].addr) == &audio_key) return;
        static uint64_t pair_t;
        int busy = 0;
        for (int k = 0; k < MAXCONN; k++) if (conns[k].used && conns[k].outgoing && conns[k].handle == 0xffff) busy = 1;
        if (busy && now_ms() - pair_t < 15000) i = nfound;       /* one at a time: the first is still connecting */
        else if (busy) for (int k = 0; k < MAXCONN; k++) if (conns[k].used && conns[k].outgoing && conns[k].handle == 0xffff) conns[k].used = 0;
        pair_t = now_ms();
        if (i < nfound) {
            memcpy(pick_addr, found[i].addr, 6); pick_t = now_ms();
            if (scanning && le_phase) { le_search_end(); scanning = 0; }
            else if (scanning) { cmd0(0x0402); scanning = 0; }     /* inquiry cancel */
            if (found[i].le) {                        /* v1.85 */
                conn_t *o = NULL;
                for (int k = 0; k < MAXCONN; k++) if (conns[k].used && conns[k].le && !memcmp(conns[k].addr, found[i].addr, 6)) o = &conns[k];
                if (o && o->handle != 0xffff) say("schon verbunden", "already connected", -1);
#ifdef AGA_PI5
                else if (full()) say_full(found[i].name[0] ? found[i].name : "controller");
#endif
                else if (le_connect(found[i].addr, found[i].atype, found[i].name, 1)) say("verbindet...", "connecting...", -1);
                else say("jetzt nicht: noch einmal", "not now: try again", -1);
                return;
            }
            conn_t *c = conn_new(found[i].addr);
            if (c && c->handle != 0xffff) {            /* v1.12: still connected - just pair (was: 0405 status 0b) */
                c->outgoing = 1; c->auth_retried = 0; c->in_t = 0;
                auth_start(c);
                kprintf("[BT] pairing with \"%s\" (already connected)\n", c->name);
                say("verbindet...", "connecting...", -1);
            } else if (c) {
                c->outgoing = 1;
                memcpy(c->name, found[i].name, sizeof c->name);
                uint8_t p[13];
                memcpy(p, found[i].addr, 6);
                p[6] = 0x18; p[7] = 0xcc;              /* DM1..DH5 */
                p[8] = found[i].psrm; p[9] = 0;
                p[10] = (uint8_t)found[i].clkoff; p[11] = (uint8_t)((found[i].clkoff >> 8) | 0x80);
                p[12] = 1;                             /* role switch allowed */
                cmd(0x0405, p, 13);
                kprintf("[BT] pairing with \"%s\"\n", c->name);
                say("verbindet...", "connecting...", -1);
            }
#ifdef AGA_PI5
            else say_full(found[i].name[0] ? found[i].name : "controller");
#endif
        }
    }
    if (req_forget) {
        req_forget = 0;
        nkeys = 0; keys_dirty = 1;
        audio_key_valid = audio_key_saved = 0;
        memset(&audio_key, 0, sizeof audio_key);
        for (int i = 0; i < MAXCONN; i++) if (conns[i].used && conns[i].audio) audio_close(&conns[i], 0);
        for (int i = 0; i < nfound; i++) found[i].audio_result = BT_AUDIO_IDLE;
        uint8_t p[7] = { 0, 0, 0, 0, 0, 0, 1 };      /* delete every stored key in the radio too */
        cmd(0x0c12, p, 7);
        /* v1.83 (issue #56): and those connected are let go */
        known_n = 0; pick_t = 0;
        if (le_pending()) cmd0(0x200e);
        for (int i = 0; i < MAXCONN; i++) if (conns[i].used && !conns[i].audio && conns[i].handle != 0xffff) {
            uint8_t d[3] = { (uint8_t)conns[i].handle, (uint8_t)(conns[i].handle >> 8), 0x13 };
            cmd(0x0406, d, 3);
        }
        kprintf("[BT] every pairing removed\n");
        say("Kopplungen entfernt", "pairings removed", -1);
    }
}

/* text for the menu row: what Bluetooth is doing */
void bm_bt_status(char *o, int en)
{
    const char *s;
    switch (bm_bt_enable ? st : -1) {
    case -1:       s = en ? "off" : "aus"; break;
    case ST_FAIL:  s = fail_why; break;
    case ST_READY: {
#ifdef AGA_PI5
        if (full_t > now_ms()) { s = en ? "only one controller" : "nur ein Controller"; break; }
#endif
        int nc = 0;
        for (int i = 0; i < MAXCONN; i++) if (conns[i].used && !conns[i].audio && conns[i].handle != 0xffff && !(conns[i].le && les[i].g != G_RUN)) nc++;   /* v1.86: LE only when it is ready */
        if (nc) {
            for (int i = 0; i < MAXCONN; i++) if (conns[i].used && !conns[i].audio && conns[i].handle != 0xffff && !(conns[i].le && les[i].g != G_RUN)) {
                const char *n = conns[i].name[0] ? conns[i].name : "?";
                const char *p = en ? "connected: " : "verbunden: ";
                while (*p) *o++ = *p++;
                for (int k = 0; n[k] && k < 20; k++) *o++ = n[k];
                *o = 0;
                return;
            }
        }
        s = (en ? msg_en : msg_de)[0] ? (en ? msg_en : msg_de) : (en ? "ready" : "bereit");
        break;
    }
    default: s = en ? "starting" : "startet"; break;
    }
    while (*s) *o++ = *s++;
    *o = 0;
}
/* v1.72: how many controllers are connected, for F11 -> Controller */
int  bm_bt_pads(void) { int n = 0; for (int i = 0; st == ST_READY && i < MAXCONN; i++) n += conns[i].used && !conns[i].audio && conns[i].handle != 0xffff && !(conns[i].le && les[i].g != G_RUN); return n; }
int  bm_bt_ready(void) { return st == ST_READY && bm_bt_enable; }
int  bm_bt_scanning(void) { return scanning; }
int  bm_bt_scan_left(void) { uint64_t t = now_ms(); return scanning && scan_end > t ? (int)((scan_end - t + 999) / 1000) : 0; }
int  bm_bt_found(void) { return nfound; }
int  bm_bt_found_audio(int i) { return found_is_audio(i); }
int  bm_bt_found_audio_state(int i)
{
    if (!found_is_audio(i)) return BT_AUDIO_IDLE;
    int r = found[i].audio_result;
    if (r != BT_AUDIO_IDLE) return r;
    if (audio_key_valid && !memcmp(audio_key.addr, found[i].addr, 6))
        return audio_key_saved ? BT_AUDIO_SAVED : BT_AUDIO_UNSAVED;
    return BT_AUDIO_IDLE;
}
const char *bm_bt_found_name(int i)
{
    static char a[4][20];
    if (i < 0 || i >= nfound) return "";
    if (found[i].le && !name_ok(found[i].name)) return "Bluetooth LE";
    if (found[i].name[0]) return found[i].name;
    if (i < 4) { addr_text(a[i], found[i].addr); return a[i]; }   /* the name is still being asked */
    return "?";
}
int  bm_bt_paired(void) { return nkeys + audio_key_valid; }
static void bt_scan_request(int mode)
{
    if (!bm_bt_ready()) return;
    req_scan = mode; scanning = 1; scan_end = now_ms() + 10240;
}
void bm_bt_scan(void) { bt_scan_request(1); }
void bm_bt_scan_audio(void) { bt_scan_request(2); }
void bm_bt_pair(int i) { if (i >= 0 && i < MAXDEV) req_pair = i; }
void bm_bt_pair_audio(int i) { if (i >= 0 && i < MAXDEV) req_pair = MAXDEV + i; }
int bm_bt_audio_link_state(void)
{
    if (!bm_bt_ready()) return BT_LINK_OFF;
    int r = audio_link_state;
    if (r != BT_LINK_IDLE && r != BT_LINK_FAILED) return r;
    if (!audio_key_valid) return BT_LINK_NO_BOND;
    return r;
}
void bm_bt_audio_toggle(void) { if (bm_bt_ready()) req_audio_link = 1; }
void bm_bt_forget(void) { req_forget = 1; }
