# yw5os

yw5os is a simple operating system targeted at the Raspberry Pi Zero QEMU (since it also uses the QEMU RTC) etc.

# Features

- Preemptive multitasking with round-robin scheduler
- Virtual memory (ARMv6 MMU with two-level page tables)
- Unix process model: fork, exec, wait, exit, kill
- ELF32 binary loader (with flat binary fallback)
- Persistent filesystem on SD card (BCM2835 EMMC driver, 128 MB, 4 KB blocks, rwx permissions, survives reboot)
- Pipes and I/O redirection (`|`, `>`, `>>`, `<`)
- USB HID keyboard (DWC2 host controller driver, HID boot protocol, `make run`)
- USB audio output (USB Audio Class 1.0, 48kHz 16-bit stereo via `/dev/audio`)
- Device nodes: `/dev/console` (UART), `/dev/null`, `/dev/zero`, `/dev/audio`
- Real-time clock: build timestamp in `/etc/epoch`, `date` command, `time()`/`localtime()` support
- Interactive console with line editing (IRQ-driven UART input, Ctrl-C/Ctrl-U/Ctrl-D)
- 640x480 framebuffer console (BCM2835 mailbox GPU interface, zap-vga16 font)
- User-space graphics via framebuffer mmap with page flipping for smooth animation
- Signal handling: `signal()`, `kill()`, Ctrl-C sends SIGINT, custom handlers with `sigreturn()`
- Shell with command execution, pipes, redirection, `cd`, `export`, `env`, command history (Up/Down arrows)
- User programs: echo, cat, ls, mkdir, rm, wc, pwd, sleep, beep, play, memtest, gfxtest, runtests
- Automated tests (`make test`)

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

# Prerequisites

## ARM Cross-Compiler (GCC)

macOS (Homebrew):
```bash
brew install arm-none-eabi-gcc
```

Ubuntu/Debian:
```bash
sudo apt-get install gcc-arm-none-eabi binutils-arm-none-eabi
```

Arch Linux:
```bash
sudo pacman -S arm-none-eabi-gcc arm-none-eabi-binutils arm-none-eabi-newlib
```

## QEMU

macOS (Homebrew):
```bash
brew install qemu
```

Ubuntu/Debian:
```bash
sudo apt-get install qemu-system-arm
```

Arch Linux:
```bash
sudo pacman -S qemu-system-arm
```

# Building and Running

```bash
make          # Build kernel, user programs, and filesystem image
make run      # Boot with framebuffer + USB keyboard + USB audio
make test     # Build, boot and run automated tests
make clean    # Remove all build artifacts
```

`make run` opens a graphical window (640x480) with a framebuffer console, USB keyboard, and USB audio output (routed to host speakers via CoreAudio). Type directly into the display. UART serial input continues to work simultaneously in the terminal. The filesystem is stored in `fs.img` which is passed to QEMU as an SD card.

# Framebuffer Graphics

User programs can map the framebuffer into their address space for direct pixel drawing:

```bash
$ gfxtest    # Draws color bars, shapes, and lines on the display
```

The `fbmap()` syscall maps the 640x480x32bpp framebuffer at a user virtual address. `fbinfo()` returns resolution, pitch, and size. See `user/gfxtest.c` for an example.

# Sound

Audio output is provided via a USB Audio Class 1.0 driver. The QEMU `usb-audio` device streams 48 kHz, 16-bit signed stereo PCM from `/dev/audio` to the host speaker.

> **Note:** The Raspberry Pi Zero does not have a 3.5mm headphone jack. Audio output requires a USB audio device — either QEMU's emulated `usb-audio` device (included in `make run`) or a physical USB audio dongle on real hardware.

```bash
$ beep              # 440 Hz tone for 1 second
$ beep 880 500      # 880 Hz for 500ms
$ play /media/test.wav  # Play a WAV file
```

Programs write raw PCM samples (48 kHz, 16-bit signed LE, stereo) to `/dev/audio`:

```c
int fd = open("/dev/audio", O_WRONLY);
short samples[96];  /* 48 stereo frames = 1ms of audio */
/* fill samples... */
write(fd, samples, sizeof(samples));
close(fd);
```

The kernel driver handles USB isochronous scheduling — it sends 192-byte packets (48 stereo frames per 1ms USB frame) from a ring buffer. See `user/beep.c` for tone generation and `user/play.c` for WAV file playback.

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
| `beep [freq] [ms]` | Play a tone through USB audio (default: 440 Hz, 1000 ms) |
| `play file.wav` | Play a 16-bit stereo WAV file (44.1/48kHz) |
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

yw5os includes the infrastructure to cross-compile [TCC](https://repo.or.cz/tinycc.git) mirror for UK: [TCC](https://github.com/TinyCC/tinycc) so it runs natively on yw5os.

## Prerequisites

Clone TCC source:
```bash
git clone https://repo.or.cz/tinycc.git tcc
```
or if in UK:
```bash
git clone https://github.com/TinyCC/tinycc.git tcc
```

## POSIX Sysroot

yw5os provides POSIX-compatible headers in `sysroot/include/` that map standard C library names (`stdio.h`, `stdlib.h`, `string.h`, etc.) to the yw5os user library. These headers allow C programs written against the standard library to compile against our `ulib`.

## Building TCC

```bash
./build-tcc.sh tcc
```

This script:
1. Builds the yw5os user library as `user/libyw5os.a`
2. Cross-compiles TCC's source files for ARM using the sysroot headers
3. Links the result as an ELF binary at `user/_tcc`

To include TCC in the filesystem, add `user/_tcc` to `USER_PROGS` in the Makefile and rebuild.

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
- `/lib/libtcc1.a` — ARM runtime support (soft-float, integer division)
- `/include/` — Standard C headers (stdio.h, stdlib.h, string.h, etc.)
- `/include/sys/` — System headers (stat.h, types.h, mman.h, etc.)

### TCC patches applied

- `tcc.h`: removed `malloc`/`free`/`realloc`/`strdup` trap macros (caused infinite recursion with our libc)
- `arm-link.c`: changed `ELF_START_ADDR` from `0x8000` to `0x80000000` (our user virtual address base)
- `config.h`: configured paths for `/lib` and `/include`

# Project Structure

```
yw5os/
  kernel/           Kernel source and headers
    include/         Kernel headers (types.h, fs.h, proc.h, elf.h, ...)
    kernel.c         Entry point
    boot.S           ARM startup assembly
    vectors.S        Exception vectors, SWI/IRQ handlers
    ...
  user/              User-space programs and library
    ulib.h           User C library header
    ulib.c           User C library
    stdio.c          FILE* buffered I/O layer
    setjmp.S         setjmp/longjmp (ARM assembly)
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

# Architecture

The kernel boots at 0x8000 (loaded by the GPU bootloader), sets up the ARM1176JZF-S MMU with identity-mapped kernel sections, and runs user programs as ELF binaries at their specified virtual addresses. The BCM2835 Mini UART provides serial I/O, and the GPU mailbox interface provides the framebuffer.

```
qemu-system-arm -machine raspi0 -serial null -serial stdio -kernel kernel.elf
```
