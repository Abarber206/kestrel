/* Public-key checks: RFC 7748 vectors, and keys, signatures and
 * certificates made by OpenSSL (see tools/crypto_vectors.sh). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "crypto.h"
#include VECTORS

static int fails2;
static void ok(const char *name, bool good)
{
    printf("%-34s %s\n", name, good ? "ok" : "FAILED");
    if (!good) fails2++;
}
static void unhex(const char *h, uint8_t *o) { for (int i = 0; h[i * 2]; i++) { unsigned v; sscanf(h + i * 2, "%2x", &v); o[i] = (uint8_t)v; } }

void test_more(void)
{
    uint8_t a[32], b[32], out[64], want[64], h[64];
    unhex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4", a);
    unhex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c", b);
    unhex("c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552", want);
    x25519(out, a, b);
    ok("X25519 RFC 7748 vector 1", !memcmp(out, want, 32));
    unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", a);
    unhex("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", want);
    x25519_base(out, a);
    ok("X25519 Alice's public key", !memcmp(out, want, 32));
    unhex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", b);
    unhex("4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", want);
    x25519(out, a, b);
    ok("X25519 shared secret", !memcmp(out, want, 32));

    uint8_t pub[97];
    ok("P-256 public key from private", ec_keygen(CURVE_P256, p256_priv, pub) && !memcmp(pub, p256_pub, 65));
    ok("P-384 public key from private", ec_keygen(CURVE_P384, p384_priv, pub) && !memcmp(pub, p384_pub, 97));
    ok("P-256 ECDH matches OpenSSL", ec_ecdh(CURVE_P256, p256_priv, p256b_pub, p256b_pub_len, out) && !memcmp(out, ecdh_bin, 32));
    sha256(msg_txt, msg_txt_len, h);
    ok("ECDSA P-256 SHA-256 verify", ecdsa_verify(CURVE_P256, p256_pub, p256_pub_len, h, 32, p256_sig, p256_sig_len));
    h[0] ^= 1;
    ok("ECDSA rejects a changed message", !ecdsa_verify(CURVE_P256, p256_pub, p256_pub_len, h, 32, p256_sig, p256_sig_len));
    hash_once(HASH_SHA384, msg_txt, msg_txt_len, h);
    ok("ECDSA P-384 SHA-384 verify", ecdsa_verify(CURVE_P384, p384_pub, p384_pub_len, h, 48, p384_sig, p384_sig_len));
    sha256(msg_txt, msg_txt_len, h);
    ok("RSA-2048 PKCS#1 v1.5 verify", rsa_verify_pkcs1(rsa_n, rsa_n_len, rsa_e, 3, HASH_SHA256, h, rsa_sig, rsa_sig_len));
    ok("RSA-2048 PSS verify", rsa_verify_pss(rsa_n, rsa_n_len, rsa_e, 3, HASH_SHA256, h, rsapss_sig, rsapss_sig_len));
    h[5] ^= 0x40;
    ok("RSA rejects a changed message", !rsa_verify_pkcs1(rsa_n, rsa_n_len, rsa_e, 3, HASH_SHA256, h, rsa_sig, rsa_sig_len));
    ok("RSA-PSS rejects a changed message", !rsa_verify_pss(rsa_n, rsa_n_len, rsa_e, 3, HASH_SHA256, h, rsapss_sig, rsapss_sig_len));

    struct x509 leaf, inter, root;
    ok("parse leaf (P-256)", x509_parse(&leaf, leaf_der, leaf_der_len) && leaf.key_type == KEY_EC && leaf.curve == CURVE_P256);
    ok("parse intermediate (P-384)", x509_parse(&inter, int_der, int_der_len) && inter.curve == CURVE_P384 && inter.is_ca);
    ok("parse root (RSA-4096)", x509_parse(&root, root_der, root_der_len) && root.key_type == KEY_RSA && root.rsa_n_len == 512);
    ok("leaf signed by intermediate", x509_signed_by(&leaf, &inter));
    ok("intermediate signed by root", x509_signed_by(&inter, &root));
    ok("leaf NOT signed by root", !x509_signed_by(&leaf, &root));
    ok("host test.kestrel", x509_matches_host(&leaf, "test.kestrel"));
    ok("host a.kestrel.local (wildcard)", x509_matches_host(&leaf, "a.kestrel.local"));
    ok("host a.b.kestrel.local rejected", !x509_matches_host(&leaf, "a.b.kestrel.local"));
    ok("host example.com rejected", !x509_matches_host(&leaf, "example.com"));
    ok("load the test root", certstore_add_pem(root_pem, strlen(root_pem)) == 1);
    int64_t now = (int64_t)time(NULL);
    const uint8_t *chain[2] = { leaf_der, int_der };
    size_t lens[2] = { leaf_der_len, int_der_len };
    const char *why = certstore_verify_chain(chain, lens, 2, "test.kestrel", now);
    ok("chain leaf -> int -> root trusted", why == NULL);
    if (why) printf("   (%s)\n", why);
    why = certstore_verify_chain(chain, lens, 2, "evil.example", now);
    ok("chain with wrong host rejected", why != NULL);
    why = certstore_verify_chain(chain, lens, 1, "test.kestrel", now);
    ok("chain missing intermediate rejected", why != NULL);
    why = certstore_verify_chain(chain, lens, 2, "test.kestrel", now + 3650LL * 86400);
    ok("expired chain rejected", why != NULL);
    const uint8_t *c2[1] = { leaf2_der };
    size_t l2[1] = { leaf2_der_len };
    why = certstore_verify_chain(c2, l2, 1, "pss.kestrel", now);
    ok("RSA-PSS-signed leaf trusted", why == NULL);
    if (why) printf("   (%s)\n", why);

    FILE *f = fopen(MOZILLA, "rb");
    if (f) {
        static char pem[400000];
        size_t n = fread(pem, 1, sizeof pem, f);
        fclose(f);
        int added = certstore_add_pem(pem, n);
        printf("Mozilla roots loaded: %d\n", added);
        ok("Mozilla bundle loads (>100 roots)", added > 100);
    }
    clock_t t0 = clock();
    for (int i = 0; i < 5; i++) ecdsa_verify(CURVE_P384, p384_pub, p384_pub_len, h, 48, p384_sig, p384_sig_len);
    printf("P-384 verify: %.1f ms each (host)\n", (double)(clock() - t0) * 1000 / CLOCKS_PER_SEC / 5);
    extern int fails;
    fails += fails2;
}
