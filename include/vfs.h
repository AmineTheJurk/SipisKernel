#pragma once
/* A small Unix-style virtual filesystem: one tree rooted at "/", with other
 * filesystems mounted on directories of it. Paths are absolute. */
#include <stddef.h>
#include <stdint.h>

enum { V_REG = 1, V_DIR, V_CHR, V_LNK };

/* Negative results */
enum {
    VE_NOENT = -2, VE_EXIST = -3, VE_NOTDIR = -4, VE_ISDIR = -5, VE_ROFS = -6,
    VE_NOSPC = -7, VE_INVAL = -8, VE_NAMETOOLONG = -9, VE_NOTEMPTY = -10, VE_IO = -11
};

#define VFS_NAME_MAX 27
#define VFS_PATH_MAX 128

struct vstat {
    uint8_t type;
    uint16_t mode;              /* permission bits, e.g. 0755 */
    uint16_t uid, gid;
    uint32_t size, ino;
};

struct vdirent {
    char name[VFS_NAME_MAX + 1];
    uint8_t type;
};

/* A disk, in 512-byte sectors */
struct blkdev {
    int (*read)(void *ctx, uint32_t sector, uint32_t count, void *buf);   /* 0 on success */
    void *ctx;
    uint32_t sectors;
    uint32_t start;             /* first sector of the filesystem */
};

/* A filesystem driver; paths given to it are relative to its mount point and
 * start with "/". Unsupported operations may be NULL. */
struct fs_ops {
    const char *name;
    int (*stat)(void *fs, const char *path, struct vstat *st);
    int (*read)(void *fs, const char *path, uint32_t off, void *buf, uint32_t n);   /* bytes read */
    int (*write)(void *fs, const char *path, uint32_t off, const void *buf, uint32_t n);
    int (*truncate)(void *fs, const char *path, uint32_t size);
    int (*readdir)(void *fs, const char *path, uint32_t index, struct vdirent *out); /* 1, 0 at the end */
    int (*create)(void *fs, const char *path, uint16_t mode);
    int (*mkdir)(void *fs, const char *path, uint16_t mode);
    int (*unlink)(void *fs, const char *path);           /* file or empty directory */
    int (*chmod)(void *fs, const char *path, uint16_t mode);
};

extern const struct fs_ops ramfs_ops;
extern const struct fs_ops ext2_ops;

/* Mounts the in-memory root and fills it: /bin /dev /etc /home /mnt /tmp /usr /var */
void vfs_init(const char *os_name);
int vfs_mount(const char *where, const struct fs_ops *ops, void *fs);

int vfs_stat(const char *path, struct vstat *st);
int vfs_read(const char *path, uint32_t off, void *buf, uint32_t n);
int vfs_write(const char *path, uint32_t off, const void *buf, uint32_t n);
int vfs_truncate(const char *path, uint32_t size);
int vfs_readdir(const char *path, uint32_t index, struct vdirent *out);
int vfs_create(const char *path, uint16_t mode);
int vfs_mkdir(const char *path, uint16_t mode);
int vfs_unlink(const char *path);
int vfs_chmod(const char *path, uint16_t mode);
const char *vfs_mount_name(const char *path);        /* filesystem holding path */
const char *vfs_strerror(int err);

/* Shared with the drivers */
void *ramfs_state(void);
void ramfs_populate(const char *os_name);
int ext2_mount(const struct blkdev *dev, void **fs_out);   /* 0 on success; read only */
int ext2_probe(const struct blkdev *dev);                  /* 1 if a supported ext2 starts here */
uint32_t ext2_size_mib(const void *fs);

/* Boot glue (kernel/fs_boot.c) */
struct multiboot_info;
void fs_boot(const struct multiboot_info *mb, const char *os_name);
int fs_is_image(uint32_t start, uint32_t end);       /* is this boot module an ext2 image? */

/* Disks */
int blk_memory(struct blkdev *dev, const void *data, uint32_t bytes);
int blk_ata(struct blkdev *dev, int drive);                /* 0..3, 0 on success */
