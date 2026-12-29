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
double exp(double x) __KOS_NOTHROW;

// Natural logarithm (base e). NaN for x < 0, -infinity for 0.
double log(double x) __KOS_NOTHROW;

// Base-10 and base-2 logarithms (log2 of a power of two is exact).
double log10(double x) __KOS_NOTHROW;
double log2(double x) __KOS_NOTHROW;

// 2^x.
double exp2(double x) __KOS_NOTHROW;

// x^y. NaN for a negative x with a non-integer y.
double pow(double x, double y) __KOS_NOTHROW;

// Sine and cosine, x in radians.
double sin(double x) __KOS_NOTHROW;
double cos(double x) __KOS_NOTHROW;
double tan(double x) __KOS_NOTHROW;

// Inverses, in radians: asin and acos take -1..1 (NaN outside it); atan2
// is the angle of the point (x, y), in -pi..pi.
double asin(double x) __KOS_NOTHROW;
double acos(double x) __KOS_NOTHROW;
double atan(double x) __KOS_NOTHROW;
double atan2(double y, double x) __KOS_NOTHROW;

// e^x - 1 and ln(1 + x), accurate for x near 0 (where exp(x) - 1 and
// log(1 + x) lose every digit).
double expm1(double x) __KOS_NOTHROW;
double log1p(double x) __KOS_NOTHROW;

// Hyperbolic functions and their inverses. acosh takes x >= 1 and atanh
// -1..1 (NaN outside; atanh(+-1) is +-infinity).
double sinh(double x) __KOS_NOTHROW;
double cosh(double x) __KOS_NOTHROW;
double tanh(double x) __KOS_NOTHROW;
double asinh(double x) __KOS_NOTHROW;
double acosh(double x) __KOS_NOTHROW;
double atanh(double x) __KOS_NOTHROW;

// The error function and its complement (1 - erf x, which stays accurate
// where erf x is nearly 1).
double erf(double x) __KOS_NOTHROW;
double erfc(double x) __KOS_NOTHROW;

// The cube root (negative for negative x).
double cbrt(double x) __KOS_NOTHROW;

// Square root (NaN for x < 0), and sqrt(x*x + y*y).
double sqrt(double x) __KOS_NOTHROW;
float sqrtf(float x) __KOS_NOTHROW;
double hypot(double x, double y) __KOS_NOTHROW;

// Rounding to a whole number: down, up, to the nearest (halves away from
// zero), and towards zero.
double floor(double x) __KOS_NOTHROW;
double ceil(double x) __KOS_NOTHROW;
double round(double x) __KOS_NOTHROW;
double trunc(double x) __KOS_NOTHROW;
// round(), as an integer.
long lround(double x) __KOS_NOTHROW;
long long llround(double x) __KOS_NOTHROW;

// x * 2^e.
double ldexp(double x, int e) __KOS_NOTHROW;
// The other way: x = m * 2^*e with m in [0.5, 1) (or 0), returning m.
double frexp(double x, int* e) __KOS_NOTHROW;
// Splits x into a whole part (*whole) and a fraction, both with x's sign.
double modf(double x, double* whole) __KOS_NOTHROW;
// ldexp, in double precision.
long double ldexpl(long double x, int e) __KOS_NOTHROW;

// The remainder of x / y, with x's sign. NaN if y is 0 or x is infinite.
double fmod(double x, double y) __KOS_NOTHROW;

// |x|.
double fabs(double x) __KOS_NOTHROW;
// The smaller / bigger of a and b; if one is NaN, the other.
double fmin(double a, double b) __KOS_NOTHROW;
double fmax(double a, double b) __KOS_NOTHROW;

// (float.h may have defined these already.) Floats, as C says they are
// (C++ overloads choose by it).
#ifndef INFINITY
#ifdef __TINYC__
// tcc has no builtins for these: a too-big constant is infinity, 0/0 is NaN.
#define INFINITY ((float)1e500)
#else
#define INFINITY (__builtin_inff())
#endif
#endif
#ifndef NAN
#ifdef __TINYC__
#define NAN ((float)(0.0/0.0))
#else
#define NAN (__builtin_nanf(""))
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

// C99's others (mathx.c). rint and nearbyint round to the nearest
// integer, halves to even; lrint/llrint the same as integers.
double rint(double x) __KOS_NOTHROW;
double nearbyint(double x) __KOS_NOTHROW;
long lrint(double x) __KOS_NOTHROW;
long long llrint(double x) __KOS_NOTHROW;
double copysign(double x, double y) __KOS_NOTHROW;
double nan(const char* tag) __KOS_NOTHROW;
double remainder(double x, double y) __KOS_NOTHROW;
double scalbn(double x, int n) __KOS_NOTHROW;
double scalbln(double x, long n) __KOS_NOTHROW;
double logb(double x) __KOS_NOTHROW;
int ilogb(double x) __KOS_NOTHROW;
double fdim(double x, double y) __KOS_NOTHROW;
double fma(double x, double y, double z) __KOS_NOTHROW;
double tgamma(double x) __KOS_NOTHROW;
double lgamma(double x) __KOS_NOTHROW;

// float (…f) and long double (…l) versions of everything (mathx.c). A
// long double one works in double's precision.
float expf(float x) __KOS_NOTHROW;
long double expl(long double x) __KOS_NOTHROW;
float logf(float x) __KOS_NOTHROW;
long double logl(long double x) __KOS_NOTHROW;
float log10f(float x) __KOS_NOTHROW;
long double log10l(long double x) __KOS_NOTHROW;
float log2f(float x) __KOS_NOTHROW;
long double log2l(long double x) __KOS_NOTHROW;
float exp2f(float x) __KOS_NOTHROW;
long double exp2l(long double x) __KOS_NOTHROW;
float sinf(float x) __KOS_NOTHROW;
long double sinl(long double x) __KOS_NOTHROW;
float cosf(float x) __KOS_NOTHROW;
long double cosl(long double x) __KOS_NOTHROW;
float tanf(float x) __KOS_NOTHROW;
long double tanl(long double x) __KOS_NOTHROW;
float asinf(float x) __KOS_NOTHROW;
long double asinl(long double x) __KOS_NOTHROW;
float acosf(float x) __KOS_NOTHROW;
long double acosl(long double x) __KOS_NOTHROW;
float atanf(float x) __KOS_NOTHROW;
long double atanl(long double x) __KOS_NOTHROW;
float expm1f(float x) __KOS_NOTHROW;
long double expm1l(long double x) __KOS_NOTHROW;
float log1pf(float x) __KOS_NOTHROW;
long double log1pl(long double x) __KOS_NOTHROW;
float sinhf(float x) __KOS_NOTHROW;
long double sinhl(long double x) __KOS_NOTHROW;
float coshf(float x) __KOS_NOTHROW;
long double coshl(long double x) __KOS_NOTHROW;
float tanhf(float x) __KOS_NOTHROW;
long double tanhl(long double x) __KOS_NOTHROW;
float asinhf(float x) __KOS_NOTHROW;
long double asinhl(long double x) __KOS_NOTHROW;
float acoshf(float x) __KOS_NOTHROW;
long double acoshl(long double x) __KOS_NOTHROW;
float atanhf(float x) __KOS_NOTHROW;
long double atanhl(long double x) __KOS_NOTHROW;
float erff(float x) __KOS_NOTHROW;
long double erfl(long double x) __KOS_NOTHROW;
float erfcf(float x) __KOS_NOTHROW;
long double erfcl(long double x) __KOS_NOTHROW;
float cbrtf(float x) __KOS_NOTHROW;
long double cbrtl(long double x) __KOS_NOTHROW;
float floorf(float x) __KOS_NOTHROW;
long double floorl(long double x) __KOS_NOTHROW;
float ceilf(float x) __KOS_NOTHROW;
long double ceill(long double x) __KOS_NOTHROW;
float roundf(float x) __KOS_NOTHROW;
long double roundl(long double x) __KOS_NOTHROW;
float truncf(float x) __KOS_NOTHROW;
long double truncl(long double x) __KOS_NOTHROW;
float fabsf(float x) __KOS_NOTHROW;
long double fabsl(long double x) __KOS_NOTHROW;
float rintf(float x) __KOS_NOTHROW;
long double rintl(long double x) __KOS_NOTHROW;
float nearbyintf(float x) __KOS_NOTHROW;
long double nearbyintl(long double x) __KOS_NOTHROW;
float logbf(float x) __KOS_NOTHROW;
long double logbl(long double x) __KOS_NOTHROW;
float tgammaf(float x) __KOS_NOTHROW;
long double tgammal(long double x) __KOS_NOTHROW;
float lgammaf(float x) __KOS_NOTHROW;
long double lgammal(long double x) __KOS_NOTHROW;
float powf(float x, float y) __KOS_NOTHROW;
long double powl(long double x, long double y) __KOS_NOTHROW;
float atan2f(float x, float y) __KOS_NOTHROW;
long double atan2l(long double x, long double y) __KOS_NOTHROW;
float hypotf(float x, float y) __KOS_NOTHROW;
long double hypotl(long double x, long double y) __KOS_NOTHROW;
float fmodf(float x, float y) __KOS_NOTHROW;
long double fmodl(long double x, long double y) __KOS_NOTHROW;
float fminf(float x, float y) __KOS_NOTHROW;
long double fminl(long double x, long double y) __KOS_NOTHROW;
float fmaxf(float x, float y) __KOS_NOTHROW;
long double fmaxl(long double x, long double y) __KOS_NOTHROW;
float copysignf(float x, float y) __KOS_NOTHROW;
long double copysignl(long double x, long double y) __KOS_NOTHROW;
float remainderf(float x, float y) __KOS_NOTHROW;
long double remainderl(long double x, long double y) __KOS_NOTHROW;
float fdimf(float x, float y) __KOS_NOTHROW;
long double fdiml(long double x, long double y) __KOS_NOTHROW;
float fmaf(float x, float y, float z) __KOS_NOTHROW;
long double fmal(long double x, long double y, long double z) __KOS_NOTHROW;
float ldexpf(float x, int e) __KOS_NOTHROW;
float frexpf(float x, int* e) __KOS_NOTHROW;
long double frexpl(long double x, int* e) __KOS_NOTHROW;
float modff(float x, float* i) __KOS_NOTHROW;
long double modfl(long double x, long double* i) __KOS_NOTHROW;
float scalbnf(float x, int n) __KOS_NOTHROW;
long double scalbnl(long double x, int n) __KOS_NOTHROW;
long lroundf(float x) __KOS_NOTHROW;
long lroundl(long double x) __KOS_NOTHROW;
long long llroundf(float x) __KOS_NOTHROW;
long long llroundl(long double x) __KOS_NOTHROW;
long lrintf(float x) __KOS_NOTHROW;
long long llrintf(float x) __KOS_NOTHROW;
float nanf(const char* tag) __KOS_NOTHROW;
long double nanl(const char* tag) __KOS_NOTHROW;
long double sqrtl(long double x) __KOS_NOTHROW;
int ilogbf(float x) __KOS_NOTHROW;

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
