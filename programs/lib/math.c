/* Kestrel C library: math.
 *
 * The x87 FPU in every PC since the 486 can do logarithms, powers of two, sines and
 * arctangents in hardware, with 64-bit precision. Each function here does its work in
 * that extended precision and rounds once at the end, which keeps results within an
 * ulp or so of the true value for everyday arguments. */
#include <math.h>
#include <stdint.h>

typedef long double ld;

/* Programs run with the FPU rounding to double precision (crt0 sets it) so plain C
 * arithmetic behaves like other machines. Inside these functions we want all 64 bits.
 * The control word changes pass the working values through the asm ("+t"), so the
 * compiler can't move the arithmetic to the wrong side of them. */
static inline uint16_t fpu_get(void) { uint16_t cw; __asm__ volatile ("fnstcw %0" : "=m"(cw)); return cw; }
static inline void fpu_set(uint16_t cw) { __asm__ volatile ("fldcw %0" :: "m"(cw)); }
#define EXT_ENTER(a)     uint16_t cw0_ = fpu_get(), cw1_ = cw0_ | 0x300; \
                         __asm__ volatile ("fldcw %1" : "+t"(a) : "m"(cw1_))
#define EXT_ENTER2(a, b) uint16_t cw0_ = fpu_get(), cw1_ = cw0_ | 0x300; \
                         __asm__ volatile ("fldcw %2" : "+t"(a), "+u"(b) : "m"(cw1_))
#define EXT_LEAVE(r)     __asm__ volatile ("fldcw %1" : "+t"(r) : "m"(cw0_))

static inline uint64_t bits(double x) { union { double d; uint64_t u; } v = { x }; return v.u; }
static inline double from_bits(uint64_t u) { union { uint64_t u; double d; } v = { u }; return v.d; }

/* ---- the x87 instructions ---- */
static inline ld x_rndint(ld x) { ld r; __asm__ ("frndint" : "=t"(r) : "0"(x)); return r; }
static inline ld x_f2xm1(ld x) { ld r; __asm__ ("f2xm1" : "=t"(r) : "0"(x)); return r; }
static inline ld x_scale(ld x, ld e) { ld r; __asm__ ("fscale" : "=t"(r) : "0"(x), "u"(e)); return r; }
static inline ld x_yl2x(ld x, ld y) { ld r; __asm__ ("fyl2x" : "=t"(r) : "0"(x), "u"(y) : "st(1)"); return r; }      /* y*log2(x) */
static inline ld x_yl2xp1(ld x, ld y) { ld r; __asm__ ("fyl2xp1" : "=t"(r) : "0"(x), "u"(y) : "st(1)"); return r; }  /* y*log2(1+x) */
static inline ld x_atan2(ld y, ld x) { ld r; __asm__ ("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)"); return r; }
static inline ld x_sqrt(ld x) { ld r; __asm__ ("fsqrt" : "=t"(r) : "0"(x)); return r; }
static inline ld x_abs(ld x) { ld r; __asm__ ("fabs" : "=t"(r) : "0"(x)); return r; }
static inline ld c_ln2(void) { ld r; __asm__ ("fldln2" : "=t"(r)); return r; }
static inline ld c_lg2(void) { ld r; __asm__ ("fldlg2" : "=t"(r)); return r; }
static inline ld c_l2e(void) { ld r; __asm__ ("fldl2e" : "=t"(r)); return r; }
static inline ld c_pi(void) { ld r; __asm__ ("fldpi" : "=t"(r)); return r; }

/* 2^x for any x */
static ld exp2_ld(ld x)
{
    if (x != x) return x;
    if (x > 16500) return __builtin_infl();
    if (x < -16500) return 0;
    ld i = x_rndint(x);
    return x_scale(x_f2xm1(x - i) + 1, i);
}

static ld log_ld(ld x)          /* natural log, x > 0 */
{
    if (x > 0.7L && x < 1.4L) return x_yl2xp1(x - 1, c_ln2());
    return x_yl2x(x, c_ln2());
}

static ld log2_ld(ld x)         /* log2, x > 0 */
{
    if (x > 0.7L && x < 1.4L) return x_yl2xp1(x - 1, 1.0L);
    return x_yl2x(x, 1.0L);
}

/* ---- simple ones, done with the bits ---- */
double fabs(double x) { return from_bits(bits(x) & ~(1ULL << 63)); }
float fabsf(float x) { return (float)fabs(x); }
double copysign(double x, double y) { return from_bits((bits(x) & ~(1ULL << 63)) | (bits(y) & (1ULL << 63))); }

double trunc(double x)
{
    uint64_t u = bits(x);
    int e = (int)((u >> 52) & 0x7ff) - 1023;
    if (e >= 52) return x;                          /* already whole, or inf/nan */
    if (e < 0) return from_bits(u & (1ULL << 63));  /* |x| < 1: a signed zero */
    return from_bits(u & ~((1ULL << (52 - e)) - 1));
}
double floor(double x) { double t = trunc(x); return (t > x) ? t - 1 : t; }
double ceil(double x) { double t = trunc(x); return (t < x) ? t + 1 : (t == 0 ? copysign(0, x) : t); }
float floorf(float x) { return (float)floor(x); }
double round(double x)
{
    double t = trunc(x);
    if (fabs(x - t) >= 0.5) t += copysign(1.0, x);
    return t;
}
long lround(double x) { return (long)round(x); }
double rint(double x) { return (double)x_rndint(x); }
double nearbyint(double x) { return rint(x); }
long lrint(double x) { long r; __asm__ ("fistpl %0" : "=m"(r) : "t"((ld)x) : "st"); return r; }
long long llrint(double x) { long long r; __asm__ ("fistpll %0" : "=m"(r) : "t"((ld)x) : "st"); return r; }

double fmin(double x, double y)
{
    if (x != x) return y;
    if (y != y) return x;
    if (x == y) return signbit(x) ? x : y;          /* -0 is smaller than +0 */
    return x < y ? x : y;
}
double fmax(double x, double y)
{
    if (x != x) return y;
    if (y != y) return x;
    if (x == y) return signbit(x) ? y : x;
    return x > y ? x : y;
}

double frexp(double x, int *e)
{
    *e = 0;
    if (x == 0 || x != x || isinf(x)) return x;
    uint64_t u = bits(x);
    int ex = (int)((u >> 52) & 0x7ff);
    if (ex == 0) {                                  /* subnormal: scale it up first */
        x *= 18014398509481984.0;                   /* 2^54 */
        u = bits(x);
        ex = (int)((u >> 52) & 0x7ff) - 54;
    }
    *e = ex - 1022;
    return from_bits((u & ~(0x7ffULL << 52)) | (1022ULL << 52));
}
double ldexp(double x, int e) { return (double)x_scale(x, (ld)e); }
double scalbn(double x, int e) { return ldexp(x, e); }

double modf(double x, double *ip)
{
    if (isinf(x)) { *ip = x; return copysign(0, x); }
    *ip = trunc(x);
    if (x != x) return x;
    return copysign(x - *ip, x);
}

double fmod(double x, double y)
{
    if (x != x || y != y || isinf(x) || y == 0) return NAN;
    if (isinf(y)) return x;
    ld r = x;
    uint16_t sw;
    do __asm__ ("fprem; fnstsw %%ax" : "=t"(r), "=a"(sw) : "0"(r), "u"((ld)y));
    while (sw & 0x400);
    return (double)r;
}
double remainder(double x, double y)
{
    if (x != x || y != y || isinf(x) || y == 0) return NAN;
    if (isinf(y)) return x;
    ld r = x;
    uint16_t sw;
    do __asm__ ("fprem1; fnstsw %%ax" : "=t"(r), "=a"(sw) : "0"(r), "u"((ld)y));
    while (sw & 0x400);
    return (double)r;
}

/* ---- roots ---- */
double sqrt(double x) { return (double)x_sqrt(x); }   /* fsqrt rounds correctly at double precision */
float sqrtf(float x) { return (float)x_sqrt(x); }

double cbrt(double x)
{
    if (x == 0 || x != x || isinf(x)) return x;
    ld a = fabs(x);
    EXT_ENTER(a);
    ld r = exp2_ld(log2_ld(a) / 3);
    r -= (r * r * r - a) / (3 * r * r);             /* one Newton step polishes it */
    EXT_LEAVE(r);
    return (double)(x < 0 ? -r : r);
}

double hypot(double x, double y)
{
    if (isinf(x) || isinf(y)) return INFINITY;
    if (x != x || y != y) return NAN;
    ld a = x, b = y;
    EXT_ENTER2(a, b);
    ld r = x_sqrt(a * a + b * b);                   /* no overflow: long doubles reach 1e4932 */
    EXT_LEAVE(r);
    return (double)r;
}

/* ---- exponentials and logarithms ---- */
double exp2(double x)
{
    ld a = x;
    EXT_ENTER(a);
    ld r = exp2_ld(a);
    EXT_LEAVE(r);
    return (double)r;
}

double exp(double x)
{
    if (x != x) return x;
    ld a = x;
    EXT_ENTER(a);
    ld r = exp2_ld(a * c_l2e());
    EXT_LEAVE(r);
    return (double)r;
}

double expm1(double x)
{
    if (x != x || x == 0) return x;
    ld a = x;
    EXT_ENTER(a);
    ld t = a * c_l2e(), r;
    if (x_abs(t) <= 1) r = x_f2xm1(t);              /* accurate for small x */
    else r = exp2_ld(t) - 1;
    EXT_LEAVE(r);
    return (double)r;
}

static double log_with(double x, ld k)              /* k * log2(x) */
{
    if (x != x) return x;
    if (x < 0) return NAN;
    if (x == 0) return -INFINITY;
    if (isinf(x)) return x;
    ld a = x;
    EXT_ENTER2(a, k);
    ld r = (a > 0.7L && a < 1.4L) ? x_yl2xp1(a - 1, k) : x_yl2x(a, k);
    EXT_LEAVE(r);
    return (double)r;
}
double log(double x) { return log_with(x, c_ln2()); }
double log2(double x) { return log_with(x, 1.0L); }
double log10(double x) { return log_with(x, c_lg2()); }
double log1p(double x)
{
    if (x != x || x == 0) return x;
    if (x < -1) return NAN;
    if (x == -1) return -INFINITY;
    if (isinf(x)) return x;
    ld a = x;
    EXT_ENTER(a);
    ld r = (x_abs(a) < 0.29L) ? x_yl2xp1(a, c_ln2()) : x_yl2x(1 + a, c_ln2());
    EXT_LEAVE(r);
    return (double)r;
}

static int odd_integer(double y)
{
    if (fabs(y) >= 9007199254740992.0 || trunc(y) != y) return 0;
    return fmod(y, 2.0) != 0;
}

double pow(double x, double y)
{
    if (y == 0 || x == 1) return 1;
    if (x != x || y != y) return NAN;
    if (isinf(y)) {
        double ax = fabs(x);
        if (ax == 1) return 1;
        return (ax < 1) == (y < 0) ? INFINITY : 0;
    }
    if (x == 0) {
        if (y < 0) return odd_integer(y) ? copysign(INFINITY, x) : INFINITY;
        return odd_integer(y) ? x : 0;
    }
    if (isinf(x)) {
        if (x > 0) return y < 0 ? 0 : INFINITY;
        if (y < 0) return odd_integer(y) ? -0.0 : 0;
        return odd_integer(y) ? -INFINITY : INFINITY;
    }
    int negate = 0;
    if (x < 0) {
        if (trunc(y) != y) return NAN;              /* a negative number to a fractional power */
        negate = odd_integer(y);
        x = -x;
    }
    /* small whole powers by repeated squaring (exact while the result fits in 64 bits);
     * bigger ones by logarithm, because each squaring doubles the rounding error */
    int whole = trunc(y) == y && fabs(y) <= 64;
    uint32_t n = whole ? (uint32_t)fabs(y) : 0;
    ld b = x, e = y, r;
    EXT_ENTER2(b, e);
    if (whole) {
        r = 1;
        while (n) {
            if (n & 1) r *= b;
            b *= b;
            n >>= 1;
        }
        if (e < 0) r = 1 / r;
    } else {
        r = exp2_ld(e * log2_ld(b));
    }
    EXT_LEAVE(r);
    return (double)(negate ? -r : r);
}

/* ---- trigonometry ----
 * fsin and fcos are accurate for small angles, but their own range reduction uses a
 * 66-bit pi, which goes wrong near multiples of pi. So we reduce by pi/2 ourselves,
 * with pi/2 split in three parts (Cody and Waite), and only ask the FPU about
 * |r| <= pi/4. Good for |x| up to about 6e9; beyond that the FPU's fprem1 takes over. */
static ld reduce(double x, int *quadrant)
{
    static const ld P1 = 0xc90fdaa200000000p-63L, P2 = 0x85a308d300000000p-97L,
                    P3 = 0x98cc51701b839a25p-132L, TWO_OVER_PI = 0xa2f9836e4e44152ap-64L;
    ld a = x;
    EXT_ENTER(a);
    ld r;
    if (x_abs(a) < 6.0e9L) {
        ld k = x_rndint(a * TWO_OVER_PI);
        r = ((a - k * P1) - k * P2) - k * P3;
        *quadrant = (int)(long long)k & 3;
    } else {
        ld half_pi = c_pi() / 2;
        uint16_t sw;
        long long q = 0;
        r = a;
        do __asm__ ("fprem1; fnstsw %%ax" : "=t"(r), "=a"(sw) : "0"(r), "u"(half_pi));
        while (sw & 0x400);
        q = ((sw >> 9) & 1) | ((sw >> 13) & 2) | ((sw >> 6) & 4);   /* C1, C3, C0: the quotient's low bits */
        if (a < 0) q = -q;
        *quadrant = (int)(q & 3);
    }
    EXT_LEAVE(r);
    return r;
}
static inline ld fsin(ld r) { ld s; __asm__ ("fsin" : "=t"(s) : "0"(r)); return s; }
static inline ld fcos(ld r) { ld c; __asm__ ("fcos" : "=t"(c) : "0"(r)); return c; }

double sin(double x)
{
    if (isinf(x)) return NAN;
    if (x == 0 || x != x) return x;
    int q;
    ld r = reduce(x, &q);
    ld v = (q & 1) ? fcos(r) : fsin(r);
    return (double)((q & 2) ? -v : v);
}
double cos(double x)
{
    if (isinf(x)) return NAN;
    if (x != x) return x;
    int q;
    ld r = reduce(x, &q);
    ld v = (q & 1) ? fsin(r) : fcos(r);
    return (double)(((q + 1) & 2) ? -v : v);
}
double tan(double x)
{
    if (isinf(x)) return NAN;
    if (x == 0 || x != x) return x;
    int q;
    ld r = reduce(x, &q), t;
    __asm__ ("fptan; fstp %%st(0)" : "=t"(t) : "0"(r));
    EXT_ENTER(t);
    if (q & 1) t = -1 / t;
    EXT_LEAVE(t);
    return (double)t;
}
float sinf(float x) { return (float)sin(x); }
float cosf(float x) { return (float)cos(x); }

double atan(double x) { return (double)x_atan2(x, 1.0L); }
double atan2(double y, double x) { return (double)x_atan2(y, x); }
double asin(double x)
{
    if (!(fabs(x) <= 1)) return NAN;
    ld a = x;
    EXT_ENTER(a);
    ld r = x_atan2(a, x_sqrt((1 - a) * (1 + a)));
    EXT_LEAVE(r);
    return (double)r;
}
double acos(double x)
{
    if (!(fabs(x) <= 1)) return NAN;
    ld a = x;
    EXT_ENTER(a);
    ld r = 2 * x_atan2(x_sqrt(1 - a), x_sqrt(1 + a));
    EXT_LEAVE(r);
    return (double)r;
}

/* ---- hyperbolic functions ---- */
static ld expm1_ld(ld a)        /* e^a - 1 */
{
    ld t = a * c_l2e();
    return x_abs(t) <= 1 ? x_f2xm1(t) : exp2_ld(t) - 1;
}

double sinh(double x)
{
    if (x != x || isinf(x) || x == 0) return x;
    ld a = fabs(x);
    EXT_ENTER(a);
    ld r;
    if (a < 22) { ld t = expm1_ld(a); r = (t + t / (t + 1)) / 2; }
    else r = exp2_ld(a * c_l2e()) / 2;
    EXT_LEAVE(r);
    return (double)(x < 0 ? -r : r);
}
double cosh(double x)
{
    if (x != x) return x;
    if (isinf(x)) return INFINITY;
    ld a = fabs(x);
    EXT_ENTER(a);
    ld e = exp2_ld(a * c_l2e());
    ld r = (e + 1 / e) / 2;
    EXT_LEAVE(r);
    return (double)r;
}
double tanh(double x)
{
    if (x != x || x == 0) return x;
    if (fabs(x) > 22) return copysign(1.0, x);
    ld a = fabs(x);
    EXT_ENTER(a);
    ld t = expm1_ld(2 * a);
    ld r = t / (t + 2);
    EXT_LEAVE(r);
    return (double)(x < 0 ? -r : r);
}
double asinh(double x)
{
    if (x != x || isinf(x) || x == 0) return x;
    ld a = fabs(x);
    EXT_ENTER(a);
    ld r;
    if (a > 1e10L) r = log_ld(a) + c_ln2();
    else r = x_yl2xp1(a + a * a / (1 + x_sqrt(1 + a * a)), c_ln2());
    EXT_LEAVE(r);
    return (double)(x < 0 ? -r : r);
}
double acosh(double x)
{
    if (x != x) return x;
    if (x < 1) return NAN;
    if (isinf(x)) return x;
    ld a = x;
    EXT_ENTER(a);
    ld r, t = a - 1;
    if (a > 1e10L) r = log_ld(a) + c_ln2();
    else r = x_yl2xp1(t + x_sqrt(2 * t + t * t), c_ln2());
    EXT_LEAVE(r);
    return (double)r;
}
double atanh(double x)
{
    if (x != x || x == 0) return x;
    double ax = fabs(x);
    if (ax > 1) return NAN;
    if (ax == 1) return copysign(INFINITY, x);
    ld a = ax;
    EXT_ENTER(a);
    ld r = 0.5L * x_yl2xp1(2 * a / (1 - a), c_ln2());
    EXT_LEAVE(r);
    return (double)(x < 0 ? -r : r);
}

/* ---- rounding mode (QuickJS asks; we always round to nearest) ---- */
#include <fenv.h>
int fegetround(void) { return fpu_get() & 0xc00; }
int fesetround(int mode)
{
    if (mode & ~0xc00) return -1;
    fpu_set((uint16_t)((fpu_get() & ~0xc00) | mode));
    return 0;
}
