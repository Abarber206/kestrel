/* primes - busy work that shows multitasking: run two at once with
 * "primes &" and keep using the desktop while they count */
#include "kestrel.h"

static bool is_prime(unsigned n)
{
    if (n < 2) return false;
    if (n % 2 == 0) return n == 2;
    for (unsigned d = 3; d * d <= n; d += 2)
        if (n % d == 0) return false;
    return true;
}

int main(int argc, char **argv)
{
    unsigned limit = argc > 1 ? (unsigned)atoi(argv[1]) : 3000000;
    if (limit < 10) limit = 10;
    unsigned start = uptime_ms(), count = 0, step = limit / 10, next = step;
    printf("[primes %d] counting primes up to %u...\n", getpid(), limit);
    for (unsigned n = 0; n <= limit; n++) {
        if (is_prime(n)) count++;
        if (n == next) {
            printf("[primes %d] %u%%  (%u found so far)\n", getpid(), n / step * 10, count);
            next += step;
        }
    }
    unsigned ms = uptime_ms() - start;
    printf("[primes %d] done: %u primes up to %u in %u.%02u seconds\n", getpid(), count, limit, ms / 1000, ms % 1000 / 10);
    return 0;
}
