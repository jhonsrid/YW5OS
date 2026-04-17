/*
 * mv - move/rename files.
 *
 * Usage:  mv src dst
 *         mv src1 src2 ... dstdir
 *
 * Single-filesystem rename via libc rename() (which is link+unlink
 * under the hood). If the destination is a directory each source is
 * moved into it as `dstdir/basename(src)`. Doesn't move directories.
 */

#include "ulib.h"

static const char *basename_of(const char *path)
{
    const char *base = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' && p[1] != 0)
            base = p + 1;
    return base;
}

static int is_directory(const char *path)
{
    struct stat st;
    if (stat(path, &st) < 0)
        return 0;
    return st.type == T_DIR;
}

static int move_one(const char *src, const char *dst)
{
    if (rename(src, dst) < 0) {
        printf("mv: cannot move %s to %s\n", src, dst);
        return -1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: mv src dst\n       mv src1 src2 ... dstdir\n");
        exit(1);
    }

    const char *dst = argv[argc - 1];
    int dst_is_dir = is_directory(dst);

    if (argc > 3 && !dst_is_dir) {
        printf("mv: target %s is not a directory\n", dst);
        exit(1);
    }

    int rc = 0;
    for (int i = 1; i < argc - 1; i++) {
        const char *src = argv[i];
        if (dst_is_dir) {
            char path[256];
            snprintf(path, sizeof(path), "%s/%s", dst, basename_of(src));
            if (move_one(src, path) < 0)
                rc = 1;
        } else {
            if (move_one(src, dst) < 0)
                rc = 1;
        }
    }
    return rc;
}
