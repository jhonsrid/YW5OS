/*
 * Minimal libm for yw5os Lua. All functions are single-precision —
 * luaconf.h ties l_mathop to the f-suffixed variants. We still provide
 * a handful of double-precision aliases so Lua's rare double paths
 * (format strings, varargs) link.
 *
 * Algorithms prioritise size and simplicity over precision; acceptable
 * for Lua print()/math.* on a 486.
 */

typedef union { float f; unsigned int u; } fu;
typedef unsigned int u32;

#define F_SIGN(x)  ((x) >> 31)
#define F_EXP(x)   (((x) >> 23) & 0xFF)
#define F_MANT(x)  ((x) & 0x7FFFFFu)
#define F_INF      0x7F800000u
#define F_NAN      0x7FC00000u

static int f_is_nan(float x) { fu A; A.f = x; return F_EXP(A.u) == 255 && F_MANT(A.u); }
static int f_is_inf(float x) { fu A; A.f = x; return F_EXP(A.u) == 255 && !F_MANT(A.u); }

/* Forward decls from softfloat.c */
float __addsf3(float, float);
float __subsf3(float, float);
float __mulsf3(float, float);
float __divsf3(float, float);
float __negsf2(float);
int   __ltsf2(float, float);
float __floatsisf(int);
int   __fixsfsi(float);

float fabsf(float x)
{
    fu A; A.f = x; A.u &= 0x7FFFFFFFu; return A.f;
}

float floorf(float x)
{
    fu A; A.f = x;
    int sign = F_SIGN(A.u);
    int exp  = F_EXP(A.u) - 127;
    if (exp < 0) {
        /* |x| < 1 */
        if (A.u == 0 || A.u == 0x80000000u) return x;
        return sign ? -1.0f : 0.0f;
    }
    if (exp >= 23) return x;  /* integer or inf/nan */
    u32 mask = (1u << (23 - exp)) - 1;
    if ((A.u & mask) == 0) return x;
    if (sign) A.u += (1u << (23 - exp));
    A.u &= ~mask;
    return A.f;
}

float ceilf(float x)  { return -floorf(-x); }

float truncf(float x)
{
    fu A; A.f = x;
    int exp = F_EXP(A.u) - 127;
    if (exp < 0) { A.u &= 0x80000000u; return A.f; }
    if (exp >= 23) return x;
    u32 mask = (1u << (23 - exp)) - 1;
    A.u &= ~mask;
    return A.f;
}

float modff(float x, float *ip)
{
    float t = truncf(x);
    *ip = t;
    return __subsf3(x, t);
}

float fmodf(float x, float y)
{
    if (y == 0.0f || f_is_nan(x) || f_is_nan(y) || f_is_inf(x)) {
        fu r; r.u = F_NAN; return r.f;
    }
    if (f_is_inf(y)) return x;
    float q = __divsf3(x, y);
    float t = truncf(q);
    return __subsf3(x, __mulsf3(t, y));
}

float ldexpf(float x, int n)
{
    fu A; A.f = x;
    if (A.u == 0 || A.u == 0x80000000u) return x;
    if (F_EXP(A.u) == 255) return x;
    int e = F_EXP(A.u) + n;
    if (e <= 0)   { fu r; r.u = A.u & 0x80000000u; return r.f; }
    if (e >= 255) { fu r; r.u = (A.u & 0x80000000u) | F_INF; return r.f; }
    A.u = (A.u & 0x807FFFFFu) | ((u32)e << 23);
    return A.f;
}

float frexpf(float x, int *e)
{
    fu A; A.f = x;
    if (A.u == 0 || A.u == 0x80000000u) { *e = 0; return x; }
    if (F_EXP(A.u) == 255) { *e = 0; return x; }
    *e = F_EXP(A.u) - 126;
    A.u = (A.u & 0x807FFFFFu) | ((u32)126 << 23);
    return A.f;
}

/* sqrtf via Newton-Raphson, 6 iterations ≈ single-precision. */
float sqrtf(float x)
{
    fu A; A.f = x;
    if (F_SIGN(A.u) && A.u != 0x80000000u) { fu r; r.u = F_NAN; return r.f; }
    if (A.u == 0 || A.u == 0x80000000u) return x;
    if (F_EXP(A.u) == 255) return x;

    /* Initial guess via bit magic. */
    fu g; g.u = (A.u >> 1) + (0x3F800000u >> 1);
    float y = g.f;
    /* 6 Newton iterations: y = 0.5 * (y + x/y) */
    for (int i = 0; i < 6; i++) {
        float q = __divsf3(x, y);
        y = __mulsf3(__addsf3(y, q), 0.5f);
    }
    return y;
}

/* Minimal transcendentals: range-reduce + polynomial. Accuracy a few
 * ulps — adequate for demo, not suitable for scientific use. */

static const float F_LN2   = 0.6931471805599453f;
static const float F_LOG2E = 1.4426950408889634f;
static const float F_PI    = 3.1415926535897932f;
static const float F_PI_2  = 1.5707963267948966f;

/* exp(x) = 2^(x/ln2). Split into integer n and fractional part r,
 * evaluate 2^r via Horner polynomial over [-0.5, 0.5]. */
float expf(float x)
{
    if (f_is_nan(x)) { fu r; r.u = F_NAN; return r.f; }
    if (__ltsf2(x, -87.0f) < 0) return 0.0f;
    if (__ltsf2(88.0f, x) < 0) { fu r; r.u = F_INF; return r.f; }
    float t = __mulsf3(x, F_LOG2E);
    float n = truncf(t);
    float r = __subsf3(t, n);
    if (__ltsf2(0.5f, r) < 0) { r = __subsf3(r, 1.0f); n = __addsf3(n, 1.0f); }
    else if (__ltsf2(r, -0.5f) < 0) { r = __addsf3(r, 1.0f); n = __subsf3(n, 1.0f); }
    /* 2^r ≈ 1 + r*ln2 + (r*ln2)^2/2! + ... evaluated via Horner */
    float y = 1.0f;
    float rln2 = __mulsf3(r, F_LN2);
    /* Horner up to x^6 */
    float c1 = 1.0f / 720.0f;
    y = __addsf3(__mulsf3(y, rln2), __mulsf3(c1, 1.0f));
    y = __addsf3(rln2, 1.0f); /* simpler: exp(r*ln2) ≈ Taylor */
    float term = rln2, sum = 1.0f + rln2;
    for (int k = 2; k < 10; k++) {
        term = __divsf3(__mulsf3(term, rln2), __floatsisf(k));
        sum = __addsf3(sum, term);
    }
    return ldexpf(sum, __fixsfsi(n));
}

/* log(x) = ln(m * 2^e) = e*ln2 + ln(m) with m in [1, 2). */
float logf(float x)
{
    if (f_is_nan(x) || __ltsf2(x, 0.0f) < 0) { fu r; r.u = F_NAN; return r.f; }
    if (x == 0.0f) { fu r; r.u = 0xFF800000u; return r.f; }  /* -inf */
    int e;
    float m = frexpf(x, &e);  /* m in [0.5, 1) */
    /* shift to [1, 2) */
    m = __addsf3(m, m); e--;
    /* ln(m) via atanh series: u = (m-1)/(m+1); ln(m) = 2*(u + u^3/3 + u^5/5 + ...) */
    float u = __divsf3(__subsf3(m, 1.0f), __addsf3(m, 1.0f));
    float u2 = __mulsf3(u, u);
    float term = u, sum = u;
    for (int k = 1; k < 12; k++) {
        term = __mulsf3(term, u2);
        sum = __addsf3(sum, __divsf3(term, __floatsisf(2*k + 1)));
    }
    return __addsf3(__addsf3(sum, sum), __mulsf3(__floatsisf(e), F_LN2));
}

float powf(float x, float y)
{
    if (y == 0.0f) return 1.0f;
    if (x == 0.0f) return 0.0f;
    if (__ltsf2(x, 0.0f) < 0) {
        /* integer y: sign based on parity */
        float yt = truncf(y);
        if (__subsf3(yt, y) != 0.0f) { fu r; r.u = F_NAN; return r.f; }
        float r = expf(__mulsf3(y, logf(-x)));
        int ii = __fixsfsi(yt);
        return (ii & 1) ? -r : r;
    }
    return expf(__mulsf3(y, logf(x)));
}

/* sin/cos via range reduction to [-pi/4, pi/4] and Taylor polynomial. */
static float sin_core(float x)
{
    float x2 = __mulsf3(x, x);
    /* x - x^3/6 + x^5/120 - x^7/5040 + x^9/362880 - x^11/39916800 */
    float t = x, s = x;
    float denom[5] = {6.0f, 120.0f, 5040.0f, 362880.0f, 39916800.0f};
    int sign = 1;
    for (int k = 0; k < 5; k++) {
        t = __mulsf3(__mulsf3(t, x2), 1.0f);
        sign = -sign;
        s = (sign > 0) ? __addsf3(s, __divsf3(t, denom[k]))
                       : __subsf3(s, __divsf3(t, denom[k]));
    }
    return s;
}

static float cos_core(float x)
{
    float x2 = __mulsf3(x, x);
    float t = 1.0f, s = 1.0f;
    float denom[5] = {2.0f, 24.0f, 720.0f, 40320.0f, 3628800.0f};
    int sign = 1;
    for (int k = 0; k < 5; k++) {
        t = __mulsf3(t, x2);
        sign = -sign;
        s = (sign > 0) ? __addsf3(s, __divsf3(t, denom[k]))
                       : __subsf3(s, __divsf3(t, denom[k]));
    }
    return s;
}

float sinf(float x)
{
    float t = __divsf3(x, F_PI);
    float n = truncf(__addsf3(t, (__ltsf2(t, 0.0f) < 0) ? -0.5f : 0.5f));
    float r = __subsf3(x, __mulsf3(n, F_PI));    /* r in (-pi/2, pi/2] */
    int ni = __fixsfsi(n);
    float s = sin_core(r);
    return (ni & 1) ? __negsf2(s) : s;
}

float cosf(float x)
{
    float t = __divsf3(x, F_PI);
    float n = truncf(__addsf3(t, (__ltsf2(t, 0.0f) < 0) ? -0.5f : 0.5f));
    float r = __subsf3(x, __mulsf3(n, F_PI));
    int ni = __fixsfsi(n);
    float c = cos_core(r);
    return (ni & 1) ? __negsf2(c) : c;
}

float tanf(float x)   { return __divsf3(sinf(x), cosf(x)); }

/* atan via Taylor-ish, with reduction |x|<=1. atan(x) for |x|>1 uses
 * atan(x) = pi/2 - atan(1/x). Series: x - x^3/3 + x^5/5 - ... (slow
 * near |x|=1 but acceptable for demo). */
float atanf(float x)
{
    if (f_is_nan(x)) return x;
    int sign = 0;
    if (__ltsf2(x, 0.0f) < 0) { sign = 1; x = __negsf2(x); }
    int inv = 0;
    if (__ltsf2(1.0f, x) < 0) { inv = 1; x = __divsf3(1.0f, x); }
    float x2 = __mulsf3(x, x);
    float t = x, s = x;
    int parity = 1;
    for (int k = 1; k < 30; k++) {
        t = __mulsf3(t, x2);
        parity = -parity;
        float term = __divsf3(t, __floatsisf(2*k + 1));
        s = (parity > 0) ? __addsf3(s, term) : __subsf3(s, term);
    }
    if (inv) s = __subsf3(F_PI_2, s);
    return sign ? __negsf2(s) : s;
}

float atan2f(float y, float x)
{
    if (x == 0.0f) {
        if (y == 0.0f) return 0.0f;
        return (__ltsf2(y, 0.0f) < 0) ? __negsf2(F_PI_2) : F_PI_2;
    }
    float a = atanf(__divsf3(y, x));
    if (__ltsf2(x, 0.0f) < 0) {
        if (__ltsf2(y, 0.0f) < 0) a = __subsf3(a, F_PI);
        else                       a = __addsf3(a, F_PI);
    }
    return a;
}

float asinf(float x)  { return atan2f(x, sqrtf(__subsf3(1.0f, __mulsf3(x, x)))); }
float acosf(float x)  { return atan2f(sqrtf(__subsf3(1.0f, __mulsf3(x, x))), x); }

float sinhf(float x)  { float ex = expf(x); return __mulsf3(__subsf3(ex, __divsf3(1.0f, ex)), 0.5f); }
float coshf(float x)  { float ex = expf(x); return __mulsf3(__addsf3(ex, __divsf3(1.0f, ex)), 0.5f); }
float tanhf(float x)  { return __divsf3(sinhf(x), coshf(x)); }

static const float F_LN10 = 2.302585092994046f;
float log10f(float x) { return __divsf3(logf(x), F_LN10); }

/* ------ double-precision aliases (hand off to float internally) ------ */

float __truncdfsf2(double);
double __extendsfdf2(float);

double fabs(double x)  { return __extendsfdf2(fabsf(__truncdfsf2(x))); }
double floor(double x) { return __extendsfdf2(floorf(__truncdfsf2(x))); }
double ceil(double x)  { return __extendsfdf2(ceilf(__truncdfsf2(x))); }
double sqrt(double x)  { return __extendsfdf2(sqrtf(__truncdfsf2(x))); }
double fmod(double x, double y)
                       { return __extendsfdf2(fmodf(__truncdfsf2(x), __truncdfsf2(y))); }
double pow(double x, double y)
                       { return __extendsfdf2(powf(__truncdfsf2(x), __truncdfsf2(y))); }
double ldexp(double x, int n)
                       { return __extendsfdf2(ldexpf(__truncdfsf2(x), n)); }
double frexp(double x, int *e)
                       { return __extendsfdf2(frexpf(__truncdfsf2(x), e)); }
double modf(double x, double *ip)
{
    float f;
    float r = modff(__truncdfsf2(x), &f);
    *ip = __extendsfdf2(f);
    return __extendsfdf2(r);
}
double log10(double x) { return __extendsfdf2(log10f(__truncdfsf2(x))); }
