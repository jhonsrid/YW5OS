# HostFS -- Mount a Host Directory at /host

`hostfs` is a small custom request/response protocol that lets yw5os see files on the host machine as a virtual mount point at `/host`. The host runs a tiny Python helper that listens on TCP and serves a single export root; the kernel speaks the protocol from `kernel/hostfs.c` and routes any path beginning with `/host` (or any relative path while you're `cd`'d inside the tree) to the remote backend instead of the disk filesystem. There's no NFS / SMB / 9P involved -- this is a hand-rolled minimal protocol designed to be small enough to debug from `tcpdump` and small enough to read end-to-end in one sitting.

## Running it

On the host, in another terminal:

```bash
$ ./tools/hostfs.py /Users/john/share
hostfs: listening on tcp://0.0.0.0:9999, exporting /Users/john/share (ro)
```

Then boot yw5os normally:

```bash
$ make run-disk
```

Inside the OS, `/host` springs into existence on first access. The kernel lazily TCP-connects to `10.0.2.2:9999` (the QEMU SLIRP host gateway) on the very first `/host` operation and reuses that one connection for the rest of the session.

```text
$ ls /host
README.md
demo.vgm
src/
$ cat /host/README.md
$ cd /host
$ pwd
/host
$ cd src
$ cat foo.c
$ cp foo.c /tmp/foo.c       # copy host file into the OS disk
$ vgmplay /host/demo.vgm    # stream a host file as if it were local
$ tcc /host/src/foo.c -o /tmp/foo -B/lib -lc -static -I/include
$ /host/bin/myprog          # exec straight out of the host fs
```

Read-only is the default. The `--rw` flag on `hostfs.py` enables write capability, but the kernel-side `WRITE`/`CREATE`/`UNLINK`/`MKDIR`/`RENAME` ops are stubbed for v1 -- they're a small additional change once you actually need them.

## Wire protocol

Length-prefixed binary, all little-endian. Each direction:

```
request:                                reply:
  u32  len                                u32  len
  u32  tag                                u32  tag
  u8   op                                 i32  status      (0 ok / -errno)
  ...op-specific args                     ...payload (only if status == 0)
```

`len` counts bytes after the `len` field itself.

| op | request body | reply body |
|---|---|---|
| `HELLO` (1) | `u32 client_version` | `u32 server_version`, `u32 caps` |
| `STAT` (2)  | `u16 path_len`, path | `u8 type`, `u32 size`, `u16 mode`, `u32 mtime` |
| `LIST` (3)  | `u16 path_len`, path, `u32 offset`, `u32 max_count` | `u32 count`, `u32 has_more`, count x {`u8 type`, `u32 size`, `u16 nlen`, name} |
| `OPEN` (4)  | `u8 flags`, `u16 path_len`, path | `u32 handle` |
| `READ` (5)  | `u32 handle`, `u32 offset`, `u32 len` | bytes (length implicit in msg `len`) |
| `CLOSE` (6) | `u32 handle` | (empty) |

Constants and exact field layouts live in `kernel/include/hostfs.h`; the Python implementation in `tools/hostfs.py` is the matching reference. `MSG_MAX` is 8 KiB.

`LIST` is paginated: the kernel tells the server how big its in-RAM directory cache is via `max_count`, the server returns up to that many entries (or as many as fit in the wire budget -- whichever is smaller), and sets `has_more` so the kernel knows whether to fetch the next page. A 1000-entry directory walks across ~16 page fetches, totally transparent to the calling user program.

The protocol is strictly synchronous -- at most one in-flight request per connection, request/reply pairs serialised by a kernel sleeplock. On any TCP transport error (process killed mid-read, server restarted, etc.) the kernel drops and re-creates the connection on the next `/host` access; server-side application errors (file not found, etc.) leave the connection healthy.

## Inside yw5os

A new file type `FD_REMOTE` sits alongside `FD_INODE`/`FD_DEVICE`/`FD_PIPE`/`FD_SOCKET` in `kernel/file.c`. The kernel keeps a 16-slot `r_pool[]` of remote-file state in `kernel/hostfs.c`; each open `/host` fd holds an index into this pool in its `file::major` field, and `fileread`/`filewrite`/`filestat`/`fileclose` dispatch on `FD_REMOTE` into the corresponding `hostfs_*` function. For directories, each slot caches one page of dirents (server-side handle for files, paginated dirent cache for directories) plus the relative path, so that subsequent reads can spool out fixed-size `struct dirent`s without round-tripping for each one.

Path-using syscalls -- `open`, `stat`, `chdir`, `mkdir`, `unlink`, `link`, `mknod`, `chmod`, `exec`, `getcwd` -- detect `/host`-prefixed paths via `hostfs_is_remote_path` and route them to the remote layer. There's also a per-process `cwd_remote` string in `struct proc`: when set (because you `cd /host/...`), every subsequent relative path is spliced onto it in `resolve_remote_relative` before the syscall does anything else, so bare `cat foo.txt` from inside `/host/somedir` reaches `/host/somedir/foo.txt` automatically. `getcwd` reports the remote path directly; `..` and `.` are normalised on `chdir`.

`exec` works directly out of `/host` thanks to a small `exec_src` abstraction in `kernel/syscall.c` that lets `loadseg` and the ELF parser read either from a disk inode (`readi`) or from a hostfs rfd (`hostfs_read`). You can keep your compiled binaries on the host and run them from yw5os without copying them in first.

The five mutating ops (`mkdir`, `unlink`, `link`, `mknod`, `chmod`) detect `/host` paths and return `-1` cleanly rather than falling through to the disk-fs code path while the inode `cwd` is parked at the disk root for safety.

## Caveats / next-step todos

- **Read-only.** The wire protocol has the slots for write ops but the kernel + Python sides are not implemented. Adding them is mostly mechanical.
- **Hard-coded server endpoint** `10.0.2.2:9999`. Fits QEMU SLIRP. For 86Box on a real LAN you'd want to point at the LAN host's address -- easiest fix is a small `sysctl`-style syscall or an env-var read at first connect.
- **No auth.** Anyone who can reach port 9999 reads your export. The `HELLO` op has space for a token if you want to add one before exposing this on a real LAN. Bind to `127.0.0.1` instead of `0.0.0.0` to limit scope to loopback (useful with QEMU's `hostfwd`-style port forwarding).
- **Cached directory pages are a snapshot at fetch time.** If host files appear or disappear mid-`ls`, the listing won't reflect it until you reopen the directory.
- **Connection drop = all live `FD_REMOTE` fds become unusable** until next reconnect. The kernel's reconnect logic handles new opens, but processes already mid-read on a hostfs file get `-1` and have to retry.
- The kernel klogs everything under the `hostfs` tag -- `dmesg hostfs` shows connect / handshake / drop / reconnect events.

## Per-request logging

`hostfs.py` prints a one-line summary per request to stderr by default -- useful when you're debugging path resolution from inside the OS:

```text
hostfs: client connected
hostfs: STAT / -> dir
hostfs: LIST / @0 (max 64) -> 14 entries (more=0, total=14)
hostfs: STAT /demo.vgm -> file (106579 bytes)
hostfs: OPEN /demo.vgm -> handle 1 (rb)
hostfs: READ /demo.vgm @0 +4096 -> 4096
hostfs: READ /demo.vgm @4096 +4096 -> 4096
...
hostfs: CLOSE /demo.vgm (handle 1)
```

Pass `--quiet` / `-q` to suppress per-request lines (the connect / disconnect / startup banner still print).
