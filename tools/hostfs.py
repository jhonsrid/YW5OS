#!/usr/bin/env python3
"""
hostfs.py - Host helper for the /host mount point in yw5os.

Run this on the host machine before booting yw5os:

    $ ./tools/hostfs.py /Users/john/share

It listens on TCP port 9999 (override with --port) and serves a
single export root over the wire protocol described in
kernel/include/hostfs.h. The OS-side code lazily connects to
10.0.2.2:9999 (the QEMU SLIRP host gateway) the first time anything
inside the OS touches /host/...

By default the export is read-only. Pass --rw to allow writes (the
write ops aren't implemented yet, but the capability bit is set).

Only a very small subset of POSIX is exposed: STAT, LIST, OPEN,
READ, CLOSE, plus a HELLO handshake. Path traversal (..) is
rejected. Symlinks are followed (since macOS frequently uses them
in normal directory layouts).

Tested with python3.10+ but only uses the standard library.
"""

import argparse
import os
import socket
import struct
import sys
import threading
import errno

# ---- Wire protocol constants (must match kernel/include/hostfs.h) ----

PROTO_VERSION = 1

OP_HELLO = 1
OP_STAT  = 2
OP_LIST  = 3
OP_OPEN  = 4
OP_READ  = 5
OP_CLOSE = 6

O_READ   = 0x01
O_WRITE  = 0x02
O_CREATE = 0x04
O_TRUNC  = 0x08

CAP_RW = 0x01

T_FILE = 1
T_DIR  = 2

E_NOENT = -2
E_PERM  = -13
E_INVAL = -22
E_IO    = -5
E_NOSYS = -38

MSG_MAX = 8192

# Map status code -> short symbolic name for log output.
STATUS_NAMES = {}

def _init_status_names():
    g = globals()
    for k in ("E_NOENT", "E_PERM", "E_INVAL", "E_IO", "E_NOSYS"):
        STATUS_NAMES[g[k]] = k[2:]   # strip "E_"
_init_status_names()


def _status_str(s):
    if s == 0:
        return "ok"
    return STATUS_NAMES.get(s, "err%d" % s)


# ---- Server ----

class HostFs:
    def __init__(self, root, allow_write, quiet):
        self.root = os.path.realpath(root)
        self.allow_write = allow_write
        self.quiet = quiet
        self.handles = {}        # handle -> (file_object, displayed_path)
        self.next_handle = 1
        self.lock = threading.Lock()

    # Pretty-print a relative path the way the kernel sent it: empty
    # for the root of the export, "foo/bar" for /host/foo/bar. Always
    # rendered with a leading "/" for log output.
    def _disp(self, rel):
        rel = rel.lstrip("/") if rel else ""
        return "/" + rel if rel else "/"

    def _log(self, line):
        if not self.quiet:
            print("hostfs: " + line, file=sys.stderr, flush=True)

    # Path safety: resolve relative to root, refuse anything that
    # escapes via '..' or absolute paths.
    def _resolve(self, rel):
        rel = rel.lstrip("/")
        full = os.path.realpath(os.path.join(self.root, rel))
        if full != self.root and not full.startswith(self.root + os.sep):
            return None
        return full

    def stat(self, path):
        full = self._resolve(path)
        disp = self._disp(path)
        if full is None:
            self._log("STAT %s -> PERM (escape)" % disp)
            return E_PERM, None
        try:
            st = os.stat(full)
        except FileNotFoundError:
            self._log("STAT %s -> NOENT" % disp)
            return E_NOENT, None
        except PermissionError:
            self._log("STAT %s -> PERM" % disp)
            return E_PERM, None
        except OSError:
            self._log("STAT %s -> IO" % disp)
            return E_IO, None
        if os.path.isdir(full):
            t = T_DIR
            self._log("STAT %s -> dir" % disp)
        elif os.path.isfile(full):
            t = T_FILE
            self._log("STAT %s -> file (%d bytes)" % (disp, st.st_size))
        else:
            self._log("STAT %s -> INVAL (special)" % disp)
            return E_INVAL, None
        # type, size, mode (low 9 bits), mtime
        return 0, (t, st.st_size, st.st_mode & 0o777,
                   int(st.st_mtime) & 0xFFFFFFFF)

    def listdir(self, path):
        """Return the full list of entries for a directory. The
        handler then paginates by `offset` and message-size budget,
        because a directory with hundreds of entries doesn't fit in
        one MSG_MAX-bounded reply."""
        full = self._resolve(path)
        disp = self._disp(path)
        if full is None:
            self._log("LIST %s -> PERM (escape)" % disp)
            return E_PERM, None
        if not os.path.isdir(full):
            self._log("LIST %s -> INVAL (not a dir)" % disp)
            return E_INVAL, None
        try:
            entries = sorted(os.listdir(full))
        except PermissionError:
            self._log("LIST %s -> PERM" % disp)
            return E_PERM, None
        except OSError:
            self._log("LIST %s -> IO" % disp)
            return E_IO, None
        result = []
        for name in entries:
            child = os.path.join(full, name)
            try:
                st = os.stat(child)
            except OSError:
                continue
            if os.path.isdir(child):
                t = T_DIR
            elif os.path.isfile(child):
                t = T_FILE
            else:
                continue
            result.append((t, st.st_size, name))
        return 0, result

    def open(self, path, flags):
        full = self._resolve(path)
        disp = self._disp(path)
        if full is None:
            self._log("OPEN %s -> PERM (escape)" % disp)
            return E_PERM, None
        write = bool(flags & O_WRITE)
        if write and not self.allow_write:
            self._log("OPEN %s -> PERM (read-only export)" % disp)
            return E_PERM, None
        mode = "rb"
        if write and (flags & O_CREATE):
            mode = "w+b" if (flags & O_TRUNC) else "r+b"
        elif write:
            mode = "r+b"
        try:
            fp = open(full, mode)
        except FileNotFoundError:
            self._log("OPEN %s -> NOENT" % disp)
            return E_NOENT, None
        except PermissionError:
            self._log("OPEN %s -> PERM" % disp)
            return E_PERM, None
        except OSError:
            self._log("OPEN %s -> IO" % disp)
            return E_IO, None
        with self.lock:
            h = self.next_handle
            self.next_handle += 1
            self.handles[h] = (fp, disp)
        self._log("OPEN %s -> handle %d (%s)" % (disp, h, mode))
        return 0, h

    def read(self, handle, offset, length):
        with self.lock:
            entry = self.handles.get(handle)
        if entry is None:
            self._log("READ handle %d -> INVAL (no such handle)" % handle)
            return E_INVAL, b""
        fp, disp = entry
        try:
            fp.seek(offset)
            data = fp.read(min(length, MSG_MAX - 16))
        except OSError:
            self._log("READ %s @%d +%d -> IO" % (disp, offset, length))
            return E_IO, b""
        self._log("READ %s @%d +%d -> %d" % (disp, offset, length, len(data)))
        return 0, data

    def close(self, handle):
        with self.lock:
            entry = self.handles.pop(handle, None)
        if entry is not None:
            fp, disp = entry
            try:
                fp.close()
            except OSError:
                pass
            self._log("CLOSE %s (handle %d)" % (disp, handle))
        return 0


# ---- Wire helpers ----

def recv_exact(sock, n):
    out = bytearray()
    while len(out) < n:
        chunk = sock.recv(n - len(out))
        if not chunk:
            return None
        out += chunk
    return bytes(out)


def send_reply(sock, tag, status, payload=b""):
    body = struct.pack("<Ii", tag, status) + payload
    sock.sendall(struct.pack("<I", len(body)) + body)


def handle_request(sock, fs, op, tag, args):
    if op == OP_HELLO:
        if len(args) < 4:
            return send_reply(sock, tag, E_INVAL)
        client_ver, = struct.unpack("<I", args[:4])
        caps = CAP_RW if fs.allow_write else 0
        return send_reply(sock, tag, 0,
                          struct.pack("<II", PROTO_VERSION, caps))

    if op == OP_STAT:
        if len(args) < 2:
            return send_reply(sock, tag, E_INVAL)
        plen, = struct.unpack("<H", args[:2])
        path = args[2:2 + plen].decode("utf-8", errors="replace")
        status, info = fs.stat(path)
        if status != 0:
            return send_reply(sock, tag, status)
        t, size, mode, mtime = info
        return send_reply(sock, tag, 0,
                          struct.pack("<BIHI", t, size, mode, mtime))

    if op == OP_LIST:
        if len(args) < 10:
            return send_reply(sock, tag, E_INVAL)
        plen, = struct.unpack("<H", args[:2])
        if len(args) < 2 + plen + 8:
            return send_reply(sock, tag, E_INVAL)
        path = args[2:2 + plen].decode("utf-8", errors="replace")
        offset, max_count = struct.unpack("<II",
                                          args[2 + plen:2 + plen + 8])
        status, entries = fs.listdir(path)
        if status != 0:
            return send_reply(sock, tag, status)

        # Pack as many entries from `offset` onward as fit in this
        # reply: bounded by both `max_count` (the kernel's per-page
        # cache size) and the wire MSG_MAX budget. Each entry is
        # 1 (type) + 4 (size) + 2 (nlen) + nlen bytes; per-entry
        # name is capped at 30 bytes.
        BUDGET = MSG_MAX - 32
        NAME_MAX = 127     # must match DIRSIZ in kernel/include/fs.h
        if max_count <= 0:
            max_count = 1
        out = bytearray(8)        # placeholder for count + has_more
        sent = 0
        i = offset
        total = len(entries)
        while i < total and sent < max_count:
            t, size, name = entries[i]
            nb = name.encode("utf-8")[:NAME_MAX]
            entry = struct.pack("<BIH", t, size, len(nb)) + nb
            if len(out) + len(entry) > BUDGET:
                break
            out += entry
            sent += 1
            i += 1
        has_more = 1 if (offset + sent) < total else 0
        out[0:8] = struct.pack("<II", sent, has_more)

        disp = fs._disp(path)
        fs._log("LIST %s @%d (max %d) -> %d entries (more=%d, total=%d)" %
                (disp, offset, max_count, sent, has_more, total))
        return send_reply(sock, tag, 0, bytes(out))

    if op == OP_OPEN:
        if len(args) < 3:
            return send_reply(sock, tag, E_INVAL)
        flags = args[0]
        plen, = struct.unpack("<H", args[1:3])
        path = args[3:3 + plen].decode("utf-8", errors="replace")
        status, handle = fs.open(path, flags)
        if status != 0:
            return send_reply(sock, tag, status)
        return send_reply(sock, tag, 0, struct.pack("<I", handle))

    if op == OP_READ:
        if len(args) < 12:
            return send_reply(sock, tag, E_INVAL)
        handle, offset, length = struct.unpack("<III", args[:12])
        status, data = fs.read(handle, offset, length)
        if status != 0:
            return send_reply(sock, tag, status)
        return send_reply(sock, tag, 0, data)

    if op == OP_CLOSE:
        if len(args) < 4:
            return send_reply(sock, tag, E_INVAL)
        handle, = struct.unpack("<I", args[:4])
        fs.close(handle)
        return send_reply(sock, tag, 0)

    return send_reply(sock, tag, E_NOSYS)


def serve_one(sock, fs):
    print("hostfs: client connected", file=sys.stderr)
    try:
        while True:
            hdr = recv_exact(sock, 4)
            if hdr is None:
                break
            length, = struct.unpack("<I", hdr)
            if length < 5 or length > MSG_MAX:
                print("hostfs: bad length %d, dropping client" % length,
                      file=sys.stderr)
                break
            body = recv_exact(sock, length)
            if body is None:
                break
            tag, op = struct.unpack("<IB", body[:5])
            args = body[5:]
            handle_request(sock, fs, op, tag, args)
    except (ConnectionResetError, BrokenPipeError):
        pass
    finally:
        print("hostfs: client disconnected", file=sys.stderr)
        sock.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("export", help="directory to export to yw5os")
    ap.add_argument("--port", type=int, default=9999,
                    help="TCP port to listen on (default 9999)")
    ap.add_argument("--bind", default="0.0.0.0",
                    help="address to bind to (default 0.0.0.0)")
    ap.add_argument("--rw", action="store_true",
                    help="allow write ops (not yet implemented in v1)")
    ap.add_argument("--quiet", "-q", action="store_true",
                    help="suppress per-request access logging")
    args = ap.parse_args()

    if not os.path.isdir(args.export):
        print("hostfs: %s is not a directory" % args.export, file=sys.stderr)
        sys.exit(1)

    fs = HostFs(args.export, args.rw, args.quiet)

    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((args.bind, args.port))
    srv.listen(4)

    print("hostfs: listening on tcp://%s:%d, exporting %s (%s)" % (
        args.bind, args.port, fs.root,
        "rw" if args.rw else "ro"), file=sys.stderr)

    try:
        while True:
            client, addr = srv.accept()
            t = threading.Thread(target=serve_one, args=(client, fs),
                                 daemon=True)
            t.start()
    except KeyboardInterrupt:
        print("\nhostfs: shutting down", file=sys.stderr)


if __name__ == "__main__":
    main()
