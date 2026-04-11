# Project Structure

```
yw5os/
  kernel/           Kernel source and headers
    include/         Kernel headers (types.h, fs.h, proc.h, elf.h, ...)
    kernel.c         Entry point
    boot.S           i386 startup assembly (multiboot1 entry)
    vectors.S        IDT vector stubs (CPU exceptions, IRQs, syscall)
    ...
  user/              User-space programs and library
    ulib.h           User C library header
    ulib.c           User C library
    stdio.c          FILE* buffered I/O layer
    setjmp.S         setjmp/longjmp (i386 assembly)
    usys.S           Syscall stubs
    sh.c             Shell
    init.c           Init process
    ...
  tests/             Test source files and scripts (embedded in /tests on disk)
  sysroot/           POSIX-compatible headers for cross-compilation
    include/         Standard C headers (stdio.h, stdlib.h, ...)
  mkfs.c             Host tool to build filesystem image
  build-tcc.sh       Script to cross-compile TCC for yw5os
  runtests.sh        Automated test runner
  Makefile
```
