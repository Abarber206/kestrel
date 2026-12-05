/* Kestrel C library: formatted output.
 * Everything goes to the program's terminal (stdout and stderr are the same place). */
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <math.h>

int write(int fd, const void *buf, int len);

struct _kfile { int fd; };
static struct _kfile files[3] = { { 0 }, { 1 }, { 2 } };
FILE *stdin = &files[0], *stdout = &files[1], *stderr = &files[2];

/* ---- the formatter ---- */
struct out { char *buf; size_t size, pos; };

static void put(struct out *o, char c) { if (o->pos + 1 < o->size) o->buf[o->pos] = c; o->pos++; }
static void puts_n(struct out *o, const char *s, int n) { while (n-- > 0) put(o, *s++); }
static void pad(struct out *o, char c, int n) { while (n-- > 0) put(o, c); }

static uint32_t div64(uint64_t *n, uint32_t base)
{
    uint32_t hi = (uint32_t)(*n >> 32), lo = (uint32_t)*n, qhi = hi / base, r = hi % base, qlo;
    __asm__ ("divl %4" : "=a"(qlo), "=d"(r) : "a"(lo), "d"(r), "rm"(base));
    *n = ((uint64_t)qhi << 32) | qlo;
    return r;
}

static int utoa(uint64_t u, unsigned base, bool upper, char *out)   /* returns length; no terminator */
{
    const char *dg = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char r[24];
    int n = 0;
    do r[n++] = dg[div64(&u, base)]; while (u);
    for (int i = 0; i < n; i++) out[i] = r[n - 1 - i];
    return n;
}

/* Decimal digits of a positive finite v, rounded to nd significant digits (1..18).
 * Returns the decimal exponent of the first digit. Long double arithmetic keeps
 * this right to the last digit for the precisions people actually print. */
static long double pow10_ld(int e)
{
    long double r = 1, b = 10;
    unsigned n = (unsigned)(e < 0 ? -e : e);
    while (n) { if (n & 1) r *= b; b *= b; n >>= 1; }
    return e < 0 ? 1 / r : r;
}
static uint64_t pow10_u(int e) { uint64_t r = 1; while (e-- > 0) r *= 10; return r; }

static int float_digits(double v, int nd, char *out)
{
    uint16_t cw, ext;
    __asm__ volatile ("fnstcw %0" : "=m"(cw));
    ext = cw | 0x300;                                /* all 64 bits for this */
    __asm__ volatile ("fldcw %0" :: "m"(ext));
    int e = (int)floor(log10(v));
    if ((long double)v >= pow10_ld(e + 1)) e++;
    if ((long double)v < pow10_ld(e)) e--;
    long double scaled = (long double)v * pow10_ld(nd - 1 - e);
    long double r;
    __asm__ ("frndint" : "=t"(r) : "0"(scaled));
    uint64_t n = (uint64_t)r;
    if (n >= pow10_u(nd)) { n = (n + 5) / 10; e++; }
    __asm__ volatile ("fldcw %0" :: "m"(cw));
    char tmp[24];
    int len = utoa(n, 10, false, tmp);
    for (int i = 0; i < nd; i++) out[i] = i < len ? tmp[i] : '0';
    return e;
}

/* %f, exactly: a double is m * 2^e, so its integer part and fraction can be written
 * out digit by digit with a little big-number arithmetic, then rounded half to even. */
static int format_fixed(double v, int prec, bool alt, char *s, int cap)
{
    union { double d; uint64_t u; } b = { v };
    int ex = (int)((b.u >> 52) & 0x7ff);
    uint64_t m = b.u & ((1ULL << 52) - 1);
    if (ex) m |= 1ULL << 52; else ex = 1;
    int e2 = ex - 1075;                             /* v = m * 2^e2 */
    if (prec > 47) prec = 47;
    uint32_t I[36] = { 0 }, F[38] = { 0 };          /* integer part; fraction F / 2^k */
    int k = 0;
    if (e2 >= 0) {
        int w = e2 / 32, sh = e2 % 32;
        uint64_t lo = m << sh, hi = sh ? m >> (64 - sh) : 0;
        I[w] = (uint32_t)lo; I[w + 1] = (uint32_t)(lo >> 32); I[w + 2] = (uint32_t)hi;
    } else {
        k = -e2;
        if (k < 53) { uint64_t ip = m >> k; I[0] = (uint32_t)ip; I[1] = (uint32_t)(ip >> 32); m &= (1ULL << k) - 1; }
        F[0] = (uint32_t)m; F[1] = (uint32_t)(m >> 32);
    }
    /* integer digits: divide by 10^9 until nothing is left */
    char ib[330];
    int il = 0;
    for (;;) {
        int top = 35;
        while (top >= 0 && !I[top]) top--;
        if (top < 0) break;
        uint64_t r = 0;
        for (int i = top; i >= 0; i--) {
            uint64_t cur = (r << 32) | I[i];
            uint32_t rem = div64(&cur, 1000000000u);   /* cur becomes the quotient */
            I[i] = (uint32_t)cur;
            r = rem;
        }
        for (int d = 0; d < 9; d++) { ib[il++] = (char)('0' + r % 10); r /= 10; }
    }
    while (il > 1 && ib[il - 1] == '0') il--;
    if (!il) ib[il++] = '0';
    /* fraction digits: multiply by ten, take the bits above 2^k */
    char fb[48];
    int nl = (k + 31) / 32 + 1;
    for (int i = 0; i < prec; i++) {
        uint32_t carry = 0;
        for (int j = 0; j < nl; j++) { uint64_t t = (uint64_t)F[j] * 10 + carry; F[j] = (uint32_t)t; carry = (uint32_t)(t >> 32); }
        int w = k / 32, sh = k % 32;
        uint32_t d = sh ? (F[w] >> sh) | (F[w + 1] << (32 - sh)) : F[w];
        d &= 15;
        fb[i] = (char)('0' + d);
        if (sh) { F[w] &= (1u << sh) - 1; F[w + 1] = 0; } else F[w] = 0;
    }
    /* round half to even on what is left */
    bool up = false;
    if (k) {
        int hb = k - 1;
        bool half = (F[hb / 32] >> (hb % 32)) & 1, rest = false;
        for (int j = 0; j <= hb / 32 && !rest; j++) {
            uint32_t mask = j < hb / 32 ? 0xffffffffu : (1u << (hb % 32)) - 1;
            if (F[j] & mask) rest = true;
        }
        int last = prec ? fb[prec - 1] - '0' : ib[0] - '0';
        up = half && (rest || (last & 1));
    }
    for (int i = prec - 1; up && i >= 0; i--) { if (fb[i] == '9') fb[i] = '0'; else { fb[i]++; up = false; } }
    for (int i = 0; up && i < il; i++) { if (ib[i] == '9') ib[i] = '0'; else { ib[i]++; up = false; } }
    if (up) ib[il++] = '1';
    int n = 0;
    for (int i = il - 1; i >= 0 && n < cap - 2; i--) s[n++] = ib[i];
    if (prec || alt) s[n++] = '.';
    for (int i = 0; i < prec && n < cap; i++) s[n++] = fb[i];
    return n;
}

/* %f, %e and %g of a finite non-negative value, written into s (returns length) */
static int format_float(double v, char conv, int prec, bool alt, char *s, int cap)
{
    bool upper = conv == 'E' || conv == 'G';
    char c = (char)(conv | 32);
    char dg[24];
    int n = 0;
    if (prec < 0) prec = 6;
    if (c == 'g') {
        int p = prec ? prec : 1;
        if (p > 17) p = 17;
        int x = v == 0 ? 0 : float_digits(v, p, dg);
        if (x >= -4 && x < p) { c = 'f'; prec = p - 1 - x; }
        else { c = 'e'; prec = p - 1; }
        if (!alt) {
            /* %g drops trailing zeros: work out how many digits really matter */
            int keep = p;
            if (v == 0) keep = 1;
            else while (keep > 1 && dg[keep - 1] == '0') keep--;
            if (c == 'f') { int frac = keep - 1 - x; prec = frac > 0 ? frac : 0; }
            else prec = keep - 1;
        }
    }
    if (c == 'e') {
        if (prec > 17) prec = 17;
        int x = 0;
        if (v == 0) memset(dg, '0', (size_t)prec + 1);
        else x = float_digits(v, prec + 1, dg);
        s[n++] = dg[0];
        if (prec || alt) s[n++] = '.';
        for (int i = 1; i <= prec; i++) s[n++] = dg[i];
        s[n++] = upper ? 'E' : 'e';
        s[n++] = x < 0 ? '-' : '+';
        if (x < 0) x = -x;
        char t[8];
        int tl = utoa((uint64_t)x, 10, false, t);
        if (tl < 2) s[n++] = '0';
        for (int i = 0; i < tl; i++) s[n++] = t[i];
        return n;
    }
    return format_fixed(v, prec, alt, s, cap);
}

static void format(struct out *o, const char *fmt, va_list ap)
{
    for (; *fmt; fmt++) {
        if (*fmt != '%') { put(o, *fmt); continue; }
        fmt++;
        bool left = false, zero = false, plus = false, space = false, alt = false;
        for (;; fmt++) {
            if (*fmt == '-') left = true;
            else if (*fmt == '0') zero = true;
            else if (*fmt == '+') plus = true;
            else if (*fmt == ' ') space = true;
            else if (*fmt == '#') alt = true;
            else break;
        }
        int width = 0, prec = -1;
        if (*fmt == '*') { width = va_arg(ap, int); if (width < 0) { left = true; width = -width; } fmt++; }
        else while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            if (*fmt == '*') { prec = va_arg(ap, int); fmt++; }
            else while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + (*fmt++ - '0');
        }
        int lng = 0;
        for (;; fmt++) {
            if (*fmt == 'l') lng++;
            else if (*fmt == 'h' || *fmt == 'z' || *fmt == 't') ;
            else if (*fmt == 'j' || *fmt == 'q' || *fmt == 'L') lng = 2;
            else break;
        }
        char tmp[420];             /* room for %f of 1e308 */
        const char *s = tmp;
        int len = 0;
        const char *sign = "";
        const char *prefix = "";
        bool is_num = false;
        switch (*fmt) {
        case 'c': tmp[0] = (char)va_arg(ap, int); len = 1; break;
        case 's':
            s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            len = (int)(prec >= 0 ? strnlen(s, (size_t)prec) : strlen(s));
            break;
        case 'd': case 'i': {
            int64_t v = lng >= 2 ? va_arg(ap, long long) : va_arg(ap, int);
            uint64_t u = v < 0 ? (uint64_t)0 - (uint64_t)v : (uint64_t)v;
            sign = v < 0 ? "-" : plus ? "+" : space ? " " : "";
            len = utoa(u, 10, false, tmp);
            is_num = true;
            break;
        }
        case 'u': case 'x': case 'X': case 'o': case 'p': {
            uint64_t u;
            unsigned base = *fmt == 'u' ? 10 : *fmt == 'o' ? 8 : 16;
            if (*fmt == 'p') { u = (uintptr_t)va_arg(ap, void *); prefix = "0x"; }
            else u = lng >= 2 ? va_arg(ap, unsigned long long) : va_arg(ap, unsigned);
            if (alt && u && base == 16) prefix = *fmt == 'X' ? "0X" : "0x";
            if (alt && base == 8) prefix = "0";
            len = utoa(u, base, *fmt == 'X', tmp);
            is_num = true;
            break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': {
            double v = va_arg(ap, double);
            sign = signbit(v) ? "-" : plus ? "+" : space ? " " : "";
            v = fabs(v);
            if (v != v) { s = (*fmt | 32) == *fmt ? "nan" : "NAN"; len = 3; zero = false; }
            else if (isinf(v)) { s = (*fmt | 32) == *fmt ? "inf" : "INF"; len = 3; zero = false; }
            else len = format_float(v, *fmt, prec, alt, tmp, (int)sizeof tmp);
            prec = -1;
            break;
        }
        case '%': tmp[0] = '%'; len = 1; break;
        case 0: return;
        default: tmp[0] = '%'; tmp[1] = *fmt; len = 2; break;
        }
        int zeros = 0;
        if (is_num && prec >= 0) { zeros = prec > len ? prec - len : 0; zero = false; if (prec == 0 && len == 1 && tmp[0] == '0') len = 0; }
        int total = (int)strlen(sign) + (int)strlen(prefix) + zeros + len;
        if (!left && !zero) pad(o, ' ', width - total);
        puts_n(o, sign, (int)strlen(sign));
        puts_n(o, prefix, (int)strlen(prefix));
        if (!left && zero) pad(o, '0', width - total);
        pad(o, '0', zeros);
        puts_n(o, s, len);
        if (left) pad(o, ' ', width - total);
    }
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    struct out o = { buf, size, 0 };
    format(&o, fmt, ap);
    if (size) buf[o.pos < size ? o.pos : size - 1] = 0;
    return (int)o.pos;
}
int vsprintf(char *buf, const char *fmt, va_list ap) { return vsnprintf(buf, (size_t)-1 / 2, fmt, ap); }
int snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}
int sprintf(char *buf, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsprintf(buf, fmt, ap);
    va_end(ap);
    return n;
}

/* ---- output to the terminal ---- */
int vfprintf(FILE *f, const char *fmt, va_list ap)
{
    char small[512];
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(small, sizeof small, fmt, ap);
    if (n < (int)sizeof small) {
        write(f->fd == 0 ? 1 : f->fd, small, n);
    } else {
        char big[8192];                             /* long output: format again into a bigger buffer */
        int m = vsnprintf(big, sizeof big, fmt, copy);
        write(f->fd == 0 ? 1 : f->fd, big, m < (int)sizeof big ? m : (int)sizeof big - 1);
    }
    va_end(copy);
    return n;
}
int vprintf(const char *fmt, va_list ap) { return vfprintf(stdout, fmt, ap); }
int fprintf(FILE *f, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vfprintf(f, fmt, ap);
    va_end(ap);
    return n;
}
int printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vfprintf(stdout, fmt, ap);
    va_end(ap);
    return n;
}
size_t fwrite(const void *p, size_t size, size_t n, FILE *f)
{
    size_t total = size * n;
    const char *c = p;
    while (total) {
        int chunk = total > 65536 ? 65536 : (int)total;
        write(f->fd == 0 ? 1 : f->fd, c, chunk);
        c += chunk;
        total -= (size_t)chunk;
    }
    return n;
}
int fputc(int c, FILE *f) { char ch = (char)c; write(f->fd == 0 ? 1 : f->fd, &ch, 1); return c & 255; }
int putc(int c, FILE *f) { return fputc(c, f); }
int putchar(int c) { return fputc(c, stdout); }
int fputs(const char *s, FILE *f) { fwrite(s, 1, strlen(s), f); return 0; }
int puts(const char *s) { fputs(s, stdout); fputc('\n', stdout); return 0; }
int fflush(FILE *f) { (void)f; return 0; }
