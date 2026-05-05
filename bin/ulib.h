#pragma once

/* User-space types */
typedef unsigned char  uint8;
typedef unsigned short uint16;
typedef unsigned int   uint32;
typedef int            int32;
typedef long long      int64;

/* Syscall numbers (must match kernel trap.h) */
#define SYS_exit    1
#define SYS_fork    2
#define SYS_wait    3
#define SYS_write   4
#define SYS_read    5
#define SYS_kill    6
#define SYS_exec    7
#define SYS_fstat   8
#define SYS_chdir   9
#define SYS_dup     10
#define SYS_getpid  11
#define SYS_open    15
#define SYS_mknod   17
#define SYS_unlink  18
#define SYS_link    19
#define SYS_mkdir   20
#define SYS_close   21
#define SYS_pipe    22

/* File flags */
#define O_RDONLY    0x000
#define O_WRONLY    0x001
#define O_RDWR      0x002
#define O_CREATE    0x200
#define O_TRUNC     0x400

/* Inode types */
#define T_DIR   1
#define T_FILE  2
#define T_DEVICE 3

#define DIRSIZ  127     /* must match kernel/include/fs.h */

#define NULL ((void *)0)

struct stat {
    uint16 type;
    uint16 mode;
    uint32 dev;
    uint32 ino;
    uint16 nlink;
    uint32 size;
};

struct dirent {
    uint16 inum;
    char name[DIRSIZ];
};

/* Syscalls */
int   write(int fd, const void *buf, int n);
int   read(int fd, void *buf, int n);
int   fork(void);
int   exec(const char *path, char **argv);
void  exit(int status) __attribute__((noreturn));
int   wait(void);
int   wait2(int *status);
int   waitnh(int *status);   /* non-blocking: 0 if no zombie, -1 if no kids */
int   waitpid(int pid, int *status, int options);
int   pipe(int *fds);
int   dup(int fd);
int   open(const char *path, int flags);
int   close(int fd);
int   mknod(const char *path, int major, int minor);
int   mkdir(const char *path);
int   chdir(const char *path);
int   getpid(void);
int   fstat(int fd, struct stat *st);
int   unlink(const char *path);
int   link(const char *oldpath, const char *newpath);
int   rename(const char *oldpath, const char *newpath);
int   kill(int pid, int sig);
int   chmod(const char *path, int mode);
int   dup2(int oldfd, int newfd);
int   readraw(void);
int   readraw_nb(void);  /* non-blocking console: -1 if no input, else byte */
int   read_nb(int fd);   /* non-blocking read one byte from any fd */
int   setfgpid(int pid); /* claim PID as foreground for terminal signals */
int   settty(int pid);   /* set tty_pid on fd 0's socket for Ctrl-C */
int   audioflush(void);  /* drop everything in flight on /dev/audio */

/* ---- TCP socket API (BSD-ish) ---- *
 *
 * Single-TCB kernel: only one socket() call can succeed at a time.
 * The fd returned by socket() is what bind/listen/accept all use,
 * and the same fd is then read/written for the connection. accept
 * blocks until a client connects; close() ends the connection.
 *
 * After a peer-initiated close, read() returns 0 (EOF) and the fd
 * can be re-listened by calling listen()+accept() again.
 */
int   socket(void);
int   bind(int fd, int port);
int   listen(int fd);
int   accept(int fd);
int   connect(int fd, unsigned int dst_ip, int port);
int   ping(unsigned int dst_ip, int seq);  /* RTT us, or -1 on timeout */

/* ---- HTTP client (http.c, in libc.so) ---- */

/* Parse dotted-quad "1.2.3.4" to uint32 IP. Falls back to DNS if
 * the string isn't a valid dotted-quad. Returns 0 on failure. */
uint32 inet_addr(const char *s);

/* DNS resolve (kernel syscall). Returns IP or 0 on failure. */
uint32 resolve(const char *name);

/* Parse "http://ip[:port]/path" into components. Returns 0 or -1. */
int http_parse_url(const char *url, uint32 *host_ip, int *port,
                   char *path, int pathmax);

/* HTTP GET: connect, send request, write response body to out_fd.
 * Returns body byte count, or -1 on error. *status_out gets the
 * HTTP status code (200, 404, etc.) if non-NULL. */
int http_get(const char *url, int out_fd, int *status_out);

/* Process snapshot. Layout must match kernel struct ps_entry. */
#define PS_UNUSED   0
#define PS_EMBRYO   1
#define PS_RUNNABLE 2
#define PS_RUNNING  3
#define PS_SLEEPING 4
#define PS_ZOMBIE   5
struct ps_entry {
    int    pid;
    int    ppid;
    int    state;
    uint32 sz;
    uint32 cpu_ticks;
    char   name[16];
};
int   ps(struct ps_entry *out, int max);  /* returns count, -1 on error */

/* Filesystem statistics -- populated by statfs(). */
struct statfs {
    uint32 bsize;          /* fs block size in bytes */
    uint32 blocks;         /* total fs blocks */
    uint32 bfree;          /* free blocks */
    uint32 inodes;         /* total inodes */
    uint32 ifree;          /* free inodes */
};
int   statfs(struct statfs *st);

/* Memory usage snapshot -- populated by meminfo(). */
struct meminfo {
    uint32 total;           /* total physical RAM (bytes) */
    uint32 free;            /* free pages × PAGE_SIZE */
    /* Kernel static (below first free page): */
    uint32 kern_reserved;   /* 0x00000..0x100000: IVT, BIOS, VGA, ROMs --
                               address space the PC architecture reserves
                               below the kernel load point; not all of it
                               is real RAM */
    uint32 kern_code;       /* kernel text + rodata + data + small BSS */
    uint32 kern_bufcache;   /* disk buffer cache pool (NBUF × struct buf) */
    uint32 kern_tcp;        /* TCP TCB pool (NTCB × struct tcb) */
    uint32 kern_hostfs;     /* hostfs r_pool */
    uint32 kern_other;      /* rest of BSS (proc table, inode/file cache, ...) */
    /* Dynamically allocated (from page allocator): */
    uint32 user_total;      /* sum of all proc->sz */
    uint32 kstacks;         /* kernel stacks */
    uint32 pipes;           /* active pipe pages */
    uint32 alloc_other;     /* residual (page tables, ...) */
    uint32 ramdisk;         /* RAM disk (floppy boot), 0 if IDE */
    uint32 kern_imgcopy;    /* kernel ELF copy at 0x10000 (floppy), 0 if reclaimed */
};
int   meminfo(struct meminfo *mi);

/* Kernel ring-buffer log. Layout must match kernel struct klog_entry. */
#define KLOG_TAG_MAX  16
#define KLOG_MSG_MAX  112
struct klog_entry {
    uint32 epoch;
    uint32 seq;
    char   tag[KLOG_TAG_MAX];
    char   msg[KLOG_MSG_MAX];
};
void  rlog(const char *system, const char *message);
int   klog_dump(struct klog_entry *out, int max);
int   setclock(unsigned int epoch);
unsigned int gettime(void);
void  *sbrk(int n);

/* Signals */
#define NSIG    16
#define SIGHUP   1
#define SIGINT   2
#define SIGQUIT  3
#define SIGKILL  9
#define SIGTERM 15

#define SIG_DFL ((void (*)(int))0)
#define SIG_IGN ((void (*)(int))1)

typedef void (*sighandler_t)(int);
sighandler_t signal(int sig, sighandler_t handler);
void  sigreturn(void);
int   lseek(int fd, int offset, int whence);
int   stat(const char *path, struct stat *st);
int   uptime(void);
unsigned int uptime_us(void);
void  shutdown(void) __attribute__((noreturn));
char  *getcwd(char *buf, int size);

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
void  *fbmap(void);
int   fbinfo(void *info);
int   fbflip(void);
int   fbvsync(void);   /* block until next vretrace edge */
int   fbpresent(const void *src, int x, int y, int w, int h);
                       /* atomic vsync + dirty-rect blit (tear-free) */
int   fbpalette(const void *rgb);
                       /* upload 256-entry RGB palette (768 bytes,
                          R0,G0,B0,..,R255,G255,B255 — 8-bit channels
                          scaled down to the DAC's 6-bit hardware) */
int   kbd_releases(int on);
                       /* opt in/out of key-up event delivery on the
                          rawmode console. When on, releases arrive as
                          a 0xFE marker byte followed by exactly the
                          byte sequence the press emitted. Auto-cleared
                          when fg_pid changes (e.g. process exit). */
int   opl3(int reg, int val);  /* OPL3 FM register write (lazy init) */
int   usleep(unsigned int us); /* sleep N microseconds, yields the CPU */
int   diskrw(uint32 lba, void *buf, uint32 nsectors, int write);
                       /* raw 512-byte sector I/O on IDE (floppy boot only) */
int   readkimg(void *buf, uint32 offset, uint32 len);
                       /* read raw kernel ELF from 0x10000 (floppy boot only) */
int   reclaimkimg(void);
                       /* free kernel ELF pages back to allocator */

/* Framebuffer info (matches kernel struct fbinfo) */
struct fbinfo {
    uint32 width;
    uint32 height;
    uint32 pitch;
    uint32 bpp;
    uint32 size;
};

/* Environment variables */
char  *getenv(const char *name);
int   setenv(const char *name, const char *value);
int   unsetenv(const char *name);
char  **environ_get(void);   /* Get raw environ array (for env command) */
void  environ_init(void);    /* Called by _start */

/* Memory allocation */
void  *malloc(uint32 nbytes);
void  *calloc(uint32 nmemb, uint32 size);
void  *realloc(void *ptr, uint32 size);
void  free(void *ap);

/* String functions */
int   strcmp(const char *a, const char *b);
int   strncmp(const char *a, const char *b, int n);
int   strlen(const char *s);
char  *strchr(const char *s, int c);
char  *strrchr(const char *s, int c);
char  *strcpy(char *dst, const char *src);
char  *strncpy(char *dst, const char *src, int n);
char  *strcat(char *dst, const char *src);
char  *strstr(const char *haystack, const char *needle);
char  *strdup(const char *s);
char  *strtok(char *str, const char *delim);
int   memcmp(const void *a, const void *b, int n);
void  *memset(void *dst, int c, int n);
void  *memmove(void *dst, const void *src, int n);
void  *memcpy(void *dst, const void *src, int n);

/* Time */
long  time(long *t);
long  clock(void);
void  *localtime(const long *t);
void  sleep(int seconds);

/* ctype */
int   isdigit(int c);
int   isalpha(int c);
int   isalnum(int c);
int   isspace(int c);
int   isupper(int c);
int   islower(int c);
int   toupper(int c);
int   tolower(int c);

/* I/O */
int   printf(const char *fmt, ...);
int   sprintf(char *buf, const char *fmt, ...);
int   snprintf(char *buf, int size, const char *fmt, ...);
char  *gets(char *buf, int max);
int   atoi(const char *s);
int   sscanf(const char *str, const char *fmt, ...);
void  perror(const char *s);
char  *strerror(int errnum);

/* String tokenizing */
char  *strpbrk(const char *s, const char *accept);
int   strspn(const char *s, const char *accept);
int   strcspn(const char *s, const char *reject);

/* Search */
void  *bsearch(const void *key, const void *base, int nmemb, int size,
               int (*cmp)(const void *, const void *));

/* CLI argument parsing */
extern int optind;
extern int optopt;
extern char *optarg;
int   getopt(int argc, char **argv, const char *optstring);

/* Path utilities */
const char *basename(const char *path);  /* last component of path */
int   isdir(const char *path);           /* 1 if path is a directory */
void  joinpath(char *buf, int bufsz, const char *dir, const char *name);

/* Process state name (for ps/top) */
const char *statename(int state);

/* Terminal input abstraction -- hides console vs telnet differences */
#define TERM_CONSOLE 1    /* local keyboard via readraw() */
#define TERM_SOCKET  2    /* telnet/nc via read(0,...) */
#define TERM_PIPE    0    /* pipe/file, not interactive */

void  term_init(void);          /* detect mode from stdin/stdout fstat */
int   term_mode(void);          /* TERM_CONSOLE, TERM_SOCKET, or TERM_PIPE */
int   term_getc(void);          /* blocking read, handles CR->LF */
int   term_getc_nb(void);       /* non-blocking, -1 if nothing */

/* Process cleanup */
int   atexit(void (*func)(void));

/* Terminal */
int   isatty(int fd);
long  strtol(const char *s, char **endp, int base);
unsigned long strtoul(const char *s, char **endp, int base);
void  qsort(void *base, int nmemb, int size, int (*cmp)(const void *, const void *));
void  abort(void) __attribute__((noreturn));
int   abs(int n);

/* errno */
extern int errno;
#define ENOENT  2
#define EBADF   9
#define ENOMEM  12
#define EACCES  13
#define EEXIST  17
#define EINVAL  22
#define ENOSYS  38

/* setjmp/longjmp */
typedef uint32 jmp_buf[16];  /* r4-r11, sp, lr + padding */
int   setjmp(jmp_buf env);
void  longjmp(jmp_buf env, int val) __attribute__((noreturn));

/* Directory reading */
typedef struct {
    int fd;
} DIR;
DIR   *opendir(const char *path);
struct dirent *readdir(DIR *d);
int   closedir(DIR *d);

/* File access check */
int   access(const char *path, int mode);
#define F_OK 0
#define R_OK 4
#define W_OK 2
#define X_OK 1

/* FILE* stdio */
#define STDIO_BUFSIZ 512
#define FOPEN_MAX 16
#define EOF (-1)

typedef struct _FILE {
    int fd;
    int flags;          /* _F_READ, _F_WRITE, _F_EOF, _F_ERR */
    char *buf;
    int bufsiz;
    int rpos;           /* Read position in buffer */
    int rend;           /* End of valid data in buffer */
    int wpos;           /* Write position in buffer */
} FILE;

#define _F_READ   0x01
#define _F_WRITE  0x02
#define _F_EOF    0x04
#define _F_ERR    0x08
#define _F_ALLOC  0x10  /* Buffer was malloc'd */

extern FILE *stdin;
extern FILE *stdout;
extern FILE *stderr;

FILE  *fopen(const char *path, const char *mode);
int   fclose(FILE *f);
int   fflush(FILE *f);
int   fread(void *ptr, int size, int nmemb, FILE *f);
int   fwrite(const void *ptr, int size, int nmemb, FILE *f);
int   fgetc(FILE *f);
int   fputc(int c, FILE *f);
char  *fgets(char *s, int size, FILE *f);
int   fputs(const char *s, FILE *f);
int   fprintf(FILE *f, const char *fmt, ...);
int   fseek(FILE *f, int offset, int whence);
int   ftell(FILE *f);
int   feof(FILE *f);
int   ferror(FILE *f);
void  clearerr(FILE *f);
FILE  *fdopen(int fd, const char *mode);
int   fileno(FILE *f);
void  stdio_init(void);  /* Called by _start */
