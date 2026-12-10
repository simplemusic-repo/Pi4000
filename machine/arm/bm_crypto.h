/* bm_crypto.h — Pi4000: hashes for SMB (bm_crypto.c). SPDX-License-Identifier: MIT */
#ifndef BM_CRYPTO_H
#define BM_CRYPTO_H
#include <stdint.h>
#include <stddef.h>

void bm_md4(const void *m, size_t n, uint8_t out[16]);
void bm_md5(const void *m, size_t n, uint8_t out[16]);
void bm_hmac_md5(const uint8_t *key, size_t kl, const void *a, size_t al, const void *b, size_t bl, uint8_t out[16]);
void bm_rc4(const uint8_t *key, size_t kl, uint8_t *data, size_t n);

typedef struct { uint32_t h[8]; uint8_t buf[64]; size_t n; uint64_t len; } bm_sha256_t;
void bm_sha256_init(bm_sha256_t *s);
void bm_sha256_update(bm_sha256_t *s, const void *m, size_t n);
void bm_sha256_final(bm_sha256_t *s, uint8_t out[32]);
void bm_hmac_sha256(const uint8_t *key, size_t kl, const void *m, size_t n, uint8_t out[32]);

#endif
