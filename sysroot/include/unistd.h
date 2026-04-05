#ifndef _UNISTD_H
#define _UNISTD_H

#include <stddef.h>

int    read(int fd, void *buf, size_t count);
int    write(int fd, const void *buf, size_t count);
int    close(int fd);
int    dup(int fd);
int    pipe(int *fds);
int    fork(void);
int    exec(const char *path, char **argv);
int    execv(const char *path, char **argv);
void   exit(int status) __attribute__((noreturn));
void   _exit(int status) __attribute__((noreturn));
int    getpid(void);
int    chdir(const char *path);
char  *getcwd(char *buf, size_t size);
int    access(const char *path, int mode);
int    unlink(const char *path);
int    link(const char *oldpath, const char *newpath);
int    lseek(int fd, int offset, int whence);
void  *sbrk(int increment);
unsigned int sleep(unsigned int seconds);

#define STDIN_FILENO  0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

#define F_OK 0
#define R_OK 4
#define W_OK 2
#define X_OK 1

#endif
