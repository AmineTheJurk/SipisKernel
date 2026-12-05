#pragma once
/* Tiny PCI config access for the video drivers (they work without ETH). */
#include <stdint.h>
#include "io.h"

static inline uint32_t pcil_read(uint32_t bus, uint32_t dev, uint32_t fn, uint32_t reg)
{
    outl(0xCF8, 0x80000000u | (bus << 16) | (dev << 11) | (fn << 8) | (reg & 0xFC));
    return inl(0xCFC);
}

static inline void pcil_write(uint32_t bus, uint32_t dev, uint32_t fn, uint32_t reg, uint32_t v)
{
    outl(0xCF8, 0x80000000u | (bus << 16) | (dev << 11) | (fn << 8) | (reg & 0xFC));
    outl(0xCFC, v);
}

/* Memory BAR below 4 GiB; 0 if it is I/O, unset or above 4 GiB. */
static inline uint32_t pcil_mem_bar(uint32_t b, uint32_t d, uint32_t f, int bar)
{
    uint32_t v = pcil_read(b, d, f, 0x10 + bar * 4);
    if (v & 1)
        return 0;
    if ((v & 6) == 4 && pcil_read(b, d, f, 0x14 + bar * 4))
        return 0;
    return v & ~0xFu;
}
