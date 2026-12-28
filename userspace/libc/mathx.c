// C99's maths functions math.c hasn't got, and the float (…f) and long
// double (…l) versions of all of them, through the double ones (a long
// double is only as precise as a double here).

#include "math.h"
#include "limits.h"

typedef union { double d; unsigned long long u; } mbits_t;

double rint(double x) {
#ifdef __TINYC__
    double f = floor(x), d = x - f;
    if (d > 0.5 || (d == 0.5 && fmod(f, 2.0) != 0)) f += 1;
    return f;
#else
    return __builtin_rint(x);
#endif
}

double nearbyint(double x) { return rint(x); }
long lrint(double x) { return (long)rint(x); }
long long llrint(double x) { return (long long)rint(x); }

double copysign(double x, double y) {
    mbits_t a = {x}, b = {y};
    a.u = (a.u & ~(1ULL << 63)) | (b.u & (1ULL << 63));
    return a.d;
}

double nan(const char* tag) {
    (void)tag;
    return NAN;
}

double remainder(double x, double y) {
    return x - rint(x / y) * y;
}

double scalbn(double x, int n) { return ldexp(x, n); }
double scalbln(double x, long n) { return ldexp(x, n > INT_MAX ? INT_MAX : n < INT_MIN ? INT_MIN : (int)n); }

double logb(double x) {
    if (x == 0) return -INFINITY;
    if (x != x) return x;
    if (x == INFINITY || x == -INFINITY) return INFINITY;
    int e;
    frexp(x, &e);
    return e - 1;
}

int ilogb(double x) {
    if (x == 0) return INT_MIN;
    if (x != x) return INT_MIN;
    if (x == INFINITY || x == -INFINITY) return INT_MAX;
    int e;
    frexp(x, &e);
    return e - 1;
}

double fdim(double x, double y) { return x > y ? x - y : 0; }

double fma(double x, double y, double z) {
#ifdef __TINYC__
    return x * y + z;
#else
    return __builtin_fma(x, y, z);
#endif
}

// Lanczos's approximation (g = 7), good to about 15 digits.
static const double lanczos[9] = {
    0.99999999999980993, 676.5203681218851, -1259.1392167224028, 771.32342877765313,
    -176.61502916214059, 12.507343278686905, -0.13857109526572012, 9.9843695780195716e-6,
    1.5056327351493116e-7,
};

double tgamma(double x) {
    if (x < 0.5) return 3.14159265358979323846 / (sin(3.14159265358979323846 * x) * tgamma(1 - x));
    x -= 1;
    double a = lanczos[0], t = x + 7.5;
    for (int i = 1; i < 9; i++) a += lanczos[i] / (x + i);
    return 2.5066282746310005 * pow(t, x + 0.5) * exp(-t) * a;
}

double lgamma(double x) {
    if (x < 0.5) return log(3.14159265358979323846 / fabs(sin(3.14159265358979323846 * x))) - lgamma(1 - x);
    x -= 1;
    double a = lanczos[0], t = x + 7.5;
    for (int i = 1; i < 9; i++) a += lanczos[i] / (x + i);
    return 0.91893853320467274 + (x + 0.5) * log(t) - t + log(a);
}

float expf(float x) { return (float)exp((double)x); }
long double expl(long double x) { return exp((double)x); }
float logf(float x) { return (float)log((double)x); }
long double logl(long double x) { return log((double)x); }
float log10f(float x) { return (float)log10((double)x); }
long double log10l(long double x) { return log10((double)x); }
float log2f(float x) { return (float)log2((double)x); }
long double log2l(long double x) { return log2((double)x); }
float exp2f(float x) { return (float)exp2((double)x); }
long double exp2l(long double x) { return exp2((double)x); }
float sinf(float x) { return (float)sin((double)x); }
long double sinl(long double x) { return sin((double)x); }
float cosf(float x) { return (float)cos((double)x); }
long double cosl(long double x) { return cos((double)x); }
float tanf(float x) { return (float)tan((double)x); }
long double tanl(long double x) { return tan((double)x); }
float asinf(float x) { return (float)asin((double)x); }
long double asinl(long double x) { return asin((double)x); }
float acosf(float x) { return (float)acos((double)x); }
long double acosl(long double x) { return acos((double)x); }
float atanf(float x) { return (float)atan((double)x); }
long double atanl(long double x) { return atan((double)x); }
float expm1f(float x) { return (float)expm1((double)x); }
long double expm1l(long double x) { return expm1((double)x); }
float log1pf(float x) { return (float)log1p((double)x); }
long double log1pl(long double x) { return log1p((double)x); }
float sinhf(float x) { return (float)sinh((double)x); }
long double sinhl(long double x) { return sinh((double)x); }
float coshf(float x) { return (float)cosh((double)x); }
long double coshl(long double x) { return cosh((double)x); }
float tanhf(float x) { return (float)tanh((double)x); }
long double tanhl(long double x) { return tanh((double)x); }
float asinhf(float x) { return (float)asinh((double)x); }
long double asinhl(long double x) { return asinh((double)x); }
float acoshf(float x) { return (float)acosh((double)x); }
long double acoshl(long double x) { return acosh((double)x); }
float atanhf(float x) { return (float)atanh((double)x); }
long double atanhl(long double x) { return atanh((double)x); }
float erff(float x) { return (float)erf((double)x); }
long double erfl(long double x) { return erf((double)x); }
float erfcf(float x) { return (float)erfc((double)x); }
long double erfcl(long double x) { return erfc((double)x); }
float cbrtf(float x) { return (float)cbrt((double)x); }
long double cbrtl(long double x) { return cbrt((double)x); }
float floorf(float x) { return (float)floor((double)x); }
long double floorl(long double x) { return floor((double)x); }
float ceilf(float x) { return (float)ceil((double)x); }
long double ceill(long double x) { return ceil((double)x); }
float roundf(float x) { return (float)round((double)x); }
long double roundl(long double x) { return round((double)x); }
float truncf(float x) { return (float)trunc((double)x); }
long double truncl(long double x) { return trunc((double)x); }
float fabsf(float x) { return (float)fabs((double)x); }
long double fabsl(long double x) { return fabs((double)x); }
float rintf(float x) { return (float)rint((double)x); }
long double rintl(long double x) { return rint((double)x); }
float nearbyintf(float x) { return (float)nearbyint((double)x); }
long double nearbyintl(long double x) { return nearbyint((double)x); }
float logbf(float x) { return (float)logb((double)x); }
long double logbl(long double x) { return logb((double)x); }
float tgammaf(float x) { return (float)tgamma((double)x); }
long double tgammal(long double x) { return tgamma((double)x); }
float lgammaf(float x) { return (float)lgamma((double)x); }
long double lgammal(long double x) { return lgamma((double)x); }
float powf(float x, float y) { return (float)pow((double)x, (double)y); }
long double powl(long double x, long double y) { return pow((double)x, (double)y); }
float atan2f(float x, float y) { return (float)atan2((double)x, (double)y); }
long double atan2l(long double x, long double y) { return atan2((double)x, (double)y); }
float hypotf(float x, float y) { return (float)hypot((double)x, (double)y); }
long double hypotl(long double x, long double y) { return hypot((double)x, (double)y); }
float fmodf(float x, float y) { return (float)fmod((double)x, (double)y); }
long double fmodl(long double x, long double y) { return fmod((double)x, (double)y); }
float fminf(float x, float y) { return (float)fmin((double)x, (double)y); }
long double fminl(long double x, long double y) { return fmin((double)x, (double)y); }
float fmaxf(float x, float y) { return (float)fmax((double)x, (double)y); }
long double fmaxl(long double x, long double y) { return fmax((double)x, (double)y); }
float copysignf(float x, float y) { return (float)copysign((double)x, (double)y); }
long double copysignl(long double x, long double y) { return copysign((double)x, (double)y); }
float remainderf(float x, float y) { return (float)remainder((double)x, (double)y); }
long double remainderl(long double x, long double y) { return remainder((double)x, (double)y); }
float fdimf(float x, float y) { return (float)fdim((double)x, (double)y); }
long double fdiml(long double x, long double y) { return fdim((double)x, (double)y); }
float fmaf(float x, float y, float z) { return (float)fma(x, y, z); }
long double fmal(long double x, long double y, long double z) { return fma((double)x, (double)y, (double)z); }
float ldexpf(float x, int e) { return (float)ldexp(x, e); }
float frexpf(float x, int* e) { return (float)frexp(x, e); }
long double frexpl(long double x, int* e) { return frexp((double)x, e); }
float modff(float x, float* i) { double d; float r = (float)modf(x, &d); *i = (float)d; return r; }
long double modfl(long double x, long double* i) { double d; double r = modf((double)x, &d); *i = d; return r; }
float scalbnf(float x, int n) { return (float)ldexp(x, n); }
long double scalbnl(long double x, int n) { return ldexp((double)x, n); }
long lroundf(float x) { return lround(x); }
long lroundl(long double x) { return lround((double)x); }
long long llroundf(float x) { return llround(x); }
long long llroundl(long double x) { return llround((double)x); }
long lrintf(float x) { return lrint(x); }
long long llrintf(float x) { return llrint(x); }
float nanf(const char* tag) { (void)tag; return (float)NAN; }
long double nanl(const char* tag) { (void)tag; return NAN; }
long double sqrtl(long double x) { return sqrt((double)x); }
int ilogbf(float x) { return ilogb(x); }
