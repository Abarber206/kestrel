/* Host test for Kestrel's C library (programs/lib): build it for 32-bit Linux with every
 * symbol prefixed k_, then compare printf, math and malloc against glibc.
 *   make libk-test */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <math.h>

/* what the library needs from the kernel */
static char heap[256 << 20] __attribute__((aligned(16)));
static size_t brk_off;
void *k_sbrk(int incr) { if (incr <= 0) return heap + brk_off; if (brk_off + incr > sizeof heap) return (void *)-1; void *p = heap + brk_off; brk_off += incr; return p; }
int k_write(int fd, const void *b, int n) { return (int)fwrite(b, 1, n, stdout); }
int k_read(int fd, void *b, int n) { return 0; }
struct date { int year, month, day, hour, minute, second; };
void k_get_date(struct date *d) { d->year = 2026; d->month = 12; d->day = 5; d->hour = 15; d->minute = 30; d->second = 0; }
unsigned k_uptime_ms(void) { return 12345; }
void k_exit(int c) { exit(c); }
int k_syscall_dummy;

int k_snprintf(char *b, size_t n, const char *f, ...);
void *k_malloc(size_t), *k_realloc(void *, size_t), *k_calloc(size_t, size_t);
void k_free(void *);
size_t k_malloc_usable_size(void *);
double k_strtod(const char *, char **);
#define M(n) double k_##n(double);
M(sin) M(cos) M(tan) M(asin) M(acos) M(atan) M(exp) M(expm1) M(log) M(log2) M(log10) M(log1p)
M(sinh) M(cosh) M(tanh) M(asinh) M(acosh) M(atanh) M(cbrt) M(sqrt) M(floor) M(ceil) M(trunc) M(round) M(rint)
double k_pow(double, double), k_atan2(double, double), k_hypot(double, double), k_fmod(double, double);
long k_lrint(double);
int k_gmtime_check;

/* Kestrel runs programs with the FPU at double precision; glibc's i386 math expects the
 * default extended precision, so each side gets its own setting */
static void cw_kestrel(void) { uint16_t cw = 0x027F; __asm__ volatile ("fldcw %0" :: "m"(cw)); }
static void cw_glibc(void) { uint16_t cw = 0x037F; __asm__ volatile ("fldcw %0" :: "m"(cw)); }

static int fails;
static void check_fmt(const char *fmt, double v)
{
    char a[512], b[512];
    snprintf(a, sizeof a, fmt, v);
    cw_kestrel(); k_snprintf(b, sizeof b, fmt, v); cw_glibc();
    if (strcmp(a, b)) { printf("printf %-8s %.17g: glibc '%s' kestrel '%s'\n", fmt, v, a, b); fails++; }
}
static void check_fmt_i(const char *fmt, long long v)
{
    char a[512], b[512];
    snprintf(a, sizeof a, fmt, v, v);
    k_snprintf(b, sizeof b, fmt, v, v);
    if (strcmp(a, b)) { printf("printf %-8s %lld: glibc '%s' kestrel '%s'\n", fmt, v, a, b); fails++; }
}

static double K1(double (*f)(double), double x) { cw_kestrel(); double r = f(x); cw_glibc(); return r; }
static double K2(double (*f)(double, double), double x, double y) { cw_kestrel(); double r = f(x, y); cw_glibc(); return r; }

static double ulps(double got, double want)
{
    if (isnan(want)) return isnan(got) ? 0 : 1e9;
    if (isinf(want) || isinf(got)) return got == want ? 0 : 1e9;
    if (got == want) return 0;
    double u = fabs(nextafter(want, INFINITY) - want);
    if (u == 0 || !isfinite(u)) u = fabs(want - nextafter(want, -INFINITY));
    return fabs(got - want) / u;
}

static uint64_t rs = 88172645463325252ull;
static uint64_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }
static double urand(double lo, double hi) { return lo + (hi - lo) * (double)(rnd() >> 11) / 9007199254740992.0; }

int main(void)
{

    /* ---- printf ---- */
    const char *ffmts[] = { "%f", "%.0f", "%.1f", "%.2f", "%.3f", "%.10f", "%e", "%.0e", "%.3e", "%E", "%g", "%.3g",
                            "%.10g", "%.17g", "%G", "%#g", "%10.2f", "%-10.2f|", "%+f", "% f", "%010.3f", "%5.2f", "%9.1f", "%0.1f" };
    double vals[] = { 0, -0.0, 1, -1, 0.5, 1.5, 2.5, 0.1, 0.05, 0.005, 0.0005, 9.9996, 99.995, 123.456, 1e-5, 1e-7,
                      3.14159265358979, 2.718281828459045, 1e10, 1.23456789e15, 1e17, 1e21, 1.5e300, 4.9e-324, 2.2250738585072014e-308,
                      1e308, 123456789012345678.0, 0.999999, 0.9999999, 99999.95, 1e100, 6.02214076e23, NAN, INFINITY, -INFINITY };
    for (size_t i = 0; i < sizeof ffmts / sizeof *ffmts; i++)
        for (size_t j = 0; j < sizeof vals / sizeof *vals; j++)
            check_fmt(ffmts[i], vals[j]);
    for (int k = 0; k < 20000; k++) {
        double v = urand(-1, 1) * pow(10, (int)urand(-12, 16));
        check_fmt("%g", v); check_fmt("%.2f", v); check_fmt("%.6e", v); check_fmt("%.12g", v);
    }
    const char *ifmts[] = { "%lld", "%5lld", "%-5lld|", "%05lld", "%llx", "%#llx", "%llX", "%llo", "%+lld", "%.3lld", "%*lld" };
    long long ivals[] = { 0, 1, -1, 42, -42, 123456, 2147483647LL, -2147483648LL, 9223372036854775807LL };
    for (size_t i = 0; i < sizeof ifmts / sizeof *ifmts; i++)
        for (size_t j = 0; j < sizeof ivals / sizeof *ivals; j++)
            if (strcmp(ifmts[i], "%*lld")) check_fmt_i(ifmts[i], ivals[j]);
    {
        char a[64], b[64];
        snprintf(a, sizeof a, "[%s|%10s|%-6s|%.3s|%c|%%]", "hi", "right", "left", "truncate", 'Z');
        k_snprintf(b, sizeof b, "[%s|%10s|%-6s|%.3s|%c|%%]", "hi", "right", "left", "truncate", 'Z');
        if (strcmp(a, b)) { printf("strings: '%s' vs '%s'\n", a, b); fails++; }
        snprintf(a, sizeof a, "%5d|%-5u|%02x|%08X|%.*s", -7, 9u, 10u, 0xBEEFu, 2, "abc");
        k_snprintf(b, sizeof b, "%5d|%-5u|%02x|%08X|%.*s", -7, 9u, 10u, 0xBEEFu, 2, "abc");
        if (strcmp(a, b)) { printf("ints: '%s' vs '%s'\n", a, b); fails++; }
    }
    printf("printf: %s\n", fails ? "differences above" : "matches glibc");
    int pf = fails;

    /* ---- math: worst error in ulps over random arguments ---- */
    struct { const char *name; double (*k)(double); double (*g)(double); double lo, hi; } fn[] = {
        { "sin", k_sin, sin, -10, 10 }, { "cos", k_cos, cos, -10, 10 }, { "tan", k_tan, tan, -1.5, 1.5 },
        { "sin(big)", k_sin, sin, -1e6, 1e6 },
        { "asin", k_asin, asin, -1, 1 }, { "acos", k_acos, acos, -1, 1 }, { "atan", k_atan, atan, -100, 100 },
        { "exp", k_exp, exp, -700, 700 }, { "exp(small)", k_exp, exp, -1, 1 }, { "expm1", k_expm1, expm1, -2, 2 },
        { "log", k_log, log, 1e-300, 1e300 }, { "log(near 1)", k_log, log, 0.5, 2 }, { "log2", k_log2, log2, 1e-10, 1e10 },
        { "log10", k_log10, log10, 1e-10, 1e10 }, { "log1p", k_log1p, log1p, -0.9, 3 },
        { "sinh", k_sinh, sinh, -30, 30 }, { "cosh", k_cosh, cosh, -30, 30 }, { "tanh", k_tanh, tanh, -5, 5 },
        { "asinh", k_asinh, asinh, -100, 100 }, { "acosh", k_acosh, acosh, 1, 100 }, { "atanh", k_atanh, atanh, -0.99, 0.99 },
        { "cbrt", k_cbrt, cbrt, -1e6, 1e6 }, { "sqrt", k_sqrt, sqrt, 0, 1e6 },
        { "floor", k_floor, floor, -1e6, 1e6 }, { "ceil", k_ceil, ceil, -1e6, 1e6 }, { "trunc", k_trunc, trunc, -1e6, 1e6 },
        { "round", k_round, round, -1e6, 1e6 }, { "rint", k_rint, rint, -1e6, 1e6 },
    };
    int mf = 0;
    for (size_t i = 0; i < sizeof fn / sizeof *fn; i++) {
        double worst = 0, at = 0;
        for (int k = 0; k < 200000; k++) {
            double x = urand(fn[i].lo, fn[i].hi);
            double e = ulps(K1(fn[i].k, x), fn[i].g(x));
            if (e > worst) { worst = e; at = x; }
        }
        int bad = worst > 2;
        mf += bad;
        printf("  %-12s worst %.2f ulp%s", fn[i].name, worst, bad ? " <-- " : "");
        if (bad) printf(" at %.17g (got %.17g want %.17g)", at, K1(fn[i].k, at), fn[i].g(at));
        printf("\n");
    }
    {   /* pow, atan2, hypot, fmod */
        double wp = 0, wa = 0, wh = 0, wf = 0;
        for (int k = 0; k < 200000; k++) {
            double x = urand(0, 100), y = urand(-20, 20);
            wp = fmax(wp, ulps(K2(k_pow, x, y), pow(x, y)));
            double a = urand(-5, 5), b = urand(-5, 5);
            wa = fmax(wa, ulps(K2(k_atan2, a, b), atan2(a, b)));
            wh = fmax(wh, ulps(K2(k_hypot, a * 1e200, b * 1e200), hypot(a * 1e200, b * 1e200)));
            wf = fmax(wf, ulps(K2(k_fmod, x * 1e5, y), fmod(x * 1e5, y)));
        }
        printf("  pow worst %.2f ulp, atan2 %.2f, hypot %.2f, fmod %.2f\n", wp, wa, wh, wf);
        if (wp > 2 || wa > 2 || wh > 2 || wf > 0) mf++;
        /* exact and special cases */
        struct { double x, y; } pc[] = { {10, 2}, {10, 21}, {10, 22}, {2, 0.5}, {-8, 1.0/3}, {-2, 3}, {-2, -3}, {0, -1}, {-0.0, -3}, {-0.0, 2},
                                        {INFINITY, -1}, {-INFINITY, 3}, {-INFINITY, 2}, {0.5, INFINITY}, {2, -INFINITY}, {1, NAN}, {NAN, 0},
                                        {-1, INFINITY}, {1e300, 2}, {1e-300, -2}, {2, 1024}, {2, -1074}, {2, -1080}, {1.0000001, 1e9} };
        for (size_t i = 0; i < sizeof pc / sizeof *pc; i++) {
            double g = pow(pc[i].x, pc[i].y), kk = K2(k_pow, pc[i].x, pc[i].y);
            if (ulps(kk, g) > 1 || (!isnan(g) && signbit(g) != signbit(kk))) { printf("  pow(%g, %g): glibc %.17g kestrel %.17g\n", pc[i].x, pc[i].y, g, kk); mf++; }
        }
        double sp[] = { 0.0, -0.0, INFINITY, -INFINITY, NAN, 1e-310, -1e-310 };
        for (size_t i = 0; i < sizeof fn / sizeof *fn; i++)
            for (size_t j = 0; j < sizeof sp / sizeof *sp; j++) {
                double g = fn[i].g(sp[j]), kk = K1(fn[i].k, sp[j]);
                if (ulps(kk, g) > 1 || (!isnan(g) && signbit(g) != signbit(kk))) { printf("  %s(%g): glibc %.17g kestrel %.17g\n", fn[i].name, sp[j], g, kk); mf++; }
            }
    }
    printf("math: %s\n", mf ? "PROBLEMS above" : "within 2 ulp everywhere tested");

    /* ---- malloc: random allocate / free / realloc with patterns checked ---- */
    enum { N = 20000 };
    static unsigned char *ptr[N];
    static size_t len[N];
    int mm = 0;
    for (int round = 0; round < 2000000; round++) {
        int i = (int)(rnd() % N);
        if (ptr[i]) {
            for (size_t k = 0; k < len[i]; k++) if (ptr[i][k] != (unsigned char)(i + k)) { mm++; break; }
            if (rnd() & 1) { k_free(ptr[i]); ptr[i] = NULL; continue; }
            size_t nl = (rnd() & 7) == 0 ? rnd() % 100000 : rnd() % 300;
            unsigned char *q = k_realloc(ptr[i], nl ? nl : 1);
            if (!nl) nl = 1;
            for (size_t k = 0; k < (nl < len[i] ? nl : len[i]); k++) if (q[k] != (unsigned char)(i + k)) { mm++; break; }
            ptr[i] = q; len[i] = nl;
        } else {
            size_t nl = (rnd() & 15) == 0 ? rnd() % 200000 : rnd() % 200;
            ptr[i] = k_malloc(nl);
            len[i] = nl;
            if (((uintptr_t)ptr[i] & 7) || k_malloc_usable_size(ptr[i]) < nl) mm++;
        }
        for (size_t k = 0; k < len[i]; k++) ptr[i][k] = (unsigned char)(i + k);
    }
    size_t live = 0;
    for (int i = 0; i < N; i++) if (ptr[i]) { live += len[i]; k_free(ptr[i]); ptr[i] = NULL; }
    printf("malloc: %s (heap grew to %zu KB for %zu KB live at the end)\n", mm ? "CORRUPTION" : "2M operations, data intact", brk_off >> 10, live >> 10);
    void *big = k_malloc(50 << 20);
    printf("malloc: after freeing everything, a 50 MB block %s\n", big && brk_off < (130u << 20) ? "reused the freed space" : "needed new memory");

    double sd = k_strtod("  -12.5e3xyz", NULL);
    if (sd != -12500) { printf("strtod: %g\n", sd); mf++; }
    return (pf || mf || mm) ? 1 : 0;
}
