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
    if (epoch == 0) {
        sprintf(out, "boot    ");
        return;
    }
    long local = (long)epoch + tz_offset * 3600;
    if (local < 0) local = 0;

    struct {
        int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year;
        int tm_wday, tm_yday, tm_isdst;
    } *tm = localtime(&local);

    sprintf(out, "%02d:%02d:%02d",
            tm->tm_hour, tm->tm_min, tm->tm_sec);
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
