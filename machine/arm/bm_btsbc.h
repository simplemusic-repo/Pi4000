/* ABM-BT: SBC encoder (A2DP specification, appendix B), written for this one
 * use: 44.1 kHz joint stereo, 16 blocks, 8 subbands, loudness, any bitpool
 * from 2 to 53. Whole numbers only, no byte order, no libraries.
 * SPDX-License-Identifier: GPL-2.0-only */
#include <stdint.h>
#include <string.h>
enum { SBC_BLOCKS = 16, SBC_SUB = 8, SBC_SAMPLES = 128, SBC_BITPOOL_MAX = 53 };
struct sbc_enc { int32_t x[2][80]; };        /* the last 80 samples of a side, newest first */
/* prototype filter and cosine matrix, 8.24 */
static const int32_t sbc_c[80] = {
    0, 2627, 5759, 9305, 13823, 19125, 24770, 29926,
    33753, 35295, 33463, 27121, 15136, -3000, -27678, -58673,
    94951, 134711, 175464, 213863, 245829, 266834, 272141, 257000,
    217050, 148605, 49058, -82473, -245625, -438051, -655572, -892335,
    1140833, 1392253, 1637043, 1865571, 2068036, 2235806, 2361452, 2439237,
    2465497, 2439237, 2361452, 2235806, 2068036, 1865571, 1637043, 1392253,
    -1140833, -892335, -655572, -438051, -245625, -82473, 49058, 148605,
    217050, 257000, 272141, 266834, 245829, 213863, 175464, 134711,
    -94951, -58673, -27678, -3000, 15136, 27121, 33463, 35295,
    33753, 29926, 24770, 19125, 13823, 9305, 5759, 2627,
};
static const int32_t sbc_m[8][16] = {
    { 11863283, 13949745, 15500126, 16454846, 16777216, 16454846, 15500126, 13949745, 11863283, 9320922, 6420363, 3273072, 0, -3273072, -6420363, -9320922 },
    { -11863283, -3273072, 6420363, 13949745, 16777216, 13949745, 6420363, -3273072, -11863283, -16454846, -15500126, -9320922, 0, 9320922, 15500126, 16454846 },
    { -11863283, -16454846, -6420363, 9320922, 16777216, 9320922, -6420363, -16454846, -11863283, 3273072, 15500126, 13949745, 0, -13949745, -15500126, -3273072 },
    { 11863283, -9320922, -15500126, 3273072, 16777216, 3273072, -15500126, -9320922, 11863283, 13949745, -6420363, -16454846, 0, 16454846, 6420363, -13949745 },
    { 11863283, 9320922, -15500126, -3273072, 16777216, -3273072, -15500126, 9320922, 11863283, -13949745, -6420363, 16454846, 0, -16454846, 6420363, 13949745 },
    { -11863283, 16454846, -6420363, -9320922, 16777216, -9320922, -6420363, 16454846, -11863283, -3273072, 15500126, -13949745, 0, 13949745, -15500126, 3273072 },
    { -11863283, 3273072, 6420363, -13949745, 16777216, -13949745, 6420363, 3273072, -11863283, 16454846, -15500126, 9320922, 0, -9320922, 15500126, -16454846 },
    { 11863283, -13949745, 15500126, -16454846, 16777216, -16454846, 15500126, -13949745, 11863283, -9320922, 6420363, -3273072, 0, 3273072, -6420363, 9320922 },
};
static int sbc_len(int bitpool) { return 12 + (8 + SBC_BLOCKS * bitpool + 7) / 8; }

/* 8 samples of one side -> 8 subband samples, 20.12 */
static void sbc_analyse(int32_t *x, const int16_t *pcm, int32_t *s)
{
    int32_t y[16];
    memmove(x + 8, x, 72 * sizeof *x);
    for (int i = 0; i < 8; i++) x[7 - i] = pcm[2 * i];
    for (int i = 0; i < 16; i++) {
        int64_t a = 0;
        for (int j = i; j < 80; j += 16) a += (int64_t)x[j] * sbc_c[j];
        y[i] = (int32_t)((a + (1 << 9)) >> 10);                       /* .14 */
    }
    for (int k = 0; k < 8; k++) {
        int64_t a = 0;
        for (int i = 0; i < 16; i++) a += (int64_t)y[i] * sbc_m[k][i];
        s[k] = (int32_t)((a + (1 << 25)) >> 26);                      /* .12 */
    }
}
/* the smallest scale factor whose range 2^(f+1) holds v */
static int sbc_scale(uint32_t v)
{
    int f = 0;
    while (f < 15 && v >> (f + 13)) f++;
    return f;
}
static void sbc_allocate(int scf[2][8], int bitpool, int bits[2][8])
{
    static const int8_t off[8] = { -4, 0, 0, 0, 0, 0, 1, 2 };         /* 44.1 kHz */
    int need[2][8], max = -99, count = 0, slice, n = 0;
    for (int c = 0; c < 2; c++) for (int k = 0; k < 8; k++) {
        int l = scf[c][k] - off[k];
        need[c][k] = !scf[c][k] ? -5 : l > 0 ? l / 2 : l;
        if (need[c][k] > max) max = need[c][k];
    }
    slice = max + 1;
    do {
        slice--; count += n; n = 0;
        for (int c = 0; c < 2; c++) for (int k = 0; k < 8; k++) {
            if (need[c][k] > slice + 1 && need[c][k] < slice + 16) n++;
            else if (need[c][k] == slice + 1) n += 2;
        }
    } while (count + n < bitpool);
    if (count + n == bitpool) { count += n; slice--; }
    for (int c = 0; c < 2; c++) for (int k = 0; k < 8; k++) {
        int b = need[c][k] - slice;
        bits[c][k] = b < 2 ? 0 : b > 16 ? 16 : b;
    }
    for (int k = 0; k < 8; k++) for (int c = 0; c < 2 && count < bitpool; c++) {
        if (bits[c][k] >= 2 && bits[c][k] < 16) { bits[c][k]++; count++; }
        else if (need[c][k] == slice + 1 && bitpool > count + 1) { bits[c][k] = 2; count += 2; }
    }
    for (int k = 0; k < 8; k++) for (int c = 0; c < 2 && count < bitpool; c++)
        if (bits[c][k] < 16) { bits[c][k]++; count++; }
}
/* 128 stereo samples -> one frame; its length */
static int sbc_encode(struct sbc_enc *e, const int16_t *pcm, int bitpool, uint8_t *o)
{
    int32_t s[16][2][8];
    int scf[2][8], bits[2][8], len = sbc_len(bitpool);
    unsigned join = 0;
    for (int b = 0; b < 16; b++) for (int c = 0; c < 2; c++) sbc_analyse(e->x[c], pcm + 16 * b + c, s[b][c]);
    for (int k = 0; k < 8; k++) {
        uint32_t l = 0, r = 0, m = 0, d = 0;                          /* or'ed: only the top bit counts */
        for (int b = 0; b < 16; b++) {
            int32_t a = s[b][0][k], z = s[b][1][k], q = (a + z) >> 1, w = (a - z) >> 1;
            l |= (uint32_t)(a < 0 ? -a : a); r |= (uint32_t)(z < 0 ? -z : z);
            m |= (uint32_t)(q < 0 ? -q : q); d |= (uint32_t)(w < 0 ? -w : w);
        }
        scf[0][k] = sbc_scale(l); scf[1][k] = sbc_scale(r);
        int fm = sbc_scale(m), fd = sbc_scale(d);
        if (k < 7 && fm + fd < scf[0][k] + scf[1][k]) {
            join |= 0x80u >> k; scf[0][k] = fm; scf[1][k] = fd;
            for (int b = 0; b < 16; b++) {
                int32_t a = s[b][0][k], z = s[b][1][k];
                s[b][0][k] = (a + z) >> 1; s[b][1][k] = (a - z) >> 1;
            }
        }
    }
    sbc_allocate(scf, bitpool, bits);
    memset(o, 0, (size_t)len);
    o[0] = 0x9c; o[1] = 0xbd; o[2] = (uint8_t)bitpool; o[4] = (uint8_t)join;
    for (int i = 0; i < 8; i++) o[5 + i] = (uint8_t)(scf[i >> 2][2 * (i & 3)] << 4 | scf[i >> 2][2 * (i & 3) + 1]);
    unsigned crc = 0x0f;
    for (int i = 1; i < 13; i++) {
        if (i == 3) continue;
        crc ^= o[i];
        for (int j = 0; j < 8; j++) crc = crc & 0x80 ? (crc << 1 ^ 0x1d) & 0xff : crc << 1;
    }
    o[3] = (uint8_t)crc;
    unsigned at = 13 * 8;
    for (int b = 0; b < 16; b++) for (int c = 0; c < 2; c++) for (int k = 0; k < 8; k++) {
        int n = bits[c][k];
        if (!n) continue;
        int64_t one = (int64_t)1 << (scf[c][k] + 13), v = s[b][c][k];
        if (v >= one) v = one - 1;                                    /* only beyond full scale */
        if (v < -one) v = -one;
        uint32_t q = (uint32_t)(((v + one) * ((1 << n) - 1)) >> (scf[c][k] + 14));
        for (int i = n - 1; i >= 0; i--, at++) o[at >> 3] |= (uint8_t)((q >> i & 1) << (7 - (at & 7)));
    }
    return len;
}
