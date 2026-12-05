/* Kestrel OS - paging
 *
 * Address space layout (32-bit):
 *   0x00000000           unmapped (catches NULL pointers)
 *   0x00001000 - RAM top identity-mapped kernel memory (max 768 MiB)
 *   0x30000000 - 1 GiB   kernel heap, mapped on demand
 *   framebuffer          identity-mapped wherever the card put it
 */
#include "kernel.h"

static uint32_t page_dir[1024] __attribute__((aligned(4096)));
static bool paging_on;
static uint32_t ident_limit;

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
            vmm_map(start + i * PAGE_SIZE, start + i * PAGE_SIZE, PG_WRITE | PG_WRITETHROUGH);
    }

    __asm__ volatile ("mov %0, %%cr3" : : "r"(page_dir) : "memory");
    uint32_t cr0;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    cr0 |= 0x80010000u;            /* PG + WP */
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0) : "memory");
    paging_on = true;
    klog("vmm: paging on, identity map up to %x\n", ident_limit);
}

uint32_t vmm_identity_limit(void) { return ident_limit; }
