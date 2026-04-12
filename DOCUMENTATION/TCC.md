# TCC
yw5os includes the infrastructure to cross-compile the Tiny C Compiler ( [TCC](https://github.com/TinyCC/tinycc) ) so it runs natively on yw5os/i386.
The build is done by make, but details below for reference.

# Prerequisites

Clone TCC source and check out a known-good tag:
```bash
git clone https://github.com/TinyCC/tinycc.git tcc
git -C tcc checkout release_0_9_27
```

# Building TCC

```bash
./build-tcc.sh tcc
```

This script:
1. Patches TCC's source for yw5os (config.h, semlock disable, ELF start address, dlopen stubs, tccrun/tcctools removal)
2. Cross-compiles TCC with clang `--target=i386-elf -m32` against `sysroot/include/`
3. Builds 64-bit soft-division helpers (`__udivdi3` etc.) since compiler-rt isn't available for i386-elf
4. Builds the on-target runtime (`crt1.o`, `libc.a`, `libtcc1.a`, `crti.o`, `crtn.o`) from the i386 user library
5. Links the result as an ELF binary at `user/_tcc`

`user/_tcc` is already in `USER_PROGS`, so once it exists `make` picks it up automatically.

```
$ echo int write(int,const void*,int); > hello.c
$ echo int main(){ >> hello.c
$ echo write(1,"Hello from TCC!\n",17); >> hello.c
$ echo return 0;} >> hello.c
$ tcc hello.c -o hello -B/lib -lc -nostdinc -static
$ hello
Hello from TCC!
```

A ready-to-run test is included:
```
$ sh /tests/build_hello.sh
Building helloworld.c...
Running hello:
Hello, World!
Done.
```

The filesystem contains everything TCC needs at boot:
- `/bin/tcc` -- TCC compiler (233 KB)
- `/lib/crt1.o` -- C runtime startup (`_start` → `main` → `exit`)
- `/lib/crti.o`, `/lib/crtn.o` -- init/fini stubs
- `/lib/libc.a` -- yw5os C library (printf, malloc, file I/O, syscalls)
- `/lib/libtcc1.a` -- TCC runtime support library
- `/include/` -- Standard C headers (stdio.h, stdlib.h, string.h, etc.)
- `/include/sys/` -- System headers (stat.h, types.h, mman.h, etc.)

## TCC patches applied (i386)

- `tcc.h`: removed `malloc`/`free`/`realloc`/`strdup` trap macros (caused infinite recursion with our libc)
- `i386-link.c`: changed `ELF_START_ADDR` from `0x08048000` to `0x00400000` (our user virtual address base)
- `config.h`: target i386, paths for `/lib` and `/include`, `CONFIG_TCC_SEMLOCK=0` (no pthread/sem)
- `tccstubs.c` (new): replaces `tccrun.c` and `tcctools.c` (we don't need `-run` or `-ar` modes), and provides stubs for `dlopen`/`dlsym`/`dlerror`/`dlclose`/`gen_makedeps`/`tcc_set_num_callers`

# POSIX Sysroot

yw5os provides POSIX-compatible headers in `sysroot/include/` that map standard C library names (`stdio.h`, `stdlib.h`, `string.h`, etc.) to the yw5os user library. These headers allow C programs written against the standard library to compile against our `ulib`.
