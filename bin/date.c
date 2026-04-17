#include "ulib.h"

static const char *daynames[] = {"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
static const char *monnames[] = {"Jan","Feb","Mar","Apr","May","Jun",
                                  "Jul","Aug","Sep","Oct","Nov","Dec"};

int main(int argc, char **argv)
{
    /* date -s EPOCH  -- set the clock */
    if (argc >= 3 && strcmp(argv[1], "-s") == 0) {
        unsigned int epoch = (unsigned int)strtoul(argv[2], NULL, 10);
        setclock(epoch);
        /* Fall through to print */
    }

    long t = time(NULL);
    if (t == 0) {
        printf("clock not set (use: date -s EPOCH)\n");
        return 1;
    }

    struct {
        int tm_sec,tm_min,tm_hour,tm_mday,tm_mon,tm_year;
        int tm_wday,tm_yday,tm_isdst;
    } *tm = localtime(&t);

    printf("%s %s %2d %02d:%02d:%02d %d\n",
           daynames[tm->tm_wday],
           monnames[tm->tm_mon],
           tm->tm_mday,
           tm->tm_hour,
           tm->tm_min,
           tm->tm_sec,
           tm->tm_year + 1900);

    return 0;
}
