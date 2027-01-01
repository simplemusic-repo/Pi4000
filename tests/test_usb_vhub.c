/* The hub that pi4000usb.device makes up for the Amiga's USB stack
 * (tools/usbpass/vhub.h): what it answers, and whether a stack always ends up
 * knowing which device is in which port, also when they are changed just while
 * it looks. Two kinds of stack: one that compares only "connected" (older
 * Poseidon), one that looks at "enabled" too (Neptune 6.5). */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../tools/usbpass/vhub.h"

static struct vhub H;
static struct usbp_port K[USBP_PORTS];                /* the kernel's list */
static uint8_t B[300];

static int ask(int type, int req, int value, int index, int length)
{
    const uint8_t s[8] = { (uint8_t)type, (uint8_t)req, (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)index, (uint8_t)(index >> 8), (uint8_t)length, (uint8_t)(length >> 8) };
    memset(B, 0xee, sizeof B);
    const int n = vhub_control(&H, s, B, (uint32_t)length);
    assert(n <= length && B[n < 0 ? 0 : n] == 0xee);
    return n;
}
static uint32_t status(int port) { assert(ask(0xa3, 0, 0, port, 4) == 4); return B[0] | B[1] << 8 | B[2] << 16 | (uint32_t)B[3] << 24; }
static void set(int port, int feature)               /* a reset is over at once */
{
    assert(!ask(0x23, 3, feature, port, 0));
    if (feature == 4 && H.fresh) { assert(H.fresh == 1u << (port - 1)); H.fresh = 0; vhub_reset_done(&H, (uint32_t)port, H.port[port - 1].resets, 1); }
}
static void clear(int port, int feature) { assert(!ask(0x23, 1, feature, port, 0)); }
static uint32_t changed(void) { uint8_t b[2] = { 0, 0 }; const int n = vhub_changes(&H, b, 2); assert(n == 0 || n == 2); assert(!!n == !!(b[0] | b[1])); return b[0] | (uint32_t)b[1] << 8; }
static void plug(int port, int speed) { K[port - 1].connected = 1; K[port - 1].speed = (uint32_t)speed; K[port - 1].arrival++; vhub_sync(&H, K); }
static void pull(int port) { K[port - 1].connected = 0; vhub_sync(&H, K); }
static void start(void) { memset(&H, 0, sizeof H); memset(K, 0, sizeof K); }
static void power(void) { assert(!ask(0, 5, 9, 0, 0) && !ask(0, 9, 1, 0, 0)); for (int p = 1; p <= (int)USBP_PORTS; p++) set(p, 8); }

static void answers(void)
{
    start();
    assert(vhub_is(&H, 0) && !vhub_is(&H, 9));
    assert(ask(0x80, 6, 0x100, 0, 8) == 8 && B[0] == 18 && B[7] == 64);
    assert(ask(0x80, 6, 0x100, 0, 18) == 18 && B[4] == 9 && B[17] == 1);
    assert(!ask(0, 5, 9, 0, 0) && vhub_is(&H, 9) && !vhub_is(&H, 0));
    assert(ask(0x80, 6, 0x200, 0, 9) == 9); const int total = B[2] | B[3] << 8;
    assert(ask(0x80, 6, 0x200, 0, 255) == total);
    int at = 0, endpoints = 0; while (at < total) { assert(B[at]); endpoints += B[at + 1] == 5; if (B[at + 1] == 5) assert(B[at + 2] == 0x81 && B[at + 3] == 3 && B[at + 4] == 2); at += B[at]; }
    assert(at == total && endpoints == 1);
    assert(ask(0x80, 6, 0x300, 0, 255) == 4);
    for (int i = 1; i <= 2; i++) { const int n = ask(0x80, 6, 0x300 + i, 0x409, 255); assert(n == B[0] && B[1] == 3); for (int k = 2; k < n; k += 2) assert(B[k] >= ' ' && !B[k + 1]); }
    assert(ask(0x80, 6, 0x303, 0x409, 255) < 0 && ask(0x80, 6, 0x600, 0, 10) < 0 && ask(0x80, 6, 0xf00, 0, 5) < 0);
    assert(ask(0xa0, 6, 0x2900, 0, 1) == 1 && B[0] == 11); assert(ask(0xa0, 6, 0x2900, 0, 11) == 11 && B[2] == USBP_PORTS);
    assert(ask(0x80, 8, 0, 0, 1) == 1 && !B[0]); assert(!ask(0, 9, 1, 0, 0) && ask(0x80, 8, 0, 0, 1) == 1 && B[0] == 1); assert(ask(0, 9, 2, 0, 0) < 0);
    assert(ask(0x80, 0, 0, 0, 2) == 2 && B[0] == 1 && ask(0xa0, 0, 0, 0, 4) == 4 && !(B[0] | B[1] | B[2] | B[3]));
    assert(ask(0xa3, 0, 0, 0, 4) < 0 && ask(0xa3, 0, 0, USBP_PORTS + 1, 4) < 0 && ask(0x23, 3, 8, 0, 0) < 0 && ask(0x23, 3, 8, 200, 0) < 0 && ask(0x23, 3, 99, 1, 0) < 0 && ask(0x23, 1, 15, 1, 0) < 0 && ask(0x23, 1, 21, 1, 0) < 0 && ask(0xc0, 0x33, 0, 0, 9) < 0);
    { const uint8_t q[8] = { 0x80, 6, 0, 1, 0, 0, 18, 0 }, r[8] = { 0x80, 6, 0, 1, 0, 0, 8, 0 };       /* wLength and the stack's memory differ */
      memset(B, 0xee, sizeof B); assert(vhub_control(&H, q, B, 5) == 5 && B[5] == 0xee); assert(vhub_control(&H, r, B, 200) == 8 && B[8] == 0xee); }
    vhub_reset(&H); assert(vhub_is(&H, 0));
    for (int i = 0; i < 2000000; i++) {               /* nonsense: no more than was asked for, nothing beside it */
        const int n = rand() % 70; (void)ask(rand() % 256, rand() % 13, rand() % 3 ? rand() % 24 : rand() % 65536, rand() % 20, n);
        for (int p = 0; p < (int)USBP_PORTS; p++) assert(!(H.port[p].shown && !(H.port[p].status & VHUB_POWER)));
    }
}

static void one_port(void)
{
    start(); K[1].arrival = 6; plug(2, USBP_LOW); assert(!changed()); power();
    assert(changed() == 1u << 2 && status(2) == ((1u << 16) | 0x301) && status(1) == 0x100);
    clear(2, 16); assert(!changed() && status(2) == 0x301); set(2, 4); assert(status(2) == ((16u << 16) | 0x303) && H.reset_port == 2); clear(2, 20); assert(!changed());
    assert(vhub_find(&H, 0) == 2 && !vhub_find(&H, 30) && vhub_set_address(&H, 2, 0) < 0 && vhub_set_address(&H, 2, 9) < 0 && vhub_set_address(&H, 2, 128) < 0);
    assert(!vhub_set_address(&H, 2, 30) && !vhub_find(&H, 0) && vhub_find(&H, 30) == 2);
    assert(!ask(0x23, 3, 4, 2, 0) && status(2) == 0x311 && !vhub_find(&H, 30) && !vhub_find(&H, 0)); const int k = H.port[1].resets;       /* a reset takes its time */
    vhub_reset_done(&H, 2, (uint32_t)k - 1, 1); assert(status(2) == 0x311); assert(!ask(0x23, 3, 4, 2, 0) && H.port[1].resets == k);
    vhub_reset_done(&H, 2, (uint32_t)k, 0); assert(status(2) == 0x311 && !changed() && !vhub_find(&H, 0));                          /* it did not answer */
    assert(!ask(0x23, 3, 4, 2, 0) && H.port[1].resets == k + 1 && status(2) == 0x311); assert(!ask(0x23, 3, 4, 2, 0) && H.port[1].resets == k + 1);      /* once more, not twice */
    vhub_reset_done(&H, 2, (uint32_t)k, 1); assert(status(2) == 0x311); vhub_reset_done(&H, 2, (uint32_t)k + 1, 1); assert(status(2) == ((16u << 16) | 0x303)); clear(2, 20); H.fresh = 0;
    set(1, 4); assert(status(1) == 0x100 && H.reset_port == 2);                    /* nothing there to reset */
    set(2, 2); assert(status(2) == 0x307); clear(2, 2); assert(status(2) == ((4u << 16) | 0x303)); clear(2, 18);
    clear(2, 1); assert(status(2) == 0x301);
    pull(2); assert(status(2) == ((1u << 16) | 0x100)); plug(2, USBP_HIGH);
    assert(status(2) == ((1u << 16) | 0x100) && "not before the stack knows that the old one is gone");
    clear(2, 16); assert(status(2) == ((1u << 16) | 0x501)); clear(2, 16); assert(status(2) == 0x501 && !changed());
    plug(2, USBP_FULL); assert(status(2) == ((1u << 16) | 0x100)); clear(2, 16); assert(status(2) == ((1u << 16) | 0x101));     /* another one between two looks */
    clear(2, 8); assert(status(2) == ((1u << 16) | 0)); clear(2, 16); set(2, 8); assert(status(2) == ((1u << 16) | 0x101));
    pull(2); clear(2, 16); assert(status(2) == ((1u << 16) | 0x100) && "not read yet"); clear(2, 16); assert(status(2) == 0x100);
    plug(5, USBP_LOW); plug(6, USBP_LOW); set(5, 4); assert(vhub_find(&H, 0) == 5); set(6, 4); assert(vhub_find(&H, 0) == 6);       /* two without an address: the last one */
    assert(!vhub_set_address(&H, 6, 40) && !vhub_find(&H, 0) && !vhub_set_address(&H, 5, 40) && vhub_find(&H, 40) == 5 && "one address, one device");
    clear(5, 1); assert(!vhub_find(&H, 40)); K[4].connected = K[5].connected = 0; vhub_sync(&H, K); for (int p = 5; p < 7; p++) { status(p); for (int f = 16; f < 21; f++) clear(p, f); }
    plug(2, USBP_FULL); plug(12, USBP_FULL); assert(changed() == (1u << 2 | 1u << 12));
    H.configured = 0; assert(!changed());
}

/* ---- two stacks ---------------------------------------------------------- */
static uint32_t knows[USBP_PORTS + 1];                /* the arrival the stack has set up, 0: none */
static int often;
static void meanwhile(int port)                       /* between two of the stack's requests */
{
    if (rand() % 100 >= often) return;
    if (!K[port - 1].connected) plug(port, 1 + rand() % 3); else { pull(port); if (rand() & 1) plug(port, 1 + rand() % 3); }
}
static uint32_t look(int port) { meanwhile(port); const uint32_t s = status(port); meanwhile(port); return s; }
static void seen_all(int port) { for (int f = 16; f <= 20; f++) { meanwhile(port); clear(port, f); } }
static uint32_t set_up(int port)                      /* nConfigurePort(): the device that answers at address 0 */
{
    if (!(look(port) & 1)) return 0;
    for (int again = 0; again < 3; again++) {
        set(port, 4);
        if ((look(port) & 0x103) != 0x103) continue;
        seen_all(port);
        /* its descriptors: the driver refuses them if the port is not the one of the reset any more */
        meanwhile(port);
        if (H.reset_port == port && (H.port[port - 1].status & VHUB_ENABLE) && H.port[port - 1].shown == H.port[port - 1].there) return H.port[port - 1].there;
    }
    clear(port, 1); seen_all(port);
    return 0;
}
static void neptune(int port)                         /* nTakePortChange(), nHubTask() */
{
    uint32_t s = look(port); const uint32_t ch = s >> 16;
    seen_all(port);
    if (!(ch & 1)) return;
    s = look(port);
    if (knows[port] && (s & 3) != 3) knows[port] = 0;
    if (s & 1 && !knows[port]) knows[port] = set_up(port);
}
static void poseidon(int port)                        /* only "connected" counts */
{
    const uint32_t s = look(port);
    seen_all(port);
    if (!(s >> 16 & 1)) return;
    if (!(s & 1)) knows[port] = 0;
    else if (!knows[port]) knows[port] = set_up(port);
}
static void stack(void (*task)(int))
{
    int same = 0;
    for (int round = 0; round < 40000; round++) {
        start(); memset(knows, 0, sizeof knows); often = 0;
        const int port = 1 + rand() % (int)USBP_PORTS;
        if (rand() & 1) plug(port, USBP_FULL);
        power(); often = rand() % 60; knows[port] = set_up(port);
        for (int i = 0; i < 12; i++) { meanwhile(port); if (changed() & 1u << port) task(port); }
        often = 0; for (int i = 0; i < 6; i++) if (changed() & 1u << port) task(port);
        assert(!changed());                           /* it comes to rest ... */
        assert(knows[port] == (K[port - 1].connected ? K[port - 1].arrival : 0) && "... and knows what is there");
        same += knows[port] != 0;
    }
    assert(same > 10000 && same < 35000);
}

int main(void)
{
    srand(4000);
    answers(); one_port(); stack(neptune); stack(poseidon);
    puts("the Amiga's USB hub: ok");
    return 0;
}
