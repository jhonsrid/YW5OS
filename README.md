# yw5os

What if the year was 1994, you had a 486DX based PC, a soundblaster 16, VGA, 4MB of memory, PS2 keyboard and didn't like MSDOS? Well, in this alternate reality there is a UNIX-like OS inspired by XV6, written in C89 (with assembly as needed), mostly by Claude code.


# Features

- Fits on a single floppy 1.44MB floppy disc
- Floppy boot boots to ramdisk
- Persistent filesystem on an ATA PIO disk (xv6-style log/inodes/dirs, 128 MB image, 4 KiB blocks, rwx permissions)
- Preemptive multitasking with round-robin scheduler
- Unix process model: fork, exec, wait, exit, kill, sleep/wakeup, signals
- ELF32 binary loader
- Install program
- Pipes and I/O redirection (`|`, `>`, `>>`, `<`)
- PS/2 keyboard (i8042 IRQ1) input
- Sound Blaster 16 digital audio 44.1 kHz 16-bit stereo via `/dev/audio`)
- Sound Blaster 16 Yamaha YMF262 (OPL3) driver -- `opl3(reg, val)` syscall
- VGA Mode 13h graphics: kernel runs in text mode 3, but user programs can use a 320x200x8 (3-3-2 RGB palette) framebuffer via `fbmap()` for mode 13h. 
- Real-time clock: `date` command, `time()`/`localtime()` support
- Interactive console with line editing (Ctrl-C/Ctrl-U/Ctrl-D)
- Signal handling: `signal()`, `kill()`, Ctrl-C sends SIGINT, custom handlers with `sigreturn()`
- TCP/IP stack: NE2000 (ne2k_isa) driver, Ethernet, ARP, IPv4, ICMP echo, UDP, DHCP client, multi-TCB TCP with BSD socket API (`socket`/`bind`/`listen`/`accept`/`connect`)
- DNS resolver (kernel, UDP, cached)
- HTTP/1.0 client library (shared library) with redirect following -- used by `yget`
- TLS v1.3 client support (slow on an 80486DX2-66, but works, can download files via https using yget)
- Inetd-style **telnetd** service for remote shell, command history, tab completion, and line editing over TCP
- Full-screen text editor (`edit`) in the style of MS-DOS EDIT -- menus, multi-file windows, block mark/cut/copy/paste, find/goto
- TUI library (tui.h/tui.c) -- cursor control, colours, box drawing, menus, dialogs, input fields
- Kernel ring-buffer log (`klog`) tagged by subsystem with wall-clock timestamps; user-space `rlog()` and `dmesg [tag]` viewer
- Process listing (`ps`), live CPU monitor (`top`), command timer (`time`), CPU benchmark (`bench`)
- ACPI S5 shutdown (`shutdown` command)
- Shell with command execution, pipes, redirection, command history (Up/Down arrows), tab completion, background jobs (`&`), and builtins: `cd`, `export`, `env`, `jobs`, `fg`, `bg`, `kill`, `exit`/`logout`
- Boot services configured via `/etc/autoexec.txt`

# Applications of note
- LUA interpreter ported
- Bounce demo (like amiga boing except worse)
- gorillas.lua (like gorillas.bas except worse)
- vgmplay (plays OPL2 and OPL3 chip tunes in '.vgm' format)
- hostfs (can remote mount 'real' filesystem)
- yget (download files via http/s)
- edit (MSDOS style text editor)

# Hardware requirements
- Intel 80486DX or above
- IDE controller
- IBM VGA controller (or compatible)
- Soundblaster 16 for sound
- NE2000 or compatible for networking
- 4MB minimum when using floppy image (loaded to ramdisk), 3MB minimum when using hard disk
- Not tested on real hardware

# Emulator requirements
QEMU or 86Box, 86box better for audio (qemu doesn't output OPL sound)

# Limitations

- No file-level locking
- No virtual memory
- Console input and telnet input not orthagonal
- No mouse support
- Single user (you can have multiple telnet sessions at once, all under one user though)

# Build Prerequisites

## Toolchain

clang + lld + LLVM binutils. macOS clang already targets `i386-elf` out of the box, so the only extras you need are `lld` and `llvm` (for `llvm-ar`/`llvm-objcopy`):

```bash
brew install lld llvm qemu
export PATH="$(brew --prefix llvm)/bin:$PATH"
```

## QEMU
Note: No audio! (For testing only, - 86BOX is a much better PC experience). 
```bash
brew install qemu
```

## 86BOX
Much better PC experience than QEMU (and sound works). Install from website: https://86box.net/ 


# Building and Running

```bash
make clean    # Remove all build artifacts
make          # Build kernel, user programs, fs.img, and disk.img
```

`make run` boots the kernel under `qemu-system-i386 -machine pc`, with:
- An IDE disk hosting `fs.img`
- A standard VGA card (`-vga std`) -- kernel runs in text mode 3, graphics programs (`gfxtest`/`bounce`) switch to Mode 13h on demand
- An SB16 sound card for `beep`/`play`/`vgmplay`, routed to host speakers via CoreAudio
- An NE2000 (`ne2k_isa`) NIC on user-mode SLIRP, with QEMU `hostfwd=tcp::2323-10.0.2.15:23` mapping host port 2323 to guest port 23 for telnetd

# Hard disk layout (disk.img)

`disk.img` is a 40 MiB CHS-compatible disk, 'type 40' in BIOS terms (CHS 820/6/17):

# Floppy disk image (floppy.img)

The floppy includes a `setup` command that installs yw5os to an IDE hard disk -- it writes the boot chain, kernel, and copies all files from the running ramdisk to a new filesystem on the hard disk. Run `reclaim` instead if you want to use the floppy as a live system without installing (frees 320 KiB of memory used by the kernel image copy).

# 86Box
86Box config file and NVRAM provided in 86BOX directory. Edit the '86box.cfg' file to contain the full path to 'disk.img', and then import it into 86Box via:
- 'New Machine'
- 'Use Existing Configuration'
- Paste configuration into text box
