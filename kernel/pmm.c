/* Kestrel OS - physical memory manager (one bit per 4 KiB page) */
#include "kernel.h"

#define PMM_LIMIT HEAP_START                 /* manage RAM below 768 MiB */
#define FRAMES    (PMM_LIMIT / PAGE_SIZE)

static uint32_t bitmap[FRAMES / 32];          /* 1 = used */
static uint32_t free_pages, usable_pages, mem_top, ram_kb, hint;

static inline void set_used(uint32_t f) { bitmap[f >> 5] |= 1u << (f & 31); }
static inline void set_free(uint32_t f) { bitmap[f >> 5] &= ~(1u << (f & 31)); }
static inline bool is_used(uint32_t f)  { return bitmap[f >> 5] & (1u << (f & 31)); }

static void range_pages(uint64_t base, uint64_t len, uint32_t *first, uint32_t *last, bool round_in)
{
    uint64_t start = base, end = base + len;
    if (end > PMM_LIMIT) end = PMM_LIMIT;
    if (start > PMM_LIMIT) start = PMM_LIMIT;
    if (round_in) {
        *first = (uint32_t)((start + PAGE_SIZE - 1) >> 12);
        *last  = (uint32_t)(end >> 12);
    } else {
        *first = (uint32_t)(start >> 12);
        *last  = (uint32_t)((end + PAGE_SIZE - 1) >> 12);
    }
}

void pmm_init(const struct e820_entry *map, uint32_t count)
{
    memset(bitmap, 0xFF, sizeof bitmap);
    uint64_t ram = 0;

    /* free every usable region above 1 MiB */
    for (uint32_t i = 0; i < count; i++) {
        if (map[i].type != 1)
            continue;
        ram += map[i].length;
        uint32_t a, b;
        range_pages(map[i].base, map[i].length, &a, &b, true);
        if (a < 0x100) a = 0x100;
        for (uint32_t f = a; f < b; f++) {
            if (is_used(f)) { set_free(f); free_pages++; }
        }
        if (b > a && (b << 12) > mem_top)
            mem_top = b << 12;
    }

    /* fallback if the BIOS gave us nothing: assume 16 MiB */
    if (free_pages == 0) {
        klog("pmm: no E820 map, assuming 16 MiB\n");
        for (uint32_t f = 0x100; f < 0x1000; f++) { set_free(f); free_pages++; }
        mem_top = 16u << 20;
        ram = 16u << 20;
    }

    /* reserved regions win over overlapping usable ones */
    for (uint32_t i = 0; i < count; i++) {
        if (map[i].type == 1)
            continue;
        uint32_t a, b;
        range_pages(map[i].base, map[i].length, &a, &b, false);
        for (uint32_t f = a; f < b; f++) {
            if (!is_used(f)) { set_used(f); free_pages--; }
        }
    }

    /* the kernel image itself */
    uint32_t ks = (uint32_t)__kernel_start >> 12;
    uint32_t ke = ((uint32_t)__kernel_end + PAGE_SIZE - 1) >> 12;
    for (uint32_t f = ks; f < ke; f++) {
        if (!is_used(f)) { set_used(f); free_pages--; }
    }

    usable_pages = free_pages;
    ram_kb = (uint32_t)(ram >> 10);
    hint = 0x100;
    klog("pmm: %u KiB RAM, %u free pages, top %x\n", ram_kb, free_pages, mem_top);
}

uint32_t pmm_alloc(void)
{
    uint32_t f = irq_save();
    for (uint32_t i = hint >> 5; i < FRAMES / 32; i++) {
        if (bitmap[i] != 0xFFFFFFFFu) {
            uint32_t frame = i * 32 + (uint32_t)__builtin_ctz(~bitmap[i]);
            set_used(frame);
            free_pages--;
            hint = frame;
            irq_restore(f);
            return frame << 12;
        }
    }
    irq_restore(f);
    return 0;
}

void pmm_free(uint32_t addr)
{
    uint32_t frame = addr >> 12;
    if (frame >= FRAMES || !is_used(frame))
        return;
    uint32_t f = irq_save();
    set_free(frame);
    free_pages++;
    if (frame < hint)
        hint = frame;
    irq_restore(f);
}

uint32_t pmm_free_pages(void)   { return free_pages; }
uint32_t pmm_usable_pages(void) { return usable_pages; }
uint32_t pmm_ram_kb(void)       { return ram_kb; }
uint32_t pmm_mem_top(void)      { return mem_top; }
