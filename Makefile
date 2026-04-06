CROSS = arm-none-eabi-
CC = $(CROSS)gcc
AS = $(CROSS)gcc
LD = $(CROSS)ld
OBJCOPY = $(CROSS)objcopy

K = kernel

CFLAGS = -mcpu=arm1176jzf-s -ffreestanding -nostdlib -nostartfiles \
         -Wall -Wextra -O2 -I$(K)/include
ASFLAGS = -mcpu=arm1176jzf-s -ffreestanding -nostdlib

LIBGCC = $(shell $(CC) $(CFLAGS) -print-libgcc-file-name)

KOBJS = $(K)/boot.o $(K)/vectors.o $(K)/swtch.o \
        $(K)/initcode_embed.o \
        $(K)/uart.o $(K)/printf.o $(K)/string.o \
        $(K)/irq.o $(K)/timer.o $(K)/kalloc.o $(K)/vm.o \
        $(K)/spinlock.o $(K)/bio.o $(K)/log.o \
        $(K)/fs.o $(K)/file.o $(K)/pipe.o $(K)/console.o \
        $(K)/mailbox.o $(K)/fb.o $(K)/font8x16.o $(K)/emmc.o \
        $(K)/usb_dwc2.o $(K)/usb_kbd.o $(K)/usb_audio.o \
        $(K)/syscall.o $(K)/proc.o $(K)/kernel.o

# --- User programs ---

USER_CFLAGS = -mcpu=arm1176jzf-s -ffreestanding -nostdlib -nostartfiles \
              -Wall -Wextra -O2 -Iuser
USER_COMMON = user/entry.o user/usys.o user/ulib.o user/stdio.o user/setjmp.o
USER_PROGS = user/_init user/_sh user/_echo user/_cat user/_ls \
             user/_mkdir user/_rm user/_wc user/_memtest user/_gfxtest \
             user/_runtests user/_pwd user/_sleep user/_chmod user/_more user/_date user/_clear \
             user/_bounce user/_beep user/_play user/_tcc
all: kernel.elf fs.img

# --- Host tools ---

mkfs: mkfs.c
	cc -Wall -Wextra -O2 -o $@ $<

# --- Filesystem image ---

fs.img: mkfs $(USER_PROGS)
	./mkfs $@ $(USER_PROGS)

# --- User program build rules ---

user/entry.o: user/entry.S
	$(AS) $(ASFLAGS) -c $< -o $@

user/usys.o: user/usys.S
	$(AS) $(ASFLAGS) -c $< -o $@

user/setjmp.o: user/setjmp.S
	$(AS) $(ASFLAGS) -c $< -o $@

user/%.o: user/%.c user/ulib.h
	$(CC) $(USER_CFLAGS) -c $< -o $@

user/_%: user/%.o $(USER_COMMON) user/user.ld
	$(LD) -T user/user.ld -o $@ $(USER_COMMON) $< $(LIBGCC)

user/_%: user/%cmd.o $(USER_COMMON) user/user.ld
	$(LD) -T user/user.ld -o $@ $(USER_COMMON) $< $(LIBGCC)

# --- Test programs (source in tests/, binaries in user/) ---

tests/%.o: tests/%.c user/ulib.h
	$(CC) $(USER_CFLAGS) -c $< -o $@

user/_%: tests/%.o $(USER_COMMON) user/user.ld
	$(LD) -T user/user.ld -o $@ $(USER_COMMON) $< $(LIBGCC)

user/%.bin: user/%
	$(OBJCOPY) -O binary $< $@

# --- TCC (pre-built cross-compiled binary) ---
# Built by build-tcc.sh; this rule just ensures it exists
user/_tcc:
	@if [ ! -f user/_tcc ]; then echo "Run ./build-tcc.sh first"; exit 1; fi

# --- Bootstrap initcode ---

user/initcode.bin: user/initcode.S user/user.ld
	$(AS) $(ASFLAGS) -c user/initcode.S -o user/initcode.o
	$(LD) -T user/user.ld -o user/initcode.elf user/initcode.o
	$(OBJCOPY) -O binary user/initcode.elf $@

# --- Kernel assembly objects ---

$(K)/%.o: $(K)/%.S
	$(AS) $(ASFLAGS) -c $< -o $@

$(K)/initcode_embed.o: $(K)/initcode_embed.S user/initcode.bin
	$(AS) $(ASFLAGS) -c $< -o $@

$(K)/ramdisk_data.o: $(K)/ramdisk_data.S fs.img
	$(AS) $(ASFLAGS) -c $< -o $@

# --- Kernel C objects ---

$(K)/%.o: $(K)/%.c
	$(CC) $(CFLAGS) -c $< -o $@

# --- Kernel link ---

kernel.elf: $(KOBJS) $(K)/kernel.ld
	$(LD) -T $(K)/kernel.ld -o $@ $(KOBJS) $(LIBGCC)

# Raw binary for real hardware (GPU bootloader loads kernel.img from SD card).
# QEMU loads kernel.elf directly, so this is not needed for emulation.
#kernel.img: kernel.elf
#	$(OBJCOPY) -O binary $< $@

# --- QEMU ---

QEMU = qemu-system-arm
QFLAGS = -machine raspi0 -serial null -serial stdio -monitor none -display none \
         -drive file=fs.img,format=raw,if=sd

run: kernel.elf fs.img
	$(QEMU) -machine raspi0 -serial null -serial stdio -drive file=fs.img,format=raw,if=sd \
	    -device usb-kbd -device usb-audio,audiodev=snd -audiodev coreaudio,id=snd -kernel $<

test: kernel.elf fs.img
	./tests/runtests.sh

debug: kernel.elf
	$(QEMU) $(QFLAGS) -kernel $< -S -gdb tcp::1234

clean:
	rm -f $(K)/*.o kernel.elf kernel.img mkfs fs.img
	rm -f user/*.o user/*.elf user/*.bin
	rm -f user/_init user/_sh user/_echo user/_cat user/_ls
	rm -f user/_mkdir user/_rm user/_wc user/_gfxtest
	rm -f user/_pwd user/_sleep user/_chmod user/_more user/_date user/_clear
	rm -f user/_memtest user/_runtests tests/*.o
	rm -f user/_bounce user/_beep user/_play
	@echo "(user/_tcc preserved — rebuild with ./build-tcc.sh)"

.PHONY: all run test debug clean
