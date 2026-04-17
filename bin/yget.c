/*
 * yget - Download a file via HTTP.
 *
 * Usage:  yget <url> [outfile]
 *
 * Downloads the resource at <url> and writes it to <outfile> (or
 * stdout if omitted). Only HTTP is supported (no HTTPS). The host
 * must be a dotted-quad IP address (no DNS yet).
 *
 * Examples:
 *   yget http://93.184.216.34/           # stdout
 *   yget http://10.0.2.2:8080/file.txt out.txt
 */

#include "ulib.h"

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: yget <url> [outfile]\n");
        printf("  url: http://ip[:port]/path\n");
        return 1;
    }

    const char *url = argv[1];
    int out_fd = 1;  /* stdout */

    if (argc >= 3) {
        out_fd = open(argv[2], O_WRONLY | O_CREATE | O_TRUNC);
        if (out_fd < 0) {
            printf("yget: cannot create %s\n", argv[2]);
            return 1;
        }
    }

    int status = 0;
    int nbytes = http_get(url, out_fd, &status);

    if (out_fd != 1)
        close(out_fd);

    if (nbytes < 0) {
        printf("yget: failed to fetch %s\n", url);
        return 1;
    }

    /* Print summary to stderr so it doesn't mix with piped output. */
    int err_fd = 2;
    char msg[128];
    int mlen = snprintf(msg, sizeof(msg),
                        "HTTP %d, %d bytes received\n", status, nbytes);
    write(err_fd, msg, mlen);

    return (status >= 200 && status < 400) ? 0 : 1;
}
