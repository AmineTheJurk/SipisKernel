/* The root filesystem: inodes, directories, permissions and device nodes,
 * all in memory. */
#include "vfs.h"
#ifdef VFS_HOST
#include <string.h>
#else
#include "kernel.h"
#endif

#define NINODES   192
#define NDENTS    384
#define NBLOCKS   256
#define BLOCKSIZE 1024
#define NDIRECT   12            /* a file holds at most 12 KiB */

enum { DEV_NULL = 1, DEV_ZERO };

struct inode {
    uint8_t used, type, dev;
    uint16_t mode, uid, gid;
    uint32_t size;
    int16_t blocks[NDIRECT];    /* -1: none */
};

struct dent {
    uint8_t used;
    uint16_t dir, ino;
    char name[VFS_NAME_MAX + 1];
};

static struct inode inodes[NINODES];
static struct dent dents[NDENTS];
static uint8_t blockmap[NBLOCKS];
static uint8_t data[NBLOCKS][BLOCKSIZE];
static int ready;

#define ROOT 1                  /* inode 0 is never used */

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }

static void init_state(void)
{
    if (ready)
        return;
    ready = 1;
    memset(inodes, 0, sizeof(inodes));
    memset(dents, 0, sizeof(dents));
    memset(blockmap, 0, sizeof(blockmap));
    inodes[ROOT] = (struct inode){ .used = 1, .type = V_DIR, .mode = 0755 };
    for (int j = 0; j < NDIRECT; j++)
        inodes[ROOT].blocks[j] = -1;
}

void *ramfs_state(void) { init_state(); return inodes; }

static int new_inode(uint8_t type, uint16_t mode)
{
    for (int i = 2; i < NINODES; i++)
        if (!inodes[i].used) {
            inodes[i] = (struct inode){ .used = 1, .type = type, .mode = mode };
            for (int j = 0; j < NDIRECT; j++)
                inodes[i].blocks[j] = -1;
            return i;
        }
    return VE_NOSPC;
}

static void free_blocks(struct inode *n, int from)
{
    for (int j = from; j < NDIRECT; j++)
        if (n->blocks[j] >= 0) {
            blockmap[n->blocks[j]] = 0;
            n->blocks[j] = -1;
        }
}

static int find_child(int dir, const char *name, int len)
{
    for (int i = 0; i < NDENTS; i++)
        if (dents[i].used && dents[i].dir == dir &&
            (int)slen(dents[i].name) == len && !memcmp(dents[i].name, name, len))
            return i;
    return -1;
}

/* Walks to the parent directory of path. The last component goes to *leaf. */
static int walk_parent(const char *path, int *parent, const char **leaf)
{
    int cur = ROOT;
    const char *p = path;
    for (;;) {
        while (*p == '/')
            p++;
        const char *s = p;
        while (*p && *p != '/')
            p++;
        int len = p - s;
        const char *q = p;
        while (*q == '/')
            q++;
        if (!*q) {                          /* s..p is the last component */
            *parent = cur;
            *leaf = s;
            return len;
        }
        int d = find_child(cur, s, len);
        if (d < 0)
            return VE_NOENT;
        if (inodes[dents[d].ino].type != V_DIR)
            return VE_NOTDIR;
        cur = dents[d].ino;
    }
}

static int lookup(const char *path)
{
    int parent;
    const char *leaf;
    int len = walk_parent(path, &parent, &leaf);
    if (len < 0)
        return len;
    if (len == 0)
        return parent;                      /* "/" */
    int d = find_child(parent, leaf, len);
    return d < 0 ? VE_NOENT : dents[d].ino;
}

static int ram_stat(void *fs, const char *path, struct vstat *st)
{
    (void)fs;
    int i = lookup(path);
    if (i < 0)
        return i;
    st->type = inodes[i].type;
    st->mode = inodes[i].mode;
    st->uid = inodes[i].uid;
    st->gid = inodes[i].gid;
    st->size = inodes[i].size;
    st->ino = i;
    return 0;
}

static int ram_read(void *fs, const char *path, uint32_t off, void *buf, uint32_t n)
{
    (void)fs;
    int i = lookup(path);
    if (i < 0)
        return i;
    struct inode *in = &inodes[i];
    if (in->type == V_DIR)
        return VE_ISDIR;
    if (in->type == V_CHR) {
        if (in->dev == DEV_ZERO)
            memset(buf, 0, n);
        else
            n = 0;
        return n;
    }
    if (off >= in->size)
        return 0;
    if (n > in->size - off)
        n = in->size - off;
    for (uint32_t done = 0; done < n;) {
        uint32_t pos = off + done, b = pos / BLOCKSIZE, o = pos % BLOCKSIZE;
        uint32_t chunk = BLOCKSIZE - o;
        if (chunk > n - done)
            chunk = n - done;
        if (in->blocks[b] >= 0)
            memcpy((uint8_t *)buf + done, data[in->blocks[b]] + o, chunk);
        else
            memset((uint8_t *)buf + done, 0, chunk);      /* hole */
        done += chunk;
    }
    return n;
}

static int alloc_block(void)
{
    for (int b = 0; b < NBLOCKS; b++)
        if (!blockmap[b]) {
            blockmap[b] = 1;
            memset(data[b], 0, BLOCKSIZE);
            return b;
        }
    return VE_NOSPC;
}

static int ram_write(void *fs, const char *path, uint32_t off, const void *buf, uint32_t n)
{
    (void)fs;
    int i = lookup(path);
    if (i < 0)
        return i;
    struct inode *in = &inodes[i];
    if (in->type == V_DIR)
        return VE_ISDIR;
    if (in->type == V_CHR)
        return n;                           /* /dev/null and /dev/zero swallow it */
    if (off > NDIRECT * BLOCKSIZE || n > NDIRECT * BLOCKSIZE - off)
        return VE_NOSPC;
    uint32_t done = 0;
    int err = 0;
    while (done < n) {
        uint32_t pos = off + done, b = pos / BLOCKSIZE, o = pos % BLOCKSIZE;
        uint32_t chunk = BLOCKSIZE - o;
        if (chunk > n - done)
            chunk = n - done;
        if (in->blocks[b] < 0) {
            int nb = alloc_block();
            if (nb < 0) {
                err = nb;
                break;
            }
            in->blocks[b] = nb;
        }
        memcpy(data[in->blocks[b]] + o, (const uint8_t *)buf + done, chunk);
        done += chunk;
        if (pos + chunk > in->size)
            in->size = pos + chunk;
    }
    return done ? (int)done : err;
}

static int ram_truncate(void *fs, const char *path, uint32_t size)
{
    (void)fs;
    int i = lookup(path);
    if (i < 0)
        return i;
    struct inode *in = &inodes[i];
    if (in->type != V_REG)
        return in->type == V_DIR ? VE_ISDIR : VE_INVAL;
    if (size > NDIRECT * BLOCKSIZE)
        return VE_NOSPC;
    if (size < in->size) {
        free_blocks(in, (size + BLOCKSIZE - 1) / BLOCKSIZE);
        uint32_t o = size % BLOCKSIZE;      /* clear the rest of the last block */
        if (o && in->blocks[size / BLOCKSIZE] >= 0)
            memset(data[in->blocks[size / BLOCKSIZE]] + o, 0, BLOCKSIZE - o);
    }
    in->size = size;
    return 0;
}

static int ram_readdir(void *fs, const char *path, uint32_t index, struct vdirent *out)
{
    (void)fs;
    int i = lookup(path);
    if (i < 0)
        return i;
    if (inodes[i].type != V_DIR)
        return VE_NOTDIR;
    uint32_t seen = 0;
    for (int d = 0; d < NDENTS; d++)
        if (dents[d].used && dents[d].dir == i && seen++ == index) {
            memcpy(out->name, dents[d].name, VFS_NAME_MAX + 1);
            out->type = inodes[dents[d].ino].type;
            return 1;
        }
    return 0;
}

static int make(const char *path, uint8_t type, uint16_t mode, uint8_t dev)
{
    int parent;
    const char *leaf;
    int len = walk_parent(path, &parent, &leaf);
    if (len < 0)
        return len;
    if (len == 0)
        return VE_EXIST;
    if (len > VFS_NAME_MAX)
        return VE_NAMETOOLONG;
    if (inodes[parent].type != V_DIR)
        return VE_NOTDIR;
    if (find_child(parent, leaf, len) >= 0)
        return VE_EXIST;
    int slot = -1;
    for (int d = 0; d < NDENTS; d++)
        if (!dents[d].used) {
            slot = d;
            break;
        }
    if (slot < 0)
        return VE_NOSPC;
    int ino = new_inode(type, mode);
    if (ino < 0)
        return ino;
    inodes[ino].dev = dev;
    dents[slot].used = 1;
    dents[slot].dir = parent;
    dents[slot].ino = ino;
    memcpy(dents[slot].name, leaf, len);
    dents[slot].name[len] = 0;
    return 0;
}

static int ram_create(void *fs, const char *path, uint16_t mode)
{
    (void)fs;
    return make(path, V_REG, mode & 07777, 0);
}

static int ram_mkdir(void *fs, const char *path, uint16_t mode)
{
    (void)fs;
    return make(path, V_DIR, mode & 07777, 0);
}

static int ram_unlink(void *fs, const char *path)
{
    (void)fs;
    int parent;
    const char *leaf;
    int len = walk_parent(path, &parent, &leaf);
    if (len < 0)
        return len;
    int d = len ? find_child(parent, leaf, len) : -1;
    if (d < 0)
        return VE_NOENT;
    int ino = dents[d].ino;
    if (inodes[ino].type == V_DIR)
        for (int k = 0; k < NDENTS; k++)
            if (dents[k].used && dents[k].dir == ino)
                return VE_NOTEMPTY;
    free_blocks(&inodes[ino], 0);
    inodes[ino].used = 0;
    dents[d].used = 0;
    return 0;
}

static int ram_chmod(void *fs, const char *path, uint16_t mode)
{
    (void)fs;
    int i = lookup(path);
    if (i < 0)
        return i;
    inodes[i].mode = mode & 07777;
    return 0;
}

const struct fs_ops ramfs_ops = {
    "ramfs", ram_stat, ram_read, ram_write, ram_truncate, ram_readdir,
    ram_create, ram_mkdir, ram_unlink, ram_chmod
};

static void put(const char *path, const char *text, uint16_t mode)
{
    ram_create(0, path, mode);
    ram_write(0, path, 0, text, slen(text));
}

static void node(const char *path, uint8_t dev)
{
    make(path, V_CHR, 0666, dev);
}

void ramfs_populate(const char *os_name)
{
    static const char *const dirs[] = {
        "/bin", "/dev", "/etc", "/home", "/home/user", "/mnt", "/root", "/tmp", "/usr",
        "/usr/bin", "/var", "/var/log"
    };
    char text[160];
    int n;

    for (unsigned i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
        ram_mkdir(0, dirs[i], 0755);
    ram_chmod(0, "/root", 0700);
    ram_chmod(0, "/tmp", 01777);
    node("/dev/null", DEV_NULL);
    node("/dev/zero", DEV_ZERO);

    put("/etc/hostname", "sipis\n", 0644);
    put("/etc/passwd", "root:x:0:0:root:/root:/bin/sh\nuser:x:1000:1000:user:/home/user:/bin/sh\n", 0644);
    put("/etc/group", "root:x:0:\nusers:x:100:user\n", 0644);
    put("/etc/shadow", "root:*:0:0:99999:7:::\n", 0600);
    n = 0;
    memcpy(text, "NAME=", 5); n = 5;
    memcpy(text + n, os_name, slen(os_name)); n += slen(os_name);
    memcpy(text + n, "\nID=sipis\n", 11);
    put("/etc/os-release", text, 0644);
    put("/home/user/welcome.txt",
        "Welcome!\n\nThis is a Unix-style tree kept in memory: it is lost on reboot.\n"
        "A disk or image in ext2 (the Linux filesystem) can be read under /mnt.\n", 0644);
}
