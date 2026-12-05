/* Kestrel programs - a tiny C library */
#include "kestrel.h"
#include <ctype.h>
#include <math.h>

/* ---- system call wrappers ---- */
void exit(int code) { syscall1(SYS_EXIT, code); for (;;) ; }
int write(int fd, const void *buf, int len) { return syscall3(SYS_WRITE, fd, buf, len); }
int read(int fd, void *buf, int len) { return syscall3(SYS_READ, fd, buf, len); }
void sleep_ms(int ms) { syscall1(SYS_SLEEP, ms); }
unsigned uptime_ms(void) { return (unsigned)syscall0(SYS_TIME); }
int getpid(void) { return syscall0(SYS_GETPID); }
void *sbrk(int incr) { return (void *)syscall1(SYS_SBRK, incr); }
int read_file(const char *path, void *buf, int max) { return syscall3(SYS_READFILE, path, buf, max); }
int write_file(const char *path, const void *buf, int len) { return syscall3(SYS_WRITEFILE, path, buf, len); }
int random_int(void) { return syscall0(SYS_RANDOM); }
int rand_range(int lo, int hi) { return lo + random_int() % (hi - lo + 1); }
void yield(void) { syscall0(SYS_YIELD); }
void get_date(struct date *d) { syscall1(SYS_DATE, d); }

/* ---- memory and strings ---- */
void *memset(void *d, int c, size_t n)
{
    void *r = d;
    __asm__ volatile ("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory");
    return r;
}
void *memcpy(void *d, const void *s, size_t n)
{
    void *r = d;
    __asm__ volatile ("rep movsb" : "+D"(d), "+S"(s), "+c"(n) :: "memory");
    return r;
}
void *memmove(void *d, const void *s, size_t n)
{
    unsigned char *dp = d;
    const unsigned char *sp = s;
    if (dp <= sp || dp >= sp + n) return memcpy(d, s, n);
    /* overlapping, destination after source: copy backwards */
    const unsigned char *se = sp + n - 1;
    unsigned char *de = dp + n - 1;
    __asm__ volatile ("std; rep movsb; cld" : "+D"(de), "+S"(se), "+c"(n) :: "memory");
    return d;
}
int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *x = a, *y = b;
    for (size_t i = 0; i < n; i++) if (x[i] != y[i]) return x[i] - y[i];
    return 0;
}
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
int strcmp(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return (unsigned char)*a - (unsigned char)*b; }
int strncmp(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) if (a[i] != b[i] || !a[i]) return (unsigned char)a[i] - (unsigned char)b[i];
    return 0;
}
char *strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) ; return r; }
char *strncpy(char *d, const char *s, size_t n)
{
    size_t i = 0;
    for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = 0;
    return d;
}
char *strcat(char *d, const char *s) { strcpy(d + strlen(d), s); return d; }
char *strchr(const char *s, int c) { for (; *s; s++) if (*s == (char)c) return (char *)s; return c ? NULL : (char *)s; }
char *strrchr(const char *s, int c)
{
    const char *last = NULL;
    for (;; s++) { if (*s == (char)c) last = s; if (!*s) return (char *)last; }
}
void *memchr(const void *s, int c, size_t n)
{
    const unsigned char *p = s;
    for (size_t i = 0; i < n; i++) if (p[i] == (unsigned char)c) return (void *)(p + i);
    return NULL;
}
size_t strnlen(const char *s, size_t max) { size_t n = 0; while (n < max && s[n]) n++; return n; }
char *strncat(char *d, const char *s, size_t n)
{
    char *e = d + strlen(d);
    while (n-- && *s) *e++ = *s++;
    *e = 0;
    return d;
}
char *strstr(const char *h, const char *n)
{
    size_t ln = strlen(n);
    if (!ln) return (char *)h;
    for (; *h; h++) if (*h == *n && !strncmp(h, n, ln)) return (char *)h;
    return NULL;
}
char *strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}
size_t strspn(const char *s, const char *a) { size_t n = 0; while (s[n] && strchr(a, s[n])) n++; return n; }
size_t strcspn(const char *s, const char *r) { size_t n = 0; while (s[n] && !strchr(r, s[n])) n++; return n; }
int strcasecmp(const char *a, const char *b)
{
    while (*a && tolower(*a) == tolower(*b)) { a++; b++; }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}
int strncasecmp(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        int x = tolower((unsigned char)a[i]), y = tolower((unsigned char)b[i]);
        if (x != y || !x) return x - y;
    }
    return 0;
}
char *strerror(int err) { (void)err; return "error"; }

/* ---- numbers from text ---- */
static unsigned long long parse_ull(const char *s, char **end, int base, int *neg)
{
    const char *p = s;
    unsigned long long v = 0;
    while (isspace(*p)) p++;
    *neg = 0;
    if (*p == '-' || *p == '+') *neg = *p++ == '-';
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] | 32) == 'x' && isxdigit(p[2])) { p += 2; base = 16; }
    else if (base == 0) base = *p == '0' ? 8 : 10;
    const char *start = p;
    for (;; p++) {
        int d = isdigit(*p) ? *p - '0' : isalpha(*p) ? (*p | 32) - 'a' + 10 : 99;
        if (d >= base) break;
        v = v * (unsigned)base + (unsigned)d;
    }
    if (end) *end = (char *)(p == start ? s : p);
    return v;
}
long long strtoll(const char *s, char **end, int base) { int neg; unsigned long long v = parse_ull(s, end, base, &neg); return neg ? -(long long)v : (long long)v; }
unsigned long long strtoull(const char *s, char **end, int base) { int neg; unsigned long long v = parse_ull(s, end, base, &neg); return neg ? -v : v; }
long strtol(const char *s, char **end, int base) { return (long)strtoll(s, end, base); }
unsigned long strtoul(const char *s, char **end, int base) { return (unsigned long)strtoull(s, end, base); }
long atol(const char *s) { return strtol(s, NULL, 10); }

double strtod(const char *s, char **end)
{
    const char *p = s;
    while (isspace(*p)) p++;
    int neg = 0;
    if (*p == '-' || *p == '+') neg = *p++ == '-';
    if (!strncasecmp(p, "inf", 3)) { if (end) *end = (char *)p + (strncasecmp(p, "infinity", 8) ? 3 : 8); return neg ? -INFINITY : INFINITY; }
    if (!strncasecmp(p, "nan", 3)) { if (end) *end = (char *)p + 3; return NAN; }
    long double v = 0;
    int digits = 0, exp10 = 0;
    for (; isdigit(*p); p++, digits++) v = v * 10 + (*p - '0');
    if (*p == '.') for (p++; isdigit(*p); p++, digits++) { v = v * 10 + (*p - '0'); exp10--; }
    if (!digits) { if (end) *end = (char *)s; return 0; }
    if ((*p | 32) == 'e') {
        char *e2;
        long x = strtol(p + 1, &e2, 10);
        if (e2 != p + 1) { exp10 += (int)x; p = e2; }
    }
    if (end) *end = (char *)p;
    long double scale = 1, b = 10;
    unsigned n = (unsigned)(exp10 < 0 ? -exp10 : exp10);
    while (n) { if (n & 1) scale *= b; b *= b; n >>= 1; }
    v = exp10 < 0 ? v / scale : v * scale;
    return (double)(neg ? -v : v);
}
double atof(const char *s) { return strtod(s, NULL); }

int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }
long long llabs(long long x) { return x < 0 ? -x : x; }

/* ---- sorting (a shell sort: short, and quick enough for what programs sort) ---- */
static void swap_bytes(char *a, char *b, size_t n) { while (n--) { char t = *a; *a++ = *b; *b++ = t; } }
void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
    char *b = base;
    for (size_t gap = n / 2; gap; gap /= 2)
        for (size_t i = gap; i < n; i++)
            for (size_t j = i; j >= gap && cmp(b + (j - gap) * size, b + j * size) > 0; j -= gap)
                swap_bytes(b + (j - gap) * size, b + j * size, size);
}

/* ---- odds and ends ---- */
int errno;
char *getenv(const char *name) { (void)name; return NULL; }
static unsigned rand_state = 1;
void srand(unsigned seed) { rand_state = seed ? seed : 1; }
int rand(void) { rand_state = rand_state * 1103515245u + 12345u; return (int)((rand_state >> 1) & RAND_MAX); }

void abort(void)
{
    static const char msg[] = "\n[the program stopped itself (abort)]\n";
    write(2, msg, (int)sizeof msg - 1);
    exit(134);
}

void __assert_fail(const char *expr, const char *file, unsigned line, const char *func)
{
    fprintf(stderr, "\nAssertion failed: %s (%s:%u, %s)\n", expr, file, line, func);
    abort();
}

int atoi(const char *s)
{
    int sign = 1, v = 0;
    while (*s == ' ') s++;
    if (*s == '-') { sign = -1; s++; }
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return v * sign;
}

char *get_line(char *buf, int max)
{
    int n = read(0, buf, max - 1);
    if (n < 0) n = 0;
    buf[n] = 0;
    if (n && buf[n - 1] == '\n') buf[n - 1] = 0;
    return buf;
}

/* 64-bit division, which 32-bit x86 has no instruction for (normally from libgcc) */
static uint64_t udivmod64(uint64_t n, uint64_t d, uint64_t *rem)
{
    uint64_t q = 0, r = 0;
    if (d == 0) { if (rem) *rem = 0; return 0; }
    if ((d >> 32) == 0 && (n >> 32) == 0) {
        uint32_t nn = (uint32_t)n, dd = (uint32_t)d;
        if (rem) *rem = nn % dd;
        return nn / dd;
    }
    for (int i = 63; i >= 0; i--) {
        r = r << 1 | ((n >> i) & 1);
        if (r >= d) { r -= d; q |= (uint64_t)1 << i; }
    }
    if (rem) *rem = r;
    return q;
}
uint64_t __udivdi3(uint64_t n, uint64_t d) { return udivmod64(n, d, NULL); }
uint64_t __umoddi3(uint64_t n, uint64_t d) { uint64_t r; udivmod64(n, d, &r); return r; }
int64_t __divdi3(int64_t n, int64_t d)
{
    int neg = (n < 0) != (d < 0);
    uint64_t q = udivmod64(n < 0 ? (uint64_t)-n : (uint64_t)n, d < 0 ? (uint64_t)-d : (uint64_t)d, NULL);
    return neg ? -(int64_t)q : (int64_t)q;
}
int64_t __moddi3(int64_t n, int64_t d)
{
    uint64_t r;
    udivmod64(n < 0 ? (uint64_t)-n : (uint64_t)n, d < 0 ? (uint64_t)-d : (uint64_t)d, &r);
    return n < 0 ? -(int64_t)r : (int64_t)r;
}
int64_t __divmoddi4(int64_t n, int64_t d, int64_t *rem)
{
    int64_t q = __divdi3(n, d);
    if (rem) *rem = n - q * d;
    return q;
}
uint64_t __udivmoddi4(uint64_t n, uint64_t d, uint64_t *rem) { return udivmod64(n, d, rem); }
