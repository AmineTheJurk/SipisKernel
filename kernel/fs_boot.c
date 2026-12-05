/* Mounts the root filesystem and looks for an ext2 disk to put under /mnt */
#include "kernel.h"
#include "multiboot.h"
#include "vfs.h"

#ifdef CONFIG_FS_EXT2
static struct blkdev disk;
#endif

#ifdef CONFIG_FS_EXT2
int fs_is_image(uint32_t start, uint32_t end)
{
    struct blkdev d;
    return blk_memory(&d, (const void *)start, end - start) == 0 && ext2_probe(&d);
}

static int mount_ext2(const char *what)
{
    void *fs;
    if (ext2_mount(&disk, &fs) || vfs_mount("/mnt", &ext2_ops, fs))
        return 0;
    console_write("FS: /mnt is ext2 (");
    console_dec(ext2_size_mib(fs));
    console_write(" MiB, read only) from ");
    console_write(what);
    console_write("\n");
    return 1;
}

#else
int fs_is_image(uint32_t start, uint32_t end)
{
    (void)start;
    (void)end;
    return 0;
}
#endif

#if defined(CONFIG_FS_EXT2) && defined(CONFIG_FS_ATA)
static int find_on_disk(int drive)
{
    uint8_t mbr[512];
    if (blk_ata(&disk, drive))
        return 0;
    if (ext2_probe(&disk))
        return mount_ext2("an ATA disk");
    /* try the four MBR partitions */
    if (disk.read(disk.ctx, 0, 1, mbr) || mbr[510] != 0x55 || mbr[511] != 0xAA)
        return 0;
    for (int i = 0; i < 4; i++) {
        const uint8_t *e = mbr + 446 + 16 * i;
        uint32_t lba = e[8] | e[9] << 8 | e[10] << 16 | (uint32_t)e[11] << 24;
        if (e[4] != 0x83 || !lba)
            continue;
        disk.start = lba;
        if (ext2_probe(&disk))
            return mount_ext2("an ATA partition");
    }
    return 0;
}
#endif

void fs_boot(const struct multiboot_info *mb, const char *os_name)
{
    vfs_init(os_name);
    console_write("FS: / is ramfs (a Unix-style tree kept in memory)\n");
#ifdef CONFIG_FS_EXT2
    if ((mb->flags & MB_INFO_MODS) && mb->mods_count && mb->mods_count <= 16) {
        const struct multiboot_module *m = (const struct multiboot_module *)mb->mods_addr;
        for (uint32_t i = 0; i < mb->mods_count; i++)
            if (fs_is_image(m[i].start, m[i].end)) {
                blk_memory(&disk, (const void *)m[i].start, m[i].end - m[i].start);
                if (mount_ext2("a boot module"))
                    return;
            }
    }
#ifdef CONFIG_FS_ATA
    for (int d = 0; d < 4; d++)
        if (find_on_disk(d))
            return;
#endif
    console_write("FS: no ext2 disk found for /mnt\n");
#else
    (void)mb;
#endif
}
