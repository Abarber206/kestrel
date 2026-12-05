/* Kestrel C library: memory allocation.
 *
 * Boundary tags with binned free lists, in the style of Doug Lea's classic allocator.
 * Every chunk starts with two words: the size of the chunk before it (only valid when
 * that one is free) and its own size, whose low bits say whether this chunk and the one
 * before it are in use. Free chunks sit in bins by size, neighbours merge when freed,
 * and new memory comes from the "top" chunk at the end of the heap, which grows with sbrk.
 * malloc and free are O(1) for small sizes, which matters to a JavaScript engine that
 * makes and drops thousands of little objects a second. */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

void *sbrk(int incr);

struct chunk {
    size_t prev_size;           /* size of the previous chunk, if it is free */
    size_t size;                /* this chunk's size | flags */
    struct chunk *fd, *bk;      /* free list links (only in free chunks) */
};

#define PINUSE   1u             /* the previous chunk is in use */
#define CINUSE   2u             /* this chunk is in use */
#define FLAGS    3u
#define MINCHUNK 16u
#define HDR      8u             /* bytes before the user's pointer */
#define GROW     (256u << 10)   /* ask the kernel for at least this much at a time */

#define SIZE(c)        ((c)->size & ~(size_t)FLAGS)
#define AT(c, off)     ((struct chunk *)((char *)(c) + (off)))
#define MEM(c)         ((void *)((char *)(c) + HDR))
#define CHUNK(p)       ((struct chunk *)((char *)(p) - HDR))

/* 128 exact bins for sizes up to 1 KB (in steps of 8), then 4 bins per power of two */
#define NBINS 216
static struct chunk bins[NBINS];          /* list heads (only fd/bk used) */
static uint32_t binmap[(NBINS + 31) / 32];
static struct chunk *top;
static size_t top_size;
static char *heap_end;

static int bin_index(size_t s)
{
    if (s < 1024) return (int)(s >> 3);
    int l = 31 - __builtin_clz((unsigned)s);
    return 128 + (l - 10) * 4 + (int)((s >> (l - 2)) & 3);
}

static void bin_insert(struct chunk *c)
{
    int i = bin_index(SIZE(c));
    struct chunk *h = &bins[i];
    if (!h->fd) h->fd = h->bk = h;
    c->fd = h->fd;
    c->bk = h;
    h->fd->bk = c;
    h->fd = c;
    binmap[i >> 5] |= 1u << (i & 31);
}

static void bin_remove(struct chunk *c)
{
    c->fd->bk = c->bk;
    c->bk->fd = c->fd;
    int i = bin_index(SIZE(c));
    if (bins[i].fd == &bins[i]) binmap[i >> 5] &= ~(1u << (i & 31));
}

/* the smallest free chunk we know of that is at least `need` bytes, or NULL */
static struct chunk *bin_find(size_t need)
{
    int i = bin_index(need);
    if (i >= 128 && (binmap[i >> 5] & (1u << (i & 31)))) {
        /* big bins hold a range of sizes: look through this one */
        struct chunk *h = &bins[i], *best = NULL;
        for (struct chunk *c = h->fd; c != h; c = c->fd)
            if (SIZE(c) >= need && (!best || SIZE(c) < SIZE(best))) best = c;
        if (best) return best;
        i++;
    }
    /* every chunk in a higher bin is big enough: find the first non-empty one */
    for (int w = i >> 5; w < (NBINS + 31) / 32; w++) {
        uint32_t m = binmap[w];
        if (w == i >> 5) m &= ~0u << (i & 31);
        if (m) {
            int b = w * 32 + __builtin_ctz(m);
            return bins[b].fd;
        }
    }
    return NULL;
}

static size_t request_size(size_t n)
{
    if (n > 0x7fff0000u) return 0;
    size_t s = (n + 4 + 7) & ~(size_t)7;            /* user bytes run into the next chunk's prev_size */
    return s < MINCHUNK ? MINCHUNK : s;
}

static int grow_top(size_t need)
{
    size_t want = need + MINCHUNK - (top ? top_size : 0);
    want = (want + GROW - 1) & ~(size_t)(GROW - 1);
    if (!top) {
        char *base = sbrk(0);
        int pad = (int)((8 - ((uintptr_t)base & 7)) & 7);
        if (pad && sbrk(pad) == (void *)-1) return 0;
        heap_end = base + pad;
    }
    char *p = sbrk((int)want);
    if (p == (void *)-1) return 0;
    if (top && p == heap_end) {
        top_size += want;                           /* the heap just got longer */
    } else {
        /* first time (or someone else moved the break): start a fresh top chunk.
         * An old top, if any, stays marked in use forever: a small leak, never a crash. */
        if (top) top->size = top_size | CINUSE | (top->size & PINUSE);
        top = (struct chunk *)p;
        top_size = want;
    }
    heap_end = p + want;
    top->size = top_size | PINUSE;
    return 1;
}

void *malloc(size_t n)
{
    size_t need = request_size(n);
    if (!need) return NULL;
    struct chunk *c = bin_find(need);
    if (c) {
        bin_remove(c);
        size_t cs = SIZE(c);
        if (cs - need >= MINCHUNK) {
            struct chunk *r = AT(c, need);          /* split: the rest stays free */
            r->size = (cs - need) | PINUSE;
            AT(r, cs - need)->prev_size = cs - need;
            bin_insert(r);
            c->size = need | PINUSE | CINUSE;       /* a free chunk's predecessor is always in use */
        } else {
            c->size |= CINUSE;
            AT(c, cs)->size |= PINUSE;
        }
        return MEM(c);
    }
    if ((!top || top_size < need + MINCHUNK) && !grow_top(need)) return NULL;
    c = top;
    size_t pin = c->size & PINUSE;
    top = AT(c, need);
    top_size -= need;
    top->size = top_size | PINUSE;
    c->size = need | pin | CINUSE;
    return MEM(c);
}

void free(void *p)
{
    if (!p) return;
    struct chunk *c = CHUNK(p);
    size_t cs = SIZE(c);
    if (!(c->size & CINUSE)) return;                /* double free: ignore it rather than corrupt */
    struct chunk *next = AT(c, cs);
    if (!(c->size & PINUSE)) {                      /* merge with the free chunk before */
        size_t ps = c->prev_size;
        c = AT(c, -(long)ps);
        bin_remove(c);
        cs += ps;
    }
    if (next == top) {                              /* merge into the top chunk */
        top = c;
        top_size += cs;
        top->size = top_size | PINUSE;
        return;
    }
    if (!(next->size & CINUSE)) {                   /* merge with the free chunk after */
        size_t ns = SIZE(next);
        bin_remove(next);
        cs += ns;
    }
    c->size = cs | PINUSE;
    struct chunk *after = AT(c, cs);
    after->prev_size = cs;
    after->size &= ~(size_t)PINUSE;
    bin_insert(c);
}

size_t malloc_usable_size(void *p)
{
    return p ? SIZE(CHUNK(p)) - 4 : 0;
}

void *calloc(size_t n, size_t size)
{
    if (size && n > (size_t)-1 / size) return NULL;
    void *p = malloc(n * size);
    if (p) memset(p, 0, n * size);
    return p;
}

void *realloc(void *p, size_t n)
{
    if (!p) return malloc(n);
    if (!n) { free(p); return NULL; }
    size_t need = request_size(n);
    if (!need) return NULL;
    struct chunk *c = CHUNK(p);
    size_t cs = SIZE(c);
    if (cs >= need) {
        if (cs - need >= 64) {                      /* shrinking a lot: give the tail back */
            struct chunk *r = AT(c, need);
            r->size = (cs - need) | PINUSE | CINUSE;
            c->size = need | (c->size & PINUSE) | CINUSE;
            free(MEM(r));
        }
        return p;
    }
    struct chunk *next = AT(c, cs);
    if (next == top && top_size >= need - cs + MINCHUNK) {   /* grow into the top chunk */
        size_t extra = need - cs;
        top = AT(next, extra);
        top_size -= extra;
        top->size = top_size | PINUSE;
        c->size = need | (c->size & PINUSE) | CINUSE;
        return p;
    }
    if (next != top && !(next->size & CINUSE) && cs + SIZE(next) >= need) {   /* absorb the free neighbour */
        size_t total = cs + SIZE(next);
        bin_remove(next);
        if (total - need >= MINCHUNK) {
            struct chunk *r = AT(c, need);
            r->size = (total - need) | PINUSE;
            AT(r, total - need)->prev_size = total - need;
            bin_insert(r);
            c->size = need | (c->size & PINUSE) | CINUSE;
        } else {
            c->size = total | (c->size & PINUSE) | CINUSE;
            AT(c, total)->size |= PINUSE;
        }
        return p;
    }
    void *q = malloc(n);
    if (!q) return NULL;
    memcpy(q, p, cs - 4);
    free(p);
    return q;
}
