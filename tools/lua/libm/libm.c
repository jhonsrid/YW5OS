/*
 * libm for yw5os Lua. Targets the 80387 FPU (486DX or above). All
 * core operations are single-instruction x87 -- IEEE-754-correct to
 * the FPU's accuracy (typically ~1 ulp). The Lua build sets
 * LUA_NUMBER = double, so the double-precision entry points are the
 * canonical implementations; the float-suffixed wrappers convert
 * single -> 80-bit -> single via the natural fld/fstp widths.
 *
 * For each function the FPU stack is balanced: depth in == depth
 * out (mostly 1 in -> 1 out via "=t"/"0"). Multi-step asm blocks
 * carefully track stack ops so the compiler's scratch slots above
 * st(0) survive.
 */

#include <stddef.h>

/* ---- Single-input, single-output FPU primitives ---- */

double fabs(double x)
{
    double r;
    __asm__("fabs" : "=t"(r) : "0"(x));
    return r;
}

double sqrt(double x)
{
    double r;
    __asm__("fsqrt" : "=t"(r) : "0"(x));
    return r;
}

/* Round-using-frndint with explicit control word. C standard says
 * floor/ceil/trunc don't depend on the current rounding mode, so we
 * save+set+restore. */
static double rint_with_rc(double x, unsigned short rc_bits)
{
    unsigned short cw_orig, cw_new;
    double r;
    __asm__ volatile("fnstcw %0" : "=m"(cw_orig));
    cw_new = (unsigned short)((cw_orig & ~0x0c00u) | rc_bits);
    __asm__ volatile("fldcw %0" : : "m"(cw_new));
    __asm__ volatile("frndint" : "=t"(r) : "0"(x));
    __asm__ volatile("fldcw %0" : : "m"(cw_orig));
    return r;
}

double floor(double x) { return rint_with_rc(x, 0x0400); }   /* round down */
double ceil (double x) { return rint_with_rc(x, 0x0800); }   /* round up   */
double trunc(double x) { return rint_with_rc(x, 0x0c00); }   /* truncate   */

/* fmod via fprem. Loops while C2 (incomplete reduction) flag set. */
double fmod(double x, double y)
{
    double r;
    __asm__ volatile(
        "1: fprem\n\t"
        "fnstsw %%ax\n\t"
        "testb $0x04, %%ah\n\t"
        "jnz 1b\n\t"
        "fstp %%st(1)\n\t"          /* drop the divisor, keep remainder */
        : "=t"(r) : "0"(x), "u"(y) : "ax", "st(1)"
    );
    return r;
}

double modf(double x, double *iptr)
{
    double ip = trunc(x);
    *iptr = ip;
    return x - ip;
}

double ldexp(double x, int n)
{
    double r;
    double dn = (double)n;          /* fscale wants st(1) as a float */
    __asm__ volatile(
        "fscale\n\t"                /* st0 = x * 2^trunc(st1) */
        "fstp %%st(1)\n\t"          /* drop dn, keep result    */
        : "=t"(r) : "0"(x), "u"(dn) : "st(1)"
    );
    return r;
}

double frexp(double x, int *e)
{
    /* fxtract: input st0=x, output st0=mantissa in [1,2), st1=exponent.
     * C frexp wants mantissa in [0.5, 1), so halve and bump exponent. */
    if (x == 0.0) { *e = 0; return 0.0; }
    double m, ex;
    __asm__ volatile("fxtract" : "=t"(m), "=u"(ex) : "0"(x));
    *e = (int)ex + 1;
    return m * 0.5;
}

/* ---- Trig (small-argument case; fsin/fcos/fptan are accurate to
 *      ~1 ulp for |x| < ~2^32). For very large arguments the 387's
 *      reduction by an internal pi approximation loses precision; Lua
 *      scripts almost never push past that threshold so we don't pay
 *      for explicit reduction. ---- */

double sin(double x)
{
    double r;
    __asm__("fsin" : "=t"(r) : "0"(x));
    return r;
}

double cos(double x)
{
    double r;
    __asm__("fcos" : "=t"(r) : "0"(x));
    return r;
}

double tan(double x)
{
    /* fptan computes tan(st0) and pushes 1.0 (legacy convention).
     * Pop the spurious 1.0 to leave just the result. */
    double r;
    __asm__ volatile(
        "fptan\n\t"
        "fstp %%st(0)\n\t"
        : "=t"(r) : "0"(x)
    );
    return r;
}

/* fpatan computes atan(st1/st0) with full quadrant info, then pops both. */
double atan2(double y, double x)
{
    double r;
    __asm__ volatile("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)");
    return r;
}

double atan(double x)
{
    /* atan(x) = atan2(x, 1) */
    return atan2(x, 1.0);
}

double asin(double x) { return atan2(x, sqrt(1.0 - x * x)); }
double acos(double x) { return atan2(sqrt(1.0 - x * x), x); }

/* ---- exp / log family ----
 *
 * exp(x) = 2^(x * log2(e)).
 *   y = x * log2(e)
 *   yi = round(y), yf = y - yi (in [-0.5, 0.5], inside f2xm1's domain)
 *   2^y = (1 + f2xm1(yf)) * 2^yi   [via fscale]
 *
 * log(x)   = ln(2) * log2(x)   via fyl2x
 * log10(x) = log10(2) * log2(x) via fyl2x with constant log10(2)
 * log2(x)  = 1 * log2(x)        via fyl2x with constant 1
 */

double exp(double x)
{
    double r;
    __asm__ volatile(
        "fldl2e\n\t"                       /* st0=log2e, st1=x         */
        "fmulp\n\t"                        /* st0=y=x*log2e            */
        "fld %%st(0)\n\t"                  /* st0=y, st1=y             */
        "frndint\n\t"                      /* st0=yi=round(y), st1=y   */
        "fsub %%st(0), %%st(1)\n\t"        /* st0=yi, st1=yf=y-yi      */
        "fxch %%st(1)\n\t"                 /* st0=yf, st1=yi           */
        "f2xm1\n\t"                        /* st0=2^yf-1, st1=yi       */
        "fld1\n\t"                         /* st0=1, st1=2^yf-1, st2=yi */
        "faddp\n\t"                        /* st0=2^yf, st1=yi          */
        "fscale\n\t"                       /* st0=2^yf*2^yi=exp(x)      */
        "fstp %%st(1)\n\t"                 /* drop yi                   */
        : "=t"(r) : "0"(x)
    );
    return r;
}

double log(double x)
{
    double r;
    __asm__ volatile(
        "fldln2\n\t"                       /* st0=ln2, st1=x */
        "fxch\n\t"                         /* st0=x,   st1=ln2 */
        "fyl2x\n\t"                        /* st0 = ln2 * log2(x) = ln(x) */
        : "=t"(r) : "0"(x)
    );
    return r;
}

double log2(double x)
{
    double r;
    __asm__ volatile(
        "fld1\n\t"
        "fxch\n\t"
        "fyl2x\n\t"
        : "=t"(r) : "0"(x)
    );
    return r;
}

double log10(double x)
{
    double r;
    __asm__ volatile(
        "fldlg2\n\t"                       /* log10(2) */
        "fxch\n\t"
        "fyl2x\n\t"
        : "=t"(r) : "0"(x)
    );
    return r;
}

/* pow(x, y) = 2^(y * log2(x)) for x > 0.
 * Negative base is only real-valued for integer y (sign by parity). */
double pow(double x, double y)
{
    if (y == 0.0) return 1.0;
    if (x == 0.0) return 0.0;
    if (x < 0.0) {
        double yi;
        __asm__("frndint" : "=t"(yi) : "0"(y));
        if (yi != y) {
            double nan = 0.0;
            return nan / nan;              /* yields NaN with masked /0 */
        }
        double r = pow(-x, y);
        long long n = (long long)yi;
        return (n & 1) ? -r : r;
    }
    /* x > 0 */
    double r;
    __asm__ volatile(
        "fyl2x\n\t"                        /* st0=z=y*log2(x), pops y,x */
        "fld %%st(0)\n\t"                  /* st0=z, st1=z              */
        "frndint\n\t"                      /* st0=zi, st1=z             */
        "fsub %%st(0), %%st(1)\n\t"        /* st0=zi, st1=zf            */
        "fxch %%st(1)\n\t"                 /* st0=zf, st1=zi            */
        "f2xm1\n\t"
        "fld1\n\t"
        "faddp\n\t"                        /* st0=2^zf, st1=zi          */
        "fscale\n\t"                       /* st0=2^z=x^y               */
        "fstp %%st(1)\n\t"
        : "=t"(r) : "0"(x), "u"(y) : "st(1)"
    );
    return r;
}

/* ---- Hyperbolics (composed from exp) ---- */

double sinh(double x) { double e = exp(x); return (e - 1.0/e) * 0.5; }
double cosh(double x) { double e = exp(x); return (e + 1.0/e) * 0.5; }
double tanh(double x) {
    double e2 = exp(x + x);
    return (e2 - 1.0) / (e2 + 1.0);
}

/* ---- Single-precision wrappers. Just float<->double conversions
 *      around the double primitives; the 387 always works at 80 bits
 *      internally, so float is no faster than double here. ---- */

float fabsf(float x)              { return (float)fabs((double)x); }
float sqrtf(float x)              { return (float)sqrt((double)x); }
float floorf(float x)             { return (float)floor((double)x); }
float ceilf(float x)              { return (float)ceil((double)x); }
float truncf(float x)             { return (float)trunc((double)x); }
float fmodf(float x, float y)     { return (float)fmod((double)x, (double)y); }
float modff(float x, float *ip)   {
    double dip;
    float r = (float)modf((double)x, &dip);
    *ip = (float)dip;
    return r;
}
float ldexpf(float x, int n)      { return (float)ldexp((double)x, n); }
float frexpf(float x, int *e)     { return (float)frexp((double)x, e); }

float sinf(float x)               { return (float)sin((double)x); }
float cosf(float x)               { return (float)cos((double)x); }
float tanf(float x)               { return (float)tan((double)x); }
float asinf(float x)              { return (float)asin((double)x); }
float acosf(float x)              { return (float)acos((double)x); }
float atanf(float x)              { return (float)atan((double)x); }
float atan2f(float y, float x)    { return (float)atan2((double)y, (double)x); }

float expf(float x)               { return (float)exp((double)x); }
float logf(float x)               { return (float)log((double)x); }
float log2f(float x)              { return (float)log2((double)x); }
float log10f(float x)             { return (float)log10((double)x); }
float powf(float x, float y)      { return (float)pow((double)x, (double)y); }

float sinhf(float x)              { return (float)sinh((double)x); }
float coshf(float x)              { return (float)cosh((double)x); }
float tanhf(float x)              { return (float)tanh((double)x); }
