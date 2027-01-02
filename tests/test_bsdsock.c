/* The kernel's half of bsdsocket.library: the real bm_sock.c on the real lwIP
   (tools/tests/bsdsock/net_host.h), asked as the 68k library asks it.
   SPDX-License-Identifier: MIT */
#include "../tools/tests/bsdsock/net_host.h"

static struct bmhd_sock P, P2; static struct bmhd_sock *p = &P;
static int bad_, n_chk;
#define CHK(c, ...) do { n_chk++; if (!(c)) { bad_++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static void run(int ms) { for (int i = 0; i < ms; i++) round_(1); }
static int op(uint32_t o, int h, uint32_t a0, uint32_t a1)
{
    p->op = o; p->h = (uint32_t)h; p->a[0] = a0; p->a[1] = a1; p->err = 0; p->state = BSK_REQ;
    round_(0);
    if (p->state != BSK_DONE) { printf("FAIL: op %u not answered\n", o); exit(1); }
    p->state = BSK_IDLE;
    return p->res;
}
static int at(uint32_t o, int h, uint32_t a, uint32_t port, uint32_t a0, uint32_t a1) { p->addr = a; p->port = port; return op(o, h, a0, a1); }
static int conn(int h, uint32_t a, uint32_t port)
{
    int r = at(BSK_CONNECT, h, a, port, 0, 0);
    if (r == 0) return 0;
    if (p->err != BE_INPROGRESS) return (int)p->err;
    for (int i = 0; i < 200000 && p->st[h] & BST_CONNECTING; i++) round_(1);
    return p->st[h] & BST_CONNECTING ? -1 : op(BSK_GETOPT, h, BSO_ERROR, 0);
}
static uint8_t pat(uint32_t i) { return (uint8_t)(i * 7 + (i >> 8) * 13); }

static void n_raw(struct bmhd_sock *q)                             /* more than lwIP has: refused, nothing lost */
{
    int h[BSK_MAX], n = 0;
    while (n < (int)BSK_MAX && (h[n] = op(BSK_OPEN, 0, 3, 0)) >= 0) n++;
    CHK(n == MEMP_NUM_RAW_PCB && q->err == BE_NOBUFS, "%d raw sockets", n);
    while (n) op(BSK_CLOSE, h[--n], 0, 0);
    int used = 0; for (uint32_t k = 0; k < BSK_MAX; k++) used += S[k].used;
    CHK(!used, "%d left over", used);
}

int main(void)
{
    /* 1. no network yet */
    bm_sock_poll();
    bm_sock_attach(p); run(1);
    CHK(p->magic == BSK_MAGIC && !p->ip, "attached");
    int s = op(BSK_OPEN, 0, 1, 0);
    CHK(s >= 0, "a socket without a network");
    CHK(at(BSK_CONNECT, s, ME, 7, 0, 0) < 0 && p->err == BE_NETUNREACH, "connect without a network: %u", p->err);
    strcpy((char *)p->buf, "pi.test");
    CHK(op(BSK_RESOLVE, 0, 0, 0) < 0 && p->err == BE_NETDOWN, "a name without a network");
    net_up(); run(5);
    CHK(p->ip == ME, "own address %x", p->ip);

    /* 2. connect, 300 kB there and back, in pieces of all sizes */
    CHK(!conn(s, ME, 7) && p->st[s] & BST_CONNECTED && p->st[s] & BST_WRITE && !(p->st[s] & BST_READ), "connect: st %x", p->st[s]);
    CHK(p->ev[s][BEV_CONNECT] == 1 && p->ev[s][BEV_WRITE], "FD_CONNECT, FD_WRITE");
    CHK(op(BSK_RECV, s, 100, 0) < 0 && p->err == BE_WOULDBLOCK, "nothing there yet");
    uint32_t out = 0, in = 0, wrong = 0; int idle = 0;
    while (in < 300000 && idle < 20000) {
        uint32_t n = 1 + (uint32_t)rand() % 9000; if (n > 300000 - out) n = 300000 - out;
        idle++;
        if (n && p->st[s] & BST_WRITE) {
            for (uint32_t i = 0; i < n; i++) p->buf[i] = pat(out + i);
            int r = op(BSK_SEND, s, n, 0); if (r > 0) { out += (uint32_t)r; idle = 0; }
        }
        round_(1);
        if (p->st[s] & BST_READ) {
            int r = op(BSK_RECV, s, 1 + (uint32_t)rand() % 16000, 0);
            for (int i = 0; i < r; i++) wrong += p->buf[i] != pat(in + (uint32_t)i);
            if (r > 0) { in += (uint32_t)r; idle = 0; } else { printf("FAIL: readable, but %d %u\n", r, p->err); exit(1); }
        }
    }
    CHK(in == 300000 && !wrong, "echo: %u out, %u in, %u wrong", out, in, wrong);
    CHK(!(p->st[s] & BST_READ), "st[] is right with the answer: all read");

    /* 3. peek, FIONREAD, names, options */
    memcpy(p->buf, "hello", 5); op(BSK_SEND, s, 5, 0); run(5);
    CHK(op(BSK_GETOPT, s, BSO_AVAIL, 0) == 5, "FIONREAD");
    CHK(op(BSK_RECV, s, 3, 1) == 3 && op(BSK_RECV, s, 100, 0) == 5 && !memcmp(p->buf, "hello", 5), "MSG_PEEK");
    CHK(!op(BSK_NAME, s, 1, 0) && p->addr == ME && p->port == 7, "getpeername");
    CHK(!op(BSK_NAME, s, 0, 0) && p->addr == ME && p->port >= 1024, "getsockname");
    CHK(!op(BSK_SETOPT, s, BSO_NODELAY, 1) && op(BSK_GETOPT, s, BSO_NODELAY, 0) == 1 && op(BSK_GETOPT, s, BSO_TYPE, 0) == 1, "options");
    CHK(at(BSK_CONNECT, s, ME, 7, 0, 0) < 0 && p->err == BE_ISCONN, "connected already");

    /* 4. closed in both directions: the end, then no memory of lwIP's is touched any more */
    CHK(!op(BSK_SHUTDOWN, s, 1, 0), "shutdown"); run(50);
    CHK(p->st[s] & BST_READ && op(BSK_RECV, s, 10, 0) == 0, "the end comes as 0");
    CHK(op(BSK_SEND, s, 1, 0) < 0 && p->err == BE_PIPE, "send after shutdown");
    run(200000);
    CHK(!op(BSK_NAME, s, 1, 0) && p->addr == ME && p->port == 7, "its names stay");
    CHK(op(BSK_GETOPT, s, BSO_ERROR, 0) == 0, "no error");
    op(BSK_CLOSE, s, 0, 0);
    CHK(op(BSK_RECV, s, 1, 0) < 0 && p->err == BE_BADF, "closed");

    /* 5. nobody listens; nobody answers */
    s = op(BSK_OPEN, 0, 1, 0);
    CHK(conn(s, ME, 4711) == BE_CONNREFUSED, "refused");
    CHK(!conn(s, 0x7f000001, 7), "the same socket once more, 127.0.0.1");
    op(BSK_CLOSE, s, 0, 0);
    s = op(BSK_OPEN, 0, 1, 0);
    CHK(conn(s, 0x01020304, 80) == BE_TIMEDOUT, "no answer: timed out");
    op(BSK_CLOSE, s, 0, 0);

    /* 6. the other side does not read: writable, full, writable again */
    s = op(BSK_OPEN, 0, 1, 0); CHK(!conn(s, ME, 9), "sink");
    uint32_t sent = 0;
    for (int i = 0; i < 300; i++) { int r = op(BSK_SEND, s, 8192, 0); if (r > 0) sent += (uint32_t)r; run(3); }
    CHK(!(p->st[s] & BST_WRITE) && op(BSK_SEND, s, 1000, 0) < 0 && p->err == BE_WOULDBLOCK, "full after %u", sent);
    int w = p->ev[s][BEV_WRITE]; sink_open = 1; run(5000);
    CHK(p->st[s] & BST_WRITE && p->ev[s][BEV_WRITE] != w && sunk == sent, "room again, %u of %u", sunk, sent);
    op(BSK_SEND, s, 8192, 0); sent += (uint32_t)p->res; op(BSK_CLOSE, s, 0, 0); run(2000);
    CHK(sunk == sent, "close: what was sent last arrives (%u of %u)", sunk, sent);

    /* 7. a server on the Amiga */
    int l = op(BSK_OPEN, 0, 1, 0);
    CHK(!at(BSK_BIND, l, 0, 2121, 0, 0) && !op(BSK_LISTEN, l, 2, 0), "bind, listen");
    int l2 = op(BSK_OPEN, 0, 1, 0);
    CHK(at(BSK_BIND, l2, 0, 2121, 0, 0) < 0 && p->err == BE_ADDRINUSE, "twice the same port");
    op(BSK_CLOSE, l2, 0, 0);
    CHK(op(BSK_ACCEPT, l, 0, 0) < 0 && p->err == BE_WOULDBLOCK, "nobody there");
    s = op(BSK_OPEN, 0, 1, 0); CHK(!conn(s, ME, 2121), "a client");
    memcpy(p->buf, "early", 5); op(BSK_SEND, s, 5, 0); run(5);
    CHK(p->st[l] & BST_READ && p->ev[l][BEV_ACCEPT] == 1, "FD_ACCEPT");
    int c = op(BSK_ACCEPT, l, 0, 0); CHK(c >= 0 && p->addr == ME && p->port >= 1024, "accept");
    CHK(!(p->st[l] & BST_READ), "only one");
    run(1); CHK(op(BSK_RECV, c, 100, 0) == 5 && !memcmp(p->buf, "early", 5), "what came before accept is there");
    memcpy(p->buf, "last words", 10); op(BSK_SEND, c, 10, 0); op(BSK_CLOSE, c, 0, 0); run(50);
    CHK(op(BSK_RECV, s, 100, 0) == 10 && op(BSK_RECV, s, 100, 0) == 0, "data, then the end");
    op(BSK_CLOSE, s, 0, 0);
    for (int i = 0; i < 5; i++) { s = op(BSK_OPEN, 0, 1, 0); at(BSK_CONNECT, s, ME, 2121, 0, 0); run(20); op(BSK_CLOSE, s, 0, 0); run(20); }
    op(BSK_CLOSE, l, 0, 0); run(100);
    int used = 0; for (uint32_t h = 0; h < BSK_MAX; h++) used += S[h].used;
    CHK(!used, "%d sockets left over", used);

    /* 8. UDP */
    s = op(BSK_OPEN, 0, 2, 0);
    CHK(op(BSK_SEND, s, 4, 0) < 0 && p->err == BE_DESTADDRREQ, "to nobody");
    memcpy(p->buf, "ping", 4); CHK(at(BSK_SEND, s, ME, 7, 4, 1) == 4, "sendto"); run(5);
    memcpy(p->buf, "second", 6); at(BSK_SEND, s, ME, 7, 6, 1); run(5);
    CHK(op(BSK_RECV, s, 2, 0) == 2 && p->a[2] == 4 && p->addr == ME && p->port == 7, "a datagram cut short: %u", p->a[2]);
    CHK(op(BSK_RECV, s, 100, 0) == 6 && !memcmp(p->buf, "second", 6), "the next one is whole");
    for (uint32_t i = 0; i < 6000; i++) p->buf[i] = pat(i);
    CHK(at(BSK_SEND, s, ME, 7, 6000, 1) == 6000, "6000 bytes in fragments"); run(10);
    CHK(op(BSK_RECV, s, 9000, 0) == 6000 && p->buf[5999] == pat(5999), "and back");
    CHK(at(BSK_SEND, s, ME, 7, BSK_UDPMAX + 1, 1) < 0 && p->err == BE_MSGSIZE, "too long");
    op(BSK_CLOSE, s, 0, 0);

    /* 8b. ping: ICMP with its IP header */
    s = op(BSK_OPEN, 0, 3, 0); c = op(BSK_OPEN, 0, 3, 0);
    CHK(s >= 0 && c >= 0 && op(BSK_GETOPT, s, BSO_TYPE, 0) == 3 && p->st[s] & BST_WRITE, "a raw socket");
    for (int k = 0; k < 3; k++) {
        uint8_t q[1008]; int n = k == 2 ? 1008 : 64;               /* to itself, to 127.0.0.1, connected */
        for (int i = 0; i < n; i++) q[i] = pat((uint32_t)i);
        q[0] = 8; q[1] = q[2] = q[3] = 0; q[4] = 0x12; q[5] = 0x34; q[6] = 0; q[7] = (uint8_t)k;
        uint16_t sum = inet_chksum(q, (u16_t)n); memcpy(q + 2, &sum, 2);
        if (k == 2) CHK(!at(BSK_CONNECT, s, ME, 0, 0, 0) && !op(BSK_NAME, s, 1, 0) && p->addr == ME, "connect");
        memcpy(p->buf, q, (size_t)n);
        CHK(at(BSK_SEND, s, k == 1 ? 0x7f000001 : ME, 0, (uint32_t)n, k != 2) == n, "echo request %d: %u", k, p->err); run(5);
        CHK(p->st[s] & BST_READ && op(BSK_GETOPT, s, BSO_AVAIL, 0) == n + 20, "an answer, no question");
        CHK(op(BSK_RECV, s, 2000, 0) == n + 20 && p->addr == ME && p->port == 0, "recvfrom %d", p->res);
        CHK(p->buf[0] == 0x45 && p->buf[9] == 1 && p->buf[20] == 0 && !memcmp(p->buf + 24, q + 4, (size_t)n - 4) && !inet_chksum(p->buf + 20, (u16_t)n), "the echo reply, IP header first: %02x %u, type %u, sum %04x, data %d", p->buf[0], p->buf[9], p->buf[20], inet_chksum(p->buf + 20, (u16_t)n), memcmp(p->buf + 24, q + 4, (size_t)n - 4));
        CHK(op(BSK_RECV, s, 2000, 0) < 0 && p->err == BE_WOULDBLOCK, "only one");
        CHK(op(BSK_RECV, c, 2000, 0) == n + 20, "another ping hears it too");
    }
    op(BSK_CLOSE, s, 0, 0); op(BSK_CLOSE, c, 0, 0);
    n_raw(p);

    /* 9. names */
    strcpy((char *)p->buf, "pi.test"); int d = op(BSK_RESOLVE, 0, 0, 0);
    CHK(d >= 0 && d < (int)BSK_DNS, "asking"); run(20);
    CHK(p->dns[d].state == BDNS_OK && p->dns[d].ip == ME, "pi.test %u %x", p->dns[d].state, p->dns[d].ip); op(BSK_FORGET, 0, (uint32_t)d, 0);
    strcpy((char *)p->buf, "pi.test"); CHK(op(BSK_RESOLVE, 0, 0, 0) == (int)BSK_DNS && p->addr == ME, "known already");
    strcpy((char *)p->buf, "no.test"); d = op(BSK_RESOLVE, 0, 0, 0); run(20);
    CHK(d >= 0 && p->dns[d].state == BDNS_NO, "no.test"); op(BSK_FORGET, 0, (uint32_t)d, 0);
    strcpy((char *)p->buf, "slow.test"); d = op(BSK_RESOLVE, 0, 0, 0); run(100);
    CHK(p->dns[d].state == BDNS_BUSY, "slow.test"); op(BSK_FORGET, 0, (uint32_t)d, 0);
    strcpy((char *)p->buf, "pi.test"); run(60000); CHK(p->dns[d].state == BDNS_FREE, "a late answer is for nobody");

    /* 10. waking: only when asked for, once */
    s = op(BSK_OPEN, 0, 1, 0); conn(s, ME, 7); run(20);
    irqs = 0; p->buf[0] = 1; op(BSK_SEND, s, 1, 0); run(20); CHK(!irqs, "nobody sleeps: no interrupt");
    op(BSK_RECV, s, 10, 0); p->want = 1; op(BSK_SEND, s, 1, 0); CHK(irqs == 1 && !p->want && p->pend, "the answer wakes");
    p->pend = 0; p->want = 1; run(20); CHK(irqs == 2 && p->pend && p->st[s] & BST_READ, "data wakes, once: %d", irqs);

    /* 11. all sockets, then an Amiga reset with connections open */
    int n = 0; while (op(BSK_OPEN, 0, 1, 0) >= 0) n++;
    CHK(n == (int)BSK_MAX - 1 && p->err == BE_NOBUFS, "%d sockets", n);
    bm_sock_attach(&P2); p = &P2; run(10);
    used = 0; for (uint32_t h = 0; h < BSK_MAX; h++) used += S[h].used || P2.st[h];
    CHK(!used && p->ip == ME, "after a reset: %d left", used);
    for (int i = 0; i < 200; i++) { s = op(BSK_OPEN, 0, 1, 0); CHK(!conn(s, ME, 7), "round %d", i); op(BSK_CLOSE, s, 0, 0); run(5); }

    printf("%d checks, %d failed\n", n_chk, bad_);
    return bad_ != 0;
}
