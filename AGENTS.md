# yw5os Agent Guide

This document describes what an agent needs to know to work effectively in the yw5os repository.

## Project Overview

**yw5os** is a UNIX-like operating system for i486-class PCs, written in C89 with assembly where needed. It's inspired by xv6 but runs on real hardware (or emulators) from the early 1990s.

### Key Characteristics

- **Minimum CPU**: Intel 80486DX (required due to clang emits `bswap` instruction despite `-march=i386`)
- **Target architecture**: i386 ELF (32-bit x86)
- **Kernel memory layout**: Higher-half kernel at `0xC0000000`, user space at lower addresses
- **Physical RAM ceiling**: 32 MB (`0x02000000`)
- **Filesystem**: xv6-style with log, bitmap, inodes, directories (4 KiB blocks)
- **Boot**: Supports both Multiboot1 (QEMU) and custom MBR + stage-2 bootloader

### Build System

**Toolchain**: Apple clang + LLVM lld + LLVM binutils
```bash
brew install lld llvm@21 qemu  # macOS prerequisites
```

**Makefile targets**:
- `make` or `make all`: Build kernel, user programs, filesystem image, and disk images
- `make clean`: Remove all build artifacts
- `make run`: Boot kernel in QEMU with IDE disk, SB16 sound, NE2000 network
- `make run-floppy`: Boot floppy image in QEMU
- `make debug`: Boot kernel with gdb stub on port 1234
- `make disk.img` or `make floppy.img`: Build bootable disk images

**Architecture files**:
- Kernel: `kernel/` (C source and headers)
- Bootloader: `boot/` (boot1.S, boot2.S, bootmain.c)
- User programs: `bin/` (source and compiled binaries)
- Filesystem tools: `mkfs.c`, `lz4pack.c`

## Essential Commands

### Build & Run
```bash
make clean        # Clean build artifacts
make              # Full rebuild
make run          # Boot in QEMU (no audio; use 86Box for sound)
make run-86box    # Boot in 86Box (full PC experience with audio)
```

### Filesystem Image
```bash
make fs.img       # Build filesystem image (128 MB, 10192 blocks)
make fs-floppy.img  # Build floppy filesystem (312 blocks, LZ4 compressed)
```

### Tests
```bash
make run          # Then in guest: /bin/runtests
./tests/test_dev.sh    # Run dev test on host
```

### Install 86Box (recommended for audio)
Download from https://86box.net/
Use provided `86BOX/86box.cfg` with disk image at `PWD/disk.img`

## Code Organization

```
yw5os/
├── kernel/              # Kernel source and headers
│   ├── include/         # Kernel headers (types.h, fs.h, proc.h, elf.h, etc.)
│   ├── kernel.c         # Kernel entry point (kernel_main)
│   ├── boot.S           # i386 startup assembly (multiboot1 entry)
│   ├── vectors.S        # IDT vector stubs (CPU exceptions, IRQs, syscall)
│   ├── swtch.S          # Context switch assembly
│   ├── initcode_embed.S # Embedded initcode (user bootstrap)
│   ├── gdt.c/idt.c      # Descriptor tables
│   ├── pic.c/timer.c    # Interrupt controllers
│   ├── trap.c           # Trap handling
│   ├── vm.c/kalloc.c    # Virtual memory and page allocator
│   ├── proc.c           # Process management (fork, exec, wait, scheduler)
│   ├── syscall.c        # Syscall dispatcher
│   ├── console.c/kbd.c  # Console input/output
│   ├── vga_text.c/vga_mode13.c  # Video drivers (text mode 3 / Mode 13h)
│   ├── spinlock.c       # Synchronization
│   ├── buf.c/log.c/fs.c # Filesystem layer
│   ├── ide.c            # ATA PIO driver
│   ├── file.c/pipe.c    # File operations
│   ├── sb16.c/opl3.c    # Sound Blaster drivers
│   ├── ne2000.c         # NE2000 Ethernet driver
│   ├── eth.c/arp.c      # Link layer
│   ├── ip.c/icmp.c      # Network layer
│   ├── tcp.c/udp.c/dhcp.c/dns.c  # Transport layer
│   ├── hostfs.c         # Host filesystem mount
│   ├── shlib.c          # Shared library loader
│   └── kernel.ld        # Kernel linker script
├── bin/                 # User-space programs and libraries
│   ├── entry.S          # Program entry point (_start)
│   ├── usys.S           # Syscall stubs
│   ├── ulib.c/ulib.h    # User C library
│   ├── stdio.c          # Buffered I/O (FILE*)
│   ├── setjmp.S         # setjmp/longjmp
│   ├── sh.c             # Shell
│   ├── init.c           # Init process
│   ├── libc.so          # Shared library (compile with -shared)
│   └── user.ld          # User program linker script
├── boot/                # Bootloader (stage 1 + stage 2)
│   ├── boot1.S          # MBR (sector 0, loads stage 2)
│   ├── boot2.S          # Stage 2 (real-mode prelude, loads kernel ELF)
│   ├── bootmain.c       # Kernel ELF loader
│   └── *.ld             # Linker scripts
├── tools/               # Cross-compilation and porting tools
│   ├── lua/             # Lua 5.5.0 port (runtime interpreter)
│   ├── hostfs.py        # Host filesystem server
│   └── tcptest.py       # Network test server
├── scripts/             # Lua scripts on filesystem
│   ├── helloworld.lua
│   ├── demo.lua         # Starfield + OPL3 music
│   └── gorillas.lua     # Gorillas.bas port
├── etc/                 # Configuration
│   ├── autoexec.txt     # Boot services (telnetd, etc.)
│   └── 1st.md           # First-stage documentation
├── tests/               # Test scripts and sources
└── docs/                # Detailed documentation

```

## Code Conventions

### C Language Standard
- **Kernel/user code**: C89 (with `-ffreestanding -nostdlib`)
- **Lua**: C89 with 32-bit integers, double floats (80387 FPU)
- **Tools**: Standard C (for host build)

### Naming Conventions
- Kernel globals: `g_` prefix (e.g., `g_bootinfo`)
- Static functions: No special prefix
- External functions: `funcname` (lowercase, underscore-separated)
- Constants: `PREFIX_NAME` (uppercase, prefix by subsystem)

### Code Style
- 2-space indentation
- No tabs
- K&R brace style:
```c
if (x) {
    do_something();
} else {
    do_other();
}
```

### Memory Model
- **KERNBASE** = `0xC0000000` (kernel higher half)
- **USER_BASE** = `0x00400000` (user process base)
- **PHYSTOP** = `0x02000000` (32 MB physical RAM ceiling)
- Page size: 4 KiB (no PSE - Pentium-only feature)

### Calling Conventions
- **Kernel**: i386 cdecl with stack-based parameter passing
- **User programs**: Same, linked against shared libc.so

## Filesystem Layout (on disk)

```
disk.img layout (512-byte sectors):
  Sector 0:      boot1.bin (MBR + signature)
  Sectors 1-63:  boot2.bin (stage 2 bootloader)
  Sectors 64-2047: kernel.elf (raw ELF, ~2 MB)
  Sectors 2048+: fs.img (filesystem, FS_LBA_OFFSET=2048)

floppy.img layout:
  Same structure but with compressed fs (LZ4)
```

Filesystem on guest:
```
/bin/       Executables
/lib/lua/5.5/  Lua standard library (read-only)
/scripts/   Lua scripts (writable at runtime)
/dev/       Device files
/etc/       Configuration (autoexec.txt, epoch)
/host/      Host filesystem mount (via hostfs.py)
```

## Hardware Support

### Graphics
- **Console**: VGA text mode 3 (80x25, 0xB8000)
- **Graphics**: User programs can switch to Mode 13h (320x200x8) via `fbmap()`
- Palette: 3-3-2 RGB (rRRRrGGG bbBBBB)
- Tear-free animation: `fbpresent()` with vsync

### Sound
- **Digital audio**: SB16 (44.1 kHz, 16-bit stereo) via `/dev/audio`
- **FM synthesis**: OPL3 (YMF262) via `opl3(reg, val)` syscall

### Networking
- **Driver**: NE2000 ISA at I/O 0x300, IRQ 9
- **Stack**: ARP, IPv4, ICMP echo, DHCP client, multi-TCB TCP
- **Services**: telnetd (port 23), HTTP client library

### Storage
- **Interface**: ATA PIO primary master
- **LBA28 addressing** supported

### Input
- **Keyboard**: PS/2 (i8042, IRQ 1)

## Build Flags & Constraints

### Kernel/User CFLAGS
```makefile
--target=i386-elf -m32 -march=i386
-mno-sse -mno-mmx -mno-sse2 -mno-80387
-ffreestanding -nostdlib -nostdlibinc
-fno-pic -fno-pie -fno-stack-protector
-Wall -Wextra -Wno-unused-parameter -O2 -g
```

**Important**: `-march=i386` but compiler still emits `bswap` (486-only) due to LLVM #58470, so **i486 minimum** is required.

## User C Library (ulib.h)

Core functions available to user programs:

| Category | Functions |
|----------|-----------|
| I/O | `printf`, `sprintf`, `snprintf`, `puts`, `gets` |
| FILE* | `fopen`, `fclose`, `fread`, `fwrite`, `fgets`, `fputs`, `fprintf` |
| Memory | `malloc`, `calloc`, `realloc`, `free`, `sbrk` |
| String | `strcpy`, `strcmp`, `strlen`, `memcpy`, `memset`, etc. |
| Syscalls | All kernel syscalls (fork, exec, wait, exit, open, close, etc.) |
| TCP/IP | `socket`, `bind`, `listen`, `accept`, `connect` |
| Signals | `signal`, `kill`, `sigreturn` |
| Time | `time`, `clock`, `uptime`, `gettime`, `setclock` |
| Graphics | `fbmap`, `fbinfo`, `fbflip`, `fbvsync`, `fbpresent` |
| Audio | `audioflush`, `opl3` |

## Testing

### Test Scripts
- `tests/test_dev.sh`: Device driver tests
- `tests/test_perms.sh`: File permission tests
- `tests/test_exitcode.sh`: Exit code handling

### Interactive Tests (in guest)
```bash
/bin/runtests      # Run automated test suite
/bin/beep          # Test audio (440 Hz, 1s)
/bin/gfxtest       # Test Mode 13h graphics
/bin/bounce        # Full-screen animation test
/bin/nc -l 1234    # Test TCP (if tcptest.py running on host)
```

### Kernel Log
```bash
/bin/dmesg         # Print kernel log (128-entry ring buffer)
/bin/dmesg tcp     # Filter by tag
```

## Lua on yw5os

Lua 5.5.0 is compiled into `_lua` binary (~238 KB):

```bash
/bin/lua /scripts/helloworld.lua  # Run script
/bin/lua                          # Interactive REPL (Ctrl-C to exit)
```

**Key modules**:
- `string`, `table`, `math`, `io`, `coroutine`, `utf8` (complete)
- `debug` (complete but interferes with Ctrl-C handling)
- `package.loadlib` is NO-OP (no dynamic loading)

**yw5os-specific modules**:
- `yw5os.vga` - Mode 13h graphics
- `yw5os.opl3` - FM synthesizer
- `yw5os.audio` - SB16 PCM

**Performance**: ~5000-10000 float ops/ms on 486DX2/66 (native FPU)

## Graphics Programming

Mode 13h (320×200×8) via `fbmap()`:
```c
void *fb = fbmap();  // Maps to 0xA0000 in user space
// Write pixels directly to framebuffer
fbpresent(src, x, y, w, h);  // Atomic vsync + blit
```

Palette: Pack RGB as `((r & 0xE0) | ((g & 0xE0) >> 3) | ((b & 0xC0) >> 6))`

## Sound Programming

### Digital Audio (SB16)
```c
int fd = open("/dev/audio", O_WRONLY);
short samples[88];  // 44 stereo frames ≈ 1ms
write(fd, samples, sizeof(samples));
close(fd);
```

### FM Synthesis (OPL3)
```c
opl3(reg, val);      // Raw register write
// Use yw5os.opl3 module in Lua for higher-level API
```

## Networking

### TCP/IP Stack
- DHCP client runs at boot (sets IP to 10.0.2.15)
- Multiple TCP connection slots (NTCB)
- HTTP client library with redirect following

### Test Servers
```bash
# On host:
python tools/tcptest.py        # TCP echo + HTTP server

# In guest:
/bin/tcptest                 # Run network tests
/bin/yget http://10.0.2.2:8080/file.txt
```

### Telnet
```bash
# On host:
telnet localhost 2323        # Connect to guest telnetd (QEMU hostfwd)
```

## Host Filesystem Mount

```bash
# On host:
python tools/hostfs.py         # Serve current directory as /host

# In guest:
cd /host                       # Access host filesystem
```

## Common Gotchas

1. **No virtual memory**: All processes share physical RAM
2. **FPU context switching**: Kernel saves/restores 80387 state on context switch
3. **Audio blocking**: `dev:write` can block indefinitely if SB16 has no host sink
4. **Console vs telnet input**: Not orthogonal - `readraw()` for console, `read(0)` for telnet
5. **MBR CHS fallback**: Requires compile-time geometry constants (`DISK_SPT`, `DISK_HEAD`)
6. **Lua floats**: 32-bit integers, 64-bit doubles (80387 native)
7. **Static linking**: No dynamic loading (`loadlib` is no-op)

## Debugging

### QEMU GDB
```bash
make debug                    # Start with gdb stub on port 1234
gdb kernel.elf                # Load symbols
(gdb) target remote :1234     # Connect to QEMU
```

### Kernel Log
```c
klog("tag", "message %d", value);  // In kernel
/bin/dmesg                         # View in guest
```

### User-space Logging
```c
rlog("tag", "message");           // Push to kernel log
/bin/dmesg tcp                    # Filter by tag
```

## Applications in Tree

- **lua**: Interactive interpreter (port of Lua 5.5.0)
- **edit**: Full-screen text editor (MS-DOS EDIT style)
- **bounce**: Spinning checkerball demo
- **gorillas.lua**: Gorillas.bas port
- **vgmplay**: Plays OPL2/OPL3 VGM files
- **yget**: HTTP client for downloading files

## Network Services

Auto-started via `/etc/autoexec.txt`:
- `telnetd`: Remote shell (port 23)

## Performance Notes

| Operation | Cost (486DX2/66) |
|-----------|------------------|
| Integer add/mul | ~fast |
| Float add/mul/div | ~5000-10000 ops/ms |
| Pixel write (Surface method) | ~1-3 µs |
| RAM surface fill (320×200) | ~1 ms |
| VRAM present (full screen) | ~20-30 ms |
| OPL3 reg write | ~5 µs |

## Useful Files to Know

| File | Purpose |
|------|---------|
| `Makefile` | Build configuration (toolchain, flags, targets) |
| `kernel/kernel.c` | Kernel entry point (`kernel_main`) |
| `bin/ulib.h` | User C library header (syscalls, stdio, etc.) |
| `kernel/include/types.h` | Kernel type definitions |
| `bin/sh.c` | Shell implementation |
| `kernel/vga_mode13.h` | Mode 13h framebuffer API |
| `tools/lua/hw/yw5os_hw.c` | Lua yw5os native module |
| `bin/http.c` | HTTP client library |
| `tools/hostfs.py` | Host filesystem server |

## Build Dependencies Checklist

Before building:
- [ ] macOS with Homebrew
- [ ] `brew install lld llvm@21 qemu`
- [ ] QEMU configured with CoreAudio (or use 86Box for better audio)

For floppy boot:
- [ ] 4 MB minimum RAM (kernel + ramdisk)

## Testing Checklist

After making changes:
1. `make clean && make` - Full rebuild
2. `make run` - Boot in QEMU, verify console works
3. Run `/bin/runtests` or `./tests/test_*.sh`
4. Test graphics: `/bin/gfxtest`, `/bin/bounce`
5. Test audio: `/bin/beep`
6. Test network: `/bin/ping`, `/bin/yget` (with tcptest.py on host)
7. Test Lua: `/bin/lua /scripts/helloworld.lua`

## Important Files Never to Modify Without Understanding

- `kernel/boot.S` - Multiboot entry point
- `bin/entry.S` - Program entry point (calls `_start`)
- `kernel/kernel.ld`, `bin/user.ld` - Linker scripts define memory layout
- `bin/usys.S` - Auto-generated syscall stubs

## License

See LICENSE file (MIT-like license)

---

*Last updated based on git status at conversation start*
