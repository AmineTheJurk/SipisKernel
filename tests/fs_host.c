/* Checks the filesystem code on this computer: build with `make fstest`. */
#define VFS_HOST 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vfs.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static int file_read(void *ctx, uint32_t sector, uint32_t count, void *buf)
{
    return fseek(ctx, (long)sector * 512, SEEK_SET) || fread(buf, 512, count, ctx) != count;
}

static int count_dir(const char *path)
{
    struct vdirent d;
    int n = 0;
    while (vfs_readdir(path, n, &d) == 1)
        n++;
    return n;
}

int main(int argc, char **argv)
{
    char buf[20000];
    struct vstat st;
    struct vdirent d;

    vfs_init("TestOS");
    CHECK(vfs_stat("/etc/passwd", &st) == 0 && st.type == V_REG && st.mode == 0644);
    CHECK(vfs_stat("/tmp", &st) == 0 && st.type == V_DIR && st.mode == 01777);
    CHECK(vfs_stat("/etc/../etc//./hostname", &st) == 0 && st.size == 6);
    CHECK(vfs_stat("/nope", &st) == VE_NOENT);
    CHECK(vfs_stat("/etc/passwd/x", &st) == VE_NOTDIR);
    CHECK(vfs_stat("relative", &st) == VE_INVAL);
    CHECK(vfs_read("/etc/hostname", 0, buf, 100) == 6 && !memcmp(buf, "sipis\n", 6));
    CHECK(vfs_read("/etc/hostname", 2, buf, 3) == 3 && !memcmp(buf, "pis", 3));
    CHECK(vfs_read("/etc/hostname", 6, buf, 3) == 0);
    CHECK(vfs_read("/etc", 0, buf, 3) == VE_ISDIR);
    CHECK(vfs_read("/etc/os-release", 0, buf, 100) > 0 && !memcmp(buf, "NAME=TestOS\n", 12));

    /* create, write across blocks, read back, truncate, delete */
    CHECK(vfs_create("/tmp/a", 0644) == 0);
    CHECK(vfs_create("/tmp/a", 0644) == VE_EXIST);
    CHECK(vfs_create("/nodir/a", 0644) == VE_NOENT);
    for (int i = 0; i < 5000; i++) buf[i] = 'a' + i % 26;
    CHECK(vfs_write("/tmp/a", 0, buf, 5000) == 5000);
    char back[5000];
    CHECK(vfs_read("/tmp/a", 0, back, 5000) == 5000 && !memcmp(buf, back, 5000));
    CHECK(vfs_write("/tmp/a", 4998, "XYZ", 3) == 3);
    CHECK(vfs_stat("/tmp/a", &st) == 0 && st.size == 5001);
    CHECK(vfs_truncate("/tmp/a", 10) == 0 && vfs_stat("/tmp/a", &st) == 0 && st.size == 10);
    CHECK(vfs_write("/tmp/a", 20000, "x", 1) == VE_NOSPC);
    CHECK(vfs_mkdir("/tmp/d", 0755) == 0 && vfs_create("/tmp/d/f", 0600) == 0);
    CHECK(vfs_unlink("/tmp/d") == VE_NOTEMPTY);
    CHECK(vfs_unlink("/tmp/d/f") == 0 && vfs_unlink("/tmp/d") == 0);
    CHECK(vfs_stat("/tmp/d", &st) == VE_NOENT);
    CHECK(vfs_chmod("/tmp/a", 0600) == 0 && vfs_stat("/tmp/a", &st) == 0 && st.mode == 0600);
    CHECK(vfs_unlink("/") == VE_INVAL);
    CHECK(vfs_create("/tmp/this_name_is_much_too_long_for_it", 0644) == VE_NAMETOOLONG);

    /* space is given back */
    for (int round = 0; round < 3; round++) {
        char p[32];
        int made = 0;
        for (int i = 0; i < 60; i++) {
            snprintf(p, sizeof p, "/var/f%d", i);
            if (vfs_create(p, 0644)) break;
            if (vfs_write(p, 0, buf, 5000) != 5000) break;
            made++;
        }
        CHECK(made >= 40);
        for (int i = 0; i < made; i++) { snprintf(p, sizeof p, "/var/f%d", i); CHECK(vfs_unlink(p) == 0); }
    }

    /* devices */
    memset(buf, 7, 16);
    CHECK(vfs_read("/dev/zero", 0, buf, 16) == 16 && buf[0] == 0 && buf[15] == 0);
    CHECK(vfs_read("/dev/null", 0, buf, 16) == 0);
    CHECK(vfs_write("/dev/null", 0, buf, 16) == 16);
    CHECK(vfs_stat("/dev/null", &st) == 0 && st.type == V_CHR);

    CHECK(count_dir("/") == 9);
    CHECK(vfs_readdir("/", 99, &d) == 0);

    if (argc > 1) {
        FILE *f = fopen(argv[1], "rb");
        CHECK(f != NULL);
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        struct blkdev dev = { file_read, f, size / 512, 0 };
        void *fs;
        CHECK(ext2_probe(&dev) == 1);
        CHECK(ext2_mount(&dev, &fs) == 0);
        CHECK(vfs_mount("/mnt", &ext2_ops, fs) == 0);
        CHECK(vfs_mount("/nodir", &ext2_ops, fs) == VE_NOENT);
        CHECK(ext2_size_mib(fs) >= 1);
        CHECK(!strcmp(vfs_mount_name("/mnt/hello.txt"), "ext2"));
        CHECK(!strcmp(vfs_mount_name("/etc"), "ramfs"));

        CHECK(vfs_stat("/mnt", &st) == 0 && st.type == V_DIR);
        CHECK(vfs_stat("/mnt/hello.txt", &st) == 0 && st.type == V_REG && st.size == 13 && st.mode == 0644);
        CHECK(vfs_read("/mnt/hello.txt", 0, buf, 100) == 13 && !memcmp(buf, "Hello, ext2!\n", 13));
        CHECK(vfs_stat("/mnt/docs", &st) == 0 && st.type == V_DIR);
        CHECK(vfs_stat("/mnt/docs/deep/er/file.txt", &st) == 0 && st.size > 0);
        CHECK(vfs_stat("/mnt/nope", &st) == VE_NOENT);
        CHECK(vfs_stat("/mnt/hello.txt/x", &st) == VE_NOTDIR);
        CHECK(vfs_write("/mnt/hello.txt", 0, "x", 1) == VE_ROFS);
        CHECK(vfs_create("/mnt/new", 0644) == VE_ROFS);
        CHECK(vfs_unlink("/mnt/hello.txt") == VE_ROFS);
        CHECK(vfs_mkdir("/mnt/new", 0644) == VE_ROFS);
        CHECK(count_dir("/mnt") == atoi(getenv("ENTRIES") ? getenv("ENTRIES") : "0"));
        CHECK(vfs_stat("/mnt/link", &st) == 0 && st.size == 13);        /* absolute link */
        CHECK(vfs_read("/mnt/link", 0, buf, 100) == 13);
        int found = 0, links = 0;
        for (int i = 0; vfs_readdir("/mnt", i, &d) == 1; i++) {
            if (!strcmp(d.name, "hello.txt")) found = d.type == V_REG;
            if (!strcmp(d.name, "link")) links = d.type == V_LNK;
        }
        CHECK(found && links);
        /* big files: direct, single, double and triple indirect blocks, and holes */
        static char big[40 * 1024 * 1024], want[40 * 1024 * 1024];
        const char *names[] = { "/mnt/big", "/mnt/sparse" };
        const char *srcs[] = { getenv("BIGSRC"), getenv("SPARSESRC") };
        for (int k = 0; k < 2; k++) {
            CHECK(vfs_stat(names[k], &st) == 0);
            int got = 0, n;
            while ((n = vfs_read(names[k], got, big + got, 1 << 20)) > 0) got += n;
            FILE *g = fopen(srcs[k], "rb");
            size_t wl = g ? fread(want, 1, sizeof want, g) : 0;
            CHECK((uint32_t)got == st.size && (size_t)got == wl && !memcmp(big, want, wl));
            printf("%s: %d bytes\n", names[k], got);
            char piece[333];
            for (int i = 0; i < 300; i++) {
                uint32_t off = ((uint32_t)rand() * 7919u) % (wl - 400);
                CHECK(vfs_read(names[k], off, piece, sizeof piece) == (int)sizeof piece &&
                      !memcmp(piece, want + off, sizeof piece));
            }
            if (g) fclose(g);
        }
        fclose(f);
    }
    printf(failures ? "%d FAILED\n" : "all checks passed\n", failures);
    return failures != 0;
}
