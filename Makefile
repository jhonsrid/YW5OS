# yw5os Makefile - i386 port (step 1: multiboot boot to serial)
#
# Toolchain: Apple clang + LLVM lld. No cross-gcc required.
#   brew install lld qemu
#
# Subsequent steps will reintroduce user/, fs.img, and the rest of the
# kernel objects as they are ported.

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
        $(K)/uart.o $(K)/printf.o $(K)/string.o \
        $(K)/gdt.o $(K)/idt.o $(K)/pic.o $(K)/timer.o $(K)/trap.o \
        $(K)/vm.o $(K)/kalloc.o $(K)/proc.o $(K)/syscall.o \
        $(K)/console.o $(K)/kbd.o \
        $(K)/spinlock.o $(K)/bio.o $(K)/log.o $(K)/fs.o $(K)/ide.o \
        $(K)/file.o $(K)/pipe.o $(K)/sb16.o $(K)/bga.o $(K)/font8x16.o

USER_CFLAGS = $(TARGET) -ffreestanding -nostdlib -nostdlibinc \
              -fno-pic -fno-pie -fno-stack-protector -fno-builtin \
              -mno-sse -mno-mmx -mno-sse2 -mno-80387 \
              -Wall -Wextra -Wno-unused-parameter -O2 -g -Iuser

USER_COMMON = user/entry.o user/usys.o user/ulib.o user/stdio.o user/setjmp.o

USER_PROGS  = user/_init user/_sh user/_echo user/_cat user/_ls \
              user/_mkdir user/_rm user/_wc user/_pwd user/_sleep \
              user/_chmod user/_more user/_date user/_clear \
              user/_memtest user/_runtests \
              user/_beep user/_play \
              user/_gfxtest user/_bounce \
              user/_shutdown \
              user/_tcc

all: kernel.elf fs.img

# --- Filesystem image (host tool) ---

mkfs: mkfs.c
	cc -Wall -Wextra -O2 -o $@ $<

fs.img: mkfs $(USER_PROGS)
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

user/%.o: user/%.c user/ulib.h
	$(CC) $(USER_CFLAGS) -c $< -o $@

user/_%: user/%.o $(USER_COMMON) user/user.ld
	$(LD) $(LDFLAGS) -T user/user.ld -o $@ $(USER_COMMON) $<

user/_%: user/%cmd.o $(USER_COMMON) user/user.ld
	$(LD) $(LDFLAGS) -T user/user.ld -o $@ $(USER_COMMON) $<

# bounce uses the reusable dirty-rect tracker
user/_bounce: user/bounce.o user/dirty.o $(USER_COMMON) user/user.ld
	$(LD) $(LDFLAGS) -T user/user.ld -o $@ $(USER_COMMON) user/dirty.o user/bounce.o

# --- Test programs (source in tests/, binaries in user/) ---

tests/%.o: tests/%.c user/ulib.h
	$(CC) $(USER_CFLAGS) -c $< -o $@

user/_%: tests/%.o $(USER_COMMON) user/user.ld
	$(LD) $(LDFLAGS) -T user/user.ld -o $@ $(USER_COMMON) $<

# TCC is built out-of-tree by build-tcc.sh; just ensure it exists.
user/_tcc:
	@if [ ! -f user/_tcc ]; then \
	    echo "user/_tcc missing — run ./build-tcc.sh first"; \
	    exit 1; \
	fi

kernel.elf: $(KOBJS) $(K)/kernel.ld
	$(LD) $(LDFLAGS) -T $(K)/kernel.ld -o $@ $(KOBJS)

# --- QEMU ---

QEMU   = qemu-system-i386
QFLAGS = -machine pc -vga std -serial stdio -no-reboot \
         -drive file=fs.img,format=raw,if=ide,index=0,media=disk \
         -device sb16,audiodev=snd -audiodev coreaudio,id=snd

run: kernel.elf fs.img
	$(QEMU) $(QFLAGS) -kernel kernel.elf

debug: kernel.elf fs.img
	$(QEMU) $(QFLAGS) -kernel kernel.elf -S -gdb tcp::1234

clean:
	rm -f $(K)/*.o kernel.elf
	rm -f user/*.o user/*.elf user/*.bin
	rm -f $(filter-out user/_tcc,$(wildcard user/_*))
	rm -f tests/*.o
	rm -f mkfs fs.img
	@echo "(user/_tcc preserved — rebuild with ./build-tcc.sh)"

.PHONY: all run debug clean
