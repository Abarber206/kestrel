/* Drive Kestrel's TLS client against a real server from a normal computer.
 * usage: tls_test HOST PORT SNI-NAME ROOTS.pem [PATH] */
#include <arpa/inet.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "crypto.h"
#include "tls.h"

void rng_bytes(void *out, size_t len)
{
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(out, 1, len, f) != len) abort();
    fclose(f);
}
void *crypto_alloc(size_t n) { return malloc(n); }
void crypto_free(void *p) { free(p); }

static int tx(void *io, const void *d, int n) { return (int)send(*(int *)io, d, (size_t)n, 0); }
static int rx(void *io, void *b, int max)
{
    struct pollfd p = { *(int *)io, POLLIN, 0 };
    if (poll(&p, 1, 50) <= 0) return 0;
    int n = (int)recv(*(int *)io, b, (size_t)max, 0);
    return n == 0 ? -1 : n;
}

int main(int argc, char **argv)
{
    if (argc < 5) return 2;
    FILE *f = fopen(argv[4], "rb");
    static char pem[500000];
    size_t pl = fread(pem, 1, sizeof pem, f);
    fclose(f);
    certstore_add_pem(pem, pl);
    struct addrinfo *ai;
    if (getaddrinfo(argv[1], argv[2], NULL, &ai)) return 3;
    int s = socket(ai->ai_family, SOCK_STREAM, 0);
    if (connect(s, ai->ai_addr, ai->ai_addrlen)) { perror("connect"); return 4; }
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    struct tls *t = tls_new(argv[3], tx, rx, &s, (int64_t)time(NULL));
    int st;
    for (int i = 0; i < 200 && (st = tls_step(t)) == TLS_HANDSHAKING; i++) ;
    clock_gettime(CLOCK_MONOTONIC, &t1);
    if (st != TLS_OPEN) { printf("FAILED: %s\n", tls_error(t)); return 1; }
    printf("connected: %s (%.0f ms)\n", tls_info(t), (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6);
    char req[256];
    snprintf(req, sizeof req, "GET %s HTTP/1.0\r\nHost: %s\r\n\r\n", argc > 5 ? argv[5] : "/", argv[3]);
    tls_write(t, req, (int)strlen(req));
    char buf[4096];
    size_t total = 0;
    int idle = 0;
    char first[200] = "";
    while (idle < 100) {
        int n = tls_read(t, buf, sizeof buf - 1);
        if (n < 0) break;
        if (n == 0) { idle++; continue; }
        idle = 0;
        if (!total) { buf[n] = 0; char *e = strstr(buf, "\r\n"); if (e) *e = 0; snprintf(first, sizeof first, "%s", buf); }
        total += (size_t)n;
    }
    printf("response: \"%s\", %zu bytes\n", first, total);
    tls_free(t);
    close(s);
    return 0;
}
