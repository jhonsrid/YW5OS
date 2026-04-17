/*
 * cp - copy files.
 *
 * Usage:  cp src dst
 *         cp src1 src2 ... dstdir
 *
 * Plain file copy. If the destination is a directory, each source
 * is copied into it as `dstdir/basename(src)`. Multiple sources
 * require the destination to be a directory.
 */

#include "ulib.h"

#define BUFSZ 4096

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

/* Copy src → dst (full path on dst). Returns 0 on success, -1 on error. */
static int copy_one(const char *src, const char *dst)
{
    int sfd = open(src, O_RDONLY);
    if (sfd < 0) {
        printf("cp: cannot open %s\n", src);
        return -1;
    }

    int dfd = open(dst, O_WRONLY | O_CREATE | O_TRUNC);
    if (dfd < 0) {
        printf("cp: cannot create %s\n", dst);
        close(sfd);
        return -1;
    }

    char buf[BUFSZ];
    int n;
    int ret = 0;
    while ((n = read(sfd, buf, sizeof(buf))) > 0) {
        if (write(dfd, buf, n) != n) {
            printf("cp: write to %s failed\n", dst);
            ret = -1;
            break;
        }
    }
    if (n < 0) {
        printf("cp: read from %s failed\n", src);
        ret = -1;
    }

    close(sfd);
    close(dfd);
    return ret;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: cp src dst\n       cp src1 src2 ... dstdir\n");
        exit(1);
    }

    const char *dst = argv[argc - 1];
    int dst_is_dir = is_directory(dst);

    if (argc > 3 && !dst_is_dir) {
        printf("cp: target %s is not a directory\n", dst);
        exit(1);
    }

    int rc = 0;
    for (int i = 1; i < argc - 1; i++) {
        const char *src = argv[i];
        if (dst_is_dir) {
            char path[256];
            const char *base = basename_of(src);
            snprintf(path, sizeof(path), "%s/%s", dst, base);
            if (copy_one(src, path) < 0)
                rc = 1;
        } else {
            if (copy_one(src, dst) < 0)
                rc = 1;
        }
    }
    return rc;
}
