/* Kestrel OS - AES (FIPS 197) and GCM mode (NIST SP 800-38D)
 * GHASH uses Shoup's 4-bit tables, the method mbed TLS uses. */
#include "crypto.h"

static const uint8_t sbox[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
};

/* T-table for fast rounds: te[x] = (2s, s, s, 3s) as a big-endian column */
static uint32_t te[256];
static bool tables;

static uint8_t xt(uint8_t x) { return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }
static uint32_t rotr8(uint32_t x) { return (x >> 8) | (x << 24); }

static void make_tables(void)
{
    for (int i = 0; i < 256; i++) {
        uint8_t s = sbox[i], s2 = xt(s), s3 = (uint8_t)(s2 ^ s);
        te[i] = (uint32_t)s2 << 24 | (uint32_t)s << 16 | (uint32_t)s << 8 | s3;
    }
    tables = true;
}

void aes_setkey(aes_ctx *c, const uint8_t *key, int keylen)
{
    if (!tables) make_tables();
    int nk = keylen / 4;
    c->rounds = nk + 6;
    int total = 4 * (c->rounds + 1);
    for (int i = 0; i < nk; i++)
        c->rk[i] = (uint32_t)key[i * 4] << 24 | (uint32_t)key[i * 4 + 1] << 16 | (uint32_t)key[i * 4 + 2] << 8 | key[i * 4 + 3];
    uint8_t rcon = 1;
    for (int i = nk; i < total; i++) {
        uint32_t t = c->rk[i - 1];
        if (i % nk == 0) {
            t = (uint32_t)sbox[(t >> 16) & 255] << 24 | (uint32_t)sbox[(t >> 8) & 255] << 16 |
                (uint32_t)sbox[t & 255] << 8 | sbox[t >> 24];
            t ^= (uint32_t)rcon << 24;
            rcon = xt(rcon);
        } else if (nk > 6 && i % nk == 4) {
            t = (uint32_t)sbox[t >> 24] << 24 | (uint32_t)sbox[(t >> 16) & 255] << 16 |
                (uint32_t)sbox[(t >> 8) & 255] << 8 | sbox[t & 255];
        }
        c->rk[i] = c->rk[i - nk] ^ t;
    }
}

void aes_encrypt(const aes_ctx *c, const uint8_t in[16], uint8_t out[16])
{
    uint32_t s[4], t[4];
    const uint32_t *rk = c->rk;
    for (int i = 0; i < 4; i++)
        s[i] = ((uint32_t)in[i * 4] << 24 | (uint32_t)in[i * 4 + 1] << 16 | (uint32_t)in[i * 4 + 2] << 8 | in[i * 4 + 3]) ^ rk[i];
    for (int r = 1; r < c->rounds; r++) {
        rk += 4;
        for (int i = 0; i < 4; i++)
            t[i] = te[s[i] >> 24] ^ rotr8(te[(s[(i + 1) & 3] >> 16) & 255]) ^
                   rotr8(rotr8(te[(s[(i + 2) & 3] >> 8) & 255])) ^ rotr8(rotr8(rotr8(te[s[(i + 3) & 3] & 255]))) ^ rk[i];
        memcpy(s, t, sizeof s);
    }
    rk += 4;
    for (int i = 0; i < 4; i++) {
        uint32_t v = (uint32_t)sbox[s[i] >> 24] << 24 | (uint32_t)sbox[(s[(i + 1) & 3] >> 16) & 255] << 16 |
                     (uint32_t)sbox[(s[(i + 2) & 3] >> 8) & 255] << 8 | sbox[s[(i + 3) & 3] & 255];
        v ^= rk[i];
        out[i * 4] = (uint8_t)(v >> 24); out[i * 4 + 1] = (uint8_t)(v >> 16);
        out[i * 4 + 2] = (uint8_t)(v >> 8); out[i * 4 + 3] = (uint8_t)v;
    }
}

/* ---- GCM ---- */
static uint64_t be64(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = v << 8 | p[i];
    return v;
}

static void put_be64(uint64_t v, uint8_t *p)
{
    for (int i = 7; i >= 0; i--) { p[i] = (uint8_t)v; v >>= 8; }
}

void gcm_setkey(gcm_ctx *g, const uint8_t *key, int keylen)
{
    uint8_t zero[16] = { 0 };
    aes_setkey(&g->aes, key, keylen);
    aes_encrypt(&g->aes, zero, g->h);
    uint64_t hi = be64(g->h), lo = be64(g->h + 8);
    uint64_t (*t)[2] = g->htab;                   /* t[i][0] = low half, t[i][1] = high half */
    t[8][0] = lo;
    t[8][1] = hi;
    t[0][0] = t[0][1] = 0;
    for (int i = 4; i > 0; i >>= 1) {
        uint32_t T = (uint32_t)(lo & 1) * 0xe1000000u;
        lo = (hi << 63) | (lo >> 1);
        hi = (hi >> 1) ^ ((uint64_t)T << 32);
        t[i][0] = lo;
        t[i][1] = hi;
    }
    for (int i = 2; i <= 8; i *= 2) {
        uint64_t vl = t[i][0], vh = t[i][1];
        for (int j = 1; j < i; j++) {
            t[i + j][0] = vl ^ t[j][0];
            t[i + j][1] = vh ^ t[j][1];
        }
    }
}

static const uint64_t last4[16] = {
    0x0000, 0x1c20, 0x3840, 0x2460, 0x7080, 0x6ca0, 0x48c0, 0x54e0,
    0xe100, 0xfd20, 0xd940, 0xc560, 0x9180, 0x8da0, 0xa9c0, 0xb5e0,
};

static void gmul(const gcm_ctx *g, uint8_t x[16])
{
    const uint64_t (*t)[2] = (const uint64_t (*)[2])g->htab;
    uint8_t lo = x[15] & 15, hi, rem;
    uint64_t zl = t[lo][0], zh = t[lo][1];
    for (int i = 15; i >= 0; i--) {
        lo = x[i] & 15;
        hi = (x[i] >> 4) & 15;
        if (i != 15) {
            rem = (uint8_t)(zl & 15);
            zl = (zh << 60) | (zl >> 4);
            zh = (zh >> 4) ^ (last4[rem] << 48);
            zh ^= t[lo][1];
            zl ^= t[lo][0];
        }
        rem = (uint8_t)(zl & 15);
        zl = (zh << 60) | (zl >> 4);
        zh = (zh >> 4) ^ (last4[rem] << 48);
        zh ^= t[hi][1];
        zl ^= t[hi][0];
    }
    put_be64(zh, x);
    put_be64(zl, x + 8);
}

static void ghash_data(const gcm_ctx *g, uint8_t y[16], const uint8_t *data, size_t len)
{
    while (len) {
        size_t n = len < 16 ? len : 16;
        for (size_t i = 0; i < n; i++) y[i] ^= data[i];
        gmul(g, y);
        data += n;
        len -= n;
    }
}

static void gcm_crypt(gcm_ctx *g, const uint8_t iv[12], uint8_t *data, size_t len)
{
    uint8_t ctr[16], ks[16];
    memcpy(ctr, iv, 12);
    uint32_t n = 2;
    for (size_t off = 0; off < len; off += 16, n++) {
        ctr[12] = (uint8_t)(n >> 24); ctr[13] = (uint8_t)(n >> 16); ctr[14] = (uint8_t)(n >> 8); ctr[15] = (uint8_t)n;
        aes_encrypt(&g->aes, ctr, ks);
        size_t m = len - off < 16 ? len - off : 16;
        for (size_t i = 0; i < m; i++) data[off + i] ^= ks[i];
    }
}

static void gcm_tag(gcm_ctx *g, const uint8_t iv[12], const uint8_t *aad, size_t alen,
                    const uint8_t *ct, size_t len, uint8_t tag[16])
{
    uint8_t y[16] = { 0 }, lens[16], j0[16];
    ghash_data(g, y, aad, alen);
    ghash_data(g, y, ct, len);
    put_be64((uint64_t)alen * 8, lens);
    put_be64((uint64_t)len * 8, lens + 8);
    ghash_data(g, y, lens, 16);
    memcpy(j0, iv, 12);
    j0[12] = j0[13] = j0[14] = 0;
    j0[15] = 1;
    aes_encrypt(&g->aes, j0, tag);
    for (int i = 0; i < 16; i++) tag[i] ^= y[i];
}

void gcm_encrypt(gcm_ctx *g, const uint8_t iv[12], const uint8_t *aad, size_t alen, uint8_t *data, size_t len, uint8_t tag[16])
{
    gcm_crypt(g, iv, data, len);
    gcm_tag(g, iv, aad, alen, data, len, tag);
}

bool gcm_decrypt(gcm_ctx *g, const uint8_t iv[12], const uint8_t *aad, size_t alen, uint8_t *data, size_t len, const uint8_t tag[16])
{
    uint8_t t[16], diff = 0;
    gcm_tag(g, iv, aad, alen, data, len, t);
    for (int i = 0; i < 16; i++) diff |= (uint8_t)(t[i] ^ tag[i]);
    if (diff) return false;
    gcm_crypt(g, iv, data, len);
    return true;
}
