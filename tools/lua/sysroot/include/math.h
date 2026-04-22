#ifndef _YW5OS_MATH_H
#define _YW5OS_MATH_H

/* Lua is built with LUA_32BITS: lua_Number = float. We only actually
 * implement the single-precision (f-suffixed) variants in libm.c. The
 * plain-name ones exist as thin doubles-backed wrappers mostly to
 * satisfy any accidental double path. */

float  floorf(float x);
float  ceilf(float x);
float  fabsf(float x);
float  fmodf(float x, float y);
float  sqrtf(float x);
float  ldexpf(float x, int e);
float  frexpf(float x, int *e);
float  modff(float x, float *ip);
float  expf(float x);
float  logf(float x);
float  powf(float x, float y);
float  sinf(float x);
float  cosf(float x);
float  tanf(float x);
float  asinf(float x);
float  acosf(float x);
float  atanf(float x);
float  atan2f(float y, float x);
float  sinhf(float x);
float  coshf(float x);
float  tanhf(float x);

double floor(double x);
double ceil(double x);
double fabs(double x);
double fmod(double x, double y);
double sqrt(double x);
double ldexp(double x, int e);
double frexp(double x, int *e);
double modf(double x, double *ip);
double pow(double x, double y);

/* Single- and double-precision "huge value" — used as +infinity by Lua. */
#define HUGE_VALF  (__builtin_huge_valf())
#define HUGE_VAL   (__builtin_huge_val())

#endif
