// Maths functions from scratch. The CPU only does + - * / and square
// roots in hardware; everything else is built from those.
//
// (sqrt and the rounding functions are single instructions.)
//
// Each other function uses the same two-step recipe:
//   1. Range reduction: use an exact identity to turn any input into an
//      equivalent small one (sin repeats every 2*pi; e^x = 2^k * e^r).
//   2. A polynomial: on a small range, a few terms of the function's
//      Taylor series are accurate to the last bit of a double.

#include <stdint.h>
#include "math.h"

// Doubles as their bits, for building and taking apart numbers directly:
// 1 sign bit, 11 exponent bits (biased by 1023), 52 fraction bits.
typedef union {
    double d;
    uint64_t u;
} bits_t;

static const double INF = 1.0 / 0.0;
#define NAN_VALUE (0.0 / 0.0)

// ln(2) split in two: HI has trailing zero bits, so k * HI is exact for
// the k we use, and LO holds the rest. Subtracting them separately keeps
// precision that x - k * ln2 in one step would round away (Cody and Waite).
static const double LN2_HI = 6.93147180369123816490e-01;
static const double LN2_LO = 1.90821492927058770002e-10;
static const double INV_LN2 = 1.44269504088896338700e+00;
static const double INV_LN10 = 4.34294481903251827651e-01;

// pi/2 in three parts, for the same reason.
static const double PIO2_1 = 1.57079632673412561417e+00;
static const double PIO2_2 = 6.07710050630396597660e-11;
static const double PIO2_3 = 2.02226624879595063154e-21;
static const double TWO_OVER_PI = 6.36619772367581382433e-01;

static double round_nearest(double x) {
    return (double)(int64_t)(x >= 0 ? x + 0.5 : x - 0.5);
}

// 2^k as a double, built from its bits: the exponent field is k + 1023.
static double pow2(int k) {
    bits_t b;
    b.u = (uint64_t)(k + 1023) << 52;
    return b.d;
}

// ---- exp ------------------------------------------------------------------------
// e^x = e^(k*ln2 + r) = 2^k * e^r, choosing k so that |r| <= ln2/2 = 0.35.
// 2^k is free (it's just the exponent bits), and on |r| <= 0.35 the Taylor
// series 1 + r + r^2/2! + ... + r^13/13! is accurate to about 1e-18.

double exp(double x) {
    if (x != x) return x;            // NaN
    if (x > 709.78) return INF;       // beyond the largest double
    if (x < -745.14) return 0.0;      // below the smallest
    int k = (int)round_nearest(x * INV_LN2);
    double r = (x - k * LN2_HI) - k * LN2_LO;
    // Horner's method: 1 + r(1 + r/2(1 + r/3(...))), from the inside out.
    double sum = 1.0;
    for (int n = 13; n >= 1; n--) sum = 1.0 + sum * r / n;
    // Apply 2^k in two halves, so neither factor overflows on its own
    // (k can reach about +-1075 near the ends of the range).
    int k1 = k / 2;
    return sum * pow2(k1) * pow2(k - k1);
}

// ---- log --------------------------------------------------------------------------
// Split x = m * 2^e (the exponent bits give e), so ln x = e*ln2 + ln m,
// with m kept in [0.71, 1.41]. Then with s = (m-1)/(m+1), which is at most
// 0.172 there:  ln m = 2(s + s^3/3 + s^5/5 + ...)  converges very fast.

double log(double x) {
    if (x != x) return x;
    if (x < 0) return NAN_VALUE;
    if (x == 0) return -INF;
    if (x == INF) return INF;
    bits_t b = { .d = x };
    int e = (int)((b.u >> 52) & 0x7ff) - 1023;
    if (e == -1023) {
        // A subnormal (tiny) number: scale it up into the normal range.
        b.d = x * 18014398509481984.0;  // 2^54
        e = (int)((b.u >> 52) & 0x7ff) - 1023 - 54;
    }
    // Keep the fraction bits, set the exponent to 0: m is in [1, 2).
    b.u = (b.u & 0x000fffffffffffffULL) | 0x3ff0000000000000ULL;
    double m = b.d;
    if (m > 1.41421356237309504880) {
        m /= 2;
        e++;
    }
    double s = (m - 1) / (m + 1), s2 = s * s;
    double sum = 0.0;
    for (int n = 21; n >= 3; n -= 2) sum = (sum + 1.0 / n) * s2;
    double ln_m = 2 * s * (1.0 + sum);
    return e * LN2_HI + (ln_m + e * LN2_LO);
}

double log10(double x) {
    return log(x) * INV_LN10;
}

double log2(double x) {
    if (!(x > 0) || x == INF) return log(x);
    // The exponent exactly, plus log2 of what's left (in [0.5, 1)).
    int e;
    double m = frexp(x, &e);
    if (m == 0.5) return e - 1;
    return e + log(m) * INV_LN2;
}

double exp2(double x) {
    return pow(2.0, x);
}

double frexp(double x, int* e) {
    *e = 0;
    if (x == 0 || x != x || x == INF || x == -INF) return x;
    bits_t b = { .d = x };
    int scale = 0;
    if (((b.u >> 52) & 0x7ff) == 0) {
        // Subnormal: scale it into the normal range first.
        b.d = x * 18014398509481984.0;  // 2^54
        scale = 54;
    }
    *e = (int)((b.u >> 52) & 0x7ff) - 1022 - scale;
    // The same fraction with the exponent of [0.5, 1).
    b.u = (b.u & 0x800fffffffffffffULL) | 0x3fe0000000000000ULL;
    return b.d;
}

double modf(double x, double* whole) {
    if (x != x) return *whole = x;
    if (x == INF || x == -INF) {
        *whole = x;
        return x > 0 ? 0.0 : -0.0;
    }
    *whole = trunc(x);
    double frac = x - *whole;
    // Keep the sign of zero: modf(-3.0) is -0.0.
    return frac == 0 ? (x < 0 ? -0.0 : 0.0) : frac;
}

// ---- pow ----------------------------------------------------------------------------

double pow(double x, double y) {
    // Whole powers by repeated squaring: exact where possible, and works
    // for negative x (-2^3 = -8).
    if (y == round_nearest(y) && y >= -2147483648.0 && y <= 2147483647.0) {
        int64_t n = (int64_t)y;
        uint64_t left = n < 0 ? (uint64_t)(-n) : (uint64_t)n;
        double result = 1.0, base = x;
        while (left) {
            if (left & 1) result *= base;
            base *= base;
            left >>= 1;
        }
        return n < 0 ? 1.0 / result : result;
    }
    if (x < 0) return NAN_VALUE;  // e.g. (-8)^0.5 isn't a real number
    if (x == 0) return y > 0 ? 0.0 : INF;
    return exp(y * log(x));
}

// ---- sin and cos ----------------------------------------------------------------------
// sin and cos repeat every 2*pi, and each quarter turn swaps or negates
// them:  sin(r + k*pi/2) is sin r, cos r, -sin r or -cos r for k = 0..3.
// So: write x = k*pi/2 + r with |r| <= pi/4, compute sin r and cos r with
// Taylor series (accurate to ~1e-19 on that range), and pick by k.

static double sin_small(double r) {
    // r - r^3/3! + r^5/5! - ... - r^19/19!, by Horner.
    double r2 = r * r, sum = 1.0;
    for (int n = 19; n >= 3; n -= 2) sum = 1.0 - sum * r2 / (n * (n - 1));
    return r * sum;
}

static double cos_small(double r) {
    // 1 - r^2/2! + r^4/4! - ... + r^20/20!.
    double r2 = r * r, sum = 1.0;
    for (int n = 20; n >= 2; n -= 2) sum = 1.0 - sum * r2 / (n * (n - 1));
    return sum;
}

// x = k*pi/2 + r. Returns r and sets *quadrant to k mod 4.
static double reduce(double x, int* quadrant) {
    double k = round_nearest(x * TWO_OVER_PI);
    *quadrant = (int)((int64_t)k & 3);
    return ((x - k * PIO2_1) - k * PIO2_2) - k * PIO2_3;
}

double sin(double x) {
    if (x != x || x == INF || x == -INF) return NAN_VALUE;
    int q;
    double r = reduce(x, &q);
    switch (q) {
    case 0: return sin_small(r);
    case 1: return cos_small(r);
    case 2: return -sin_small(r);
    default: return -cos_small(r);
    }
}

double cos(double x) {
    if (x != x || x == INF || x == -INF) return NAN_VALUE;
    int q;
    double r = reduce(x, &q);
    switch (q) {
    case 0: return cos_small(r);
    case 1: return -sin_small(r);
    case 2: return -cos_small(r);
    default: return sin_small(r);
    }
}

double tan(double x) {
    return sin(x) / cos(x);
}

// sqrt, floor, ceil, round and trunc are one instruction each: see fp.s.

double fabs(double x) {
    bits_t b = { x };
    b.u &= ~(1ull << 63);
    return b.d;
}

double fmin(double a, double b) { return a != a ? b : b != b ? a : a < b ? a : b; }
double fmax(double a, double b) { return a != a ? b : b != b ? a : a > b ? a : b; }

double ldexp(double x, int e) {
    // In steps that can't overflow on the way (2^1000 fits in a double).
    while (e > 1000) { x *= 0x1p1000; e -= 1000; }
    while (e < -1000) { x *= 0x1p-1000; e += 1000; }
    bits_t scale = { 0 };
    scale.u = (uint64_t)(e + 1023) << 52;
    // e + 1023 is 23..2023 here, a normal double's exponent.
    return x * scale.d;
}

long double ldexpl(long double x, int e) { return ldexp((double)x, e); }

double fmod(double x, double y) {
    if (y == 0 || x != x || y != y || x == INF || x == -INF) return NAN_VALUE;
    double r = x - trunc(x / y) * y;
    // x / y can round up by one; keep the result's sign x's and |r| < |y|.
    if (fabs(r) >= fabs(y)) r = 0;
    if (r != 0 && (r < 0) != (x < 0)) r += y < 0 ? -y : y;
    return r;
}

double hypot(double x, double y) {
    x = fabs(x);
    y = fabs(y);
    if (x < y) { double t = x; x = y; y = t; }
    if (x == 0) return 0;
    // Divide first, so x*x can't overflow.
    double r = y / x;
    return x * sqrt(1 + r * r);
}

// ---- inverse trigonometry ---------------------------------------------------------

// atan(r) for |r| <= tan(pi/12) ~ 0.268, by its Taylor series
// r - r^3/3 + r^5/5 - ...; 14 terms reach the last bit.
static double atan_small(double r) {
    double r2 = r * r, term = r, sum = 0;
    for (int k = 0; k < 14; k++) {
        sum += term / (2 * k + 1);
        term *= -r2;
    }
    return sum;
}

double atan(double x) {
    if (x != x) return x;
    int negative = x < 0;
    if (negative) x = -x;
    double result;
    // atan(x) = pi/2 - atan(1/x), which brings x down to 0..1; then
    // atan(x) = pi/6 + atan((x - 1/sqrt(3)) / (1 + x/sqrt(3))) brings
    // what's still above tan(pi/12) down too.
    int inverted = x > 1;
    if (inverted) x = 1 / x;
    if (x > 0.2679491924311227) {
        const double INV_SQRT3 = 0.57735026918962576451;
        result = M_PI / 6 + atan_small((x - INV_SQRT3) / (1 + x * INV_SQRT3));
    } else {
        result = atan_small(x);
    }
    if (inverted) result = M_PI / 2 - result;
    return negative ? -result : result;
}

double atan2(double y, double x) {
    if (x != x || y != y) return NAN_VALUE;
    if (x > 0) return atan(y / x);
    if (x < 0) return y >= 0 ? atan(y / x) + M_PI : atan(y / x) - M_PI;
    return y > 0 ? M_PI / 2 : y < 0 ? -M_PI / 2 : 0;
}

double asin(double x) {
    if (x < -1 || x > 1) return NAN_VALUE;
    return atan2(x, sqrt((1 - x) * (1 + x)));
}

double acos(double x) {
    if (x < -1 || x > 1) return NAN_VALUE;
    return atan2(sqrt((1 - x) * (1 + x)), x);
}

// ---- expm1, log1p ----------------------------------------------------------------
// e^x - 1 and ln(1 + x), which stay accurate for tiny x where exp(x) - 1
// and log(1 + x) would cancel to nothing. Both use Kahan's trick: compute
// u = e^x (or 1 + x) rounded, then correct by how far u's own rounding
// moved it, which cancels the rounding error.

double expm1(double x) {
    if (x != x) return x;
    double a = fabs(x);
    if (a < 1e-5) return x + x * x / 2 + x * x * x / 6;
    if (a < 0.5) {
        double u = exp(x);
        if (u == 1.0) return x;
        double um1 = u - 1.0;
        if (um1 == -1.0) return -1.0;
        return um1 * x / log(u);
    }
    return exp(x) - 1.0;
}

double log1p(double x) {
    double u = 1.0 + x;
    if (u == 1.0) return x;           // x is below the rounding of 1 + x
    if (u <= 0) return u == 0 ? -INF : NAN_VALUE;
    if (u == INF) return INF;
    return log(u) * x / (u - 1.0);
}

// ---- hyperbolic functions ---------------------------------------------------------
// From e^x: sinh = (e^x - e^-x)/2, cosh = (e^x + e^-x)/2, tanh = sinh/cosh.
// Near 0 they're written with expm1 so nothing cancels; past ln(DBL_MAX)
// e^x alone overflows, so it's taken as e^(x/2) squared in two halves.

static double big_half_exp(double a) {
    double h = exp(a / 2);
    return h * (h / 2);
}

double sinh(double x) {
    double a = fabs(x), r;
    if (a < 1) {
        double t = expm1(a);
        r = (t + t / (t + 1)) / 2;
    } else if (a < 709) {
        double e = exp(a);
        r = (e - 1 / e) / 2;
    } else {
        r = big_half_exp(a);
    }
    return x < 0 ? -r : r;
}

double cosh(double x) {
    double a = fabs(x);
    if (a < 1) {
        double t = expm1(a);
        return 1 + t * t / (2 * (1 + t));
    }
    if (a < 709) {
        double e = exp(a);
        return (e + 1 / e) / 2;
    }
    return big_half_exp(a);
}

double tanh(double x) {
    double a = fabs(x), r;
    if (x != x) return x;
    if (a > 22) r = 1;                 // tanh is 1 to the last bit
    else {
        double t = expm1(2 * a);
        r = t / (t + 2);
    }
    return x < 0 ? -r : r;
}

// Inverses, through log1p: asinh x = ln(x + sqrt(x^2 + 1)), acosh x =
// ln(x + sqrt(x^2 - 1)), atanh x = ln((1 + x) / (1 - x)) / 2.
static const double LN2 = 6.93147180559945309417e-01;

double asinh(double x) {
    double a = fabs(x), r;
    if (x != x || a == INF) return x;
    if (a > 1e8) r = log(a) + LN2;     // x^2 + 1 is just x^2
    else r = log1p(a + a * a / (1 + sqrt(1 + a * a)));
    return x < 0 ? -r : r;
}

double acosh(double x) {
    if (x != x) return x;
    if (x < 1) return NAN_VALUE;
    if (x > 1e8) return x == INF ? INF : log(x) + LN2;
    double t = x - 1;
    return log1p(t + sqrt(2 * t + t * t));
}

double atanh(double x) {
    double a = fabs(x);
    if (x != x) return x;
    if (a > 1) return NAN_VALUE;
    if (a == 1) return x < 0 ? -INF : INF;
    double r = 0.5 * log1p(2 * a / (1 - a));
    return x < 0 ? -r : r;
}

// ---- erf, erfc --------------------------------------------------------------------
// The error function, erf x = 2/sqrt(pi) * integral of e^(-t^2) from 0 to
// x, and erfc x = 1 - erf x.
//
// erf, for |x| < 2, is the series erf x = 2/sqrt(pi) e^(-x^2) * sum of
// 2^n x^(2n+1) / (1*3*5*...*(2n+1)): every term is positive, so nothing
// cancels. Beyond that it's 1 - erfc.
//
// erfc, from x = 0.5 up, is the continued fraction
//   erfc x = e^(-x^2)/sqrt(pi) / (x + (1/2)/(x + 1/(x + (3/2)/(x + ...))))
// which keeps erfc's small values accurate (1 - erf would cancel them
// away). It converges more slowly the smaller x is, so it takes more
// terms there. Below 0.5, erfc is near 1 and 1 - erf loses nothing.
static const double TWO_OVER_SQRT_PI = 1.12837916709551257390e+00;
static const double ONE_OVER_SQRT_PI = 5.64189583547756286948e-01;

static double erf_series(double x) {
    double x2 = x * x, term = x, sum = x;
    for (int n = 1; n < 200; n++) {
        term *= 2 * x2 / (2 * n + 1);
        sum += term;
        if (term < sum * 1e-17) break;
    }
    return TWO_OVER_SQRT_PI * exp(-x2) * sum;
}

// erfc x for x >= 0.5, from the continued fraction (evaluated from its
// far end inwards).
static double erfc_fraction(double x) {
    if (x > 27) return 0;              // below the smallest double
    int terms = x < 1 ? 1000 : x < 2 ? 300 : 120;
    double f = x;
    for (int k = terms; k >= 1; k--) f = x + (k / 2.0) / f;
    // e^(-x^2), with x^2 exact: x = hi + lo where hi keeps only the top
    // 26 bits of x (so hi^2 is exact), and x^2 = hi^2 + (x - hi)(x + hi).
    // Rounding x^2 itself would be off by up to x^2 * 1e-16, which e^
    // turns into that much relative error (7e-15 at x = 8).
    bits_t b = { x };
    b.u &= ~((1ULL << 27) - 1);
    double hi = b.d;
    double e = exp(-hi * hi) * exp(-(x - hi) * (x + hi));
    return ONE_OVER_SQRT_PI * e / f;
}

double erf(double x) {
    if (x != x) return x;
    double a = fabs(x);
    double r = a < 2 ? erf_series(a) : 1 - erfc_fraction(a);
    return x < 0 ? -r : r;
}

double erfc(double x) {
    if (x != x) return x;
    if (x >= 0.5) return erfc_fraction(x);
    if (x < -6) return 2;
    return 1 - erf(x);
}

// ---- the rest ---------------------------------------------------------------------

// round(), as an integer.
long lround(double x) { return (long)round(x); }
long long llround(double x) { return (long long)round(x); }

// The cube root: a first guess from the exponent bits (dividing the
// exponent by 3), then Newton's method, x' = x - (x^3 - a) / (3x^2), which
// doubles the correct digits each step.
double cbrt(double a) {
    if (a == 0 || a != a || a == INF || a == -INF) return a;
    double m = fabs(a);
    int e;
    frexp(m, &e);
    double y = ldexp(1.0, e / 3);
    for (int i = 0; i < 60; i++) {
        double next = y - (y * y * y - m) / (3 * y * y);
        if (next == y) break;
        y = next;
    }
    return a < 0 ? -y : y;
}

// ---- long double <-> double, for clang ------------------------------------------
// A long double is 128 bits (1 sign, 15 exponent bits biased by 16383, 112
// fraction bits), done in software: clang calls these to convert, and links
// no helper library of its own here. tcc has them in libtcc1.a.

#ifndef __TINYC__
typedef union {
    long double q;
    struct { uint64_t lo, hi; } u;
} quad_t;

long double __extenddftf2(double x) {
    bits_t b = { x };
    uint64_t sign = b.u >> 63, exp = (b.u >> 52) & 0x7ff, frac = b.u & 0xfffffffffffffULL;
    quad_t q = { 0 };
    if (exp == 0x7ff) exp = 0x7fff;                 // infinity, NaN
    else if (exp == 0 && frac == 0) exp = 0;        // zero
    else {
        if (exp == 0) {                             // subnormal: normalise it
            exp = 1;
            while (!(frac & (1ULL << 52))) { frac <<= 1; exp--; }
            frac &= 0xfffffffffffffULL;
        }
        exp += 16383 - 1023;
    }
    // The 52 fraction bits become the top of the 112.
    q.u.hi = sign << 63 | exp << 48 | frac >> 4;
    q.u.lo = frac << 60;
    return q.q;
}

double __trunctfdf2(long double x) {
    quad_t q = { .q = x };
    uint64_t sign = q.u.hi >> 63;
    int64_t exp = (q.u.hi >> 48) & 0x7fff;
    // The top 53 fraction bits (one more than a double keeps, to round on),
    // and whether anything below them is set.
    uint64_t frac = (q.u.hi & 0xffffffffffffULL) << 5 | q.u.lo >> 59;
    int sticky = (q.u.lo & ((1ULL << 59) - 1)) != 0;
    bits_t b;
    if (exp == 0x7fff) {                 // infinity, or NaN (kept quiet)
        b.u = sign << 63 | 0x7ffULL << 52 | (frac || sticky ? 1ULL << 51 | frac >> 1 : 0);
        return b.d;
    }
    exp -= 16383 - 1023;
    if (exp >= 0x7ff) { b.u = sign << 63 | 0x7ffULL << 52; return b.d; }   // too big: infinity
    uint64_t mant = frac | 1ULL << 53;   // with the leading 1, 54 bits
    if (exp <= 0) {                      // a subnormal double, or zero
        int shift = 1 - (int)exp;
        if (shift > 54) { mant = 0; sticky = 1; shift = 0; exp = 0; }
        else {
            sticky |= (mant & ((1ULL << shift) - 1)) != 0;
            mant >>= shift;
            exp = 0;
        }
    }
    // Round to nearest, ties to even, on the extra bit.
    uint64_t out = mant >> 1;
    if ((mant & 1) && (sticky || (out & 1))) out++;
    // A normal number's leading 1 (bit 52 of out) isn't stored: adding out
    // with it to exponent - 1 does that, and rounding up carries into the
    // exponent, as it should. A subnormal's out has no leading 1.
    b.u = sign << 63 | (exp ? ((uint64_t)(exp - 1) << 52) + out : out);
    return b.d;
}

// Comparing long doubles: < 0, 0 or > 0 as a is less, equal or greater
// (C++'s <charconv> and <cmath> use them). A NaN compares unordered: what
// each returns then is what its comparison wants to see as false.
static int quad_nan(quad_t q) {
    return ((q.u.hi >> 48) & 0x7fff) == 0x7fff && ((q.u.hi & 0xffffffffffffULL) || q.u.lo);
}

static int quad_cmp(long double a, long double b, int unordered) {
    quad_t x = { .q = a }, y = { .q = b };
    if (quad_nan(x) || quad_nan(y)) return unordered;
    int xs = x.u.hi >> 63, ys = y.u.hi >> 63;
    uint64_t xh = x.u.hi & ~(1ULL << 63), yh = y.u.hi & ~(1ULL << 63);
    if (!xh && !x.u.lo && !yh && !y.u.lo) return 0;  // +0 == -0
    if (xs != ys) return xs ? -1 : 1;
    int mag = xh != yh ? (xh < yh ? -1 : 1) : x.u.lo != y.u.lo ? (x.u.lo < y.u.lo ? -1 : 1) : 0;
    return xs ? -mag : mag;
}

int __lttf2(long double a, long double b) { return quad_cmp(a, b, 1); }
int __letf2(long double a, long double b) { return quad_cmp(a, b, 1); }
int __gttf2(long double a, long double b) { return quad_cmp(a, b, -1); }
int __getf2(long double a, long double b) { return quad_cmp(a, b, -1); }
int __eqtf2(long double a, long double b) { return quad_cmp(a, b, 1); }
int __netf2(long double a, long double b) { return quad_cmp(a, b, 1); }
int __unordtf2(long double a, long double b) {
    quad_t x = { .q = a }, y = { .q = b };
    return quad_nan(x) || quad_nan(y);
}
#endif
