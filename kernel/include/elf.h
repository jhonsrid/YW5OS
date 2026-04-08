#pragma once

#include "types.h"

/*
 * ELF32 definitions for i386
 */

#define ELF_MAGIC 0x464C457F  /* "\x7FELF" as little-endian uint32 */

/* ELF header */
struct elfhdr {
    uint32 magic;       /* Must be ELF_MAGIC */
    uint8  ident[12];   /* Remaining ident bytes */
    uint16 type;        /* 2 = ET_EXEC */
    uint16 machine;     /* 3 = EM_386 */
    uint32 version;
    uint32 entry;       /* Entry point virtual address */
    uint32 phoff;       /* Program header table offset */
    uint32 shoff;       /* Section header table offset */
    uint32 flags;
    uint16 ehsize;      /* ELF header size */
    uint16 phentsize;   /* Program header entry size */
    uint16 phnum;       /* Number of program headers */
    uint16 shentsize;
    uint16 shnum;
    uint16 shstrndx;
};

/* Program header */
struct proghdr {
    uint32 type;        /* 1 = PT_LOAD */
    uint32 off;         /* Offset in file */
    uint32 vaddr;       /* Virtual address */
    uint32 paddr;       /* Physical address */
    uint32 filesz;      /* Size in file */
    uint32 memsz;       /* Size in memory (may be > filesz for BSS) */
    uint32 flags;       /* PF_R=4, PF_W=2, PF_X=1 */
    uint32 align;
};

#define PT_LOAD  1
#define ELF_PROG_LOAD PT_LOAD
