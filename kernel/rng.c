/* Kestrel OS - random numbers for cryptography
 *
 * TLS needs unpredictable numbers for its keys. Sources of unpredictability
 * are stirred into a pool: the CPU's cycle counter at every timer tick, key
 * presses, mouse movements and network packets (their exact timing jitters),
 * the clock, and the CPU's own RDRAND generator when it has one. Output is
 * SHA-256 of the pool, a counter and fresh timing, so it never repeats.
 */
#include "kernel.h"
#include "crypto.h"

static uint32_t pool[64];
static uint32_t pos, counter;
static bool have_rdrand, checked;

static inline uint64_t rdtsc(void)
{
    uint32_t lo, hi;
    __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
    return (uint64_t)hi << 32 | lo;
}

void rng_stir(uint32_t x)
{
    uint32_t t = (uint32_t)rdtsc();
    uint32_t i = pos++ & 63;
    pool[i] = (pool[i] << 7 | pool[i] >> 25) ^ x ^ t;
}

static bool rdrand(uint32_t *v)
{
    uint8_t ok;
    for (int i = 0; i < 10; i++) {
        __asm__ volatile ("rdrand %0; setc %1" : "=r"(*v), "=qm"(ok));
        if (ok) return true;
    }
    return false;
}

void rng_bytes(void *out, size_t len)
{
    if (!checked) {
        uint32_t a, b, c, d;
        __asm__ volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
        have_rdrand = (c >> 30) & 1;
        checked = true;
        struct rtc_time tm;
        rtc_read(&tm);
        rng_stir((uint32_t)(tm.year * 372 + tm.month * 31 + tm.day) * 86400u + (uint32_t)(tm.hour * 3600 + tm.minute * 60 + tm.second));
    }
    uint8_t *o = out;
    while (len) {
        sha256_ctx c;
        sha256_init(&c);
        uint32_t f = irq_save();
        sha256_update(&c, pool, sizeof pool);
        irq_restore(f);
        uint64_t t = rdtsc();
        uint32_t ctr = ++counter, ticks = timer_ticks(), r = 0;
        sha256_update(&c, &t, sizeof t);
        sha256_update(&c, &ctr, sizeof ctr);
        sha256_update(&c, &ticks, sizeof ticks);
        if (have_rdrand && rdrand(&r)) sha256_update(&c, &r, sizeof r);
        uint8_t h[32];
        sha256_final(&c, h);
        rng_stir(((uint32_t)h[0] << 24) | ((uint32_t)h[1] << 16) | ((uint32_t)h[2] << 8) | h[3]);   /* feed back */
        size_t n = len < 16 ? len : 16;              /* hand out only half of each hash */
        memcpy(o, h + 16, n);
        o += n;
        len -= n;
    }
}

void *crypto_alloc(size_t n) { return kmalloc(n); }
void crypto_free(void *p) { kfree(p); }
