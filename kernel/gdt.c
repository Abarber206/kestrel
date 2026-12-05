/* Kestrel OS - Global Descriptor Table + Task State Segment */
#include "kernel.h"

struct gdt_entry {
    uint16_t limit_lo, base_lo;
    uint8_t base_mid, access, gran, base_hi;
} __attribute__((packed));

struct gdt_ptr {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

struct tss_entry {
    uint32_t prev, esp0, ss0, esp1, ss1, esp2, ss2, cr3, eip, eflags;
    uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi;
    uint32_t es, cs, ss, ds, fs, gs, ldt;
    uint16_t trap, iomap_base;
} __attribute__((packed));

static struct gdt_entry gdt[8];
static struct tss_entry tss;

static void set_gate(int i, uint32_t base, uint32_t limit, uint8_t access, uint8_t gran)
{
    gdt[i].limit_lo = limit & 0xFFFF;
    gdt[i].base_lo  = base & 0xFFFF;
    gdt[i].base_mid = (base >> 16) & 0xFF;
    gdt[i].access   = access;
    gdt[i].gran     = ((limit >> 16) & 0x0F) | (gran & 0xF0);
    gdt[i].base_hi  = (base >> 24) & 0xFF;
}

void gdt_init(void)
{
    set_gate(0, 0, 0, 0, 0);
    set_gate(1, 0, 0xFFFFF, 0x9A, 0xC0);   /* 0x08 kernel code */
    set_gate(2, 0, 0xFFFFF, 0x92, 0xC0);   /* 0x10 kernel data */
    set_gate(3, 0, 0xFFFFF, 0xFA, 0xC0);   /* 0x18 user code   */
    set_gate(4, 0, 0xFFFFF, 0xF2, 0xC0);   /* 0x20 user data   */

    memset(&tss, 0, sizeof tss);
    tss.ss0 = 0x10;
    tss.iomap_base = sizeof tss;
    set_gate(5, (uint32_t)&tss, sizeof(tss) - 1, 0x89, 0x00);   /* 0x28 TSS */
    set_gate(6, 0, 0xFFFF, 0x9A, 0x00);    /* 0x30 16-bit code, for BIOS calls */
    set_gate(7, 0, 0xFFFF, 0x92, 0x00);    /* 0x38 16-bit data, for BIOS calls */

    struct gdt_ptr p = { sizeof(gdt) - 1, (uint32_t)gdt };
    __asm__ volatile (
        "lgdt %0\n"
        "ljmp $0x08, $1f\n"
        "1:\n"
        "movw $0x10, %%ax\n"
        "movw %%ax, %%ds\n"
        "movw %%ax, %%es\n"
        "movw %%ax, %%fs\n"
        "movw %%ax, %%gs\n"
        "movw %%ax, %%ss\n"
        "movw $0x28, %%ax\n"
        "ltr %%ax\n"
        : : "m"(p) : "eax", "memory");
}

void tss_set_kernel_stack(uint32_t esp0)
{
    tss.esp0 = esp0;
}
