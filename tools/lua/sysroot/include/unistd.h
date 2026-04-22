#ifndef _YW5OS_UNISTD_H
#define _YW5OS_UNISTD_H

int isatty(int fd);
int close(int fd);
int read(int fd, void *buf, int n);
int write(int fd, const void *buf, int n);

#endif
