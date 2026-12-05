/* Kestrel OS - TLS client: TLS 1.3 (RFC 8446), with TLS 1.2 (RFC 5246)
 * for servers that haven't moved on yet.
 *
 * Key exchange: X25519 or P-256. Ciphers: ChaCha20-Poly1305, AES-128-GCM,
 * AES-256-GCM. The server proves who it is with a certificate chain that
 * must lead to one of Mozilla's trusted roots, and a signature (RSA, RSA-PSS
 * or ECDSA) over the handshake.
 *
 * Like everything in this crypto code, the TLS core only moves bytes through
 * two callbacks, so tools/tls_test.c can drive it against a real OpenSSL
 * server on a normal computer.
 */
#include "crypto.h"
#include "tls.h"

#define REC_MAX (16384 + 2048)
#define HS_MAX (96 * 1024)
#define OUT_MAX (20 * 1024)
#define APP_MAX (32 * 1024)

enum { ST_HELLO, ST_WAIT_SH, ST_WAIT_EE, ST_WAIT_CERT, ST_WAIT_CV, ST_WAIT_FIN,
       ST12_WAIT_CERT, ST12_WAIT_SKE, ST12_WAIT_DONE, ST12_WAIT_CCS, ST12_WAIT_FIN,
       ST_OPEN, ST_CLOSED, ST_FAILED };

struct aead {
    int kind;                                   /* 0 none, 1 AES-GCM, 2 ChaCha20-Poly1305 */
    gcm_ctx gcm;
    uint8_t key[32], iv[12];
    uint64_t seq;
};

struct tls {
    int state, version;                         /* 0x0304 or 0x0303 */
    char host[128];
    tls_send_fn send;
    tls_recv_fn recv;
    void *io;
    int64_t now;
    char error[96], info[64];

    uint8_t client_random[32], server_random[32], session_id[32];
    uint8_t x25519_priv[32], x25519_pub[32], p256_priv[32], p256_pub[65];
    uint16_t suite;
    int hash;                                   /* HASH_* of the suite */
    int keylen;
    bool chacha, ems;

    uint8_t *transcript;                        /* every handshake message so far */
    size_t tlen;
    uint8_t *hs;                                /* handshake bytes not yet consumed */
    size_t hslen;
    uint8_t *inbuf;                             /* incoming record bytes */
    size_t inlen;
    uint8_t *out;                               /* bytes waiting for the transport */
    size_t outlen;
    uint8_t *app;                               /* decrypted application data */
    size_t applen;

    struct aead rd, wr;
    bool rd_on;                                 /* incoming records are encrypted now */
    uint8_t hs_secret[64], c_hs[64], s_hs[64], master[64], s_ap[64];
    uint8_t shared[48];
    size_t shared_len;

    /* the server's certificate key, for CertificateVerify / ServerKeyExchange */
    int key_type, curve;
    uint8_t *leaf;
    size_t leaf_len;
    uint16_t ske_group;
    uint8_t ske_pub[97];
    size_t ske_pub_len;
};

static void fail(struct tls *t, const char *why)
{
    if (t->state != ST_FAILED) {
        size_t n = 0;
        while (why[n] && n < sizeof t->error - 1) { t->error[n] = why[n]; n++; }
        t->error[n] = 0;
    }
    t->state = ST_FAILED;
}

/* ---- small writers ---- */
static void put8(uint8_t **p, unsigned v) { *(*p)++ = (uint8_t)v; }
static void put16(uint8_t **p, unsigned v) { put8(p, v >> 8); put8(p, v); }
static void putn(uint8_t **p, const void *d, size_t n) { memcpy(*p, d, n); *p += n; }
static unsigned get16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }
static unsigned get24(const uint8_t *p) { return (unsigned)p[0] << 16 | (unsigned)p[1] << 8 | p[2]; }

static void transcript_add(struct tls *t, const uint8_t *msg, size_t len)
{
    if (t->tlen + len > HS_MAX) { fail(t, "the handshake is too big"); return; }
    memcpy(t->transcript + t->tlen, msg, len);
    t->tlen += len;
}

static void transcript_hash(struct tls *t, uint8_t *out)
{
    hash_once(t->hash, t->transcript, t->tlen, out);
}

/* ---- records ---- */
static void queue(struct tls *t, const void *d, size_t n)
{
    if (t->outlen + n > OUT_MAX) { fail(t, "too much to send"); return; }
    memcpy(t->out + t->outlen, d, n);
    t->outlen += n;
}

static void nonce(const struct aead *a, uint8_t out[12])
{
    memcpy(out, a->iv, 12);
    for (int i = 0; i < 8; i++) out[11 - i] ^= (uint8_t)(a->seq >> (i * 8));
}

static void send_record(struct tls *t, uint8_t type, const uint8_t *data, size_t len)
{
    static uint8_t rec[16384 + 64];
    while (len > 0 || type == 21) {
        size_t n = len > 16000 ? 16000 : len;
        uint8_t *p = rec;
        if (!t->wr.kind) {
            put8(&p, type); put16(&p, 0x0303); put16(&p, (unsigned)n); putn(&p, data, n);
        } else if (t->version == 0x0304) {
            size_t clen = n + 1 + 16;
            put8(&p, 23); put16(&p, 0x0303); put16(&p, (unsigned)clen);
            uint8_t *body = p;
            memcpy(body, data, n);
            body[n] = type;
            uint8_t iv[12];
            nonce(&t->wr, iv);
            if (t->wr.kind == 1) gcm_encrypt(&t->wr.gcm, iv, rec, 5, body, n + 1, body + n + 1);
            else chachapoly_encrypt(t->wr.key, iv, rec, 5, body, n + 1, body + n + 1);
            p = body + clen;
            t->wr.seq++;
        } else {
            uint8_t aad[13], iv[12];
            for (int i = 0; i < 8; i++) aad[i] = (uint8_t)(t->wr.seq >> (56 - i * 8));
            aad[8] = type; aad[9] = 3; aad[10] = 3; aad[11] = (uint8_t)(n >> 8); aad[12] = (uint8_t)n;
            if (t->wr.kind == 1) {
                size_t clen = 8 + n + 16;
                put8(&p, type); put16(&p, 0x0303); put16(&p, (unsigned)clen);
                memcpy(iv, t->wr.iv, 4);
                memcpy(iv + 4, aad, 8);                     /* explicit nonce = sequence number */
                putn(&p, aad, 8);
                memcpy(p, data, n);
                gcm_encrypt(&t->wr.gcm, iv, aad, 13, p, n, p + n);
                p += n + 16;
            } else {
                size_t clen = n + 16;
                put8(&p, type); put16(&p, 0x0303); put16(&p, (unsigned)clen);
                nonce(&t->wr, iv);
                memcpy(p, data, n);
                chachapoly_encrypt(t->wr.key, iv, aad, 13, p, n, p + n);
                p += n + 16;
            }
            t->wr.seq++;
        }
        queue(t, rec, (size_t)(p - rec));
        data += n;
        len -= n;
        if (type == 21) break;
    }
}

static void send_handshake(struct tls *t, const uint8_t *msg, size_t len)
{
    transcript_add(t, msg, len);
    send_record(t, 22, msg, len);
}

static void set_key(struct tls *t, struct aead *a, const uint8_t *key, const uint8_t *iv, int ivlen)
{
    memset(a, 0, sizeof *a);
    a->kind = t->chacha ? 2 : 1;
    memcpy(a->key, key, (size_t)t->keylen);
    memcpy(a->iv, iv, (size_t)ivlen);
    if (a->kind == 1) gcm_setkey(&a->gcm, key, t->keylen);
}

static void set_secret13(struct tls *t, struct aead *a, const uint8_t *secret)
{
    uint8_t key[32], iv[12];
    hkdf_expand_label(t->hash, secret, "key", NULL, 0, key, (size_t)t->keylen);
    hkdf_expand_label(t->hash, secret, "iv", NULL, 0, iv, 12);
    set_key(t, a, key, iv, 12);
}

/* decrypt one record in place; returns the content type, or -1 */
static int open_record(struct tls *t, uint8_t *rec, size_t *len)
{
    uint8_t type = rec[0];
    uint8_t *body = rec + 5;
    size_t n = *len;
    if (!t->rd_on) return type;
    uint8_t iv[12];
    if (t->version == 0x0304) {
        if (type != 23 || n < 17) return -1;
        nonce(&t->rd, iv);
        bool ok = t->rd.kind == 1 ? gcm_decrypt(&t->rd.gcm, iv, rec, 5, body, n - 16, body + n - 16)
                                  : chachapoly_decrypt(t->rd.key, iv, rec, 5, body, n - 16, body + n - 16);
        if (!ok) return -1;
        t->rd.seq++;
        n -= 16;
        while (n > 0 && body[n - 1] == 0) n--;              /* padding */
        if (n == 0) return -1;
        type = body[--n];
        *len = n;
        return type;
    }
    uint8_t aad[13];
    for (int i = 0; i < 8; i++) aad[i] = (uint8_t)(t->rd.seq >> (56 - i * 8));
    aad[8] = type; aad[9] = 3; aad[10] = 3;
    if (t->rd.kind == 1) {
        if (n < 8 + 16) return -1;
        memcpy(iv, t->rd.iv, 4);
        memcpy(iv + 4, body, 8);
        size_t pl = n - 8 - 16;
        aad[11] = (uint8_t)(pl >> 8); aad[12] = (uint8_t)pl;
        if (!gcm_decrypt(&t->rd.gcm, iv, aad, 13, body + 8, pl, body + 8 + pl)) return -1;
        memmove(body, body + 8, pl);
        *len = pl;
    } else {
        if (n < 16) return -1;
        size_t pl = n - 16;
        aad[11] = (uint8_t)(pl >> 8); aad[12] = (uint8_t)pl;
        nonce(&t->rd, iv);
        if (!chachapoly_decrypt(t->rd.key, iv, aad, 13, body, pl, body + pl)) return -1;
        *len = pl;
    }
    t->rd.seq++;
    return type;
}

/* ---- ClientHello ---- */
static bool is_ip(const char *h)
{
    for (; *h; h++) if (!((*h >= '0' && *h <= '9') || *h == '.')) return false;
    return true;
}

static void send_client_hello(struct tls *t)
{
    static uint8_t m[1024];
    uint8_t *p = m + 4;
    rng_bytes(t->client_random, 32);
    rng_bytes(t->session_id, 32);
    put16(&p, 0x0303);
    putn(&p, t->client_random, 32);
    put8(&p, 32);
    putn(&p, t->session_id, 32);
    static const uint16_t suites[] = { 0x1303, 0x1301, 0x1302, 0xCCA9, 0xCCA8, 0xC02B, 0xC02F, 0xC02C, 0xC030 };
    put16(&p, sizeof suites);
    for (size_t i = 0; i < sizeof suites / 2; i++) put16(&p, suites[i]);
    put8(&p, 1);
    put8(&p, 0);                                       /* no compression */
    uint8_t *ext_len = p;
    p += 2;
    size_t hl = 0;
    while (t->host[hl]) hl++;
    if (!is_ip(t->host)) {                             /* server_name */
        put16(&p, 0x0000); put16(&p, (unsigned)hl + 5); put16(&p, (unsigned)hl + 3);
        put8(&p, 0); put16(&p, (unsigned)hl); putn(&p, t->host, hl);
    }
    put16(&p, 0x000a); put16(&p, 6); put16(&p, 4); put16(&p, 0x001d); put16(&p, 0x0017);   /* groups */
    put16(&p, 0x000b); put16(&p, 2); put8(&p, 1); put8(&p, 0);                              /* point formats */
    static const uint16_t sigs[] = { 0x0403, 0x0503, 0x0804, 0x0805, 0x0806, 0x0401, 0x0501, 0x0601 };
    put16(&p, 0x000d); put16(&p, sizeof sigs + 2); put16(&p, sizeof sigs);
    for (size_t i = 0; i < sizeof sigs / 2; i++) put16(&p, sigs[i]);
    put16(&p, 0x0010); put16(&p, 11); put16(&p, 9); put8(&p, 8); putn(&p, "http/1.1", 8);   /* ALPN */
#ifndef TLS_TEST_NO_EMS
    put16(&p, 0x0017); put16(&p, 0);                                                         /* extended master secret */
#endif
    put16(&p, 0xff01); put16(&p, 1); put8(&p, 0);                                            /* renegotiation info */
    put16(&p, 0x002b); put16(&p, 5); put8(&p, 4); put16(&p, 0x0304); put16(&p, 0x0303);    /* versions */
    put16(&p, 0x002d); put16(&p, 2); put8(&p, 1); put8(&p, 1);                              /* psk modes */
    put16(&p, 0x0033); put16(&p, 2 + 4 + 32 + 4 + 65); put16(&p, 4 + 32 + 4 + 65);         /* key shares */
    put16(&p, 0x001d); put16(&p, 32); putn(&p, t->x25519_pub, 32);
    put16(&p, 0x0017); put16(&p, 65); putn(&p, t->p256_pub, 65);
    unsigned el = (unsigned)(p - ext_len - 2);
    ext_len[0] = (uint8_t)(el >> 8);
    ext_len[1] = (uint8_t)el;
    size_t len = (size_t)(p - m) - 4;
    m[0] = 1;
    m[1] = (uint8_t)(len >> 16); m[2] = (uint8_t)(len >> 8); m[3] = (uint8_t)len;
    send_handshake(t, m, len + 4);
}

static bool suite_params(struct tls *t, uint16_t s)
{
    t->suite = s;
    t->chacha = false;
    t->hash = HASH_SHA256;
    t->keylen = 16;
    switch (s) {
    case 0x1301: case 0xC02B: case 0xC02F: break;
    case 0x1302: case 0xC02C: case 0xC030: t->hash = HASH_SHA384; t->keylen = 32; break;
    case 0x1303: case 0xCCA8: case 0xCCA9: t->chacha = true; t->keylen = 32; break;
    default: return false;
    }
    return true;
}

static const char *suite_name(uint16_t s)
{
    switch (s) {
    case 0x1301: case 0xC02B: case 0xC02F: return "AES-128-GCM";
    case 0x1302: case 0xC02C: case 0xC030: return "AES-256-GCM";
    default: return "ChaCha20-Poly1305";
    }
}

/* ---- the key schedule (TLS 1.3) ---- */
static void derive13(struct tls *t, const uint8_t *secret, const char *label, uint8_t *out)
{
    uint8_t th[64];
    transcript_hash(t, th);
    hkdf_expand_label(t->hash, secret, label, th, (size_t)hash_len(t->hash), out, (size_t)hash_len(t->hash));
}

static void handshake_keys13(struct tls *t)
{
    int hl = hash_len(t->hash);
    uint8_t zero[64] = { 0 }, early[64], derived[64], empty_hash[64];
    hkdf_extract(t->hash, NULL, 0, zero, (size_t)hl, early);
    hash_once(t->hash, "", 0, empty_hash);
    hkdf_expand_label(t->hash, early, "derived", empty_hash, (size_t)hl, derived, (size_t)hl);
    hkdf_extract(t->hash, derived, (size_t)hl, t->shared, t->shared_len, t->hs_secret);
    derive13(t, t->hs_secret, "c hs traffic", t->c_hs);
    derive13(t, t->hs_secret, "s hs traffic", t->s_hs);
    hkdf_expand_label(t->hash, t->hs_secret, "derived", empty_hash, (size_t)hl, derived, (size_t)hl);
    hkdf_extract(t->hash, derived, (size_t)hl, zero, (size_t)hl, t->master);
    set_secret13(t, &t->rd, t->s_hs);
    t->rd_on = true;
}

/* ---- ServerHello ---- */
static void key_exchange(struct tls *t, uint16_t group, const uint8_t *pub, size_t publen)
{
    if (group == 0x001d && publen == 32) {
        x25519(t->shared, t->x25519_priv, pub);
        t->shared_len = 32;
        uint8_t z = 0;
        for (int i = 0; i < 32; i++) z |= t->shared[i];
        if (!z) fail(t, "the key exchange failed");
    } else if (group == 0x0017) {
        if (!ec_ecdh(CURVE_P256, t->p256_priv, pub, publen, t->shared)) fail(t, "the key exchange failed");
        t->shared_len = 32;
    } else {
        fail(t, "the site wants a key exchange Kestrel doesn't have");
    }
}

static void server_hello(struct tls *t, const uint8_t *b, size_t len)
{
    static const uint8_t hrr[32] = { 0xCF, 0x21, 0xAD, 0x74, 0xE5, 0x9A, 0x61, 0x11, 0xBE, 0x1D, 0x8C, 0x02, 0x1E, 0x65, 0xB8, 0x91,
                                     0xC2, 0xA2, 0x11, 0x16, 0x7A, 0xBB, 0x8C, 0x5E, 0x07, 0x9E, 0x09, 0xE2, 0xC8, 0xA8, 0x33, 0x9C };
    if (len < 38) { fail(t, "the site's hello was garbled"); return; }
    memcpy(t->server_random, b + 2, 32);
    if (!memcmp(t->server_random, hrr, 32)) { fail(t, "the site asked to start the handshake over (not supported yet)"); return; }
    size_t o = 34;
    size_t sid = b[o++];
    o += sid;
    if (o + 3 > len) { fail(t, "the site's hello was garbled"); return; }
    uint16_t suite = (uint16_t)get16(b + o);
    o += 3;                                            /* suite + compression */
    t->version = 0x0303;
    uint16_t group = 0;
    const uint8_t *share = NULL;
    size_t share_len = 0;
    if (o + 2 <= len) {
        size_t end = o + 2 + get16(b + o);
        o += 2;
        if (end > len) end = len;
        while (o + 4 <= end) {
            unsigned type = get16(b + o), el = get16(b + o + 2);
            const uint8_t *v = b + o + 4;
            if (o + 4 + el > end) break;
            if (type == 0x002b && el == 2) t->version = (int)get16(v);
            if (type == 0x0033 && el >= 4) { group = (uint16_t)get16(v); share_len = get16(v + 2); share = v + 4; }
            if (type == 0x0017) t->ems = true;
            o += 4 + el;
        }
    }
    if (!suite_params(t, suite)) { fail(t, "the site picked a cipher Kestrel doesn't have"); return; }
    if (t->version == 0x0304) {
        if (suite < 0x1301 || suite > 0x1303 || !share) { fail(t, "the site's TLS 1.3 hello was incomplete"); return; }
        key_exchange(t, group, share, share_len);
        if (t->state == ST_FAILED) return;
        handshake_keys13(t);
        t->state = ST_WAIT_EE;
    } else if (t->version == 0x0303) {
        if (suite >= 0x1301 && suite <= 0x1303) { fail(t, "the site mixed up TLS versions"); return; }
        t->state = ST12_WAIT_CERT;
    } else {
        fail(t, "the site only speaks an old TLS version");
    }
}

/* ---- certificates ---- */
static void take_leaf(struct tls *t, const uint8_t *der, size_t len)
{
    struct x509 c;
    t->leaf = crypto_alloc(len);
    if (!t->leaf) { fail(t, "not enough memory"); return; }
    memcpy(t->leaf, der, len);
    t->leaf_len = len;
    if (!x509_parse(&c, t->leaf, len) || c.key_type == KEY_NONE) { fail(t, "the site's certificate uses a key Kestrel can't check"); return; }
    t->key_type = c.key_type;
    t->curve = c.curve;
}

static void certificates(struct tls *t, const uint8_t *b, size_t len, bool tls13)
{
    size_t o = 0;
    if (tls13) {
        if (len < 1) { fail(t, "garbled certificate message"); return; }
        o = 1 + b[0];                                  /* request context */
    }
    if (o + 3 > len) { fail(t, "garbled certificate message"); return; }
    size_t end = o + 3 + get24(b + o);
    o += 3;
    if (end > len) { fail(t, "garbled certificate message"); return; }
    const uint8_t *certs[10];
    size_t lens[10];
    int n = 0;
    while (o + 3 <= end && n < 10) {
        size_t cl = get24(b + o);
        o += 3;
        if (o + cl > end) break;
        certs[n] = b + o;
        lens[n++] = cl;
        o += cl;
        if (tls13) { if (o + 2 > end) break; o += 2 + get16(b + o); }
    }
    if (!n) { fail(t, "the site sent no certificate"); return; }
    if (!certstore_count()) { fail(t, "Kestrel's list of trusted certificates is missing (/System/Certificates)"); return; }
    const char *why = certstore_verify_chain(certs, lens, n, t->host, t->now);
    if (why) { fail(t, why); return; }
    take_leaf(t, certs[0], lens[0]);
}

/* check a handshake signature made with the leaf certificate's key */
static bool check_signature(struct tls *t, unsigned scheme, const uint8_t *data, size_t dlen, const uint8_t *sig, size_t slen)
{
    struct x509 c;
    if (!x509_parse(&c, t->leaf, t->leaf_len)) return false;
    int hash = (scheme >> 8) == 4 ? HASH_SHA256 : (scheme >> 8) == 5 ? HASH_SHA384 : HASH_SHA512;
    bool pss = false;
    int key = KEY_RSA;
    switch (scheme) {
    case 0x0403: case 0x0503: case 0x0603: key = KEY_EC; break;
    case 0x0401: case 0x0501: case 0x0601: break;
    case 0x0804: hash = HASH_SHA256; pss = true; break;
    case 0x0805: hash = HASH_SHA384; pss = true; break;
    case 0x0806: hash = HASH_SHA512; pss = true; break;
    default: return false;
    }
    if (key != c.key_type) return false;
    if (key == KEY_EC && ((scheme == 0x0403 && c.curve != CURVE_P256) || (scheme == 0x0503 && c.curve != CURVE_P384))) return false;
    return x509_verify_signature(c.key_type, c.curve, c.rsa_n, c.rsa_n_len, c.rsa_e, c.rsa_e_len, c.ec_pub, c.ec_pub_len,
                                 hash, pss, data, dlen, sig, slen);
}

static void certificate_verify(struct tls *t, const uint8_t *b, size_t len)
{
    if (len < 4) { fail(t, "garbled signature"); return; }
    unsigned scheme = get16(b), sl = get16(b + 2);
    if (4 + sl > len) { fail(t, "garbled signature"); return; }
    uint8_t content[64 + 34 + 64];
    memset(content, 0x20, 64);
    memcpy(content + 64, "TLS 1.3, server CertificateVerify", 33);
    content[97] = 0;
    transcript_hash(t, content + 98);
    if (!check_signature(t, scheme, content, 98 + (size_t)hash_len(t->hash), b + 4, sl))
        fail(t, "the site couldn't prove it owns its certificate");
}

static void finished13(struct tls *t, const uint8_t *b, size_t len)
{
    int hl = hash_len(t->hash);
    uint8_t fk[64], th[64], want[64];
    hkdf_expand_label(t->hash, t->s_hs, "finished", NULL, 0, fk, (size_t)hl);
    transcript_hash(t, th);
    hmac(t->hash, fk, (size_t)hl, th, (size_t)hl, want);
    if (len != (size_t)hl || memcmp(want, b, (size_t)hl)) { fail(t, "the handshake was tampered with"); return; }
}

static void send_finished13(struct tls *t)
{
    int hl = hash_len(t->hash);
    uint8_t fk[64], th[64], msg[4 + 64];
    hkdf_expand_label(t->hash, t->c_hs, "finished", NULL, 0, fk, (size_t)hl);
    transcript_hash(t, th);
    msg[0] = 20; msg[1] = 0; msg[2] = 0; msg[3] = (uint8_t)hl;
    hmac(t->hash, fk, (size_t)hl, th, (size_t)hl, msg + 4);
    static const uint8_t ccs[6] = { 20, 3, 3, 0, 1, 1 };    /* "middlebox compatibility" */
    queue(t, ccs, 6);
    set_secret13(t, &t->wr, t->c_hs);
    send_handshake(t, msg, 4 + (size_t)hl);
}

/* ---- TLS 1.2 ---- */
static void server_key_exchange(struct tls *t, const uint8_t *b, size_t len)
{
    if (len < 4 || b[0] != 3) { fail(t, "the site's key exchange is one Kestrel doesn't have"); return; }
    t->ske_group = (uint16_t)get16(b + 1);
    size_t pl = b[3];
    if (4 + pl + 4 > len || pl > sizeof t->ske_pub) { fail(t, "garbled key exchange"); return; }
    memcpy(t->ske_pub, b + 4, pl);
    t->ske_pub_len = pl;
    size_t params_len = 4 + pl;
    unsigned scheme = get16(b + params_len), sl = get16(b + params_len + 2);
    if (params_len + 4 + sl > len) { fail(t, "garbled key exchange"); return; }
    uint8_t *signed_data = crypto_alloc(64 + params_len);
    if (!signed_data) { fail(t, "not enough memory"); return; }
    memcpy(signed_data, t->client_random, 32);
    memcpy(signed_data + 32, t->server_random, 32);
    memcpy(signed_data + 64, b, params_len);
    bool ok = check_signature(t, scheme, signed_data, 64 + params_len, b + params_len + 4, sl);
    crypto_free(signed_data);
    if (!ok) fail(t, "the site's key exchange signature doesn't check out");
}

static void finish_handshake12(struct tls *t)
{
    key_exchange(t, t->ske_group, t->ske_pub, t->ske_pub_len);
    if (t->state == ST_FAILED) return;
    uint8_t msg[4 + 1 + 65];
    const uint8_t *pub = t->ske_group == 0x001d ? t->x25519_pub : t->p256_pub;
    size_t pl = t->ske_group == 0x001d ? 32 : 65;
    msg[0] = 16; msg[1] = 0; msg[2] = 0; msg[3] = (uint8_t)(pl + 1); msg[4] = (uint8_t)pl;
    memcpy(msg + 5, pub, pl);
    send_handshake(t, msg, 5 + pl);
    int hl = hash_len(t->hash);
    if (t->ems) {
        uint8_t sh[64];
        transcript_hash(t, sh);
        tls12_prf(t->hash, t->shared, t->shared_len, "extended master secret", sh, (size_t)hl, t->master, 48);
    } else {
        uint8_t seed[64];
        memcpy(seed, t->client_random, 32);
        memcpy(seed + 32, t->server_random, 32);
        tls12_prf(t->hash, t->shared, t->shared_len, "master secret", seed, 64, t->master, 48);
    }
    uint8_t seed[64], kb[2 * 32 + 2 * 12];
    memcpy(seed, t->server_random, 32);
    memcpy(seed + 32, t->client_random, 32);
    int ivlen = t->chacha ? 12 : 4;
    tls12_prf(t->hash, t->master, 48, "key expansion", seed, 64, kb, (size_t)(2 * t->keylen + 2 * ivlen));
    static const uint8_t ccs[6] = { 20, 3, 3, 0, 1, 1 };
    queue(t, ccs, 6);
    set_key(t, &t->wr, kb, kb + 2 * t->keylen, ivlen);
    set_key(t, &t->rd, kb + t->keylen, kb + 2 * t->keylen + ivlen, ivlen);
    t->rd_on = false;                                 /* until the server's ChangeCipherSpec */
    uint8_t th[64], fin[4 + 12];
    transcript_hash(t, th);
    fin[0] = 20; fin[1] = 0; fin[2] = 0; fin[3] = 12;
    tls12_prf(t->hash, t->master, 48, "client finished", th, (size_t)hl, fin + 4, 12);
    send_handshake(t, fin, 16);
    t->state = ST12_WAIT_CCS;
}

static void finished12(struct tls *t, const uint8_t *b, size_t len)
{
    uint8_t th[64], want[12];
    transcript_hash(t, th);
    tls12_prf(t->hash, t->master, 48, "server finished", th, (size_t)hash_len(t->hash), want, 12);
    if (len != 12 || memcmp(want, b, 12)) fail(t, "the handshake was tampered with");
}

/* ---- handshake messages ---- */
static void handshake_message(struct tls *t, const uint8_t *m, size_t len)
{
    uint8_t type = m[0];
    const uint8_t *b = m + 4;
    size_t bl = len - 4;
    if (t->state == ST_OPEN) {                        /* after the handshake */
        if (type == 24 && bl >= 1) {                  /* KeyUpdate */
            uint8_t next[64];
            hkdf_expand_label(t->hash, t->s_ap, "traffic upd", NULL, 0, next, (size_t)hash_len(t->hash));
            memcpy(t->s_ap, next, sizeof next);
            set_secret13(t, &t->rd, t->s_ap);
            if (b[0] == 1) fail(t, "the site asked for a key update (not supported yet)");
        }
        return;                                       /* NewSessionTicket and friends: ignored */
    }
    if (type == 13) { fail(t, "the site wants a client certificate"); return; }
    switch (t->state) {
    case ST_WAIT_SH:
        if (type != 2) break;
        transcript_add(t, m, len);
        server_hello(t, b, bl);
        return;
    case ST_WAIT_EE:
        if (type != 8) break;
        transcript_add(t, m, len);
        t->state = ST_WAIT_CERT;
        return;
    case ST_WAIT_CERT:
        if (type != 11) break;
        certificates(t, b, bl, true);
        transcript_add(t, m, len);
        if (t->state != ST_FAILED) t->state = ST_WAIT_CV;
        return;
    case ST_WAIT_CV:
        if (type != 15) break;
        certificate_verify(t, b, bl);
        transcript_add(t, m, len);
        if (t->state != ST_FAILED) t->state = ST_WAIT_FIN;
        return;
    case ST_WAIT_FIN: {
        if (type != 20) break;
        finished13(t, b, bl);
        if (t->state == ST_FAILED) return;
        transcript_add(t, m, len);
        uint8_t c_ap[64];
        derive13(t, t->master, "c ap traffic", c_ap);
        derive13(t, t->master, "s ap traffic", t->s_ap);
        send_finished13(t);
        set_secret13(t, &t->wr, c_ap);
        set_secret13(t, &t->rd, t->s_ap);
        t->state = ST_OPEN;
        return;
    }
    case ST12_WAIT_CERT:
        if (type != 11) break;
        certificates(t, b, bl, false);
        transcript_add(t, m, len);
        if (t->state != ST_FAILED) t->state = ST12_WAIT_SKE;
        return;
    case ST12_WAIT_SKE:
        if (type != 12) break;
        server_key_exchange(t, b, bl);
        transcript_add(t, m, len);
        if (t->state != ST_FAILED) t->state = ST12_WAIT_DONE;
        return;
    case ST12_WAIT_DONE:
        if (type != 14) break;
        transcript_add(t, m, len);
        finish_handshake12(t);
        return;
    case ST12_WAIT_FIN:
        if (type != 20) break;
        finished12(t, b, bl);
        if (t->state == ST_FAILED) return;
        transcript_add(t, m, len);
        t->state = ST_OPEN;
        return;
    }
    fail(t, "the handshake went out of order");
}

static void handshake_bytes(struct tls *t, const uint8_t *d, size_t n)
{
    if (t->hslen + n > HS_MAX) { fail(t, "the handshake is too big"); return; }
    memcpy(t->hs + t->hslen, d, n);
    t->hslen += n;
    size_t o = 0;
    while (t->state != ST_FAILED && t->hslen - o >= 4) {
        size_t ml = 4 + get24(t->hs + o + 1);
        if (t->hslen - o < ml) break;
        handshake_message(t, t->hs + o, ml);
        o += ml;
    }
    memmove(t->hs, t->hs + o, t->hslen - o);
    t->hslen -= o;
}

static void records(struct tls *t)
{
    while (t->state != ST_FAILED && t->state != ST_CLOSED && t->inlen >= 5) {
        size_t len = get16(t->inbuf + 3);
        if (len > REC_MAX) { fail(t, "the site sent an oversized record"); return; }
        if (t->inlen < 5 + len) return;
        if (t->state == ST_OPEN && t->applen + len > APP_MAX) return;   /* wait for the reader */
        uint8_t type = t->inbuf[0];
        size_t n = len;
        if (type == 20) {                                /* ChangeCipherSpec */
            if (t->state == ST12_WAIT_CCS) {
                t->rd_on = true;
                t->state = ST12_WAIT_FIN;
            }
        } else {
            int ct = open_record(t, t->inbuf, &n);
            const uint8_t *body = t->inbuf + 5;
            if (ct < 0) { fail(t, "a message from the site didn't decrypt (tampered with?)"); return; }
            if (ct == 21) {
                if (n >= 2 && body[1] == 0) t->state = ST_CLOSED;
                else {
                    static const char *msgs[] = { "the site rejected Kestrel's connection",
                                                  "the site and Kestrel have no cipher in common" };
                    fail(t, n >= 2 && body[1] == 40 ? msgs[1] : n >= 2 && body[1] == 70 ? "the site needs a newer TLS version" : msgs[0]);
                }
            } else if (ct == 22) {
                handshake_bytes(t, body, n);
            } else if (ct == 23) {
                if (t->state != ST_OPEN) { fail(t, "the site sent data too early"); return; }
                memcpy(t->app + t->applen, body, n);
                t->applen += n;
            }
        }
        memmove(t->inbuf, t->inbuf + 5 + len, t->inlen - 5 - len);
        t->inlen -= 5 + len;
    }
}

/* ---- the public interface ---- */
struct tls *tls_new(const char *host, tls_send_fn send, tls_recv_fn recv, void *io, int64_t now)
{
    struct tls *t = crypto_alloc(sizeof *t);
    if (!t) return NULL;
    memset(t, 0, sizeof *t);
    t->transcript = crypto_alloc(HS_MAX);
    t->hs = crypto_alloc(HS_MAX);
    t->inbuf = crypto_alloc(REC_MAX + 5);
    t->out = crypto_alloc(OUT_MAX);
    t->app = crypto_alloc(APP_MAX);
    if (!t->transcript || !t->hs || !t->inbuf || !t->out || !t->app) {
        tls_free(t);
        return NULL;
    }
    size_t i = 0;
    for (; host[i] && i < sizeof t->host - 1; i++) t->host[i] = host[i];
    t->host[i] = 0;
    t->send = send;
    t->recv = recv;
    t->io = io;
    t->now = now;
    t->hash = HASH_SHA256;
    rng_bytes(t->x25519_priv, 32);
    x25519_base(t->x25519_pub, t->x25519_priv);
    do { rng_bytes(t->p256_priv, 32); } while (!ec_keygen(CURVE_P256, t->p256_priv, t->p256_pub));
    t->state = ST_HELLO;
    return t;
}

void tls_free(struct tls *t)
{
    if (!t) return;
    if (t->transcript) crypto_free(t->transcript);
    if (t->hs) crypto_free(t->hs);
    if (t->inbuf) crypto_free(t->inbuf);
    if (t->out) crypto_free(t->out);
    if (t->app) crypto_free(t->app);
    if (t->leaf) crypto_free(t->leaf);
    memset(t, 0, sizeof *t);
    crypto_free(t);
}

static void flush(struct tls *t)
{
    while (t->outlen) {
        int n = t->send(t->io, t->out, (int)t->outlen);
        if (n <= 0) return;
        memmove(t->out, t->out + n, t->outlen - (size_t)n);
        t->outlen -= (size_t)n;
    }
}

int tls_step(struct tls *t)
{
    if (t->state == ST_HELLO) {
        send_client_hello(t);
        t->state = ST_WAIT_SH;
    }
    for (int guard = 0; guard < 64 && t->state != ST_FAILED; guard++) {
        flush(t);
        if (t->state == ST_CLOSED) break;
        size_t room = REC_MAX + 5 - t->inlen;
        int n = room ? t->recv(t->io, t->inbuf + t->inlen, (int)room) : 0;
        if (n < 0) {
            records(t);
            if (t->state != ST_OPEN && t->state != ST_CLOSED && t->state != ST_FAILED)
                fail(t, "the site hung up during the handshake");
            else if (t->state == ST_OPEN && t->inlen < 5)
                t->state = ST_CLOSED;                         /* closed without close_notify */
            break;
        }
        if (n > 0) t->inlen += (size_t)n;
        int before = t->state;
        size_t before_len = t->inlen;
        records(t);
        if (n == 0 && t->state == before && t->inlen == before_len) break;
    }
    flush(t);
    if (t->state == ST_OPEN && !t->info[0]) {
        const char *v = t->version == 0x0304 ? "TLS 1.3" : "TLS 1.2";
        const char *s = suite_name(t->suite);
        size_t o = 0;
        for (size_t i = 0; v[i]; i++) t->info[o++] = v[i];
        t->info[o++] = ',';
        t->info[o++] = ' ';
        for (size_t i = 0; s[i] && o < sizeof t->info - 1; i++) t->info[o++] = s[i];
        t->info[o] = 0;
    }
    switch (t->state) {
    case ST_OPEN: return TLS_OPEN;
    case ST_CLOSED: return TLS_CLOSED;
    case ST_FAILED: return TLS_FAILED;
    default: return TLS_HANDSHAKING;
    }
}

int tls_write(struct tls *t, const void *data, int len)
{
    if (t->state != ST_OPEN || len <= 0) return 0;
    size_t room = OUT_MAX - t->outlen;
    if (room < 64) { flush(t); room = OUT_MAX - t->outlen; }
    if (room < 64) return 0;
    size_t n = (size_t)len < room - 64 ? (size_t)len : room - 64;
    if (n > 16000) n = 16000;
    send_record(t, 23, data, n);
    flush(t);
    return (int)n;
}

int tls_read(struct tls *t, void *buf, int max)
{
    tls_step(t);
    if (t->applen) {
        size_t n = t->applen < (size_t)max ? t->applen : (size_t)max;
        memcpy(buf, t->app, n);
        memmove(t->app, t->app + n, t->applen - n);
        t->applen -= n;
        return (int)n;
    }
    if (t->state == ST_CLOSED || t->state == ST_FAILED) return -1;
    return 0;
}

const char *tls_error(struct tls *t) { return t->error[0] ? t->error : "the secure connection failed"; }
const char *tls_info(struct tls *t) { return t->info; }
