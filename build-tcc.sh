#!/bin/bash
#
# build-tcc.sh - Cross-compile TCC for yw5os
#
# Prerequisites:
#   1. Clone TCC:  git clone https://git.savannah.nongnu.org/git/tinycc.git tcc
#      Or mirror:  git clone https://github.com/TinyCC/tinycc.git tcc
#   2. Run this script from the yw5os root directory
#
# This patches TCC for yw5os, builds it as an ARM ELF, and prepares the
# on-target runtime (crt1.o, libc.a, libtcc1.a) for the filesystem.

set -e

TCC_DIR="${1:-tcc}"
CROSS="arm-none-eabi-"
CC="${CROSS}gcc"
LD="${CROSS}ld"
AR="${CROSS}ar"
AS="${CROSS}gcc"
OBJCOPY="${CROSS}objcopy"

CFLAGS="-mcpu=arm1176jzf-s -ffreestanding -nostdlib -nostartfiles -O2 -w"
CFLAGS="$CFLAGS -isystem $(pwd)/sysroot/include"
ASFLAGS="-mcpu=arm1176jzf-s -ffreestanding -nostdlib"
LIBGCC=$($CC -mcpu=arm1176jzf-s -print-libgcc-file-name)

if [ ! -d "$TCC_DIR" ]; then
    echo "Error: TCC source directory '$TCC_DIR' not found."
    echo ""
    echo "Clone it first:"
    echo "  git clone https://git.savannah.nongnu.org/git/tinycc.git tcc"
    echo "  or: git clone https://github.com/TinyCC/tinycc.git tcc"
    echo ""
    echo "Then run: ./build-tcc.sh"
    exit 1
fi

mkdir -p tcc_build

echo "=== Cross-compiling TCC for yw5os ==="
echo "TCC source: $TCC_DIR"
echo ""

# --- Step 1: Patch TCC source ---
echo "--- Patching TCC source ---"

# Create config.h
cat > "$TCC_DIR/config.h" << 'CONF'
#define TCC_VERSION "0.9.28rc"
#define TCC_TARGET_ARM 1
#define CONFIG_TCCDIR "/lib"
#define CONFIG_TCC_SYSINCLUDEPATHS "/include"
#define CONFIG_TCC_LIBPATHS "{B}"
#define CONFIG_TCC_CRTPREFIX "{B}"
#define CONFIG_TCC_ELFINTERP ""
#define CONFIG_SYSROOT ""
#define CONFIG_LDDIR "lib"
#define GCC_MAJOR 4
#define GCC_MINOR 0
CONF
echo "  Created config.h"

# Remove malloc/free/realloc/strdup trap macros (cause infinite recursion)
sed -i.bak '/#define free(p) use_tcc_free(p)/d' "$TCC_DIR/tcc.h"
sed -i.bak '/#define malloc(s) use_tcc_malloc(s)/d' "$TCC_DIR/tcc.h"
sed -i.bak '/#define realloc(p, s) use_tcc_realloc(p, s)/d' "$TCC_DIR/tcc.h"
sed -i.bak '/#define strdup(s) use_tcc_strdup(s)/d' "$TCC_DIR/tcc.h"
echo "  Removed malloc/free trap macros from tcc.h"

# Set ELF start address to yw5os user base (0x80000000)
sed -i.bak 's/#define ELF_START_ADDR 0x00008000/#define ELF_START_ADDR 0x80000000/' "$TCC_DIR/arm-link.c"
echo "  Set ELF_START_ADDR to 0x80000000 in arm-link.c"

# --- Step 2: Compile TCC ---
echo "--- Compiling TCC (ONE_SOURCE mode) ---"
$CC $CFLAGS -I"$TCC_DIR" \
    -DONE_SOURCE=1 -DCONFIG_TCC_STATIC=1 \
    -c "$TCC_DIR/tcc.c" -o tcc_build/tcc.o
echo "  tcc.o built"

# --- Step 3: Build on-target user library ---
# Use -Iuser (NOT sysroot) so ulib gets the GCC-compatible headers
echo "--- Building on-target runtime ---"
UFLAGS="-mcpu=arm1176jzf-s -ffreestanding -nostdlib -nostartfiles -O2 -w -Iuser"
$CC $UFLAGS -c user/ulib.c -o tcc_build/ulib.o
$CC $UFLAGS -c user/stdio.c -o tcc_build/stdio.o
$AS $ASFLAGS -c user/usys.S -o tcc_build/usys.o
$AS $ASFLAGS -c user/setjmp.S -o tcc_build/setjmp.o
$AS $ASFLAGS -c user/entry.S -o tcc_build/entry.o
$AS $ASFLAGS -c user/entry.S -o tcc_build/crt1.o

$AR rcs tcc_build/libc.a tcc_build/ulib.o tcc_build/stdio.o tcc_build/usys.o tcc_build/setjmp.o
echo "  libc.a built"

# Build TCC's own runtime (libtcc1) for ARM
$CC $CFLAGS -I"$TCC_DIR" -c "$TCC_DIR/lib/libtcc1.c" -o tcc_build/libtcc1.o 2>/dev/null || true
$CC $CFLAGS -I"$TCC_DIR" -c "$TCC_DIR/lib/armeabi.c" -o tcc_build/armeabi.o 2>/dev/null || true

# Create minimal crti.o / crtn.o stubs (relocatable objects, no code)
printf '.section .init\n.section .fini\n' | $AS $ASFLAGS -c -o tcc_build/crti.o -x assembler -
printf '.section .init\n.section .fini\n' | $AS $ASFLAGS -c -o tcc_build/crtn.o -x assembler -

# Extract soft-float + integer division from libgcc
echo "--- Extracting libgcc helpers ---"
rm -rf tcc_build/libgcc_extract
mkdir -p tcc_build/libgcc_extract
(cd tcc_build/libgcc_extract && $AR x $LIBGCC)

# Build combined libtcc1.a (libgcc soft-float + division + div0 stub)
cat > /tmp/aeabi_stub.c << 'EOF'
void __aeabi_idiv0(void) {}
void __aeabi_ldiv0(void) {}
EOF
$CC $CFLAGS -c /tmp/aeabi_stub.c -o tcc_build/aeabi_stub.o

$AR rcs tcc_build/libtcc1_combined.a \
    tcc_build/libgcc_extract/_arm_*.o \
    tcc_build/libgcc_extract/_divsi3.o \
    tcc_build/libgcc_extract/_udivsi3.o \
    tcc_build/aeabi_stub.o
echo "  libtcc1_combined.a built"

# --- Step 4: Link TCC binary ---
echo "--- Linking TCC ---"
$LD -T user/user.ld -o user/_tcc \
    tcc_build/entry.o tcc_build/tcc.o \
    tcc_build/ulib.o tcc_build/stdio.o tcc_build/usys.o tcc_build/setjmp.o \
    $LIBGCC 2>&1 | grep -v "RWX" || true

echo ""
echo "=== Success! ==="
echo "TCC binary:    user/_tcc ($(ls -lh user/_tcc | awk '{print $5}'))"
echo "On-target libs: tcc_build/crt1.o, libc.a, libtcc1_combined.a, crti.o, crtn.o"
echo ""
echo "Rebuild yw5os to include TCC in the filesystem:"
echo "  rm -f mkfs fs.img && make"
echo ""
echo "Then in yw5os:"
echo '  $ echo int write(int,const void*,int); > hello.c'
echo '  $ echo int main(){ >> hello.c'
echo '  $ echo write(1,"Hello!\\n",7); >> hello.c'
echo '  $ echo return 0;} >> hello.c'
echo '  $ tcc hello.c -o hello -B/lib -lc -nostdinc -static'
echo '  $ hello'
