/* Disks: a memory image (a boot module) and ATA hard disks (PIO) */
#include "vfs.h"
#ifdef VFS_HOST
#include <string.h>
#else
#include "kernel.h"
#include "io.h"
#endif

static int mem_read(void *ctx, uint32_t sector, uint32_t count, void *buf)
{
    memcpy(buf, (const uint8_t *)ctx + (uint64_t)sector * 512, count * 512);
    return 0;
}

int blk_memory(struct blkdev *dev, const void *data, uint32_t bytes)
{
    if (bytes < 2048)
        return -1;
    dev->read = mem_read;
    dev->ctx = (void *)data;
    dev->sectors = bytes / 512;
    dev->start = 0;
    return 0;
}

#ifndef VFS_HOST
#define DATA   0
#define COUNT  2
#define LBA0   3
#define LBA1   4
#define LBA2   5
#define DRIVE  6
#define CMD    7                    /* status when read */
#define BSY    0x80
#define DRQ    0x08
#define ERR    0x01
#define DF     0x20

struct ata { uint16_t base, ctl; uint8_t slave; };

static int wait(const struct ata *a, int want_drq)
{
    for (uint32_t i = 0; i < 1000000; i++) {
        uint8_t s = inb(a->base + CMD);
        if (s & BSY)
            continue;
        if (s & (ERR | DF))
            return -1;
        if (!want_drq || (s & DRQ))
            return 0;
    }
    return -1;
}

static void select_drive(const struct ata *a, uint32_t lba)
{
    outb(a->base + DRIVE, 0xE0 | (a->slave << 4) | ((lba >> 24) & 0x0F));
    for (int i = 0; i < 4; i++)
        inb(a->ctl);                /* 400 ns */
}

static int ata_read(void *ctx, uint32_t sector, uint32_t count, void *buf)
{
    const struct ata *a = ctx;
    uint16_t *w = buf;
    while (count) {
        uint32_t n = count > 128 ? 128 : count;
        select_drive(a, sector);
        if (wait(a, 0))
            return -1;
        outb(a->base + COUNT, n);
        outb(a->base + LBA0, sector);
        outb(a->base + LBA1, sector >> 8);
        outb(a->base + LBA2, sector >> 16);
        outb(a->base + CMD, 0x20);          /* read sectors */
        for (uint32_t s = 0; s < n; s++) {
            if (wait(a, 1))
                return -1;
            for (int i = 0; i < 256; i++)
                *w++ = inw(a->base + DATA);
        }
        sector += n;
        count -= n;
    }
    return 0;
}

int blk_ata(struct blkdev *dev, int drive)
{
    static struct ata disks[4];
    static const uint16_t base[2] = { 0x1F0, 0x170 }, ctl[2] = { 0x3F6, 0x376 };
    struct ata *a = &disks[drive & 3];
    uint16_t id[256];

    a->base = base[(drive >> 1) & 1];
    a->ctl = ctl[(drive >> 1) & 1];
    a->slave = drive & 1;
    if (inb(a->base + CMD) == 0xFF)
        return -1;                          /* no controller */
    select_drive(a, 0);
    outb(a->base + COUNT, 0);
    outb(a->base + LBA0, 0);
    outb(a->base + LBA1, 0);
    outb(a->base + LBA2, 0);
    outb(a->base + CMD, 0xEC);              /* identify */
    if (!inb(a->base + CMD))
        return -1;                          /* no drive */
    for (uint32_t i = 0; i < 1000000 && (inb(a->base + CMD) & BSY); i++)
        ;
    if (inb(a->base + LBA1) || inb(a->base + LBA2))
        return -1;                          /* ATAPI or SATA signature */
    if (wait(a, 1))
        return -1;
    for (int i = 0; i < 256; i++)
        id[i] = inw(a->base + DATA);
    dev->sectors = id[60] | (uint32_t)id[61] << 16;
    if (!dev->sectors)
        return -1;
    dev->read = ata_read;
    dev->ctx = a;
    dev->start = 0;
    return 0;
}
#endif
