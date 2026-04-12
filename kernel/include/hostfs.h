#pragma once

/*
 * hostfs.h - Wire protocol for the host-files mount point.
 *
 * yw5os exposes a single virtual mount point at /host that is
 * served by a small Python helper running on the host machine.
 * Communication is over TCP, request/response, length-prefixed.
 *
 * Wire format (all integers little-endian):
 *
 *   request:
 *     u32  len         (length of remainder, NOT including this u32)
 *     u32  tag         (chosen by client, echoed in reply)
 *     u8   op
 *     ...op-specific args...
 *
 *   reply:
 *     u32  len         (length of remainder, NOT including this u32)
 *     u32  tag         (echo of the request tag)
 *     i32  status      (0 = ok, negative = error)
 *     ...payload (only if status == 0)...
 *
 * The header for a request is therefore [4 len][4 tag][1 op] = 9 bytes
 * minimum, and for a reply [4 len][4 tag][4 status] = 12 bytes minimum.
 *
 * `len` always counts the bytes that follow the `len` field itself, so
 * a reply with no payload has len = 8 (tag + status), and a request
 * with no args has len = 5 (tag + op).
 *
 * The whole protocol is synchronous: the client sends one request and
 * waits for one reply before sending the next. The kernel side keeps
 * a single TCP connection to the helper, serialised by a sleeplock.
 */

#define HOSTFS_DEFAULT_PORT     9999
#define HOSTFS_PROTO_VERSION    1

#define HOSTFS_MSG_MAX          8192    /* max payload per message */

/* Op codes (request body is op-specific). */
#define HFS_OP_HELLO    1   /* args: u32 client_version
                               reply: u32 server_version, u32 caps */
#define HFS_OP_STAT     2   /* args: u16 path_len, path
                               reply: u8 type, u32 size, u16 mode, u32 mtime */
#define HFS_OP_LIST     3   /* args: u16 path_len, path,
                                      u32 offset, u32 max_count
                               reply: u32 count, u32 has_more,
                                      count * { u8 type, u32 size,
                                                u16 name_len, name }
                               (paginated -- kernel re-issues with
                               offset = previous offset + previous
                               count until has_more is 0; max_count
                               caps the server reply to whatever the
                               kernel cache can hold) */
#define HFS_OP_OPEN     4   /* args: u8 flags, u16 path_len, path
                               reply: u32 handle */
#define HFS_OP_READ     5   /* args: u32 handle, u32 offset, u32 len
                               reply: bytes (length implicit in msg len) */
#define HFS_OP_CLOSE    6   /* args: u32 handle
                               reply: empty */
/* v2: WRITE, CREATE, UNLINK, MKDIR, RENAME */

/* OPEN flags (from kernel POV; map onto host O_*). */
#define HFS_O_READ      0x01
#define HFS_O_WRITE     0x02
#define HFS_O_CREATE    0x04
#define HFS_O_TRUNC     0x08

/* Capability bits returned by HELLO. */
#define HFS_CAP_RW      0x01    /* server allows write ops */

/* Server-side type values returned by STAT/LIST. */
#define HFS_T_FILE      1
#define HFS_T_DIR       2

/* Status codes (negative). 0 means success. */
#define HFS_E_NOENT     -2
#define HFS_E_PERM      -13
#define HFS_E_INVAL     -22
#define HFS_E_IO        -5
#define HFS_E_NOSYS     -38

#ifndef MKFS_HOST

#include "types.h"
struct stat;

void hostfs_init(void);
int  hostfs_open(const char *path, int omode);
int  hostfs_stat_path(const char *path, struct stat *st);
int  hostfs_stat_rfd(int rfd, struct stat *st);
int  hostfs_read(int rfd, char *dst, uint32 *poff, int n);
int  hostfs_write(int rfd, const char *src, uint32 *poff, int n);
void hostfs_close(int rfd);
int  hostfs_is_remote_path(const char *path);
int  hostfs_filesize(int rfd);

#endif
