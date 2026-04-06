#!/bin/bash
#
# build-tcc.sh - Cross-compile TCC for yw5os/i386
#
# Prerequisites:
#   1. Clone TCC:  git clone https://github.com/TinyCC/tinycc.git tcc
#   2. Run this script from the yw5os root directory
#
# This patches TCC for yw5os, builds it as an i386 ELF, and prepares the
# on-target runtime (crt1.o, libc.a, libtcc1.a) for the filesystem.

set -e

TCC_DIR="${1:-tcc}"

# clang/lld toolchain — same as the kernel Makefile
LLVM_BIN="${LLVM_BIN:-/opt/homebrew/opt/llvm@21/bin}"

CC="clang"
LD="ld.lld"
AR="$LLVM_BIN/llvm-ar"
AS="clang"
OBJCOPY="$LLVM_BIN/llvm-objcopy"

TARGET="--target=i386-elf -m32 -march=i386"
# TCC's source uses `long double` (for parsing C float literals), which
# requires x87. We allow x87 *just* for TCC's compilation. The yw5os
# kernel doesn't context-switch FPU state, but TCC is currently the only
# user of x87, so its state is preserved across yields.
CFLAGS="$TARGET -ffreestanding -nostdlib -nostdlibinc \
        -fno-pic -fno-pie -fno-stack-protector -fno-builtin \
        -mno-sse -mno-mmx -mno-sse2 -O2 -w"
CFLAGS="$CFLAGS -isystem $(pwd)/sysroot/include"
ASFLAGS="$TARGET -ffreestanding"
LDFLAGS="-m elf_i386 -nostdlib --no-pie -z notext"

if [ ! -d "$TCC_DIR" ]; then
    echo "Error: TCC source directory '$TCC_DIR' not found."
    echo ""
    echo "Clone it first:"
    echo "  git clone https://github.com/TinyCC/tinycc.git tcc"
    exit 1
fi

mkdir -p tcc_build

echo "=== Cross-compiling TCC for yw5os/i386 ==="
echo "TCC source: $TCC_DIR"
echo ""

# --- Step 1: Patch TCC source ---
echo "--- Patching TCC source ---"

# Reset to upstream so re-running the script is idempotent.
if [ -d "$TCC_DIR/.git" ]; then
    git -C "$TCC_DIR" checkout -- . 2>/dev/null || true
fi
rm -f "$TCC_DIR/tccstubs.c" "$TCC_DIR"/*.bak

# Create config.h
cat > "$TCC_DIR/config.h" << 'CONF'
#define TCC_VERSION "0.9.28rc"
#define TCC_TARGET_I386 1
#define CONFIG_TCCDIR "/lib"
#define CONFIG_TCC_SYSINCLUDEPATHS "/include"
#define CONFIG_TCC_LIBPATHS "{B}"
#define CONFIG_TCC_CRTPREFIX "{B}"
#define CONFIG_TCC_ELFINTERP ""
#define CONFIG_SYSROOT ""
#define CONFIG_LDDIR "lib"
#define CONFIG_TCC_SEMLOCK 0
#define GCC_MAJOR 4
#define GCC_MINOR 0
CONF
echo "  Created config.h"

# Remove malloc/free trap macros from tcc.h (cause infinite recursion w/ our libc)
sed -i.bak '/#define free(p) use_tcc_free(p)/d'           "$TCC_DIR/tcc.h"
sed -i.bak '/#define malloc(s) use_tcc_malloc(s)/d'       "$TCC_DIR/tcc.h"
sed -i.bak '/#define realloc(p, s) use_tcc_realloc(p, s)/d' "$TCC_DIR/tcc.h"
sed -i.bak '/#define strdup(s) use_tcc_strdup(s)/d'       "$TCC_DIR/tcc.h"
echo "  Removed malloc/free trap macros from tcc.h"

# Set ELF start address to yw5os user base (matches user/user.ld = 0x00400000)
# i386-link.c default is 0x08048000.
sed -i.bak 's/#define ELF_START_ADDR 0x08048000/#define ELF_START_ADDR 0x00400000/' "$TCC_DIR/i386-link.c"
echo "  Set ELF_START_ADDR to 0x00400000 in i386-link.c"

# Skip tccrun.c (uses signal/ucontext we don't have) and tcctools.c (uses
# execvp). They provide -run and -ar functionality, neither of which we need.
# Replace the includes with empty stubs that satisfy the symbols TCC needs.
sed -i.bak 's|^#include "tcctools.c"|/* tcctools.c skipped */|' "$TCC_DIR/tcc.c"
sed -i.bak 's|^#include "tccrun.c"|/* tccrun.c skipped */|'   "$TCC_DIR/libtcc.c"

# Provide stubs for the symbols tccrun.c / tcctools.c would have defined.
cat > "$TCC_DIR/tccstubs.c" << 'STUB'
#include "tcc.h"
ST_FUNC void tcc_run_free(TCCState *s1) { (void)s1; }
LIBTCCAPI int tcc_run(TCCState *s1, int argc, char **argv) { (void)s1;(void)argc;(void)argv; return -1; }
ST_FUNC int tcc_tool_ar(TCCState *s, int argc, char **argv) { (void)s;(void)argc;(void)argv; return -1; }
#ifdef TCC_TARGET_PE
ST_FUNC int tcc_tool_impdef(TCCState *s, int argc, char **argv) { (void)s;(void)argc;(void)argv; return -1; }
#endif
ST_FUNC void tcc_tool_cross(TCCState *s, char **argv, int target) { (void)s;(void)argv;(void)target; }
ST_FUNC void gen_makedeps(TCCState *s, const char *target, const char *filename) { (void)s;(void)target;(void)filename; }
/* Backtrace stubs (CONFIG_TCC_BACKTRACE not enabled but symbols still referenced) */
LIBTCCAPI void tcc_set_num_callers(int n) { (void)n; }
/* dlopen/dlsym stubs — TCC tries to dynamically open shared libs at link time */
ST_FUNC void *dlopen(const char *f, int m) { (void)f;(void)m; return (void *)0; }
ST_FUNC void *dlsym(void *h, const char *s) { (void)h;(void)s; return (void *)0; }
ST_FUNC const char *dlerror(void) { return "no dlopen"; }
ST_FUNC void dlclose(void *h) { (void)h; }
STUB
# tcc.c will pick this up after libtcc.c if we append the include
sed -i.bak 's|^/\* tcctools.c skipped \*/|/* tcctools.c skipped */\n#include "tccstubs.c"|' "$TCC_DIR/tcc.c"

echo "  Stubbed out tccrun.c and tcctools.c"

# --- Step 2: Compile TCC (one-source mode) ---
echo "--- Compiling TCC ---"
$CC $CFLAGS -I"$TCC_DIR" \
    -DONE_SOURCE=1 -DCONFIG_TCC_STATIC=1 \
    -c "$TCC_DIR/tcc.c" -o tcc_build/tcc.o
echo "  tcc.o built"

# Build minimal 64-bit soft division helpers (clang lowers (uint64_t)/uint64_t
# to __udivdi3 etc.; compiler-rt isn't available for i386-elf on macOS clang).
cat > tcc_build/soft64.c << 'SOFT64'
typedef unsigned long long u64;
typedef long long          s64;

u64 __udivdi3(u64 n, u64 d) {
    u64 q = 0, r = 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1);
        if (r >= d) { r -= d; q |= (1ULL << i); }
    }
    return q;
}
u64 __umoddi3(u64 n, u64 d) {
    u64 q = 0, r = 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1);
        if (r >= d) { r -= d; q |= (1ULL << i); }
    }
    return r;
}
s64 __divdi3(s64 a, s64 b) {
    int neg = (a < 0) ^ (b < 0);
    u64 ua = a < 0 ? (u64)-a : (u64)a;
    u64 ub = b < 0 ? (u64)-b : (u64)b;
    s64 q = (s64)__udivdi3(ua, ub);
    return neg ? -q : q;
}
s64 __moddi3(s64 a, s64 b) {
    int neg = a < 0;
    u64 ua = a < 0 ? (u64)-a : (u64)a;
    u64 ub = b < 0 ? (u64)-b : (u64)b;
    s64 r = (s64)__umoddi3(ua, ub);
    return neg ? -r : r;
}
SOFT64
$CC $CFLAGS -c tcc_build/soft64.c -o tcc_build/soft64.o

# --- Step 3: Build on-target runtime (yw5os user library, i386) ---
echo "--- Building on-target runtime ---"
UFLAGS="$TARGET -ffreestanding -nostdlib -nostdlibinc \
        -fno-pic -fno-pie -fno-stack-protector -fno-builtin \
        -mno-sse -mno-mmx -mno-sse2 -mno-80387 -O2 -w -Iuser"

$CC $UFLAGS -c user/ulib.c   -o tcc_build/ulib.o
$CC $UFLAGS -c user/stdio.c  -o tcc_build/stdio.o
$AS $ASFLAGS -c user/usys.S   -o tcc_build/usys.o
$AS $ASFLAGS -c user/setjmp.S -o tcc_build/setjmp.o
$AS $ASFLAGS -c user/entry.S  -o tcc_build/entry.o
$AS $ASFLAGS -c user/entry.S  -o tcc_build/crt1.o

$AR rcs tcc_build/libc.a \
    tcc_build/ulib.o tcc_build/stdio.o tcc_build/usys.o tcc_build/setjmp.o
echo "  libc.a built"

# Build TCC's own runtime helpers (libtcc1) for i386
$CC $CFLAGS -I"$TCC_DIR" -c "$TCC_DIR/lib/libtcc1.c" -o tcc_build/libtcc1.o 2>/dev/null || true
$CC $CFLAGS -I"$TCC_DIR" -c "$TCC_DIR/lib/alloca86.S" -o tcc_build/alloca86.o 2>/dev/null || true

# Minimal crti.o / crtn.o stubs (relocatable, no actual code)
printf '.section .init\n.section .fini\n' | $AS $ASFLAGS -c -o tcc_build/crti.o -x assembler -
printf '.section .init\n.section .fini\n' | $AS $ASFLAGS -c -o tcc_build/crtn.o -x assembler -

# i386 doesn't need soft-float helpers (no FPU use, hardware integer divide).
# Build the libtcc1 archive from whatever lib/libtcc1.c contributes plus the
# alloca helper. If there's nothing useful, the archive is just empty stubs.
$AR rcs tcc_build/libtcc1.a tcc_build/libtcc1.o tcc_build/alloca86.o 2>/dev/null || \
$AR rcs tcc_build/libtcc1.a tcc_build/libtcc1.o 2>/dev/null || \
$AR rcs tcc_build/libtcc1.a tcc_build/crti.o
# mkfs.c looks for libtcc1_combined.a (legacy name from the ARM port)
cp tcc_build/libtcc1.a tcc_build/libtcc1_combined.a
echo "  libtcc1.a built"

# --- Step 4: Link TCC binary ---
echo "--- Linking TCC ---"
$LD $LDFLAGS -T user/user.ld -o user/_tcc \
    tcc_build/entry.o tcc_build/tcc.o tcc_build/soft64.o \
    tcc_build/ulib.o tcc_build/stdio.o tcc_build/usys.o tcc_build/setjmp.o

echo ""
echo "=== Success! ==="
echo "TCC binary:    user/_tcc ($(ls -lh user/_tcc | awk '{print $5}'))"
echo "On-target libs: tcc_build/{crt1.o, libc.a, libtcc1.a, crti.o, crtn.o}"
echo ""
echo "Add user/_tcc to USER_PROGS in the Makefile and rebuild fs.img."
