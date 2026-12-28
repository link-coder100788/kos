#ifndef C_MATH_H
#define C_MATH_H

#include "__kos_c.h"
__KOS_BEGIN_C

// Maths functions, written from scratch (there's no libm): see math.c for
// how each one works. Accuracy is close to a full double (about 15-16
// significant digits) for ordinary arguments. sin and cos lose accuracy
// for huge angles (beyond about 1e9 radians).

#define M_PI 3.14159265358979323846
#define M_E  2.71828182845904523536

// Domain errors give NaN and overflows infinity; errno isn't set. NaN in
// gives NaN out (except where noted).

// e^x.
double exp(double x);

// Natural logarithm (base e). NaN for x < 0, -infinity for 0.
double log(double x);

// Base-10 and base-2 logarithms (log2 of a power of two is exact).
double log10(double x);
double log2(double x);

// 2^x.
double exp2(double x);

// x^y. NaN for a negative x with a non-integer y.
double pow(double x, double y);

// Sine and cosine, x in radians.
double sin(double x);
double cos(double x);
double tan(double x);

// Inverses, in radians: asin and acos take -1..1 (NaN outside it); atan2
// is the angle of the point (x, y), in -pi..pi.
double asin(double x);
double acos(double x);
double atan(double x);
double atan2(double y, double x);

// e^x - 1 and ln(1 + x), accurate for x near 0 (where exp(x) - 1 and
// log(1 + x) lose every digit).
double expm1(double x);
double log1p(double x);

// Hyperbolic functions and their inverses. acosh takes x >= 1 and atanh
// -1..1 (NaN outside; atanh(+-1) is +-infinity).
double sinh(double x);
double cosh(double x);
double tanh(double x);
double asinh(double x);
double acosh(double x);
double atanh(double x);

// The error function and its complement (1 - erf x, which stays accurate
// where erf x is nearly 1).
double erf(double x);
double erfc(double x);

// The cube root (negative for negative x).
double cbrt(double x);

// Square root (NaN for x < 0), and sqrt(x*x + y*y).
double sqrt(double x);
float sqrtf(float x);
double hypot(double x, double y);

// Rounding to a whole number: down, up, to the nearest (halves away from
// zero), and towards zero.
double floor(double x);
double ceil(double x);
double round(double x);
double trunc(double x);
// round(), as an integer.
long lround(double x);
long long llround(double x);

// x * 2^e.
double ldexp(double x, int e);
// The other way: x = m * 2^*e with m in [0.5, 1) (or 0), returning m.
double frexp(double x, int* e);
// Splits x into a whole part (*whole) and a fraction, both with x's sign.
double modf(double x, double* whole);
// ldexp, in double precision.
long double ldexpl(long double x, int e);

// The remainder of x / y, with x's sign. NaN if y is 0 or x is infinite.
double fmod(double x, double y);

// |x|.
double fabs(double x);
// The smaller / bigger of a and b; if one is NaN, the other.
double fmin(double a, double b);
double fmax(double a, double b);

// (float.h may have defined these already.)
#ifndef INFINITY
#ifdef __TINYC__
// tcc has no builtins for these: a too-big constant is infinity, 0/0 is NaN.
#define INFINITY (1e500)
#else
#define INFINITY (__builtin_inf())
#endif
#endif
#ifndef NAN
#ifdef __TINYC__
#define NAN (0.0/0.0)
#else
#define NAN (__builtin_nan(""))
#endif
#endif
#define HUGE_VAL ((double)INFINITY)
#define HUGE_VALF ((float)INFINITY)
#define HUGE_VALL ((long double)INFINITY)
// What fpclassify says x is.
#define FP_NAN 0
#define FP_INFINITE 1
#define FP_ZERO 2
#define FP_SUBNORMAL 3
#define FP_NORMAL 4

#ifndef __cplusplus
// Whether x is NaN / infinite / neither, and whether its sign bit is set
// (true for -0.0 too). (C++ has its own, in <cmath>.)
static inline int isnan(double x) { return x != x; }
static inline int isinf(double x) { return x == INFINITY || x == -INFINITY; }
static inline int isfinite(double x) { return !isnan(x) && !isinf(x); }
static inline int signbit(double x) {
    union { double d; unsigned long long u; } b = { x };
    return (int)(b.u >> 63);
}
// Which of the FP_ classes x is in, and whether it's a normal number.
static inline int fpclassify(double x) {
    if (isnan(x)) return FP_NAN;
    if (isinf(x)) return FP_INFINITE;
    if (x == 0) return FP_ZERO;
    return (x < 0 ? -x : x) < 2.2250738585072014e-308 ? FP_SUBNORMAL : FP_NORMAL;
}
static inline int isnormal(double x) { return fpclassify(x) == FP_NORMAL; }
#endif

__KOS_END_C
#endif //C_MATH_H
