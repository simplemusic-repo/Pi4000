/* bm_smb.c — Pi4000: a small SMB2 file server (v1.28).
 *
 * Windows Explorer (\\pi4000) and the Mac Finder (Netzwerk / smb://pi4000)
 * see one share, "amiga", with the four folders the Amiga's files live in:
 * rom, adf, hdf, hdd and config - and nothing else of the card. Plus IPC$ with the
 * share list (DCE/RPC srvsvc), so that \\pi4000 shows "amiga" by itself.
 *
 * SMB 2.0.2 and 2.1, NTLMv2 behind SPNEGO, message signing (HMAC-SHA256) -
 * Windows 11 asks for signing and refuses guests, so a user and a password
 * are needed: any user name, the password from amiga/sys/wlan.txt
 * (smb_passwort=, "amiga" if not set). The Mac may also come as a guest.
 *
 * Transport-free: bm_smb_process() takes one NetBIOS-framed message and
 * writes the answer; bm_net.c carries them over lwIP on port 445.
 *
 * Written for Pi4000 from Microsoft's open protocol specifications
 * ([MS-SMB2], [MS-NLMP], [MS-SPNG], [MS-SRVS], [MS-RPCE], [MS-FSCC]).
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "bm_fat.h"
#include "bm_crypto.h"
#include "bm_smb.h"

#ifndef BM_SMB_HOST_TEST
#include <support.h>
#include <tlsf.h>
#define SMB_ALLOC(n) tlsf_malloc(tlsf, (n))
#define SMB_FREE(p)  tlsf_free(tlsf, (p))
#else
#include <stdlib.h>
#define SMB_ALLOC(n) malloc(n)
#define SMB_FREE(p)  free(p)
#endif

extern void kprintf(const char *fmt, ...);
extern int bm_smb_in_use(const char *path);           /* bm_net.c: a mounted HDF, an inserted ADF */
extern uint64_t bm_smb_unix_now(void);                /* UTC seconds, 0 = unknown */
extern const char *bm_smb_password(void);
extern uint32_t bm_smb_random(void);

/* ---- little-endian helpers (the kernel is big-endian) ---- */
static inline uint16_t g16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t g32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline uint64_t g64(const uint8_t *p) { return (uint64_t)g32(p) | ((uint64_t)g32(p + 4) << 32); }
static inline void p16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void p32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static inline void p64(uint8_t *p, uint64_t v) { p32(p, (uint32_t)v); p32(p + 4, (uint32_t)(v >> 32)); }

/* ---- status codes ---- */
#define ST_OK                  0x00000000u
#define ST_MORE_PROCESSING     0xC0000016u
#define ST_NO_MORE_FILES       0x80000006u
#define ST_BUFFER_OVERFLOW     0x80000005u
#define ST_INVALID_PARAMETER   0xC000000Du
#define ST_NO_SUCH_FILE        0xC000000Fu
#define ST_END_OF_FILE         0xC0000011u
#define ST_ACCESS_DENIED       0xC0000022u
#define ST_OBJECT_NAME_INVALID 0xC0000033u
#define ST_NOT_FOUND           0xC0000034u   /* OBJECT_NAME_NOT_FOUND */
#define ST_NAME_COLLISION      0xC0000035u
#define ST_PATH_NOT_FOUND      0xC000003Au
#define ST_SHARING_VIOLATION   0xC0000043u
#define ST_LOGON_FAILURE       0xC000006Du
#define ST_INSUFF_RESOURCES    0xC000009Au
#define ST_FILE_IS_A_DIRECTORY 0xC00000BAu
#define ST_NOT_SUPPORTED       0xC00000BBu
#define ST_BAD_NETWORK_NAME    0xC00000CCu
#define ST_INFO_LENGTH_MISMATCH 0xC0000004u
#define ST_INVALID_INFO_CLASS  0xC0000003u
#define ST_DIRECTORY_NOT_EMPTY 0xC0000101u
#define ST_NOT_A_DIRECTORY     0xC0000103u
#define ST_FILE_CLOSED         0xC0000128u
#define ST_USER_SESSION_DELETED 0xC0000203u
#define ST_NETWORK_NAME_DELETED 0xC00000C9u
#define ST_INVALID_HANDLE      0xC0000008u
#define ST_DISK_FULL           0xC000007Fu
#define ST_FS_DRIVER_REQUIRED  0xC000019Cu
#define ST_INVALID_DEVICE_REQ  0xC0000010u
#define ST_OBJECT_PATH_INVALID 0xC0000039u
/* "not possible here" (outside the five folders, the folders themselves):
   write protected instead of ACCESS_DENIED - the Mac Finder answers
   ACCESS_DENIED with a request for the Mac's own admin password */
#define ST_WRITE_PROTECTED     0xC00000A2u

/* ---- the connection ---- */

#define MAXH 48
#define MAXNAME 96

typedef struct {
    char name[MAXNAME];          /* Latin-1, as the card stores it */
    uint64_t size;
    uint32_t mtime;              /* DOS */
    uint8_t dir;
} dent_t;

typedef struct {
    int used;
    int kind;                    /* 0 share root, 1 directory, 2 file, 3 pipe */
    char path[300];              /* "amiga/adf/x.adf" ("amiga" for the root) */
    bm_file_t f;
    int del;                     /* delete on close */
    uint64_t vid;
    dent_t *ents;                /* directory listing, made at the first query */
    int nents, pos, listed, returned;
    uint8_t *pipe_out;           /* srvsvc: the answer waiting for READ */
    uint32_t pipe_len, pipe_pos;
    uint32_t access;
} handle_t;

struct smb_conn {
    int dialect;
    int sess_state;              /* 0 none, 1 challenge sent, 2 authenticated */
    uint64_t sess_id;
    int guest;
    int signing;
    uint8_t key[16];
    uint8_t chal[8];
    uint32_t ntlm_flags;
    int spnego;
    uint32_t tree_disk, tree_ipc, tree_next;
    handle_t h[MAXH];
};

static uint64_t smb_start_time;

smb_conn_t *bm_smb_new(void)
{
    smb_conn_t *c = SMB_ALLOC(sizeof *c);
    if (!c) return 0;
    memset(c, 0, sizeof *c);
    c->tree_next = 1;
    return c;
}
static void h_free(handle_t *h)
{
    if (h->ents) SMB_FREE(h->ents);
    if (h->pipe_out) SMB_FREE(h->pipe_out);
    memset(h, 0, sizeof *h);
}
void bm_smb_free(smb_conn_t *c)
{
    if (!c) return;
    for (int i = 0; i < MAXH; i++) if (c->h[i].used) h_free(&c->h[i]);
    SMB_FREE(c);
}

/* ---- time ---- */
static uint64_t filetime_unix(uint64_t s) { return (s + 11644473600ull) * 10000000ull; }
static uint64_t ft_now(void) { uint64_t s = bm_smb_unix_now(); return s ? filetime_unix(s) : filetime_unix(1765000000ull); }
static uint64_t ft_dos(uint32_t dos)
{
    if (!dos) return ft_now();
    int y = 1980 + (int)(dos >> 25), mo = (int)((dos >> 21) & 15), d = (int)((dos >> 16) & 31);
    int h = (int)((dos >> 11) & 31), mi = (int)((dos >> 5) & 63), se = (int)((dos & 31) * 2);
    if (mo < 1 || mo > 12 || d < 1) return ft_now();
    int yy = y - (mo <= 2);
    int era = yy / 400, yoe = yy - era * 400;
    int doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = (int64_t)era * 146097 + doe - 719468;
    return filetime_unix((uint64_t)(days * 86400 + h * 3600 + mi * 60 + se));
}

/* ---- names: UTF-16LE on the wire, Latin-1 on the card ---- */

/* wire name (bytes, n) -> "amiga/<path>" with '/' ; 0 ok */
static int name_in(const uint8_t *w, uint32_t n, char *out, int max, int *is_root)
{
    int o = 0;
    const char *pre = "amiga";
    while (*pre) out[o++] = *pre++;
    uint32_t i = 0;
    while (i + 1 < n && (g16(w + i) == '\\' || g16(w + i) == '/')) i += 2;   /* leading separators */
    *is_root = i + 1 >= n;
    if (*is_root) { out[o] = 0; return 0; }
    out[o++] = '/';
    int comp_start = o;
    for (; i + 1 < n; i += 2) {
        uint32_t ch = g16(w + i);
        if (ch == 0) break;
        if (ch == '\\' || ch == '/') {
            if (o == comp_start) continue;                         /* "a\\b" */
            out[o++] = '/'; comp_start = o;
            continue;
        }
        if (ch > 0xff || ch < 32 || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') return -1;
        if (o >= max - 1) return -1;
        out[o++] = (char)ch;
    }
    while (o > 6 && out[o - 1] == '/') o--;
    out[o] = 0;
    /* no "." or ".." components, and only below rom, adf, hdf, hdd, config */
    for (char *s = out + 6; *s; ) {
        char *e = s;
        while (*e && *e != '/') e++;
        if ((e - s == 1 && s[0] == '.') || (e - s == 2 && s[0] == '.' && s[1] == '.')) return -1;
        s = *e ? e + 1 : e;
    }
    const char *r = out + 6;
    int ok = 0;
    static const char *const roots[5] = { "rom", "adf", "hdf", "hdd", "config" };
    for (int k = 0; k < 5; k++) {
        const char *a = roots[k];
        int j = 0;
        while (a[j] && (r[j] | 32) == a[j]) j++;
        if (!a[j] && (r[j] == 0 || r[j] == '/')) { ok = 1; for (int q = 0; a[q]; q++) out[6 + q] = a[q]; }
    }
    return ok ? 0 : -2;                                             /* -2: at the root, not one of the five */
}
static int u16_out(uint8_t *d, const char *s)
{
    int n = 0;
    for (; *s; s++, n += 2) p16(d + n, (uint8_t)*s);
    return n;
}
static int u16_len(const char *s) { return (int)strlen(s) * 2; }

/* ---- the card ---- */

static int is_root4(const char *path)              /* "amiga/rom" ... "amiga/config" */
{
    return strlen(path) > 6 && path[5] == '/' && !strchr(path + 6, '/');
}

typedef struct { dent_t *e; int n, cap; } lst_t;
static int list_cb(const bm_file_t *f, void *ctx)
{
    lst_t *l = ctx;
    if (!strcmp(f->name, ".") || !strcmp(f->name, "..")) return 0;
    if (l->n >= l->cap) {
        int nc = l->cap ? l->cap * 2 : 64;
        if (nc > 8192) return 1;
        dent_t *ne = SMB_ALLOC((size_t)nc * sizeof *ne);
        if (!ne) return 1;
        if (l->e) { memcpy(ne, l->e, (size_t)l->n * sizeof *ne); SMB_FREE(l->e); }
        l->e = ne; l->cap = nc;
    }
    dent_t *d = &l->e[l->n++];
    int i = 0;
    while (f->name[i] && i < MAXNAME - 1) { d->name[i] = f->name[i]; i++; }
    d->name[i] = 0;
    d->size = f->is_dir ? 0 : f->size;
    d->mtime = f->mtime;
    d->dir = f->is_dir;
    return 0;
}

/* ---- SPNEGO / NTLM ---- */

static const uint8_t ntlm_oid[12] = { 0x06, 0x0a, 0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x02, 0x02, 0x0a };

static int der_len(uint8_t *d, uint32_t n)
{
    if (n < 128) { d[0] = (uint8_t)n; return 1; }
    if (n < 256) { d[0] = 0x81; d[1] = (uint8_t)n; return 2; }
    d[0] = 0x82; d[1] = (uint8_t)(n >> 8); d[2] = (uint8_t)n; return 3;
}
static int der_wrap(uint8_t *d, uint8_t tag, const uint8_t *in, uint32_t n)
{
    uint8_t tmp[4];
    int l = der_len(tmp, n);
    memmove(d + 1 + l, in, n);
    d[0] = tag;
    memcpy(d + 1, tmp, (size_t)l);
    return 1 + l + (int)n;
}
static int spnego_init(uint8_t *d)
{
    static const uint8_t t[] = { 0x60, 0x1c, 0x06, 0x06, 0x2b, 0x06, 0x01, 0x05, 0x05, 0x02,
                                 0xa0, 0x12, 0x30, 0x10, 0xa0, 0x0e, 0x30, 0x0c,
                                 0x06, 0x0a, 0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x37, 0x02, 0x02, 0x0a };
    memcpy(d, t, sizeof t);
    return (int)sizeof t;
}
/* NegTokenResp: state (0 completed, 1 incomplete), optional mech, optional token */
static int spnego_resp(uint8_t *d, int state, int mech, const uint8_t *tok, uint32_t tl)
{
    uint8_t b[1200];
    int n = 0;
    b[n++] = 0xa0; b[n++] = 3; b[n++] = 0x0a; b[n++] = 1; b[n++] = (uint8_t)state;
    if (mech) { b[n++] = 0xa1; b[n++] = 12; memcpy(b + n, ntlm_oid, 12); n += 12; }
    if (tok) {
        uint8_t o[1100];
        int k = der_wrap(o, 0x04, tok, tl);
        k = der_wrap(o, 0xa2, o, (uint32_t)k);
        memcpy(b + n, o, (size_t)k); n += k;
    }
    n = der_wrap(b, 0x30, b, (uint32_t)n);
    n = der_wrap(b, 0xa1, b, (uint32_t)n);
    memcpy(d, b, (size_t)n);
    return n;
}
static const uint8_t *find_ntlmssp(const uint8_t *b, uint32_t n, uint32_t *rest)
{
    for (uint32_t i = 0; i + 12 <= n; i++)
        if (!memcmp(b + i, "NTLMSSP", 8)) { *rest = n - i; return b + i; }
    return 0;
}

static const char *NB_NAME = "PI4000", *NB_DOMAIN = "WORKGROUP", *DNS_NAME = "pi4000";

static int ntlm_challenge(smb_conn_t *c, uint32_t cflags, uint8_t *d)
{
    for (int i = 0; i < 8; i += 4) { uint32_t r = bm_smb_random(); p32(c->chal + i, r); }
    uint32_t fl = 0x00000001u | 0x00000004u | 0x00000200u | 0x00008000u | 0x00020000u |
                  0x00800000u | 0x02000000u | 0x20000000u | 0x80000000u;
    fl |= cflags & (0x00000010u | 0x00000020u | 0x00080000u | 0x40000000u);   /* sign, seal, ESS, key exchange */
    c->ntlm_flags = fl;
    memset(d, 0, 56);
    memcpy(d, "NTLMSSP", 8);
    p32(d + 8, 2);
    int off = 56;
    int tl = u16_out(d + off, NB_NAME);
    p16(d + 12, (uint32_t)tl); p16(d + 14, (uint32_t)tl); p32(d + 16, (uint32_t)off);
    off += tl;
    p32(d + 20, fl);
    memcpy(d + 24, c->chal, 8);
    /* target info */
    int ti = off;
    struct { uint16_t id; const char *s; } av[4] = { { 2, NB_DOMAIN }, { 1, NB_NAME }, { 4, "" }, { 3, DNS_NAME } };
    for (int k = 0; k < 4; k++) {
        int l = u16_len(av[k].s);
        p16(d + off, av[k].id); p16(d + off + 2, (uint32_t)l);
        u16_out(d + off + 4, av[k].s);
        off += 4 + l;
    }
    p16(d + off, 7); p16(d + off + 2, 8); p64(d + off + 4, ft_now()); off += 12;   /* timestamp */
    p16(d + off, 0); p16(d + off + 2, 0); off += 4;                                  /* end */
    p16(d + 40, (uint32_t)(off - ti)); p16(d + 42, (uint32_t)(off - ti)); p32(d + 44, (uint32_t)ti);
    d[48] = 10; d[49] = 0; p16(d + 50, 19041); d[55] = 15;                            /* version 10.0.19041, NTLM rev 15 */
    return off;
}

static void lower_upper_u16(const uint8_t *in, uint32_t n, uint8_t *out, int upper)
{
    for (uint32_t i = 0; i + 1 < n; i += 2) {
        uint32_t ch = g16(in + i);
        if (upper) { if ((ch >= 'a' && ch <= 'z') || (ch >= 0xe0 && ch <= 0xfe && ch != 0xf7)) ch -= 32; }
        p16(out + i, ch);
    }
}

/* the client's AUTHENTICATE: 0 ok (key in c->key), 1 guest/anonymous, -1 wrong */
static int ntlm_auth(smb_conn_t *c, const uint8_t *a, uint32_t n, char *who, int whomax)
{
    if (n < 64) return -1;
    uint32_t nt_len = g16(a + 20), nt_off = g32(a + 24);
    uint32_t dom_len = g16(a + 28), dom_off = g32(a + 32);
    uint32_t usr_len = g16(a + 36), usr_off = g32(a + 40);
    uint32_t key_len = g16(a + 52), key_off = g32(a + 56);
    uint32_t flags = g32(a + 60);
    if (nt_off + nt_len > n || dom_off + dom_len > n || usr_off + usr_len > n || key_off + key_len > n) return -1;
    int k = 0;
    for (uint32_t i = 0; i + 1 < usr_len && k < whomax - 1; i += 2) { uint32_t ch = g16(a + usr_off + i); who[k++] = ch < 0x100 ? (char)ch : '?'; }
    who[k] = 0;
    if (!usr_len && nt_len == 0) return 1;                        /* anonymous */
    {   /* "guest" / "gast": a guest, as the Mac offers it */
        char lw[8]; int m = 0;
        for (; who[m] && m < 7; m++) lw[m] = (char)(who[m] | 32);
        lw[m] = 0;
        if (!strcmp(lw, "guest") || !strcmp(lw, "gast")) return 1;
    }
    if (nt_len < 24 + 16) return -1;                               /* NTLMv1: not taken */
    /* NT hash of the password */
    const char *pw = bm_smb_password();
    uint8_t pwu[128];
    int pl = 0;
    for (int i = 0; pw[i] && pl < 126; i++) { p16(pwu + pl, (uint8_t)pw[i]); pl += 2; }
    uint8_t nth[16];
    bm_md4(pwu, (size_t)pl, nth);
    /* ResponseKeyNT = HMAC_MD5(NT hash, UPPER(user) + domain) */
    uint8_t ud[512];
    if (usr_len + dom_len > sizeof ud) return -1;
    lower_upper_u16(a + usr_off, usr_len, ud, 1);
    memcpy(ud + usr_len, a + dom_off, dom_len);
    uint8_t rk[16];
    bm_hmac_md5(nth, 16, ud, usr_len + dom_len, 0, 0, rk);
    const uint8_t *nt = a + nt_off;
    uint8_t proof[16];
    bm_hmac_md5(rk, 16, c->chal, 8, nt + 16, nt_len - 16, proof);
    if (memcmp(proof, nt, 16)) return -1;
    uint8_t base[16];
    bm_hmac_md5(rk, 16, proof, 16, 0, 0, base);
    memcpy(c->key, base, 16);
    if ((flags & 0x40000000u) && key_len == 16) {
        uint8_t ek[16];
        memcpy(ek, a + key_off, 16);
        bm_rc4(base, 16, ek, 16);
        memcpy(c->key, ek, 16);
    }
    return 0;
}

/* ---- DCE/RPC srvsvc (share list) ---- */

typedef struct { uint8_t *b; uint32_t n, cap; } wb_t;
static void w8(wb_t *w, uint32_t v) { if (w->n < w->cap) w->b[w->n++] = (uint8_t)v; }
static void w16(wb_t *w, uint32_t v) { w8(w, v); w8(w, v >> 8); }
static void w32(wb_t *w, uint32_t v) { w16(w, v); w16(w, v >> 16); }
static void walign(wb_t *w, int a) { while (w->n % (uint32_t)a) w8(w, 0); }
static void wstr(wb_t *w, const char *s)            /* NDR conformant varying string, with the NUL */
{
    uint32_t l = (uint32_t)strlen(s) + 1;
    walign(w, 4);
    w32(w, l); w32(w, 0); w32(w, l);
    for (uint32_t i = 0; i < l; i++) w16(w, (uint8_t)s[i]);
    walign(w, 4);
}

static const struct { const char *name; uint32_t type; const char *remark; } shares[2] = {
    { "amiga", 0, "Pi4000: rom, adf, hdf, hdd, config" },
    { "IPC$", 0x80000003u, "IPC Service" },
};

static uint32_t rpc_call(const uint8_t *in, uint32_t n, uint8_t *out, uint32_t cap)
{
    if (n < 16 || in[0] != 5) return 0;
    uint8_t ptype = in[2];
    uint32_t call_id = g32(in + 12);
    wb_t w = { out, 0, cap };
    w8(&w, 5); w8(&w, 0); w8(&w, 0); w8(&w, 3);
    w32(&w, 0x10);                                  /* little-endian, ASCII, IEEE */
    w16(&w, 0); w16(&w, 0); w32(&w, call_id);
    if (ptype == 11 && n >= 28) {                   /* bind -> bind_ack */
        out[2] = 12;
        w16(&w, 4280); w16(&w, 4280); w32(&w, 0x12345);
        static const char sec[] = "\\PIPE\\srvsvc";
        w16(&w, sizeof sec);
        for (unsigned i = 0; i < sizeof sec; i++) w8(&w, (uint8_t)sec[i]);
        walign(&w, 4);
        uint32_t nctx = in[24];
        w8(&w, nctx); w8(&w, 0); w16(&w, 0);
        uint32_t p = 28;
        static const uint8_t ndr[16] = { 0x04, 0x5d, 0x88, 0x8a, 0xeb, 0x1c, 0xc9, 0x11, 0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60 };
        for (uint32_t k = 0; k < nctx && p + 4 <= n; k++) {
            uint32_t ntr = in[p + 2];
            const uint8_t *tr = in + p + 4 + 20;
            int ok = ntr >= 1 && p + 24 + 20 <= n && !memcmp(tr, ndr, 16);
            w16(&w, ok ? 0 : 2); w16(&w, ok ? 0 : 2);
            if (ok) { for (int i = 0; i < 16; i++) w8(&w, ndr[i]); w32(&w, 2); }
            else { for (int i = 0; i < 20; i++) w8(&w, 0); }
            p += 4 + 20 + ntr * 20;
        }
    } else if (ptype == 0 && n >= 24) {             /* request -> response */
        out[2] = 2;
        uint32_t opnum = g16(in + 22);
        uint32_t hdr = w.n;
        w32(&w, 0); w16(&w, g16(in + 20)); w8(&w, 0); w8(&w, 0);
        uint32_t stub = w.n;
        const uint8_t *q = in + 24;
        uint32_t qn = n - 24;
        if (opnum == 15) {                          /* NetrShareEnum, level 1 */
            w32(&w, 1); w32(&w, 1); w32(&w, 0x20000); w32(&w, 2); w32(&w, 0x20004); w32(&w, 2);
            for (int i = 0; i < 2; i++) { w32(&w, 0x20008 + 8 * (uint32_t)i); w32(&w, shares[i].type); w32(&w, 0x2000c + 8 * (uint32_t)i); }
            for (int i = 0; i < 2; i++) { wstr(&w, shares[i].name); wstr(&w, shares[i].remark); }
            w32(&w, 2); w32(&w, 0x20020); w32(&w, 0); w32(&w, 0);
        } else if (opnum == 16) {                   /* NetrShareGetInfo */
            uint32_t p = 0, lvl = 1;
            char nm[32]; nm[0] = 0;
            if (qn >= 4) {
                uint32_t ref = g32(q); p = 4;
                if (ref) { uint32_t ac = g32(q + p + 8); p += 12 + ac * 2; p = (p + 3) & ~3u; }
                if (p + 12 <= qn) {
                    uint32_t ac = g32(q + p + 8); p += 12;
                    int k = 0;
                    for (uint32_t i = 0; i < ac && p + 2 * i + 1 < qn && k < 31; i++) { uint32_t ch = g16(q + p + 2 * i); if (ch) nm[k++] = (char)ch; }
                    nm[k] = 0;
                    p += ac * 2; p = (p + 3) & ~3u;
                }
                if (p + 4 <= qn) lvl = g32(q + p);
            }
            int si = 0;
            if (nm[0] == 'I' || nm[0] == 'i') si = 1;
            if (lvl == 0 || lvl == 1) {
                w32(&w, lvl); w32(&w, 0x20000); w32(&w, 0x20004);
                if (lvl == 1) { w32(&w, shares[si].type); w32(&w, 0x20008); }
                wstr(&w, shares[si].name);
                if (lvl == 1) wstr(&w, shares[si].remark);
                w32(&w, 0);
            } else if (lvl == 1005) {
                w32(&w, lvl); w32(&w, 0x20000); w32(&w, 0); w32(&w, 0);
            } else {
                w32(&w, lvl); w32(&w, 0); w32(&w, 124);   /* WERR_INVALID_LEVEL */
            }
        } else if (opnum == 21) {                   /* NetrServerGetInfo, level 101 */
            w32(&w, 101); w32(&w, 0x20000);
            w32(&w, 500); w32(&w, 0x20004); w32(&w, 10); w32(&w, 0); w32(&w, 0x00009003u); w32(&w, 0x20008);
            wstr(&w, NB_NAME); wstr(&w, "Pi4000");
            w32(&w, 0);
        } else {
            out[2] = 3;                              /* fault: operation range */
            w.n = hdr;
            w32(&w, 0); w16(&w, g16(in + 20)); w8(&w, 0); w8(&w, 0);
            w32(&w, 0x1c010002u); w32(&w, 0);
        }
        p32(out + hdr, w.n - stub);                 /* alloc hint */
    } else return 0;
    p16(out + 8, w.n);
    return w.n;
}

/* ---- the SMB2 messages ---- */

#define CMD_NEGOTIATE 0
#define CMD_SESSION_SETUP 1
#define CMD_LOGOFF 2
#define CMD_TREE_CONNECT 3
#define CMD_TREE_DISCONNECT 4
#define CMD_CREATE 5
#define CMD_CLOSE 6
#define CMD_FLUSH 7
#define CMD_READ 8
#define CMD_WRITE 9
#define CMD_LOCK 10
#define CMD_IOCTL 11
#define CMD_CANCEL 12
#define CMD_ECHO 13
#define CMD_QUERY_DIRECTORY 14
#define CMD_CHANGE_NOTIFY 15
#define CMD_QUERY_INFO 16
#define CMD_SET_INFO 17

typedef struct {
    smb_conn_t *c;
    const uint8_t *rq;           /* this request's header */
    uint32_t rqn;                /* its length (to the next one) */
    uint8_t *rs;                 /* this response's header */
    uint32_t cap;                /* room for the body */
    uint32_t status;
    uint64_t fid_last;           /* compound: the previous CREATE's file */
} ctx_t;

static const uint8_t *body(ctx_t *x) { return x->rq + 64; }
static uint8_t *ob(ctx_t *x) { return x->rs + 64; }

static uint32_t err_body(ctx_t *x, uint32_t st)
{
    x->status = st;
    uint8_t *b = ob(x);
    memset(b, 0, 9);
    p16(b, 9);
    return 9;
}

static handle_t *h_get(ctx_t *x, const uint8_t *fid)
{
    uint64_t pid = g64(fid), vid = g64(fid + 8);
    if (pid == 0xffffffffffffffffull && vid == 0xffffffffffffffffull) {
        pid = x->fid_last;
        if (!pid) return 0;
        handle_t *h = &x->c->h[(pid - 1) % MAXH];
        return h->used ? h : 0;
    }
    if (!pid || pid > MAXH) return 0;
    handle_t *h = &x->c->h[pid - 1];
    if (!h->used || h->vid != vid) return 0;
    return h;
}
static void put_fid(uint8_t *d, smb_conn_t *c, handle_t *h)
{
    p64(d, (uint64_t)(h - c->h) + 1);
    p64(d + 8, h->vid);
}

static uint32_t attrs_of(int dir) { return dir ? 0x10u : 0x20u; }

static uint32_t do_negotiate(ctx_t *x, int from_smb1, int wildcard)
{
    const uint8_t *b = body(x);
    int dialect = 0x0202;
    if (!from_smb1) {
        uint32_t nd = g16(b + 2);
        int have210 = 0, have202 = 0;
        for (uint32_t i = 0; i < nd && 36 + 2 * i + 1 < x->rqn - 64; i++) {
            uint32_t d = g16(b + 36 + 2 * i);
            if (d == 0x0210) have210 = 1;
            if (d == 0x0202) have202 = 1;
        }
        kprintf("[SMB] negotiate: %u dialect(s)%s%s\n", nd, have202 ? " 2.0.2" : "", have210 ? " 2.1" : "");
        if (have210) dialect = 0x0210;
        else if (have202) dialect = 0x0202;
        else { x->status = ST_NOT_SUPPORTED; return err_body(x, ST_NOT_SUPPORTED); }
    } else if (wildcard) dialect = 0x02ff;
    x->c->dialect = dialect;
    uint8_t *o = ob(x);
    memset(o, 0, 64);
    p16(o, 65);
    p16(o + 2, 0x0001);                             /* signing enabled */
    p16(o + 4, (uint32_t)dialect);
    static const uint8_t guid[16] = { 'P', 'i', '4', '0', '0', '0', 'A', 'm', 'i', 'g', 'a', 0x28, 0x01, 0x00, 0x00, 0x01 };
    memcpy(o + 8, guid, 16);
    p32(o + 24, 0);                                 /* no DFS, leasing, large MTU */
    p32(o + 28, 65536); p32(o + 32, 65536); p32(o + 36, 65536);
    p64(o + 40, ft_now());
    p64(o + 48, smb_start_time);
    int sl = spnego_init(o + 64);
    p16(o + 56, 128); p16(o + 58, (uint32_t)sl);
    return 64 + (uint32_t)sl;
}

static uint32_t do_session_setup(ctx_t *x)
{
    smb_conn_t *c = x->c;
    const uint8_t *b = body(x);
    uint32_t so = g16(b + 12), sl = g16(b + 14);
    if (so < 64 || so + sl > x->rqn) return err_body(x, ST_INVALID_PARAMETER);
    const uint8_t *sec = x->rq + so;
    uint32_t rest = 0;
    const uint8_t *nt = find_ntlmssp(sec, sl, &rest);
    c->spnego = !(sl >= 8 && !memcmp(sec, "NTLMSSP", 8));
    uint8_t *o = ob(x);
    memset(o, 0, 8);
    p16(o, 9);
    if (!nt) return err_body(x, ST_LOGON_FAILURE);
    uint32_t mt = g32(nt + 8);
    if (mt == 1) {                                  /* NEGOTIATE -> CHALLENGE */
        uint8_t ch[400];
        int n = ntlm_challenge(c, rest >= 16 ? g32(nt + 12) : 0, ch);
        if (!c->sess_id) c->sess_id = ((uint64_t)bm_smb_random() << 16) | 0x10001u;
        c->sess_state = 1;
        int l = c->spnego ? spnego_resp(o + 8, 1, 1, ch, (uint32_t)n) : (memcpy(o + 8, ch, (size_t)n), n);
        p16(o + 4, 72); p16(o + 6, (uint32_t)l);
        x->status = ST_MORE_PROCESSING;
        p64(x->rs + 40, c->sess_id);
        return 8 + (uint32_t)l;
    }
    if (mt == 3 && c->sess_state == 1) {            /* AUTHENTICATE */
        char who[64];
        int r = ntlm_auth(c, nt, rest, who, sizeof who);
        p64(x->rs + 40, c->sess_id);
        if (r < 0) {
            kprintf("[SMB] logon \"%s\": wrong password\n", who);
            c->sess_state = 0;
            return err_body(x, ST_LOGON_FAILURE);
        }
        c->guest = r == 1;
        c->sess_state = 2;
        c->signing = !c->guest;
        p16(o + 2, c->guest ? 1 : 0);
        kprintf("[SMB] logon \"%s\"%s, SMB %x.%x\n", who, c->guest ? " as guest" : "", c->dialect >> 8, c->dialect & 0xff);
        int l = c->spnego ? spnego_resp(o + 8, 0, 0, 0, 0) : 0;
        p16(o + 4, l ? 72 : 0); p16(o + 6, (uint32_t)l);
        return 8 + (uint32_t)l;
    }
    return err_body(x, ST_LOGON_FAILURE);
}

static uint32_t do_tree_connect(ctx_t *x)
{
    smb_conn_t *c = x->c;
    const uint8_t *b = body(x);
    uint32_t po = g16(b + 4), pl = g16(b + 6);
    if (po + pl > x->rqn) return err_body(x, ST_INVALID_PARAMETER);
    /* \\server\share: the part after the last backslash */
    char sh[32];
    int k = 0;
    for (uint32_t i = 0; i + 1 < pl; i += 2) {
        uint32_t ch = g16(x->rq + po + i);
        if (ch == '\\') { k = 0; continue; }
        if (k < 31) sh[k++] = (char)(ch < 0x80 ? ch | ((ch >= 'A' && ch <= 'Z') ? 32 : 0) : '?');
    }
    sh[k] = 0;
    uint8_t *o = ob(x);
    memset(o, 0, 16);
    p16(o, 16);
    uint32_t tid = c->tree_next++;
    if (!strcmp(sh, "amiga")) { c->tree_disk = tid; o[2] = 1; p32(o + 12, 0x001f01ffu); }
    else if (!strcmp(sh, "ipc$")) { c->tree_ipc = tid; o[2] = 2; p32(o + 12, 0x001f01ffu); }
    else { kprintf("[SMB] share \"%s\": not here\n", sh); return err_body(x, ST_BAD_NETWORK_NAME); }
    p32(o + 4, 0x00000030u);                        /* no client-side caching */
    p32(x->rs + 36, tid);
    return 16;
}

static int dos_name_eq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        unsigned char p = (unsigned char)*a, q = (unsigned char)*b;
        if (p >= 'A' && p <= 'Z') p += 32;
        if (q >= 'A' && q <= 'Z') q += 32;
        if (p != q) return 0;
    }
    return *a == *b;
}
static int wild(const char *p, const char *s)
{
    if (*p == 0) return *s == 0;
    if (*p == '*') { for (;; s++) { if (wild(p + 1, s)) return 1; if (!*s) return 0; } }
    if (!*s) return 0;
    unsigned char a = (unsigned char)*p, b = (unsigned char)*s;
    if (a >= 'A' && a <= 'Z') a += 32;
    if (b >= 'A' && b <= 'Z') b += 32;
    if (*p == '?' || *p == '>' || a == b) return wild(p + 1, s + 1);
    if (*p == '<' || *p == '"') return wild(p + 1, s);
    return 0;
}

static void put_times(uint8_t *d, uint64_t ft) { p64(d, ft); p64(d + 8, ft); p64(d + 16, ft); p64(d + 24, ft); }

static uint32_t do_create(ctx_t *x)
{
    smb_conn_t *c = x->c;
    const uint8_t *b = body(x);
    uint32_t tid = g32(x->rq + 36);
    uint32_t access = g32(b + 24), disp = g32(b + 36), opts = g32(b + 40);
    uint32_t no = g16(b + 44), nl = g16(b + 46);
    if (no + nl > x->rqn) return err_body(x, ST_INVALID_PARAMETER);
    int slot = -1;
    for (int i = 0; i < MAXH; i++) if (!c->h[i].used) { slot = i; break; }
    if (slot < 0) return err_body(x, ST_INSUFF_RESOURCES);
    handle_t *h = &c->h[slot];
    memset(h, 0, sizeof *h);
    h->vid = ((uint64_t)bm_smb_random() << 32) | bm_smb_random();
    h->access = access;
    uint32_t action = 1;                             /* opened */
    if (tid == c->tree_ipc && tid) {
        char nm[32]; int k = 0;
        for (uint32_t i = 0; i + 1 < nl && k < 31; i += 2) { uint32_t ch = g16(x->rq + no + i); nm[k++] = (char)(ch | 32); }
        nm[k] = 0;
        if (strcmp(nm, "srvsvc")) return err_body(x, ST_NOT_FOUND);
        h->used = 1; h->kind = 3;
        strcpy(h->path, "srvsvc");
    } else {
        if (tid != c->tree_disk || !tid) return err_body(x, ST_NETWORK_NAME_DELETED);
        int root = 0;
        int rc = name_in(x->rq + no, nl, h->path, sizeof h->path, &root);
        if (rc == -2) {
            if (disp == 2 || disp == 3 || disp == 5 || disp == 0) { kprintf("[SMB] refused: new file at the top (only rom, adf, hdf, hdd, config)\n"); return err_body(x, ST_WRITE_PROTECTED); }
            return err_body(x, ST_NOT_FOUND);
        }
        if (rc) { kprintf("[SMB] refused: name not possible\n"); return err_body(x, ST_OBJECT_NAME_INVALID); }
        if (root) {
            if (opts & 0x40) return err_body(x, ST_FILE_IS_A_DIRECTORY);
            if (disp == 2) return err_body(x, ST_NAME_COLLISION);
            h->used = 1; h->kind = 0;
            memset(&h->f, 0, sizeof h->f);
            h->f.is_dir = 1;
        } else {
            int exists = bm_fat_find(h->path, &h->f) == 0;
            int want_dir = (opts & 1) != 0;
            if (exists) {
                if (disp == 2) return err_body(x, ST_NAME_COLLISION);
                if (h->f.is_dir && (opts & 0x40)) return err_body(x, ST_FILE_IS_A_DIRECTORY);
                if (!h->f.is_dir && want_dir) return err_body(x, ST_NOT_A_DIRECTORY);
                if (!h->f.is_dir && (disp == 0 || disp == 4 || disp == 5)) {   /* supersede, overwrite */
                    if (bm_smb_in_use(h->path)) { kprintf("[SMB] refused: %s is in use by the Amiga\n", h->path); return err_body(x, ST_SHARING_VIOLATION); }
                    if (bm_fat_truncate(&h->f, 0)) return err_body(x, ST_ACCESS_DENIED);
                    action = disp == 0 ? 0 : 3;
                }
            } else {
                if (disp == 1 || disp == 4) {
                    /* the folder above missing: PATH_NOT_FOUND */
                    char up[300];
                    strcpy(up, h->path);
                    char *s = strrchr(up, '/');
                    if (s) *s = 0;
                    bm_file_t uf;
                    if (strcmp(up, "amiga") && (bm_fat_find(up, &uf) || !uf.is_dir)) return err_body(x, ST_PATH_NOT_FOUND);
                    return err_body(x, ST_NOT_FOUND);
                }
                if (is_root4(h->path)) return err_body(x, ST_WRITE_PROTECTED);
                char dir[300];
                strcpy(dir, h->path);
                char *s = strrchr(dir, '/');
                *s = 0;
                const char *name = s + 1;
                int r = bm_fat_create(dir, name, want_dir, &h->f);
                if (r == BM_FAT_E_NOTFOUND) return err_body(x, ST_PATH_NOT_FOUND);
                if (r == BM_FAT_E_FULL) return err_body(x, ST_DISK_FULL);
                if (r == BM_FAT_E_EXISTS) return err_body(x, ST_NAME_COLLISION);
                if (r) { kprintf("[SMB] refused: %s could not be made (%d)\n", h->path, r); return err_body(x, ST_ACCESS_DENIED); }
                bm_fat_find(h->path, &h->f);
                action = 2;
                kprintf("[SMB] new %s %s\n", want_dir ? "folder" : "file", h->path);
            }
            h->used = 1;
            h->kind = h->f.is_dir ? 1 : 2;
        }
        if (opts & 0x1000) {                           /* delete on close */
            if (h->kind == 0 || is_root4(h->path) || bm_smb_in_use(h->path)) { h_free(h); kprintf("[SMB] refused: delete %s\n", h->path); return err_body(x, h->kind == 0 || is_root4(h->path) ? ST_WRITE_PROTECTED : ST_SHARING_VIOLATION); }
            h->del = 1;
        }
    }
    uint8_t *o = ob(x);
    memset(o, 0, 89);
    p16(o, 89);
    p32(o + 4, action);
    uint64_t ft = h->kind == 3 ? ft_now() : ft_dos(h->f.mtime);
    put_times(o + 8, ft);
    uint64_t sz = (h->kind == 2) ? h->f.size : 0;
    p64(o + 40, (sz + 4095) & ~4095ull);
    p64(o + 48, sz);
    p32(o + 56, h->kind == 3 ? 0x80u : attrs_of(h->kind != 2));
    put_fid(o + 64, c, h);
    x->fid_last = (uint64_t)(h - c->h) + 1;
    return 89;
}

static uint32_t do_close(ctx_t *x)
{
    handle_t *h = h_get(x, body(x) + 8);
    if (!h) return err_body(x, ST_FILE_CLOSED);
    uint16_t fl = g16(body(x) + 2);
    uint8_t *o = ob(x);
    memset(o, 0, 60);
    p16(o, 60);
    if (h->del) {
        int r = bm_fat_delete(h->path);
        kprintf("[SMB] delete %s: %d\n", h->path, r);
        if (r == BM_FAT_E_NOTEMPTY) { h_free(h); return err_body(x, ST_DIRECTORY_NOT_EMPTY); }
    } else if (fl & 1) {
        bm_file_t f;
        if (h->kind == 2 && bm_fat_find(h->path, &f) == 0) h->f = f;
        p16(o + 2, 1);
        put_times(o + 8, ft_dos(h->f.mtime));
        uint64_t sz = h->kind == 2 ? h->f.size : 0;
        p64(o + 40, (sz + 4095) & ~4095ull);
        p64(o + 48, sz);
        p32(o + 56, attrs_of(h->kind != 2));
    }
    h_free(h);
    return 60;
}

static uint32_t do_read(ctx_t *x)
{
    const uint8_t *b = body(x);
    handle_t *h = h_get(x, b + 16);
    if (!h) return err_body(x, ST_FILE_CLOSED);
    uint32_t len = g32(b + 4);
    uint64_t off = g64(b + 8);
    if (len > 65536) len = 65536;
    if (len > x->cap - 16) len = x->cap - 16;
    uint8_t *o = ob(x);
    memset(o, 0, 16);
    p16(o, 17);
    o[2] = 80;
    uint32_t n = 0;
    if (h->kind == 3) {
        if (!h->pipe_out || h->pipe_pos >= h->pipe_len) return err_body(x, ST_END_OF_FILE);
        n = h->pipe_len - h->pipe_pos;
        if (n > len) n = len;
        memcpy(o + 16, h->pipe_out + h->pipe_pos, n);
        h->pipe_pos += n;
    } else {
        if (h->kind != 2) return err_body(x, ST_INVALID_DEVICE_REQ);
        if (off >= h->f.size) return err_body(x, ST_END_OF_FILE);
        if (off + len > h->f.size) len = (uint32_t)(h->f.size - off);
        int r = bm_fat_read_at(&h->f, off, o + 16, len);
        if (r < 0) return err_body(x, ST_ACCESS_DENIED);
        n = (uint32_t)r;
    }
    p32(o + 4, n);
    return 16 + n;
}

static uint32_t do_write(ctx_t *x)
{
    const uint8_t *b = body(x);
    handle_t *h = h_get(x, b + 16);
    if (!h) return err_body(x, ST_FILE_CLOSED);
    uint32_t doff = g16(b + 2), len = g32(b + 4);
    uint64_t off = g64(b + 8);
    if (doff + len > x->rqn) return err_body(x, ST_INVALID_PARAMETER);
    if (h->kind == 3) {                               /* an RPC call into the pipe */
        if (h->pipe_out) SMB_FREE(h->pipe_out);
        h->pipe_out = SMB_ALLOC(4096);
        h->pipe_len = h->pipe_out ? rpc_call(x->rq + doff, len, h->pipe_out, 4096) : 0;
        h->pipe_pos = 0;
    } else {
        if (h->kind != 2) return err_body(x, ST_INVALID_DEVICE_REQ);
        if (bm_smb_in_use(h->path)) return err_body(x, ST_SHARING_VIOLATION);
        if (len) {
            int r = bm_fat_write_at(&h->f, off, x->rq + doff, len);
            if (r == BM_FAT_E_FULL) return err_body(x, ST_DISK_FULL);
            if (r < 0) return err_body(x, ST_ACCESS_DENIED);
        }
    }
    uint8_t *o = ob(x);
    memset(o, 0, 17);
    p16(o, 17);
    p32(o + 4, len);
    return 17;
}

static uint32_t do_ioctl(ctx_t *x)
{
    const uint8_t *b = body(x);
    uint32_t code = g32(b + 4);
    uint32_t io = g32(b + 24), ic = g32(b + 28);
    if (code == 0x0011C017u) {                       /* pipe transceive: srvsvc */
        handle_t *h = h_get(x, b + 8);
        if (!h || h->kind != 3) return err_body(x, ST_INVALID_HANDLE);
        if (io + ic > x->rqn) return err_body(x, ST_INVALID_PARAMETER);
        uint8_t *o = ob(x);
        memset(o, 0, 48);
        p16(o, 49);
        p32(o + 4, code);
        memcpy(o + 8, b + 8, 16);
        uint32_t n = rpc_call(x->rq + io, ic, o + 48, x->cap - 48);
        if (!n) return err_body(x, ST_INVALID_PARAMETER);
        p32(o + 24, 112); p32(o + 28, 0);
        p32(o + 32, 112); p32(o + 36, n);
        return 48 + n;
    }
    if (code == 0x00060194u) return err_body(x, ST_NOT_FOUND);                 /* DFS referral: no DFS */
    return err_body(x, ST_NOT_SUPPORTED);
}

/* one directory entry of class cls; 0 = did not fit */
static uint32_t dir_entry(uint8_t *d, uint32_t room, int cls, const char *name, int dir, uint64_t size, uint32_t mtime, uint64_t id)
{
    uint32_t nl = (uint32_t)u16_len(name);
    uint32_t fix = cls == 1 ? 64 : cls == 2 ? 68 : cls == 3 ? 94 : cls == 12 ? 12 : cls == 37 ? 104 : 80;
    uint32_t len = fix + nl;
    if (len > room) return 0;
    memset(d, 0, fix);
    if (cls == 12) {
        p32(d + 8, nl);
        u16_out(d + 12, name);
        return len;
    }
    put_times(d + 8, ft_dos(mtime));
    p64(d + 40, size);
    p64(d + 48, (size + 4095) & ~4095ull);
    p32(d + 56, attrs_of(dir));
    p32(d + 60, nl);
    if (cls == 37) p64(d + 96, id);
    if (cls == 38) p64(d + 72, id);
    u16_out(d + fix, name);
    return len;
}

static const char *const root_names[5] = { "rom", "adf", "hdf", "hdd", "config" };

static uint32_t do_query_directory(ctx_t *x)
{
    const uint8_t *b = body(x);
    handle_t *h = h_get(x, b + 8);
    if (!h) return err_body(x, ST_FILE_CLOSED);
    if (h->kind != 0 && h->kind != 1) return err_body(x, ST_NOT_A_DIRECTORY);
    int cls = b[2];
    uint32_t flags = b[3];
    if (cls != 1 && cls != 2 && cls != 3 && cls != 12 && cls != 37 && cls != 38) return err_body(x, ST_INVALID_INFO_CLASS);
    uint32_t no = g16(b + 24), nl = g16(b + 26), outmax = g32(b + 28);
    char pat[MAXNAME];
    int k = 0;
    for (uint32_t i = 0; i + 1 < nl && no + i + 1 < x->rqn && k < MAXNAME - 1; i += 2) { uint32_t ch = g16(x->rq + no + i); pat[k++] = ch < 0x100 ? (char)ch : '?'; }
    pat[k] = 0;
    if (!pat[0]) strcpy(pat, "*");
    if (flags & 0x11) { h->pos = 0; h->returned = 0; if (flags & 0x10) h->listed = 0; }   /* restart, reopen */
    if (!h->listed) {
        if (h->ents) { SMB_FREE(h->ents); h->ents = 0; }
        h->nents = 0;
        if (h->kind == 0) {
            lst_t l = { 0, 0, 0 };
            for (int i = 0; i < 5; i++) {
                char p[16] = "amiga/";
                strcat(p, root_names[i]);
                bm_file_t f;
                if (bm_fat_find(p, &f) == 0) { strcpy(f.name, root_names[i]); list_cb(&f, &l); }
            }
            h->ents = l.e; h->nents = l.n;
        } else {
            lst_t l = { 0, 0, 0 };
            bm_fat_list(h->path, list_cb, &l);
            h->ents = l.e; h->nents = l.n;
        }
        h->listed = 1;
    }
    if (outmax > x->cap - 8) outmax = x->cap - 8;
    uint8_t *o = ob(x);
    memset(o, 0, 8);
    p16(o, 9);
    p16(o + 2, 72);
    uint8_t *d = o + 8;
    uint32_t used = 0, last = 0, count = 0;
    int single = (flags & 2) != 0;
    /* positions: 0 ".", 1 "..", then the entries */
    while (h->pos < h->nents + 2) {
        const char *nm; int dir; uint64_t sz; uint32_t mt;
        if (h->pos < 2) { nm = h->pos ? ".." : "."; dir = 1; sz = 0; mt = h->f.mtime; }
        else { dent_t *e = &h->ents[h->pos - 2]; nm = e->name; dir = e->dir; sz = e->size; mt = e->mtime; }
        if (!wild(pat, nm)) { h->pos++; continue; }
        uint32_t at = (used + 7) & ~7u;
        if (at > outmax) break;
        uint32_t n = dir_entry(d + at, outmax - at, cls, nm, dir, sz, mt, (uint64_t)h->pos + 0x1000);
        if (!n) break;
        if (count) p32(d + last, at - last);
        last = at; used = at + n; count++;
        h->pos++;
        if (single) break;
    }
    if (!count) return err_body(x, h->returned ? ST_NO_MORE_FILES : ST_NO_SUCH_FILE);
    h->returned = 1;
    p32(o + 4, used);
    return 8 + used;
}

static uint32_t fs_space(uint64_t *total, uint64_t *avail)
{
    uint64_t t = 0, f = 0;
    if (bm_fat_space(&t, &f)) { t = 1ull << 32; f = 0; }
    *total = t / 4096; *avail = f / 4096;
    return 0;
}

static uint32_t do_query_info(ctx_t *x)
{
    const uint8_t *b = body(x);
    handle_t *h = h_get(x, b + 24);
    if (!h) return err_body(x, ST_FILE_CLOSED);
    int type = b[2], cls = b[3];
    uint32_t outmax = g32(b + 4);
    uint8_t *o = ob(x);
    memset(o, 0, 8);
    p16(o, 9);
    p16(o + 2, 72);
    uint8_t d[600];
    memset(d, 0, sizeof d);
    uint32_t n = 0;
    int dir = h->kind == 0 || h->kind == 1;
    uint64_t sz = h->kind == 2 ? h->f.size : 0, alloc = (sz + 4095) & ~4095ull;
    uint64_t ft = h->kind == 3 ? ft_now() : ft_dos(h->f.mtime);
    uint32_t at = h->kind == 3 ? 0x80u : attrs_of(dir);
    const char *nm = h->kind == 0 ? "\\" : strrchr(h->path, '/') ? strrchr(h->path, '/') + 1 : h->path;
    if (type == 1) {
        switch (cls) {
        case 4: put_times(d, ft); p32(d + 32, at); n = 40; break;
        case 5: p64(d, alloc); p64(d + 8, sz); p32(d + 16, 1); d[20] = (uint8_t)h->del; d[21] = (uint8_t)dir; n = 24; break;
        case 6: p64(d, (uint64_t)(h - x->c->h) + 0x100); n = 8; break;
        case 7: n = 4; break;
        case 8: p32(d, h->access); n = 4; break;
        case 14: n = 8; break;
        case 16: n = 4; break;
        case 17: n = 4; break;
        case 18: {
            put_times(d, ft); p32(d + 32, at);
            p64(d + 40, alloc); p64(d + 48, sz); p32(d + 56, 1); d[60] = (uint8_t)h->del; d[61] = (uint8_t)dir;
            p64(d + 64, (uint64_t)(h - x->c->h) + 0x100);
            p32(d + 76, h->access);
            uint32_t l = (uint32_t)u16_len(nm);
            p32(d + 96, l);
            u16_out(d + 100, nm);
            n = 100 + l;
            break;
        }
        case 22:
            if (dir) { n = 0; break; }
            p32(d + 4, 14); p64(d + 8, sz); p64(d + 16, alloc); u16_out(d + 24, "::$DATA"); n = 38;
            break;
        case 34: put_times(d, ft); p64(d + 32, alloc); p64(d + 40, sz); p32(d + 48, at); n = 56; break;
        case 35: p32(d, at); n = 8; break;
        default: return err_body(x, ST_INVALID_INFO_CLASS);
        }
    } else if (type == 2) {
        uint64_t tot, av;
        fs_space(&tot, &av);
        switch (cls) {
        case 1: { p64(d, ft_now()); p32(d + 8, 0x50693430u); uint32_t l = (uint32_t)u16_out(d + 18, "PI4000"); p32(d + 12, l); n = 18 + l; break; }
        case 3: p64(d, tot); p64(d + 8, av); p32(d + 16, 8); p32(d + 20, 512); n = 24; break;
        case 4: p32(d, 7); p32(d + 4, 0x10); n = 8; break;                    /* disk, remote */
        case 5: { p32(d, 0x00000006u); p32(d + 4, 255); uint32_t l = (uint32_t)u16_out(d + 12, "exFAT"); p32(d + 8, l); n = 12 + l; break; }
        case 7: p64(d, tot); p64(d + 8, av); p64(d + 16, av); p32(d + 24, 8); p32(d + 28, 512); n = 32; break;
        case 11: for (int i = 0; i < 4; i++) p32(d + 4 * i, 512); n = 28; break;
        default: return err_body(x, ST_INVALID_INFO_CLASS);
        }
    } else if (type == 3) {
        /* security: a self-relative descriptor with no DACL - everyone may */
        d[0] = 1; p16(d + 2, 0x8004u); n = 20;
    } else return err_body(x, ST_NOT_SUPPORTED);
    if (n > outmax) {
        if (type == 1 && (cls == 18 || cls == 22)) { n = outmax; x->status = ST_BUFFER_OVERFLOW; }
        else return err_body(x, ST_INFO_LENGTH_MISMATCH);
    }
    memcpy(o + 8, d, n);
    p32(o + 4, n);
    return 8 + (n ? n : 1);
}

static uint32_t do_set_info(ctx_t *x)
{
    const uint8_t *b = body(x);
    handle_t *h = h_get(x, b + 16);
    if (!h) return err_body(x, ST_FILE_CLOSED);
    int type = b[2], cls = b[3];
    uint32_t bl = g32(b + 4), bo = g16(b + 8);
    if (bo + bl > x->rqn) return err_body(x, ST_INVALID_PARAMETER);
    const uint8_t *d = x->rq + bo;
    uint8_t *o = ob(x);
    p16(o, 2); o[2] = 0; o[3] = 0;
    if (type != 1) return 2;                                             /* security, quota: fine */
    switch (cls) {
    case 4: case 19: return 2;                                           /* times, allocation */
    case 13: case 64: {                                                  /* delete */
        int del = cls == 13 ? d[0] != 0 : (g32(d) & 1) != 0;
        if (del && (h->kind == 0 || is_root4(h->path) || bm_smb_in_use(h->path))) { kprintf("[SMB] refused: delete %s\n", h->path); return err_body(x, h->kind == 0 || is_root4(h->path) ? ST_WRITE_PROTECTED : ST_SHARING_VIOLATION); }
        if (del && h->kind == 1) {
            lst_t l = { 0, 0, 0 };
            bm_fat_list(h->path, list_cb, &l);
            int n = l.n;
            if (l.e) SMB_FREE(l.e);
            if (n) return err_body(x, ST_DIRECTORY_NOT_EMPTY);
        }
        h->del = del;
        return 2;
    }
    case 20: {                                                           /* end of file */
        if (h->kind != 2) return err_body(x, ST_INVALID_PARAMETER);
        if (bm_smb_in_use(h->path)) return err_body(x, ST_SHARING_VIOLATION);
        if (bm_fat_truncate(&h->f, g64(d))) return err_body(x, ST_DISK_FULL);
        return 2;
    }
    case 10: {                                                           /* rename */
        if (bl < 20) return err_body(x, ST_INVALID_PARAMETER);
        int replace = d[0] != 0;
        uint32_t fl = g32(d + 16);
        if (20 + fl > bl) return err_body(x, ST_INVALID_PARAMETER);
        char to[300];
        int root = 0;
        int rc = name_in(d + 20, fl, to, sizeof to, &root);
        if (rc || root || is_root4(to) || h->kind == 0 || is_root4(h->path)) { kprintf("[SMB] refused: rename %s\n", h->path); return err_body(x, rc && rc != -2 ? ST_OBJECT_NAME_INVALID : ST_WRITE_PROTECTED); }
        if (bm_smb_in_use(h->path) || bm_smb_in_use(to)) return err_body(x, ST_SHARING_VIOLATION);
        bm_file_t tf;
        if (bm_fat_find(to, &tf) == 0) {
            if (dos_name_eq(to, h->path)) { /* only the case changes: allowed */ }
            else if (!replace || tf.is_dir) return err_body(x, ST_NAME_COLLISION);
            else bm_fat_delete(to);
        }
        char dir[300];
        strcpy(dir, to);
        char *s = strrchr(dir, '/');
        *s = 0;
        int r = bm_fat_rename(h->path, dir, s + 1);
        kprintf("[SMB] rename %s -> %s: %d\n", h->path, to, r);
        if (r) return err_body(x, r == BM_FAT_E_EXISTS ? ST_NAME_COLLISION : r == BM_FAT_E_NOTFOUND ? ST_PATH_NOT_FOUND : ST_ACCESS_DENIED);
        strcpy(h->path, to);
        bm_fat_find(h->path, &h->f);
        return 2;
    }
    default:
        return err_body(x, ST_INVALID_INFO_CLASS);
    }
}

static uint32_t simple(ctx_t *x) { uint8_t *o = ob(x); p16(o, 4); o[2] = 0; o[3] = 0; return 4; }

static void sign(smb_conn_t *c, uint8_t *h, uint32_t len)
{
    p32(h + 16, g32(h + 16) | 0x8u);
    memset(h + 48, 0, 16);
    uint8_t mac[32];
    bm_hmac_sha256(c->key, 16, h, len, mac);
    memcpy(h + 48, mac, 16);
}

/* one NetBIOS message (without its 4-byte length) -> the answer into out
   (with the 4 bytes); returns its length, 0 = none */
uint32_t bm_smb_process(smb_conn_t *c, const uint8_t *m, uint32_t n, uint8_t *out, uint32_t cap)
{
    if (!smb_start_time) smb_start_time = ft_now();
    if (n >= 4 && m[0] == 0xff && m[1] == 'S' && m[2] == 'M' && m[3] == 'B') {
        /* SMB1 negotiate from an older client: answer in SMB2, as Windows does */
        if (n < 37 || m[4] != 0x72) return 0;
        int has2 = 0, wild2 = 0;
        for (uint32_t i = 32; i + 9 < n; i++) {
            if (!memcmp(m + i, "SMB 2.002", 9)) has2 = 1;
            if (!memcmp(m + i, "SMB 2.???", 9)) wild2 = 1;
        }
        if (!has2 && !wild2) return 0;
        uint8_t *rs = out + 4;
        memset(rs, 0, 64);
        rs[0] = 0xfe; rs[1] = 'S'; rs[2] = 'M'; rs[3] = 'B';
        p16(rs + 4, 64);
        p16(rs + 14, 1);
        p32(rs + 16, 1);
        ctx_t x = { c, rs, 64, rs, cap - 4 - 64, 0, 0 };
        uint32_t bl = do_negotiate(&x, 1, wild2);
        uint32_t tot = 64 + bl;
        out[0] = 0; out[1] = (uint8_t)(tot >> 16); out[2] = (uint8_t)(tot >> 8); out[3] = (uint8_t)tot;
        return tot + 4;
    }
    uint32_t pos = 0, opos = 4, prev_hdr = 0;
    uint64_t fid_last = 0;
    uint64_t last_sess = 0; uint32_t last_tree = 0;
    while (pos + 64 <= n) {
        const uint8_t *rq = m + pos;
        if (rq[0] != 0xfe || rq[1] != 'S' || rq[2] != 'M' || rq[3] != 'B') break;
        uint32_t next = g32(rq + 20);
        uint32_t rqn = next ? next : n - pos;
        if (pos + rqn > n) break;
        uint16_t cmd = g16(rq + 12);
        uint32_t flags = g32(rq + 16);
        int related = (flags & 0x4) != 0;
        {   uint32_t a = 4 + ((opos - 4 + 7) & ~7u);        /* 8-aligned from the message start */
            while (opos < a) out[opos++] = 0;                /* padding: part of the previous answer */
        }
        if (opos + 64 + 128 > cap) break;
        uint8_t *rs = out + opos;
        memset(rs, 0, 64);
        memcpy(rs, rq, 64);
        p32(rs + 8, 0);
        p32(rs + 16, 0x1u | (related ? 0x4u : 0));
        p32(rs + 20, 0);
        uint32_t cr = g16(rq + 14);
        p16(rs + 14, cr < 1 ? 1 : cr > 64 ? 64 : cr);
        if (related) {
            if (g64(rq + 40) == 0xffffffffffffffffull) p64(rs + 40, last_sess);
            if (g32(rq + 36) == 0xffffffffu) p32(rs + 36, last_tree);
        }
        ctx_t x = { c, rq, rqn, rs, cap - opos - 64, 0, fid_last };
        /* the request with the session/tree filled in, for the handlers */
        uint8_t hdrcopy[64];
        memcpy(hdrcopy, rq, 64);
        if (related) { memcpy(hdrcopy + 36, rs + 36, 4); memcpy(hdrcopy + 40, rs + 40, 8); }
        uint8_t *tmp = 0;
        if (related) {
            tmp = SMB_ALLOC(rqn);
            if (!tmp) break;
            memcpy(tmp, hdrcopy, 64);
            memcpy(tmp + 64, rq + 64, rqn - 64);
            x.rq = tmp;
        }
        uint32_t bl;
        int need_sess = cmd != CMD_NEGOTIATE && cmd != CMD_SESSION_SETUP && cmd != CMD_ECHO;
        uint64_t sid = g64(x.rq + 40);
        if (need_sess && (c->sess_state != 2 || sid != c->sess_id)) bl = err_body(&x, ST_USER_SESSION_DELETED);
        else switch (cmd) {
        case CMD_NEGOTIATE: bl = do_negotiate(&x, 0, 0); break;
        case CMD_SESSION_SETUP: bl = do_session_setup(&x); break;
        case CMD_LOGOFF: c->sess_state = 0; bl = simple(&x); break;
        case CMD_TREE_CONNECT: bl = do_tree_connect(&x); break;
        case CMD_TREE_DISCONNECT: bl = simple(&x); break;
        case CMD_CREATE: bl = do_create(&x); break;
        case CMD_CLOSE: bl = do_close(&x); break;
        case CMD_FLUSH: bl = simple(&x); break;
        case CMD_READ: bl = do_read(&x); break;
        case CMD_WRITE: bl = do_write(&x); break;
        case CMD_LOCK: bl = simple(&x); break;
        case CMD_IOCTL: bl = do_ioctl(&x); break;
        case CMD_ECHO: bl = simple(&x); break;
        case CMD_QUERY_DIRECTORY: bl = do_query_directory(&x); break;
        case CMD_CHANGE_NOTIFY: bl = err_body(&x, ST_NOT_SUPPORTED); break;
        case CMD_QUERY_INFO: bl = do_query_info(&x); break;
        case CMD_SET_INFO: bl = do_set_info(&x); break;
        case CMD_CANCEL: bl = 0; break;
        default: bl = err_body(&x, ST_NOT_SUPPORTED); break;
        }
        if (tmp) SMB_FREE(tmp);
        if (cmd == CMD_CREATE) fid_last = x.status == ST_OK ? x.fid_last : 0;
        last_sess = g64(rs + 40); last_tree = g32(rs + 36);
        if (cmd == CMD_CANCEL) { pos += rqn; if (!next) break; continue; }
        p32(rs + 8, x.status);
        uint32_t rlen = 64 + bl;
        if (prev_hdr) p32(out + prev_hdr + 20, (opos - prev_hdr));
        /* sign: an authenticated (not guest) session, and the request was signed or it is the final setup */
        int signed_rq = (flags & 0x8u) != 0;
        if (c->signing && c->sess_state == 2 && (signed_rq || (cmd == CMD_SESSION_SETUP && x.status == ST_OK)))
            rs[16] |= 0x8;
        prev_hdr = opos;
        opos += rlen;
        if (!next) break;
        pos += next;
    }
    if (!prev_hdr) return 0;
    /* compound: each response padded to 8, NextCommand set (done above);
       signatures over each piece, with its padding, once all are in place */
    uint32_t h = 4;
    for (;;) {
        uint8_t *rs = out + h;
        uint32_t nx = g32(rs + 20);
        uint32_t len = nx ? nx : opos - h;              /* with its padding */
        if (rs[16] & 0x8) sign(c, rs, len);
        if (!nx) break;
        h += nx;
    }
    uint32_t tot = opos - 4;
    out[0] = 0; out[1] = (uint8_t)(tot >> 16); out[2] = (uint8_t)(tot >> 8); out[3] = (uint8_t)tot;
    return opos;
}
