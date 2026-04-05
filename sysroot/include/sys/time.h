#ifndef _SYS_TIME_H
#define _SYS_TIME_H

#include <time.h>

struct timeval {
    long tv_sec;
    long tv_usec;
};

struct timezone {
    int tz_minuteswest;
    int tz_dsttime;
};

static inline int gettimeofday(struct timeval *tv, struct timezone *tz)
{
    (void)tz;
    if (tv) {
        extern int uptime(void);
        int t = uptime();
        tv->tv_sec = t / 100;
        tv->tv_usec = (t % 100) * 10000;
    }
    return 0;
}

#endif
