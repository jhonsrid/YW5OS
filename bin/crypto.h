#pragma once
/*
 * crypto.h - Cryptographic primitives for TLS 1.3
 *
 * Provides: SHA-256, HMAC-SHA-256, HKDF, AES-128-GCM, X25519
 */

#include "ulib.h"

/* ---- SHA-256 ---- */
typedef struct {
    uint32 state[8];
    uint32 count[2];     /* bit count */
    uint8  buf[64];
} sha256_ctx;

void sha256_init(sha256_ctx *ctx);
void sha256_update(sha256_ctx *ctx, const void *data, uint32 len);
void sha256_final(sha256_ctx *ctx, uint8 out[32]);
void sha256(const void *data, uint32 len, uint8 out[32]);

/* ---- HMAC-SHA-256 ---- */
void hmac_sha256(const void *key, uint32 keylen,
                 const void *data, uint32 datalen,
                 uint8 out[32]);

/* ---- HKDF (RFC 5869) ---- */
void hkdf_extract(const void *salt, uint32 saltlen,
                  const void *ikm, uint32 ikmlen,
                  uint8 prk[32]);
void hkdf_expand(const uint8 prk[32],
                 const void *info, uint32 infolen,
                 uint8 *okm, uint32 okmlen);

/* ---- AES-128 ---- */
typedef struct {
    uint32 rk[44];       /* round keys */
} aes128_ctx;

void aes128_init(aes128_ctx *ctx, const uint8 key[16]);
void aes128_encrypt(const aes128_ctx *ctx, const uint8 in[16], uint8 out[16]);

/* ---- AES-128-GCM ---- */
int aes128_gcm_encrypt(const uint8 key[16], const uint8 iv[12],
                       const void *aad, uint32 aadlen,
                       const void *plaintext, uint32 ptlen,
                       uint8 *ciphertext, uint8 tag[16]);
int aes128_gcm_decrypt(const uint8 key[16], const uint8 iv[12],
                       const void *aad, uint32 aadlen,
                       const void *ciphertext, uint32 ctlen,
                       uint8 *plaintext, const uint8 tag[16]);

/* ---- X25519 ---- */
void x25519(uint8 out[32], const uint8 scalar[32], const uint8 point[32]);
void x25519_base(uint8 out[32], const uint8 scalar[32]);
