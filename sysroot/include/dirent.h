#ifndef _DIRENT_H
#define _DIRENT_H

#define NAME_MAX 30

struct dirent {
    unsigned short d_ino;
    char d_name[NAME_MAX + 2];  /* Matches our DIRSIZ=30 + padding */
};

typedef struct {
    int fd;
} DIR;

DIR           *opendir(const char *path);
struct dirent *readdir(DIR *d);
int            closedir(DIR *d);

#endif
