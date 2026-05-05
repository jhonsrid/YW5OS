# yw5os i486 Makefile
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
STRIP   = $(LLVM_BIN)/llvm-strip

TARGET  = --target=i386-elf -m32 -march=i486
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

USER_CFLAGS = $(TARGET) -ffreestanding -nostdlib -nostdlibinc \
              -fno-pic -fno-pie -fno-stack-protector -fno-builtin \
              -mno-sse -mno-mmx -mno-sse2 \
              -Wall -Wextra -Wno-unused-parameter -O2 -g -Ibin

USER_COMMON = bin/entry.o bin/usys.o bin/ulib.o bin/stdio.o bin/setjmp.o

# Shared library: same objects minus entry.o (which stays per-binary).
LIBC_OBJS = bin/usys.o bin/ulib.o bin/stdio.o bin/setjmp.o bin/tui.o bin/http.o bin/crypto.o bin/tls.o

USER_PROGS_CORE = bin/_init bin/_sh bin/_echo bin/_cat bin/_ls \
              bin/_cp bin/_mv bin/_df bin/_du bin/_mem \
              bin/_mkdir bin/_rm bin/_wc bin/_pwd bin/_sleep \
              bin/_chmod bin/_more bin/_date bin/_clear \
              bin/_beep bin/_play bin/_vgmplay \
              bin/_stress bin/_bench \
              bin/_tcpc bin/_tcptest bin/_ping bin/_telnetd bin/_yget \
              bin/_ps bin/_top bin/_time bin/_dmesg bin/_charset \
              bin/_edit \
              bin/_gfxtest bin/_bounce \
              bin/_shutdown bin/_runtests bin/_setup \
              bin/_reclaim bin/_cryptotest

USER_PROGS        = $(USER_PROGS_CORE) bin/_lua
USER_PROGS_FLOPPY = $(USER_PROGS)

# --- Lua 5.5.0 -------------------------------------------------------
# Downloaded on first build; subsequent builds reuse the extracted tree.

LUA_VERSION = 5.5.0
LUA_URL     = https://www.lua.org/ftp/lua-$(LUA_VERSION).tar.gz
LUA_SRCDIR  = tools/lua/lua-$(LUA_VERSION)/src
LUA_STAMP   = tools/lua/lua-$(LUA_VERSION)/.extracted

LUA_LIB_SRCS = lapi lcode lctype ldebug ldo ldump lfunc lgc llex lmem \
               lobject lopcodes lparser lstate lstring ltable ltm \
               lundump lvm lzio \
               lauxlib lbaselib lcorolib ldblib liolib lmathlib \
               loadlib loslib lstrlib ltablib lutf8lib linit
LUA_OBJS = $(addprefix $(LUA_SRCDIR)/,$(addsuffix .o,$(LUA_LIB_SRCS))) \
           $(LUA_SRCDIR)/lua.o \
           tools/lua/libm/libm.o \
           tools/lua/libm/int64div.o \
           tools/lua/libm/lua_syshims.o \
           tools/lua/hw/yw5os_hw.o \
           tools/lua/hw/font8x8.o

LUA_CFLAGS = $(TARGET) -ffreestanding -nostdlib -nostdlibinc \
             -fno-pic -fno-pie -fno-stack-protector -fno-builtin \
             -mno-sse -mno-mmx -mno-sse2 \
             -Wno-implicit-function-declaration -Wno-incompatible-library-redeclaration \
             -Wno-builtin-requires-header \
             -DLUA_USE_C89 -O2 -g \
             -Itools/lua/sysroot/include -I$(LUA_SRCDIR) -Ibin

all: disk.img floppy.img
	@rm -f kernel.elf fs.img fs-floppy.img fs-floppy-packed.bin

# --- Shared user library ---

bin/libc.so: $(LIBC_OBJS) bin/libc.ld
	$(LD) $(LDFLAGS) -T bin/libc.ld -o $@ $(LIBC_OBJS)

# Extract symbol addresses BEFORE stripping, then strip.
bin/libc_syms.ld: bin/libc.so
	@echo "/* Auto-generated from libc.so -- do not edit */" > $@
	$(LLVM_BIN)/llvm-nm $< | awk '/^[0-9a-f]+ [A-Za-z] / { print $$3 " = 0x" $$1 ";" }' >> $@
	$(STRIP) $<

# --- Filesystem image (host tool) ---

lz4pack: lz4pack.c
	cc -Wall -Wextra -O2 -o $@ $<

mkfs: mkfs.c
	cc -Wall -Wextra -O2 -o $@ $<

FS_EXTRAS = $(wildcard scripts/*.lua tests/*.sh)

fs.img: mkfs $(USER_PROGS) bin/libc.so boot/boot1.bin boot/boot2-disk.bin $(FS_EXTRAS)
	./mkfs $@ 10192 $(USER_PROGS)

# --- Build rules ---

$(K)/%.o: $(K)/%.S
	$(CC) $(ASFLAGS) -c $< -o $@

$(K)/%.o: $(K)/%.c
	$(CC) $(CFLAGS) -c $< -o $@

# --- initcode (user-mode bootstrap embedded into the kernel) ---

bin/initcode.o: bin/initcode.S
	$(CC) $(ASFLAGS) -c $< -o $@

bin/initcode.elf: bin/initcode.o bin/initcode.ld
	$(LD) $(LDFLAGS) -T bin/initcode.ld -o $@ bin/initcode.o

bin/initcode.bin: bin/initcode.elf
	$(OBJCOPY) -O binary $< $@

$(K)/initcode_embed.o: $(K)/initcode_embed.S bin/initcode.bin
	$(CC) $(ASFLAGS) -c $< -o $@

# --- User-mode programs ---

bin/entry.o: bin/entry.S
	$(CC) $(ASFLAGS) -c $< -o $@

bin/usys.o: bin/usys.S
	$(CC) $(ASFLAGS) -c $< -o $@

bin/setjmp.o: bin/setjmp.S
	$(CC) $(ASFLAGS) -c $< -o $@

bin/tui.o: bin/tui.c bin/tui.h bin/ulib.h
	$(CC) $(USER_CFLAGS) -c $< -o $@

bin/%.o: bin/%.c bin/ulib.h
	$(CC) $(USER_CFLAGS) -c $< -o $@

bin/_%: bin/%.o bin/entry.o bin/libc_syms.ld bin/user.ld
	$(LD) $(LDFLAGS) -T bin/user.ld -T bin/libc_syms.ld -o $@ bin/entry.o $<
	$(STRIP) $@

bin/_%: bin/%cmd.o bin/entry.o bin/libc_syms.ld bin/user.ld
	$(LD) $(LDFLAGS) -T bin/user.ld -T bin/libc_syms.ld -o $@ bin/entry.o $<
	$(STRIP) $@

bin/_bounce: bin/bounce.o bin/entry.o bin/libc_syms.ld bin/user.ld
	$(LD) $(LDFLAGS) -T bin/user.ld -T bin/libc_syms.ld -o $@ bin/entry.o bin/bounce.o
	$(STRIP) $@

# --- Lua: download, patch luaconf.h, compile, link --------------------

$(LUA_STAMP): tools/lua/patches/luaconf.h
	@mkdir -p tools/lua
	@if [ ! -f $(LUA_SRCDIR)/lua.h ]; then \
	  echo "==> downloading $(LUA_URL)"; \
	  rm -rf tools/lua/lua-$(LUA_VERSION); \
	  curl -fsSL $(LUA_URL) | tar xz -C tools/lua/; \
	fi
	cp tools/lua/patches/luaconf.h $(LUA_SRCDIR)/luaconf.h
	@rm -f $(LUA_SRCDIR)/*.o
	@touch $@

# The .c files don't exist on a fresh checkout — they only appear
# after the stamp rule extracts the tarball. This empty rule tells
# make "any Lua .c file is produced by the stamp", so when it's
# looking for e.g. lapi.c and not finding it on disk, it knows to
# run the stamp rule first instead of giving up with "no rule".
$(LUA_SRCDIR)/%.c: $(LUA_STAMP) ;

# Without .PRECIOUS, make treats the .c files as intermediates (since
# they're outputs of a pattern rule used only to produce .o's) and
# auto-deletes them after a successful build. The next `make clean`
# then nukes the stamp, but the Lua source tree still exists minus the
# .c files — the stamp's `is the tree here?` check was fooled. Keep
# the sources on disk so subsequent rebuilds are fast and incremental.
.PRECIOUS: $(LUA_SRCDIR)/%.c

$(LUA_SRCDIR)/%.o: $(LUA_SRCDIR)/%.c $(LUA_STAMP)
	$(CC) $(LUA_CFLAGS) -c $< -o $@

tools/lua/libm/%.o: tools/lua/libm/%.c
	$(CC) $(LUA_CFLAGS) -c $< -o $@

tools/lua/hw/%.o: tools/lua/hw/%.c
	$(CC) $(LUA_CFLAGS) -c $< -o $@

bin/_lua: $(LUA_OBJS) bin/entry.o bin/libc_syms.ld bin/user.ld
	$(LD) $(LDFLAGS) -T bin/user.ld -T bin/libc_syms.ld -o $@ bin/entry.o $(LUA_OBJS)
	$(STRIP) $@
	$(STRIP) $@

# --- Test programs (source in tests/, binaries in bin/) ---

tests/%.o: tests/%.c bin/ulib.h
	$(CC) $(USER_CFLAGS) -c $< -o $@

bin/_%: tests/%.o bin/entry.o bin/libc_syms.ld bin/user.ld
	$(LD) $(LDFLAGS) -T bin/user.ld -T bin/libc_syms.ld -o $@ bin/entry.o $<
	$(STRIP) $@

kernel.elf: $(KOBJS) $(K)/kernel.ld
	$(LD) $(LDFLAGS) -T $(K)/kernel.ld -o $@ $(KOBJS)
	$(STRIP) $@

# --- kernel-disk variant: same source, compiled with FS_LBA_OFFSET=2048 ---
#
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

$(BOOT)/boot2-floppy-asm.o: $(BOOT)/boot2.S fs-floppy-packed.bin
	$(CC) $(BOOT_ASFLAGS) -DDISK_SPT=$(FLOPPY_SPT) -DDISK_HEAD=$(FLOPPY_HEAD) \
	  -DFLOPPY_FS_LBA=$(FLOPPY_FS_LBA) \
	  -DFLOPPY_FS_SECTORS=$$(( ($$(wc -c < fs-floppy-packed.bin) + 511) / 512 )) \
	  -c $< -o $@

# bootmain is built per-image with the filesystem sector offset.
$(BOOT)/bootmain-disk.o: $(BOOT)/bootmain.c
	$(CC) $(BOOT_CFLAGS) -DFS_LBA_OFFSET=2048 -c $< -o $@

$(BOOT)/bootmain-floppy.o: $(BOOT)/bootmain.c
	$(CC) $(BOOT_CFLAGS) -DFS_LBA_OFFSET=$(FLOPPY_FS_LBA) -c $< -o $@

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
$(BOOT)/boot2-disk.elf: $(BOOT)/boot2.o $(BOOT)/bootmain-disk.o $(BOOT)/boot2.ld
	$(LD) $(LDFLAGS) -T $(BOOT)/boot2.ld -o $@ $(BOOT)/boot2.o $(BOOT)/bootmain-disk.o

$(BOOT)/boot2-disk.bin: $(BOOT)/boot2-disk.elf
	$(OBJCOPY) -O binary $< $@

$(BOOT)/boot2-floppy.elf: $(BOOT)/boot2-floppy-asm.o $(BOOT)/bootmain-floppy.o $(BOOT)/boot2.ld
	$(LD) $(LDFLAGS) -T $(BOOT)/boot2.ld -o $@ $(BOOT)/boot2-floppy-asm.o $(BOOT)/bootmain-floppy.o

$(BOOT)/boot2-floppy.bin: $(BOOT)/boot2-floppy.elf
	$(OBJCOPY) -O binary $< $@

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
#   sectors 64..2047   kernel.elf (raw ELF; bootmain parses it)
#   sectors 2048..     fs.img (filesystem, FS_LBA_OFFSET=2048)

DISK_CYL  = 820
DISK_HEAD = 6
DISK_SPT  = 17
DISK_SECTORS = 83640

disk.img: $(BOOT)/boot1.bin $(BOOT)/boot2-disk.bin kernel.elf fs.img
	@rm -f $@
	@dd if=/dev/zero of=$@ bs=512 count=$(DISK_SECTORS) status=none
	dd if=$(BOOT)/boot1.bin       of=$@ conv=notrunc status=none
	dd if=$(BOOT)/boot2-disk.bin  of=$@ conv=notrunc bs=512 seek=1 status=none
	dd if=kernel.elf              of=$@ conv=notrunc bs=512 seek=64 status=none
	dd if=fs.img                  of=$@ conv=notrunc bs=512 seek=2048 status=none
	@ksz=$$(wc -c < kernel.elf); \
	echo "disk.img: CHS=$(DISK_CYL)/$(DISK_HEAD)/$(DISK_SPT) ($(DISK_SECTORS) sectors), kernel $$ksz bytes ($$(( ($$ksz + 511) / 512 )) sectors)"; \
	if [ $$(( ($$ksz + 511) / 512 )) -gt 1984 ]; then \
	  echo "kernel.elf too big to fit before fs.img"; exit 1; \
	fi

# --- 1.44 MB Floppy image ---

FLOPPY_CYL  = 80
FLOPPY_HEAD = 2
FLOPPY_SPT  = 18
FLOPPY_SECTORS = 2880
# Kernel is ~193 sectors; reserve 320 sectors (160 KB) and use the rest
# for the filesystem. Constraint: orig_sz (FLOPPY_FSBLOCKS*4096) must be
# <= rd_raw ((2880-FLOPPY_FS_LBA)*512) — bootmain.c decompresses the fs
# in-place inside that window, so the uncompressed size can't exceed it.
FLOPPY_FS_LBA  = 384
FLOPPY_FSBLOCKS = 312   # (2880-384) * 512 / 4096

$(BOOT)/boot1-floppy.o: $(BOOT)/boot1.S
	$(CC) $(BOOT_ASFLAGS) -DDISK_SPT=$(FLOPPY_SPT) -DDISK_HEAD=$(FLOPPY_HEAD) -c $< -o $@

$(BOOT)/boot1-floppy.bin: $(BOOT)/boot1-floppy.o
	$(LD) $(LDFLAGS) -T $(BOOT)/boot1.ld -o $(BOOT)/boot1-floppy.elf $<
	$(OBJCOPY) -O binary $(BOOT)/boot1-floppy.elf $@.tmp
	@dd if=/dev/zero of=$@ bs=1 count=512 status=none; \
	dd if=$@.tmp of=$@ conv=notrunc status=none; \
	printf '\x55\xAA' | dd of=$@ bs=1 seek=510 count=2 conv=notrunc status=none; \
	rm -f $@.tmp

fs-floppy.img: mkfs $(USER_PROGS_FLOPPY) bin/libc.so boot/boot1.bin boot/boot2-disk.bin $(FS_EXTRAS)
	./mkfs $@ $(FLOPPY_FSBLOCKS) $(USER_PROGS_FLOPPY)

fs-floppy-packed.bin: fs-floppy.img lz4pack
	lz4 -9 -f $< /tmp/fs-floppy.lz4
	./lz4pack /tmp/fs-floppy.lz4 $$(wc -c < $<) $@
	@rm -f /tmp/fs-floppy.lz4

floppy.img: $(BOOT)/boot1-floppy.bin $(BOOT)/boot2-floppy.bin kernel.elf fs-floppy-packed.bin
	@dd if=/dev/zero of=$@ bs=512 count=$(FLOPPY_SECTORS) status=none
	dd if=$(BOOT)/boot1-floppy.bin   of=$@ conv=notrunc status=none
	dd if=$(BOOT)/boot2-floppy.bin   of=$@ conv=notrunc bs=512 seek=1 status=none
	dd if=kernel.elf                 of=$@ conv=notrunc bs=512 seek=64 status=none
	dd if=fs-floppy-packed.bin       of=$@ conv=notrunc bs=512 seek=$(FLOPPY_FS_LBA) status=none
	@ksz=$$(wc -c < kernel.elf); csz=$$(wc -c < fs-floppy-packed.bin); \
	echo "floppy.img: kernel $${ksz}B, fs $${csz}B (LZ4), $(FLOPPY_FSBLOCKS) blocks"

# --- QEMU ---

QEMU   = qemu-system-i386
QFLAGS = -machine pc -vga std -serial stdio -no-reboot \
         -drive file=disk.img,format=raw,if=ide,index=0,media=disk \
         -device sb16,audiodev=snd -audiodev coreaudio,id=snd \
         -netdev user,id=net0,hostfwd=tcp::2323-10.0.2.15:23 \
         -device ne2k_isa,iobase=0x300,irq=9,netdev=net0

run: disk.img
	$(QEMU) $(QFLAGS)

run-floppy: floppy.img
	$(QEMU) -machine pc -vga std -serial stdio -no-reboot \
	  -drive file=floppy.img,format=raw,if=floppy,index=0 \
	  -device sb16,audiodev=snd -audiodev coreaudio,id=snd \
	  -netdev user,id=net0,hostfwd=tcp::2323-10.0.2.15:23 \
	  -device ne2k_isa,iobase=0x300,irq=9,netdev=net0 \
	  -boot a

debug: disk.img
	$(QEMU) $(QFLAGS) -S -gdb tcp::1234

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
	rm -f $(BOOT)/*.o $(BOOT)/*.elf $(BOOT)/*.bin
	rm -f disk.img floppy.img fs-floppy.img
	rm -f bin/*.o bin/*.elf bin/*.bin bin/libc.so bin/libc_syms.ld
	rm -f $(wildcard bin/_*)
	rm -f tests/*.o
	rm -f mkfs lz4pack fs.img fs-floppy-packed.bin
	rm -f $(LUA_SRCDIR)/*.o tools/lua/libm/*.o $(LUA_STAMP)

distclean: clean
	rm -rf tools/lua/lua-$(LUA_VERSION)

.PHONY: all run debug run-disk debug-disk run-86box clean
