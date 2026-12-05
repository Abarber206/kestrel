/* Kestrel OS - CPU identification */
#include "kernel.h"

static void cpuid(uint32_t leaf, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d)
{
    __asm__ volatile ("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0));
}

static bool has_cpuid(void)
{
    uint32_t before, after;
    __asm__ volatile (
        "pushfl\n"
        "popl %0\n"
        "movl %0, %1\n"
        "xorl $0x200000, %1\n"
        "pushl %1\n"
        "popfl\n"
        "pushfl\n"
        "popl %1\n"
        "pushl %0\n"
        "popfl\n"
        : "=&r"(before), "=&r"(after) :: "cc");
    return ((before ^ after) & 0x200000) != 0;
}

void cpu_identify(char vendor[13], char brand[49], uint32_t *features)
{
    strcpy(vendor, "unknown");
    brand[0] = 0;
    *features = 0;
    if (!has_cpuid())
        return;

    uint32_t a, b, c, d;
    cpuid(0, &a, &b, &c, &d);
    memcpy(vendor, &b, 4);
    memcpy(vendor + 4, &d, 4);
    memcpy(vendor + 8, &c, 4);
    vendor[12] = 0;
    if (a >= 1) {
        cpuid(1, &a, &b, &c, &d);
        *features = d;
    }
    cpuid(0x80000000u, &a, &b, &c, &d);
    if (a >= 0x80000004u) {
        uint32_t *p = (uint32_t *)brand;
        for (uint32_t leaf = 0x80000002u; leaf <= 0x80000004u; leaf++) {
            cpuid(leaf, &a, &b, &c, &d);
            *p++ = a; *p++ = b; *p++ = c; *p++ = d;
        }
        brand[48] = 0;
        char *s = brand;
        while (*s == ' ') s++;
        if (s != brand) memmove(brand, s, strlen(s) + 1);
    }
}
