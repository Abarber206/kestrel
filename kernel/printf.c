/* Kestrel OS - formatted output (%d %i %u %x %X %p %s %c %%, widths, l/ll) */
#include "kernel.h"

/* 64-bit divide by a small number without libgcc */
static uint32_t div64_small(uint64_t *n, uint32_t base)
{
    uint32_t hi = (uint32_t)(*n >> 32), lo = (uint32_t)*n;
    uint32_t qhi = hi / base, r = hi % base, qlo;
    __asm__ ("divl %4" : "=a"(qlo), "=d"(r) : "a"(lo), "d"(r), "rm"(base));
    *n = ((uint64_t)qhi << 32) | qlo;
    return r;
}

static int fmt_num(char *out, uint64_t v, uint32_t base, bool upper)
{
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char tmp[24];
    int n = 0;
    do {
        tmp[n++] = digits[div64_small(&v, base)];
    } while (v && n < 23);
    for (int i = 0; i < n; i++)
        out[i] = tmp[n - 1 - i];
    return n;
}

static void put(char *buf, size_t size, size_t *pos, char c)
{
    if (*pos + 1 < size)
        buf[*pos] = c;
    (*pos)++;
}

int kvsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    size_t pos = 0;

    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            put(buf, size, &pos, *fmt);
            continue;
        }
        fmt++;
        bool left = false, zero = false, neg = false;
        int width = 0, lng = 0;
        while (*fmt == '-' || *fmt == '0') {
            if (*fmt == '-') left = true; else zero = true;
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9')
            width = width * 10 + (*fmt++ - '0');
        while (*fmt == 'l') { lng++; fmt++; }

        char tmp[24];
        const char *s = tmp;
        int len = 0;

        switch (*fmt) {
        case 'c':
            tmp[0] = (char)va_arg(ap, int);
            len = 1;
            break;
        case 's':
            s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            len = (int)strlen(s);
            break;
        case 'd': case 'i': {
            int64_t v = lng >= 2 ? va_arg(ap, long long) : va_arg(ap, int);
            uint64_t u = (uint64_t)v;
            if (v < 0) { neg = true; u = (uint64_t)(-v); }
            len = fmt_num(tmp, u, 10, false);
            break;
        }
        case 'u': {
            uint64_t u = lng >= 2 ? va_arg(ap, unsigned long long) : va_arg(ap, unsigned int);
            len = fmt_num(tmp, u, 10, false);
            break;
        }
        case 'x': case 'X': {
            uint64_t u = lng >= 2 ? va_arg(ap, unsigned long long) : va_arg(ap, unsigned int);
            len = fmt_num(tmp, u, 16, *fmt == 'X');
            break;
        }
        case 'p':
            len = fmt_num(tmp, (uint32_t)(uintptr_t)va_arg(ap, void *), 16, false);
            if (width < 8) width = 8;
            zero = true;
            break;
        case '%':
            tmp[0] = '%';
            len = 1;
            break;
        case 0:
            goto done;
        default:
            tmp[0] = '%';
            tmp[1] = *fmt;
            len = 2;
            break;
        }

        int total = len + (neg ? 1 : 0);
        if (!left && !zero)
            for (int i = total; i < width; i++) put(buf, size, &pos, ' ');
        if (neg)
            put(buf, size, &pos, '-');
        if (!left && zero)
            for (int i = total; i < width; i++) put(buf, size, &pos, '0');
        for (int i = 0; i < len; i++)
            put(buf, size, &pos, s[i]);
        if (left)
            for (int i = total; i < width; i++) put(buf, size, &pos, ' ');
    }
done:
    if (size)
        buf[pos < size ? pos : size - 1] = 0;
    return (int)pos;
}

int ksnprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = kvsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

void kprintf(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    kvsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    serial_write(buf);
    if (g_term_out)
        term_write(g_term_out, buf);
}

void klog(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    kvsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    serial_write(buf);
}
