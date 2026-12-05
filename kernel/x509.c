/* Kestrel OS - X.509 certificates (RFC 5280), just enough to check a
 * server's certificate chain: parse the DER, check names, dates and
 * signatures, and find a trusted root (Mozilla's list, on the disk). */
#include "crypto.h"

/* ---- DER ---- */
static bool der(const uint8_t **p, const uint8_t *end, uint8_t *tag, const uint8_t **val, size_t *len)
{
    const uint8_t *q = *p;
    if (end - q < 2) return false;
    *tag = *q++;
    size_t l = *q++;
    if (l & 0x80) {
        int nb = (int)(l & 0x7f);
        if (nb < 1 || nb > 3 || end - q < nb) return false;
        l = 0;
        for (int i = 0; i < nb; i++) l = l << 8 | *q++;
    }
    if ((size_t)(end - q) < l) return false;
    *val = q;
    *len = l;
    *p = q + l;
    return true;
}

static bool expect(const uint8_t **p, const uint8_t *end, uint8_t want, const uint8_t **val, size_t *len)
{
    uint8_t tag;
    return der(p, end, &tag, val, len) && tag == want;
}

static bool oid_is(const uint8_t *v, size_t len, const uint8_t *oid, size_t olen)
{
    return len == olen && memcmp(v, oid, olen) == 0;
}

static const uint8_t OID_RSA[] = { 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01 };
static const uint8_t OID_RSA_SHA256[] = { 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0b };
static const uint8_t OID_RSA_SHA384[] = { 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0c };
static const uint8_t OID_RSA_SHA512[] = { 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0d };
static const uint8_t OID_RSA_PSS[] = { 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0a };
static const uint8_t OID_EC[] = { 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x02, 0x01 };
static const uint8_t OID_P256[] = { 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07 };
static const uint8_t OID_P384[] = { 0x2b, 0x81, 0x04, 0x00, 0x22 };
static const uint8_t OID_ECDSA_SHA256[] = { 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x02 };
static const uint8_t OID_ECDSA_SHA384[] = { 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x03 };
static const uint8_t OID_ECDSA_SHA512[] = { 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x04 };
static const uint8_t OID_SHA256[] = { 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01 };
static const uint8_t OID_SHA384[] = { 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x02 };
static const uint8_t OID_SHA512[] = { 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x03 };
static const uint8_t OID_SAN[] = { 0x55, 0x1d, 0x11 };
static const uint8_t OID_BASIC[] = { 0x55, 0x1d, 0x13 };
static const uint8_t OID_CN[] = { 0x55, 0x04, 0x03 };

int64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + doe - 719468;
}

static bool parse_time(uint8_t tag, const uint8_t *v, size_t len, int64_t *out)
{
    int y, i = 0;
    int dg[14];
    size_t nd = tag == 0x17 ? 12 : 14;
    if (len < nd) return false;
    for (size_t k = 0; k < nd; k++) {
        if (v[k] < '0' || v[k] > '9') return false;
        dg[k] = v[k] - '0';
    }
    if (tag == 0x17) {
        y = dg[0] * 10 + dg[1];
        y += y < 50 ? 2000 : 1900;
        i = 2;
    } else {
        y = dg[0] * 1000 + dg[1] * 100 + dg[2] * 10 + dg[3];
        i = 4;
    }
    int mo = dg[i] * 10 + dg[i + 1], d = dg[i + 2] * 10 + dg[i + 3];
    int h = dg[i + 4] * 10 + dg[i + 5], mi = dg[i + 6] * 10 + dg[i + 7], s = dg[i + 8] * 10 + dg[i + 9];
    *out = days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s;
    return true;
}

/* algorithm identifier -> hash and key kind (pss for RSASSA-PSS) */
static bool sig_alg(const uint8_t *v, size_t len, int *hash, int *key, bool *pss)
{
    const uint8_t *p = v, *end = v + len, *oid;
    size_t ol;
    *pss = false;
    if (!expect(&p, end, 0x06, &oid, &ol)) return false;
    if (oid_is(oid, ol, OID_RSA_SHA256, sizeof OID_RSA_SHA256)) { *hash = HASH_SHA256; *key = KEY_RSA; }
    else if (oid_is(oid, ol, OID_RSA_SHA384, sizeof OID_RSA_SHA384)) { *hash = HASH_SHA384; *key = KEY_RSA; }
    else if (oid_is(oid, ol, OID_RSA_SHA512, sizeof OID_RSA_SHA512)) { *hash = HASH_SHA512; *key = KEY_RSA; }
    else if (oid_is(oid, ol, OID_ECDSA_SHA256, sizeof OID_ECDSA_SHA256)) { *hash = HASH_SHA256; *key = KEY_EC; }
    else if (oid_is(oid, ol, OID_ECDSA_SHA384, sizeof OID_ECDSA_SHA384)) { *hash = HASH_SHA384; *key = KEY_EC; }
    else if (oid_is(oid, ol, OID_ECDSA_SHA512, sizeof OID_ECDSA_SHA512)) { *hash = HASH_SHA512; *key = KEY_EC; }
    else if (oid_is(oid, ol, OID_RSA_PSS, sizeof OID_RSA_PSS)) {
        /* parameters: [0] hashAlgorithm; default SHA-1 isn't accepted */
        *key = KEY_RSA;
        *pss = true;
        *hash = 0;
        const uint8_t *seq, *a0, *h, *hoid;
        size_t sl, a0l, hl, hol;
        if (expect(&p, end, 0x30, &seq, &sl)) {
            const uint8_t *q = seq;
            if (expect(&q, seq + sl, 0xa0, &a0, &a0l)) {
                const uint8_t *r = a0;
                if (expect(&r, a0 + a0l, 0x30, &h, &hl)) {
                    const uint8_t *s = h;
                    if (expect(&s, h + hl, 0x06, &hoid, &hol)) {
                        if (oid_is(hoid, hol, OID_SHA256, sizeof OID_SHA256)) *hash = HASH_SHA256;
                        if (oid_is(hoid, hol, OID_SHA384, sizeof OID_SHA384)) *hash = HASH_SHA384;
                        if (oid_is(hoid, hol, OID_SHA512, sizeof OID_SHA512)) *hash = HASH_SHA512;
                    }
                }
            }
        }
        return *hash != 0;
    } else {
        return false;                               /* SHA-1, MD5 and other old ones */
    }
    return true;
}

static void find_cn(struct x509 *c)
{
    const uint8_t *p = c->subject, *end = c->subject + c->subject_len, *set, *seq, *oid, *val;
    size_t sl, ql, ol, vl;
    uint8_t tag;
    c->cn[0] = 0;
    while (p < end && expect(&p, end, 0x31, &set, &sl)) {
        const uint8_t *q = set;
        while (q < set + sl && expect(&q, set + sl, 0x30, &seq, &ql)) {
            const uint8_t *r = seq;
            if (!expect(&r, seq + ql, 0x06, &oid, &ol) || !der(&r, seq + ql, &tag, &val, &vl)) continue;
            if (oid_is(oid, ol, OID_CN, sizeof OID_CN)) {
                size_t n = vl < 63 ? vl : 63;
                memcpy(c->cn, val, n);
                c->cn[n] = 0;
            }
        }
    }
}

bool x509_parse(struct x509 *c, const uint8_t *buf, size_t len)
{
    memset(c, 0, sizeof *c);
    const uint8_t *p = buf, *end = buf + len, *cert, *tbs, *v;
    size_t cl, tl, vl;
    uint8_t tag;
    if (!expect(&p, end, 0x30, &cert, &cl)) return false;
    c->der = buf;
    c->der_len = (size_t)(cert + cl - buf);
    const uint8_t *q = cert, *cend = cert + cl;
    const uint8_t *tbs_start = q;
    if (!expect(&q, cend, 0x30, &tbs, &tl)) return false;
    c->tbs = tbs_start;
    c->tbs_len = (size_t)(tbs + tl - tbs_start);
    /* signatureAlgorithm, signatureValue */
    bool pss = false;
    if (!expect(&q, cend, 0x30, &v, &vl) || !sig_alg(v, vl, &c->sig_alg_hash, &c->sig_alg_key, &pss)) {
        c->sig_alg_hash = 0;                        /* unsupported: parse the rest anyway */
    }
    if (pss) c->sig_alg_key = KEY_RSA | 0x100;
    if (!expect(&q, cend, 0x03, &v, &vl) || vl < 1) return false;
    c->sig = v + 1;
    c->sig_len = vl - 1;

    /* tbsCertificate */
    const uint8_t *t = tbs, *tend = tbs + tl;
    if (t < tend && *t == 0xa0 && !der(&t, tend, &tag, &v, &vl)) return false;      /* version */
    if (!expect(&t, tend, 0x02, &v, &vl)) return false;                              /* serial */
    if (!expect(&t, tend, 0x30, &v, &vl)) return false;                              /* signature alg */
    const uint8_t *nm = t;
    if (!expect(&t, tend, 0x30, &v, &vl)) return false;                              /* issuer */
    c->issuer = nm;
    c->issuer_len = (size_t)(t - nm);
    const uint8_t *val_seq;
    size_t val_len;
    if (!expect(&t, tend, 0x30, &val_seq, &val_len)) return false;                   /* validity */
    {
        const uint8_t *r = val_seq, *rend = val_seq + val_len;
        if (!der(&r, rend, &tag, &v, &vl) || !parse_time(tag, v, vl, &c->not_before)) return false;
        if (!der(&r, rend, &tag, &v, &vl) || !parse_time(tag, v, vl, &c->not_after)) return false;
    }
    nm = t;
    if (!expect(&t, tend, 0x30, &v, &vl)) return false;                              /* subject */
    c->subject = nm;
    c->subject_len = (size_t)(t - nm);
    find_cn(c);
    const uint8_t *spki;
    size_t spl;
    if (!expect(&t, tend, 0x30, &spki, &spl)) return false;
    {
        const uint8_t *r = spki, *rend = spki + spl, *alg, *oid, *bits;
        size_t al, ol, bl;
        if (!expect(&r, rend, 0x30, &alg, &al) || !expect(&r, rend, 0x03, &bits, &bl) || bl < 1) return false;
        const uint8_t *a = alg;
        if (!expect(&a, alg + al, 0x06, &oid, &ol)) return false;
        if (oid_is(oid, ol, OID_RSA, sizeof OID_RSA)) {
            const uint8_t *k = bits + 1, *kend = bits + bl, *seq;
            size_t sl;
            if (!expect(&k, kend, 0x30, &seq, &sl)) return false;
            const uint8_t *s = seq;
            if (!expect(&s, seq + sl, 0x02, &c->rsa_n, &c->rsa_n_len)) return false;
            if (!expect(&s, seq + sl, 0x02, &c->rsa_e, &c->rsa_e_len)) return false;
            while (c->rsa_n_len && *c->rsa_n == 0) { c->rsa_n++; c->rsa_n_len--; }
            c->key_type = KEY_RSA;
        } else if (oid_is(oid, ol, OID_EC, sizeof OID_EC)) {
            const uint8_t *co;
            size_t col;
            if (!expect(&a, alg + al, 0x06, &co, &col)) return false;
            if (oid_is(co, col, OID_P256, sizeof OID_P256)) c->curve = CURVE_P256;
            else if (oid_is(co, col, OID_P384, sizeof OID_P384)) c->curve = CURVE_P384;
            c->key_type = c->curve ? KEY_EC : KEY_NONE;
            c->ec_pub = bits + 1;
            c->ec_pub_len = bl - 1;
        }
    }
    /* extensions */
    while (t < tend) {
        if (!der(&t, tend, &tag, &v, &vl)) break;
        if (tag != 0xa3) continue;
        const uint8_t *r = v, *exts;
        size_t el;
        if (!expect(&r, v + vl, 0x30, &exts, &el)) break;
        const uint8_t *e = exts;
        while (e < exts + el) {
            const uint8_t *ext, *oid, *oct;
            size_t xl, ol, octl;
            if (!expect(&e, exts + el, 0x30, &ext, &xl)) break;
            const uint8_t *x = ext;
            if (!expect(&x, ext + xl, 0x06, &oid, &ol)) continue;
            if (x < ext + xl && *x == 0x01) der(&x, ext + xl, &tag, &v, &vl);          /* critical flag */
            if (!expect(&x, ext + xl, 0x04, &oct, &octl)) continue;
            if (oid_is(oid, ol, OID_SAN, sizeof OID_SAN)) {
                const uint8_t *o = oct, *names;
                size_t nl;
                if (expect(&o, oct + octl, 0x30, &names, &nl)) { c->san = names; c->san_len = nl; }
            } else if (oid_is(oid, ol, OID_BASIC, sizeof OID_BASIC)) {
                const uint8_t *o = oct, *bc;
                size_t bcl;
                if (expect(&o, oct + octl, 0x30, &bc, &bcl) && bcl >= 3 && bc[0] == 0x01 && bc[2]) c->is_ca = true;
            }
        }
    }
    return true;
}

bool x509_verify_signature(int key_type, int curve, const uint8_t *n, size_t nlen, const uint8_t *e, size_t elen,
                           const uint8_t *ecpub, size_t eclen, int hash_alg, bool pss,
                           const uint8_t *data, size_t dlen, const uint8_t *sig, size_t siglen)
{
    uint8_t h[64];
    if (!hash_alg) return false;
    hash_once(hash_alg, data, dlen, h);
    if (key_type == KEY_RSA) {
        return pss ? rsa_verify_pss(n, nlen, e, elen, hash_alg, h, sig, siglen)
                   : rsa_verify_pkcs1(n, nlen, e, elen, hash_alg, h, sig, siglen);
    }
    if (key_type == KEY_EC)
        return ecdsa_verify(curve, ecpub, eclen, h, (size_t)hash_len(hash_alg), sig, siglen);
    return false;
}

bool x509_signed_by(const struct x509 *c, const struct x509 *issuer)
{
    int want = c->sig_alg_key & 0xff;
    bool pss = (c->sig_alg_key & 0x100) != 0;
    if (want != issuer->key_type) return false;
    return x509_verify_signature(issuer->key_type, issuer->curve, issuer->rsa_n, issuer->rsa_n_len,
                                 issuer->rsa_e, issuer->rsa_e_len, issuer->ec_pub, issuer->ec_pub_len,
                                 c->sig_alg_hash, pss, c->tbs, c->tbs_len, c->sig, c->sig_len);
}

static char lower(char ch) { return (ch >= 'A' && ch <= 'Z') ? (char)(ch + 32) : ch; }

static bool name_matches(const uint8_t *pat, size_t pl, const char *host)
{
    size_t hl = 0;
    while (host[hl]) hl++;
    if (pl >= 2 && pat[0] == '*' && pat[1] == '.') {
        /* *.example.com: exactly one label in place of the star */
        const char *dot = host;
        while (*dot && *dot != '.') dot++;
        if (!*dot || dot == host) return false;
        size_t rest = hl - (size_t)(dot - host);
        if (rest != pl - 1) return false;
        for (size_t i = 0; i < rest; i++) if (lower(dot[i]) != lower((char)pat[1 + i])) return false;
        return true;
    }
    if (pl != hl) return false;
    for (size_t i = 0; i < pl; i++) if (lower((char)pat[i]) != lower(host[i])) return false;
    return true;
}

/* "10.0.2.2" -> 4 bytes */
static bool parse_ipv4(const char *s, uint8_t out[4])
{
    for (int i = 0; i < 4; i++) {
        int v = 0, digits = 0;
        while (*s >= '0' && *s <= '9') { v = v * 10 + (*s++ - '0'); digits++; }
        if (!digits || v > 255 || (i < 3 && *s++ != '.')) return false;
        out[i] = (uint8_t)v;
    }
    return *s == 0;
}

bool x509_matches_host(const struct x509 *c, const char *host)
{
    uint8_t ip[4];
    bool is_ip = parse_ipv4(host, ip);
    if (c->san) {
        const uint8_t *p = c->san, *end = c->san + c->san_len, *v;
        size_t vl;
        uint8_t tag;
        while (p < end && der(&p, end, &tag, &v, &vl)) {
            if (!is_ip && tag == 0x82 && name_matches(v, vl, host)) return true;
            if (is_ip && tag == 0x87 && vl == 4 && !memcmp(v, ip, 4)) return true;
        }
        return false;
    }
    if (is_ip) return false;
    size_t cl = 0;
    while (c->cn[cl]) cl++;
    return cl && name_matches((const uint8_t *)c->cn, cl, host);
}

/* ---- the trusted roots ---- */
#define MAXROOTS 256
static struct x509 roots[MAXROOTS];
static int nroots;

static int b64(char ch)
{
    if (ch >= 'A' && ch <= 'Z') return ch - 'A';
    if (ch >= 'a' && ch <= 'z') return ch - 'a' + 26;
    if (ch >= '0' && ch <= '9') return ch - '0' + 52;
    if (ch == '+') return 62;
    if (ch == '/') return 63;
    return -1;
}

int certstore_add_pem(const char *pem, size_t len)
{
    const char *p = pem, *end = pem + len;
    int added = 0;
    static const char begin[] = "-----BEGIN CERTIFICATE-----", fin[] = "-----END CERTIFICATE-----";
    while (p < end && nroots < MAXROOTS) {
        while (p + sizeof begin - 1 <= end && memcmp(p, begin, sizeof begin - 1)) p++;
        if (p + sizeof begin - 1 > end) break;
        p += sizeof begin - 1;
        const char *q = p;
        while (q + sizeof fin - 1 <= end && memcmp(q, fin, sizeof fin - 1)) q++;
        if (q + sizeof fin - 1 > end) break;
        uint8_t *der = crypto_alloc((size_t)(q - p) * 3 / 4 + 4);
        if (!der) break;
        size_t n = 0;
        uint32_t acc = 0;
        int bits = 0;
        for (const char *s = p; s < q; s++) {
            int v = b64(*s);
            if (v < 0) continue;
            acc = acc << 6 | (uint32_t)v;
            bits += 6;
            if (bits >= 8) { bits -= 8; der[n++] = (uint8_t)(acc >> bits); }
        }
        if (x509_parse(&roots[nroots], der, n) && roots[nroots].key_type != KEY_NONE) {
            nroots++;
            added++;
        } else {
            crypto_free(der);
        }
        p = q + sizeof fin - 1;
    }
    return added;
}

int certstore_count(void) { return nroots; }

static bool same_name(const uint8_t *a, size_t al, const uint8_t *b, size_t bl)
{
    return al == bl && memcmp(a, b, al) == 0;
}

static bool same_key(const struct x509 *a, const struct x509 *b)
{
    if (a->key_type != b->key_type) return false;
    if (a->key_type == KEY_RSA) return a->rsa_n_len == b->rsa_n_len && !memcmp(a->rsa_n, b->rsa_n, a->rsa_n_len);
    return a->ec_pub_len == b->ec_pub_len && !memcmp(a->ec_pub, b->ec_pub, a->ec_pub_len);
}

const char *certstore_verify_chain(const uint8_t *const *certs, const size_t *lens, int n, const char *host, int64_t now)
{
    if (n < 1) return "the site sent no certificate";
    if (n > 10) n = 10;
    struct x509 *c = crypto_alloc(sizeof(struct x509) * 10);
    if (!c) return "not enough memory";
    const char *why = NULL;
    for (int i = 0; i < n; i++) {
        if (!x509_parse(&c[i], certs[i], lens[i])) { why = "the site's certificate couldn't be read"; goto out; }
    }
    if (!x509_matches_host(&c[0], host)) { why = "the certificate belongs to a different site"; goto out; }
    if (now) {
        for (int i = 0; i < n; i++) {
            if (now > c[i].not_after) { why = "the certificate has expired (or this computer's clock is wrong)"; goto out; }
            if (now < c[i].not_before) { why = "the certificate isn't valid yet (or this computer's clock is wrong)"; goto out; }
        }
    }
    bool used[10] = { false };
    int cur = 0;
    for (int depth = 0; depth < 10; depth++) {
        struct x509 *x = &c[cur];
        /* the server sent a root we trust */
        for (int r = 0; r < nroots; r++)
            if (same_name(x->subject, x->subject_len, roots[r].subject, roots[r].subject_len) && same_key(x, &roots[r]))
                goto out;
        /* issued directly by a trusted root? */
        for (int r = 0; r < nroots; r++) {
            if (!same_name(x->issuer, x->issuer_len, roots[r].subject, roots[r].subject_len)) continue;
            if (x509_signed_by(x, &roots[r])) goto out;
        }
        /* otherwise climb to the intermediate that signed it */
        int next = -1;
        for (int i = 1; i < n && next < 0; i++) {
            if (used[i] || i == cur || !c[i].is_ca) continue;
            if (!same_name(x->issuer, x->issuer_len, c[i].subject, c[i].subject_len)) continue;
            if (x509_signed_by(x, &c[i])) next = i;
            else { why = "a certificate's signature doesn't check out"; goto out; }
        }
        if (next < 0) { why = "the certificate isn't from an authority Kestrel trusts"; goto out; }
        used[next] = true;
        cur = next;
    }
    why = "the certificate chain is too long";
out:
    crypto_free(c);
    return why;
}
