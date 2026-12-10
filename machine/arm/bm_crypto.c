/* bm_crypto.c — Pi4000: the hashes SMB and WPA2 need (v1.28): MD4 and MD5 (NTLM),
 * HMAC-MD5 (NTLMv2), RC4 (NTLM key exchange), SHA-256 and HMAC-SHA256 (SMB2
 * message signing). Written from RFC 1320, RFC 1321, RFC 2104, FIPS 180-4.
 * Byte-order independent (the kernel runs big-endian).
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "bm_crypto.h"

static inline uint32_t rol(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
static inline uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
static inline uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline void ple32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static inline uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static inline void pbe32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

/* ---- MD4 / MD5: the same padding, little-endian lengths ---- */

static void md4_block(uint32_t h[4], const uint8_t *b)
{
    uint32_t x[16], a = h[0], bb = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 16; i++) x[i] = le32(b + 4 * i);
#define F(x, y, z) (((x) & (y)) | (~(x) & (z)))
#define G(x, y, z) (((x) & (y)) | ((x) & (z)) | ((y) & (z)))
#define H(x, y, z) ((x) ^ (y) ^ (z))
    static const int r1[4] = { 3, 7, 11, 19 }, r2[4] = { 3, 5, 9, 13 }, r3[4] = { 3, 9, 11, 15 };
    for (int i = 0; i < 16; i++) {
        uint32_t t = a + F(bb, c, d) + x[i];
        t = rol(t, r1[i % 4]);
        a = d; d = c; c = bb; bb = t;
    }
    static const int o2[16] = { 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15 };
    for (int i = 0; i < 16; i++) {
        uint32_t t = a + G(bb, c, d) + x[o2[i]] + 0x5a827999u;
        t = rol(t, r2[i % 4]);
        a = d; d = c; c = bb; bb = t;
    }
    static const int o3[16] = { 0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15 };
    for (int i = 0; i < 16; i++) {
        uint32_t t = a + H(bb, c, d) + x[o3[i]] + 0x6ed9eba1u;
        t = rol(t, r3[i % 4]);
        a = d; d = c; c = bb; bb = t;
    }
#undef F
#undef G
#undef H
    h[0] += a; h[1] += bb; h[2] += c; h[3] += d;
}

static const uint32_t md5_k[64] = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391 };
static const int md5_r[64] = {
    7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
    5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
    4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
    6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21 };

static void md5_block(uint32_t h[4], const uint8_t *b)
{
    uint32_t x[16], a = h[0], bb = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 16; i++) x[i] = le32(b + 4 * i);
    for (int i = 0; i < 64; i++) {
        uint32_t f; int g;
        if (i < 16)      { f = (bb & c) | (~bb & d); g = i; }
        else if (i < 32) { f = (d & bb) | (~d & c); g = (5 * i + 1) % 16; }
        else if (i < 48) { f = bb ^ c ^ d; g = (3 * i + 5) % 16; }
        else             { f = c ^ (bb | ~d); g = (7 * i) % 16; }
        uint32_t t = d;
        d = c; c = bb;
        bb = bb + rol(a + f + md5_k[i] + x[g], md5_r[i]);
        a = t;
    }
    h[0] += a; h[1] += bb; h[2] += c; h[3] += d;
}

static void md_x(int md5, const uint8_t *m, size_t n, uint8_t out[16])
{
    uint32_t h[4] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 };
    size_t i = 0;
    for (; i + 64 <= n; i += 64) (md5 ? md5_block : md4_block)(h, m + i);
    uint8_t b[128];
    size_t r = n - i;
    memcpy(b, m + i, r);
    b[r++] = 0x80;
    size_t tot = r <= 56 ? 64 : 128;
    memset(b + r, 0, tot - r);
    uint64_t bits = (uint64_t)n * 8;
    for (int k = 0; k < 8; k++) b[tot - 8 + k] = (uint8_t)(bits >> (8 * k));
    (md5 ? md5_block : md4_block)(h, b);
    if (tot == 128) (md5 ? md5_block : md4_block)(h, b + 64);
    for (int k = 0; k < 4; k++) ple32(out + 4 * k, h[k]);
}
void bm_md4(const void *m, size_t n, uint8_t out[16]) { md_x(0, m, n, out); }
void bm_md5(const void *m, size_t n, uint8_t out[16]) { md_x(1, m, n, out); }

/* HMAC-MD5 over up to three pieces (NTLMv2 joins challenge and blob) */
void bm_hmac_md5(const uint8_t *key, size_t kl, const void *a, size_t al, const void *b, size_t bl, uint8_t out[16])
{
    uint8_t k[64], kh[16];
    if (kl > 64) { bm_md5(key, kl, kh); key = kh; kl = 16; }
    memset(k, 0, 64);
    memcpy(k, key, kl);
    size_t n = 64 + al + bl;
    uint8_t stackbuf[2048];
    uint8_t *t = stackbuf;
    if (n > sizeof stackbuf) return;              /* not needed bigger here */
    for (int i = 0; i < 64; i++) t[i] = k[i] ^ 0x36;
    if (al) memcpy(t + 64, a, al);
    if (bl) memcpy(t + 64 + al, b, bl);
    uint8_t in[16];
    bm_md5(t, n, in);
    uint8_t o[80];
    for (int i = 0; i < 64; i++) o[i] = k[i] ^ 0x5c;
    memcpy(o + 64, in, 16);
    bm_md5(o, 80, out);
}

void bm_rc4(const uint8_t *key, size_t kl, uint8_t *data, size_t n)
{
    uint8_t s[256];
    for (int i = 0; i < 256; i++) s[i] = (uint8_t)i;
    for (int i = 0, j = 0; i < 256; i++) {
        j = (j + s[i] + key[i % kl]) & 255;
        uint8_t t = s[i]; s[i] = s[j]; s[j] = t;
    }
    for (size_t k = 0, i = 0, j = 0; k < n; k++) {
        i = (i + 1) & 255;
        j = (j + s[i]) & 255;
        uint8_t t = s[i]; s[i] = s[j]; s[j] = t;
        data[k] ^= s[(s[i] + s[j]) & 255];
    }
}

/* ---- SHA-256 (streaming) ---- */

static const uint32_t sk[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };

static void sha_block(uint32_t h[8], const uint8_t *b)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = be32(b + 4 * i);
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = hh + S1 + ch + sk[i] + w[i];
        uint32_t S0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22);
        uint32_t mj = (a & bb) ^ (a & c) ^ (bb & c);
        uint32_t t2 = S0 + mj;
        hh = g; g = f; f = e; e = d + t1; d = c; c = bb; bb = a; a = t1 + t2;
    }
    h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void bm_sha256_init(bm_sha256_t *s)
{
    static const uint32_t iv[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    memcpy(s->h, iv, sizeof iv);
    s->n = 0; s->len = 0;
}
void bm_sha256_update(bm_sha256_t *s, const void *m, size_t n)
{
    const uint8_t *p = m;
    s->len += n;
    while (n) {
        size_t k = 64 - s->n;
        if (k > n) k = n;
        memcpy(s->buf + s->n, p, k);
        s->n += k; p += k; n -= k;
        if (s->n == 64) { sha_block(s->h, s->buf); s->n = 0; }
    }
}
void bm_sha256_final(bm_sha256_t *s, uint8_t out[32])
{
    uint64_t bits = s->len * 8;
    uint8_t pad = 0x80;
    bm_sha256_update(s, &pad, 1);
    uint8_t z = 0;
    while (s->n != 56) bm_sha256_update(s, &z, 1);
    uint8_t lb[8];
    for (int k = 0; k < 8; k++) lb[k] = (uint8_t)(bits >> (56 - 8 * k));
    bm_sha256_update(s, lb, 8);
    for (int k = 0; k < 8; k++) pbe32(out + 4 * k, s->h[k]);
}

/* HMAC-SHA256 of one message (SMB2 signing: up to 64 KB + headers) */
void bm_hmac_sha256(const uint8_t *key, size_t kl, const void *m, size_t n, uint8_t out[32])
{
    uint8_t k[64], kh[32];
    if (kl > 64) {
        bm_sha256_t s; bm_sha256_init(&s); bm_sha256_update(&s, key, kl); bm_sha256_final(&s, kh);
        key = kh; kl = 32;
    }
    memset(k, 0, 64);
    memcpy(k, key, kl);
    uint8_t ip[64], op[64], in[32];
    for (int i = 0; i < 64; i++) { ip[i] = k[i] ^ 0x36; op[i] = k[i] ^ 0x5c; }
    bm_sha256_t s;
    bm_sha256_init(&s); bm_sha256_update(&s, ip, 64); bm_sha256_update(&s, m, n); bm_sha256_final(&s, in);
    bm_sha256_init(&s); bm_sha256_update(&s, op, 64); bm_sha256_update(&s, in, 32); bm_sha256_final(&s, out);
}

/* ==== v1.28: WPA2 (bm_wpa.c) - SHA-1, HMAC-SHA1, PBKDF2, the 802.11 PRF,
   AES-128 and the AES key unwrap. FIPS 180-4, RFC 2104, RFC 2898, IEEE
   802.11-2016 12.7.1.2, FIPS 197, RFC 3394. ==== */

static void sha1_block(uint32_t h[5], const uint8_t *b)
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++) w[i] = be32(b + 4 * i);
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)      { f = (bb & c) | (~bb & d);           k = 0x5a827999u; }
        else if (i < 40) { f = bb ^ c ^ d;                     k = 0x6ed9eba1u; }
        else if (i < 60) { f = (bb & c) | (bb & d) | (c & d);  k = 0x8f1bbcdcu; }
        else             { f = bb ^ c ^ d;                     k = 0xca62c1d6u; }
        uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rol(bb, 30); bb = a; a = t;
    }
    h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e;
}
void bm_sha1_init(bm_sha1_t *s)
{
    s->h[0] = 0x67452301u; s->h[1] = 0xefcdab89u; s->h[2] = 0x98badcfeu; s->h[3] = 0x10325476u; s->h[4] = 0xc3d2e1f0u;
    s->n = 0; s->len = 0;
}
void bm_sha1_update(bm_sha1_t *s, const void *m, size_t n)
{
    const uint8_t *p = m;
    s->len += n;
    while (n) {
        size_t k = 64 - s->n;
        if (k > n) k = n;
        memcpy(s->buf + s->n, p, k);
        s->n += k; p += k; n -= k;
        if (s->n == 64) { sha1_block(s->h, s->buf); s->n = 0; }
    }
}
void bm_sha1_final(bm_sha1_t *s, uint8_t out[20])
{
    uint64_t bits = s->len * 8;
    uint8_t z = 0x80;
    bm_sha1_update(s, &z, 1);
    z = 0;
    while (s->n != 56) bm_sha1_update(s, &z, 1);
    uint8_t l[8];
    for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
    bm_sha1_update(s, l, 8);
    for (int i = 0; i < 5; i++) pbe32(out + 4 * i, s->h[i]);
}
void bm_hmac_sha1(const uint8_t *key, size_t kl, const void *m, size_t n, uint8_t out[20])
{
    uint8_t k[64], t[20];
    memset(k, 0, sizeof k);
    if (kl > 64) { bm_sha1_t s; bm_sha1_init(&s); bm_sha1_update(&s, key, kl); bm_sha1_final(&s, k); }
    else memcpy(k, key, kl);
    bm_sha1_t s;
    for (int i = 0; i < 64; i++) k[i] ^= 0x36;
    bm_sha1_init(&s); bm_sha1_update(&s, k, 64); bm_sha1_update(&s, m, n); bm_sha1_final(&s, t);
    for (int i = 0; i < 64; i++) k[i] ^= 0x36 ^ 0x5c;
    bm_sha1_init(&s); bm_sha1_update(&s, k, 64); bm_sha1_update(&s, t, 20); bm_sha1_final(&s, out);
}
/* the WPA2 key from the passphrase: PBKDF2-HMAC-SHA1, 4096 rounds, 32 bytes */
void bm_wpa_psk(const char *pass, const uint8_t *ssid, size_t sl, uint8_t out[32])
{
    size_t pl = strlen(pass);
    for (uint32_t blk = 1; blk <= 2; blk++) {
        uint8_t m[36], u[20], t[20];
        memcpy(m, ssid, sl);
        pbe32(m + sl, blk);
        bm_hmac_sha1((const uint8_t *)pass, pl, m, sl + 4, u);
        memcpy(t, u, 20);
        for (int i = 1; i < 4096; i++) {
            bm_hmac_sha1((const uint8_t *)pass, pl, u, 20, u);
            for (int j = 0; j < 20; j++) t[j] ^= u[j];
        }
        memcpy(out + (blk - 1) * 20, t, blk == 1 ? 20 : 12);
    }
}
/* PRF-n (IEEE 802.11): HMAC-SHA1(K, A || 0 || B || i) */
void bm_wpa_prf(const uint8_t *key, size_t kl, const char *label, const uint8_t *b, size_t bl, uint8_t *out, size_t ol)
{
    uint8_t m[128], h[20];
    size_t ll = strlen(label);
    memcpy(m, label, ll);
    m[ll] = 0;
    memcpy(m + ll + 1, b, bl);
    for (uint8_t i = 0; ol; i++) {
        m[ll + 1 + bl] = i;
        bm_hmac_sha1(key, kl, m, ll + 2 + bl, h);
        size_t k = ol < 20 ? ol : 20;
        memcpy(out, h, k);
        out += k; ol -= k;
    }
}

/* ---- AES-128 ---- */
static uint8_t sbox[256], isbox[256];
static int aes_ready;
static uint8_t xt(uint8_t x) { return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }
static uint8_t gmul(uint8_t a, uint8_t b) { uint8_t r = 0; while (b) { if (b & 1) r ^= a; a = xt(a); b >>= 1; } return r; }
static void aes_tables(void)
{
    /* the S-box from the inverse in GF(2^8) and the affine map */
    uint8_t p = 1, q = 1;
    do {
        p = (uint8_t)(p ^ (p << 1) ^ ((p & 0x80) ? 0x1b : 0));
        q ^= (uint8_t)(q << 1); q ^= (uint8_t)(q << 2); q ^= (uint8_t)(q << 4);
        if (q & 0x80) q ^= 0x09;
        uint8_t x = (uint8_t)(q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4));
        sbox[p] = x ^ 0x63;
    } while (p != 1);
    sbox[0] = 0x63;
    for (int i = 0; i < 256; i++) isbox[sbox[i]] = (uint8_t)i;
    aes_ready = 1;
}
void bm_aes128_key(bm_aes_t *a, const uint8_t key[16])
{
    if (!aes_ready) aes_tables();
    uint8_t *w = a->rk;
    memcpy(w, key, 16);
    uint8_t rc = 1;
    for (int i = 16; i < 176; i += 4) {
        uint8_t t[4] = { w[i - 4], w[i - 3], w[i - 2], w[i - 1] };
        if (i % 16 == 0) {
            uint8_t u = t[0];
            t[0] = (uint8_t)(sbox[t[1]] ^ rc); t[1] = sbox[t[2]]; t[2] = sbox[t[3]]; t[3] = sbox[u];
            rc = xt(rc);
        }
        for (int j = 0; j < 4; j++) w[i + j] = w[i - 16 + j] ^ t[j];
    }
}
void bm_aes128_enc(const bm_aes_t *a, const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ a->rk[i];
    for (int r = 1; r <= 10; r++) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) t[i] = sbox[s[(i + 4 * (i % 4)) % 16]];   /* SubBytes + ShiftRows */
        if (r < 10)
            for (int c = 0; c < 4; c++) {
                uint8_t *x = t + 4 * c, a0 = x[0], a1 = x[1], a2 = x[2], a3 = x[3];
                x[0] = (uint8_t)(xt(a0) ^ xt(a1) ^ a1 ^ a2 ^ a3);
                x[1] = (uint8_t)(a0 ^ xt(a1) ^ xt(a2) ^ a2 ^ a3);
                x[2] = (uint8_t)(a0 ^ a1 ^ xt(a2) ^ xt(a3) ^ a3);
                x[3] = (uint8_t)(xt(a0) ^ a0 ^ a1 ^ a2 ^ xt(a3));
            }
        for (int i = 0; i < 16; i++) s[i] = t[i] ^ a->rk[16 * r + i];
    }
    memcpy(out, s, 16);
}
void bm_aes128_dec(const bm_aes_t *a, const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ a->rk[160 + i];
    for (int r = 9; r >= 0; r--) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) t[(i + 4 * (i % 4)) % 16] = isbox[s[i]];   /* InvShiftRows + InvSubBytes */
        for (int i = 0; i < 16; i++) t[i] ^= a->rk[16 * r + i];
        if (r > 0)
            for (int c = 0; c < 4; c++) {
                uint8_t *x = t + 4 * c, a0 = x[0], a1 = x[1], a2 = x[2], a3 = x[3];
                x[0] = (uint8_t)(gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9));
                x[1] = (uint8_t)(gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13));
                x[2] = (uint8_t)(gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11));
                x[3] = (uint8_t)(gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14));
            }
        memcpy(s, t, 16);
    }
    memcpy(out, s, 16);
}
/* RFC 3394 unwrap: n 64-bit blocks of plain text from n + 1 of cipher; 0 = ok */
int bm_aes_unwrap(const uint8_t kek[16], const uint8_t *in, size_t n, uint8_t *out)
{
    bm_aes_t a;
    bm_aes128_key(&a, kek);
    uint8_t A[8], B[16];
    memcpy(A, in, 8);
    memcpy(out, in + 8, n * 8);
    for (int j = 5; j >= 0; j--)
        for (size_t i = n; i >= 1; i--) {
            uint64_t t = (uint64_t)n * (uint64_t)j + i;
            memcpy(B, A, 8);
            for (int k = 0; k < 8; k++) B[7 - k] ^= (uint8_t)(t >> (8 * k));
            memcpy(B + 8, out + (i - 1) * 8, 8);
            bm_aes128_dec(&a, B, B);
            memcpy(A, B, 8);
            memcpy(out + (i - 1) * 8, B + 8, 8);
        }
    for (int k = 0; k < 8; k++) if (A[k] != 0xa6) return -1;
    return 0;
}
