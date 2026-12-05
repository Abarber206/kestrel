/* Kestrel OS - big-number arithmetic for public-key cryptography
 * Numbers are little-endian arrays of 32-bit limbs; modular products use
 * Montgomery multiplication (the CIOS method). Limbs at or above n are
 * always kept zero. */
#include "crypto.h"

static void bn_trim(bignum *a)
{
    while (a->n > 0 && a->d[a->n - 1] == 0) a->n--;
}

static void bn_zero(bignum *a, int limbs)
{
    memset(a->d, 0, sizeof a->d);
    a->n = limbs;
}

void bn_from_bytes(bignum *a, const uint8_t *b, size_t len)
{
    while (len > 0 && *b == 0) { b++; len--; }
    bn_zero(a, 0);
    if (len > BN_MAX * 4) len = BN_MAX * 4;
    for (size_t i = 0; i < len; i++) {
        size_t k = len - 1 - i;                       /* byte k from the end */
        a->d[k / 4] |= (uint32_t)b[i] << ((k % 4) * 8);
    }
    a->n = (int)((len + 3) / 4);
    bn_trim(a);
}

void bn_to_bytes(const bignum *a, uint8_t *b, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        size_t k = len - 1 - i;
        b[i] = k / 4 < BN_MAX ? (uint8_t)(a->d[k / 4] >> ((k % 4) * 8)) : 0;
    }
}

int bn_cmp(const bignum *a, const bignum *b)
{
    int n = a->n > b->n ? a->n : b->n;
    for (int i = n - 1; i >= 0; i--) {
        uint32_t x = i < BN_MAX ? a->d[i] : 0, y = i < BN_MAX ? b->d[i] : 0;
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

bool bn_is_zero(const bignum *a)
{
    for (int i = 0; i < a->n; i++) if (a->d[i]) return false;
    return true;
}

int bn_bits(const bignum *a)
{
    for (int i = a->n - 1; i >= 0; i--)
        if (a->d[i]) return i * 32 + 32 - __builtin_clz(a->d[i]);
    return 0;
}

static uint32_t sub_n(uint32_t *r, const uint32_t *a, const uint32_t *b, int n)
{
    uint32_t borrow = 0;
    for (int i = 0; i < n; i++) {
        uint64_t t = (uint64_t)a[i] - b[i] - borrow;
        r[i] = (uint32_t)t;
        borrow = (uint32_t)(t >> 63);
    }
    return borrow;
}

static uint32_t add_n(uint32_t *r, const uint32_t *a, const uint32_t *b, int n)
{
    uint32_t carry = 0;
    for (int i = 0; i < n; i++) {
        uint64_t t = (uint64_t)a[i] + b[i] + carry;
        r[i] = (uint32_t)t;
        carry = (uint32_t)(t >> 32);
    }
    return carry;
}

/* r = a mod m, bit by bit (only used for occasional reductions) */
void bn_mod(bignum *r, const bignum *a, const bignum *m)
{
    bignum t;
    bn_zero(&t, m->n);
    int bits = bn_bits(a);
    for (int i = bits - 1; i >= 0; i--) {
        uint32_t top = t.d[m->n - 1] >> 31;
        for (int k = m->n - 1; k > 0; k--) t.d[k] = t.d[k] << 1 | t.d[k - 1] >> 31;
        t.d[0] = t.d[0] << 1 | ((a->d[i / 32] >> (i % 32)) & 1);
        bignum mm = *m;
        mm.n = m->n;
        if (top || bn_cmp(&t, &mm) >= 0) sub_n(t.d, t.d, m->d, m->n);
    }
    t.n = m->n;
    *r = t;
}

void mont_init(mont_ctx *c, const bignum *m)
{
    c->m = *m;
    c->n = m->n;
    /* m0inv = -m^-1 mod 2^32, by Newton's method */
    uint32_t x = 1;
    for (int i = 0; i < 5; i++) x *= 2 - m->d[0] * x;
    c->m0inv = (uint32_t)-x;
    /* rr = R^2 mod m, with R = 2^(32n): start from 1 and double 64n times */
    bignum t;
    bn_zero(&t, c->n);
    t.d[0] = 1;
    for (int i = 0; i < 64 * c->n; i++) {
        uint32_t top = t.d[c->n - 1] >> 31;
        for (int k = c->n - 1; k > 0; k--) t.d[k] = t.d[k] << 1 | t.d[k - 1] >> 31;
        t.d[0] <<= 1;
        if (top || bn_cmp(&t, &c->m) >= 0) sub_n(t.d, t.d, c->m.d, c->n);
    }
    c->rr = t;
}

void mont_mul(const mont_ctx *c, bignum *r, const bignum *a, const bignum *b)
{
    int n = c->n;
    uint32_t t[BN_MAX + 2];
    memset(t, 0, sizeof(uint32_t) * (size_t)(n + 2));
    const uint32_t *m = c->m.d;
    for (int i = 0; i < n; i++) {
        uint64_t C = 0, s;
        uint32_t bi = b->d[i];
        for (int j = 0; j < n; j++) {
            s = (uint64_t)t[j] + (uint64_t)a->d[j] * bi + C;
            t[j] = (uint32_t)s;
            C = s >> 32;
        }
        s = (uint64_t)t[n] + C;
        t[n] = (uint32_t)s;
        t[n + 1] = (uint32_t)(s >> 32);
        uint32_t q = t[0] * c->m0inv;
        s = (uint64_t)t[0] + (uint64_t)q * m[0];
        C = s >> 32;
        for (int j = 1; j < n; j++) {
            s = (uint64_t)t[j] + (uint64_t)q * m[j] + C;
            t[j - 1] = (uint32_t)s;
            C = s >> 32;
        }
        s = (uint64_t)t[n] + C;
        t[n - 1] = (uint32_t)s;
        t[n] = t[n + 1] + (uint32_t)(s >> 32);
    }
    bignum out;
    bn_zero(&out, n);
    uint32_t tmp[BN_MAX];
    uint32_t borrow = sub_n(tmp, t, m, n);
    if (t[n] || !borrow) memcpy(out.d, tmp, sizeof(uint32_t) * (size_t)n);
    else memcpy(out.d, t, sizeof(uint32_t) * (size_t)n);
    *r = out;
}

void mont_to(const mont_ctx *c, bignum *r, const bignum *a)
{
    bignum x;
    if (a->n > c->n || (a->n == c->n && bn_cmp(a, &c->m) >= 0)) bn_mod(&x, a, &c->m);
    else { x = *a; for (int i = x.n; i < BN_MAX; i++) x.d[i] = 0; }
    x.n = c->n;
    mont_mul(c, r, &x, &c->rr);
}

void mont_from(const mont_ctx *c, bignum *r, const bignum *a)
{
    bignum one;
    bn_zero(&one, c->n);
    one.d[0] = 1;
    mont_mul(c, r, a, &one);
}

void mont_add(const mont_ctx *c, bignum *r, const bignum *a, const bignum *b)
{
    bignum t;
    bn_zero(&t, c->n);
    uint32_t carry = add_n(t.d, a->d, b->d, c->n);
    uint32_t tmp[BN_MAX];
    uint32_t borrow = sub_n(tmp, t.d, c->m.d, c->n);
    if (carry || !borrow) memcpy(t.d, tmp, sizeof(uint32_t) * (size_t)c->n);
    *r = t;
}

void mont_sub(const mont_ctx *c, bignum *r, const bignum *a, const bignum *b)
{
    bignum t;
    bn_zero(&t, c->n);
    if (sub_n(t.d, a->d, b->d, c->n)) add_n(t.d, t.d, c->m.d, c->n);
    *r = t;
}

void mont_pow(const mont_ctx *c, bignum *r, const bignum *a, const bignum *e)
{
    bignum one, acc;
    bn_zero(&one, 1);
    one.d[0] = 1;
    mont_to(c, &acc, &one);                     /* 1 in Montgomery form */
    int bits = bn_bits(e);
    for (int i = bits - 1; i >= 0; i--) {
        mont_mul(c, &acc, &acc, &acc);
        if ((e->d[i / 32] >> (i % 32)) & 1) mont_mul(c, &acc, &acc, a);
    }
    *r = acc;
}

void bn_modpow(bignum *r, const bignum *a, const bignum *e, const bignum *m)
{
    mont_ctx *c = crypto_alloc(sizeof *c);
    if (!c) { bn_zero(r, 0); return; }
    mont_init(c, m);
    bignum am, res;
    mont_to(c, &am, a);
    mont_pow(c, &res, &am, e);
    mont_from(c, r, &res);
    bn_trim(r);
    crypto_free(c);
}

/* ------------------------------------------------------------------ */
/* X25519 (RFC 7748)                                                   */
/* ------------------------------------------------------------------ */
static mont_ctx f25519;
static bool f25519_ready;

static void cswap(bignum *a, bignum *b, uint32_t bit)
{
    uint32_t mask = (uint32_t)-bit;
    for (int i = 0; i < 8; i++) {
        uint32_t t = mask & (a->d[i] ^ b->d[i]);
        a->d[i] ^= t;
        b->d[i] ^= t;
    }
}

void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32])
{
    const mont_ctx *c = &f25519;
    if (!f25519_ready) {
        uint8_t p[32];
        memset(p, 0xff, 32);
        p[0] = 0x7f;
        p[31] = 0xed;                            /* 2^255 - 19, big-endian */
        bignum m;
        bn_from_bytes(&m, p, 32);
        mont_init(&f25519, &m);
        f25519_ready = true;
    }
    uint8_t k[32], ub[32];
    memcpy(k, scalar, 32);
    k[0] &= 248;
    k[31] &= 127;
    k[31] |= 64;
    for (int i = 0; i < 32; i++) ub[i] = point[31 - i];   /* little-endian to big-endian */
    ub[0] &= 127;
    bignum u, x1, x2, z2, x3, z3, one, a24, A, AA, B, BB, E, C, D, DA, CB, t;
    bn_from_bytes(&u, ub, 32);
    mont_to(c, &x1, &u);
    bn_zero(&one, 1);
    one.d[0] = 1;
    mont_to(c, &x2, &one);
    bn_zero(&z2, 8);
    x3 = x1;
    z3 = x2;
    bignum a24n;
    bn_zero(&a24n, 1);
    a24n.d[0] = 121665;
    mont_to(c, &a24, &a24n);
    uint32_t swap = 0;
    for (int i = 254; i >= 0; i--) {
        uint32_t bit = (k[i / 8] >> (i % 8)) & 1;
        swap ^= bit;
        cswap(&x2, &x3, swap);
        cswap(&z2, &z3, swap);
        swap = bit;
        mont_add(c, &A, &x2, &z2);
        mont_mul(c, &AA, &A, &A);
        mont_sub(c, &B, &x2, &z2);
        mont_mul(c, &BB, &B, &B);
        mont_sub(c, &E, &AA, &BB);
        mont_add(c, &C, &x3, &z3);
        mont_sub(c, &D, &x3, &z3);
        mont_mul(c, &DA, &D, &A);
        mont_mul(c, &CB, &C, &B);
        mont_add(c, &t, &DA, &CB);
        mont_mul(c, &x3, &t, &t);
        mont_sub(c, &t, &DA, &CB);
        mont_mul(c, &t, &t, &t);
        mont_mul(c, &z3, &x1, &t);
        mont_mul(c, &x2, &AA, &BB);
        mont_mul(c, &t, &a24, &E);
        mont_add(c, &t, &AA, &t);
        mont_mul(c, &z2, &E, &t);
    }
    cswap(&x2, &x3, swap);
    cswap(&z2, &z3, swap);
    /* x2 / z2, with z2^(p-2) */
    bignum pm2 = c->m;
    pm2.d[0] -= 2;
    mont_pow(c, &t, &z2, &pm2);
    mont_mul(c, &t, &x2, &t);
    mont_from(c, &t, &t);
    uint8_t be[32];
    bn_to_bytes(&t, be, 32);
    for (int i = 0; i < 32; i++) out[i] = be[31 - i];
}

void x25519_base(uint8_t out[32], const uint8_t scalar[32])
{
    uint8_t nine[32] = { 9 };
    x25519(out, scalar, nine);
}

/* ------------------------------------------------------------------ */
/* NIST P-256 and P-384 (y^2 = x^3 - 3x + b)                           */
/* ------------------------------------------------------------------ */
struct curve {
    int size;
    mont_ctx p, n;
    bignum b, gx, gy;                            /* b, G in Montgomery form (mod p) */
    bool ready;
};
static struct curve curves[3];

static const char *const params[3][5] = {
    { 0 },
    { "ffffffff00000001000000000000000000000000ffffffffffffffffffffffff",
      "5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b",
      "6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296",
      "4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5",
      "ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551" },
    { "fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffeffffffff0000000000000000ffffffff",
      "b3312fa7e23ee7e4988e056be3f82d19181d9c6efe8141120314088f5013875ac656398d8a2ed19d2a85c8edd3ec2aef",
      "aa87ca22be8b05378eb1c71ef320ad746e1d3b628ba79b9859f741e082542a385502f25dbf55296c3a545e3872760ab7",
      "3617de4a96262c6f5d9e98bf9292dc29f8f41dbd289a147ce9da3113b5f0b8c00a60b1ce1d7e819d7a431d7c90ea0e5f",
      "ffffffffffffffffffffffffffffffffffffffffffffffffc7634d81f4372ddf581a0db248b0a77aecec196accc52973" },
};

static void from_hex(bignum *a, const char *h)
{
    uint8_t b[64];
    size_t n = 0;
    while (h[0] && h[1] && n < 64) {
        int hi = h[0] <= '9' ? h[0] - '0' : h[0] - 'a' + 10, lo = h[1] <= '9' ? h[1] - '0' : h[1] - 'a' + 10;
        b[n++] = (uint8_t)(hi << 4 | lo);
        h += 2;
    }
    bn_from_bytes(a, b, n);
}

int ec_size(int curve) { return curve == CURVE_P384 ? 48 : 32; }

static struct curve *get_curve(int id)
{
    if (id != CURVE_P256 && id != CURVE_P384) return NULL;
    struct curve *c = &curves[id];
    if (!c->ready) {
        bignum p, n, t;
        c->size = ec_size(id);
        from_hex(&p, params[id][0]);
        from_hex(&n, params[id][4]);
        mont_init(&c->p, &p);
        mont_init(&c->n, &n);
        from_hex(&t, params[id][1]); mont_to(&c->p, &c->b, &t);
        from_hex(&t, params[id][2]); mont_to(&c->p, &c->gx, &t);
        from_hex(&t, params[id][3]); mont_to(&c->p, &c->gy, &t);
        c->ready = true;
    }
    return c;
}

struct jpt { bignum x, y, z; bool inf; };

static void pt_double(const struct curve *c, struct jpt *r, const struct jpt *a)
{
    const mont_ctx *m = &c->p;
    if (a->inf || bn_is_zero(&a->y)) { r->inf = true; return; }
    bignum delta, gamma, beta, alpha, t1, t2, x3, y3, z3;
    mont_mul(m, &delta, &a->z, &a->z);
    mont_mul(m, &gamma, &a->y, &a->y);
    mont_mul(m, &beta, &a->x, &gamma);
    mont_sub(m, &t1, &a->x, &delta);
    mont_add(m, &t2, &a->x, &delta);
    mont_mul(m, &alpha, &t1, &t2);
    mont_add(m, &t1, &alpha, &alpha);
    mont_add(m, &alpha, &t1, &alpha);             /* alpha = 3 (x - d)(x + d) */
    mont_mul(m, &x3, &alpha, &alpha);
    mont_add(m, &t1, &beta, &beta);               /* 2 beta */
    mont_add(m, &t1, &t1, &t1);                   /* 4 beta */
    mont_add(m, &t2, &t1, &t1);                   /* 8 beta */
    mont_sub(m, &x3, &x3, &t2);
    mont_add(m, &t2, &a->y, &a->z);
    mont_mul(m, &z3, &t2, &t2);
    mont_sub(m, &z3, &z3, &gamma);
    mont_sub(m, &z3, &z3, &delta);
    mont_sub(m, &t1, &t1, &x3);                   /* 4 beta - x3 */
    mont_mul(m, &y3, &alpha, &t1);
    mont_mul(m, &t2, &gamma, &gamma);
    mont_add(m, &t2, &t2, &t2);
    mont_add(m, &t2, &t2, &t2);
    mont_add(m, &t2, &t2, &t2);                   /* 8 gamma^2 */
    mont_sub(m, &y3, &y3, &t2);
    r->x = x3; r->y = y3; r->z = z3;
    r->inf = false;
}

static void pt_add(const struct curve *c, struct jpt *r, const struct jpt *a, const struct jpt *b)
{
    const mont_ctx *m = &c->p;
    if (a->inf) { *r = *b; return; }
    if (b->inf) { *r = *a; return; }
    bignum z1z1, z2z2, u1, u2, s1, s2, h, rr, hh, hhh, v, t, x3, y3, z3;
    mont_mul(m, &z1z1, &a->z, &a->z);
    mont_mul(m, &z2z2, &b->z, &b->z);
    mont_mul(m, &u1, &a->x, &z2z2);
    mont_mul(m, &u2, &b->x, &z1z1);
    mont_mul(m, &t, &b->z, &z2z2);
    mont_mul(m, &s1, &a->y, &t);
    mont_mul(m, &t, &a->z, &z1z1);
    mont_mul(m, &s2, &b->y, &t);
    mont_sub(m, &h, &u2, &u1);
    mont_sub(m, &rr, &s2, &s1);
    if (bn_is_zero(&h)) {
        if (bn_is_zero(&rr)) { pt_double(c, r, a); return; }
        r->inf = true;
        return;
    }
    mont_mul(m, &hh, &h, &h);
    mont_mul(m, &hhh, &h, &hh);
    mont_mul(m, &v, &u1, &hh);
    mont_mul(m, &x3, &rr, &rr);
    mont_sub(m, &x3, &x3, &hhh);
    mont_sub(m, &x3, &x3, &v);
    mont_sub(m, &x3, &x3, &v);
    mont_sub(m, &t, &v, &x3);
    mont_mul(m, &y3, &rr, &t);
    mont_mul(m, &t, &s1, &hhh);
    mont_sub(m, &y3, &y3, &t);
    mont_mul(m, &t, &a->z, &b->z);
    mont_mul(m, &z3, &t, &h);
    r->x = x3; r->y = y3; r->z = z3;
    r->inf = false;
}

/* r = k1*P1 + k2*P2 (k2 may be NULL), plain bit-by-bit */
static void pt_mul2(const struct curve *c, struct jpt *r, const bignum *k1, const struct jpt *p1,
                    const bignum *k2, const struct jpt *p2)
{
    struct jpt acc, sum;
    acc.inf = true;
    if (k2) pt_add(c, &sum, p1, p2);
    int bits = bn_bits(k1);
    if (k2 && bn_bits(k2) > bits) bits = bn_bits(k2);
    for (int i = bits - 1; i >= 0; i--) {
        pt_double(c, &acc, &acc);
        int b1 = (k1->d[i / 32] >> (i % 32)) & 1, b2 = k2 ? (k2->d[i / 32] >> (i % 32)) & 1 : 0;
        if (b1 && b2) pt_add(c, &acc, &acc, &sum);
        else if (b1) pt_add(c, &acc, &acc, p1);
        else if (b2) pt_add(c, &acc, &acc, p2);
    }
    *r = acc;
}

static void to_affine(const struct curve *c, const struct jpt *a, bignum *x, bignum *y)
{
    const mont_ctx *m = &c->p;
    bignum zi, zi2, zi3, e = m->m;
    e.d[0] -= 2;
    mont_pow(m, &zi, &a->z, &e);
    mont_mul(m, &zi2, &zi, &zi);
    mont_mul(m, &zi3, &zi2, &zi);
    mont_mul(m, x, &a->x, &zi2);
    if (y) mont_mul(m, y, &a->y, &zi3);
}

/* parse 04||X||Y into a Jacobian point (Montgomery form) and check it's on the curve */
static bool load_point(const struct curve *c, const uint8_t *pub, size_t len, struct jpt *pt)
{
    int s = c->size;
    if (len != (size_t)(1 + 2 * s) || pub[0] != 4) return false;
    bignum x, y, one;
    bn_from_bytes(&x, pub + 1, (size_t)s);
    bn_from_bytes(&y, pub + 1 + s, (size_t)s);
    if (bn_cmp(&x, &c->p.m) >= 0 || bn_cmp(&y, &c->p.m) >= 0) return false;
    mont_to(&c->p, &pt->x, &x);
    mont_to(&c->p, &pt->y, &y);
    bn_zero(&one, 1);
    one.d[0] = 1;
    mont_to(&c->p, &pt->z, &one);
    pt->inf = false;
    bignum lhs, rhs, t;
    mont_mul(&c->p, &lhs, &pt->y, &pt->y);
    mont_mul(&c->p, &t, &pt->x, &pt->x);
    mont_mul(&c->p, &rhs, &t, &pt->x);
    mont_sub(&c->p, &rhs, &rhs, &pt->x);
    mont_sub(&c->p, &rhs, &rhs, &pt->x);
    mont_sub(&c->p, &rhs, &rhs, &pt->x);
    mont_add(&c->p, &rhs, &rhs, &c->b);
    return bn_cmp(&lhs, &rhs) == 0;
}

static void store_point(const struct curve *c, const struct jpt *p, uint8_t *out)
{
    bignum x, y;
    to_affine(c, p, &x, &y);
    mont_from(&c->p, &x, &x);
    mont_from(&c->p, &y, &y);
    out[0] = 4;
    bn_to_bytes(&x, out + 1, (size_t)c->size);
    bn_to_bytes(&y, out + 1 + c->size, (size_t)c->size);
}

static void base_point(const struct curve *c, struct jpt *g)
{
    bignum one;
    g->x = c->gx;
    g->y = c->gy;
    bn_zero(&one, 1);
    one.d[0] = 1;
    mont_to(&c->p, &g->z, &one);
    g->inf = false;
}

bool ec_keygen(int curve, const uint8_t *priv, uint8_t *pub)
{
    struct curve *c = get_curve(curve);
    if (!c) return false;
    bignum k;
    bn_from_bytes(&k, priv, (size_t)c->size);
    if (bn_is_zero(&k) || bn_cmp(&k, &c->n.m) >= 0) return false;
    struct jpt g, r;
    base_point(c, &g);
    pt_mul2(c, &r, &k, &g, NULL, NULL);
    store_point(c, &r, pub);
    return true;
}

bool ec_ecdh(int curve, const uint8_t *priv, const uint8_t *peer_pub, size_t peer_len, uint8_t *shared)
{
    struct curve *c = get_curve(curve);
    if (!c) return false;
    struct jpt q, r;
    if (!load_point(c, peer_pub, peer_len, &q)) return false;
    bignum k, x;
    bn_from_bytes(&k, priv, (size_t)c->size);
    pt_mul2(c, &r, &k, &q, NULL, NULL);
    if (r.inf) return false;
    to_affine(c, &r, &x, NULL);
    mont_from(&c->p, &x, &x);
    bn_to_bytes(&x, shared, (size_t)c->size);
    return true;
}

/* read a DER INTEGER; returns the bytes without leading zeros */
static bool der_int(const uint8_t **p, const uint8_t *end, const uint8_t **v, size_t *len)
{
    if (end - *p < 2 || (*p)[0] != 0x02) return false;
    size_t l = (*p)[1];
    const uint8_t *q = *p + 2;
    if (l & 0x80) {
        int nb = (int)(l & 0x7f);
        if (nb > 2 || end - q < nb) return false;
        l = 0;
        for (int i = 0; i < nb; i++) l = l << 8 | *q++;
    }
    if ((size_t)(end - q) < l) return false;
    *v = q;
    *len = l;
    *p = q + l;
    return true;
}

bool ecdsa_verify(int curve, const uint8_t *pub, size_t publen, const uint8_t *hash, size_t hlen,
                  const uint8_t *sig, size_t siglen)
{
    struct curve *c = get_curve(curve);
    if (!c) return false;
    const uint8_t *p = sig, *end = sig + siglen, *rv, *sv;
    size_t rl, sl;
    if (siglen < 8 || p[0] != 0x30) return false;
    p += (p[1] & 0x80) ? 2 + (p[1] & 0x7f) : 2;
    if (!der_int(&p, end, &rv, &rl) || !der_int(&p, end, &sv, &sl)) return false;
    bignum r, s, e;
    bn_from_bytes(&r, rv, rl);
    bn_from_bytes(&s, sv, sl);
    if (bn_is_zero(&r) || bn_is_zero(&s) || bn_cmp(&r, &c->n.m) >= 0 || bn_cmp(&s, &c->n.m) >= 0) return false;
    bn_from_bytes(&e, hash, hlen > (size_t)c->size ? (size_t)c->size : hlen);
    struct jpt q, g, x;
    if (!load_point(c, pub, publen, &q)) return false;
    base_point(c, &g);
    const mont_ctx *n = &c->n;
    bignum sm, w, em, rm, u1, u2, nm2 = n->m;
    nm2.d[0] -= 2;
    mont_to(n, &sm, &s);
    mont_pow(n, &w, &sm, &nm2);                   /* w = 1/s */
    mont_to(n, &em, &e);
    mont_to(n, &rm, &r);
    mont_mul(n, &u1, &em, &w);
    mont_mul(n, &u2, &rm, &w);
    mont_from(n, &u1, &u1);
    mont_from(n, &u2, &u2);
    pt_mul2(c, &x, &u1, &g, &u2, &q);
    if (x.inf) return false;
    bignum ax, v;
    to_affine(c, &x, &ax, NULL);
    mont_from(&c->p, &ax, &ax);
    ax.n = c->p.n;
    bn_mod(&v, &ax, &n->m);
    v.n = n->n;
    bignum rr = r;
    for (int i = rr.n; i < BN_MAX; i++) rr.d[i] = 0;
    rr.n = n->n;
    return bn_cmp(&v, &rr) == 0;
}

/* ------------------------------------------------------------------ */
/* RSA signatures (RFC 8017)                                           */
/* ------------------------------------------------------------------ */
static bool rsa_public(const uint8_t *n, size_t nlen, const uint8_t *e, size_t elen,
                       const uint8_t *sig, size_t siglen, uint8_t *em, size_t *k)
{
    while (nlen && *n == 0) { n++; nlen--; }
    if (nlen < 128 || nlen > 512 || siglen > nlen + 1) return false;    /* 1024 to 4096 bits */
    bignum *bn = crypto_alloc(sizeof(bignum) * 4);
    if (!bn) return false;
    bignum *N = &bn[0], *E = &bn[1], *S = &bn[2], *M = &bn[3];
    bn_from_bytes(N, n, nlen);
    bn_from_bytes(E, e, elen);
    bn_from_bytes(S, sig, siglen);
    bool ok = (N->d[0] & 1) && bn_cmp(S, N) < 0;
    if (ok) {
        bn_modpow(M, S, E, N);
        bn_to_bytes(M, em, nlen);
        *k = nlen;
    }
    crypto_free(bn);
    return ok;
}

bool rsa_verify_pkcs1(const uint8_t *n, size_t nlen, const uint8_t *e, size_t elen, int hash_alg,
                      const uint8_t *hash, const uint8_t *sig, size_t siglen)
{
    static const uint8_t p256[] = { 0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20 };
    static const uint8_t p384[] = { 0x30, 0x41, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x02, 0x05, 0x00, 0x04, 0x30 };
    static const uint8_t p512[] = { 0x30, 0x51, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x03, 0x05, 0x00, 0x04, 0x40 };
    const uint8_t *prefix = hash_alg == HASH_SHA384 ? p384 : hash_alg == HASH_SHA512 ? p512 : p256;
    size_t hl = (size_t)hash_len(hash_alg), k;
    uint8_t em[512], want[512];
    if (!rsa_public(n, nlen, e, elen, sig, siglen, em, &k)) return false;
    size_t tlen = sizeof p256 + hl;
    if (k < tlen + 11) return false;
    want[0] = 0;
    want[1] = 1;
    memset(want + 2, 0xff, k - tlen - 3);
    want[k - tlen - 1] = 0;
    memcpy(want + k - tlen, prefix, sizeof p256);
    memcpy(want + k - hl, hash, hl);
    return memcmp(em, want, k) == 0;
}

static void mgf1(int alg, const uint8_t *seed, size_t slen, uint8_t *mask, size_t mlen)
{
    uint8_t buf[64 + 4], out[64];
    size_t hl = (size_t)hash_len(alg), done = 0;
    memcpy(buf, seed, slen);
    for (uint32_t ctr = 0; done < mlen; ctr++) {
        buf[slen] = (uint8_t)(ctr >> 24); buf[slen + 1] = (uint8_t)(ctr >> 16);
        buf[slen + 2] = (uint8_t)(ctr >> 8); buf[slen + 3] = (uint8_t)ctr;
        hash_once(alg, buf, slen + 4, out);
        size_t n = mlen - done < hl ? mlen - done : hl;
        memcpy(mask + done, out, n);
        done += n;
    }
}

bool rsa_verify_pss(const uint8_t *n, size_t nlen, const uint8_t *e, size_t elen, int hash_alg,
                    const uint8_t *hash, const uint8_t *sig, size_t siglen)
{
    uint8_t em_full[512], db[512], mp[8 + 64 + 512], h2[64];
    size_t k, hl = (size_t)hash_len(hash_alg);
    if (!rsa_public(n, nlen, e, elen, sig, siglen, em_full, &k)) return false;
    while (nlen && *n == 0) { n++; nlen--; }
    bignum N;
    bn_from_bytes(&N, n, nlen);
    int mod_bits = bn_bits(&N), em_bits = mod_bits - 1;
    size_t em_len = (size_t)(em_bits + 7) / 8;
    const uint8_t *em = em_full + (k - em_len);
    if (k > em_len && em_full[0] != 0) return false;
    if (em_len < hl + 2 || em[em_len - 1] != 0xbc) return false;
    size_t dblen = em_len - hl - 1;
    const uint8_t *H = em + dblen;
    int top_bits = (int)(8 * em_len) - em_bits;
    if (top_bits && (em[0] >> (8 - top_bits))) return false;
    mgf1(hash_alg, H, hl, db, dblen);
    for (size_t i = 0; i < dblen; i++) db[i] ^= em[i];
    if (top_bits) db[0] &= (uint8_t)(0xff >> top_bits);
    size_t i = 0;
    while (i < dblen && db[i] == 0) i++;
    if (i == dblen || db[i] != 1) return false;
    size_t salt_len = dblen - i - 1;
    memset(mp, 0, 8);
    memcpy(mp + 8, hash, hl);
    memcpy(mp + 8 + hl, db + i + 1, salt_len);
    hash_once(hash_alg, mp, 8 + hl + salt_len, h2);
    return memcmp(h2, H, hl) == 0;
}
