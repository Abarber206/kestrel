/* Host-side checks for Kestrel's crypto, against published test vectors.
 * Build and run: make crypto-test */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "crypto.h"

int fails;
static void hex2bin(const char *h, uint8_t *out, size_t *len)
{
    size_t n = 0;
    while (h[0] && h[1]) { unsigned v; sscanf(h, "%2x", &v); out[n++] = (uint8_t)v; h += 2; }
    if (len) *len = n;
}
static void check(const char *name, const uint8_t *got, const char *want_hex)
{
    uint8_t want[512];
    size_t n;
    hex2bin(want_hex, want, &n);
    bool ok = memcmp(got, want, n) == 0;
    printf("%-34s %s\n", name, ok ? "ok" : "FAILED");
    if (!ok) {
        fails++;
        printf("   got  ");
        for (size_t i = 0; i < n; i++) printf("%02x", got[i]);
        printf("\n   want %s\n", want_hex);
    }
}
static void check_bool(const char *name, bool got, bool want)
{
    printf("%-34s %s\n", name, got == want ? "ok" : "FAILED");
    if (got != want) fails++;
}

/* hooks */
void rng_bytes(void *out, size_t len) { uint8_t *p = out; for (size_t i = 0; i < len; i++) p[i] = (uint8_t)rand(); }
void *crypto_alloc(size_t n) { return malloc(n); }
void crypto_free(void *p) { free(p); }

void test_more(void);

int main(void)
{
    uint8_t out[128], key[64], msg[512], iv[16], tag[16];
    size_t kl, ml, il;
    sha256("abc", 3, out);
    check("SHA-256 abc", out, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    hash_once(HASH_SHA384, "abc", 3, out);
    check("SHA-384 abc", out, "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7");
    hash_once(HASH_SHA512, "abc", 3, out);
    check("SHA-512 abc", out, "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");
    memset(msg, 'a', 512);
    { sha256_ctx c; sha256_init(&c); for (int i = 0; i < 1000000 / 500; i++) sha256_update(&c, msg, 500); sha256_final(&c, out); }
    check("SHA-256 million a", out, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    hmac(HASH_SHA256, (const uint8_t *)"Jefe", 4, "what do ya want for nothing?", 28, out);
    check("HMAC-SHA256 RFC 4231 #2", out, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    hmac(HASH_SHA384, (const uint8_t *)"Jefe", 4, "what do ya want for nothing?", 28, out);
    check("HMAC-SHA384 RFC 4231 #2", out, "af45d2e376484031617f78d2b58a6b1b9c7ef464f5a01b47e42ec3736322445e8e2240ca5e69e2c78b3239ecfab21649");
    {
        uint8_t ikm[22], salt[13], info[10], prk[32];
        memset(ikm, 0x0b, 22);
        for (int i = 0; i < 13; i++) salt[i] = (uint8_t)i;
        for (int i = 0; i < 10; i++) info[i] = (uint8_t)(0xf0 + i);
        hkdf_extract(HASH_SHA256, salt, 13, ikm, 22, prk);
        check("HKDF extract RFC 5869 #1", prk, "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5");
        hkdf_expand(HASH_SHA256, prk, info, 10, out, 42);
        check("HKDF expand RFC 5869 #1", out, "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865");
    }
    {
        aes_ctx a;
        hex2bin("000102030405060708090a0b0c0d0e0f", key, &kl);
        hex2bin("00112233445566778899aabbccddeeff", msg, &ml);
        aes_setkey(&a, key, 16);
        aes_encrypt(&a, msg, out);
        check("AES-128 FIPS 197", out, "69c4e0d86a7b0430d8cdb78070b4c55a");
        hex2bin("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key, &kl);
        aes_setkey(&a, key, 32);
        aes_encrypt(&a, msg, out);
        check("AES-256 FIPS 197", out, "8ea2b7ca516745bfeafc49904b496089");
    }
    {
        gcm_ctx g;
        uint8_t aad[32];
        size_t al;
        hex2bin("feffe9928665731c6d6a8f9467308308", key, &kl);
        hex2bin("cafebabefacedbaddecaf888", iv, &il);
        hex2bin("d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a721c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39", msg, &ml);
        hex2bin("feedfacedeadbeeffeedfacedeadbeefabaddad2", aad, &al);
        gcm_setkey(&g, key, 16);
        gcm_encrypt(&g, iv, aad, al, msg, ml, tag);
        check("AES-128-GCM NIST #4 ciphertext", msg, "42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091");
        check("AES-128-GCM NIST #4 tag", tag, "5bc94fbc3221a5db94fae95ae7121a47");
        check_bool("AES-128-GCM decrypt", gcm_decrypt(&g, iv, aad, al, msg, ml, tag), true);
        check("AES-128-GCM round trip", msg, "d9313225f88406e5a55909c5aff5269a86a7a9531534f7da");
        tag[0] ^= 1;
        check_bool("AES-128-GCM rejects a bad tag", gcm_decrypt(&g, iv, aad, al, msg, ml, tag), false);
        /* AES-256-GCM NIST test case 16 */
        hex2bin("feffe9928665731c6d6a8f9467308308feffe9928665731c6d6a8f9467308308", key, &kl);
        hex2bin("d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a721c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39", msg, &ml);
        gcm_setkey(&g, key, 32);
        gcm_encrypt(&g, iv, aad, al, msg, ml, tag);
        check("AES-256-GCM NIST #16 ciphertext", msg, "522dc1f099567d07f47f37a32a84427d643a8cdcbfe5c0c97598a2bd2555d1aa8cb08e48590dbb3da7b08b1056828838c5f61e6393ba7a0abcc9f662");
        check("AES-256-GCM NIST #16 tag", tag, "76fc6ece0f4e1768cddf8853bb2d551b");
    }
    {
        hex2bin("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b", key, &kl);
        poly1305(key, (const uint8_t *)"Cryptographic Forum Research Group", 34, tag);
        check("Poly1305 RFC 8439 2.5.2", tag, "a8061dc1305136c6c22b8baf0c0127a9");
        const char *pt = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
        uint8_t aad[12];
        ml = strlen(pt);
        memcpy(msg, pt, ml);
        hex2bin("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f", key, &kl);
        hex2bin("070000004041424344454647", iv, &il);
        hex2bin("50515253c0c1c2c3c4c5c6c7", aad, NULL);
        chachapoly_encrypt(key, iv, aad, 12, msg, ml, tag);
        check("ChaCha20-Poly1305 ciphertext", msg, "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d63dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b3692ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc3ff4def08e4b7a9de576d26586cec64b6116");
        check("ChaCha20-Poly1305 tag", tag, "1ae10b594f09e26a7e902ecbd0600691");
        check_bool("ChaCha20-Poly1305 decrypt", chachapoly_decrypt(key, iv, aad, 12, msg, ml, tag), true);
        check_bool("ChaCha20-Poly1305 round trip", memcmp(msg, pt, ml) == 0, true);
    }
    test_more();
    printf("\n%s (%d failed)\n", fails ? "SOME TESTS FAILED" : "all tests passed", fails);
    return fails != 0;
}
