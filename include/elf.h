#pragma once
#include <stdint.h>

struct elf32_header {
    uint8_t ident[16];
    uint16_t type, machine;
    uint32_t version, entry, phoff, shoff, flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};

struct elf32_phdr {
    uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align;
};

#define ELF_ET_EXEC 2
#define ELF_EM_386  3
#define ELF_PT_LOAD 1

struct elf_range { uint32_t start, end; };

/* Load a static ELF32 executable. Segments must lie inside `allowed` and must
 * not touch any `reserved` range. Returns NULL on success, else the reason. */
const char *elf_load(const void *image, uint32_t size, struct elf_range allowed,
                     const struct elf_range *reserved, int nreserved,
                     uint32_t *entry);
