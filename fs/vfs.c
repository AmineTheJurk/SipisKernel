/* Path handling and the mount table */
#include "vfs.h"
#ifdef VFS_HOST
#include <string.h>
#else
#include "kernel.h"
#endif

#define MAX_MOUNTS 8

struct mount {
    char path[VFS_PATH_MAX];
    int len;
    const struct fs_ops *ops;
    void *fs;
};

static struct mount mounts[MAX_MOUNTS];
static int nmounts;

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }

/* Cleans "a//b/./c/../d" into "/a/b/d". */
static int normalize(const char *in, char *out)
{
    int n = 0;
    if (!in || in[0] != '/')
        return VE_INVAL;
    out[0] = '/';
    out[1] = 0;
    n = 1;
    while (*in) {
        while (*in == '/')
            in++;
        if (!*in)
            break;
        const char *p = in;
        while (*in && *in != '/')
            in++;
        int len = in - p;
        if (len == 1 && p[0] == '.')
            continue;
        if (len == 2 && p[0] == '.' && p[1] == '.') {
            while (n > 1 && out[n - 1] != '/')
                n--;
            if (n > 1)
                n--;
            out[n] = 0;
            if (n == 0) { out[0] = '/'; out[1] = 0; n = 1; }
            continue;
        }
        if (len > VFS_NAME_MAX)
            return VE_NAMETOOLONG;
        if (n + len + 2 > VFS_PATH_MAX)
            return VE_NAMETOOLONG;
        if (n > 1)
            out[n++] = '/';
        memcpy(out + n, p, len);
        n += len;
        out[n] = 0;
    }
    return 0;
}

/* Finds the mount for a path and the path inside it. */
static int resolve(const char *path, struct mount **m, char *sub)
{
    char full[VFS_PATH_MAX];
    int r = normalize(path, full);
    if (r)
        return r;
    int flen = slen(full), best = -1;
    for (int i = 0; i < nmounts; i++) {
        int l = mounts[i].len;
        if (l == 1 || (flen >= l && !memcmp(full, mounts[i].path, l) &&
                       (full[l] == 0 || full[l] == '/')))
            if (best < 0 || l > mounts[best].len)
                best = i;
    }
    if (best < 0)
        return VE_NOENT;
    *m = &mounts[best];
    const char *rest = full + (mounts[best].len == 1 ? 0 : mounts[best].len);
    if (!*rest)
        rest = "/";
    memcpy(sub, rest, slen(rest) + 1);
    return 0;
}

int vfs_mount(const char *where, const struct fs_ops *ops, void *fs)
{
    char full[VFS_PATH_MAX];
    struct vstat st;
    int r = normalize(where, full);
    if (r)
        return r;
    if (nmounts == MAX_MOUNTS)
        return VE_NOSPC;
    if (nmounts) {                       /* the mount point must be a directory */
        r = vfs_stat(full, &st);
        if (r)
            return r;
        if (st.type != V_DIR)
            return VE_NOTDIR;
    }
    struct mount *m = &mounts[nmounts++];
    memcpy(m->path, full, slen(full) + 1);
    m->len = slen(full);
    m->ops = ops;
    m->fs = fs;
    return 0;
}

#define DISPATCH(fn, ...)                                          \
    struct mount *m; char sub[VFS_PATH_MAX];                       \
    int r = resolve(path, &m, sub);                                \
    if (r) return r;                                               \
    if (!m->ops->fn) return VE_ROFS;                               \
    return m->ops->fn(m->fs, sub, ##__VA_ARGS__)

int vfs_stat(const char *path, struct vstat *st) { DISPATCH(stat, st); }
int vfs_read(const char *path, uint32_t off, void *buf, uint32_t n) { DISPATCH(read, off, buf, n); }
int vfs_write(const char *path, uint32_t off, const void *buf, uint32_t n) { DISPATCH(write, off, buf, n); }
int vfs_truncate(const char *path, uint32_t size) { DISPATCH(truncate, size); }
int vfs_readdir(const char *path, uint32_t index, struct vdirent *out) { DISPATCH(readdir, index, out); }
int vfs_create(const char *path, uint16_t mode) { DISPATCH(create, mode); }
int vfs_mkdir(const char *path, uint16_t mode) { DISPATCH(mkdir, mode); }
int vfs_chmod(const char *path, uint16_t mode) { DISPATCH(chmod, mode); }

int vfs_unlink(const char *path)
{
    struct mount *m; char sub[VFS_PATH_MAX];
    int r = resolve(path, &m, sub);
    if (r)
        return r;
    if (sub[0] == '/' && !sub[1])
        return VE_INVAL;            /* a mount point or the root */
    if (!m->ops->unlink)
        return VE_ROFS;
    return m->ops->unlink(m->fs, sub);
}

const char *vfs_mount_name(const char *path)
{
    struct mount *m; char sub[VFS_PATH_MAX];
    return resolve(path, &m, sub) ? "?" : m->ops->name;
}

const char *vfs_strerror(int e)
{
    switch (e) {
    case VE_NOENT: return "No such file or directory";
    case VE_EXIST: return "Already exists";
    case VE_NOTDIR: return "Not a directory";
    case VE_ISDIR: return "Is a directory";
    case VE_ROFS: return "Read-only filesystem";
    case VE_NOSPC: return "No space left";
    case VE_INVAL: return "Invalid argument";
    case VE_NAMETOOLONG: return "Name too long";
    case VE_NOTEMPTY: return "Directory not empty";
    case VE_IO: return "Input/output error";
    }
    return "Error";
}

void vfs_init(const char *os_name)
{
    nmounts = 0;
    vfs_mount("/", &ramfs_ops, ramfs_state());
    ramfs_populate(os_name);
}
