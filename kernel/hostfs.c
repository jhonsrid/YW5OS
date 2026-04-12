/*
 * hostfs.c - Kernel client for the /host virtual mount point.
 *
 * This is the in-kernel half of the host-files feature. The other
 * half is tools/hostfs.py running on the host machine. We open one
 * persistent TCP connection to the helper on first use and serialise
 * all requests behind a sleeplock so a single response stream maps
 * cleanly back to the requesting process.
 *
 * The kernel never has a "real" inode for a remote file. Instead,
 * the syscall layer detects path prefixes of /host and routes them
 * to the hostfs_* entry points below. Open files of remote origin
 * are FD_REMOTE and stash a small index (an "rfd") into the local
 * r_pool[] in the file struct's `major` field. r_pool slots cache
 * the type / size / mode of the entry, plus either a server-side
 * file handle (for regular files) or a snapshot of the directory
 * contents (for directories) so that subsequent read() calls can
 * spool out fixed-size struct dirents without going back to the
 * server every time.
 *
 * The protocol is documented in kernel/include/hostfs.h and
 * implemented on the server side in tools/hostfs.py.
 */

#include "types.h"
#include "x86.h"
#include "string.h"
#include "printf.h"
#include "klog.h"
#include "proc.h"
#include "fs.h"
#include "stat.h"
#include "net.h"
#include "hostfs.h"

/* ---- Helper-server endpoint ----------------------------------- *
 *
 * Hard-coded for QEMU SLIRP for v1: 10.0.2.2 is the host gateway,
 * port 9999 is the hostfs default. Override with a sysctl/env var
 * once we have one.
 */
#define HOSTFS_SERVER_IP                                                  \
    (((uint32)10 << 24) | ((uint32)0 << 16) | ((uint32)2 << 8) | 2)
#define HOSTFS_SERVER_PORT  HOSTFS_DEFAULT_PORT

/* ---- r_file pool ---------------------------------------------- */

#define HFS_NFILES       16
#define HFS_PAGE_SIZE    64         /* dirents cached per page */
#define HFS_NAMELEN      (DIRSIZ + 1) /* 30 chars + NUL terminator --
                                         struct dirent on the YW5OS fs
                                         caps at DIRSIZ=30, and we keep
                                         one extra slot here purely for
                                         the in-cache NUL so the dirent
                                         emit loop can use the full 30
                                         characters of the name. */
#define HFS_PATH_MAX     256

struct r_file {
    int     in_use;
    uint8   type;        /* T_DIR or T_FILE */
    uint32  size;
    uint16  mode;
    uint32  handle;      /* server-side handle (only for T_FILE) */

    /* Directory pagination state, only valid for T_DIR. The cache
     * holds one page of HFS_PAGE_SIZE entries at a time; when the
     * caller's read offset moves outside [page_start,
     * page_start+page_count) we re-issue OP_LIST to fetch the
     * next page. has_more is the server's flag from the most
     * recent page reply. */
    char    dir_path[HFS_PATH_MAX];
    int     page_start;
    int     page_count;
    int     has_more;
    char    dir_names[HFS_PAGE_SIZE][HFS_NAMELEN];
};

static struct r_file r_pool[HFS_NFILES];

uint32 hostfs_pool_bytes(void) { return (uint32)sizeof(r_pool); }

static int rfile_alloc(void)
{
    for (int i = 0; i < HFS_NFILES; i++) {
        if (!r_pool[i].in_use) {
            memset(&r_pool[i], 0, sizeof(r_pool[i]));
            r_pool[i].in_use = 1;
            return i;
        }
    }
    return -1;
}

static void rfile_free(int rfd)
{
    if (rfd >= 0 && rfd < HFS_NFILES)
        r_pool[rfd].in_use = 0;
}

/* ---- Connection state + sleeplock ----------------------------- */

static struct tcb *hostfs_tcb;
static int          hostfs_connected;
static int          hostfs_busy;       /* sleeplock: 1 = held */
static uint32       hostfs_next_tag = 1;

static void hostfs_lock(void)
{
    cli();
    while (hostfs_busy)
        sleep(&hostfs_busy);
    hostfs_busy = 1;
    sti();
}

static void hostfs_unlock(void)
{
    cli();
    hostfs_busy = 0;
    wakeup(&hostfs_busy);
    sti();
}

/* Tear down the persistent connection. Called on any transport
 * error so the next op reconnects fresh -- otherwise a half-consumed
 * reply (e.g. left behind by a process killed mid-read) corrupts
 * every subsequent request. Lock must be held by the caller. */
static void hostfs_drop_conn(void)
{
    if (hostfs_tcb) {
        tcp_socket_close(hostfs_tcb);
        hostfs_tcb = 0;
    }
    hostfs_connected = 0;
}

/* ---- TCP framing helpers -------------------------------------- *
 *
 * tcp_socket_read/write are short-counted; loop until the whole
 * range has moved or the connection drops.
 */
static int tcp_send_all(const void *buf, int n)
{
    const char *p = (const char *)buf;
    int left = n;
    while (left > 0) {
        int w = tcp_socket_write(hostfs_tcb, p, left);
        if (w <= 0)
            return -1;
        p += w;
        left -= w;
    }
    return 0;
}

static int tcp_recv_all(void *buf, int n)
{
    char *p = (char *)buf;
    int left = n;
    while (left > 0) {
        int r = tcp_socket_read(hostfs_tcb, p, left);
        if (r <= 0)
            return -1;
        p += r;
        left -= r;
    }
    return 0;
}

/* ---- Wire encoding -------------------------------------------- */

static void wr_u32(uint8 *p, uint32 v)
{
    p[0] = (uint8)(v        & 0xff);
    p[1] = (uint8)((v >> 8) & 0xff);
    p[2] = (uint8)((v >> 16) & 0xff);
    p[3] = (uint8)((v >> 24) & 0xff);
}

static void wr_u16(uint8 *p, uint16 v)
{
    p[0] = (uint8)(v        & 0xff);
    p[1] = (uint8)((v >> 8) & 0xff);
}

static uint32 rd_u32(const uint8 *p)
{
    return (uint32)p[0] | ((uint32)p[1] << 8) |
           ((uint32)p[2] << 16) | ((uint32)p[3] << 24);
}

static uint16 rd_u16(const uint8 *p)
{
    return (uint16)((uint32)p[0] | ((uint32)p[1] << 8));
}

/* Send a request whose body is `op` followed by `args_len` bytes
 * from `args`. Returns the tag chosen for this request, or -1 on
 * a TCP error (in which case the connection has been dropped). */
static int send_request(uint8 op, const void *args, int args_len)
{
    uint8 hdr[9];
    uint32 tag = hostfs_next_tag++;
    /* Length covers tag (4) + op (1) + args. */
    wr_u32(hdr + 0, (uint32)(5 + args_len));
    wr_u32(hdr + 4, tag);
    hdr[8] = op;
    if (tcp_send_all(hdr, 9) < 0)               goto fail;
    if (args_len > 0 && tcp_send_all(args, args_len) < 0) goto fail;
    return (int)tag;
fail:
    hostfs_drop_conn();
    return -1;
}

/* Receive one reply matching `expected_tag` into `payload`. Returns
 * the payload length on success, negative on transport error
 * (connection is dropped), or the negative status code from the
 * server (connection still ok). */
static int recv_reply(int expected_tag, void *payload, int payload_max)
{
    uint8 lenbuf[4];
    if (tcp_recv_all(lenbuf, 4) < 0)            goto fail;
    uint32 len = rd_u32(lenbuf);
    if (len < 8 || len > HOSTFS_MSG_MAX)        goto fail;

    /* Read the rest of the message into a temp buffer. We hold the
       sleeplock so this static buffer is safe. */
    static uint8 rxbuf[HOSTFS_MSG_MAX];
    if (tcp_recv_all(rxbuf, (int)len) < 0)      goto fail;

    uint32 tag = rd_u32(rxbuf + 0);
    int32  status = (int32)rd_u32(rxbuf + 4);

    if (tag != (uint32)expected_tag)            goto fail;

    if (status != 0)
        return status;          /* server-side error, connection still ok */

    int plen = (int)len - 8;
    if (plen > payload_max)
        return -1;              /* protocol bug -- too big -- drop client side */
    if (plen > 0 && payload)
        memmove(payload, rxbuf + 8, plen);
    return plen;

fail:
    hostfs_drop_conn();
    return -1;
}

/* ---- Connection setup ----------------------------------------- */

static int do_hello(void)
{
    uint8 args[4];
    wr_u32(args, HOSTFS_PROTO_VERSION);
    int tag = send_request(HFS_OP_HELLO, args, 4);
    if (tag < 0)
        return -1;
    uint8 reply[8];
    int n = recv_reply(tag, reply, sizeof(reply));
    if (n < 8)
        return -1;
    /* Server caps in reply[4..7] are ignored for now (read-only). */
    return 0;
}

static int hostfs_ensure_connected(void)
{
    if (hostfs_connected)
        return 0;

    hostfs_tcb = tcp_socket_open();
    if (!hostfs_tcb) {
        klog("hostfs", "tcp_socket_open failed");
        return -1;
    }

    if (tcp_socket_connect(hostfs_tcb, HOSTFS_SERVER_IP,
                           HOSTFS_SERVER_PORT) < 0) {
        klog("hostfs", "connect to %d.%d.%d.%d:%d failed",
             (HOSTFS_SERVER_IP >> 24) & 0xFF,
             (HOSTFS_SERVER_IP >> 16) & 0xFF,
             (HOSTFS_SERVER_IP >>  8) & 0xFF,
             (HOSTFS_SERVER_IP      ) & 0xFF,
             HOSTFS_SERVER_PORT);
        tcp_socket_close(hostfs_tcb);
        hostfs_tcb = 0;
        return -1;
    }

    if (do_hello() < 0) {
        klog("hostfs", "HELLO handshake failed");
        tcp_socket_close(hostfs_tcb);
        hostfs_tcb = 0;
        return -1;
    }

    klog("hostfs", "connected to %d.%d.%d.%d:%d",
         (HOSTFS_SERVER_IP >> 24) & 0xFF,
         (HOSTFS_SERVER_IP >> 16) & 0xFF,
         (HOSTFS_SERVER_IP >>  8) & 0xFF,
         (HOSTFS_SERVER_IP      ) & 0xFF,
         HOSTFS_SERVER_PORT);
    hostfs_connected = 1;
    return 0;
}

/* ---- Op wrappers ---------------------------------------------- */

/* Build a STAT/LIST/OPEN args buffer with a length-prefixed path. */
static int build_path_args(uint8 *buf, int max, const char *path,
                           int prefix_bytes)
{
    int plen = 0;
    while (path[plen]) plen++;
    if (plen > 256) plen = 256;
    if (prefix_bytes + 2 + plen > max)
        return -1;
    /* Caller may have already filled prefix_bytes. */
    wr_u16(buf + prefix_bytes, (uint16)plen);
    memmove(buf + prefix_bytes + 2, path, plen);
    return prefix_bytes + 2 + plen;
}

struct host_stat {
    uint8  type;
    uint32 size;
    uint16 mode;
    uint32 mtime;
};

/* STAT a host path. Caller already holds the sleeplock. */
static int do_stat(const char *path, struct host_stat *out)
{
    uint8 args[300];
    int n = build_path_args(args, sizeof(args), path, 0);
    if (n < 0) return -1;
    int tag = send_request(HFS_OP_STAT, args, n);
    if (tag < 0) return -1;

    uint8 reply[16];
    int rn = recv_reply(tag, reply, sizeof(reply));
    if (rn < 0) return rn;
    if (rn < 1 + 4 + 2 + 4) return -1;

    out->type  = reply[0];
    out->size  = rd_u32(reply + 1);
    out->mode  = rd_u16(reply + 5);
    out->mtime = rd_u32(reply + 7);
    return 0;
}

/* Fetch one page of directory entries starting at `offset` into
 * rf->dir_names[]. Caller holds the sleeplock. Updates page_start /
 * page_count / has_more on the rfile. */
static int do_list_page(const char *rel_path, uint32 offset,
                        struct r_file *rf)
{
    uint8 args[HFS_PATH_MAX + 16];
    int plen = 0;
    while (rel_path[plen]) plen++;
    if (plen > HFS_PATH_MAX) plen = HFS_PATH_MAX;
    if (2 + plen + 4 + 4 > (int)sizeof(args)) return -1;
    wr_u16(args, (uint16)plen);
    memmove(args + 2, rel_path, plen);
    wr_u32(args + 2 + plen,     offset);
    wr_u32(args + 2 + plen + 4, (uint32)HFS_PAGE_SIZE);
    int args_len = 2 + plen + 4 + 4;

    int tag = send_request(HFS_OP_LIST, args, args_len);
    if (tag < 0) return -1;

    static uint8 reply[HOSTFS_MSG_MAX];
    int rn = recv_reply(tag, reply, sizeof(reply));
    if (rn < 8) return rn < 0 ? rn : -1;

    uint32 count    = rd_u32(reply + 0);
    uint32 has_more = rd_u32(reply + 4);

    rf->page_start = (int)offset;
    rf->page_count = 0;
    rf->has_more   = (int)has_more;

    int idx = 8;
    for (uint32 i = 0; i < count && idx < rn &&
                       rf->page_count < HFS_PAGE_SIZE; i++) {
        if (idx + 1 + 4 + 2 > rn) break;
        idx += 1 + 4;          /* skip type + size */
        uint16 nlen = rd_u16(reply + idx);
        idx += 2;
        if (idx + nlen > rn) break;
        int n2 = nlen < HFS_NAMELEN - 1 ? nlen : HFS_NAMELEN - 1;
        memmove(rf->dir_names[rf->page_count], reply + idx, n2);
        rf->dir_names[rf->page_count][n2] = 0;
        rf->page_count++;
        idx += nlen;
    }
    return 0;
}

/* OPEN a host file. Returns server-side handle in *out_handle. */
static int do_open(const char *path, int flags, uint32 *out_handle)
{
    uint8 args[300];
    args[0] = (uint8)flags;
    int n = build_path_args(args, sizeof(args), path, 1);
    if (n < 0) return -1;
    int tag = send_request(HFS_OP_OPEN, args, n);
    if (tag < 0) return -1;

    uint8 reply[8];
    int rn = recv_reply(tag, reply, sizeof(reply));
    if (rn < 4) return rn < 0 ? rn : -1;
    *out_handle = rd_u32(reply);
    return 0;
}

/* READ from a server-side handle. Returns bytes read (0 = EOF). */
static int do_read(uint32 handle, uint32 offset, int len, char *dst)
{
    if (len > HOSTFS_MSG_MAX - 16)
        len = HOSTFS_MSG_MAX - 16;
    uint8 args[12];
    wr_u32(args + 0, handle);
    wr_u32(args + 4, offset);
    wr_u32(args + 8, (uint32)len);
    int tag = send_request(HFS_OP_READ, args, 12);
    if (tag < 0) return -1;

    static uint8 reply[HOSTFS_MSG_MAX];
    int rn = recv_reply(tag, reply, sizeof(reply));
    if (rn < 0) return rn;
    memmove(dst, reply, rn);
    return rn;
}

static void do_close_handle(uint32 handle)
{
    uint8 args[4];
    wr_u32(args, handle);
    int tag = send_request(HFS_OP_CLOSE, args, 4);
    if (tag >= 0)
        (void)recv_reply(tag, 0, 0);
}

/* Map a server-side type to our T_FILE / T_DIR. */
static uint16 host_type_to_local(uint8 t)
{
    if (t == HFS_T_DIR)  return T_DIR;
    if (t == HFS_T_FILE) return T_FILE;
    return 0;
}

/* ---- Public API used by syscall.c / file.c -------------------- */

void hostfs_init(void)
{
    hostfs_connected = 0;
    hostfs_busy = 0;
    hostfs_next_tag = 1;
    for (int i = 0; i < HFS_NFILES; i++)
        r_pool[i].in_use = 0;
}

/* True if `path` lives under the synthetic /host mount. */
int hostfs_is_remote_path(const char *path)
{
    if (!path) return 0;
    return path[0] == '/' && path[1] == 'h' && path[2] == 'o' &&
           path[3] == 's' && path[4] == 't' &&
           (path[5] == '\0' || path[5] == '/');
}

/* Strip the /host prefix. "/host" → "", "/host/foo" → "foo". */
static const char *strip_host_prefix(const char *path)
{
    if (path[5] == '\0')
        return "";              /* root of export */
    return path + 6;            /* skip "/host/" */
}

int hostfs_open(const char *path, int omode)
{
    if (hostfs_ensure_connected() < 0)
        return -1;

    const char *rel = strip_host_prefix(path);
    int rfd = -1;

    hostfs_lock();

    struct host_stat hs;
    if (do_stat(rel, &hs) < 0)
        goto out;

    rfd = rfile_alloc();
    if (rfd < 0)
        goto out;
    struct r_file *rf = &r_pool[rfd];
    rf->type = host_type_to_local(hs.type);
    rf->size = hs.size;
    rf->mode = hs.mode;

    if (rf->type == T_DIR) {
        /* Stash the relative path so subsequent page fetches in
           hostfs_read() know what to ask for. */
        int dl = 0;
        while (rel[dl] && dl < HFS_PATH_MAX - 1) {
            rf->dir_path[dl] = rel[dl];
            dl++;
        }
        rf->dir_path[dl] = 0;
        if (do_list_page(rel, 0, rf) < 0) {
            rfile_free(rfd);
            rfd = -1;
            goto out;
        }
    } else if (rf->type == T_FILE) {
        uint32 hflags = HFS_O_READ;
        if (omode & O_WRONLY) hflags = HFS_O_WRITE;
        if (omode & O_RDWR)   hflags = HFS_O_READ | HFS_O_WRITE;
        if (omode & O_CREATE) hflags |= HFS_O_CREATE;
        if (omode & O_TRUNC)  hflags |= HFS_O_TRUNC;
        if (do_open(rel, (int)hflags, &rf->handle) < 0) {
            rfile_free(rfd);
            rfd = -1;
            goto out;
        }
    } else {
        rfile_free(rfd);
        rfd = -1;
    }

out:
    hostfs_unlock();
    return rfd;
}

int hostfs_stat_path(const char *path, struct stat *st)
{
    if (hostfs_ensure_connected() < 0)
        return -1;
    const char *rel = strip_host_prefix(path);

    hostfs_lock();
    struct host_stat hs;
    int rc = do_stat(rel, &hs);
    hostfs_unlock();
    if (rc < 0) return -1;

    st->type  = host_type_to_local(hs.type);
    st->mode  = hs.mode;
    st->dev   = 0xFF;          /* synthetic device id for /host */
    st->ino   = 0;
    st->nlink = 1;
    st->size  = hs.size;
    return 0;
}

int hostfs_filesize(int rfd)
{
    if (rfd < 0 || rfd >= HFS_NFILES || !r_pool[rfd].in_use)
        return -1;
    return (int)r_pool[rfd].size;
}

int hostfs_stat_rfd(int rfd, struct stat *st)
{
    if (rfd < 0 || rfd >= HFS_NFILES || !r_pool[rfd].in_use)
        return -1;
    struct r_file *rf = &r_pool[rfd];
    st->type  = rf->type;
    st->mode  = rf->mode;
    st->dev   = 0xFF;
    st->ino   = (uint32)rfd + 1;
    st->nlink = 1;
    st->size  = rf->size;
    return 0;
}

/* Read from a remote fd. For files, fetches `n` bytes from the
 * server starting at *poff and advances *poff. For directories,
 * spools out fixed-size struct dirents from the cached listing,
 * using *poff as the next-entry index. */
int hostfs_read(int rfd, char *dst, uint32 *poff, int n)
{
    if (rfd < 0 || rfd >= HFS_NFILES || !r_pool[rfd].in_use)
        return -1;
    struct r_file *rf = &r_pool[rfd];

    if (rf->type == T_DIR) {
        int written = 0;
        int idx = (int)*poff;
        while (n >= (int)sizeof(struct dirent)) {
            /* If `idx` falls outside the cached page, refetch from
               the server starting at `idx`. Handles both forward
               sequential reads (the common case) and the seek-back
               case (idx < page_start) -- for the latter we just ask
               the server for a fresh page anchored at idx. */
            if (idx < rf->page_start ||
                idx >= rf->page_start + rf->page_count) {
                if (idx >= rf->page_start + rf->page_count &&
                    !rf->has_more)
                    break;
                if (hostfs_ensure_connected() < 0)
                    break;
                hostfs_lock();
                int rc = do_list_page(rf->dir_path, (uint32)idx, rf);
                hostfs_unlock();
                if (rc < 0) break;
                if (rf->page_count == 0) break;   /* nothing more */
            }

            int local = idx - rf->page_start;
            if (local < 0 || local >= rf->page_count) break;

            struct dirent de;
            memset(&de, 0, sizeof(de));
            de.inum = (uint16)(idx + 1);
            int nl = 0;
            while (nl < DIRSIZ && rf->dir_names[local][nl]) {
                de.name[nl] = rf->dir_names[local][nl];
                nl++;
            }
            memmove(dst + written, &de, sizeof(de));
            written += sizeof(de);
            n -= sizeof(de);
            idx++;
        }
        *poff = (uint32)idx;
        return written;
    }

    if (rf->type == T_FILE) {
        if (hostfs_ensure_connected() < 0)
            return -1;
        hostfs_lock();
        int got = do_read(rf->handle, *poff, n, dst);
        hostfs_unlock();
        if (got > 0)
            *poff += (uint32)got;
        return got;
    }

    return -1;
}

int hostfs_write(int rfd, const char *src, uint32 *poff, int n)
{
    /* Write path is stubbed for v1 -- server is read-only. */
    (void)rfd; (void)src; (void)poff; (void)n;
    return -1;
}

void hostfs_close(int rfd)
{
    if (rfd < 0 || rfd >= HFS_NFILES || !r_pool[rfd].in_use)
        return;
    struct r_file *rf = &r_pool[rfd];

    if (rf->type == T_FILE && hostfs_connected) {
        hostfs_lock();
        do_close_handle(rf->handle);
        hostfs_unlock();
    }
    rfile_free(rfd);
}
