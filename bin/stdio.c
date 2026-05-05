/*
 * stdio.c - Buffered FILE* I/O layer
 */

#include "ulib.h"

typedef __builtin_va_list va_list;
#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_arg(ap, type)   __builtin_va_arg(ap, type)
#define va_end(ap)         __builtin_va_end(ap)

/* Static FILE pool */
static FILE _files[FOPEN_MAX];

/* Buffers for stdin/stdout/stderr */
static char _stdin_buf[STDIO_BUFSIZ];
static char _stdout_buf[STDIO_BUFSIZ];

/* The three standard streams */
static FILE _stdin_file;
static FILE _stdout_file;
static FILE _stderr_file;

FILE *stdin  = &_stdin_file;
FILE *stdout = &_stdout_file;
FILE *stderr = &_stderr_file;

void stdio_init(void)
{
    _stdin_file.fd = 0;
    _stdin_file.flags = _F_READ;
    _stdin_file.buf = _stdin_buf;
    _stdin_file.bufsiz = STDIO_BUFSIZ;
    _stdin_file.rpos = 0;
    _stdin_file.rend = 0;
    _stdin_file.wpos = 0;

    _stdout_file.fd = 1;
    _stdout_file.flags = _F_WRITE;
    _stdout_file.buf = _stdout_buf;
    _stdout_file.bufsiz = STDIO_BUFSIZ;
    _stdout_file.rpos = 0;
    _stdout_file.rend = 0;
    _stdout_file.wpos = 0;

    /* stderr is unbuffered */
    _stderr_file.fd = 2;
    _stderr_file.flags = _F_WRITE;
    _stderr_file.buf = NULL;
    _stderr_file.bufsiz = 0;
    _stderr_file.rpos = 0;
    _stderr_file.rend = 0;
    _stderr_file.wpos = 0;

    for (int i = 0; i < FOPEN_MAX; i++)
        _files[i].fd = -1;
}

static int parsemode(const char *mode, int *oflags)
{
    int flags = 0;
    int of = 0;
    if (mode[0] == 'r') {
        flags = _F_READ;
        of = O_RDONLY;
        if (mode[1] == '+') { flags |= _F_WRITE; of = O_RDWR; }
    } else if (mode[0] == 'w') {
        flags = _F_WRITE;
        of = O_WRONLY | O_CREATE | O_TRUNC;
        if (mode[1] == '+') { flags |= _F_READ; of = O_RDWR | O_CREATE | O_TRUNC; }
    } else if (mode[0] == 'a') {
        flags = _F_WRITE;
        of = O_WRONLY | O_CREATE;
        if (mode[1] == '+') { flags |= _F_READ; of = O_RDWR | O_CREATE; }
    } else {
        return -1;
    }
    *oflags = of;
    return flags;
}

FILE *fopen(const char *path, const char *mode)
{
    int oflags;
    int flags = parsemode(mode, &oflags);
    if (flags < 0) return NULL;

    int fd = open(path, oflags);
    if (fd < 0) return NULL;

    /* Seek to end for append mode */
    if (mode[0] == 'a')
        lseek(fd, 0, SEEK_END);

    return fdopen(fd, mode);
}

FILE *fdopen(int fd, const char *mode)
{
    int oflags;
    int flags = parsemode(mode, &oflags);
    if (flags < 0) return NULL;
    (void)oflags;  /* fd is already open */

    /* Find free slot */
    FILE *f = NULL;
    for (int i = 0; i < FOPEN_MAX; i++) {
        if (_files[i].fd < 0) {
            f = &_files[i];
            break;
        }
    }
    if (!f) { close(fd); return NULL; }

    f->fd = fd;
    f->flags = flags | _F_ALLOC;
    f->buf = malloc(STDIO_BUFSIZ);
    f->bufsiz = f->buf ? STDIO_BUFSIZ : 0;
    f->rpos = 0;
    f->rend = 0;
    f->wpos = 0;
    return f;
}

int fflush(FILE *f)
{
    if (!f) return -1;
    if (f->wpos > 0 && (f->flags & _F_WRITE)) {
        int n = write(f->fd, f->buf, f->wpos);
        f->wpos = 0;
        if (n < 0) { f->flags |= _F_ERR; return -1; }
    }
    return 0;
}

int fclose(FILE *f)
{
    if (!f) return -1;
    fflush(f);
    int r = close(f->fd);
    if (f->flags & _F_ALLOC)
        free(f->buf);
    f->fd = -1;
    f->flags = 0;
    f->buf = NULL;
    return r;
}

/* Fill the read buffer */
static int fillbuf(FILE *f)
{
    if (!f->buf || f->bufsiz == 0) {
        /* Unbuffered: read one byte */
        char c;
        int n = read(f->fd, &c, 1);
        if (n <= 0) { f->flags |= _F_EOF; return EOF; }
        return (unsigned char)c;
    }
    int n = read(f->fd, f->buf, f->bufsiz);
    if (n <= 0) {
        f->flags |= _F_EOF;
        return EOF;
    }
    f->rpos = 0;
    f->rend = n;
    return (unsigned char)f->buf[f->rpos++];
}

int fgetc(FILE *f)
{
    if (!(f->flags & _F_READ)) return EOF;
    if (f->flags & _F_EOF) return EOF;
    if (f->rpos < f->rend)
        return (unsigned char)f->buf[f->rpos++];
    return fillbuf(f);
}

int fputc(int c, FILE *f)
{
    if (!(f->flags & _F_WRITE)) return EOF;

    if (!f->buf || f->bufsiz == 0) {
        /* Unbuffered */
        char ch = c;
        if (write(f->fd, &ch, 1) != 1) { f->flags |= _F_ERR; return EOF; }
        return (unsigned char)c;
    }

    f->buf[f->wpos++] = c;
    if (f->wpos >= f->bufsiz || c == '\n') {
        if (fflush(f) < 0) return EOF;
    }
    return (unsigned char)c;
}

char *fgets(char *s, int size, FILE *f)
{
    int i = 0;
    while (i < size - 1) {
        int c = fgetc(f);
        if (c == EOF) {
            if (i == 0) return NULL;
            break;
        }
        s[i++] = c;
        if (c == '\n') break;
    }
    s[i] = 0;
    return s;
}

int fputs(const char *s, FILE *f)
{
    while (*s) {
        if (fputc(*s++, f) == EOF)
            return EOF;
    }
    return 0;
}

int fread(void *ptr, int size, int nmemb, FILE *f)
{
    char *p = (char *)ptr;
    int total = size * nmemb;
    int done = 0;
    while (done < total) {
        int c = fgetc(f);
        if (c == EOF) break;
        p[done++] = c;
    }
    return done / size;
}

int fwrite(const void *ptr, int size, int nmemb, FILE *f)
{
    const char *p = (const char *)ptr;
    int total = size * nmemb;
    int done = 0;

    if (!(f->flags & _F_WRITE)) return 0;

    /* Unbuffered stream: skip the per-byte fputc loop and write the
     * whole block in one syscall. (fprintf -> fwrite -> 19 syscalls
     * per log line was costing ~600 ms of disk I/O per fprintf when
     * stderr/log was redirected to a file.) */
    if (!f->buf || f->bufsiz == 0) {
        while (done < total) {
            int got = write(f->fd, p + done, total - done);
            if (got <= 0) { f->flags |= _F_ERR; break; }
            done += got;
        }
        return done / size;
    }

    /* Buffered stream: fill the buffer in bulk via memcpy, flush
     * when full. We deliberately skip line-buffering ('\n' flush)
     * for fwrite -- a binary save would otherwise trigger one disk
     * commit per such byte. fputc still line-flushes for callers
     * who want it (printf via vformat). */
    while (done < total) {
        int avail = f->bufsiz - f->wpos;
        if (avail <= 0) {
            if (fflush(f) < 0) { f->flags |= _F_ERR; break; }
            avail = f->bufsiz;
        }
        int chunk = total - done;
        if (chunk > avail) chunk = avail;
        memcpy(f->buf + f->wpos, p + done, chunk);
        f->wpos += chunk;
        done += chunk;
    }
    return done / size;
}

int fseek(FILE *f, int offset, int whence)
{
    fflush(f);
    f->rpos = f->rend = 0;  /* Invalidate read buffer */
    f->flags &= ~_F_EOF;
    return lseek(f->fd, offset, whence) < 0 ? -1 : 0;
}

int ftell(FILE *f)
{
    int pos = lseek(f->fd, 0, SEEK_CUR);
    if (pos < 0) return -1;
    /* Adjust for buffered but unread data */
    pos -= (f->rend - f->rpos);
    /* Adjust for buffered but unwritten data */
    pos += f->wpos;
    return pos;
}

int feof(FILE *f)  { return (f->flags & _F_EOF) ? 1 : 0; }
int ferror(FILE *f) { return (f->flags & _F_ERR) ? 1 : 0; }
void clearerr(FILE *f) { f->flags &= ~(_F_EOF | _F_ERR); }
int fileno(FILE *f) { return f->fd; }

int fprintf(FILE *f, const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    extern int vsnprintf(char *, int, const char *, va_list);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0)
        fwrite(buf, 1, n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1, f);
    return n;
}
