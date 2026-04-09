# yw5os

Have you ever wondered what life would have been like if PCs in the 90s ran a very cutdown UNIX-like OS inspired by XV6, but still kept their graphics and sound? Well YW5OS is exactly that, an OS written from scratch (by claude code) that is inspired by XV6, runs on i386 (QEMU or 86Box for instance) in 8MB memory, and supports VGA and Soundblaster 16.

# Features (i386 branch)

- Preemptive multitasking with round-robin scheduler
- Unix process model: fork, exec, wait, exit, kill, sleep/wakeup, signals
- ELF32 binary loader with multi-segment support
- Persistent filesystem on an ATA PIO disk (xv6-style log/inodes/dirs, 128 MB image, 4 KiB blocks, rwx permissions)
- Pipes and I/O redirection (`|`, `>`, `>>`, `<`)
- PS/2 keyboard (i8042 IRQ1) and 16550 UART (COM1, IRQ4) input — interactive over `make run`
- Sound Blaster 16 digital audio (ISA, IRQ5, 16-bit DMA channel 5, auto-init double buffering, 44.1 kHz 16-bit stereo via `/dev/audio`)
- Sound Blaster 16 Yamaha YMF262 (OPL3) driver — `opl3(reg, val)` syscall, plays both OPL2 and OPL3 VGM files via vgmplay
- VGA Mode 13h graphics: kernel runs in text mode 3 by default; user programs map the 320×200×8 (3-3-2 RGB palette) framebuffer via `fbmap()` and switch the card to Mode 13h on demand. Atomic vsync-locked dirty-rect blits via `fbpresent()` for tear-free animation.
- Device nodes: `/dev/console`, `/dev/null`, `/dev/zero`, `/dev/audio`
- Real-time clock: build timestamp in `/etc/epoch`, `date` command, `time()`/`localtime()` support
- Interactive console with line editing (IRQ-driven UART input, Ctrl-C/Ctrl-U/Ctrl-D)
- Signal handling: `signal()`, `kill()`, Ctrl-C sends SIGINT, custom handlers with `sigreturn()`
- TCP/IP stack: NE2000 (ne2k_isa) driver, Ethernet, ARP, IPv4, ICMP echo, UDP, DHCP client, multi-TCB TCP with BSD socket API (`socket`/`bind`/`listen`/`accept`/`connect`)
- Inetd-style **telnetd** service for remote shell access over TCP — system services declared in `init` and launched at boot
- Kernel ring-buffer log (`klog`) tagged by subsystem with wall-clock timestamps; user-space `rlog()` and `dmesg [tag]` viewer
- Process listing via `ps` syscall and command
- ACPI S5 shutdown (`shutdown` command)
- Shell with command execution, pipes, redirection, command history (Up/Down arrows), background jobs (`&`), and builtins: `cd`, `export`, `env`, `jobs`, `fg`, `bg`, `kill`, `exit`/`logout`
- Two boot paths: multiboot1 ELF (`make run`) and a custom MBR/stage-2 bootloader on a single 64 MiB disk image (`make run-disk` / 86Box)
- User programs: echo, cat, ls, cp, mv, mkdir, rm, wc, pwd, sleep, chmod, more, date, clear, ps, dmesg, charset, ping, echod, tcpc, telnetd, beep, play, vgmplay, gfxtest, bounce, stress, memtest, runtests, shutdown, cc, **tcc**
- Self-hosting C compiler (TCC 0.9.27 cross-compiled to i386)
- Automated tests (`make test` or `runtests` from inside the OS — 126 tests)

## User-Space C Library

Basic (very incomplete) libc for writing user programs:

| Category | Functions |
|----------|-----------|
| **I/O** | `printf`, `sprintf`, `snprintf`, `sscanf`, `puts`, `gets` |
| **FILE\* stdio** | `fopen`, `fclose`, `fread`, `fwrite`, `fgets`, `fputs`, `fprintf`, `fseek`, `ftell`, `feof`, `fgetc`, `fputc`, `fdopen`, `fflush` |
| **Memory** | `malloc`, `calloc`, `realloc`, `free`, `sbrk` |
| **String** | `strcpy`, `strncpy`, `strcat`, `strcmp`, `strncmp`, `strlen`, `strchr`, `strrchr`, `strstr`, `strdup`, `strtok`, `memcpy`, `memmove`, `memset`, `memcmp` |
| **ctype** | `isdigit`, `isalpha`, `isalnum`, `isspace`, `isupper`, `islower`, `isprint`, `ispunct`, `isxdigit`, `iscntrl`, `isgraph`, `toupper`, `tolower` |
| **Conversion** | `atoi`, `strtol`, `strtoul`, `abs` |
| **Sort/Search** | `qsort` |
| **Nonlocal jump** | `setjmp`, `longjmp` |
| **Signals** | `signal`, `kill`, `sigreturn` |
| **Environment** | `getenv`, `setenv`, `unsetenv` |
| **Directories** | `opendir`, `readdir`, `closedir`, `mkdir`, `chdir`, `getcwd` |
| **Files** | `open`, `close`, `read`, `write`, `lseek`, `stat`, `fstat`, `access`, `unlink`, `link`, `rename`, `remove`, `dup`, `pipe` |
| **Process** | `fork`, `exec`, `execv`, `wait`, `wait2`, `waitpid`, `waitnh`, `exit`, `_exit`, `getpid`, `sleep`, `usleep`, `setfgpid`, `ps` |
| **Time** | `time`, `clock`, `uptime`, `uptime_us`, `gettime`, `setclock` |
| **Networking** | `socket`, `bind`, `listen`, `accept`, `connect`, `ping` |
| **Logging** | `rlog`, `klog_dump` |
| **Audio/Video** | `fbmap`, `fbinfo`, `fbflip`, `fbvsync`, `fbpresent`, `opl3`, `audioflush` |
| **Other** | `abort`, `errno`, `shutdown` |

# Prerequisites (i386 branch)

## Toolchain

clang + lld + LLVM binutils. macOS clang already targets `i386-elf` out
of the box, so the only extras you need are `lld` and `llvm@21` (for
`llvm-ar`/`llvm-objcopy`):

```bash
brew install lld llvm@21 qemu
```

No cross-gcc required.

## QEMU
Note: No audio! (For testing only, - 86BOX is a much better PC experience). 
```bash
brew install qemu
```

## 86BOX
Much better PC experience than QEMU (and sound works). Install from website: https://86box.net/ 

# Building and Running

```bash
make          # Build kernel, user programs, fs.img, and disk.img
make run      # Multiboot boot: -kernel kernel.elf, fs.img as IDE disk
make run-disk # BIOS boot: disk.img only (boot1+boot2+kernel-disk.elf+fs)
make test     # Build, boot, and run automated tests
make clean    # Remove all build artifacts (preserves user/_tcc)
```

`make run` boots the kernel under `qemu-system-i386 -machine pc`, with:
- An IDE disk hosting `fs.img`
- A standard VGA card (`-vga std`) — kernel runs in text mode 3, graphics programs (`gfxtest`/`bounce`) switch to Mode 13h on demand
- An SB16 sound card for `beep`/`play`/`vgmplay`, routed to host speakers via CoreAudio
- COM1 muxed to your stdio terminal — the OS prompt comes up there
- An NE2000 (`ne2k_isa`) NIC on user-mode SLIRP, with QEMU `hostfwd=tcp::2323-10.0.2.15:23` mapping host port 2323 to guest port 23 for telnetd

`make run-disk` boots from `disk.img`, a single 64 MiB image laid out as:
- sector 0: `boot1.bin` (MBR + 0xAA55 signature)
- sectors 1..63: `boot2.bin` (real-mode prelude + ELF-loading bootmain)
- sectors 64..2047: `kernel-disk.elf` (the kernel built with `FS_LBA_OFFSET=2048`)
- sectors 2048..: `fs.img` (the same filesystem image as `make run`)

This is the path that 86Box uses (`make run-86box` prints the path to point its config at).

PS/2 keyboard input goes to the QEMU window; UART input goes to the controlling terminal. Both feed into the same kernel console queue.

NOTE: You have to provide your own 'demo.wav' and 'demo.vgm' files (or remove file copy from mkfs.c)

# Framebuffer Graphics

The kernel sits in VGA text mode 3 (80×25 colour text at `0xB8000`) by default. User programs that want pixel graphics call `fbmap()` to switch the card to Mode 13h (320×200×8, linear at `0xA0000`) and get the framebuffer mapped into their address space:

```bash
$ gfxtest    # Color bars, rects, circles, lines — static test pattern
$ bounce     # Spinning antialiased red/white checkerboard ball
```

The 256-colour palette is set up at `fbmap` time as a 3-3-2 RGB cube (3 bits R, 3 bits G, 2 bits B), so user code can pack a colour with `((r & 0xE0) | ((g & 0xE0) >> 3) | ((b & 0xC0) >> 6))` and write it directly to the framebuffer. `fbinfo()` returns resolution, pitch, and size.

For tear-free animation, `fbpresent(src, x, y, w, h)` is an atomic syscall that waits for the next CRTC vretrace edge and blits a dirty rectangle from a user back-buffer to the LFB with interrupts off, so the timer can't preempt it mid-blit. See `user/bounce.c` for an example using a 60 fps frame pacer + dirty bbox.

`fbmap` is single-owner — the first process to call it owns the card; `proc_release_fb` drops it back to text mode 3 on exit so the kernel console reappears. Mode 13h has only 64 KiB of VRAM (chain-4 linear), so there's no hardware page flipping; the back-buffer + dirty-rect present model substitutes for it.

# Sound

Audio output is provided via a Sound Blaster 16 ISA driver. The driver streams 44.1 kHz, 16-bit signed stereo PCM from `/dev/audio` to the host speaker via 16-bit ISA DMA channel 5 with auto-init double buffering.

```bash
$ beep              # 440 Hz tone for 1 second
$ beep 880 500      # 880 Hz for 500ms
$ play /media/test.wav  # Play a WAV file
```

Programs write raw PCM samples (44.1 kHz, 16-bit signed LE, stereo) to `/dev/audio`:

```c
int fd = open("/dev/audio", O_WRONLY);
short samples[88];  /* 44 stereo frames ≈ 1ms of audio */
/* fill samples... */
write(fd, samples, sizeof(samples));
close(fd);
```

The kernel driver feeds an 8 KiB DMA double-buffer from a 64 KiB ring buffer; the SB16 raises IRQ5 at each half-buffer boundary and the handler refills the just-played half. See `user/beep.c` for tone generation and `user/play.c` for WAV file playback.

OPL2/OPL3 is also supported via normal ports.

# Networking

The kernel includes a small TCP/IP stack driving an ISA NE2000-compatible NIC (`ne2k_isa` in QEMU, real cards in 86Box). Layered as:

| Layer | Notes |
|---|---|
| Driver | NE2000 at I/O 0x300, IRQ 9 — `ne2000_init` reads the MAC out of the PROM |
| Ethernet | Frame TX/RX, type-based demultiplex |
| ARP | Resolves next-hop MACs, broadcast on cold cache, special-cases 0xFFFFFFFF |
| IPv4 | Single-address host, no fragmentation |
| ICMP | Echo reply (ping responder); `kping` syscall for outgoing pings with single in-flight slot |
| UDP | Minimal, used by DHCP |
| DHCP | Synchronous client at boot, 3-second timeout, falls back to static `10.0.2.15/24` if no lease |
| TCP | Multi-TCB pool, BSD-style `accept` returns a new fd, single retransmit slot per TCB driven by the timer IRQ, RFC 6298 RTO defaults |

The address obtained at boot (along with mask, gateway, DNS, and lease) is logged via `klog` under the `net` tag — see `dmesg net`. Use `ping`, `echod`, `tcpc`, and `telnetd` from the shell.

```bash
$ ping 10.0.2.2
PING 10.0.2.2  32 bytes payload
seq=1  time=0.412 ms
seq=2  time=0.298 ms
...
```

# Remote Shell over Telnet

`init` runs a hardcoded list of system services after kernel init has completed but before launching the interactive shell. The default list is just `/bin/telnetd`, which opens a TCP listener on port 23 and forks a shell session per connection (`socket → bind → listen → accept → fork → dup2(c, 0/1/2) → exec /bin/sh`). With the QEMU `hostfwd` from the Makefile:

```bash
$ nc localhost 2323
$ ps
  PID  PPID STATE   SIZE  CMD
    1     0 sleep   8192  init
    2     1 sleep   12288 sh
    3     1 sleep   8192  telnetd
    4     3 run     12288 sh
$ exit
```

Exit a session via the `exit`/`logout` builtin, Ctrl-D on an empty line, or by closing the client. The shell auto-detects whether stdin is a terminal (`fstat → T_DEVICE`) or a socket and switches between raw-keystroke + history input and a plain line-buffered read loop accordingly. `more` does the same and reads `$LINES`/`$COLUMNS` from the environment for screen sizing over telnet.

Console-only syscalls (`fbmap`, `readraw`, `readraw_nb`, `setfgpid`) are gated on the calling process owning at least one fd to the local console — telnet sessions can't grab the framebuffer or steal keystrokes from whoever is at the keyboard. `bounce` and `gfxtest` therefore exit cleanly with `fbmap failed` over telnet, while `play`/`vgmplay`/`more`/`ps`/etc. work normally.

# Logging (klog / dmesg / rlog)

Kernel subsystems log via `klog(tag, fmt, ...)` instead of `printf` so that diagnostic output doesn't paint over interactive shells. Entries land in a 128-slot ring buffer with a wall-clock timestamp, sequence number, subsystem tag, and message body. Tags currently in use: `net`, `tcp`, `ne2000`, `sb16`, `ide`, `fs`, `kinit`, `fsinit`.

User programs can push their own entries via `void rlog(const char *tag, const char *message)`.

```bash
$ dmesg
260105203012 [kinit] 4096 free pages (16 MB), phys_top=0x2000000
260105203012 [ide]   primary master ready (status=0xff, fs_lba_offset=2048)
260105203012 [fsinit] 128 MiB (32768 blocks @ 4096 B), nblocks=32717 ninodes=1024 nlog=30
260105203013 [ne2000] base=0x300 irq=9 mac=52:54:00:12:34:56
260105203013 [net]   ip=10.0.2.15 mask=255.255.255.0 gw=10.0.2.2
260105203013 [net]   dns=10.0.2.3 lease=86400s
$ dmesg tcp
260105203045 [tcp]   listening on port 23
260105203102 [tcp]   SYN from 10.0.2.2:54812 (parent listener port 23)
260105203102 [tcp]   ESTABLISHED
```

Timestamps are formatted `YYMMDDHHMMSS`. Entries logged before DHCP sets the clock will show whatever `gettime()` returned at the time (often a 1970 date). The buffer holds the most recent 128 entries; older ones are overwritten in place.

# HostFS — Mount a Host Directory at /host

`hostfs` is a small custom request/response protocol that lets yw5os see files on the host machine as a virtual mount point at `/host`. The host runs a tiny Python helper that listens on TCP and serves a single export root; the kernel speaks the protocol from `kernel/hostfs.c` and routes any path beginning with `/host` (or any relative path while you're `cd`'d inside the tree) to the remote backend instead of the disk filesystem. There's no NFS / SMB / 9P involved — this is a hand-rolled minimal protocol designed to be small enough to debug from `tcpdump` and small enough to read end-to-end in one sitting.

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

Read-only is the default. The `--rw` flag on `hostfs.py` enables write capability, but the kernel-side `WRITE`/`CREATE`/`UNLINK`/`MKDIR`/`RENAME` ops are stubbed for v1 — they're a small additional change once you actually need them.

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
| `LIST` (3)  | `u16 path_len`, path, `u32 offset`, `u32 max_count` | `u32 count`, `u32 has_more`, count × {`u8 type`, `u32 size`, `u16 nlen`, name} |
| `OPEN` (4)  | `u8 flags`, `u16 path_len`, path | `u32 handle` |
| `READ` (5)  | `u32 handle`, `u32 offset`, `u32 len` | bytes (length implicit in msg `len`) |
| `CLOSE` (6) | `u32 handle` | (empty) |

Constants and exact field layouts live in `kernel/include/hostfs.h`; the Python implementation in `tools/hostfs.py` is the matching reference. `MSG_MAX` is 8 KiB.

`LIST` is paginated: the kernel tells the server how big its in-RAM directory cache is via `max_count`, the server returns up to that many entries (or as many as fit in the wire budget — whichever is smaller), and sets `has_more` so the kernel knows whether to fetch the next page. A 1000-entry directory walks across ~16 page fetches, totally transparent to the calling user program.

The protocol is strictly synchronous — at most one in-flight request per connection, request/reply pairs serialised by a kernel sleeplock. On any TCP transport error (process killed mid-read, server restarted, etc.) the kernel drops and re-creates the connection on the next `/host` access; server-side application errors (file not found, etc.) leave the connection healthy.

## Inside yw5os

A new file type `FD_REMOTE` sits alongside `FD_INODE`/`FD_DEVICE`/`FD_PIPE`/`FD_SOCKET` in `kernel/file.c`. The kernel keeps a 16-slot `r_pool[]` of remote-file state in `kernel/hostfs.c`; each open `/host` fd holds an index into this pool in its `file::major` field, and `fileread`/`filewrite`/`filestat`/`fileclose` dispatch on `FD_REMOTE` into the corresponding `hostfs_*` function. For directories, each slot caches one page of dirents (server-side handle for files, paginated dirent cache for directories) plus the relative path, so that subsequent reads can spool out fixed-size `struct dirent`s without round-tripping for each one.

Path-using syscalls — `open`, `stat`, `chdir`, `mkdir`, `unlink`, `link`, `mknod`, `chmod`, `exec`, `getcwd` — detect `/host`-prefixed paths via `hostfs_is_remote_path` and route them to the remote layer. There's also a per-process `cwd_remote` string in `struct proc`: when set (because you `cd /host/...`), every subsequent relative path is spliced onto it in `resolve_remote_relative` before the syscall does anything else, so bare `cat foo.txt` from inside `/host/somedir` reaches `/host/somedir/foo.txt` automatically. `getcwd` reports the remote path directly; `..` and `.` are normalised on `chdir`.

`exec` works directly out of `/host` thanks to a small `exec_src` abstraction in `kernel/syscall.c` that lets `loadseg` and the ELF parser read either from a disk inode (`readi`) or from a hostfs rfd (`hostfs_read`). You can keep your compiled binaries on the host and run them from yw5os without copying them in first.

The five mutating ops (`mkdir`, `unlink`, `link`, `mknod`, `chmod`) detect `/host` paths and return `-1` cleanly rather than falling through to the disk-fs code path while the inode `cwd` is parked at the disk root for safety.

## Caveats / next-step todos

- **Read-only.** The wire protocol has the slots for write ops but the kernel + Python sides are not implemented. Adding them is mostly mechanical.
- **Hard-coded server endpoint** `10.0.2.2:9999`. Fits QEMU SLIRP. For 86Box on a real LAN you'd want to point at the LAN host's address — easiest fix is a small `sysctl`-style syscall or an env-var read at first connect.
- **No auth.** Anyone who can reach port 9999 reads your export. The `HELLO` op has space for a token if you want to add one before exposing this on a real LAN. Bind to `127.0.0.1` instead of `0.0.0.0` to limit scope to loopback (useful with QEMU's `hostfwd`-style port forwarding).
- **Cached directory pages are a snapshot at fetch time.** If host files appear or disappear mid-`ls`, the listing won't reflect it until you reopen the directory.
- **Connection drop = all live `FD_REMOTE` fds become unusable** until next reconnect. The kernel's reconnect logic handles new opens, but processes already mid-read on a hostfs file get `-1` and have to retry.
- The kernel klogs everything under the `hostfs` tag — `dmesg hostfs` shows connect / handshake / drop / reconnect events.

## Per-request logging

`hostfs.py` prints a one-line summary per request to stderr by default — useful when you're debugging path resolution from inside the OS:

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

# Shell Commands

Programs live in `/bin/`. The shell automatically searches `/bin/` when a bare command name is used.

| Command | Description |
|---------|-------------|
| `echo [args...]` | Print arguments |
| `cat [files...]` | Concatenate and print files (stdin if none) |
| `ls [-l] [dir]` | List directory contents (`-l` for type and size) |
| `mkdir dir` | Create a directory |
| `rm file` | Remove a file |
| `cp src dst` | Copy file (`cp f1 f2 ... dir` for many) |
| `mv src dst` | Move/rename file (link+unlink within one fs) |
| `cc src.c -o out` | Convenience wrapper for `tcc` with the on-disk sysroot flags pre-applied |
| `wc [files...]` | Count lines, words, bytes |
| `more [file]` | Page through file (Space=next page, Enter=next line, q=quit) |
| `date` | Show current date and time |
| `date -s EPOCH` | Set clock from Unix timestamp |
| `pwd` | Print working directory |
| `sleep N` | Sleep for N seconds |
| `beep [freq] [ms]` | Play a tone through SB16 (default: 440 Hz, 1000 ms) |
| `play file.wav` | Play a 16-bit stereo WAV file (any rate, resampled to 44.1 kHz) |
| `memtest` | Test sbrk/malloc/free |
| `gfxtest` | Draw graphics to framebuffer |
| `chmod MODE file` | Change file permissions (octal, e.g. 755, 644) |
| `clear` | Clear the screen |
| `ps` | List processes (pid, ppid, state, size, name) |
| `dmesg [tag]` | Print the kernel ring-buffer log; filter by subsystem tag |
| `ping HOST [count]` | ICMP echo request, prints round-trip times |
| `echod [port]` | Tiny TCP echo server (default port 23) |
| `tcpc HOST PORT` | Connect to a TCP service and shovel bytes |
| `telnetd` | Inetd-style remote shell over TCP (port 23) — auto-started by init |
| `shutdown` | ACPI S5 power-off |
| `runtests` | Run automated test suite |
| `cd dir` | Change directory (shell builtin) |
| `export NAME=VALUE` | Set environment variable (shell builtin) |
| `env` | Print all environment variables (shell builtin) |
| `jobs` / `fg [%N]` / `bg` | Background-job control (shell builtins) |
| `kill [-SIG] PID|%JOB` | Send a signal (shell builtin) |
| `exit [N]` / `logout [N]` | Exit the shell (shell builtin) |

Pipes (`echo hello | cat`), output redirection (`echo test > file`), append (`echo more >> file`), and input redirection (`cat < file`) are supported.

Filenames or arguments containing spaces or other shell metacharacters can be passed using POSIX-style quoting:

```sh
$ cat '/host/My Documents/notes.txt'           # single quotes — fully literal
$ cat "/host/some path/file with spaces.txt"   # double quotes — \<char> escapes work inside
$ cat /host/some\ path/file\ with\ spaces.txt  # backslash escapes one char at a time
$ rm 'foo & bar.txt'                            # & inside quotes is not background
$ echo data > 'output with spaces.txt'          # works for redirection targets too
```

Quoting protects spaces, tabs, `&`, `|`, `>`, and `<` from the tokeniser. Single quotes have no escapes inside; double quotes accept `\<char>` to embed a literal quote or backslash.

**Tab completion** of filenames is wired into the interactive `readline` (local console; not over telnet, where the line discipline lives in the remote terminal). Hit TAB on the trailing word and the shell looks at the directory the prefix names (or the cwd if there's no `/`):

```sh
$ cat /etc/ep<TAB>
$ cat /etc/epoch                     # unique → tail filled in, file gets a trailing space
$ cd /b<TAB>
beep   bin   bounce                  # multiple → list and redraw, longest common prefix added
$ cd /b
```

Directories complete with a trailing `/` (no closing-quote / no trailing space) so you can keep tabbing deeper. Files complete with a trailing space (and the closing quote, if you opened one).

The completion logic understands all three quoting styles for both reading the typed prefix AND writing the inserted suffix:

```sh
$ cat my\ doc<TAB>                   # decodes to "my doc", inserts ument.txt with spaces backslash-escaped
$ cat 'My Doc<TAB>                   # single-quoted, inserts uments' (closes the quote on file, leaves it open on dir)
$ cat "My Doc<TAB>                   # double-quoted, escapes any new " or \ or $ in the inserted suffix
```

Tab completion goes through the same `opendir`/`readdir` syscalls as everything else, so it works transparently inside `/host` as well.

Shell scripts (`.sh` files) are supported: `sh script.sh` or just `script.sh` if the file has a `.sh` extension or `#!/bin/sh` shebang. `$?` expands to the exit status of the last command.

# Cross-Compiling TCC (Tiny C Compiler)

yw5os includes the infrastructure to cross-compile [TCC](https://github.com/TinyCC/tinycc) so it runs natively on yw5os/i386.

## Prerequisites

Clone TCC source and check out a known-good tag:
```bash
git clone https://github.com/TinyCC/tinycc.git tcc
git -C tcc checkout release_0_9_27
```

## POSIX Sysroot

yw5os provides POSIX-compatible headers in `sysroot/include/` that map standard C library names (`stdio.h`, `stdlib.h`, `string.h`, etc.) to the yw5os user library. These headers allow C programs written against the standard library to compile against our `ulib`.

## Building TCC

```bash
./build-tcc.sh tcc
```

This script:
1. Patches TCC's source for yw5os (config.h, semlock disable, ELF start address, dlopen stubs, tccrun/tcctools removal)
2. Cross-compiles TCC with clang `--target=i386-elf -m32` against `sysroot/include/`
3. Builds 64-bit soft-division helpers (`__udivdi3` etc.) since compiler-rt isn't available for i386-elf
4. Builds the on-target runtime (`crt1.o`, `libc.a`, `libtcc1.a`, `crti.o`, `crtn.o`) from the i386 user library
5. Links the result as an ELF binary at `user/_tcc`

`user/_tcc` is already in `USER_PROGS`, so once it exists `make` picks it up automatically.

```
$ echo int write(int,const void*,int); > hello.c
$ echo int main(){ >> hello.c
$ echo write(1,"Hello from TCC!\n",17); >> hello.c
$ echo return 0;} >> hello.c
$ tcc hello.c -o hello -B/lib -lc -nostdinc -static
$ hello
Hello from TCC!
```

A ready-to-run test is included:
```
$ sh /tests/build_hello.sh
Building helloworld.c...
Running hello:
Hello, World!
Done.
```

The filesystem contains everything TCC needs at boot:
- `/bin/tcc` — TCC compiler (233 KB)
- `/lib/crt1.o` — C runtime startup (`_start` → `main` → `exit`)
- `/lib/crti.o`, `/lib/crtn.o` — init/fini stubs
- `/lib/libc.a` — yw5os C library (printf, malloc, file I/O, syscalls)
- `/lib/libtcc1.a` — TCC runtime support library
- `/include/` — Standard C headers (stdio.h, stdlib.h, string.h, etc.)
- `/include/sys/` — System headers (stat.h, types.h, mman.h, etc.)

### TCC patches applied (i386)

- `tcc.h`: removed `malloc`/`free`/`realloc`/`strdup` trap macros (caused infinite recursion with our libc)
- `i386-link.c`: changed `ELF_START_ADDR` from `0x08048000` to `0x00400000` (our user virtual address base)
- `config.h`: target i386, paths for `/lib` and `/include`, `CONFIG_TCC_SEMLOCK=0` (no pthread/sem)
- `tccstubs.c` (new): replaces `tccrun.c` and `tcctools.c` (we don't need `-run` or `-ar` modes), and provides stubs for `dlopen`/`dlsym`/`dlerror`/`dlclose`/`gen_makedeps`/`tcc_set_num_callers`

# Project Structure

```
yw5os/
  kernel/           Kernel source and headers
    include/         Kernel headers (types.h, fs.h, proc.h, elf.h, ...)
    kernel.c         Entry point
    boot.S           i386 startup assembly (multiboot1 entry)
    vectors.S        IDT vector stubs (CPU exceptions, IRQs, syscall)
    ...
  user/              User-space programs and library
    ulib.h           User C library header
    ulib.c           User C library
    stdio.c          FILE* buffered I/O layer
    setjmp.S         setjmp/longjmp (i386 assembly)
    usys.S           Syscall stubs
    sh.c             Shell
    init.c           Init process
    ...
  tests/             Test source files and scripts (embedded in /tests on disk)
  sysroot/           POSIX-compatible headers for cross-compilation
    include/         Standard C headers (stdio.h, stdlib.h, ...)
  mkfs.c             Host tool to build filesystem image
  build-tcc.sh       Script to cross-compile TCC for yw5os
  runtests.sh        Automated test runner
  Makefile
```

# Architecture (i386)

The kernel is loaded by QEMU's Multiboot1 loader at physical 0x00100000, then immediately enables paging with a small bootstrap PD (4 MiB PSE pages — identity + high half), jumps to 0xC0100000 in the higher half, and rebuilds a real `kpgdir` covering the first 32 MiB of RAM. User processes run as ring-3 ELF binaries at virtual base `0x00400000`.

| Subsystem | Implementation |
|---|---|
| Boot | Multiboot1 (`make run`) or custom MBR + stage-2 disk bootloader (`make run-disk`/86Box) — both land at the same higher-half kernel |
| Memory | 4 KiB PT, 4 MiB PSE for kernel map, KERNBASE=0xC0000000, PHYSTOP=32 MiB |
| Tasks | TSS-based ring-3 transitions, cdecl swtch.S, IRQ gate cleared IF |
| Interrupts | i8259 PIC remapped to 0x20–0x2F, i8253 PIT @ 1000 Hz, alltraps in vectors.S |
| Console in | i8042 PS/2 (IRQ1) + 16550 UART COM1 (IRQ4) |
| Console out | 16550 UART COM1 (polled) |
| Disk | ATA PIO primary master |
| Network | NE2000 ISA at 0x300/IRQ9, multi-TCB TCP, ICMP echo, DHCP client at boot |
| HostFS | Synthetic /host mount served by `tools/hostfs.py` over a custom TCP protocol; paginated dirent fetch, exec-in-place via `exec_src` abstraction |
| Audio | Sound Blaster 16 (DSP 4.x) on ISA, 16-bit DMA ch5, IRQ5; OPL3 (YMF262) FM synth via I/O ports 0x388/0x389 (bank 0) and 0x38A/0x38B (bank 1) |
| Video | Standard VGA: text mode 3 (80×25 text at `0xB8000`) for the kernel console, switched to Mode 13h (320×200×8 chain-4 linear at `0xA0000`) on `fbmap` for graphics. Snapshots/restores BIOS text state across the mode switch. Software cursor (hardware blink disabled). |
| FS | xv6-style log + bitmap + inodes + dirs, 4 KiB blocks, 1024 inodes |
| Logging | 128-entry kernel ring buffer (`klog.c`), tagged by subsystem, exposed via `SYS_klog_dump` (`dmesg`) and `SYS_rlog` |

```
qemu-system-i386 -machine pc -vga std -serial stdio -no-reboot \
    -drive file=fs.img,format=raw,if=ide,index=0,media=disk \
    -device sb16,audiodev=snd -audiodev coreaudio,id=snd \
    -netdev user,id=net0,hostfwd=tcp::2323-10.0.2.15:23 \
    -device ne2k_isa,iobase=0x300,irq=9,netdev=net0 \
    -kernel kernel.elf
```
