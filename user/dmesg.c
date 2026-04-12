/*
 * dmesg - Print the kernel ring-buffer log.
 *
 * Usage:  dmesg [tag]
 *
 * With no argument prints every entry currently in the ring,
 * oldest first. With a tag argument, prints only entries whose
 * subsystem name matches exactly.
 */

#include "ulib.h"

#define MAX_ENTRIES 128

static void fmt_stamp(uint32 epoch, char *out, int tz_offset)
{
    long local = (long)epoch + tz_offset * 3600;
    if (local < 0) local = 0;
    int secs = (int)(local % 86400);
    sprintf(out, "%02d:%02d:%02d", secs / 3600, (secs / 60) % 60, secs % 60);
}

int main(int argc, char **argv)
{
    const char *filter = (argc >= 2) ? argv[1] : NULL;

    /* TZ env var: offset from UTC in hours (e.g. TZ=10 for AEST) */
    int tz_offset = 0;
    char *tzenv = getenv("TZ");
    if (tzenv) tz_offset = atoi(tzenv);

    struct klog_entry *buf = malloc(MAX_ENTRIES * sizeof(*buf));
    if (!buf) {
        printf("dmesg: out of memory\n");
        exit(1);
    }
    int n = klog_dump(buf, MAX_ENTRIES);
    if (n < 0) {
        printf("dmesg: klog_dump failed\n");
        exit(1);
    }

    char stamp[24];
    for (int i = 0; i < n; i++) {
        if (filter && strcmp(buf[i].tag, filter) != 0)
            continue;
        fmt_stamp(buf[i].epoch, stamp, tz_offset);
        printf("%s [%s] %s\n", stamp, buf[i].tag, buf[i].msg);
    }
    free(buf);
    return 0;
}
