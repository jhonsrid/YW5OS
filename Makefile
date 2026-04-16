# yw5os i386 Makefile
#
# Toolchain: Apple clang + LLVM lld.
#   brew install lld qemu
#

K = kernel

LLVM_BIN ?= /opt/homebrew/opt/llvm@21/bin

CC      = clang
LD      = ld.lld
AR      = $(LLVM_BIN)/llvm-ar
OBJCOPY = $(LLVM_BIN)/llvm-objcopy

TARGET  = --target=i386-elf -m32 -march=i386
CFLAGS  = $(TARGET) -ffreestanding -nostdlib -nostdlibinc \
          -fno-pic -fno-pie -fno-stack-protector -fno-builtin \
          -mno-sse -mno-mmx -mno-sse2 -mno-80387 \
          -Wall -Wextra -Wno-unused-parameter -O2 -g \
          -I$(K)/include
ASFLAGS = $(TARGET) -ffreestanding
LDFLAGS = -m elf_i386 -nostdlib --no-pie -z notext

KOBJS = $(K)/boot.o $(K)/vectors.o $(K)/swtch.o \
        $(K)/initcode_embed.o \
        $(K)/kernel.o \
        $(K)/printf.o $(K)/klog.o $(K)/string.o \
        $(K)/gdt.o $(K)/idt.o $(K)/pic.o $(K)/timer.o $(K)/trap.o \
        $(K)/vm.o $(K)/kalloc.o $(K)/proc.o $(K)/syscall.o \
        $(K)/console.o $(K)/kbd.o $(K)/vga_text.o $(K)/vga_mode13.o \
        $(K)/spinlock.o $(K)/bio.o $(K)/log.o $(K)/fs.o $(K)/ide.o \
        $(K)/file.o $(K)/pipe.o $(K)/sb16.o $(K)/opl3.o \
        $(K)/ne2000.o $(K)/eth.o $(K)/arp.o $(K)/ip.o $(K)/icmp.o \
        $(K)/tcp.o $(K)/udp.o $(K)/dhcp.o $(K)/dns.o $(K)/hostfs.o $(K)/shlib.o

# Same object list but compiled into kernel-disk/ with FS_LBA_OFFSET=2048.
# Used to build kernel-disk.elf, the variant that goes inside disk.img.
KD      = kernel-disk
KDOBJS  = $(patsubst $(K)/%.o,$(KD)/%.o,$(KOBJS))

USER_CFLAGS = $(TARGET) -ffreestanding -nostdlib -nostdlibinc \
              -fno-pic -fno-pie -fno-stack-protector -fno-builtin \
              -mno-sse -mno-mmx -mno-sse2 -mno-80387 \
              -Wall -Wextra -Wno-unused-parameter -O2 -g -Iuser

USER_COMMON = user/entry.o user/usys.o user/ulib.o user/stdio.o user/setjmp.o

# Shared library: same objects minus entry.o (which stays per-binary).
LIBC_OBJS = user/usys.o user/ulib.o user/stdio.o user/setjmp.o user/tui.o user/http.o

USER_PROGS  = user/_init user/_sh user/_echo user/_cat user/_ls \
              user/_cp user/_mv user/_cc user/_df user/_du user/_mem \
              user/_mkdir user/_rm user/_wc user/_pwd user/_sleep \
              user/_chmod user/_more user/_date user/_clear \
              user/_memtest user/_runtests \
              user/_beep user/_play user/_vgmplay \
              user/_stress user/_bench \
              user/_tcpc user/_tcptest user/_ping user/_telnetd user/_yget \
              user/_ps user/_top user/_time user/_dmesg user/_charset \
              user/_edit \
              user/_gfxtest user/_bounce \
              user/_shutdown \
              user/_tcc

all: kernel.elf fs.img disk.img

# --- Shared user library ---

user/libc.so: $(LIBC_OBJS) user/libc.ld
	$(LD) $(LDFLAGS) -T user/libc.ld -o $@ $(LIBC_OBJS)

# Extract symbol addresses so user programs resolve library calls
# to fixed addresses via direct near-call instructions.
user/libc_syms.ld: user/libc.so
	@echo "/* Auto-generated from libc.so — do not edit */" > $@
	$(LLVM_BIN)/llvm-nm $< | awk '/^[0-9a-f]+ [A-Za-z] / { print $$3 " = 0x" $$1 ";" }' >> $@

# --- Filesystem image (host tool) ---

mkfs: mkfs.c
	cc -Wall -Wextra -O2 -o $@ $<

fs.img: mkfs $(USER_PROGS) user/libc.so
	./mkfs $@ $(USER_PROGS)

# --- Build rules ---

$(K)/%.o: $(K)/%.S
	$(CC) $(ASFLAGS) -c $< -o $@

$(K)/%.o: $(K)/%.c
	$(CC) $(CFLAGS) -c $< -o $@

# --- initcode (user-mode bootstrap embedded into the kernel) ---

user/initcode.o: user/initcode.S
	$(CC) $(ASFLAGS) -c $< -o $@

user/initcode.elf: user/initcode.o user/initcode.ld
	$(LD) $(LDFLAGS) -T user/initcode.ld -o $@ user/initcode.o

user/initcode.bin: user/initcode.elf
	$(OBJCOPY) -O binary $< $@

$(K)/initcode_embed.o: $(K)/initcode_embed.S user/initcode.bin
	$(CC) $(ASFLAGS) -c $< -o $@

# --- User-mode programs ---

user/entry.o: user/entry.S
	$(CC) $(ASFLAGS) -c $< -o $@

user/usys.o: user/usys.S
	$(CC) $(ASFLAGS) -c $< -o $@

user/setjmp.o: user/setjmp.S
	$(CC) $(ASFLAGS) -c $< -o $@

user/tui.o: user/tui.c user/tui.h user/ulib.h
	$(CC) $(USER_CFLAGS) -c $< -o $@

user/%.o: user/%.c user/ulib.h
	$(CC) $(USER_CFLAGS) -c $< -o $@

user/_%: user/%.o user/entry.o user/libc_syms.ld user/user.ld
	$(LD) $(LDFLAGS) -T user/user.ld -T user/libc_syms.ld -o $@ user/entry.o $<

user/_%: user/%cmd.o user/entry.o user/libc_syms.ld user/user.ld
	$(LD) $(LDFLAGS) -T user/user.ld -T user/libc_syms.ld -o $@ user/entry.o $<

user/_bounce: user/bounce.o user/entry.o user/libc_syms.ld user/user.ld
	$(LD) $(LDFLAGS) -T user/user.ld -T user/libc_syms.ld -o $@ user/entry.o user/bounce.o

# --- Test programs (source in tests/, binaries in user/) ---

tests/%.o: tests/%.c user/ulib.h
	$(CC) $(USER_CFLAGS) -c $< -o $@

user/_%: tests/%.o user/entry.o user/libc_syms.ld user/user.ld
	$(LD) $(LDFLAGS) -T user/user.ld -T user/libc_syms.ld -o $@ user/entry.o $<

# TCC is built out-of-tree by build-tcc.sh; just ensure it exists.
user/_tcc:
	@if [ ! -f user/_tcc ]; then \
	    echo "user/_tcc missing — run ./build-tcc.sh first"; \
	    exit 1; \
	fi

kernel.elf: $(KOBJS) $(K)/kernel.ld
	$(LD) $(LDFLAGS) -T $(K)/kernel.ld -o $@ $(KOBJS)

# --- kernel-disk variant: same source, compiled with FS_LBA_OFFSET=2048 ---
#
# disk.img has the filesystem at sector 2048 (1 MiB in), so the kernel
# baked into disk.img must add that offset to every block read. We
# build into kernel-disk/ to keep object files separate from the
# multiboot build.

KDCFLAGS = $(CFLAGS) -DFS_LBA_OFFSET=2048

$(KD):
	@mkdir -p $(KD)

$(KD)/%.o: $(K)/%.S | $(KD)
	$(CC) $(ASFLAGS) -c $< -o $@

$(KD)/%.o: $(K)/%.c | $(KD)
	$(CC) $(KDCFLAGS) -c $< -o $@

# initcode_embed.S references the same user/initcode.bin as the
# multiboot build, so we just rebuild it under $(KD)/.
$(KD)/initcode_embed.o: $(K)/initcode_embed.S user/initcode.bin | $(KD)
	$(CC) $(ASFLAGS) -c $< -o $@

kernel-disk.elf: $(KDOBJS) $(K)/kernel.ld
	$(LD) $(LDFLAGS) -T $(K)/kernel.ld -o $@ $(KDOBJS)

# --- Stage 1 + Stage 2 bootloader ------------------------------------

BOOT       = boot
BOOT_ASFLAGS = $(TARGET) -ffreestanding
BOOT_CFLAGS  = $(TARGET) -ffreestanding -nostdlib -nostdlibinc \
               -fno-pic -fno-pie -fno-stack-protector -fno-builtin \
               -mno-sse -mno-mmx -mno-sse2 -mno-80387 \
               -Wall -Wextra -Wno-unused-parameter -Os -g \
               -I$(K)/include

$(BOOT)/boot1.o: $(BOOT)/boot1.S
	$(CC) $(BOOT_ASFLAGS) -DDISK_SPT=$(DISK_SPT) -DDISK_HEAD=$(DISK_HEAD) -c $< -o $@

$(BOOT)/boot2.o: $(BOOT)/boot2.S
	$(CC) $(BOOT_ASFLAGS) -c $< -o $@

$(BOOT)/bootmain.o: $(BOOT)/bootmain.c
	$(CC) $(BOOT_CFLAGS) -c $< -o $@

# boot1: link to 0x7C00, objcopy to raw, pad to exactly 510 bytes,
# append the 0xAA55 boot signature → 512 bytes total.
$(BOOT)/boot1.elf: $(BOOT)/boot1.o $(BOOT)/boot1.ld
	$(LD) $(LDFLAGS) -T $(BOOT)/boot1.ld -o $@ $(BOOT)/boot1.o

$(BOOT)/boot1.bin: $(BOOT)/boot1.elf
	$(OBJCOPY) -O binary $< $@.tmp
	@sz=$$(wc -c < $@.tmp); \
	if [ $$sz -gt 510 ]; then \
	  echo "boot1.bin too big: $$sz > 510 bytes"; rm -f $@.tmp; exit 1; \
	fi; \
	dd if=/dev/zero of=$@ bs=1 count=512 status=none; \
	dd if=$@.tmp of=$@ conv=notrunc status=none; \
	printf '\x55\xAA' | dd of=$@ bs=1 seek=510 count=2 conv=notrunc status=none; \
	rm -f $@.tmp

# boot2: link to 0x7E00 with boot2.o forced first so its _start is at
# the beginning. objcopy to raw. Cap at 32*512 = 16 KiB (boot1 reads
# exactly 32 sectors).
$(BOOT)/boot2.elf: $(BOOT)/boot2.o $(BOOT)/bootmain.o $(BOOT)/boot2.ld
	$(LD) $(LDFLAGS) -T $(BOOT)/boot2.ld -o $@ $(BOOT)/boot2.o $(BOOT)/bootmain.o

$(BOOT)/boot2.bin: $(BOOT)/boot2.elf
	$(OBJCOPY) -O binary $< $@
	@sz=$$(wc -c < $@); \
	if [ $$sz -gt 16384 ]; then \
	  echo "boot2.bin too big: $$sz > 16384 bytes"; exit 1; \
	fi

# --- Disk image -------------------------------------------------------
#
# Geometry: PC BIOS type 40 — CHS 820/6/17, write precomp -1,
# landing zone 820. 86Box recognises this as a standard drive type.
#
#   Total sectors = 820 × 6 × 17 = 83640 (42,823,680 bytes ≈ 40 MiB)
#
# Layout (512-byte sectors):
#   sector 0           boot1.bin (MBR + signature)
#   sectors 1..63      boot2.bin (stage 2: real-mode prelude + bootmain)
#   sectors 64..2047   kernel-disk.elf (raw ELF; bootmain parses it)
#   sectors 2048..     fs.img (filesystem, FS_LBA_OFFSET=2048)

DISK_CYL  = 820
DISK_HEAD = 6
DISK_SPT  = 17
DISK_SECTORS = 83640

disk.img: $(BOOT)/boot1.bin $(BOOT)/boot2.bin kernel-disk.elf fs.img
	@dd if=/dev/zero of=$@ bs=512 count=$(DISK_SECTORS) status=none
	dd if=$(BOOT)/boot1.bin of=$@ conv=notrunc status=none
	dd if=$(BOOT)/boot2.bin of=$@ conv=notrunc bs=512 seek=1 status=none
	dd if=kernel-disk.elf  of=$@ conv=notrunc bs=512 seek=64 status=none
	dd if=fs.img           of=$@ conv=notrunc bs=512 seek=2048 status=none
	@ksz=$$(wc -c < kernel-disk.elf); \
	echo "disk.img: CHS=$(DISK_CYL)/$(DISK_HEAD)/$(DISK_SPT) ($(DISK_SECTORS) sectors), kernel-disk.elf=$$ksz bytes ($$(( ($$ksz + 511) / 512 )) sectors)"; \
	if [ $$(( ($$ksz + 511) / 512 )) -gt 1984 ]; then \
	  echo "kernel-disk.elf too big to fit before fs.img"; exit 1; \
	fi

# --- QEMU ---

QEMU   = qemu-system-i386
QFLAGS = -machine pc -vga std -serial stdio -no-reboot \
         -drive file=fs.img,format=raw,if=ide,index=0,media=disk \
         -device sb16,audiodev=snd -audiodev coreaudio,id=snd \
         -netdev user,id=net0,hostfwd=tcp::2323-10.0.2.15:23 \
         -device ne2k_isa,iobase=0x300,irq=9,netdev=net0

# Multiboot path: -kernel loads the ELF directly, fs.img is the disk.
run: kernel.elf fs.img
	$(QEMU) $(QFLAGS) -kernel kernel.elf

debug: kernel.elf fs.img
	$(QEMU) $(QFLAGS) -kernel kernel.elf -S -gdb tcp::1234

# Disk-image path: BIOS boots boot1 from disk.img, no -kernel.
QFLAGS_DISK = -machine pc -vga std -serial stdio -no-reboot \
              -drive file=disk.img,format=raw,if=ide,index=0,media=disk \
              -device sb16,audiodev=snd -audiodev coreaudio,id=snd \
              -netdev user,id=net0,hostfwd=tcp::2323-10.0.2.15:23 \
              -device ne2k_isa,iobase=0x300,irq=9,netdev=net0

run-disk: disk.img
	$(QEMU) $(QFLAGS_DISK)

debug-disk: disk.img
	$(QEMU) $(QFLAGS_DISK) -S -gdb tcp::1234

# 86Box has no command-line "boot this image" interface — its config
# lives in nvr/<machine>.cfg. We just print where the disk image is.
run-86box: disk.img
	@echo "Point 86Box at: $(PWD)/disk.img"
	@echo "Suggested machine: Socket 7 / Pentium / PIIX4"
	@echo "  HDD: primary master, type 40 (CHS $(DISK_CYL)/$(DISK_HEAD)/$(DISK_SPT))"
	@echo "       file=$(PWD)/disk.img"
	@echo "  Sound: SB16 base 0x220 IRQ 5 DMA 1 HDMA 5"
	@echo "  Network: NE2000 ISA, I/O 0x300, IRQ 9"
	@echo "  Serial: COM1 (optional — OS boots fine without it)"

clean:
	rm -f $(K)/*.o kernel.elf
	rm -rf $(KD) kernel-disk.elf
	rm -f $(BOOT)/*.o $(BOOT)/*.elf $(BOOT)/*.bin
	rm -f disk.img
	rm -f user/*.o user/*.elf user/*.bin user/libc.so user/libc_syms.ld
	rm -f $(filter-out user/_tcc,$(wildcard user/_*))
	rm -f tests/*.o
	rm -f mkfs fs.img
	@echo "(user/_tcc preserved — rebuild with ./build-tcc.sh)"

.PHONY: all run debug run-disk debug-disk run-86box clean
