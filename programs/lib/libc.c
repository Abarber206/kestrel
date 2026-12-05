/* Kestrel programs - a tiny C library */
#include "kestrel.h"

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
void *memset(void *d, int c, size_t n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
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
    if (dp < sp || dp >= sp + n) return memcpy(d, s, n);
    while (n--) dp[n] = sp[n];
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
int atoi(const char *s)
{
    int sign = 1, v = 0;
    while (*s == ' ') s++;
    if (*s == '-') { sign = -1; s++; }
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return v * sign;
}

/* ---- formatted output ---- */
static uint32_t div64(uint64_t *n, uint32_t base)
{
    uint32_t hi = (uint32_t)(*n >> 32), lo = (uint32_t)*n, qhi = hi / base, r = hi % base, qlo;
    __asm__ ("divl %4" : "=a"(qlo), "=d"(r) : "a"(lo), "d"(r), "rm"(base));
    *n = ((uint64_t)qhi << 32) | qlo;
    return r;
}

static void put(char *buf, size_t size, size_t *pos, char c) { if (*pos + 1 < size) buf[*pos] = c; (*pos)++; }

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    size_t pos = 0;
    for (; *fmt; fmt++) {
        if (*fmt != '%') { put(buf, size, &pos, *fmt); continue; }
        fmt++;
        bool left = false, zero = false, neg = false;
        int width = 0, lng = 0;
        while (*fmt == '-' || *fmt == '0') { if (*fmt == '-') left = true; else zero = true; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        while (*fmt == 'l') { lng++; fmt++; }
        char tmp[24];
        const char *s = tmp;
        int len = 0;
        uint64_t u = 0;
        int base = 10;
        bool upper = false, num = true;
        switch (*fmt) {
        case 'c': tmp[0] = (char)va_arg(ap, int); len = 1; num = false; break;
        case 's': s = va_arg(ap, const char *); if (!s) s = "(null)"; len = (int)strlen(s); num = false; break;
        case 'd': case 'i': {
            int64_t v = lng >= 2 ? va_arg(ap, long long) : va_arg(ap, int);
            if (v < 0) { neg = true; u = (uint64_t)(-v); } else u = (uint64_t)v;
            break;
        }
        case 'u': u = lng >= 2 ? va_arg(ap, unsigned long long) : va_arg(ap, unsigned); break;
        case 'x': case 'X': u = lng >= 2 ? va_arg(ap, unsigned long long) : va_arg(ap, unsigned); base = 16; upper = *fmt == 'X'; break;
        case '%': tmp[0] = '%'; len = 1; num = false; break;
        case 0: goto done;
        default: tmp[0] = '%'; tmp[1] = *fmt; len = 2; num = false; break;
        }
        if (num) {
            const char *dg = upper ? "0123456789ABCDEF" : "0123456789abcdef";
            char r[24];
            int n = 0;
            do r[n++] = dg[div64(&u, (uint32_t)base)]; while (u && n < 23);
            for (int i = 0; i < n; i++) tmp[i] = r[n - 1 - i];
            len = n;
        }
        int total = len + (neg ? 1 : 0);
        if (!left && !zero) for (int i = total; i < width; i++) put(buf, size, &pos, ' ');
        if (neg) put(buf, size, &pos, '-');
        if (!left && zero) for (int i = total; i < width; i++) put(buf, size, &pos, '0');
        for (int i = 0; i < len; i++) put(buf, size, &pos, s[i]);
        if (left) for (int i = total; i < width; i++) put(buf, size, &pos, ' ');
    }
done:
    if (size) buf[pos < size ? pos : size - 1] = 0;
    return (int)pos;
}

int snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

int printf(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    write(1, buf, n < (int)sizeof buf ? n : (int)sizeof buf - 1);
    return n;
}

int puts(const char *s) { write(1, s, (int)strlen(s)); write(1, "\n", 1); return 0; }
int putchar(int c) { char ch = (char)c; write(1, &ch, 1); return c; }

char *get_line(char *buf, int max)
{
    int n = read(0, buf, max - 1);
    if (n < 0) n = 0;
    buf[n] = 0;
    if (n && buf[n - 1] == '\n') buf[n - 1] = 0;
    return buf;
}

/* ---- memory allocation: first fit over a list of blocks ---- */
struct block { size_t size; bool free; struct block *next; };
static struct block *heap;

void *malloc(size_t n)
{
    n = (n + 15) & ~(size_t)15;
    for (struct block *b = heap; b; b = b->next) {
        if (b->free && b->size >= n) {
            if (b->size >= n + sizeof(struct block) + 32) {
                struct block *s = (struct block *)((char *)(b + 1) + n);
                s->size = b->size - n - sizeof(struct block);
                s->free = true;
                s->next = b->next;
                b->next = s;
                b->size = n;
            }
            b->free = false;
            return b + 1;
        }
    }
    struct block *b = sbrk((int)(n + sizeof(struct block)));
    if (b == (void *)-1) return NULL;
    b->size = n;
    b->free = false;
    b->next = heap;
    heap = b;
    return b + 1;
}

void *calloc(size_t n, size_t size)
{
    void *p = malloc(n * size);
    if (p) memset(p, 0, n * size);
    return p;
}

void free(void *p)
{
    if (p) ((struct block *)p - 1)->free = true;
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
