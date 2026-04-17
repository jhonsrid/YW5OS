#include "ulib.h"

static int long_fmt;

/* Build full path: dir/name */
static void mkpath(char *buf, const char *dir, const char *name)
{
    strcpy(buf, dir);
    int len = strlen(buf);
    if (len > 0 && buf[len - 1] != '/')
        strcat(buf, "/");
    strcat(buf, name);
}

static void modestr(int mode, char *buf)
{
    buf[0] = (mode & 0400) ? 'r' : '-';
    buf[1] = (mode & 0200) ? 'w' : '-';
    buf[2] = (mode & 0100) ? 'x' : '-';
    buf[3] = (mode & 0040) ? 'r' : '-';
    buf[4] = (mode & 0020) ? 'w' : '-';
    buf[5] = (mode & 0010) ? 'x' : '-';
    buf[6] = (mode & 0004) ? 'r' : '-';
    buf[7] = (mode & 0002) ? 'w' : '-';
    buf[8] = (mode & 0001) ? 'x' : '-';
    buf[9] = 0;
}

static void printentry(const char *name, struct stat *st)
{
    if (long_fmt) {
        char tc = st->type == T_DIR ? 'd' : st->type == T_DEVICE ? 'c' : '-';
        char ms[10];
        modestr(st->mode, ms);
        printf("%c%s %5d %s\n", tc, ms, st->size, name);
    } else {
        printf("%s\n", name);
    }
}

static void ls(const char *path)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        printf("ls: cannot open %s\n", path);
        return;
    }

    struct stat st;
    if (fstat(fd, &st) < 0) {
        printf("ls: cannot stat %s\n", path);
        close(fd);
        return;
    }

    if (st.type == T_FILE || st.type == T_DEVICE) {
        printentry(path, &st);
        close(fd);
        return;
    }

    /* Directory: read entries */
    struct dirent de;
    while (read(fd, &de, sizeof(de)) == sizeof(de)) {
        if (de.inum == 0)
            continue;

        char name[DIRSIZ + 1];
        int i;
        for (i = 0; i < DIRSIZ && de.name[i]; i++)
            name[i] = de.name[i];
        name[i] = 0;

        if (long_fmt) {
            char fullpath[64];
            mkpath(fullpath, path, name);
            struct stat est;
            if (stat(fullpath, &est) < 0)
                printf("%-4s %5s %s\n", "?", "?", name);
            else
                printentry(name, &est);
        } else {
            printf("%s\n", name);
        }
    }
    close(fd);
}

int main(int argc, char **argv)
{
    long_fmt = 0;
    int start = 1;

    if (argc > 1 && strcmp(argv[1], "-l") == 0) {
        long_fmt = 1;
        start = 2;
    }

    if (start >= argc)
        ls(".");
    else
        for (int i = start; i < argc; i++)
            ls(argv[i]);
    return 0;
}
