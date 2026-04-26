/*
 * 64-bit integer division/modulo helpers for clang on i386.
 *
 * The 80386/486 ISA can't divide 64-bit operands; clang lowers
 * `long long / long long` (etc.) into calls to the compiler-rt names
 * below. Only Lua's hardware module (yw5os_hw.c) uses 64-bit ints
 * today -- mostly for sample-count arithmetic in the audio path.
 *
 * Algorithm: textbook shift-subtract long division. Plenty fast for
 * the few call sites we have; not in any hot loop.
 *
 * (The float side of soft-float used to live alongside these in
 * `softfloat.c`. Once Lua moved to native x87 doubles the float
 * helpers became dead code and were dropped; only these int helpers
 * are still needed.)
 */

typedef unsigned long long u64;
typedef long long          s64;

u64 __udivmoddi4(u64 n, u64 d, u64 *rem_out)
{
    if (d == 0) { if (rem_out) *rem_out = n; return ~(u64)0; }
    if (d > n)  { if (rem_out) *rem_out = n; return 0; }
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
