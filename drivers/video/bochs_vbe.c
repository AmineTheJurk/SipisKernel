/* Bochs "dispi" video adapter, as emulated by QEMU, Bochs and VirtualBox */
#include "drivers.h"
#include "io.h"

#define VBE_INDEX 0x1CE
#define VBE_DATA  0x1CF

static uint32_t pci_read(uint32_t bus, uint32_t dev, uint32_t reg)
{
    outl(0xCF8, 0x80000000u | (bus << 16) | (dev << 11) | reg);
    return inl(0xCFC);
}

static uint32_t find_lfb(void)
{
    for (uint32_t bus = 0; bus < 256; bus++)
        for (uint32_t dev = 0; dev < 32; dev++) {
            uint32_t id = pci_read(bus, dev, 0);
            if (id == 0x11111234 || id == 0xBEEF80EE)   /* device:vendor */
                return pci_read(bus, dev, 0x10) & ~0xFu; /* BAR0 */
        }
    return 0;
}

static void vbe_write(uint16_t index, uint16_t value)
{
    outw(VBE_INDEX, index);
    outw(VBE_DATA, value);
}

int bochs_vbe_init(uint32_t width, uint32_t height)
{
    outw(VBE_INDEX, 0);
    uint16_t id = inw(VBE_DATA);
    if (id < 0xB0C0 || id > 0xB0C5)
        return -1;
    uint32_t lfb = find_lfb();
    if (!lfb)
        return -1;

    vbe_write(4, 0);            /* disable while changing mode */
    vbe_write(1, width);
    vbe_write(2, height);
    vbe_write(3, 32);
    vbe_write(4, 0x41);         /* enabled, linear framebuffer */

    return fb_setup((void *)lfb, width, height, width * 4, 32);
}
