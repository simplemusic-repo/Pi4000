/* Pi4000: which of the Pi's USB sockets belong to the Amiga. Plain C, no
 * hardware: tests/test_usbown.c.
 *
 * bm-amiga.ini names them: usbamiga=3,4 - or off. A socket is known by where
 * it hangs on the USB controller: a port of the hub on the board (Pi 3 and 4).
 * The USB 3 side of a Pi 4's blue one is a second place, a root port of its
 * own. What hangs behind a hub belongs to the socket the hub is in.
 *
 * "eth" is the Ethernet chip of a board that has it on USB (Pi 3B).
 *
 * In a mask bit 0 is socket 1; the Ethernet chip comes behind the sockets.
 *
 * SPDX-License-Identifier: MIT */
#ifndef BM_USBOWN_H
#define BM_USBOWN_H
#include <stdint.h>

#define USBOWN_MAX  8            /* sockets a setting can name */
#define USBOWN_ETH  (USBOWN_MAX + 1)                 /* the Ethernet chip, as if it were a socket */
#define USBOWN_ETH_BIT (1u << (USBOWN_ETH - 1))
#define USBOWN_TEXT 20           /* "1,2,3,4,5,6,7,8,eth" and its end */

struct usbown_socket {
    uint8_t root2, hub;          /* USB 2: the root port of the hub on the board, the port of that hub */
    uint8_t root3;               /* USB 3: the root port; 0: a USB 2 socket */
};

/* The setting's text. Anything but numbers of sockets and "eth", with commas or spaces
   between them, gives no socket at all: a typing error takes no keyboard away. */
static inline uint32_t usbown_parse(const char *s)
{
    uint32_t mask = 0;
    while (*s) {
        if (*s == ',' || *s == ' ' || *s == '\t') { s++; continue; }
        if ((s[0] | 32) == 'e' && (s[1] | 32) == 't' && (s[2] | 32) == 'h') { mask |= USBOWN_ETH_BIT; s += 3; }
        else if (*s < '1' || *s > '0' + USBOWN_MAX) return 0;
        else mask |= 1u << (*s++ - '1');
        if (*s && *s != ',' && *s != ' ' && *s != '\t') return 0;    /* "34" is no socket */
    }
    return mask;
}

static inline void usbown_text(uint32_t mask, char out[USBOWN_TEXT])
{
    char *p = out;
    for (int i = 0; i < USBOWN_MAX; i++)
        if (mask >> i & 1u) {
            if (p != out) *p++ = ',';
            *p++ = (char)('1' + i);
        }
    if (mask & USBOWN_ETH_BIT) {
        if (p != out) *p++ = ',';
        *p++ = 'e'; *p++ = 't'; *p++ = 'h';
    }
    if (p == out) { *p++ = 'o'; *p++ = 'f'; *p++ = 'f'; }
    *p = 0;
}

/* The sockets of it that a board with n of them can give. The Ethernet chip is
   no socket: it is not in the answer and does not count for keep. keep: one has to stay with Pi4000,
   for a keyboard (a Pi 400 has its own) - then that is socket 1. */
static inline uint32_t usbown_limit(uint32_t mask, int n, int keep)
{
    uint32_t all = n < 1 ? 0u : (1u << (n < USBOWN_MAX ? n : USBOWN_MAX)) - 1u;
    mask &= all;
    if (keep && mask == all) mask &= ~1u;
    return mask;
}

/* The socket (1 ...) of a device: its root port, its route through the hubs
   (4 bits each, the hub on the board lowest) and how many hubs that are.
   0: in none of them - the hub on the board itself, a Pi 400's keyboard. */
static inline int usbown_socket(const struct usbown_socket *t, int n, int rport, uint32_t route, int depth)
{
    for (int i = 0; i < n; i++) {
        if (t[i].root3 && rport == t[i].root3) return i + 1;
        if (depth > 0 && rport == t[i].root2 && (route & 15u) == t[i].hub) return i + 1;
    }
    return 0;
}

#endif
