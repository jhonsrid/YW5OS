# yw5os

The year is 1994, you have a PC powered by an 486DX2-66, (who will ever need a Pentium!), a soundblaster 16, VGA, 4MB of memory and don't like MSDOS. Well, how about trying a UNIX-like OS inspired by XV6 instead? YW5OS is exactly that, an OS written from scratch (mostly by claude code) that is inspired by XV6, runs on i486+ (QEMU or 86Box for instance) as long as you have 3MB+ memory, and supports VGA and Soundblaster 16.

See docs directory for further documentation.

# Features

- Preemptive multitasking with round-robin scheduler
- Unix process model: fork, exec, wait, exit, kill, sleep/wakeup, signals
- ELF32 binary loader with multi-segment support
- Persistent filesystem on an ATA PIO disk (xv6-style log/inodes/dirs, 128 MB image, 4 KiB blocks, rwx permissions)
- Pipes and I/O redirection (`|`, `>`, `>>`, `<`)
- PS/2 keyboard (i8042 IRQ1) input
- Sound Blaster 16 digital audio (ISA, IRQ5, 16-bit DMA channel 5, auto-init double buffering, 44.1 kHz 16-bit stereo via `/dev/audio`)
- Sound Blaster 16 Yamaha YMF262 (OPL3) driver -- `opl3(reg, val)` syscall, plays both OPL2 and OPL3 VGM files via vgmplay
- VGA Mode 13h graphics: kernel runs in text mode 3 by default; user programs map the 320x200x8 (3-3-2 RGB palette) framebuffer via `fbmap()` and switch the card to Mode 13h on demand. Atomic vsync-locked dirty-rect blits via `fbpresent()` for tear-free animation.
- Device nodes: `/dev/console`, `/dev/null`, `/dev/zero`, `/dev/audio`
- Real-time clock: build timestamp in `/etc/epoch`, `date` command, `time()`/`localtime()` support
- Interactive console with line editing (Ctrl-C/Ctrl-U/Ctrl-D)
- Signal handling: `signal()`, `kill()`, Ctrl-C sends SIGINT, custom handlers with `sigreturn()`
- TCP/IP stack: NE2000 (ne2k_isa) driver, Ethernet, ARP, IPv4, ICMP echo, UDP, DHCP client, multi-TCB TCP with BSD socket API (`socket`/`bind`/`listen`/`accept`/`connect`)
- DNS resolver (kernel, UDP, cached) -- hostnames work in `ping`, `yget`, and the HTTP library
- HTTP/1.0 client library (shared library) with redirect following -- used by `yget`
- Inetd-style **telnetd** service for remote shell with IAC negotiation, character mode, server-side echo, command history, tab completion, and line editing over TCP
- Full-screen text editor (`edit`) in the style of MS-DOS EDIT -- menus, multi-file windows, block mark/cut/copy/paste, find/goto
- TUI library (tui.h/tui.c) -- cursor control, colours, box drawing, menus, dialogs, input fields
- Kernel ring-buffer log (`klog`) tagged by subsystem with wall-clock timestamps; user-space `rlog()` and `dmesg [tag]` viewer
- Process listing (`ps`), live CPU monitor (`top`), command timer (`time`), CPU benchmark (`bench`)
- ACPI S5 shutdown (`shutdown` command)
- Shell with command execution, pipes, redirection, command history (Up/Down arrows), tab completion, background jobs (`&`), and builtins: `cd`, `export`, `env`, `jobs`, `fg`, `bg`, `kill`, `exit`/`logout`
- Boot services configured via `/etc/autoexec.txt`
- Two boot paths: custom MBR/stage-2 bootloader on a 40 MiB hard disk image (`make run` / 86Box) and a bootable 1.44 MB floppy image with RAM disk filesystem
- User programs: echo, cat, ls, cp, mv, mkdir, rm, wc, pwd, sleep, chmod, more, date, clear, df, du, mem, ps, top, time, dmesg, charset, ping, yget, tcpc, tcptest, telnetd, beep, play, vgmplay, gfxtest, bounce, edit, bench, stress, runtests, setup, reclaim, shutdown

# Hardware requirements
- Intel 80486SX or above
- IDE controller
- IBM VGA controller (or compatible)
- Soundblaster 16 for sound
- NE2000 or compatible for networking
- 4MB minimum when using floppy image (loaded to ramdisk), 2MB minimum when using hard disk, (but 3MB more realistic)

# Limitations

- **No file-level locking.** The filesystem has no advisory or mandatory locking. If multiple processes (e.g. concurrent telnet sessions) write to the same file simultaneously, the last writer wins at the block level and data may be corrupted. This is safe in practice on the single-core kernel for sequential access, but concurrent writes to the same file are not protected.


# Prerequisites (i386 branch)

## Toolchain

clang + lld + LLVM binutils. macOS clang already targets `i386-elf` out of the box, so the only extras you need are `lld` and `llvm@21` (for `llvm-ar`/`llvm-objcopy`):

```bash
brew install lld llvm@21 qemu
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

- sector 0: `boot1.bin` (MBR + 0xAA55 signature)
- sectors 1..63: `boot2.bin` (real-mode prelude + ELF-loading bootmain)
- sectors 64..2047: `kernel.elf`
- sectors 2048..: `fs.img` (4 KiB block filesystem)

# Floppy disk image (floppy.img)

`make` also produces a bootable 1.44 MB floppy image. The floppy uses the same kernel and boot chain but with a RAM disk filesystem -- the entire filesystem is loaded into memory during boot, so no floppy controller driver is needed at runtime. Writes go to RAM and are lost on reboot.

Layout:
- sector 0: `boot1-floppy.bin` (MBR, CHS geometry for 1.44 MB)
- sectors 1..63: `boot2-floppy.bin` (loads kernel via BIOS int 13h, copies
  filesystem to extended memory via 16-bit protected mode)
- sectors 64..767: `kernel.elf`
- sectors 768..2879: `fs-floppy.img` (264 blocks, ~1 MiB)

During boot, the stage-2 loader reads the filesystem sectors into extended memory at the top of RAM (just below the physical memory ceiling) using per-sector switches between real mode (for BIOS disk reads) and 16-bit protected mode (for the extended-memory copy). The kernel's IDE driver detects the RAM disk and serves all block I/O from memory.

Requires 4 MB RAM minimum (the kernel is ~1 MB plus ~1 MB RAM disk).

The floppy includes a `setup` command that installs yw5os to an IDE hard disk -- it writes the boot chain, kernel, and copies all files from the running ramdisk to a new filesystem on the hard disk. Run `reclaim` instead if you want to use the floppy as a live system without installing (frees 320 KiB of memory used by the kernel image copy).

# 86Box
86Box config file and NVRAM provided in 86BOX directory. Edit the '86box.cfg' file to contain the full path to 'disk.img', and then import it into 86Box via:
- 'New Machine'
- 'Use Existing Configuration'
- Paste configuration into text box
