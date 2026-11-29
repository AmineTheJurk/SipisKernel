/* Loader for static 32-bit x86 ELF executables */
#include "elf.h"
#include "kernel.h"

static int overlaps(uint32_t a, uint32_t aend, uint32_t b, uint32_t bend)
{
    return a < bend && b < aend;
}

const char *elf_load(const void *image, uint32_t size, struct elf_range allowed,
                     const struct elf_range *reserved, int nreserved,
                     uint32_t *entry)
{
    const uint8_t *base = image;
    struct elf32_header eh;

    if (size < sizeof(eh))
        return "file too small";
    memcpy(&eh, base, sizeof(eh));
    if (memcmp(eh.ident, "\x7f" "ELF", 4))
        return "not an ELF file";
    if (eh.ident[4] != 1 || eh.ident[5] != 1 || eh.machine != ELF_EM_386)
        return "not a 32-bit x86 binary";
    if (eh.type != ELF_ET_EXEC)
        return "not a static executable";
    if (eh.phentsize != sizeof(struct elf32_phdr) || eh.phoff > size ||
        eh.phnum > (size - eh.phoff) / sizeof(struct elf32_phdr))
        return "bad program header table";

    /* First pass validates everything, so a bad file changes no memory. */
    for (int pass = 0; pass < 2; pass++) {
        int entry_ok = 0;
        for (int i = 0; i < eh.phnum; i++) {
            struct elf32_phdr ph;
            memcpy(&ph, base + eh.phoff + i * sizeof(ph), sizeof(ph));
            if (ph.type != ELF_PT_LOAD || ph.memsz == 0)
                continue;
            if (pass == 0) {
                if (ph.filesz > ph.memsz || ph.offset > size || ph.filesz > size - ph.offset)
                    return "segment outside the file";
                if (ph.vaddr < allowed.start || ph.vaddr > allowed.end ||
                    ph.memsz > allowed.end - ph.vaddr)
                    return "segment outside the program area";
                for (int r = 0; r < nreserved; r++)
                    if (overlaps(ph.vaddr, ph.vaddr + ph.memsz, reserved[r].start, reserved[r].end))
                        return "segment overlaps boot data";
                if (eh.entry >= ph.vaddr && eh.entry - ph.vaddr < ph.memsz)
                    entry_ok = 1;
            } else {
                uint8_t *dst = (uint8_t *)(uintptr_t)ph.vaddr;
                memcpy(dst, base + ph.offset, ph.filesz);
                memset(dst + ph.filesz, 0, ph.memsz - ph.filesz);
            }
        }
        if (pass == 0 && !entry_ok)
            return "entry point not in a loaded segment";
    }

    *entry = eh.entry;
    return NULL;
}
