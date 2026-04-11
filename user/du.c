/*
 * du - Estimate file space usage.
 *
 * Usage:  du [-s] [path...]
 *
 * Walks the directory tree rooted at each path, summing the sizes
 * of all regular files. Default behaviour is to print one line per
 * subdirectory (à la POSIX); `-s` prints only the grand total per
 * argument. With no arguments, du operates on the current directory.
 *
 * Sizes are reported in 1 KiB units. Filesystem block accounting
 * isn't tracked per-file in yw5os, so the total is the sum of
 * file sizes rounded up to the next KiB.
 */

#include "ulib.h"

#define MAX_PATH 384
#define MAX_DEPTH 32

static int summarize_only;

/* Sum of file sizes (in bytes) under `path`, recursively. Prints a
 * line for each subdirectory unless summarize_only is set. */
static unsigned int du(const char *path, int depth)
{
    struct stat st;
    if (stat(path, &st) < 0) {
        printf("du: cannot stat %s\n", path);
        return 0;
    }

    if (st.type != T_DIR)
        return st.size;

    if (depth >= MAX_DEPTH)
        return 0;

    DIR *d = opendir(path);
    if (!d) {
        printf("du: cannot open %s\n", path);
        return 0;
    }

    unsigned int total = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->inum == 0) continue;

        /* Skip . and .. */
        if (de->name[0] == '.' &&
            (de->name[1] == 0 ||
             (de->name[1] == '.' && de->name[2] == 0)))
            continue;

        char child[MAX_PATH];
        int plen = strlen(path);
        int nlen = 0;
        while (nlen < DIRSIZ && de->name[nlen]) nlen++;
        if (plen + 1 + nlen + 1 > MAX_PATH) continue;
        memmove(child, path, plen);
        int cp = plen;
        if (cp == 0 || child[cp - 1] != '/')
            child[cp++] = '/';
        memmove(child + cp, de->name, nlen);
        child[cp + nlen] = 0;

        total += du(child, depth + 1);
    }
    closedir(d);

    /* Print this directory's total in 1 KiB units, rounded up. */
    unsigned int kb = (total + 1023) / 1024;
    if (!summarize_only || depth == 0)
        printf("%u\t%s\n", kb, path);

    return total;
}

int main(int argc, char **argv)
{
    int start = 1;
    summarize_only = 0;

    if (start < argc && strcmp(argv[start], "-s") == 0) {
        summarize_only = 1;
        start++;
    }

    if (start >= argc) {
        du(".", 0);
    } else {
        for (int i = start; i < argc; i++)
            du(argv[i], 0);
    }
    return 0;
}
