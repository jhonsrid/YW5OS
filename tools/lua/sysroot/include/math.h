#ifndef _YW5OS_MATH_H
#define _YW5OS_MATH_H

/* yw5os math.h. Lua is now built with LUA_NUMBER = double and the
 * x87 FPU, so the canonical implementations are the plain-name
 * doubles; the f-suffixed ones are thin float<->double wrappers.
 *
 * IMPORTANT: every C function used from Lua must be declared here.
 * If a prototype is missing, clang silently emits an implicit
 * `int foo(int)` declaration (we have -Wno-implicit-function-declaration)
 * and reads the return value from EAX instead of the FPU stack -- this
 * was the cos()/sin() returning 1 bug that made all bananas fly at 45.
 */

float  floorf(float x);
float  ceilf(float x);
float  truncf(float x);
float  fabsf(float x);
float  fmodf(float x, float y);
float  sqrtf(float x);
float  ldexpf(float x, int e);
float  frexpf(float x, int *e);
float  modff(float x, float *ip);
float  expf(float x);
float  logf(float x);
float  log2f(float x);
float  log10f(float x);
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
double trunc(double x);
double fabs(double x);
double fmod(double x, double y);
double sqrt(double x);
double ldexp(double x, int e);
double frexp(double x, int *e);
double modf(double x, double *ip);
double exp(double x);
double log(double x);
double log2(double x);
double log10(double x);
double pow(double x, double y);
double sin(double x);
double cos(double x);
double tan(double x);
double asin(double x);
double acos(double x);
double atan(double x);
double atan2(double y, double x);
double sinh(double x);
double cosh(double x);
double tanh(double x);

#define HUGE_VALF  (__builtin_huge_valf())
#define HUGE_VAL   (__builtin_huge_val())

#endif
