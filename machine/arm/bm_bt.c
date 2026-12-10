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
 *   HCI        commands one at a time, events, ACL with the radio's credits.
 *   pairing    Secure Simple Pairing, "just works": the radio does the
 *              cryptography, we answer its questions and keep the link key
 *              (amiga/bluetooth.txt), so the controller comes back by itself.
 *   L2CAP      basic mode, signalling, two channels per device: HID control
 *              (PSM 0x11) and HID interrupt (PSM 0x13).
 *   HID        input reports of PS4 pads (0x01 / 0x11) and Switch Pro pads
 *              (0x3F / 0x30), with their clones; anything else is logged.
 *
 * Runs on core 2 from bm_bt_service(), never blocking for long: a state
 * machine plus the receive FIFO, which RTS/CTS keeps from overflowing.
 */
#include <stdint.h>
#include <string.h>
#include <support.h>
#include "bm_fat.h"
extern int bm_sys_dir(void);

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

#define BT_ON_GPIO 128u                     /* firmware expander line 0 */
#define BAUD_FAST  921600u

extern int aga_fw_gpio_set(uint32_t gpio, uint32_t state);
extern uint32_t aga_fw_clock(uint32_t id);
extern int aga_fw_gpio_out(uint32_t gpio, uint32_t state);
extern void emu68_serial_off(void);
extern void aga_virtual_joy_set(int port, uint16_t joydat, int fire);
extern void aga_virtual_pad_buttons(int port, uint32_t buttons);
extern void aga_virtual_pad_auto(int port, int held);
extern uint32_t bm_pad_map(uint32_t raw, int first, int *up, int *autof);
extern volatile int bm_pad_port1;

/* ---- registers, time ------------------------------------------------------ */

static inline uint32_t sw32(uint32_t v)
{
#ifdef __AARCH64EB__
    v = __builtin_bswap32(v);
#endif
    return v;
}
static inline uint32_t ur(uint32_t off) { return sw32(*(volatile uint32_t *)(UART0 + off)); }
static inline void uw(uint32_t off, uint32_t v) { *(volatile uint32_t *)(UART0 + off) = sw32(v); __asm__ volatile("dsb sy" ::: "memory"); }
static inline uint32_t gr(uint32_t off) { return sw32(*(volatile uint32_t *)(GPIO_BASE + off)); }
static inline void gw(uint32_t off, uint32_t v) { *(volatile uint32_t *)(GPIO_BASE + off) = sw32(v); __asm__ volatile("dsb sy" ::: "memory"); }

static uint64_t now_ms(void)
{
    uint64_t c, f;
    __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(c));
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return f ? c * 1000ull / f : c;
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
static uint32_t uart_clk;

volatile int bm_bt_enable = 1;        /* bm-amiga.ini bluetooth= (bm_cfg.c) */

#define MAXDEV 6
typedef struct {
    uint8_t  addr[6];
    uint8_t  psrm;
    uint16_t clkoff;
    uint32_t cod;
    char     name[32];
    int8_t   rssi;
} found_t;
static found_t found[MAXDEV];
static int nfound;
static int scanning;                  /* inquiry running */
static uint64_t scan_end;
static int name_req = -1;             /* found[] index whose name is being asked */

#define MAXKEY 8
typedef struct { uint8_t addr[6]; uint8_t key[16]; uint8_t type; char name[32]; } lkey_t;
static lkey_t keys[MAXKEY];
static int nkeys, keys_loaded, keys_dirty;

#define MAXCONN 4
enum { PAD_UNKNOWN, PAD_DS4, PAD_SWITCH };
typedef struct {
    int      used;
    uint16_t handle;
    uint8_t  addr[6];
    int      outgoing;                /* we paged it (pairing from the menu) */
    int      encrypted;
    int      auth_retried;            /* v1.12: an old link key was refused, paired anew once */
    uint16_t ctl_l, ctl_r, int_l, int_r;   /* local / remote CIDs */
    uint8_t  ctl_cfg, int_cfg;        /* bit 0: our config answered, bit 1: theirs answered */
    int      pad;
    int      hello;                   /* controller-specific start sent */
    uint32_t reports;
    uint8_t  sw_count;
    uint8_t  ds4_set;                 /* DS4: report rate and lamp sent */
    uint8_t  sw_full;                 /* Switch: times full mode (0x30) asked for */
    uint64_t sw_t;
    uint16_t crc_ok, crc_bad;         /* DS4 0x11: reports whose CRC-32 matched / did not */
    uint32_t want;                    /* buttons (bit 0-12) and directions (bit 16-19) it holds now */
    char     name[32];
} conn_t;
static conn_t conns[MAXCONN];

static int acl_mtu = 300, acl_credits = 4;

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

static int tx(const uint8_t *b, int n)
{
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
    bm_file_t f;
    static char t[2048];
    if (bm_fat_find("amiga/sys/bluetooth.txt", &f) || f.is_dir || f.size >= sizeof t) return;
    int n = bm_fat_read(&f, t, (uint32_t)f.size);
    if (n <= 0) return;
    t[n] = 0;
    char *p = t;
    while (*p && nkeys < MAXKEY) {
        char *l = p;
        while (*p && *p != '\n') p++;
        if (*p) *p++ = 0;
        /* AA:BB:CC:DD:EE:FF <32 hex key> <type> <name> */
        if (strlen(l) < 52) continue;
        lkey_t *k = &keys[nkeys];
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
        k->type = (uint8_t)hexv(s[33]);
        char *nm = s + 34;
        while (*nm == ' ') nm++;
        int j = 0;
        while (nm[j] && nm[j] != '\r' && j < 31) { k->name[j] = nm[j]; j++; }
        k->name[j] = 0;
        nkeys++;
    }
    kprintf("[BT] %d paired device(s) in amiga/bluetooth.txt\n", nkeys);
}

static void keys_save(void)
{
    static char t[2048];
    int n = 0;
    const char *hd = "# Pi4000 Bluetooth: gekoppelte Geraete (Adresse Schluessel Typ Name)\r\n";
    while (*hd) t[n++] = *hd++;
    for (int i = 0; i < nkeys; i++) {
        lkey_t *k = &keys[i];
        addr_text(t + n, k->addr); n += 17;
        t[n++] = ' ';
        for (int j = 0; j < 16; j++) { t[n++] = hexd[k->key[j] >> 4]; t[n++] = hexd[k->key[j] & 15]; }
        t[n++] = ' ';
        t[n++] = hexd[k->type & 15];
        t[n++] = ' ';
        for (int j = 0; k->name[j]; j++) t[n++] = k->name[j];
        t[n++] = '\r'; t[n++] = '\n';
    }
    bm_file_t f;
    if (bm_fat_find("amiga/sys/bluetooth.txt", &f) && (bm_sys_dir(), bm_fat_create("amiga/sys", "bluetooth.txt", 0, &f))) {
        kprintf("[BT] amiga/bluetooth.txt: cannot create\n");
        return;
    }
    if (bm_fat_rewrite(&f, t, (uint32_t)n)) kprintf("[BT] amiga/bluetooth.txt: cannot write\n");
}

static lkey_t *key_find(const uint8_t *a)
{
    for (int i = 0; i < nkeys; i++) if (!memcmp(keys[i].addr, a, 6)) return &keys[i];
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
        for (int j = 0; j < nfound; j++) if (!memcmp(found[j].addr, a, 6) && found[j].name[0])
            memcpy(conns[i].name, found[j].name, sizeof conns[i].name);
        return &conns[i];
    }
    return NULL;
}

static void acl_send(conn_t *c, uint16_t cid, const uint8_t *p, int n)
{
    if (!c || c->handle == 0xffff || n + 4 > acl_mtu) return;
    if (acl_credits <= 0) { kprintf("[BT] no ACL credits, packet dropped\n"); return; }
    uint8_t b[5 + 4 + 300];
    int len = n + 4;
    b[0] = 0x02;
    b[1] = (uint8_t)c->handle; b[2] = (uint8_t)((c->handle >> 8) & 0x0f) | 0x20;   /* PB = first, flushable */
    b[3] = (uint8_t)len; b[4] = (uint8_t)(len >> 8);
    b[5] = (uint8_t)n; b[6] = (uint8_t)(n >> 8);
    b[7] = (uint8_t)cid; b[8] = (uint8_t)(cid >> 8);
    memcpy(b + 9, p, (size_t)n);
    if (tx(b, 9 + n) == 0) acl_credits--;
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
    if (psm == 0x11) c->ctl_l = lc; else c->int_l = lc;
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

static void chan_ready(conn_t *c)
{
    if (c->outgoing && c->ctl_cfg == 3 && !c->int_l) l2_connect(c, 0x13);
    if (c->ctl_cfg == 3 && c->int_cfg == 3 && !c->hello) {
        c->hello = 1;
        kprintf("[BT] %s: HID channels open\n", c->name[0] ? c->name : "controller");
        say("Controller bereit", "controller ready", -1);
        pad_hello(c);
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
            uint16_t psm = (uint16_t)(d[0] | d[1] << 8), scid = (uint16_t)(d[2] | d[3] << 8);
            uint16_t lc = next_cid++;
            uint16_t res = 0;
            if (psm == 0x11) { c->ctl_l = lc; c->ctl_r = scid; c->ctl_cfg = 0; }
            else if (psm == 0x13) { c->int_l = lc; c->int_r = scid; c->int_cfg = 0; }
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
            if (res) { kprintf("[BT] L2CAP: refused (%d)\n", res); say("Kanal abgelehnt", "channel refused", res); break; }
            if (scid == c->ctl_l) { c->ctl_r = dcid; l2_config(c, dcid); }
            else if (scid == c->int_l) { c->int_r = dcid; l2_config(c, dcid); }
            break;
        }
        case 0x04: {                                 /* configuration request: take theirs */
            uint16_t dcid = (uint16_t)(d[0] | d[1] << 8);
            uint16_t rc = dcid == c->ctl_l ? c->ctl_r : dcid == c->int_l ? c->int_r : 0;
            uint8_t r[6] = { (uint8_t)rc, (uint8_t)(rc >> 8), 0, 0, 0, 0 };
            sig_send(c, 0x05, id, r, 6);
            if (dcid == c->ctl_l) c->ctl_cfg |= 2;
            else if (dcid == c->int_l) c->int_cfg |= 2;
            chan_ready(c);
            break;
        }
        case 0x05: {                                 /* configuration response */
            uint16_t scid = (uint16_t)(d[0] | d[1] << 8);
            if (scid == c->ctl_l) c->ctl_cfg |= 1;
            else if (scid == c->int_l) c->int_cfg |= 1;
            chan_ready(c);
            break;
        }
        case 0x06: {                                 /* disconnection request */
            uint8_t r[4] = { d[0], d[1], d[2], d[3] };
            sig_send(c, 0x07, id, r, 4);
            uint16_t dcid = (uint16_t)(d[0] | d[1] << 8);
            if (dcid == c->ctl_l) { c->ctl_l = c->ctl_r = 0; c->ctl_cfg = 0; }
            if (dcid == c->int_l) { c->int_l = c->int_r = 0; c->int_cfg = 0; }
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
    uint32_t l = bm_pad_map(raw, 1, &jump, &autof);
    if (jump) up = 1, down = 0;
    int p2 = bm_pad_port1 ? 0 : 1;               /* like the first USB pad */
    uint16_t joy = (uint16_t)((left ? 0x0200u : 0u) | ((left ^ up) ? 0x0100u : 0u) |
                              (right ? 0x0002u : 0u) | ((right ^ down) ? 0x0001u : 0u));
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

static void on_hid(conn_t *c, const uint8_t *p, int n)
{
    if (n < 2 || p[0] != 0xa1) return;           /* DATA | INPUT */
    uint8_t id = p[1];
    const uint8_t *r = p + 2;
    int m = n - 2;
    if (c->reports++ < 3) {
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

static void on_acl(const uint8_t *a, int n)
{
    if (n < 8) return;
    uint16_t h = (uint16_t)((a[0] | a[1] << 8) & 0x0fff);
    int pb = (a[1] >> 4) & 3;
    conn_t *c = conn_by_handle(h);
    if (!c || pb == 1) return;                    /* continuation fragments: not needed for pads */
    int len = a[4] | a[5] << 8;
    uint16_t cid = (uint16_t)(a[6] | a[7] << 8);
    const uint8_t *p = a + 8;
    if (len > n - 8) len = n - 8;
    if (cid == 0x0001) on_signal(c, p, len);
    else if (cid == c->int_l) on_hid(c, p, len);
    else if (cid == c->ctl_l) { /* control answers (DS4 feature report): nothing to do */ }
}

/* ---- events ------------------------------------------------------------------ */

static void found_add(const uint8_t *a, uint8_t psrm, uint32_t cod, uint16_t clk, int8_t rssi, const uint8_t *eir, int eirn)
{
    if (!scanning) return;                          /* old news, or bytes out of step */
    if (((cod >> 8) & 0x1f) != 0x05) {             /* not a peripheral (TVs, phones ...): not shown */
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

static void next_name_request(void)
{
    for (int i = 0; i < nfound; i++) if (!found[i].name[0]) {
        name_req = i;
        uint8_t p[10];
        memcpy(p, found[i].addr, 6);
        p[6] = found[i].psrm; p[7] = 0; p[8] = (uint8_t)found[i].clkoff; p[9] = (uint8_t)(found[i].clkoff >> 8);
        cmd(0x0419, p, 10);
        return;
    }
    name_req = -1;
}

static void auth_start(conn_t *c)
{
    uint8_t p[2] = { (uint8_t)c->handle, (uint8_t)(c->handle >> 8) };
    cmd(0x0411, p, 2);                            /* authentication requested */
}

static void on_event(const uint8_t *e, int n)
{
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
                if (op == 0x1005 && cmd_retn >= 7) {
                    acl_mtu = cmd_ret[0] | cmd_ret[1] << 8;
                    acl_credits = cmd_ret[3] | cmd_ret[4] << 8;
                    if (acl_mtu > 300) acl_mtu = 300;
                }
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
            if (op == 0x0405 && p[0]) {
                say("Verbinden abgelehnt", "connect refused", p[0]);
                for (int i = 0; i < MAXCONN; i++) if (conns[i].used && conns[i].outgoing && conns[i].handle == 0xffff) conns[i].used = 0;
            }
        }
        break;
    case 0x13: {                                  /* number of completed packets */
        int k = p[0];
        for (int i = 0; i < k; i++) acl_credits += p[1 + 4 * i + 2] | p[1 + 4 * i + 3] << 8;
        break;
    }
    case 0x01:                                    /* inquiry complete */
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
        if (name_req >= 0 && name_req < nfound) {
            found_t *f = &found[name_req];
            if (p[0] == 0) { int k = 0; while (k < 31 && p[7 + k]) { f->name[k] = (char)p[7 + k]; k++; } f->name[k] = 0; }
            if (!f->name[0]) { f->name[0] = '?'; f->name[1] = 0; }
            kprintf("[BT] name: \"%s\"\n", f->name);
        }
        next_name_request();
        break;
    case 0x04: {                                  /* connection request: a pad coming back */
        const uint8_t *a = p;
        uint8_t r[7];
        memcpy(r, a, 6); r[6] = 0x00;            /* we become master */
        char t[20]; addr_text(t, a);
        if (p[9] == 0x01 && conn_new(a)) { cmd(0x0409, r, 7); kprintf("[BT] %s wants to connect\n", t); }
        else { uint8_t rj[7]; memcpy(rj, a, 6); rj[6] = 0x0d; cmd(0x040a, rj, 7); }
        break;
    }
    case 0x03: {                                  /* connection complete */
        conn_t *c = conn_by_addr(p + 3);
        char t[20]; addr_text(t, p + 3);
        if (!c) break;
        if (p[0]) { kprintf("[BT] %s: connection failed (%02x)\n", t, p[0]); say("Verbindung fehlgeschlagen", "connection failed", p[0]); c->used = 0; break; }
        c->handle = (uint16_t)((p[1] | p[2] << 8) & 0x0fff);
        kprintf("[BT] %s connected\n", t);
        say(c->outgoing ? "verbunden, koppelt..." : "verbunden", c->outgoing ? "connected, pairing..." : "connected", -1);
        if (c->outgoing) auth_start(c);
        break;
    }
    case 0x05: {                                  /* disconnection complete */
        conn_t *c = conn_by_handle((uint16_t)((p[1] | p[2] << 8) & 0x0fff));
        if (c) {
            kprintf("[BT] %s: disconnected (%02x)\n", c->name[0] ? c->name : "controller", p[3]);
            c->used = 0;
            c->want = 0;
            if (pad_cur == c) pad_cur = 0;
            pad_out();
        }
        break;
    }
    case 0x17: {                                  /* link key request */
        lkey_t *k = key_find(p);
        if (k) { uint8_t r[22]; memcpy(r, p, 6); memcpy(r + 6, k->key, 16); cmd(0x040b, r, 22); }
        else cmd(0x040c, p, 6);
        break;
    }
    case 0x16: {                                  /* PIN code request (old pads): 0000 */
        uint8_t r[23];
        memset(r, 0, sizeof r);
        memcpy(r, p, 6); r[6] = 4; r[7] = r[8] = r[9] = r[10] = '0';
        cmd(0x040d, r, 23);
        break;
    }
    case 0x31: {                                  /* IO capability request */
        uint8_t r[9];
        memcpy(r, p, 6); r[6] = 0x03; r[7] = 0x00; r[8] = 0x04;   /* no input/output, no OOB, general bonding */
        cmd(0x042b, r, 9);
        break;
    }
    case 0x33: cmd(0x042c, p, 6); break;         /* user confirmation: just works */
    case 0x18: {                                  /* link key notification: keep it */
        lkey_t *k = key_find(p);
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
        if (!k->name[0]) { k->name[0] = '?'; k->name[1] = 0; }
        keys_dirty = 1;
        kprintf("[BT] paired: \"%s\"\n", k->name);
        say("gekoppelt", "paired", -1);
        break;
    }
    case 0x06: {                                  /* authentication complete */
        conn_t *c = conn_by_handle((uint16_t)((p[1] | p[2] << 8) & 0x0fff));
        if (!c) break;
        if (p[0]) {
            /* v1.12: 05 authentication failure / 06 key missing - the pad
               forgot us (paired elsewhere, reset): our stored key is stale.
               Drop it and pair anew once, Secure Simple Pairing as for a
               new pad. Else hang up, so the pad does not stay half-connected
               (blinking) while the menu says "connected". */
            lkey_t *k = key_find(c->addr);
            if ((p[0] == 0x05 || p[0] == 0x06) && k && !c->auth_retried) {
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
        conn_t *c = conn_by_handle((uint16_t)((p[1] | p[2] << 8) & 0x0fff));
        if (!c || p[0]) break;
        c->encrypted = p[3];
        if (c->outgoing && c->encrypted && !c->ctl_l) l2_connect(c, 0x11);
        break;
    }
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

static void bt_step(void);
/* core 2: one step, and a note in the log when one ever took long */
void bm_bt_service(void)
{
    uint64_t a = now_ms();
    bt_step();
    if (pad_shown) pad_out();                     /* held presses run out */
    uint64_t d = now_ms() - a;
    static uint64_t worst;
    if (d > 50 && d > worst) { worst = d; kprintf("[BT] one step took %u ms (state %d)\n", (unsigned)d, st); }
}

static void bt_step(void)
{
    if (!bm_bt_enable && st == ST_IDLE) return;
    if (st == ST_FAIL) return;
    if (st >= ST_RESET) { rx_poll(); cmd_pump(); }
    uint64_t t = now_ms();

    switch (st) {
    case ST_IDLE: {
        /* a few seconds after boot: the rest of the start comes first */
        static uint64_t t0;
        if (!t0) t0 = t;
        /* well after the start: the Amiga runs, USB and the boot code are
           done with the mailbox */
        if (t - t0 < 12000) return;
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
    case ST_VERSION:
        if (!cmd_done) {
            if (t - st_t > 1500) {
                if (++retries < 4) { go(ST_PWR_ON);   /* v1.10: radio stays on - a power cut left it without a version */ kprintf("[BT] no version - again (%d)\n", retries); }
                else fail("no version");
            }
            return;
        }
        cmd_done = 0;
        {
            uint16_t sub = cmd_retn >= 8 ? (uint16_t)(cmd_ret[6] | cmd_ret[7] << 8) : 0;
            const char *nm = fw_name(sub);
            int k = 0;
            const char *s = nm ? nm : "?";
            while (s[k] && k < 15) { chip[k] = s[k]; k++; }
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
        if (scanning && t > scan_end + 2000) scanning = 0;
        {   static uint32_t ov_said;
            if (rx_overrun != ov_said && t % 1000 < 20) { ov_said = rx_overrun; kprintf("[BT] receive overruns so far: %u, headers dropped %u\n", ov_said, rx_resync); } }
        if (keys_dirty && !cmd_wait) { keys_dirty = 0; keys_save(); }
        bm_bt_menu_service();
        break;
    }
    default: break;
    }
}

/* ---- the menu (core 3 reads, core 2 acts on flags) ------------------------------ */

static volatile int req_scan, req_pair = -1, req_forget;

static void bm_bt_menu_service(void)
{
    if (st != ST_READY) return;
    if (req_scan) {
        req_scan = 0;
        nfound = 0; name_req = -1;
        uint8_t p[5] = { 0x33, 0x8b, 0x9e, 8, 0 };   /* GIAC, 8 x 1.28 s */
        cmd(0x0401, p, 5);
        scanning = 1; scan_end = now_ms() + 10240;
        kprintf("[BT] searching\n");
        say("sucht", "searching", -1);
    }
    if (req_pair >= 0) {
        int i = req_pair; req_pair = -1;
        static uint64_t pair_t;
        int busy = 0;
        for (int k = 0; k < MAXCONN; k++) if (conns[k].used && conns[k].outgoing && conns[k].handle == 0xffff) busy = 1;
        if (busy && now_ms() - pair_t < 15000) i = nfound;       /* one at a time: the first is still connecting */
        else if (busy) for (int k = 0; k < MAXCONN; k++) if (conns[k].used && conns[k].outgoing && conns[k].handle == 0xffff) conns[k].used = 0;
        pair_t = now_ms();
        if (i < nfound) {
            if (scanning) { cmd0(0x0402); scanning = 0; }     /* inquiry cancel */
            conn_t *c = conn_new(found[i].addr);
            if (c && c->handle != 0xffff) {            /* v1.12: still connected - just pair (was: 0405 status 0b) */
                c->outgoing = 1; c->auth_retried = 0;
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
        }
    }
    if (req_forget) {
        req_forget = 0;
        nkeys = 0; keys_dirty = 1;
        uint8_t p[7] = { 0, 0, 0, 0, 0, 0, 1 };      /* delete every stored key in the radio too */
        cmd(0x0c12, p, 7);
    }
}

/* text for the menu row: what Bluetooth is doing */
void bm_bt_status(char *o, int en)
{
    const char *s;
    switch (st) {
    case ST_IDLE:  s = bm_bt_enable ? (en ? "starting" : "startet") : (en ? "off" : "aus"); break;
    case ST_FAIL:  s = fail_why; break;
    case ST_READY: {
        int nc = 0;
        for (int i = 0; i < MAXCONN; i++) if (conns[i].used && conns[i].handle != 0xffff) nc++;
        if (nc) {
            for (int i = 0; i < MAXCONN; i++) if (conns[i].used && conns[i].handle != 0xffff) {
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
int  bm_bt_ready(void) { return st == ST_READY; }
int  bm_bt_scanning(void) { return scanning; }
int  bm_bt_scan_left(void) { uint64_t t = now_ms(); return scanning && scan_end > t ? (int)((scan_end - t + 999) / 1000) : 0; }
int  bm_bt_found(void) { return nfound; }
const char *bm_bt_found_name(int i)
{
    static char a[4][20];
    if (i < 0 || i >= nfound) return "";
    if (found[i].name[0]) return found[i].name;
    if (i < 4) { addr_text(a[i], found[i].addr); return a[i]; }   /* the name is still being asked */
    return "?";
}
int  bm_bt_paired(void) { return nkeys; }
void bm_bt_scan(void) { if (st != ST_READY) return; req_scan = 1; scanning = 1; scan_end = now_ms() + 10240; }
void bm_bt_pair(int i) { req_pair = i; }
void bm_bt_forget(void) { req_forget = 1; }
