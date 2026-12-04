/* O33a host test: crypto primitives against independent vectors.
 * Files in /tmp/tlsvec are produced by tools/test_tls_host.sh with
 * openssl + python3 (modulus/signature, modexp cross-check, PRF
 * cross-check, a CA + leaf + self-signed certificate set). This
 * program asserts: AES FIPS-197, HMAC RFC 4231, bignum modexp vs
 * python pow(), RSA PKCS#1 v1.5 verify (+tamper rejection), RSA
 * encrypt (decrypted externally by openssl in the .sh), X.509 parse
 * / chain verify / SAN+wildcard host match / validity. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../src/types.h"
#include "../src/bignum.h"
#include "../src/rsa.h"
#include "../src/aes.h"
#include "../src/hmac.h"
#include "../src/x509.h"

static int fails;
#define CHECK(name, cond) do { int _c = (cond) ? 1 : 0; printf("%-24s %s\n", name, _c ? "ok" : "FAIL"); if (!_c) fails++; } while (0)

static u8 *slurp(const char *path, long *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    u8 *b = malloc(n);
    if (fread(b, 1, n, f) != (size_t)n) { fclose(f); free(b); return 0; }
    fclose(f); *len = n; return b;
}
static int hexval(char c) { return c <= '9' ? c - '0' : c <= 'F' ? c - 'A' + 10 : c - 'a' + 10; }
static long unhex(const char *path, u8 *out, long cap) {
    long n; char *s = (char *)slurp(path, &n);
    if (!s) return -1;
    long o = 0;
    for (long i = 0; i + 1 < n && o < cap; i += 2) {
        if (s[i] == '\n' || s[i] == '\r') { i--; continue; }
        out[o++] = (u8)(hexval(s[i]) * 16 + hexval(s[i + 1]));
    }
    free(s);
    return o;
}
static bool eq(const u8 *a, const u8 *b, u32 n) { return memcmp(a, b, n) == 0; }

/* deterministic rng for the encrypt test */
static u32 rs = 12345;
static void test_rng(u8 *out, u32 n) { for (u32 i = 0; i < n; i++) { rs = rs * 1103515245 + 12345; out[i] = (u8)(rs >> 16); } }

int main(void) {
    /* AES FIPS-197 */
    {
        aes128_ctx c;
        u8 key[16], pt[16], ct[16], back[16];
        for (int i = 0; i < 16; i++) { key[i] = (u8)i; pt[i] = (u8)(i * 0x11); }
        const u8 want[16] = { 0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30, 0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a };
        aes128_init(&c, key);
        aes128_encrypt_block(&c, pt, ct);
        CHECK("aes128 fips197 enc", eq(ct, want, 16));
        aes128_decrypt_block(&c, ct, back);
        CHECK("aes128 fips197 dec", eq(back, pt, 16));
        u8 iv[16] = { 0 }, data[48], enc[48], dec[48];
        for (int i = 0; i < 48; i++) data[i] = (u8)(i * 7 + 1);
        aes128_cbc_encrypt(&c, iv, data, enc, 48);
        memset(iv, 0, 16);
        aes128_cbc_decrypt(&c, iv, enc, dec, 48);
        CHECK("aes128 cbc roundtrip", eq(dec, data, 48) && !eq(enc, data, 48));
    }
    /* HMAC RFC 4231 case 1 */
    {
        u8 key[20]; memset(key, 0x0b, 20);
        u8 out[32];
        hmac_sha256(key, 20, (const u8 *)"Hi There", 8, out);
        const u8 want[32] = { 0xb0, 0x34, 0x4c, 0x61, 0xd8, 0xdb, 0x38, 0x53, 0x5c, 0xa8, 0xaf, 0xce, 0xaf, 0x0b, 0xf1, 0x2b,
                              0x88, 0x1d, 0xc2, 0x00, 0xc9, 0x83, 0x3d, 0xa7, 0x26, 0xe9, 0x37, 0x6c, 0x2e, 0x32, 0xcf, 0xf7 };
        CHECK("hmac rfc4231 c1", eq(out, want, 32));
    }
    /* bignum small vector: 4^13 mod 497 = 445 */
    {
        bn_t b, m, r;
        u8 bv = 4, mv[2] = { 0x01, 0xF1 }, ev = 13;
        bn_from_bytes(&b, &bv, 1); bn_from_bytes(&m, mv, 2);
        bn_modexp(&r, &b, &ev, 1, &m);
        u8 out[2]; bn_to_bytes(&r, out, 2);
        CHECK("bignum 4^13 mod 497", out[0] == 0x01 && out[1] == 0xBD);
    }
    /* external vectors under /tmp/tlsvec */
    long mlen, slen, xlen, elen;
    u8 *mod = slurp("/tmp/tlsvec/mod.bin", &mlen);
    u8 *sig = slurp("/tmp/tlsvec/sig.bin", &slen);
    u8 *mx = slurp("/tmp/tlsvec/mx.bin", &xlen);        /* modexp base */
    u8 *expct = slurp("/tmp/tlsvec/mx_expect.bin", &elen);
    CHECK("vectors present", mod && sig && mx && expct);
    if (mod && sig && mx && expct) {
        rsa_pub_t pub;
        CHECK("rsa pub init", rsa_pub_init(&pub, mod, (u32)mlen, 65537));
        /* modexp vs python pow() */
        u8 got[512];
        CHECK("rsa modexp vs python", rsa_pub_apply(&pub, mx, got) && elen == mlen && eq(got, expct, (u32)mlen));
        /* signature verify over the message digest */
        const char *msg = "LongOS TLS test message";
        sha256_ctx s; u8 dg[32];
        sha256_init(&s); sha256_update(&s, msg, strlen(msg)); sha256_final(&s, dg);
        CHECK("rsa pkcs1 verify", rsa_pkcs1_verify(&pub, 256, dg, sig, (u32)slen));
        u8 bad[32]; memcpy(bad, dg, 32); bad[0] ^= 1;
        CHECK("rsa verify tampered", !rsa_pkcs1_verify(&pub, 256, bad, sig, (u32)slen));
        /* encrypt a premaster-shaped blob; the .sh decrypts it with openssl */
        u8 pm[48]; for (int i = 0; i < 48; i++) pm[i] = (u8)(0xA0 + i);
        u8 enc[512];
        CHECK("rsa pkcs1 encrypt", rsa_pkcs1_encrypt(&pub, pm, 48, enc, test_rng));
        FILE *f = fopen("/tmp/tlsvec/enc.bin", "wb"); fwrite(enc, 1, (size_t)mlen, f); fclose(f);
        f = fopen("/tmp/tlsvec/pm.bin", "wb"); fwrite(pm, 1, 48, f); fclose(f);
    }
    /* PRF cross-check vs python */
    {
        u8 expect[64];
        long pn = unhex("/tmp/tlsvec/prf.hex", expect, 64);
        u8 secret[8] = { 1, 2, 3, 4, 5, 6, 7, 8 }, seed[4] = { 9, 10, 11, 12 }, out[64];
        tls_prf(secret, 8, "test label", seed, 4, out, 64);
        CHECK("tls prf vs python", pn == 64 && eq(out, expect, 64));
    }
    /* X.509: CA + leaf + self-signed */
    {
        long calen, leaflen, sslen;
        u8 *cader = slurp("/tmp/tlsvec/ca.der", &calen);
        u8 *leafder = slurp("/tmp/tlsvec/leaf.der", &leaflen);
        u8 *ssder = slurp("/tmp/tlsvec/ss.der", &sslen);
        CHECK("certs present", cader && leafder && ssder);
        if (cader && leafder && ssder) {
            x509_cert_t ca, leaf, ss;
            CHECK("x509 parse ca", x509_parse(&ca, cader, (u32)calen));
            CHECK("x509 parse leaf", x509_parse(&leaf, leafder, (u32)leaflen));
            CHECK("x509 leaf cn", strcmp(leaf.cn, "example.com") == 0);
            CHECK("x509 leaf san", leaf.san_count == 2);
            CHECK("x509 issued_by", x509_issued_by(&leaf, &ca));
            CHECK("x509 chain verify", x509_verify_sig(&leaf, &ca.pub));
            CHECK("x509 host san", x509_host_match(&leaf, "example.com"));
            CHECK("x509 host wildcard", x509_host_match(&leaf, "www.test.local"));
            CHECK("x509 host wild deep", !x509_host_match(&leaf, "a.b.test.local"));
            CHECK("x509 host wrong", !x509_host_match(&leaf, "evil.com"));
            CHECK("x509 valid window", x509_valid_at(&leaf, (u64)time(0)));
            CHECK("x509 parse ss", x509_parse(&ss, ssder, (u32)sslen));
            CHECK("x509 self-signed", x509_is_self_signed(&ss));
            u8 *tamper = malloc(leaflen); memcpy(tamper, leafder, leaflen);
            tamper[100] ^= 0x40;
            x509_cert_t tc;
            bool tok = x509_parse(&tc, tamper, (u32)leaflen) && x509_verify_sig(&tc, &ca.pub);
            CHECK("x509 tamper rejected", !tok);
            free(tamper);
        }
    }
    printf(fails ? "TLS HOST TEST: FAIL (%d)\n" : "TLS HOST TEST: PASS\n", fails);
    return fails != 0;
}
