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
- Shell with command execution, pipes, redirection, command history (Up/Down arrows), background jobs (`&`), and builtins: `cd`, `export`, `env`, `jobs`, `fg`, `bg`, `kill`
- User programs: echo, cat, ls, mkdir, rm, wc, pwd, sleep, beep, play, vgmplay, opltest, gfxtest, bounce, stress, memtest, runtests, **tcc**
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
| **Process** | `fork`, `exec`, `execv`, `wait`, `exit`, `_exit`, `getpid`, `sleep` |
| **Time** | `time`, `clock`, `uptime` |
| **Other** | `abort`, `errno` |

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
make          # Build kernel, user programs, and filesystem image
make run      # Boot under qemu-system-i386 with stdio serial + std VGA + SB16
make test     # Build, boot, and run automated tests
make clean    # Remove all build artifacts (preserves user/_tcc)
```

`make run` boots the kernel under `qemu-system-i386 -machine pc`, with:
- An IDE disk hosting `fs.img`
- A standard VGA card (`-vga std`) — kernel runs in text mode 3, graphics programs (`gfxtest`/`bounce`) switch to Mode 13h on demand
- An SB16 sound card for `beep`/`play`/`vgmplay`, routed to host speakers via CoreAudio
- COM1 muxed to your stdio terminal — the OS prompt comes up there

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

# Shell Commands

Programs live in `/bin/`. The shell automatically searches `/bin/` when a bare command name is used.

| Command | Description |
|---------|-------------|
| `echo [args...]` | Print arguments |
| `cat [files...]` | Concatenate and print files (stdin if none) |
| `ls [-l] [dir]` | List directory contents (`-l` for type and size) |
| `mkdir dir` | Create a directory |
| `rm file` | Remove a file |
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
| `runtests` | Run automated test suite |
| `cd dir` | Change directory (shell builtin) |
| `export NAME=VALUE` | Set environment variable (shell builtin) |
| `env` | Print all environment variables (shell builtin) |

Pipes (`echo hello | cat`), output redirection (`echo test > file`), append (`echo more >> file`), and input redirection (`cat < file`) are supported.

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
| Boot | Multiboot1, custom higher-half linker script |
| Memory | 4 KiB PT, 4 MiB PSE for kernel map, KERNBASE=0xC0000000, PHYSTOP=32 MiB |
| Tasks | TSS-based ring-3 transitions, cdecl swtch.S, IRQ gate cleared IF |
| Interrupts | i8259 PIC remapped to 0x20–0x2F, i8253 PIT @ 1000 Hz, alltraps in vectors.S |
| Console in | i8042 PS/2 (IRQ1) + 16550 UART COM1 (IRQ4) |
| Console out | 16550 UART COM1 (polled) |
| Disk | ATA PIO primary master |
| Audio | Sound Blaster 16 (DSP 4.x) on ISA, 16-bit DMA ch5, IRQ5; OPL3 (YMF262) FM synth via I/O ports 0x388/0x389 (bank 0) and 0x38A/0x38B (bank 1) |
| Video | Standard VGA: text mode 3 (80×25 text at `0xB8000`) for the kernel console, switched to Mode 13h (320×200×8 chain-4 linear at `0xA0000`) on `fbmap` for graphics. Snapshots/restores BIOS text state across the mode switch. Software cursor (hardware blink disabled). |
| FS | xv6-style log + bitmap + inodes + dirs, 4 KiB blocks, 1024 inodes |

```
qemu-system-i386 -machine pc -vga std -serial stdio -no-reboot \
    -drive file=fs.img,format=raw,if=ide,index=0,media=disk \
    -device sb16,audiodev=snd -audiodev coreaudio,id=snd \
    -kernel kernel.elf
```
