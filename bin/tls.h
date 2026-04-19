#pragma once
/*
 * tls.h - TLS 1.3 client (RFC 8446)
 *
 * Supports: TLS_AES_128_GCM_SHA256, X25519 key exchange.
 * No certificate verification. Client-only.
 */

#include "ulib.h"

typedef struct tls_conn tls_conn_t;

/* Connect: perform TLS 1.3 handshake over an existing TCP socket.
   Returns NULL on failure. */
tls_conn_t *tls_connect(int sockfd, const char *hostname);

/* Read decrypted application data. Returns bytes read, 0 on close, -1 on error. */
int tls_read(tls_conn_t *t, void *buf, int len);

/* Write application data (encrypted). Returns bytes written or -1. */
int tls_write(tls_conn_t *t, const void *buf, int len);

/* Close the TLS connection and free resources. */
void tls_close(tls_conn_t *t);

/* Set to 1 to enable timing debug output. */
extern int tls_debug;
