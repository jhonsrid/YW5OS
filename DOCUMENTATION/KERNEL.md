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

# Logging (klog / dmesg / rlog)

Kernel subsystems log via `klog(tag, fmt, ...)` instead of `printf` so that diagnostic output doesn't paint over interactive shells. Entries land in a 128-slot ring buffer with a wall-clock timestamp, sequence number, subsystem tag, and message body. Tags currently in use: `net`, `tcp`, `ne2000`, `sb16`, `ide`, `fs`, `kinit`, `fsinit`.

User programs can push their own entries via `void rlog(const char *tag, const char *message)`.

```bash
$ dmesg
260105203012 [kinit] 4096 free pages (16 MB), phys_top=0x2000000
260105203012 [ide]   primary master ready (status=0xff, fs_lba_offset=2048)
260105203012 [fsinit] 128 MiB (32768 blocks @ 4096 B), nblocks=32717 ninodes=1024 nlog=30
260105203013 [ne2000] base=0x300 irq=9 mac=xx:xx:xx:xx:xx:xx
260105203013 [net]   ip=10.0.2.15 mask=255.255.255.0 gw=10.0.2.2
260105203013 [net]   dns=10.0.2.3 lease=86400s
$ dmesg tcp
260105203045 [tcp]   listening on port 23
260105203102 [tcp]   SYN from 10.0.2.2:54812 (parent listener port 23)
260105203102 [tcp]   ESTABLISHED
```

Timestamps are formatted `YYMMDDHHMMSS`. Entries logged before DHCP sets the clock will show whatever `gettime()` returned at the time (often a 1970 date). The buffer holds the most recent 128 entries; older ones are overwritten in place.
