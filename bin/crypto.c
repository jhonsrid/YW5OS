/*
 * crypto.c - Cryptographic primitives for TLS 1.3
 *
 * SHA-256, HMAC-SHA-256, HKDF, AES-128-GCM, X25519.
 * Linked into libc.so for use by the TLS library and user programs.
 */

#include "crypto.h"

/* ================================================================
 * SHA-256 (FIPS 180-4)
 * ================================================================ */

static const uint32 sha256_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
    0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
    0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

#define ROR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
#define CH(x,y,z)   (((x) & (y)) ^ (~(x) & (z)))
#define MAJ(x,y,z)  (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define EP0(x)       (ROR32(x,2) ^ ROR32(x,13) ^ ROR32(x,22))
#define EP1(x)       (ROR32(x,6) ^ ROR32(x,11) ^ ROR32(x,25))
#define SIG0(x)      (ROR32(x,7) ^ ROR32(x,18) ^ ((x) >> 3))
#define SIG1(x)      (ROR32(x,17) ^ ROR32(x,19) ^ ((x) >> 10))

static uint32 be32(const uint8 *p)
{
    return ((uint32)p[0] << 24) | ((uint32)p[1] << 16) |
           ((uint32)p[2] << 8)  | p[3];
}

static void put_be32(uint8 *p, uint32 v)
{
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

static void sha256_transform(sha256_ctx *ctx, const uint8 block[64])
{
    uint32 w[64], a, b, c, d, e, f, g, h, t1, t2;

    for (int i = 0; i < 16; i++)
        w[i] = be32(block + i * 4);
    for (int i = 16; i < 64; i++)
        w[i] = SIG1(w[i-2]) + w[i-7] + SIG0(w[i-15]) + w[i-16];

    a = ctx->state[0]; b = ctx->state[1];
    c = ctx->state[2]; d = ctx->state[3];
    e = ctx->state[4]; f = ctx->state[5];
    g = ctx->state[6]; h = ctx->state[7];

    for (int i = 0; i < 64; i++) {
        t1 = h + EP1(e) + CH(e,f,g) + sha256_k[i] + w[i];
        t2 = EP0(a) + MAJ(a,b,c);
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    ctx->state[0] += a; ctx->state[1] += b;
    ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f;
    ctx->state[6] += g; ctx->state[7] += h;
}

void sha256_init(sha256_ctx *ctx)
{
    ctx->state[0] = 0x6a09e667; ctx->state[1] = 0xbb67ae85;
    ctx->state[2] = 0x3c6ef372; ctx->state[3] = 0xa54ff53a;
    ctx->state[4] = 0x510e527f; ctx->state[5] = 0x9b05688c;
    ctx->state[6] = 0x1f83d9ab; ctx->state[7] = 0x5be0cd19;
    ctx->count[0] = ctx->count[1] = 0;
}

void sha256_update(sha256_ctx *ctx, const void *data, uint32 len)
{
    const uint8 *p = (const uint8 *)data;
    uint32 have = (ctx->count[0] >> 3) & 63;

    /* Update bit count */
    uint32 bits = len << 3;
    ctx->count[0] += bits;
    if (ctx->count[0] < bits)
        ctx->count[1]++;
    ctx->count[1] += (len >> 29);

    while (len > 0) {
        uint32 take = 64 - have;
        if (take > len) take = len;
        memcpy(ctx->buf + have, p, take);
        have += take;
        p += take;
        len -= take;
        if (have == 64) {
            sha256_transform(ctx, ctx->buf);
            have = 0;
        }
    }
}

void sha256_final(sha256_ctx *ctx, uint8 out[32])
{
    /* Save bit count before padding modifies it */
    uint8 bits[8];
    put_be32(bits, ctx->count[1]);
    put_be32(bits + 4, ctx->count[0]);

    /* Pad: append 0x80, then zeros, then 64-bit bit count.
       The padding fills the current block to 56 bytes, leaving
       room for the 8-byte length. If already past 56, pad to
       the end of this block and through the next to byte 56. */
    uint32 have = (ctx->count[0] >> 3) & 63;
    uint8 pad[128];
    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    uint32 padlen = (have < 56) ? (56 - have) : (64 - have + 56);
    memcpy(pad + padlen, bits, 8);
    sha256_update(ctx, pad, padlen + 8);

    for (int i = 0; i < 8; i++)
        put_be32(out + i * 4, ctx->state[i]);
}

void sha256(const void *data, uint32 len, uint8 out[32])
{
    sha256_ctx ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, data, len);
    sha256_final(&ctx, out);
}

/* ================================================================
 * HMAC-SHA-256 (RFC 2104)
 * ================================================================ */

void hmac_sha256(const void *key, uint32 keylen,
                 const void *data, uint32 datalen,
                 uint8 out[32])
{
    uint8 kpad[64];
    sha256_ctx ctx;

    /* If key > 64 bytes, hash it first */
    uint8 keyhash[32];
    if (keylen > 64) {
        sha256(key, keylen, keyhash);
        key = keyhash;
        keylen = 32;
    }

    /* Inner: H(K ^ ipad || data) */
    memset(kpad, 0x36, 64);
    for (uint32 i = 0; i < keylen; i++)
        kpad[i] ^= ((const uint8 *)key)[i];
    sha256_init(&ctx);
    sha256_update(&ctx, kpad, 64);
    sha256_update(&ctx, data, datalen);
    uint8 inner[32];
    sha256_final(&ctx, inner);

    /* Outer: H(K ^ opad || inner) */
    memset(kpad, 0x5c, 64);
    for (uint32 i = 0; i < keylen; i++)
        kpad[i] ^= ((const uint8 *)key)[i];
    sha256_init(&ctx);
    sha256_update(&ctx, kpad, 64);
    sha256_update(&ctx, inner, 32);
    sha256_final(&ctx, out);
}

/* ================================================================
 * HKDF (RFC 5869)
 * ================================================================ */

void hkdf_extract(const void *salt, uint32 saltlen,
                  const void *ikm, uint32 ikmlen,
                  uint8 prk[32])
{
    /* PRK = HMAC-Hash(salt, IKM) */
    if (saltlen == 0) {
        uint8 zeros[32];
        memset(zeros, 0, 32);
        hmac_sha256(zeros, 32, ikm, ikmlen, prk);
    } else {
        hmac_sha256(salt, saltlen, ikm, ikmlen, prk);
    }
}

void hkdf_expand(const uint8 prk[32],
                 const void *info, uint32 infolen,
                 uint8 *okm, uint32 okmlen)
{
    uint8 t[32];
    uint32 tlen = 0;
    uint8 counter = 1;

    while (okmlen > 0) {
        /* T(i) = HMAC-Hash(PRK, T(i-1) || info || counter) */
        sha256_ctx hctx;
        uint8 kpad[64];

        /* HMAC inner */
        memset(kpad, 0x36, 64);
        for (int i = 0; i < 32; i++)
            kpad[i] ^= prk[i];
        sha256_init(&hctx);
        sha256_update(&hctx, kpad, 64);
        if (tlen > 0)
            sha256_update(&hctx, t, tlen);
        sha256_update(&hctx, info, infolen);
        sha256_update(&hctx, &counter, 1);
        uint8 inner[32];
        sha256_final(&hctx, inner);

        /* HMAC outer */
        memset(kpad, 0x5c, 64);
        for (int i = 0; i < 32; i++)
            kpad[i] ^= prk[i];
        sha256_init(&hctx);
        sha256_update(&hctx, kpad, 64);
        sha256_update(&hctx, inner, 32);
        sha256_final(&hctx, t);
        tlen = 32;

        uint32 take = okmlen < 32 ? okmlen : 32;
        memcpy(okm, t, take);
        okm += take;
        okmlen -= take;
        counter++;
    }
}

/* ================================================================
 * AES-128 (FIPS 197)
 * ================================================================ */

static const uint8 aes_sbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16,
};

static const uint8 aes_rcon[10] = {
    0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36
};

void aes128_init(aes128_ctx *ctx, const uint8 key[16])
{
    /* Copy key into first 4 round key words */
    for (int i = 0; i < 4; i++)
        ctx->rk[i] = be32(key + i * 4);

    /* Expand to 44 words */
    for (int i = 4; i < 44; i++) {
        uint32 t = ctx->rk[i - 1];
        if ((i & 3) == 0) {
            t = (t << 8) | (t >> 24);  /* RotWord */
            t = ((uint32)aes_sbox[(t >> 24) & 0xFF] << 24) |
                ((uint32)aes_sbox[(t >> 16) & 0xFF] << 16) |
                ((uint32)aes_sbox[(t >> 8)  & 0xFF] << 8)  |
                ((uint32)aes_sbox[ t        & 0xFF]);
            t ^= (uint32)aes_rcon[i / 4 - 1] << 24;
        }
        ctx->rk[i] = ctx->rk[i - 4] ^ t;
    }
}

void aes128_encrypt(const aes128_ctx *ctx, const uint8 in[16], uint8 out[16])
{
    uint32 s[4], t[4];

    for (int i = 0; i < 4; i++)
        s[i] = be32(in + i * 4) ^ ctx->rk[i];

    for (int r = 1; r < 10; r++) {
        for (int i = 0; i < 4; i++) {
            uint8 a = aes_sbox[(s[i] >> 24) & 0xFF];
            uint8 b = aes_sbox[(s[(i+1)%4] >> 16) & 0xFF];
            uint8 c = aes_sbox[(s[(i+2)%4] >> 8) & 0xFF];
            uint8 d = aes_sbox[s[(i+3)%4] & 0xFF];

            /* MixColumns */
            uint8 a2 = (a << 1) ^ ((a & 0x80) ? 0x1b : 0);
            uint8 b2 = (b << 1) ^ ((b & 0x80) ? 0x1b : 0);
            uint8 c2 = (c << 1) ^ ((c & 0x80) ? 0x1b : 0);
            uint8 d2 = (d << 1) ^ ((d & 0x80) ? 0x1b : 0);

            t[i] = ((uint32)(a2 ^ b2 ^ b ^ c ^ d) << 24) |
                   ((uint32)(a ^ b2 ^ c2 ^ c ^ d) << 16) |
                   ((uint32)(a ^ b ^ c2 ^ d2 ^ d) << 8)  |
                   ((uint32)(a2 ^ a ^ b ^ c ^ d2));
            t[i] ^= ctx->rk[r * 4 + i];
        }
        for (int i = 0; i < 4; i++) s[i] = t[i];
    }

    /* Final round (no MixColumns) */
    for (int i = 0; i < 4; i++) {
        uint32 rk = ctx->rk[40 + i];
        out[i*4]   = aes_sbox[(s[i] >> 24) & 0xFF]       ^ (rk >> 24);
        out[i*4+1] = aes_sbox[(s[(i+1)%4] >> 16) & 0xFF] ^ (rk >> 16);
        out[i*4+2] = aes_sbox[(s[(i+2)%4] >> 8) & 0xFF]  ^ (rk >> 8);
        out[i*4+3] = aes_sbox[s[(i+3)%4] & 0xFF]         ^ rk;
    }
}

/* ================================================================
 * AES-128-GCM (NIST SP 800-38D)
 * ================================================================ */

/* ---- GHASH: GF(2^128) multiplication ---- */

/* Multiply x * H in GF(2^128). Uses 32-bit words for the shift/XOR
   operations (4x fewer ops than byte-by-byte on i386). */
static uint8 ghash_h[16];  /* hash key H, set by ghash_setup */

static void ghash_setup(const uint8 h[16])
{
    memcpy(ghash_h, h, 16);
}

static void ghash_mult(const uint8 x[16], uint8 out[16])
{
    uint32 z[4] = {0, 0, 0, 0};
    uint32 v[4];

    /* Load H as big-endian 32-bit words */
    for (int i = 0; i < 4; i++)
        v[i] = ((uint32)ghash_h[i*4] << 24) | ((uint32)ghash_h[i*4+1] << 16) |
               ((uint32)ghash_h[i*4+2] << 8) | ghash_h[i*4+3];

    for (int i = 0; i < 128; i++) {
        if (x[i / 8] & (0x80 >> (i & 7))) {
            z[0] ^= v[0]; z[1] ^= v[1];
            z[2] ^= v[2]; z[3] ^= v[3];
        }
        /* v >>= 1 with GF(2^128) reduction */
        uint32 carry = v[3] & 1;
        v[3] = (v[3] >> 1) | (v[2] << 31);
        v[2] = (v[2] >> 1) | (v[1] << 31);
        v[1] = (v[1] >> 1) | (v[0] << 31);
        v[0] >>= 1;
        if (carry)
            v[0] ^= 0xE1000000;
    }

    /* Store result as big-endian bytes */
    for (int i = 0; i < 4; i++) {
        out[i*4]   = z[i] >> 24; out[i*4+1] = z[i] >> 16;
        out[i*4+2] = z[i] >> 8;  out[i*4+3] = z[i];
    }
}

/* Process AAD and ciphertext through GHASH (uses precomputed table) */
static void ghash(const void *aad, uint32 aadlen,
                  const void *ct, uint32 ctlen,
                  uint8 out[16])
{
    uint8 x[16], blk[16];
    memset(x, 0, 16);

    /* Process AAD */
    const uint8 *p = (const uint8 *)aad;
    uint32 rem = aadlen;
    while (rem > 0) {
        uint32 take = rem < 16 ? rem : 16;
        memset(blk, 0, 16);
        memcpy(blk, p, take);
        for (int i = 0; i < 16; i++) x[i] ^= blk[i];
        ghash_mult(x, x);
        p += take; rem -= take;
    }

    /* Process ciphertext */
    p = (const uint8 *)ct;
    rem = ctlen;
    while (rem > 0) {
        uint32 take = rem < 16 ? rem : 16;
        memset(blk, 0, 16);
        memcpy(blk, p, take);
        for (int i = 0; i < 16; i++) x[i] ^= blk[i];
        ghash_mult(x, x);
        p += take; rem -= take;
    }

    /* Length block: aadlen || ctlen in bits, big-endian 64-bit */
    memset(blk, 0, 16);
    uint32 aad_bits = aadlen * 8, ct_bits = ctlen * 8;
    blk[4] = aad_bits >> 24; blk[5] = aad_bits >> 16;
    blk[6] = aad_bits >> 8;  blk[7] = aad_bits;
    blk[12] = ct_bits >> 24; blk[13] = ct_bits >> 16;
    blk[14] = ct_bits >> 8;  blk[15] = ct_bits;
    for (int i = 0; i < 16; i++) x[i] ^= blk[i];
    ghash_mult(x, x);

    memcpy(out, x, 16);
}

/* AES-CTR: encrypt/decrypt using counter mode */
static void aes_ctr(const aes128_ctx *ctx, const uint8 iv[12],
                    uint32 counter,
                    const uint8 *in, uint8 *out, uint32 len)
{
    uint8 ctr_blk[16], keystream[16];

    while (len > 0) {
        memcpy(ctr_blk, iv, 12);
        ctr_blk[12] = counter >> 24;
        ctr_blk[13] = counter >> 16;
        ctr_blk[14] = counter >> 8;
        ctr_blk[15] = counter;
        aes128_encrypt(ctx, ctr_blk, keystream);

        uint32 take = len < 16 ? len : 16;
        for (uint32 i = 0; i < take; i++)
            out[i] = in[i] ^ keystream[i];

        in += take; out += take; len -= take;
        counter++;
    }
}

int aes128_gcm_encrypt(const uint8 key[16], const uint8 iv[12],
                       const void *aad, uint32 aadlen,
                       const void *plaintext, uint32 ptlen,
                       uint8 *ciphertext, uint8 tag[16])
{
    aes128_ctx ctx;
    aes128_init(&ctx, key);

    /* H = AES(K, 0^128), build GHASH table */
    uint8 h[16], zeros[16];
    memset(zeros, 0, 16);
    aes128_encrypt(&ctx, zeros, h);
    ghash_setup(h);

    /* Encrypt plaintext with CTR starting at counter=2 */
    aes_ctr(&ctx, iv, 2, (const uint8 *)plaintext, ciphertext, ptlen);

    /* GHASH over AAD and ciphertext */
    uint8 s[16];
    ghash(aad, aadlen, ciphertext, ptlen, s);

    /* Tag = GHASH XOR AES(K, J0) where J0 = IV || 0x00000001 */
    uint8 j0_enc[16];
    uint8 j0[16];
    memcpy(j0, iv, 12);
    j0[12] = 0; j0[13] = 0; j0[14] = 0; j0[15] = 1;
    aes128_encrypt(&ctx, j0, j0_enc);
    for (int i = 0; i < 16; i++)
        tag[i] = s[i] ^ j0_enc[i];

    return 0;
}

int aes128_gcm_decrypt(const uint8 key[16], const uint8 iv[12],
                       const void *aad, uint32 aadlen,
                       const void *ciphertext, uint32 ctlen,
                       uint8 *plaintext, const uint8 tag[16])
{
    aes128_ctx ctx;
    aes128_init(&ctx, key);

    uint8 h[16], zeros[16];
    memset(zeros, 0, 16);
    aes128_encrypt(&ctx, zeros, h);
    ghash_setup(h);

    /* Verify tag first */
    uint8 s[16];
    ghash(aad, aadlen, ciphertext, ctlen, s);

    uint8 j0_enc[16], j0[16];
    memcpy(j0, iv, 12);
    j0[12] = 0; j0[13] = 0; j0[14] = 0; j0[15] = 1;
    aes128_encrypt(&ctx, j0, j0_enc);

    uint8 computed_tag[16];
    for (int i = 0; i < 16; i++)
        computed_tag[i] = s[i] ^ j0_enc[i];

    /* Constant-time compare */
    uint8 diff = 0;
    for (int i = 0; i < 16; i++)
        diff |= computed_tag[i] ^ tag[i];
    if (diff) return -1;

    /* Decrypt */
    aes_ctr(&ctx, iv, 2, (const uint8 *)ciphertext, plaintext, ctlen);
    return 0;
}

/* ================================================================
 * X25519 (RFC 7748)
 * ================================================================ */

/* X25519 implementation -- exact port of TweetNaCl's scalar multiplication.
   Public domain (Daniel J. Bernstein, Tanja Lange, Peter Schwabe). */

typedef int64 gf[16];

static const gf _121665 = {0xDB41, 1};

static void car25519(gf o)
{
    int i;
    int64 c;
    for (i = 0; i < 16; i++) {
        o[i] += (1LL << 16);
        c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c << 16;
    }
}

static void sel25519(gf p, gf q, int b)
{
    int64 t, c = ~((int64)b - 1);
    int i;
    for (i = 0; i < 16; i++) {
        t = c & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

static void gf_A(gf o, const gf a, const gf b)
{
    int i;
    for (i = 0; i < 16; i++) o[i] = a[i] + b[i];
}

static void gf_Z(gf o, const gf a, const gf b)
{
    int i;
    for (i = 0; i < 16; i++) o[i] = a[i] - b[i];
}

/* 32x32->64 signed multiply using native i386 imull.
   The compiler's a[i]*b[j] (int64*int64) calls __muldi3 even
   though the values fit in 32 bits. This inline asm uses a
   single imull instruction instead. */
static inline int64 mul32x32(int32 a, int32 b)
{
    int32 lo, hi;
    __asm__("imull %3" : "=a"(lo), "=d"(hi) : "a"(a), "r"(b));
    return ((int64)(uint32)lo) | ((int64)hi << 32);
}

static void gf_M(gf o, const gf a, const gf b)
{
    int64 i, j, t[31];
    for (i = 0; i < 31; i++) t[i] = 0;
    for (i = 0; i < 16; i++)
        for (j = 0; j < 16; j++)
            t[i + j] += mul32x32((int32)a[i], (int32)b[j]);
    for (i = 0; i < 15; i++)
        t[i] += 38 * t[i + 16];
    for (i = 0; i < 16; i++) o[i] = t[i];
    car25519(o);
    car25519(o);
}

static void gf_S(gf o, const gf a) { gf_M(o, a, a); }

static void unpack25519(gf o, const uint8 *n)
{
    int i;
    for (i = 0; i < 16; i++)
        o[i] = n[2*i] + ((int64)n[2*i+1] << 8);
    o[15] &= 0x7FFF;
}

static void pack25519(uint8 *o, const gf n)
{
    int i, j, b;
    gf m, t;
    for (i = 0; i < 16; i++) t[i] = n[i];
    car25519(t); car25519(t); car25519(t);
    for (j = 0; j < 2; j++) {
        m[0] = t[0] - 0xFFED;
        for (i = 1; i < 15; i++) {
            m[i] = t[i] - 0xFFFF - ((m[i-1] >> 16) & 1);
            m[i-1] &= 0xFFFF;
        }
        m[15] = t[15] - 0x7FFF - ((m[14] >> 16) & 1);
        b = (m[15] >> 16) & 1;
        m[14] &= 0xFFFF;
        sel25519(t, m, 1 - b);
    }
    for (i = 0; i < 16; i++) {
        o[2*i]   = t[i] & 0xFF;
        o[2*i+1] = t[i] >> 8;
    }
}

static void inv25519(gf o, const gf a)
{
    gf c;
    int i;
    for (i = 0; i < 16; i++) c[i] = a[i];
    for (i = 253; i >= 0; i--) {
        gf_S(c, c);
        if (i != 2 && i != 4) gf_M(c, c, a);
    }
    for (i = 0; i < 16; i++) o[i] = c[i];
}

void x25519(uint8 out[32], const uint8 scalar[32], const uint8 point[32])
{
    uint8 z[32];
    int64 x[80], r;
    int i;
    gf a, b, c, d, e, f;

    for (i = 0; i < 31; i++) z[i] = scalar[i];
    z[31] = (scalar[31] & 127) | 64;
    z[0] &= 248;

    unpack25519(x, point);
    for (i = 0; i < 16; i++) {
        b[i] = x[i];
        d[i] = a[i] = c[i] = 0;
    }
    a[0] = d[0] = 1;

    for (i = 254; i >= 0; --i) {
        r = (z[i >> 3] >> (i & 7)) & 1;
        sel25519(a, b, (int)r);
        sel25519(c, d, (int)r);
        gf_A(e, a, c);
        gf_Z(a, a, c);
        gf_A(c, b, d);
        gf_Z(b, b, d);
        gf_S(d, e);
        gf_S(f, a);
        gf_M(a, c, a);
        gf_M(c, b, e);
        gf_A(e, a, c);
        gf_Z(a, a, c);
        gf_S(b, a);
        gf_Z(c, d, f);
        gf_M(a, c, _121665);
        gf_A(a, a, d);
        gf_M(c, c, a);
        gf_M(a, d, f);
        gf_M(d, b, x);
        gf_S(b, e);
        sel25519(a, b, (int)r);
        sel25519(c, d, (int)r);
    }
    for (i = 0; i < 16; i++) {
        x[i + 16] = a[i];
        x[i + 32] = c[i];
    }
    inv25519(x + 32, x + 32);
    gf_M(x + 16, x + 16, x + 32);
    pack25519(out, x + 16);
}

void x25519_base(uint8 out[32], const uint8 scalar[32])
{
    static const uint8 base[32] = {9};
    x25519(out, scalar, base);
}

