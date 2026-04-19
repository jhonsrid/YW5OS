/*
 * tls.c - TLS 1.3 client implementation (RFC 8446)
 *
 * Single cipher suite: TLS_AES_128_GCM_SHA256 (0x1301)
 * Key exchange: X25519
 * No certificate verification.
 * No 0-RTT, no client certificates, no session resumption.
 */

#include "tls.h"
#include "crypto.h"

int tls_debug;

/* ---- Constants ---- */

#define TLS_VERSION_12    0x0303   /* outer record version (compatibility) */
#define TLS_VERSION_13    0x0304   /* supported_versions extension value */

/* Content types */
#define CT_CHANGE_CIPHER  20
#define CT_ALERT          21
#define CT_HANDSHAKE      22
#define CT_APPLICATION    23

/* Handshake types */
#define HT_CLIENT_HELLO     1
#define HT_SERVER_HELLO     2
#define HT_ENCRYPTED_EXT    8
#define HT_CERTIFICATE      11
#define HT_CERT_VERIFY      15
#define HT_FINISHED         20

/* Extension types */
#define EXT_SERVER_NAME       0
#define EXT_SUPPORTED_GROUPS  10
#define EXT_SIGNATURE_ALGOS   13
#define EXT_SUPPORTED_VERSIONS 43
#define EXT_KEY_SHARE         51

/* Named groups */
#define GROUP_X25519  0x001D

/* Signature algorithms */
#define SIG_RSA_PSS_SHA256    0x0804
#define SIG_ECDSA_SHA256      0x0403

/* ---- Connection state ---- */

struct tls_conn {
    int fd;                     /* underlying TCP socket */
    int state;                  /* 0=handshake, 1=ready, -1=error */

    /* Traffic keys */
    uint8 client_key[16];
    uint8 client_iv[12];
    uint8 server_key[16];
    uint8 server_iv[12];
    uint32 client_seq;
    uint32 server_seq;

    /* Transcript hash (running SHA-256 of all handshake messages) */
    sha256_ctx transcript;

    /* Read buffer for partial record reassembly */
    uint8 rbuf[16384 + 256];   /* max record + overhead */
    int rlen;                  /* bytes in rbuf */
    int rpos;                  /* consumed bytes */

    /* Decrypted plaintext buffer */
    uint8 ptbuf[16384];
    int ptlen;
    int ptpos;
};

/* ---- Low-level I/O helpers ---- */

static int tls_send_raw(tls_conn_t *t, const void *buf, int len)
{
    const uint8 *p = (const uint8 *)buf;
    int sent = 0;
    while (sent < len) {
        int n = write(t->fd, p + sent, len - sent);
        if (n <= 0) return -1;
        sent += n;
    }
    return sent;
}

static int tls_recv_raw(tls_conn_t *t, void *buf, int len)
{
    uint8 *p = (uint8 *)buf;
    int got = 0;
    while (got < len) {
        int n = read(t->fd, (char *)p + got, len - got);
        if (n <= 0) return got > 0 ? got : -1;
        got += n;
    }
    return got;
}

/* Shared scratch buffers for encrypt/decrypt (only one TLS op at a time) */
static uint8 tls_scratch[16384 + 256];
static uint8 tls_scratch2[16384 + 256];

/* ---- Record layer ---- */

static void put16(uint8 *p, uint16 v) { p[0] = v >> 8; p[1] = v; }
static uint16 get16(const uint8 *p) { return ((uint16)p[0] << 8) | p[1]; }
static void put24(uint8 *p, uint32 v) { p[0] = v >> 16; p[1] = v >> 8; p[2] = v; }
static uint32 get24(const uint8 *p) { return ((uint32)p[0]<<16)|((uint32)p[1]<<8)|p[2]; }

/* Send a plaintext TLS record.
   For the initial ClientHello, version MUST be 0x0301 (TLS 1.0)
   per RFC 8446 Section 5.1. */
static int send_record(tls_conn_t *t, uint8 type, const void *data, int len)
{
    uint8 hdr[5];
    hdr[0] = type;
    /* Use 0x0301 for handshake records (initial ClientHello),
       0x0303 for application data (post-handshake) */
    put16(hdr + 1, (type == CT_HANDSHAKE) ? 0x0301 : TLS_VERSION_12);
    put16(hdr + 3, len);
    if (tls_send_raw(t, hdr, 5) < 0) return -1;
    if (len > 0 && tls_send_raw(t, data, len) < 0) return -1;
    return 0;
}

/* Send an encrypted TLS 1.3 record (type 23 outer, inner type appended) */
static int send_encrypted(tls_conn_t *t, uint8 inner_type,
                          const void *data, int len)
{
    /* Build plaintext: data || inner_type */
    uint8 *pt = tls_scratch;
    if (len > 16384) return -1;
    memcpy(pt, data, len);
    pt[len] = inner_type;
    int ptlen = len + 1;

    /* Build nonce: XOR IV with sequence number */
    uint8 nonce[12];
    memcpy(nonce, t->client_iv, 12);
    nonce[11] ^= t->client_seq & 0xFF;
    nonce[10] ^= (t->client_seq >> 8) & 0xFF;
    nonce[9]  ^= (t->client_seq >> 16) & 0xFF;
    nonce[8]  ^= (t->client_seq >> 24) & 0xFF;

    /* Encrypt */
    uint8 *ct = tls_scratch2;
    uint8 tag[16];

    /* AAD: record header with encrypted length */
    uint8 aad[5];
    aad[0] = CT_APPLICATION;
    put16(aad + 1, TLS_VERSION_12);
    put16(aad + 3, ptlen + 16);

    aes128_gcm_encrypt(t->client_key, nonce, aad, 5,
                       pt, ptlen, ct, tag);
    memcpy(ct + ptlen, tag, 16);

    t->client_seq++;

    /* Send as application_data record */
    return send_record(t, CT_APPLICATION, ct, ptlen + 16);
}

/* Read one complete TLS record. Returns content type, fills buf, sets *len. */
static int recv_record(tls_conn_t *t, uint8 *buf, int *len)
{
    uint8 hdr[5];
    if (tls_recv_raw(t, hdr, 5) < 0) return -1;
    uint16 rlen = get16(hdr + 3);
    if (rlen > 16384 + 256) return -1;
    if (tls_recv_raw(t, buf, rlen) < 0) return -1;
    *len = rlen;
    return hdr[0];
}

/* Decrypt an encrypted record. Returns inner content type, adjusts *len. */
static int decrypt_record(tls_conn_t *t, uint8 *data, int *len)
{
    if (*len < 17) return -1;  /* at least 1 byte + 16 tag */

    uint8 nonce[12];
    memcpy(nonce, t->server_iv, 12);
    nonce[11] ^= t->server_seq & 0xFF;
    nonce[10] ^= (t->server_seq >> 8) & 0xFF;
    nonce[9]  ^= (t->server_seq >> 16) & 0xFF;
    nonce[8]  ^= (t->server_seq >> 24) & 0xFF;

    int ctlen = *len - 16;
    uint8 *tag = data + ctlen;

    uint8 aad[5];
    aad[0] = CT_APPLICATION;
    put16(aad + 1, TLS_VERSION_12);
    put16(aad + 3, *len);

    uint8 *pt = tls_scratch;
    if (aes128_gcm_decrypt(t->server_key, nonce, aad, 5,
                           data, ctlen, pt, tag) < 0)
        return -1;

    t->server_seq++;

    /* Find inner content type (last non-zero byte) */
    int inner_len = ctlen;
    while (inner_len > 0 && pt[inner_len - 1] == 0)
        inner_len--;
    if (inner_len == 0) return -1;
    inner_len--;
    int inner_type = pt[inner_len];

    memcpy(data, pt, inner_len);
    *len = inner_len;
    return inner_type;
}

/* ---- Key schedule (TLS 1.3 Section 7) ---- */

/* Derive-Secret(Secret, Label, Messages) =
   HKDF-Expand-Label(Secret, Label, Transcript-Hash(Messages), 32) */

static void hkdf_expand_label(const uint8 secret[32],
                               const char *label, int label_len,
                               const uint8 *context, int ctx_len,
                               uint8 *out, int out_len)
{
    /* HkdfLabel = length(2) || "tls13 " || label || context */
    uint8 info[256];
    int pos = 0;
    info[pos++] = 0;
    info[pos++] = out_len;
    int full_label_len = 6 + label_len;
    info[pos++] = full_label_len;
    memcpy(info + pos, "tls13 ", 6); pos += 6;
    memcpy(info + pos, label, label_len); pos += label_len;
    info[pos++] = ctx_len;
    if (ctx_len > 0) {
        memcpy(info + pos, context, ctx_len);
        pos += ctx_len;
    }
    hkdf_expand(secret, info, pos, out, out_len);
}

static void derive_secret(const uint8 secret[32],
                          const char *label, int label_len,
                          const sha256_ctx *transcript,
                          uint8 out[32])
{
    /* Hash the transcript so far */
    sha256_ctx tmp;
    memcpy(&tmp, transcript, sizeof(tmp));
    uint8 hash[32];
    sha256_final(&tmp, hash);
    hkdf_expand_label(secret, label, label_len, hash, 32, out, 32);
}

/* ---- Handshake message building ---- */

/* Build ClientHello message */
static int build_client_hello(uint8 *buf, const char *hostname,
                              const uint8 pubkey[32], const uint8 random[32])
{
    int pos = 0;
    int hostname_len = strlen(hostname);

    /* Handshake header: type(1) + length(3) -- fill length later */
    int hdr_pos = pos;
    buf[pos++] = HT_CLIENT_HELLO;
    pos += 3;  /* placeholder for length */

    /* ProtocolVersion: TLS 1.2 (for compatibility) */
    put16(buf + pos, TLS_VERSION_12); pos += 2;

    /* Random (32 bytes) */
    memcpy(buf + pos, random, 32); pos += 32;

    /* Session ID: 32 random bytes for middlebox compatibility
       (RFC 8446 Section 4.1.2) */
    buf[pos++] = 32;
    memcpy(buf + pos, random, 32);  /* reuse random for simplicity */
    /* XOR to differentiate from ClientHello.random */
    for (int i = 0; i < 32; i++) buf[pos + i] ^= 0xFF;
    pos += 32;

    /* Cipher Suites: just TLS_AES_128_GCM_SHA256 (0x1301) */
    put16(buf + pos, 2); pos += 2;
    put16(buf + pos, 0x1301); pos += 2;

    /* Compression Methods: null only */
    buf[pos++] = 1;
    buf[pos++] = 0;

    /* Extensions */
    int ext_start = pos;
    pos += 2;  /* extension list length placeholder */

    /* supported_versions: TLS 1.3 */
    put16(buf + pos, EXT_SUPPORTED_VERSIONS); pos += 2;
    put16(buf + pos, 3); pos += 2;   /* ext length */
    buf[pos++] = 2;                   /* versions list length */
    put16(buf + pos, TLS_VERSION_13); pos += 2;

    /* supported_groups: x25519 */
    put16(buf + pos, EXT_SUPPORTED_GROUPS); pos += 2;
    put16(buf + pos, 4); pos += 2;
    put16(buf + pos, 2); pos += 2;
    put16(buf + pos, GROUP_X25519); pos += 2;

    /* key_share: our x25519 public key */
    put16(buf + pos, EXT_KEY_SHARE); pos += 2;
    put16(buf + pos, 38); pos += 2;  /* ext length: 2+2+2+32 */
    put16(buf + pos, 36); pos += 2;  /* client shares length: 2+2+32 */
    put16(buf + pos, GROUP_X25519); pos += 2;  /* group */
    put16(buf + pos, 32); pos += 2;  /* key length */
    memcpy(buf + pos, pubkey, 32); pos += 32;

    /* signature_algorithms */
    put16(buf + pos, EXT_SIGNATURE_ALGOS); pos += 2;
    put16(buf + pos, 6); pos += 2;
    put16(buf + pos, 4); pos += 2;  /* list length */
    put16(buf + pos, SIG_RSA_PSS_SHA256); pos += 2;
    put16(buf + pos, SIG_ECDSA_SHA256); pos += 2;

    /* server_name (SNI) */
    if (hostname_len > 0) {
        put16(buf + pos, EXT_SERVER_NAME); pos += 2;
        put16(buf + pos, hostname_len + 5); pos += 2;
        put16(buf + pos, hostname_len + 3); pos += 2;
        buf[pos++] = 0;  /* host_name type */
        put16(buf + pos, hostname_len); pos += 2;
        memcpy(buf + pos, hostname, hostname_len); pos += hostname_len;
    }

    /* Fill extension list length */
    put16(buf + ext_start, pos - ext_start - 2);

    /* Fill handshake length */
    put24(buf + hdr_pos + 1, pos - hdr_pos - 4);

    return pos;
}

/* ---- ServerHello parsing ---- */

static int parse_server_hello(const uint8 *msg, int len,
                              uint8 server_pubkey[32])
{
    if (len < 39) return -1;
    int pos = 0;

    /* Skip: version(2) + random(32) */
    pos += 2 + 32;

    /* Session ID */
    int sid_len = msg[pos++];
    pos += sid_len;
    if (pos + 5 > len) return -1;

    /* Cipher suite */
    uint16 suite = get16(msg + pos); pos += 2;
    if (suite != 0x1301) return -1;  /* must be our suite */

    /* Compression */
    pos++;  /* skip compression method (0) */

    /* Extensions */
    if (pos + 2 > len) return -1;
    uint16 ext_len = get16(msg + pos); pos += 2;
    int ext_end = pos + ext_len;
    if (ext_end > len) return -1;

    int got_key = 0;
    while (pos + 4 <= ext_end) {
        uint16 etype = get16(msg + pos); pos += 2;
        uint16 elen = get16(msg + pos); pos += 2;
        if (pos + elen > ext_end) return -1;

        if (etype == EXT_KEY_SHARE && elen >= 36) {
            uint16 group = get16(msg + pos);
            uint16 klen = get16(msg + pos + 2);
            if (group == GROUP_X25519 && klen == 32) {
                memcpy(server_pubkey, msg + pos + 4, 32);
                got_key = 1;
            }
        }
        pos += elen;
    }

    return got_key ? 0 : -1;
}

/* ---- Main handshake ---- */

tls_conn_t *tls_connect(int sockfd, const char *hostname)
{
    tls_conn_t *t = (tls_conn_t *)malloc(sizeof(tls_conn_t));
    if (!t) return 0;
    memset(t, 0, sizeof(*t));
    t->fd = sockfd;

    /* Generate ephemeral X25519 key pair */
    uint8 privkey[32], pubkey[32];
    /* Simple RNG from uptime -- NOT cryptographically secure, but
       sufficient for a hobby OS. Real implementation needs /dev/urandom. */
    uint32 t0 = uptime_us(), t1;
    uint32 seed = t0 ^ (getpid() << 16);
    for (int i = 0; i < 32; i++) {
        seed = seed * 1103515245 + 12345;
        privkey[i] = (seed >> 16) & 0xFF;
    }
    x25519_base(pubkey, privkey);
    t1 = uptime_us();
    if (tls_debug) printf("  tls: x25519 keygen: %u ms\n", (t1-t0)/1000);
    t0 = t1;

    /* ClientHello random */
    uint8 client_random[32];
    for (int i = 0; i < 32; i++) {
        seed = seed * 1103515245 + 12345;
        client_random[i] = (seed >> 16) & 0xFF;
    }

    /* Build and send ClientHello */
    uint8 ch_msg[600];
    int ch_len = build_client_hello(ch_msg, hostname, pubkey, client_random);

    sha256_init(&t->transcript);
    sha256_update(&t->transcript, ch_msg, ch_len);

    if (send_record(t, CT_HANDSHAKE, ch_msg, ch_len) < 0)
        goto fail;

    /* Receive ServerHello -- use t->rbuf (in the malloc'd struct) */
    uint8 *recbuf = t->rbuf;
    int reclen;
    int rtype = recv_record(t, recbuf, &reclen);
    if (rtype == CT_ALERT || rtype != CT_HANDSHAKE ||
        reclen < 4 || recbuf[0] != HT_SERVER_HELLO)
        goto fail;
    t1 = uptime_us();
    if (tls_debug) printf("  tls: ServerHello recv: %u ms\n", (t1-t0)/1000);
    t0 = t1;

    sha256_update(&t->transcript, recbuf, reclen);

    uint8 server_pubkey[32];
    if (parse_server_hello(recbuf + 4, reclen - 4, server_pubkey) < 0)
        goto fail;

    /* Compute shared secret via X25519 */
    uint8 shared_secret[32];
    x25519(shared_secret, privkey, server_pubkey);
    t1 = uptime_us();
    if (tls_debug) printf("  tls: x25519 shared secret: %u ms\n", (t1-t0)/1000);
    t0 = t1;

    /* Key schedule: derive handshake keys */
    uint8 early_secret[32], derived[32], hs_secret[32];
    uint8 zeros[32];
    memset(zeros, 0, 32);

    /* Early Secret = HKDF-Extract(0, 0) */
    hkdf_extract(zeros, 32, zeros, 32, early_secret);

    /* Derived = Derive-Secret(early, "derived", empty_hash) */
    {
        uint8 empty_hash[32];
        sha256("", 0, empty_hash);
        hkdf_expand_label(early_secret, "derived", 7, empty_hash, 32, derived, 32);
    }

    /* Handshake Secret = HKDF-Extract(Derived, shared_secret) */
    hkdf_extract(derived, 32, shared_secret, 32, hs_secret);

    t1 = uptime_us();
    if (tls_debug) printf("  tls: key schedule: %u ms\n", (t1-t0)/1000);
    t0 = t1;

    /* Derive client/server handshake traffic secrets */
    uint8 c_hs_secret[32], s_hs_secret[32];
    derive_secret(hs_secret, "c hs traffic", 12, &t->transcript, c_hs_secret);
    derive_secret(hs_secret, "s hs traffic", 12, &t->transcript, s_hs_secret);

    /* Derive handshake traffic keys */
    uint8 s_hs_key[16], s_hs_iv[12];
    hkdf_expand_label(s_hs_secret, "key", 3, 0, 0, s_hs_key, 16);
    hkdf_expand_label(s_hs_secret, "iv", 2, 0, 0, s_hs_iv, 12);

    uint8 c_hs_key[16], c_hs_iv[12];
    hkdf_expand_label(c_hs_secret, "key", 3, 0, 0, c_hs_key, 16);
    hkdf_expand_label(c_hs_secret, "iv", 2, 0, 0, c_hs_iv, 12);

    /* Now receive the server's encrypted handshake messages:
       EncryptedExtensions, Certificate, CertificateVerify, Finished */
    memcpy(t->server_key, s_hs_key, 16);
    memcpy(t->server_iv, s_hs_iv, 12);
    t->server_seq = 0;

    /* Skip ChangeCipherSpec if present (middlebox compat) */
    rtype = recv_record(t, recbuf, &reclen);
    if (rtype == CT_CHANGE_CIPHER) {
        rtype = recv_record(t, recbuf, &reclen);
    }

    t1 = uptime_us();
    if (tls_debug) printf("  tls: handshake key derivation: %u ms\n", (t1-t0)/1000);
    t0 = t1;

    /* Process encrypted handshake records until we get Finished */
    int got_finished = 0;
    uint8 server_finished_verify[32];

    while (!got_finished) {
        if (rtype != CT_APPLICATION) goto fail;

        int inner_type = decrypt_record(t, recbuf, &reclen);
        if (inner_type != CT_HANDSHAKE) goto fail;

        /* Parse handshake message(s) in this record */
        int hpos = 0;
        while (hpos + 4 <= reclen) {
            uint8 htype = recbuf[hpos];
            uint32 hlen = get24(recbuf + hpos + 1);
            if (hpos + 4 + (int)hlen > reclen) break;

            /* Add to transcript (except Finished) */
            if (htype != HT_FINISHED) {
                sha256_update(&t->transcript, recbuf + hpos, 4 + hlen);
            }

            if (htype == HT_FINISHED) {
                if (hlen != 32) goto fail;
                memcpy(server_finished_verify, recbuf + hpos + 4, 32);
                /* Verify server Finished */
                uint8 finished_key[32];
                hkdf_expand_label(s_hs_secret, "finished", 8, 0, 0, finished_key, 32);
                sha256_ctx tmp;
                memcpy(&tmp, &t->transcript, sizeof(tmp));
                uint8 th[32];
                sha256_final(&tmp, th);
                uint8 expected[32];
                hmac_sha256(finished_key, 32, th, 32, expected);
                uint8 diff = 0;
                for (int i = 0; i < 32; i++)
                    diff |= expected[i] ^ server_finished_verify[i];
                if (diff) goto fail;

                /* Add Finished to transcript after verification */
                sha256_update(&t->transcript, recbuf + hpos, 4 + hlen);
                got_finished = 1;
            }

            hpos += 4 + hlen;
        }

        if (!got_finished) {
            rtype = recv_record(t, recbuf, &reclen);
        }
    }

    t1 = uptime_us();
    if (tls_debug) printf("  tls: encrypted handshake: %u ms\n", (t1-t0)/1000);
    t0 = t1;

    /* Derive application traffic keys BEFORE sending client Finished.
       RFC 8446 Section 7.1: the transcript for app keys includes
       everything through the server Finished, NOT the client Finished. */
    {
        uint8 empty_hash[32];
        sha256("", 0, empty_hash);
        hkdf_expand_label(hs_secret, "derived", 7, empty_hash, 32, derived, 32);
        uint8 master_secret[32];
        hkdf_extract(derived, 32, zeros, 32, master_secret);

        uint8 c_ap_secret[32], s_ap_secret[32];
        derive_secret(master_secret, "c ap traffic", 12, &t->transcript, c_ap_secret);
        derive_secret(master_secret, "s ap traffic", 12, &t->transcript, s_ap_secret);

        /* Save app keys -- will activate after sending client Finished */
        hkdf_expand_label(c_ap_secret, "key", 3, 0, 0, t->client_key, 16);
        hkdf_expand_label(c_ap_secret, "iv", 2, 0, 0, t->client_iv, 12);
        hkdf_expand_label(s_ap_secret, "key", 3, 0, 0, t->server_key, 16);
        hkdf_expand_label(s_ap_secret, "iv", 2, 0, 0, t->server_iv, 12);
    }

    /* Send client Finished (encrypted with handshake keys) */
    {
        uint8 finished_key[32];
        hkdf_expand_label(c_hs_secret, "finished", 8, 0, 0, finished_key, 32);
        sha256_ctx tmp;
        memcpy(&tmp, &t->transcript, sizeof(tmp));
        uint8 th[32];
        sha256_final(&tmp, th);
        uint8 verify_data[32];
        hmac_sha256(finished_key, 32, th, 32, verify_data);

        uint8 fin_msg[36];
        fin_msg[0] = HT_FINISHED;
        put24(fin_msg + 1, 32);
        memcpy(fin_msg + 4, verify_data, 32);

        /* Send with handshake keys (NOT app keys) */
        uint8 save_key[16], save_iv[12];
        memcpy(save_key, t->client_key, 16);
        memcpy(save_iv, t->client_iv, 12);
        memcpy(t->client_key, c_hs_key, 16);
        memcpy(t->client_iv, c_hs_iv, 12);
        t->client_seq = 0;
        int rc = send_encrypted(t, CT_HANDSHAKE, fin_msg, 36);
        /* Switch to app keys for all future sends */
        memcpy(t->client_key, save_key, 16);
        memcpy(t->client_iv, save_iv, 12);
        t->client_seq = 0;
        if (rc < 0) goto fail;
    }

    /* Server read keys already set to app keys above.
       Reset server sequence for application data. */
    t->server_seq = 0;

    /* Drain any post-handshake messages (NewSessionTicket etc.)
       that arrive before application data. These are encrypted
       with the server's application traffic keys. */
    {
        /* Master Secret = HKDF-Extract(Derive-Secret(hs, "derived", ""), 0) */
        uint8 empty_hash[32];
        sha256("", 0, empty_hash);
        hkdf_expand_label(hs_secret, "derived", 7, empty_hash, 32, derived, 32);
        uint8 master_secret[32];
        hkdf_extract(derived, 32, zeros, 32, master_secret);

        uint8 c_ap_secret[32], s_ap_secret[32];
        derive_secret(master_secret, "c ap traffic", 12, &t->transcript, c_ap_secret);
        derive_secret(master_secret, "s ap traffic", 12, &t->transcript, s_ap_secret);

        hkdf_expand_label(c_ap_secret, "key", 3, 0, 0, t->client_key, 16);
        hkdf_expand_label(c_ap_secret, "iv", 2, 0, 0, t->client_iv, 12);
        hkdf_expand_label(s_ap_secret, "key", 3, 0, 0, t->server_key, 16);
        hkdf_expand_label(s_ap_secret, "iv", 2, 0, 0, t->server_iv, 12);
        t->client_seq = 0;
        t->server_seq = 0;
    }

    t1 = uptime_us();
    if (tls_debug) printf("  tls: app key derivation + client Finished: %u ms\n", (t1-t0)/1000);

    t->state = 1;
    return t;

fail:
    free(t);
    return 0;
}

/* ---- Application data I/O ---- */

int tls_read(tls_conn_t *t, void *buf, int len)
{
    if (!t || t->state != 1) return -1;

    /* Return buffered plaintext first */
    if (t->ptpos < t->ptlen) {
        int avail = t->ptlen - t->ptpos;
        if (avail > len) avail = len;
        memcpy(buf, t->ptbuf + t->ptpos, avail);
        t->ptpos += avail;
        return avail;
    }

    /* Read next record */
    uint8 *recbuf = tls_scratch2;
    int reclen;
    uint32 rd0 = uptime_us();
    int rtype = recv_record(t, recbuf, &reclen);
    uint32 rd1 = uptime_us();
    if (tls_debug) printf("  tls_read: recv %u ms type=%d len=%d\n", (rd1-rd0)/1000, rtype, reclen);
    if (rtype < 0) return -1;

    if (rtype == CT_APPLICATION) {
        int inner = decrypt_record(t, recbuf, &reclen);
        /* Skip post-handshake messages (NewSessionTicket etc.) */
        if (inner == CT_HANDSHAKE)
            return tls_read(t, buf, len);
        if (inner == CT_APPLICATION) {
            /* Buffer decrypted data */
            int copy = reclen < (int)sizeof(t->ptbuf) ? reclen : (int)sizeof(t->ptbuf);
            memcpy(t->ptbuf, recbuf, copy);
            t->ptlen = copy;
            t->ptpos = 0;
            /* Return as much as requested */
            int avail = copy < len ? copy : len;
            memcpy(buf, t->ptbuf, avail);
            t->ptpos = avail;
            return avail;
        } else if (inner == CT_ALERT) {
            t->state = -1;
            return 0;  /* close */
        }
    }

    return -1;
}

int tls_write(tls_conn_t *t, const void *buf, int len)
{
    if (!t || t->state != 1) return -1;
    return send_encrypted(t, CT_APPLICATION, buf, len) < 0 ? -1 : len;
}

void tls_close(tls_conn_t *t)
{
    if (!t) return;
    /* Send close_notify alert */
    if (t->state == 1) {
        uint8 alert[2] = {1, 0};  /* warning, close_notify */
        send_encrypted(t, CT_ALERT, alert, 2);
    }
    close(t->fd);
    free(t);
}
