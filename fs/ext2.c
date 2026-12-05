/* Read-only ext2, the classic Linux filesystem (1-4 KiB blocks, no extents). */
#include "vfs.h"
#ifdef VFS_HOST
#include <string.h>
#else
#include "kernel.h"
#endif

#define MAGIC        0xEF53
#define ROOT_INO     2
#define MAX_BLOCK    4096
#define INCOMPAT_OK  0x0002         /* directory entries carry a file type */

struct ext2 {
    struct blkdev dev;
    uint32_t block_size, inodes_per_group, inode_size, first_data_block;
    uint32_t blocks_count, ptrs;    /* block numbers per indirect block */
};

struct inode {
    uint16_t mode, uid, gid;
    uint32_t size, flags;
    uint32_t block[15];
};

static struct ext2 fs0;
static uint8_t scratch[MAX_BLOCK], dirbuf[MAX_BLOCK], indbuf[3][MAX_BLOCK];

static uint16_t rd16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }

/* Reads `len` bytes at byte offset `off` of the filesystem. */
static int read_bytes(const struct ext2 *e, uint64_t off, void *out, uint32_t len)
{
    uint8_t sec[512];
    uint8_t *dst = out;
    while (len) {
        uint64_t abs = off + (uint64_t)e->dev.start * 512;
        uint32_t s = abs / 512, o = abs % 512, chunk = 512 - o;
        if (chunk > len)
            chunk = len;
        if (s >= e->dev.sectors || e->dev.read(e->dev.ctx, s, 1, sec))
            return VE_IO;
        memcpy(dst, sec + o, chunk);
        dst += chunk;
        off += chunk;
        len -= chunk;
    }
    return 0;
}

static int read_block(const struct ext2 *e, uint32_t blk, void *out)
{
    if (blk >= e->blocks_count)
        return VE_IO;
    return read_bytes(e, (uint64_t)blk * e->block_size, out, e->block_size);
}

static int parse_super(const struct blkdev *dev, struct ext2 *e)
{
    uint8_t sb[1024];
    struct ext2 t = { .dev = *dev };
    t.block_size = 1024;
    if (read_bytes(&t, 1024, sb, 1024) || rd16(sb + 56) != MAGIC)
        return VE_INVAL;
    uint32_t log = rd32(sb + 24);
    if (log > 2)
        return VE_INVAL;                    /* blocks over 4 KiB */
    e->dev = *dev;
    e->block_size = 1024u << log;
    e->blocks_count = rd32(sb + 4);
    e->first_data_block = rd32(sb + 20);
    e->inodes_per_group = rd32(sb + 40);
    e->inode_size = rd32(sb + 76) == 0 ? 128 : rd16(sb + 88);
    e->ptrs = e->block_size / 4;
    if (!e->inodes_per_group || e->inode_size < 128 || e->inode_size > e->block_size)
        return VE_INVAL;
    if (rd32(sb + 76) != 0 && (rd32(sb + 96) & ~INCOMPAT_OK))
        return VE_INVAL;                    /* journal, extents, 64-bit, ... */
    return 0;
}

int ext2_probe(const struct blkdev *dev)
{
    struct ext2 e;
    return parse_super(dev, &e) == 0;
}

int ext2_mount(const struct blkdev *dev, void **fs_out)
{
    int r = parse_super(dev, &fs0);
    if (r)
        return r;
    *fs_out = &fs0;
    return 0;
}

uint32_t ext2_size_mib(const void *fs)
{
    const struct ext2 *e = fs;
    return (uint32_t)(((uint64_t)e->blocks_count * e->block_size) >> 20);
}

static int read_inode(const struct ext2 *e, uint32_t ino, struct inode *in)
{
    uint8_t gd[32], raw[128];
    if (!ino)
        return VE_NOENT;
    uint32_t group = (ino - 1) / e->inodes_per_group, idx = (ino - 1) % e->inodes_per_group;
    uint64_t gdt = (uint64_t)(e->first_data_block + 1) * e->block_size;
    int r = read_bytes(e, gdt + group * 32, gd, 32);
    if (r)
        return r;
    uint64_t at = (uint64_t)rd32(gd + 8) * e->block_size + (uint64_t)idx * e->inode_size;
    r = read_bytes(e, at, raw, 128);
    if (r)
        return r;
    in->mode = rd16(raw);
    in->uid = rd16(raw + 2);
    in->size = rd32(raw + 4);
    in->gid = rd16(raw + 24);
    in->flags = rd32(raw + 32);
    for (int i = 0; i < 15; i++)
        in->block[i] = rd32(raw + 40 + 4 * i);
    if (in->flags & 0x80000)
        return VE_INVAL;                    /* extents */
    return 0;
}

/* Maps file block n to a disk block, through `level` layers of indirection. */
static int indirect(const struct ext2 *e, uint32_t blk, uint32_t n, int level, uint32_t *out)
{
    if (!blk) {
        *out = 0;
        return 0;
    }
    int r = read_block(e, blk, indbuf[level - 1]);
    if (r)
        return r;
    uint32_t span = 1;
    for (int i = 1; i < level; i++)
        span *= e->ptrs;
    uint32_t next = rd32(indbuf[level - 1] + 4 * (n / span));
    if (level == 1) {
        *out = next;
        return 0;
    }
    return indirect(e, next, n % span, level - 1, out);
}

static int bmap(const struct ext2 *e, const struct inode *in, uint32_t n, uint32_t *out)
{
    uint32_t p = e->ptrs;
    if (n < 12) {
        *out = in->block[n];
        return 0;
    }
    n -= 12;
    if (n < p)
        return indirect(e, in->block[12], n, 1, out);
    n -= p;
    if (n < p * p)
        return indirect(e, in->block[13], n, 2, out);
    n -= p * p;
    return indirect(e, in->block[14], n, 3, out);
}

static int read_file(const struct ext2 *e, const struct inode *in, uint32_t off, uint8_t *buf, uint32_t n)
{
    if (off >= in->size)
        return 0;
    if (n > in->size - off)
        n = in->size - off;
    uint32_t done = 0;
    while (done < n) {
        uint32_t pos = off + done, o = pos % e->block_size, chunk = e->block_size - o, blk;
        if (chunk > n - done)
            chunk = n - done;
        int r = bmap(e, in, pos / e->block_size, &blk);
        if (r)
            return r;
        if (!blk) {
            memset(buf + done, 0, chunk);   /* sparse hole */
        } else {
            r = read_block(e, blk, scratch);
            if (r)
                return r;
            memcpy(buf + done, scratch + o, chunk);
        }
        done += chunk;
    }
    return n;
}

static uint8_t type_of(uint16_t mode)
{
    switch (mode & 0xF000) {
    case 0x8000: return V_REG;
    case 0x4000: return V_DIR;
    case 0xA000: return V_LNK;
    }
    return V_CHR;                           /* devices, pipes, sockets */
}

static int dir_entry(const struct ext2 *e, const struct inode *dir, uint32_t index,
                     const char *name, int namelen, uint32_t *ino, char *out, uint8_t *ftype)
{
    uint32_t seen = 0;
    for (uint32_t off = 0; off < dir->size; off += e->block_size) {
        uint32_t blk;
        int r = bmap(e, dir, off / e->block_size, &blk);
        if (r)
            return r;
        if (!blk)
            continue;
        r = read_block(e, blk, dirbuf);
        if (r)
            return r;
        for (uint32_t p = 0; p + 8 <= e->block_size;) {
            uint32_t i = rd32(dirbuf + p), rec = rd16(dirbuf + p + 4), nl = dirbuf[p + 6];
            if (rec < 8 || rec % 4 || p + rec > e->block_size || nl + 8 > rec)
                return VE_IO;
            const char *nm = (const char *)dirbuf + p + 8;
            int skip = i == 0 || (nl == 1 && nm[0] == '.') || (nl == 2 && nm[0] == '.' && nm[1] == '.');
            if (!skip) {
                if (name ? ((int)nl == namelen && !memcmp(nm, name, nl)) : seen == index) {
                    *ino = i;
                    if (out) {
                        uint32_t c = nl > VFS_NAME_MAX ? VFS_NAME_MAX : nl;
                        memcpy(out, nm, c);
                        out[c] = 0;
                    }
                    *ftype = dirbuf[p + 7];
                    return 1;
                }
                seen++;
            }
            p += rec;
        }
    }
    return 0;
}

/* Finds the inode for a path, following symbolic links (up to 8 deep). */
static int lookup(const struct ext2 *e, const char *path, struct inode *in, int depth)
{
    char rest[VFS_PATH_MAX], target[VFS_PATH_MAX];
    uint32_t cur = ROOT_INO;
    int r = read_inode(e, cur, in);
    if (r)
        return r;
    if (slen(path) >= VFS_PATH_MAX)
        return VE_NAMETOOLONG;
    memcpy(rest, path, slen(path) + 1);
    const char *p = rest;
    for (;;) {
        while (*p == '/')
            p++;
        if (!*p)
            return 0;
        const char *s = p;
        while (*p && *p != '/')
            p++;
        if ((in->mode & 0xF000) != 0x4000)
            return VE_NOTDIR;
        uint32_t ino;
        uint8_t ft;
        r = dir_entry(e, in, 0, s, p - s, &ino, 0, &ft);
        if (r < 0)
            return r;
        if (!r)
            return VE_NOENT;
        r = read_inode(e, ino, in);
        if (r)
            return r;
        if ((in->mode & 0xF000) == 0xA000) {
            if (depth >= 8 || in->size >= VFS_PATH_MAX)
                return VE_INVAL;
            if (in->size < 60) {
                memcpy(target, in->block, in->size);
            } else {
                r = read_file(e, in, 0, (uint8_t *)target, in->size);
                if (r < 0)
                    return r;
            }
            target[in->size] = 0;
            /* target + the rest of the path, from the directory we were in */
            char joined[VFS_PATH_MAX];
            int tl = slen(target), rl = slen(p);
            if (tl + rl + 2 >= VFS_PATH_MAX)
                return VE_NAMETOOLONG;
            if (target[0] != '/') {
                /* relative links: only supported at the top level here */
                joined[0] = '/';
                memcpy(joined + 1, target, tl);
                tl++;
            } else {
                memcpy(joined, target, tl);
            }
            memcpy(joined + tl, p, rl + 1);
            return lookup(e, joined, in, depth + 1);
        }
    }
}

static int x_stat(void *fs, const char *path, struct vstat *st)
{
    struct inode in;
    int r = lookup(fs, path, &in, 0);
    if (r)
        return r;
    st->type = type_of(in.mode);
    st->mode = in.mode & 07777;
    st->uid = in.uid;
    st->gid = in.gid;
    st->size = in.size;
    st->ino = 0;
    return 0;
}

static int x_read(void *fs, const char *path, uint32_t off, void *buf, uint32_t n)
{
    struct inode in;
    int r = lookup(fs, path, &in, 0);
    if (r)
        return r;
    if (type_of(in.mode) == V_DIR)
        return VE_ISDIR;
    return read_file(fs, &in, off, buf, n);
}

static int x_readdir(void *fs, const char *path, uint32_t index, struct vdirent *out)
{
    struct inode in;
    uint32_t ino;
    uint8_t ft;
    int r = lookup(fs, path, &in, 0);
    if (r)
        return r;
    if (type_of(in.mode) != V_DIR)
        return VE_NOTDIR;
    r = dir_entry(fs, &in, index, 0, 0, &ino, out->name, &ft);
    if (r != 1)
        return r;
    static const uint8_t types[] = { 0, V_REG, V_DIR, V_CHR, V_CHR, V_CHR, V_CHR, V_LNK };
    if (ft && ft < 8) {
        out->type = types[ft];
    } else {
        struct inode child;
        out->type = read_inode(fs, ino, &child) ? V_REG : type_of(child.mode);
    }
    return 1;
}

const struct fs_ops ext2_ops = { "ext2", x_stat, x_read, 0, 0, x_readdir, 0, 0, 0, 0 };
