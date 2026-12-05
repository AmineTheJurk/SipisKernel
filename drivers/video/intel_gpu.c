/*
 * Intel integrated graphics: adopt the screen mode the firmware or bootloader
 * left on pipe A, for SipisKernel. Written for this kernel, not ported code;
 * the register offsets were checked against OpenBSD's drm i915 headers
 * (sys/dev/pci/drm/i915/display/i9xx_plane_regs.h, skl_universal_plane_regs.h
 * and intel_display_regs.h), which are MIT licensed:
 *
 *   SPDX-License-Identifier: MIT
 *   Copyright (c) Intel Corporation
 *
 * It does not set modes, so it needs a mode to already be on. No 3D.
 */
#include "drivers.h"
#include "pcilite.h"

#define PIPEASRC  0x6001C
#define PIPEACONF 0x70008
#define PLANE_CTL 0x70180       /* DSPACNTR on older chips */
#define PLANE_STR 0x70188
#define PLANE_SRF 0x7019C

int intel_gpu_init(void)
{
    for (uint32_t bus = 0; bus < 256; bus++)
        for (uint32_t dev = 0; dev < 32; dev++) {
            if ((pcil_read(bus, dev, 0, 0) & 0xFFFF) == 0xFFFF)
                continue;
            uint32_t id = pcil_read(bus, dev, 0, 0);
            if ((id & 0xFFFF) != 0x8086 ||
                (pcil_read(bus, dev, 0, 0x08) >> 16) != 0x0300)
                continue;                       /* Intel, VGA class */
            uint32_t mmio = pcil_mem_bar(bus, dev, 0, 0);
            uint32_t aper = pcil_mem_bar(bus, dev, 0, 2);
            if (!mmio || !aper)
                continue;
            pcil_write(bus, dev, 0, 0x04, (pcil_read(bus, dev, 0, 0x04) & 0xFFFF) | 6);

#define R(o) (*(volatile uint32_t *)(uintptr_t)(mmio + (o)))
            uint32_t ctl = R(PLANE_CTL), src = R(PIPEASRC);
            uint32_t w = (src >> 16 & 0x1FFF) + 1, h = (src & 0x1FFF) + 1;
            if (!(R(PIPEACONF) >> 31) || !(ctl >> 31))
                continue;                       /* pipe or plane is off */
            if (ctl & (1u << 10))
                continue;                       /* tiled: not supported */
            /* 32 bits per pixel, either the older or the newer encoding */
            if ((ctl >> 26 & 0xF) != 6 && (ctl >> 26 & 0xF) != 7 &&
                (ctl >> 24 & 0xF) != 4)
                continue;
            uint32_t stride = R(PLANE_STR) & 0xFFFF;
            /* bytes on older chips, 64-byte units on newer ones */
            uint32_t pitch = stride >= w * 4 ? stride : stride * 64;
            if (pitch < w * 4)
                continue;
            uint32_t surf = R(PLANE_SRF) & ~0xFFFu;
            if (fb_setup((void *)(uintptr_t)(aper + surf), w, h, pitch, 32) == 0)
                return 0;
        }
    return -1;
}
