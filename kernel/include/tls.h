/* Kestrel OS - TLS client interface (tls.c) */
#ifndef TLS_H
#define TLS_H
#include <stdint.h>

enum { TLS_HANDSHAKING, TLS_OPEN, TLS_CLOSED, TLS_FAILED };
typedef int (*tls_send_fn)(void *io, const void *data, int len);   /* bytes taken */
typedef int (*tls_recv_fn)(void *io, void *buf, int max);          /* 0 = nothing yet, -1 = closed */
struct tls;
/* now: seconds since 1970 for certificate dates, or 0 to skip date checks */
struct tls *tls_new(const char *host, tls_send_fn send, tls_recv_fn recv, void *io, int64_t now);
int tls_step(struct tls *t);                     /* move the handshake along */
int tls_write(struct tls *t, const void *data, int len);
int tls_read(struct tls *t, void *buf, int max); /* 0 = nothing yet, -1 = closed */
const char *tls_error(struct tls *t);
const char *tls_info(struct tls *t);             /* e.g. "TLS 1.3, AES-128-GCM" */
void tls_free(struct tls *t);
#endif
