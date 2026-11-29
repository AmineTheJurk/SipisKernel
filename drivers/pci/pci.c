/* PCI configuration mechanism #1 */
#include "net.h"

static uint32_t address(const struct pci_dev *d, uint8_t reg)
{
    return 0x80000000u | (d->bus << 16) | (d->slot << 11) | (d->func << 8) | (reg & 0xFC);
}

uint32_t pci_read32(const struct pci_dev *d, uint8_t reg)
{
    outl(0xCF8, address(d, reg));
    return inl(0xCFC);
}

void pci_write32(const struct pci_dev *d, uint8_t reg, uint32_t v)
{
    outl(0xCF8, address(d, reg));
    outl(0xCFC, v);
}

int pci_next(struct pci_dev *d, uint32_t *cursor)
{
    while (*cursor < 256 * 32 * 8) {
        uint32_t c = (*cursor)++;
        d->bus = c >> 8;
        d->slot = (c >> 3) & 31;
        d->func = c & 7;
        uint32_t id = pci_read32(d, 0);
        if ((id & 0xFFFF) == 0xFFFF) {
            if (d->func == 0)
                *cursor += 7;
            continue;
        }
        if (d->func == 0 && !(pci_read32(d, 0x0C) & 0x00800000))
            *cursor += 7;           /* single-function device */
        d->vendor = id & 0xFFFF;
        d->device = id >> 16;
        d->revision = pci_read32(d, 0x08) & 0xFF;
        return 1;
    }
    return 0;
}

void pci_enable(const struct pci_dev *d)
{
    uint32_t cmd = pci_read32(d, 0x04) & 0xFFFF;    /* don't clear status bits */
    pci_write32(d, 0x04, cmd | 0x7);
}

uint32_t pci_io_bar(const struct pci_dev *d, int bar)
{
    uint32_t v = pci_read32(d, 0x10 + bar * 4);
    return (v & 1) ? (v & ~3u) : 0;
}

uint32_t pci_mem_bar(const struct pci_dev *d, int bar)
{
    uint32_t v = pci_read32(d, 0x10 + bar * 4);
    return (v & 1) ? 0 : (v & ~0xFu);
}
