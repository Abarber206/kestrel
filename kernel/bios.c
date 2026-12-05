/* Kestrel OS - calling the BIOS from protected mode (see realmode.asm) */
#include "kernel.h"

#define RM_BASE  0x8000u
#define RM_REGS  (RM_BASE + 16)
#define RM_INTNO (RM_BASE + 52)

extern const uint8_t realmode_blob[], realmode_blob_end[];

void bios_init(void)
{
    memcpy((void *)RM_BASE, realmode_blob, (size_t)(realmode_blob_end - realmode_blob));
}

void bios_int(uint8_t n, struct bios_regs *r)
{
    uint32_t f = irq_save();
    memcpy((void *)RM_REGS, r, sizeof *r);
    *(volatile uint8_t *)RM_INTNO = n;
    pic_bios_mode();
    ((void (*)(void))RM_BASE)();
    pic_kernel_mode();
    memcpy(r, (void *)RM_REGS, sizeof *r);
    irq_restore(f);
}
