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

/* Days in each month for non-leap years. */
static const int mdays[12] = { 31,28,31,30,31,30,31,31,30,31,30,31 };

static int is_leap(int y)
{
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

/* Format an epoch (seconds since 1970-01-01 UTC) as YYMMDDHHMMSS.
 * Avoids depending on libc time conversion which would pull in
 * the full localtime machinery. */
static void fmt_stamp(uint32 epoch, char *out)
{
    uint32 days = epoch / 86400;
    uint32 secs = epoch % 86400;

    int hour = secs / 3600;
    int min  = (secs % 3600) / 60;
    int sec  =  secs % 60;

    int year = 1970;
    while (1) {
        int dpy = is_leap(year) ? 366 : 365;
        if ((int)days < dpy) break;
        days -= dpy;
        year++;
    }
    int month = 0;
    while (month < 12) {
        int dim = mdays[month];
        if (month == 1 && is_leap(year)) dim = 29;
        if ((int)days < dim) break;
        days -= dim;
        month++;
    }
    int day = (int)days + 1;
    int yy  = year % 100;

    /* YYMMDDHHMMSS */
    sprintf(out, "%02d%02d%02d%02d%02d%02d",
            yy, month + 1, day, hour, min, sec);
}

int main(int argc, char **argv)
{
    const char *filter = (argc >= 2) ? argv[1] : NULL;

    struct klog_entry buf[MAX_ENTRIES];
    int n = klog_dump(buf, MAX_ENTRIES);
    if (n < 0) {
        printf("dmesg: klog_dump failed\n");
        exit(1);
    }

    char stamp[16];
    for (int i = 0; i < n; i++) {
        if (filter && strcmp(buf[i].tag, filter) != 0)
            continue;
        fmt_stamp(buf[i].epoch, stamp);
        printf("%s [%s] %s\n", stamp, buf[i].tag, buf[i].msg);
    }
    return 0;
}
