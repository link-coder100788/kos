// 128-bit integer division, which clang turns `/` and `%` on __int128
// into calls to (normally from its compiler-rt library, which KOS
// programs don't link). tcc has no __int128, so it skips this file.

#ifndef __TINYC__

typedef unsigned __int128 u128;
typedef __int128 i128;

// Leading zero bits of x (not 0).
static int clz128(u128 x) {
    unsigned long long hi = (unsigned long long)(x >> 64);
    return hi ? __builtin_clzll(hi) : 64 + __builtin_clzll((unsigned long long)x);
}

// n / d and n % d (into *rem), by shifting and subtracting one bit at a
// time, after a quick answer when both fit in 64 bits. d must not be 0.
static u128 udivmod(u128 n, u128 d, u128* rem) {
    if ((n >> 64) == 0 && (d >> 64) == 0) {
        unsigned long long a = (unsigned long long)n, b = (unsigned long long)d;
        if (rem) *rem = a % b;
        return a / b;
    }
    if (d > n) {
        if (rem) *rem = n;
        return 0;
    }
    // Line d up under n's top bit, then bring it down one bit at a time.
    int shift = clz128(d) - clz128(n);
    u128 q = 0;
    d <<= shift;
    for (; shift >= 0; shift--) {
        q <<= 1;
        if (n >= d) {
            n -= d;
            q |= 1;
        }
        d >>= 1;
    }
    if (rem) *rem = n;
    return q;
}

u128 __udivti3(u128 n, u128 d) {
    return udivmod(n, d, 0);
}

u128 __umodti3(u128 n, u128 d) {
    u128 r;
    udivmod(n, d, &r);
    return r;
}

u128 __udivmodti4(u128 n, u128 d, u128* rem) {
    return udivmod(n, d, rem);
}

// Signed: divide the magnitudes; the quotient is negative if the signs
// differ, the remainder takes n's sign (as C's % does).
i128 __divti3(i128 n, i128 d) {
    u128 un = n < 0 ? -(u128)n : (u128)n, ud = d < 0 ? -(u128)d : (u128)d;
    u128 q = udivmod(un, ud, 0);
    return (n < 0) != (d < 0) ? -(i128)q : (i128)q;
}

i128 __modti3(i128 n, i128 d) {
    u128 un = n < 0 ? -(u128)n : (u128)n, ud = d < 0 ? -(u128)d : (u128)d, r;
    udivmod(un, ud, &r);
    return n < 0 ? -(i128)r : (i128)r;
}

#endif
