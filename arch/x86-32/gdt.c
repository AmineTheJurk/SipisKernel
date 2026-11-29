/* Flat 4 GiB code and data segments */
#include <stdint.h>
#include "kernel.h"

static const uint64_t gdt[] = {
    0x0000000000000000ULL,      /* null */
    0x00CF9A000000FFFFULL,      /* 0x08: ring 0 code */
    0x00CF92000000FFFFULL,      /* 0x10: ring 0 data */
};

void gdt_init(void)
{
    struct { uint16_t limit; uint32_t base; } __attribute__((packed)) gdtr = {
        sizeof(gdt) - 1, (uint32_t)gdt
    };

    __asm__ volatile(
        "lgdt %0\n\t"
        "ljmp $0x08, $1f\n"
        "1:\n\t"
        "movw $0x10, %%ax\n\t"
        "movw %%ax, %%ds\n\t"
        "movw %%ax, %%es\n\t"
        "movw %%ax, %%fs\n\t"
        "movw %%ax, %%gs\n\t"
        "movw %%ax, %%ss\n"
        : : "m"(gdtr) : "eax", "memory");
}
