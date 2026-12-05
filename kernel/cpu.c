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

/* ------------------------------------------------------------------ */
/* the floating-point unit                                             */
/*                                                                     */
/* The kernel never touches FPU registers (it's built with             */
/* -mgeneral-regs-only), so only programs use them. When the scheduler */
/* leaves a program it saves that program's FPU state, and restores it */
/* when the program runs again.                                        */
/* ------------------------------------------------------------------ */
static bool use_fxsr;
static uint8_t fpu_clean_raw[512 + 16];

static uint8_t *align16(uint8_t *p) { return (uint8_t *)(((uintptr_t)p + 15) & ~(uintptr_t)15); }

void fpu_init(void)
{
    uint32_t features = 0;
    char v[13], b[49];
    cpu_identify(v, b, &features);
    uint32_t cr0, cr4;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1u << 2 | 1u << 3);           /* EM off (use the real FPU), TS off */
    cr0 |= 1u << 1 | 1u << 5;              /* MP, NE: report FPU errors as exceptions */
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0));
    use_fxsr = (features & (1u << 24)) != 0;
    if (use_fxsr) {
        __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
        cr4 |= 1u << 9;                    /* OSFXSR */
        if (features & (1u << 25)) cr4 |= 1u << 10;   /* OSXMMEXCPT */
        __asm__ volatile ("mov %0, %%cr4" : : "r"(cr4));
    }
    __asm__ volatile ("fninit");
    fpu_save(fpu_clean_raw);
}

/* Write-combining for the screen. Real PCs mark video memory uncacheable, so each
 * pixel written is its own slow trip across the bus. The PAT lets a page say
 * "write-combining" instead: the CPU gathers writes into 64-byte bursts, typically
 * 10-30x faster. The framebuffer is mapped with PWT=1, PCD=0 (PAT entry 1, normally
 * write-through), so entry 1 becomes write-combining; nothing else uses it.
 * (Emulators don't care either way.) */
static bool wc_on;
void cpu_write_combining(void)
{
    uint32_t a, b, c, d;
    __asm__ volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0));
    if (a < 1) return;
    __asm__ volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1));
    if (!(d & (1u << 16))) return;                 /* no PAT on this CPU */
    uint32_t lo, hi;
    __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x277));
    lo = (lo & ~0xFF00u) | 0x0100u;                /* entry 1: write-combining */
    hi = (hi & ~0xFF00u) | 0x0100u;                /* entry 5 too, to match */
    uint32_t f = irq_save();
    __asm__ volatile ("wbinvd" ::: "memory");
    __asm__ volatile ("wrmsr" :: "a"(lo), "d"(hi), "c"(0x277));
    __asm__ volatile ("wbinvd" ::: "memory");
    uint32_t cr3;
    __asm__ volatile ("mov %%cr3, %0; mov %0, %%cr3" : "=r"(cr3) :: "memory");   /* forget old page types */
    irq_restore(f);
    wc_on = true;
}
bool cpu_has_write_combining(void) { return wc_on; }

void fpu_save(uint8_t *raw)
{
    uint8_t *p = align16(raw);
    if (use_fxsr) __asm__ volatile ("fxsave (%0)" : : "r"(p) : "memory");
    else __asm__ volatile ("fnsave (%0); frstor (%0)" : : "r"(p) : "memory");
}

void fpu_restore(uint8_t *raw)
{
    uint8_t *p = align16(raw);
    if (use_fxsr) __asm__ volatile ("fxrstor (%0)" : : "r"(p) : "memory");
    else __asm__ volatile ("frstor (%0)" : : "r"(p) : "memory");
}

void fpu_reset_state(uint8_t *raw)
{
    memcpy(align16(raw), align16(fpu_clean_raw), 512);
}
