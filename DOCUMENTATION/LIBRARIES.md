# Shared Library

## Overview

yw5os uses a single shared library (`/lib/libc.so`) containing the user-space C library -- printf, malloc, string functions, syscall stubs, stdio, setjmp/longjmp. Instead of linking a copy of this code into every program, each binary contains only its own code plus a small entry stub, and the kernel maps the shared library into every process at a fixed virtual address.

This reduces `/bin` from ~3 MiB to ~700 KiB on disk, and in RAM the library code exists as a single physical copy shared across all running processes.

## How it works

### Build time

1. The library objects (`ulib.o`, `stdio.o`, `usys.o`, `setjmp.o`) are linked into `user/libc.so` at fixed VA `0x00300000` using `user/libc.ld`.

2. `llvm-nm` extracts every symbol address from the library and writes them into `user/libc_syms.ld`:
   ```
   printf = 0x003004a2;
   malloc = 0x00300812;
   exit = 0x00303080;
   ...
   ```

3. Each user program is linked with just `entry.o` (the C runtime `_start`) and its own `.o` file, plus the symbol script. The linker resolves library calls (like `call printf`) to the fixed addresses in `libc_syms.ld` -- generating direct `call` instructions with known targets. No function pointers, no indirection.

### At runtime (kernel)

On the first `exec`, the kernel reads `/lib/libc.so` from disk and:
- Copies the **text segment** (code + rodata, ~16 KiB) into permanent physical pages that are never freed
- Saves the **data+BSS segment** (~4 KiB) as a clean template

On every subsequent `exec`, the kernel:
- Maps the same text physical pages at `0x300000` (read-only, shared)
- Allocates a fresh data+BSS page, copies from the template (read-write, per-process)

This happens in `kernel/shlib.c`, called from `sys_exec` after the user binary's ELF segments are loaded.

### Process memory layout

```
0x00300000  ┌─────────────────────────┐
            │ libc.so text (shared)   │  ~16 KiB, read-only
            │ code + rodata           │  same physical pages for all procs
0x00304000  ├─────────────────────────┤
            │ libc.so data+BSS        │  ~4 KiB, read-write
            │ (per-process copy)      │  malloc state, errno, stdio, etc.
0x00305000  ├─────────────────────────┤
            │ (unmapped)              │
0x00400000  ├─────────────────────────┤
            │ Program text            │  app code + entry.o
            │ Program data+BSS        │  app globals
            │ Heap (grows via sbrk)   │
            │ Stack (2 pages)         │
            └─────────────────────────┘
```

## Size impact

| | Before | After |
|---|---|---|
| `/bin` total | ~3,000 KiB | ~700 KiB |
| `/lib/libc.so` | -- | ~66 KiB |
| RAM per process (library) | ~16 KiB (private copy) | ~4 KiB (data only; text shared) |
| 5 processes library RAM | ~80 KiB | ~20 KiB (16 shared + 4x1 data) |

A trivial program like `echo` goes from ~16 KiB of text to ~186 bytes.

## Adding new library functions

1. Add the function to `user/ulib.c` (or `stdio.c`, `usys.S`, etc.) and declare it in `user/ulib.h`
2. Rebuild -- `make` regenerates `libc.so` and `libc_syms.ld` automatically
3. All programs pick up the new symbol on their next link

The symbol table is regenerated from scratch on every build, so there's no manual table to maintain.

## Limitations

- **Fixed address**: the library is always at VA `0x300000`. No ASLR, no relocation. Programs compiled against one build of libc.so expect symbols at specific addresses -- if the library changes, programs must be relinked.

- **Single library**: there's currently only one shared library. Additional shared libraries (e.g., a separate `libnet.so`) would need their own fixed VA range and a second symbol script.

- **TCC**: the on-target C compiler is built separately via `build-tcc.sh` and is still statically linked. It would need its own rebuild to use the shared library.

- **No dlopen/dlsym**: there's no runtime symbol resolution. All linking is at build time via the symbol script. Adding `dlopen` would require a runtime linker and symbol lookup table.

## Files

| File | Purpose |
|---|---|
| `user/libc.ld` | Linker script placing the library at VA 0x300000 |
| `user/libc.so` | Built shared library ELF (generated) |
| `user/libc_syms.ld` | Symbol address definitions (generated) |
| `kernel/shlib.c` | Kernel loader: reads ELF, caches text pages, maps per-process |
| `kernel/vm.c` | `is_kalloc_pa` skips shared text pages so freevm doesn't free them |
