/* Kestrel OS - paging
 *
 * Address space layout (32-bit):
 *   0x00000000           unmapped (catches NULL pointers)
 *   0x00001000 - RAM top identity-mapped kernel memory (max 768 MiB)
 *   0x30000000 - 1 GiB   kernel heap, mapped on demand
 *   0x40000000 - 3 GiB   user programs (one address space each)
 *   0xD0000000 -         the framebuffer, wherever the card put it
 *   0xE0000000 - +16 MiB device registers (PCI memory BARs)
 *
 * Kernel page tables are created up front and shared by every address
 * space, so a program's page directory is a copy of the kernel's with
 * its own user half.
 */
#include "kernel.h"

static uint32_t page_dir[1024] __attribute__((aligned(4096)));
static bool paging_on;
static uint32_t ident_limit, fb_virt;

#define USER_PDE_FIRST (USER_BASE >> 22)
#define USER_PDE_END   (USER_TOP >> 22)

static uint32_t *table_for(uint32_t virt)
{
    uint32_t i = virt >> 22;
    if (!(page_dir[i] & PG_PRESENT)) {
        uint32_t t = pmm_alloc();
        if (!t)
            panic("Out of memory while creating page tables");
        memset((void *)t, 0, PAGE_SIZE);
        page_dir[i] = t | PG_PRESENT | PG_WRITE;
    }
    return (uint32_t *)(page_dir[i] & ~0xFFFu);
}

void vmm_map(uint32_t virt, uint32_t phys, uint32_t flags)
{
    uint32_t *t = table_for(virt);
    t[(virt >> 12) & 0x3FF] = (phys & ~0xFFFu) | (flags & 0xFFF) | PG_PRESENT;
    if (paging_on)
        __asm__ volatile ("invlpg (%0)" : : "r"(virt) : "memory");
}

void vmm_init(uint32_t fb_addr, uint32_t fb_size)
{
    ident_limit = pmm_mem_top();
    if (ident_limit < (16u << 20)) ident_limit = 16u << 20;
    if (ident_limit > HEAP_START) ident_limit = HEAP_START;

    for (uint32_t a = PAGE_SIZE; a < ident_limit; a += PAGE_SIZE)
        vmm_map(a, a, PG_WRITE);

    if (fb_addr && fb_size) {
        uint32_t start = fb_addr & ~0xFFFu;
        uint32_t pages = (fb_size + (fb_addr - start) + PAGE_SIZE - 1) / PAGE_SIZE;
        for (uint32_t i = 0; i < pages; i++)
            vmm_map(FB_VIRT + i * PAGE_SIZE, start + i * PAGE_SIZE, PG_WRITE | PG_WRITETHROUGH);
        fb_virt = FB_VIRT + (fb_addr - start);
    }

    /* every kernel heap page table exists from the start, so all address
     * spaces share them */
    for (uint32_t a = HEAP_START; a < HEAP_LIMIT; a += 4u << 20)
        (void)table_for(a);
    for (uint32_t a = MMIO_VIRT; a < MMIO_VIRT + MMIO_SIZE; a += 4u << 20)
        (void)table_for(a);

    __asm__ volatile ("mov %0, %%cr3" : : "r"(page_dir) : "memory");
    uint32_t cr0;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    cr0 |= 0x80010000u;            /* PG + WP */
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0) : "memory");
    paging_on = true;
    klog("vmm: paging on, identity map up to %x\n", ident_limit);
}

uint32_t vmm_identity_limit(void) { return ident_limit; }

/* map a device's registers, uncached; returns the virtual address */
void *vmm_map_mmio(uint32_t phys, uint32_t size)
{
    static uint32_t next = MMIO_VIRT;
    uint32_t start = phys & ~0xFFFu;
    uint32_t pages = (size + (phys - start) + PAGE_SIZE - 1) / PAGE_SIZE;
    if (next + pages * PAGE_SIZE > MMIO_VIRT + MMIO_SIZE)
        return NULL;
    uint32_t virt = next;
    for (uint32_t i = 0; i < pages; i++)
        vmm_map(virt + i * PAGE_SIZE, start + i * PAGE_SIZE, PG_WRITE | PG_NOCACHE | PG_WRITETHROUGH);
    next += pages * PAGE_SIZE;
    return (void *)(virt + (phys - start));
}
uint32_t vmm_fb_virt(void) { return fb_virt; }
uint32_t vmm_kernel_space(void) { return (uint32_t)page_dir; }

void vmm_switch(uint32_t pd)
{
    __asm__ volatile ("mov %0, %%cr3" : : "r"(pd) : "memory");
}

uint32_t vmm_new_space(void)
{
    uint32_t pd = pmm_alloc();
    if (!pd)
        return 0;
    memcpy((void *)pd, page_dir, PAGE_SIZE);
    for (uint32_t i = USER_PDE_FIRST; i < USER_PDE_END; i++)
        ((uint32_t *)pd)[i] = 0;
    return pd;
}

bool vmm_map_user(uint32_t pd, uint32_t virt, uint32_t phys)
{
    uint32_t *dir = (uint32_t *)pd;
    uint32_t i = virt >> 22;
    if (!(dir[i] & PG_PRESENT)) {
        uint32_t t = pmm_alloc();
        if (!t)
            return false;
        memset((void *)t, 0, PAGE_SIZE);
        dir[i] = t | PG_PRESENT | PG_WRITE | PG_USER;
    }
    uint32_t *table = (uint32_t *)(dir[i] & ~0xFFFu);
    table[(virt >> 12) & 0x3FF] = (phys & ~0xFFFu) | PG_PRESENT | PG_WRITE | PG_USER;
    uint32_t cr3;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
    if (cr3 == pd)
        __asm__ volatile ("invlpg (%0)" : : "r"(virt) : "memory");
    return true;
}

uint32_t vmm_lookup(uint32_t pd, uint32_t virt)
{
    uint32_t *dir = (uint32_t *)pd;
    uint32_t e = dir[virt >> 22];
    if (!(e & PG_PRESENT))
        return 0;
    uint32_t pte = ((uint32_t *)(e & ~0xFFFu))[(virt >> 12) & 0x3FF];
    if (!(pte & PG_PRESENT))
        return 0;
    return (pte & ~0xFFFu) | (virt & 0xFFF);
}

void vmm_free_space(uint32_t pd)
{
    uint32_t *dir = (uint32_t *)pd;
    for (uint32_t i = USER_PDE_FIRST; i < USER_PDE_END; i++) {
        if (!(dir[i] & PG_PRESENT))
            continue;
        uint32_t *table = (uint32_t *)(dir[i] & ~0xFFFu);
        for (int k = 0; k < 1024; k++)
            if (table[k] & PG_PRESENT)
                pmm_free(table[k] & ~0xFFFu);
        pmm_free((uint32_t)table);
    }
    pmm_free(pd);
}
