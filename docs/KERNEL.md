# yw5os Kernel Documentation

## Boot Process

yw5os supports two boot paths:

### Multiboot (QEMU `make run`)

QEMU's `-kernel kernel.elf` loads the ELF directly via the Multiboot1 protocol. The kernel receives `eax = 0x2BADB002` (multiboot magic) and `ebx` = pointer to the multiboot info struct. `fs.img` is attached as a plain IDE disk (filesystem starts at LBA 0).

```
qemu-system-i386 -machine pc -vga std -serial stdio -no-reboot \
    -drive file=fs.img,format=raw,if=ide,index=0,media=disk \
    -device sb16,audiodev=snd -audiodev coreaudio,id=snd \
    -netdev user,id=net0,hostfwd=tcp::2323-10.0.2.15:23 \
    -device ne2k_isa,iobase=0x300,irq=9,netdev=net0 \
    -kernel kernel.elf
```

### BIOS Disk Boot (86Box / `make run-disk`)

A single `disk.img` contains everything: MBR, stage-2 bootloader, kernel ELF, and filesystem. The BIOS loads sector 0 (the MBR) to `0000:7C00` and jumps to it.

#### Stage 1: boot1.S (MBR, sector 0)

Job: load 32 sectors of stage 2 from LBA 1..32 to physical `0x7E00`.

Two disk-read paths:

| Method | When used | How |
|---|---|---|
| **LBA** (int 13h AH=42h) | Pentium+ BIOSes with EDD (Extended Disk Drive) support | Probed via AH=41h; uses a DAP (Disk Address Packet) for a single 32-sector read |
| **CHS** (int 13h AH=02h) | 486 and older BIOSes without EDD | Falls back automatically; reads one sector at a time with LBA→CHS conversion using compile-time geometry; 3 retries per sector with disk reset (AH=00h) between attempts |

The CHS path uses compile-time geometry constants (`DISK_SPT` and `DISK_HEAD` from the Makefile, passed via `-D` assembler defines) to avoid relying on BIOS int 13h AH=08h, which some 486-era BIOSes don't implement reliably for hard disks. If you change the disk type, update the three Makefile variables (`DISK_CYL`, `DISK_HEAD`, `DISK_SPT`) and rebuild.

Error indicator: the MBR prints `R` on screen if all read retries fail.

After loading, boot1 far-jumps to `0000:7E00` with DL = BIOS drive number.

#### Stage 2: boot2.S + bootmain.c (sectors 1..32)

boot2.S runs in 16-bit real mode:
1. Saves the BIOS drive number
2. Queries conventional + extended memory size (int 12h / int 15h AH=E801h)
3. Enables the A20 gate via port 0x92 (fast A20)
4. Loads a flat 32-bit GDT
5. Sets CR0.PE and far-jumps to 32-bit protected mode
6. Calls `bootmain()` in C

bootmain.c loads the kernel ELF:
1. Reads 4 KiB of ELF header via polled PIO ATA (port 0x1F0, primary master)
2. Walks PT_LOAD program headers, copies each segment to its physical address
3. Builds a `struct boot_info` at physical 0x9000 (magic, drive number, memory sizes)
4. Jumps to the ELF entry point with `eax = BOOTINFO_MAGIC`, `ebx = &boot_info`

The kernel's `boot.S` detects `BOOTINFO_MAGIC` vs Multiboot magic and handles both.

#### Stage 3: kernel boot.S

1. Loads CR3 with `entry_pgdir` (a page directory + page table in `.data` that identity-maps and higher-half-maps the first 4 MiB using 4 KiB pages)
2. Enables paging (CR0.PG | CR0.WP)
3. Jumps to a higher-half virtual address
4. Zeroes BSS, sets up the kernel stack, calls `kernel_main()`

**No PSE (4 MiB pages)**: the bootstrap and kernel page tables use standard 4 KiB pages so the OS runs on any 486 or later. The 486 lacks CR4 entirely, and even some early Pentiums have buggy PSE. The performance difference is negligible.

## Disk Image Geometry

`disk.img` is sized to match PC BIOS disk type 40:

| Parameter | Value |
|---|---|
| Cylinders | 820 |
| Heads | 6 |
| Sectors/track | 17 |
| Total sectors | 83,640 |
| Total size | 42,823,680 bytes (~40 MiB) |
| Write precomp | -1 (none) |
| Landing zone | 820 |

These are set in the Makefile as `DISK_CYL`, `DISK_HEAD`, `DISK_SPT`, and `DISK_SECTORS`. The MBR's CHS fallback path uses `DISK_SPT` and `DISK_HEAD` at compile time.

### Disk layout (512-byte sectors)

```
Sector 0              boot1.bin (MBR + 0xAA55 signature)
Sectors 1..63         boot2.bin (16-bit prelude + 32-bit ELF loader)
Sectors 64..2047      kernel-disk.elf (raw ELF, parsed by bootmain)
Sectors 2048..83639   fs.img (yw5os filesystem, FS_LBA_OFFSET=2048)
```

The kernel variant in `disk.img` is compiled with `-DFS_LBA_OFFSET=2048` so it adds 2048 to every block number when reading the filesystem. The standalone `fs.img` (used by `make run`) has `FS_LBA_OFFSET=0`.

### Changing the disk type

To use a different BIOS disk type:

1. Update the Makefile:
   ```makefile
   DISK_CYL  = <new cylinders>
   DISK_HEAD = <new heads>
   DISK_SPT  = <new sectors per track>
   DISK_SECTORS = <C x H x S>
   ```

2. If the total disk size changes significantly, adjust `FSSIZE` in `mkfs.c` to fit:
   ```
   max FSSIZE = (DISK_SECTORS - 2048) x 512 / 4096
   ```
   Round down. Current value is 10,192 blocks (~40 MiB filesystem).

3. `make clean && make` to rebuild everything.

4. In 86Box, select the matching disk type for the primary master HDD.

### Maximum disk size

The CHS addressing scheme supports up to 1024 x 256 x 63 = 16,515,072 sectors (~8 GiB). The MBR's CHS fallback handles any geometry within this range.

The LBA path (EDD) supports up to 2^28 sectors with LBA28 (~128 GiB). The ATA PIO code in `bootmain.c` and `kernel/ide.c` both use LBA28, so the addressable disk limit is ~128 GiB.

The filesystem is limited by `FSSIZE` in `mkfs.c` (currently 10,192 blocks x 4 KiB = ~40 MiB).

## Virtual Memory

The kernel uses a two-level x86 page table hierarchy with 4 KiB pages (no PSE):

| Virtual address range | Maps to | Purpose |
|---|---|---|
| `0x00000000..0x003FFFFF` | (unmapped after boot) | Identity map during CR3 switch only |
| `0x00400000..0x00400000+sz` | User pages (kalloc'd) | User process code, data, heap, stack |
| `0xA0000000..0xA000FFFF` | VGA VRAM (phys 0xA0000) | fbmap for Mode 13h graphics |
| `0xC0000000..0xC1FFFFFF` | Physical 0..32 MiB | Kernel higher half (KERNBASE) |

- **KERNBASE** = `0xC0000000`
- **PHYSTOP** = `0x02000000` (32 MiB physical RAM ceiling)
- **USER_BASE** = `0x00400000`

### Bootstrap paging (boot.S)

`entry_pgdir` + `entry_pgtab` in kernel `.data`. One page table (1024 x 4-byte entries) maps physical 0..4 MiB with 4 KiB pages. Both PDE[0] (identity) and PDE[768] (higher half) point to the same table.

### Kernel paging (vm.c)

`kpgdir` + `kpgtabs[8][1024]` in BSS (32 KiB of static page tables). Each of the 8 tables maps 4 MiB. `vm_init()` fills them at boot and briefly identity-maps PDE[0] for the CR3 switch.

Per-process page directories are allocated via `setupkvm()` (copies PDE[768..1023] from kpgdir). Leaf page tables are allocated on demand from kalloc by `walk()`.

### Memory reclaim

`kinit()` frees two physical ranges into the page pool:
1. **Kernel heap**: pages from `__end` to `phys_top`
2. **Conventional memory**: pages from physical `0x1000` to `0xA0000` (~604 KiB of real-mode memory, dead after boot)

Page 0 is excluded (null-pointer guard). The VGA/ROM hole (`0xA0000..0xFFFFF`) is hardware-mapped, not RAM.

## Minimum CPU: 486

The minimum supported CPU is the **i486**. The 386 is explicitly **not** supported due to a clang code-generation bug:

> **clang emits `bswap` (a 486 instruction) despite `-march=i386`.**
> The compiler recognises the manual byte-swap shift/OR pattern in
> `ntohl`/`htonl` and optimises it to a single `BSWAP` instruction,
> which does not exist on the 386 and causes #UD (invalid opcode).
> This is a known LLVM bug: <https://github.com/llvm/llvm-project/issues/58470>

Since yw5os is compiled exclusively with clang (`--target=i386-elf`), and the networking stack uses `ntohl`/`htonl` pervasively, every build contains 386-incompatible `BSWAP` instructions that cannot be avoided without switching compilers or writing all byte-swap call sites in inline assembly.

### 486-specific accommodations

| Feature | 486 status | How yw5os handles it |
|---|---|---|
| CR4 register | Does not exist | Never touched -- #UD if accessed |
| PSE (4 MiB pages) | Not available | All page tables use 4 KiB pages |
| CPUID instruction | Not on original 486 | Not used |
| EDD (LBA disk) | Most 486 BIOSes lack it | MBR auto-detects, falls back to CHS |
| Fast A20 (port 0x92) | Works on tested 486 chipsets | Used; 8042 keyboard controller fallback not yet implemented |
| CMPXCHG8B / CMOV | Not on 486 | `-march=i386` prevents the compiler emitting them (but see `bswap` note above) |

## Compiler Flags

```
--target=i386-elf -m32 -march=i386
-mno-sse -mno-mmx -mno-sse2 -mno-80387
```

`-march=i386` is specified to target the broadest possible i386 ISA, but due to [LLVM #58470](https://github.com/llvm/llvm-project/issues/58470) the compiler still emits `BSWAP` (a 486 instruction) when it recognises byte-swap idioms. This makes the effective minimum CPU a 486 despite the `-march` flag. `-mno-80387` prevents x87 FPU instructions since the kernel doesn't save/restore FPU state on context switch.

## Architecture Summary

| Subsystem | Implementation |
|---|---|
| Boot | Multiboot1 (`make run`) or custom MBR + stage-2 disk bootloader (`make run-disk`/86Box) |
| Memory | 4 KiB page tables, KERNBASE=0xC0000000, PHYSTOP=32 MiB, conventional memory reclaimed |
| Tasks | TSS-based ring-3 transitions, cdecl swtch.S, IRQ gate cleared IF |
| Interrupts | i8259 PIC remapped to 0x20–0x2F, i8253 PIT @ 1000 Hz, alltraps in vectors.S |
| Console in | i8042 PS/2 (IRQ1) |
| Console out | VGA text mode 3 |
| Disk | ATA PIO primary master, LBA28 |
| Network | NE2000 ISA at 0x300/IRQ9, multi-TCB TCP, ICMP echo, DHCP client at boot |
| HostFS | Synthetic /host mount served by `tools/hostfs.py` over custom TCP protocol |
| Audio | Sound Blaster 16 (DSP 4.x), 16-bit DMA ch5, IRQ5; OPL3 FM synth |
| Video | VGA text mode 3 (kernel console), Mode 13h (320x200x8) on `fbmap` for graphics |
| FS | xv6-style log + bitmap + inodes + dirs, 4 KiB blocks, 1024 inodes, 127-byte filenames |
| Logging | 128-entry kernel ring buffer (`klog.c`), tagged by subsystem, `dmesg` / `rlog` |

## Logging (klog / dmesg / rlog)

Kernel subsystems log via `klog(tag, fmt, ...)` instead of `printf` so diagnostic output doesn't paint over interactive shells. Entries land in a 128-slot ring buffer with a wall-clock timestamp, sequence number, subsystem tag, and message body. Tags currently in use: `net`, `tcp`, `ne2000`, `sb16`, `ide`, `fsinit`, `kinit`, `hostfs`, `trap`.

User programs can push entries via `void rlog(const char *tag, const char *message)`.

```
$ dmesg
260105203012 [kinit]  4096 free pages (16 MiB), phys_top=0x2000000
260105203012 [ide]    primary master ready
260105203012 [fsinit] 40 MiB (10192 blocks @ 4096 B)
260105203013 [ne2000] base=0x300 irq=9 mac=xx:xx:xx:xx:xx:xx
260105203013 [net]    ip=10.0.2.15 mask=255.255.255.0 gw=10.0.2.2
$ dmesg tcp
260105203045 [tcp]    listening on port 23
260105203102 [tcp]    ESTABLISHED
```

Timestamps are `YYMMDDHHMMSS`. Entries before DHCP sets the clock show whatever `gettime()` returned at the time. The buffer holds the most recent 128 entries; older ones are overwritten.
