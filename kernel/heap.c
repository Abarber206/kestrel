/* Kestrel OS - kernel heap (first-fit free list, grows on demand) */
#include "kernel.h"

typedef struct hblock {
    uint32_t size;                 /* payload bytes */
    uint32_t tag;
    struct hblock *next, *prev;
} hblock;                          /* 16 bytes, keeps payloads 16-aligned */

#define TAG_USED 0x55534544u
#define TAG_FREE 0x46524545u
#define GROW_MIN (64u * 1024u)

static hblock *first, *last;
static uint32_t heap_top = HEAP_START;

static void merge_next(hblock *b)
{
    hblock *n = b->next;
    if (n && n->tag == TAG_FREE && (char *)(b + 1) + b->size == (char *)n) {
        b->size += sizeof(hblock) + n->size;
        b->next = n->next;
        if (n->next) n->next->prev = b; else last = b;
        n->tag = 0;
    }
}

static bool grow(uint32_t bytes)
{
    bytes = (bytes + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    if (heap_top + bytes > HEAP_LIMIT || heap_top + bytes < heap_top)
        return false;
    for (uint32_t a = heap_top; a < heap_top + bytes; a += PAGE_SIZE) {
        uint32_t p = pmm_alloc();
        if (!p)
            return false;
        vmm_map(a, p, PG_WRITE);
    }
    hblock *b = (hblock *)heap_top;
    b->size = bytes - sizeof(hblock);
    b->tag = TAG_FREE;
    b->next = NULL;
    b->prev = last;
    if (last) last->next = b; else first = b;
    last = b;
    heap_top += bytes;
    if (b->prev && b->prev->tag == TAG_FREE)
        merge_next(b->prev);
    return true;
}

void heap_init(void)
{
    if (!grow(GROW_MIN))
        panic("Could not create the kernel heap");
}

void *kmalloc(size_t n)
{
    if (n == 0)
        return NULL;
    n = (n + 15) & ~15u;
    uint32_t f = irq_save();
    for (;;) {
        for (hblock *b = first; b; b = b->next) {
            if (b->tag != TAG_FREE || b->size < n)
                continue;
            if (b->size >= n + sizeof(hblock) + 16) {
                hblock *s = (hblock *)((char *)(b + 1) + n);
                s->size = b->size - n - sizeof(hblock);
                s->tag = TAG_FREE;
                s->next = b->next;
                s->prev = b;
                if (b->next) b->next->prev = s; else last = s;
                b->next = s;
                b->size = n;
            }
            b->tag = TAG_USED;
            irq_restore(f);
            return b + 1;
        }
        uint32_t need = n + sizeof(hblock);
        if (need < GROW_MIN) need = GROW_MIN;
        if (!grow(need)) {
            irq_restore(f);
            return NULL;
        }
    }
}

void *kzalloc(size_t n)
{
    void *p = kmalloc(n);
    if (p)
        memset(p, 0, n);
    return p;
}

void kfree(void *p)
{
    if (!p)
        return;
    hblock *b = (hblock *)p - 1;
    if (b->tag != TAG_USED) {
        klog("heap: bad free of %p\n", p);
        return;
    }
    uint32_t f = irq_save();
    b->tag = TAG_FREE;
    merge_next(b);
    if (b->prev && b->prev->tag == TAG_FREE)
        merge_next(b->prev);
    irq_restore(f);
}

void heap_stats(uint32_t *mapped, uint32_t *used, uint32_t *free_bytes)
{
    uint32_t u = 0, fr = 0;
    uint32_t f = irq_save();
    for (hblock *b = first; b; b = b->next) {
        if (b->tag == TAG_USED) u += b->size; else fr += b->size;
    }
    irq_restore(f);
    *mapped = heap_top - HEAP_START;
    *used = u;
    *free_bytes = fr;
}
