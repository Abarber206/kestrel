/* Kestrel OS - cryptography for TLS
 *
 * Everything here is plain C with no kernel dependencies, so the same files
 * also build on a normal computer, where tools/crypto_test.c checks them
 * against published test vectors and a real TLS server.
 *
 * Note: this is a hobby implementation, written to be clear rather than
 * hardened against timing attacks. Fine for reading the web; don't trust it
 * with secrets that matter.
 */
#ifndef CRYPTO_H
#define CRYPTO_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
void *memmove(void *d, const void *s, size_t n);
int memcmp(const void *a, const void *b, size_t n);

/* ---- hashes (sha2.c) ---- */
typedef struct { uint32_t h[8]; uint8_t buf[64]; uint64_t len; uint32_t used; } sha256_ctx;
typedef struct { uint64_t h[8]; uint8_t buf[128]; uint64_t len; uint32_t used; int outlen; } sha512_ctx;
void sha256_init(sha256_ctx *c);
void sha256_update(sha256_ctx *c, const void *data, size_t len);
void sha256_final(sha256_ctx *c, uint8_t out[32]);
void sha256(const void *data, size_t len, uint8_t out[32]);
void sha384_init(sha512_ctx *c);
void sha512_init(sha512_ctx *c);
void sha512_update(sha512_ctx *c, const void *data, size_t len);
void sha512_final(sha512_ctx *c, uint8_t *out);             /* 48 or 64 bytes */

/* one interface over SHA-256/384/512, for TLS and signatures */
enum { HASH_SHA256 = 1, HASH_SHA384, HASH_SHA512, HASH_SHA1 };
typedef struct { int alg; union { sha256_ctx s256; sha512_ctx s512; } u; } hash_ctx;
int hash_len(int alg);
void hash_init(hash_ctx *c, int alg);
void hash_update(hash_ctx *c, const void *data, size_t len);
void hash_final(hash_ctx *c, uint8_t *out);
void hash_once(int alg, const void *data, size_t len, uint8_t *out);
void hmac(int alg, const uint8_t *key, size_t klen, const void *data, size_t len, uint8_t *out);
void hkdf_extract(int alg, const uint8_t *salt, size_t slen, const uint8_t *ikm, size_t ilen, uint8_t *prk);
void hkdf_expand(int alg, const uint8_t *prk, const uint8_t *info, size_t ilen, uint8_t *out, size_t olen);
void hkdf_expand_label(int alg, const uint8_t *secret, const char *label, const uint8_t *ctx, size_t clen,
                       uint8_t *out, size_t olen);
void tls12_prf(int alg, const uint8_t *secret, size_t slen, const char *label,
               const uint8_t *seed, size_t seedlen, uint8_t *out, size_t olen);

/* ---- ciphers (aes.c, chacha.c) ---- */
typedef struct { uint32_t rk[60]; int rounds; } aes_ctx;
void aes_setkey(aes_ctx *c, const uint8_t *key, int keylen);   /* 16 or 32 bytes */
void aes_encrypt(const aes_ctx *c, const uint8_t in[16], uint8_t out[16]);

typedef struct { aes_ctx aes; uint8_t h[16]; uint64_t htab[16][2]; } gcm_ctx;
void gcm_setkey(gcm_ctx *g, const uint8_t *key, int keylen);
/* encrypt or decrypt len bytes in place; tag is written (encrypt) or checked (decrypt) */
void gcm_encrypt(gcm_ctx *g, const uint8_t iv[12], const uint8_t *aad, size_t alen, uint8_t *data, size_t len, uint8_t tag[16]);
bool gcm_decrypt(gcm_ctx *g, const uint8_t iv[12], const uint8_t *aad, size_t alen, uint8_t *data, size_t len, const uint8_t tag[16]);

void chacha20_xor(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter, uint8_t *data, size_t len);
void poly1305(const uint8_t key[32], const uint8_t *msg, size_t len, uint8_t tag[16]);
void chachapoly_encrypt(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t alen,
                        uint8_t *data, size_t len, uint8_t tag[16]);
bool chachapoly_decrypt(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t alen,
                        uint8_t *data, size_t len, const uint8_t tag[16]);

/* ---- big numbers (bignum.c): little-endian 32-bit limbs ---- */
#define BN_MAX 136                      /* limbs: enough for RSA-4096 plus room */
typedef struct { uint32_t d[BN_MAX]; int n; } bignum;
void bn_from_bytes(bignum *a, const uint8_t *b, size_t len);   /* big-endian bytes */
void bn_to_bytes(const bignum *a, uint8_t *b, size_t len);
int bn_cmp(const bignum *a, const bignum *b);
bool bn_is_zero(const bignum *a);
int bn_bits(const bignum *a);
/* Montgomery arithmetic modulo an odd m */
typedef struct { bignum m; uint32_t m0inv; int n; bignum rr; } mont_ctx;
void mont_init(mont_ctx *c, const bignum *m);
void mont_mul(const mont_ctx *c, bignum *r, const bignum *a, const bignum *b);
void mont_to(const mont_ctx *c, bignum *r, const bignum *a);    /* into Montgomery form */
void mont_from(const mont_ctx *c, bignum *r, const bignum *a);
void mont_add(const mont_ctx *c, bignum *r, const bignum *a, const bignum *b);
void mont_sub(const mont_ctx *c, bignum *r, const bignum *a, const bignum *b);
void mont_pow(const mont_ctx *c, bignum *r, const bignum *a, const bignum *e);   /* a in Montgomery form */
void bn_modpow(bignum *r, const bignum *a, const bignum *e, const bignum *m);
void bn_mod(bignum *r, const bignum *a, const bignum *m);       /* any a with a->n <= 2*m->n */

/* ---- public keys ---- */
void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);
void x25519_base(uint8_t out[32], const uint8_t scalar[32]);

enum { CURVE_P256 = 1, CURVE_P384 };
int ec_size(int curve);                                         /* 32 or 48 */
/* pub: 0x04 || X || Y */
bool ec_keygen(int curve, const uint8_t *priv, uint8_t *pub);
bool ec_ecdh(int curve, const uint8_t *priv, const uint8_t *peer_pub, size_t peer_len, uint8_t *shared);
/* sig: DER ECDSA-Sig-Value; hash: the message hash */
bool ecdsa_verify(int curve, const uint8_t *pub, size_t publen, const uint8_t *hash, size_t hlen,
                  const uint8_t *sig, size_t siglen);
/* RSA public key (n, e) as big-endian bytes */
bool rsa_verify_pkcs1(const uint8_t *n, size_t nlen, const uint8_t *e, size_t elen, int hash_alg,
                      const uint8_t *hash, const uint8_t *sig, size_t siglen);
bool rsa_verify_pss(const uint8_t *n, size_t nlen, const uint8_t *e, size_t elen, int hash_alg,
                    const uint8_t *hash, const uint8_t *sig, size_t siglen);

/* ---- certificates (x509.c) ---- */
enum { KEY_NONE, KEY_RSA, KEY_EC };
struct x509 {
    const uint8_t *der; size_t der_len;
    const uint8_t *tbs; size_t tbs_len;           /* the signed part */
    const uint8_t *issuer; size_t issuer_len;     /* raw DER Names */
    const uint8_t *subject; size_t subject_len;
    int sig_alg_hash;                             /* HASH_* */
    int sig_alg_key;                              /* KEY_* */
    const uint8_t *sig; size_t sig_len;
    int key_type, curve;
    const uint8_t *rsa_n; size_t rsa_n_len;
    const uint8_t *rsa_e; size_t rsa_e_len;
    const uint8_t *ec_pub; size_t ec_pub_len;
    int64_t not_before, not_after;                /* seconds since 1970 */
    bool is_ca;
    const uint8_t *san; size_t san_len;           /* the SubjectAltName GeneralNames */
    char cn[64];                                  /* subject common name, for messages */
};
bool x509_parse(struct x509 *c, const uint8_t *der, size_t len);
bool x509_signed_by(const struct x509 *c, const struct x509 *issuer);
bool x509_matches_host(const struct x509 *c, const char *host);
bool x509_verify_signature(int key_type, int curve, const uint8_t *n, size_t nlen, const uint8_t *e, size_t elen,
                           const uint8_t *ecpub, size_t eclen, int hash_alg, bool pss,
                           const uint8_t *data, size_t dlen, const uint8_t *sig, size_t siglen);
int64_t days_from_civil(int y, int m, int d);

/* trusted roots: the caller loads PEM text with certstore_add_pem() */
int certstore_add_pem(const char *pem, size_t len);
int certstore_count(void);
/* check a chain from the server (leaf first). NULL = good, else the reason */
const char *certstore_verify_chain(const uint8_t *const *certs, const size_t *lens, int n, const char *host, int64_t now);

/* ---- hooks the environment provides (kernel: rng.c, tls glue; host: the test) ---- */
void rng_bytes(void *out, size_t len);
void *crypto_alloc(size_t n);
void crypto_free(void *p);

#endif
