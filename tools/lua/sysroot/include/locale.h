#ifndef _YW5OS_LOCALE_H
#define _YW5OS_LOCALE_H

/* Lua consults localeconv()->decimal_point[0] and calls setlocale.
 * We fix the C locale: decimal point is '.'. */
struct lconv {
    char *decimal_point;
    char *thousands_sep;
    char *grouping;
};

#define LC_ALL      0
#define LC_COLLATE  1
#define LC_CTYPE    2
#define LC_MONETARY 3
#define LC_NUMERIC  4
#define LC_TIME     5

char *setlocale(int category, const char *locale);
struct lconv *localeconv(void);

#endif
