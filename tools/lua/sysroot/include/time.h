#ifndef _YW5OS_TIME_H
#define _YW5OS_TIME_H

#include <stddef.h>

typedef long time_t;
typedef long clock_t;

#define CLOCKS_PER_SEC 100   /* matches yw5os uptime tick (10ms) */

struct tm {
    int tm_sec;
    int tm_min;
    int tm_hour;
    int tm_mday;
    int tm_mon;
    int tm_year;
    int tm_wday;
    int tm_yday;
    int tm_isdst;
};

time_t time(time_t *t);
clock_t clock(void);
struct tm *localtime(const time_t *t);
struct tm *gmtime(const time_t *t);
time_t mktime(struct tm *tm);        /* shim: returns -1 */
double difftime(time_t a, time_t b);
size_t strftime(char *buf, size_t max, const char *fmt, const struct tm *tm);

#endif
