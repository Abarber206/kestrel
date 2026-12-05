/* Kestrel OS - minimal string/memory routines (no libc in the kernel) */
#include "kernel.h"

void *memset(void *d, int c, size_t n)
{
    void *ret = d;
    __asm__ volatile ("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory");
    return ret;
}

void memset32(uint32_t *d, uint32_t v, size_t count)
{
    __asm__ volatile ("rep stosl" : "+D"(d), "+c"(count) : "a"(v) : "memory");
}

void *memcpy(void *d, const void *s, size_t n)
{
    void *ret = d;
    size_t dw = n >> 2, rem = n & 3;
    __asm__ volatile ("rep movsl" : "+D"(d), "+S"(s), "+c"(dw) :: "memory");
    __asm__ volatile ("rep movsb" : "+D"(d), "+S"(s), "+c"(rem) :: "memory");
    return ret;
}

void *memmove(void *d, const void *s, size_t n)
{
    if (n == 0 || d == s)
        return d;
    if ((uintptr_t)d < (uintptr_t)s || (uintptr_t)d >= (uintptr_t)s + n)
        return memcpy(d, s, n);
    /* overlapping, destination above source: copy backwards */
    unsigned char *dp = (unsigned char *)d + n - 1;
    const unsigned char *sp = (const unsigned char *)s + n - 1;
    __asm__ volatile ("std; rep movsb; cld" : "+D"(dp), "+S"(sp), "+c"(n) :: "memory");
    return d;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *x = a, *y = b;
    for (size_t i = 0; i < n; i++)
        if (x[i] != y[i])
            return x[i] - y[i];
    return 0;
}

size_t strlen(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i] || !a[i])
            return (unsigned char)a[i] - (unsigned char)b[i];
    }
    return 0;
}

char *strcpy(char *d, const char *s)
{
    char *r = d;
    while ((*d++ = *s++))
        ;
    return r;
}

char *strncpy(char *d, const char *s, size_t n)
{
    size_t i = 0;
    for (; i < n && s[i]; i++)
        d[i] = s[i];
    for (; i < n; i++)
        d[i] = 0;
    return d;
}

char *strchr(const char *s, int c)
{
    for (; *s; s++)
        if (*s == (char)c)
            return (char *)s;
    return c == 0 ? (char *)s : NULL;
}

int atoi(const char *s)
{
    int sign = 1, v = 0;
    while (*s == ' ')
        s++;
    if (*s == '-') { sign = -1; s++; }
    while (*s >= '0' && *s <= '9')
        v = v * 10 + (*s++ - '0');
    return v * sign;
}

char *strrchr(const char *s, int c)
{
    const char *last = NULL;
    for (; *s; s++) if (*s == (char)c) last = s;
    return c ? (char *)last : (char *)s;
}

char *strstr(const char *h, const char *n)
{
    size_t nl = strlen(n);
    if (!nl) return (char *)h;
    for (; *h; h++)
        if (*h == *n && !strncmp(h, n, nl)) return (char *)h;
    return NULL;
}

char *strcat(char *d, const char *s)
{
    strcpy(d + strlen(d), s);
    return d;
}
