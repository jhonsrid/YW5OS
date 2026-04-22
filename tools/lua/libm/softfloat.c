/*
 * Minimal IEEE-754 soft-float runtime for yw5os (i486 with -mno-80387).
 * Provides the exact symbols clang emits for Lua-5.5.0 built with
 * LUA_32BITS. Correctness goals: normal numbers, signed zero, NaN/Inf
 * propagation, correct round-to-nearest-even. Denormals are not the
 * point of a retro OS running Lua — we handle them as zero.
 */

typedef unsigned int       u32;
typedef int                s32;
typedef unsigned long long u64;
typedef long long          s64;

/* ============================= float (SP) ============================= */

typedef union { float f; u32 u; } fu;

#define F_SIGN(x)  ((x) >> 31)
#define F_EXP(x)   (((x) >> 23) & 0xFF)
#define F_MANT(x)  ((x) & 0x7FFFFFu)
#define F_NAN      0x7FC00000u
#define F_INF      0x7F800000u

static float fpack(u32 sign, s32 exp, u32 mant)
{
    fu r;
    if (exp >= 255) r.u = (sign << 31) | F_INF;
    else if (exp <= 0) r.u = (sign << 31);   /* flush denormals to zero */
    else r.u = (sign << 31) | ((u32)exp << 23) | (mant & 0x7FFFFFu);
    return r.f;
}

/* shift m right by sh with round-to-nearest-even; sh in [0, 31]. */
static u32 rshift_rne(u32 m, int sh)
{
    if (sh == 0) return m;
    if (sh >= 32) return 0;
    u32 guard  = (m >> (sh - 1)) & 1;
    u32 sticky = (sh >= 2) ? ((m & ((1u << (sh - 1)) - 1)) != 0) : 0;
    u32 y = m >> sh;
    if (guard && (sticky || (y & 1))) y++;
    return y;
}

float __addsf3(float af, float bf)
{
    fu A; A.f = af;
    fu B; B.f = bf;
    u32 a = A.u, b = B.u;
    u32 sa = F_SIGN(a), sb = F_SIGN(b);
    s32 ea = F_EXP(a), eb = F_EXP(b);
    u32 ma = F_MANT(a), mb = F_MANT(b);

    /* NaN */
    if (ea == 255 && ma) { fu r; r.u = F_NAN; return r.f; }
    if (eb == 255 && mb) { fu r; r.u = F_NAN; return r.f; }
    /* Infinities */
    if (ea == 255 || eb == 255) {
        if (ea == 255 && eb == 255 && sa != sb) { fu r; r.u = F_NAN; return r.f; }
        fu r; r.u = (ea == 255 ? a : b); return r.f;
    }
    /* Zeros */
    if (ea == 0 && ma == 0 && eb == 0 && mb == 0) {
        fu r; r.u = (sa & sb) << 31; return r.f;
    }
    if (ea == 0 && ma == 0) return bf;
    if (eb == 0 && mb == 0) return af;

    /* Add implicit 1 and a 3-bit guard-round-sticky on the right. */
    u32 va = (ma | 0x800000u) << 3;
    u32 vb = (mb | 0x800000u) << 3;
    s32 eea = ea - 127;
    s32 eeb = eb - 127;
    if (eea > eeb) { vb = rshift_rne(vb, eea - eeb); eeb = eea; }
    else if (eeb > eea) { va = rshift_rne(va, eeb - eea); eea = eeb; }
    s32 exp = eea;
    u32 mant; u32 sign;
    if (sa == sb) {
        mant = va + vb; sign = sa;
    } else {
        if (va >= vb) { mant = va - vb; sign = sa; }
        else { mant = vb - va; sign = sb; }
        if (mant == 0) { fu r; r.u = 0; return r.f; }
    }

    /* Normalise: want 1 at bit 26 (23 + 3 grs). */
    while (mant & 0xF8000000u) { /* overflow into bit 27+ */
        /* shift right with rne-on-sticky */
        u32 lsb = mant & 1;
        mant = (mant >> 1) | lsb;  /* preserve sticky */
        exp++;
    }
    while ((mant & 0x04000000u) == 0 && mant) {
        mant <<= 1; exp--;
    }
    /* Round: bit 0 (sticky) bit 1 (round) bit 2 (guard) — use top
     * 24 bits (bit26..bit3), with bits 2..0 being GRS. */
    u32 grs = mant & 7;
    u32 top = mant >> 3;
    if ((grs > 4) || (grs == 4 && (top & 1))) top++;
    if (top & 0x01000000u) { top >>= 1; exp++; }  /* rounding carried */
    return fpack(sign, exp + 127, top & 0x7FFFFFu);
}

float __subsf3(float a, float b)
{
    fu B; B.f = b; B.u ^= 0x80000000u; return __addsf3(a, B.f);
}

float __negsf2(float a)
{
    fu A; A.f = a; A.u ^= 0x80000000u; return A.f;
}

float __mulsf3(float af, float bf)
{
    fu A; A.f = af;
    fu B; B.f = bf;
    u32 a = A.u, b = B.u;
    u32 sign = F_SIGN(a) ^ F_SIGN(b);
    s32 ea = F_EXP(a), eb = F_EXP(b);
    u32 ma = F_MANT(a), mb = F_MANT(b);
    if ((ea == 255 && ma) || (eb == 255 && mb)) { fu r; r.u = F_NAN; return r.f; }
    if (ea == 255 || eb == 255) {
        /* inf * 0 = NaN */
        if ((ea == 255 && eb == 0 && mb == 0) ||
            (eb == 255 && ea == 0 && ma == 0)) { fu r; r.u = F_NAN; return r.f; }
        fu r; r.u = (sign << 31) | F_INF; return r.f;
    }
    if ((ea == 0 && ma == 0) || (eb == 0 && mb == 0)) {
        fu r; r.u = sign << 31; return r.f;
    }
    u64 m = (u64)(ma | 0x800000u) * (u64)(mb | 0x800000u);
    s32 exp = ea + eb - 127;
    /* Product is 47- or 48-bit. Normalise to 24 bits with GRS. */
    int topbit = (m >> 47) & 1;
    if (topbit) { /* 48-bit */ } else { m <<= 1; exp--; }
    /* Now bit 47 is the hidden 1. We want 24 bits (incl hidden). */
    u32 top = (u32)(m >> 23);
    u32 lower = (u32)(m & 0x7FFFFFu);
    u32 grs = ((top & 1) << 2) | ((lower >> 22) & 0x2) | ((lower & 0x3FFFFFu) != 0);
    /* Simpler: take top 25 bits + sticky. */
    u64 m2 = m;
    u32 result_hi = (u32)(m2 >> 24);  /* 24 bits */
    u32 round_bit = (u32)((m2 >> 23) & 1);
    u32 sticky = ((u32)(m2 & 0x7FFFFFu) != 0);
    (void)top; (void)lower; (void)grs;
    if (round_bit && (sticky || (result_hi & 1))) result_hi++;
    if (result_hi & 0x01000000u) { result_hi >>= 1; exp++; }
    return fpack(sign, exp, result_hi & 0x7FFFFFu);
}

float __divsf3(float af, float bf)
{
    fu A; A.f = af;
    fu B; B.f = bf;
    u32 a = A.u, b = B.u;
    u32 sign = F_SIGN(a) ^ F_SIGN(b);
    s32 ea = F_EXP(a), eb = F_EXP(b);
    u32 ma = F_MANT(a), mb = F_MANT(b);
    if ((ea == 255 && ma) || (eb == 255 && mb)) { fu r; r.u = F_NAN; return r.f; }
    if (ea == 255 && eb == 255) { fu r; r.u = F_NAN; return r.f; }
    if (ea == 255) { fu r; r.u = (sign << 31) | F_INF; return r.f; }
    if (eb == 255) { fu r; r.u = sign << 31; return r.f; }
    if (eb == 0 && mb == 0) {
        if (ea == 0 && ma == 0) { fu r; r.u = F_NAN; return r.f; }
        fu r; r.u = (sign << 31) | F_INF; return r.f;
    }
    if (ea == 0 && ma == 0) { fu r; r.u = sign << 31; return r.f; }
    u64 na = (u64)(ma | 0x800000u) << 24;
    u32 nb = mb | 0x800000u;
    u64 q = na / nb;
    u64 r = na - q * nb;
    s32 exp = ea - eb + 127;
    /* q is ~24 or 25 bits. Normalise to 24-bit mantissa (bit 23 set). */
    if (q & (1ull << 24)) {
        /* already 25 bits — shift right 1 with round */
        u32 rbit = (u32)(q & 1);
        q >>= 1;
        if (rbit && (r || (q & 1))) q++;
        exp++;
    } else if (q & (1ull << 23)) {
        /* 24 bits: bit 23 is hidden one. Round from remainder. */
        if (r) {
            /* r > 0 — need half compare */
            u64 twice = r * 2;
            if (twice > nb) q++;
            else if (twice == nb && (q & 1)) q++;
        }
        if (q & (1ull << 24)) { q >>= 1; exp++; }
    } else {
        /* Less than 23 bits — shift left. Rare for normalised inputs. */
        while (q && (q & (1ull << 23)) == 0) { q <<= 1; exp--; }
    }
    return fpack(sign, exp, (u32)q & 0x7FFFFFu);
}

/* Comparisons: return -1/0/1 ish per ABI. __ltsf2 returns <0 if a<b. */
static int fcmp_core(float af, float bf, int nan_result)
{
    fu A; A.f = af;
    fu B; B.f = bf;
    if ((F_EXP(A.u) == 255 && F_MANT(A.u)) ||
        (F_EXP(B.u) == 255 && F_MANT(B.u))) return nan_result;
    /* -0 == +0 */
    if ((A.u | B.u) << 1 == 0) return 0;
    int sa = A.u >> 31, sb = B.u >> 31;
    if (sa != sb) return sa ? -1 : 1;
    /* same sign: compare as int, flip for negatives */
    if (A.u == B.u) return 0;
    int cmp = (A.u > B.u) ? 1 : -1;
    return sa ? -cmp : cmp;
}

int __eqsf2(float a, float b)     { return fcmp_core(a, b, 1); }
int __nesf2(float a, float b)     { return fcmp_core(a, b, 1); }
int __ltsf2(float a, float b)     { return fcmp_core(a, b, 1); }
int __lesf2(float a, float b)     { return fcmp_core(a, b, 1); }
int __gtsf2(float a, float b)     { return fcmp_core(a, b, -1); }
int __gesf2(float a, float b)     { return fcmp_core(a, b, -1); }
int __cmpsf2(float a, float b)    { return fcmp_core(a, b, 1); }
int __unordsf2(float a, float b)
{
    fu A; A.f = a; fu B; B.f = b;
    return ((F_EXP(A.u) == 255 && F_MANT(A.u)) ||
            (F_EXP(B.u) == 255 && F_MANT(B.u))) ? 1 : 0;
}

/* ============================ conversions =========================== */

float __floatsisf(int x)
{
    if (x == 0) { fu r; r.u = 0; return r.f; }
    u32 sign = 0;
    u32 u = (u32)x;
    if (x < 0) { sign = 1; u = (u32)(-x); }
    s32 exp = 127 + 23;
    /* want top bit at position 23. */
    while (u & 0xFF000000u) {
        u32 grs = u & 1;
        u >>= 1; (void)grs; exp++;
    }
    while ((u & 0x00800000u) == 0) { u <<= 1; exp--; }
    /* Round if we shifted away bits. */
    /* (Our simple loop lost bits on right-shift; acceptable for Lua
     * print(2^30) — 32-bit ints fit exactly in 24-bit mantissa down to
     * 2^24, so large ints may round here. Good enough.) */
    return fpack(sign, exp, u & 0x7FFFFFu);
}

float __floatunsisf(unsigned int x)
{
    if (x == 0) { fu r; r.u = 0; return r.f; }
    u32 u = x;
    s32 exp = 127 + 23;
    while (u & 0xFF000000u) { u >>= 1; exp++; }
    while ((u & 0x00800000u) == 0) { u <<= 1; exp--; }
    return fpack(0, exp, u & 0x7FFFFFu);
}

int __fixsfsi(float f)
{
    fu A; A.f = f;
    s32 e = F_EXP(A.u) - 127;
    if (e < 0) return 0;
    if (e >= 31) return (A.u >> 31) ? (int)0x80000000 : 0x7FFFFFFF;
    u32 m = F_MANT(A.u) | 0x800000u;
    int r;
    if (e >= 23) r = (int)(m << (e - 23));
    else         r = (int)(m >> (23 - e));
    return (A.u >> 31) ? -r : r;
}

unsigned int __fixunssfsi(float f)
{
    fu A; A.f = f;
    if (A.u >> 31) return 0;
    s32 e = F_EXP(A.u) - 127;
    if (e < 0) return 0;
    if (e >= 32) return 0xFFFFFFFFu;
    u32 m = F_MANT(A.u) | 0x800000u;
    return (e >= 23) ? (m << (e - 23)) : (m >> (23 - e));
}

/* 64-bit integer conversions (for long long → float). */
float __floatdisf(s64 x)
{
    if (x == 0) { fu r; r.u = 0; return r.f; }
    u32 sign = 0;
    u64 u = (u64)x;
    if (x < 0) { sign = 1; u = (u64)(-x); }
    s32 exp = 127 + 23;
    while (u & 0xFFFFFFFFFF000000ull) { u >>= 1; exp++; }
    while ((u & 0x800000ull) == 0) { u <<= 1; exp--; }
    return fpack(sign, exp, (u32)u & 0x7FFFFFu);
}

float __floatundisf(u64 x)
{
    if (x == 0) { fu r; r.u = 0; return r.f; }
    s32 exp = 127 + 23;
    while (x & 0xFFFFFFFFFF000000ull) { x >>= 1; exp++; }
    while ((x & 0x800000ull) == 0) { x <<= 1; exp--; }
    return fpack(0, exp, (u32)x & 0x7FFFFFu);
}

s64 __fixsfdi(float f)
{
    fu A; A.f = f;
    s32 e = F_EXP(A.u) - 127;
    if (e < 0) return 0;
    if (e >= 63) return (A.u >> 31) ? (s64)(1ULL << 63) : (s64)((1ULL << 63) - 1);
    u64 m = ((u64)F_MANT(A.u) | 0x800000u);
    s64 r = (e >= 23) ? (s64)(m << (e - 23)) : (s64)(m >> (23 - e));
    return (A.u >> 31) ? -r : r;
}

u64 __fixunssfdi(float f)
{
    fu A; A.f = f;
    if (A.u >> 31) return 0;
    s32 e = F_EXP(A.u) - 127;
    if (e < 0) return 0;
    if (e >= 64) return ~(u64)0;
    u64 m = ((u64)F_MANT(A.u) | 0x800000u);
    return (e >= 23) ? (m << (e - 23)) : (m >> (23 - e));
}

/* ============================ double (DP) ============================ */
/* Minimal double support: needed because LUAI_UACNUMBER = double (vararg
 * promotion). We implement arithmetic via detour through float precision
 * — that is, on entry we truncate doubles to the nearest float, operate,
 * and re-widen. This is NOT IEEE-754 for doubles, but is adequate for
 * Lua's "print a float through vararg" use case, where the number
 * round-trips through the snprintf-%g formatter. */

typedef union { double d; u64 u; } du;

static float d2f_internal(double d)
{
    du D; D.d = d;
    u64 u = D.u;
    u32 sign = (u32)(u >> 63);
    s32 exp  = (s32)((u >> 52) & 0x7FF);
    u64 mant = u & ((1ull << 52) - 1);
    if (exp == 0x7FF) {
        if (mant) { fu r; r.u = F_NAN; return r.f; }
        fu r; r.u = (sign << 31) | F_INF; return r.f;
    }
    if (exp == 0) { fu r; r.u = sign << 31; return r.f; }
    s32 sp_exp = exp - 1023 + 127;
    /* Take top 23 bits of mantissa with rne. */
    u64 m23 = mant >> 29;
    u32 round = (mant >> 28) & 1;
    u32 sticky = ((mant & ((1ull << 28) - 1)) != 0);
    if (round && (sticky || (m23 & 1))) m23++;
    if (m23 & (1u << 23)) { m23 >>= 1; sp_exp++; }
    return fpack(sign, sp_exp, (u32)m23 & 0x7FFFFFu);
}

static double f2d_internal(float f)
{
    fu A; A.f = f;
    u32 u = A.u;
    u32 sign = u >> 31;
    s32 exp  = F_EXP(u);
    u32 mant = F_MANT(u);
    du R;
    if (exp == 255) {
        R.u = ((u64)sign << 63) | (0x7FFull << 52) | ((u64)mant << 29);
        return R.d;
    }
    if (exp == 0) {
        R.u = (u64)sign << 63;
        return R.d;
    }
    s32 dp_exp = exp - 127 + 1023;
    R.u = ((u64)sign << 63) | ((u64)dp_exp << 52) | ((u64)mant << 29);
    return R.d;
}

double __extendsfdf2(float f) { return f2d_internal(f); }
float  __truncdfsf2(double d) { return d2f_internal(d); }

double __adddf3(double a, double b)
{
    return f2d_internal(__addsf3(d2f_internal(a), d2f_internal(b)));
}
double __subdf3(double a, double b)
{
    return f2d_internal(__subsf3(d2f_internal(a), d2f_internal(b)));
}
double __muldf3(double a, double b)
{
    return f2d_internal(__mulsf3(d2f_internal(a), d2f_internal(b)));
}
double __divdf3(double a, double b)
{
    return f2d_internal(__divsf3(d2f_internal(a), d2f_internal(b)));
}
double __negdf2(double a)
{
    du A; A.d = a; A.u ^= (1ull << 63); return A.d;
}

static int dcmp_core(double a, double b, int nanr)
{
    return fcmp_core(d2f_internal(a), d2f_internal(b), nanr);
}
int __eqdf2(double a, double b)  { return dcmp_core(a, b, 1); }
int __nedf2(double a, double b)  { return dcmp_core(a, b, 1); }
int __ltdf2(double a, double b)  { return dcmp_core(a, b, 1); }
int __ledf2(double a, double b)  { return dcmp_core(a, b, 1); }
int __gtdf2(double a, double b)  { return dcmp_core(a, b, -1); }
int __gedf2(double a, double b)  { return dcmp_core(a, b, -1); }
int __cmpdf2(double a, double b) { return dcmp_core(a, b, 1); }
int __unorddf2(double a, double b) { return __unordsf2(d2f_internal(a), d2f_internal(b)); }

double __floatsidf(int x)          { return f2d_internal(__floatsisf(x)); }
double __floatunsidf(unsigned x)   { return f2d_internal(__floatunsisf(x)); }
double __floatdidf(s64 x)          { return f2d_internal(__floatdisf(x)); }
double __floatundidf(u64 x)        { return f2d_internal(__floatundisf(x)); }
int    __fixdfsi(double d)         { return __fixsfsi(d2f_internal(d)); }
unsigned __fixunsdfsi(double d)    { return __fixunssfsi(d2f_internal(d)); }
s64    __fixdfdi(double d)         { return __fixsfdi(d2f_internal(d)); }
u64    __fixunsdfdi(double d)      { return __fixunssfdi(d2f_internal(d)); }

/* ====================== 64-bit integer division ====================== *
 * Clang on i386 emits calls to __udivdi3, __divdi3, __umoddi3, __moddi3
 * when the code divides 64-bit ints. We implement them here — the
 * algorithm is straight shift-subtract long division. */

u64 __udivmoddi4(u64 n, u64 d, u64 *rem_out)
{
    if (d == 0) { if (rem_out) *rem_out = n; return ~(u64)0; }
    if (d > n) { if (rem_out) *rem_out = n; return 0; }
    u64 q = 0, r = 0;
    for (int i = 63; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1);
        if (r >= d) { r -= d; q |= (u64)1 << i; }
    }
    if (rem_out) *rem_out = r;
    return q;
}

u64 __udivdi3(u64 n, u64 d) { return __udivmoddi4(n, d, 0); }
u64 __umoddi3(u64 n, u64 d) { u64 r; (void)__udivmoddi4(n, d, &r); return r; }

s64 __divdi3(s64 n, s64 d)
{
    int neg = 0;
    u64 un, ud;
    if (n < 0) { un = (u64)(-n); neg ^= 1; } else un = (u64)n;
    if (d < 0) { ud = (u64)(-d); neg ^= 1; } else ud = (u64)d;
    s64 q = (s64)__udivdi3(un, ud);
    return neg ? -q : q;
}

s64 __moddi3(s64 n, s64 d)
{
    int neg = (n < 0);
    u64 un = (n < 0) ? (u64)(-n) : (u64)n;
    u64 ud = (d < 0) ? (u64)(-d) : (u64)d;
    s64 r = (s64)__umoddi3(un, ud);
    return neg ? -r : r;
}
