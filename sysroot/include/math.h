#ifndef _MATH_H
#define _MATH_H
#define HUGE_VAL (__builtin_huge_val())
double ldexp(double x, int exp);
double strtod(const char *s, char **endp);
long double strtold(const char *s, char **endp);
#endif
