/* O213 host test: P-384 chain verification on the o213 test assets.
 * Files in /tmp/x509p384vec are copied from ~/workspace/.scratch-o61/o213-tls/
 * and anchored by tools/test_x509p384_host.sh with python3 cryptography.
 * Asserts: SPKI parsing (coords vs python), serial + spki_pub capture,
 * 48-byte sig decode vs python r/s, leaf-by-root chain verify, root
 * self-signed, tamper + wrong-issuer rejection, and the documented
 * boundary that ecdsa-with-SHA256 by a P-384 issuer is unsupported. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/types.h"
#include "../src/x509.h"

static int fails;
#define CHECK(name, cond) do { int _c = (cond) ? 1 : 0; printf("%-28s %s\n", name, _c ? "ok" : "FAIL"); if (!_c) fails++; } while (0)

static u8 *slurp(const char *path, long *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    u8 *b = malloc(n);
    if (fread(b, 1, n, f) != (size_t)n) { fclose(f); free(b); return 0; }
    fclose(f); *len = n; return b;
}
static bool eq(const u8 *a, const u8 *b, u32 n) { return memcmp(a, b, n) == 0; }

#define V "/tmp/x509p384vec/"
static bool load_cert(const char *name, x509_cert_t *c, u8 **keep) {
    char path[128];
    snprintf(path, sizeof path, V "%s.der", name);
    long n; u8 *der = slurp(path, &n);
    if (!der) return false;
    *keep = der;
    return x509_parse(c, der, (u32)n);
}
static bool bin_eq(const char *name, const u8 *got, u32 n) {
    char path[128];
    snprintf(path, sizeof path, V "%s", name);
    long len; u8 *want = slurp(path, &len);
    if (!want || len != (long)n) { free(want); return false; }
    bool ok = eq(got, want, n);
    free(want);
    return ok;
}

int main(void) {
    static x509_cert_t root, leaf, leaf256, resp;
    u8 *keep[4] = { 0 };

    CHECK("parse root384", load_cert("root384", &root, &keep[0]));
    CHECK("root key P-384", root.key_alg == X509_KEY_EC_P384);
    CHECK("root sig ECDSA-384", root.sig_alg == X509_SIG_ECDSA_SHA384);
    CHECK("root is CA", root.is_ca == 1);
    CHECK("root X vs python", bin_eq("root_x.bin", root.ec_x, 48));
    CHECK("root Y vs python", bin_eq("root_y.bin", root.ec_y, 48));
    CHECK("root serial 384001", root.serial_len == 3 && root.serial[0] == 0x38 &&
          root.serial[1] == 0x40 && root.serial[2] == 0x01);
    CHECK("root self-signed", x509_is_self_signed(&root));
    CHECK("root self verify", x509_verify_sig_cert(&root, &root));

    CHECK("parse leaf384", load_cert("leaf384", &leaf, &keep[1]));
    CHECK("leaf key P-384", leaf.key_alg == X509_KEY_EC_P384);
    CHECK("leaf sig ECDSA-384", leaf.sig_alg == X509_SIG_ECDSA_SHA384);
    CHECK("leaf not CA", leaf.is_ca == 0);
    CHECK("leaf X vs python", bin_eq("leaf_x.bin", leaf.ec_x, 48));
    CHECK("leaf Y vs python", bin_eq("leaf_y.bin", leaf.ec_y, 48));
    CHECK("leaf serial 384002", leaf.serial_len == 3 && leaf.serial[0] == 0x38 &&
          leaf.serial[1] == 0x40 && leaf.serial[2] == 0x02);
    CHECK("leaf spki 97B 0x04", leaf.spki_pub_len == 97 && leaf.spki_pub[0] == 0x04);
    CHECK("leaf spki vs python", bin_eq("leaf_spki.bin", leaf.spki_pub, 97));
    CHECK("leaf spki X matches", eq(leaf.spki_pub + 1, leaf.ec_x, 48));
    CHECK("leaf spki Y matches", eq(leaf.spki_pub + 49, leaf.ec_y, 48));
    {
        u8 r[48], s[48];
        CHECK("leaf sig decode48", x509_ecdsa_sig_decode48(leaf.sig, leaf.sig_len, r, s));
        CHECK("leaf r vs python", bin_eq("leaf_r.bin", r, 48));
        CHECK("leaf s vs python", bin_eq("leaf_s.bin", s, 48));
    }
    CHECK("leaf issued_by root", x509_issued_by(&leaf, &root));
    CHECK("leaf chain verify", x509_verify_sig_cert(&leaf, &root));

    /* tamper: flip one TBS byte -> verify must fail */
    {
        static x509_cert_t tleaf;
        long n; u8 *der = slurp(V "leaf384.der", &n);
        bool ok = der && x509_parse(&tleaf, der, (u32)n);
        if (ok) { der[40] ^= 0x01; ok = x509_parse(&tleaf, der, (u32)n); }
        CHECK("tampered leaf rejected", ok && !x509_verify_sig_cert(&tleaf, &root));
        free(der);
    }

    /* wrong issuer: the OCSP responder cert did not issue the leaf */
    CHECK("parse responder384", load_cert("responder384", &resp, &keep[2]));
    CHECK("resp key P-384", resp.key_alg == X509_KEY_EC_P384);
    CHECK("leaf vs responder fails", !x509_verify_sig_cert(&leaf, &resp));

    /* documented boundary: ecdsa-with-SHA256 by a P-384 issuer */
    CHECK("parse leaf384_sha256", load_cert("leaf384_sha256", &leaf256, &keep[3]));
    CHECK("leaf256 sig ECDSA-256", leaf256.sig_alg == X509_SIG_ECDSA_SHA256);
    CHECK("leaf256 key P-384", leaf256.key_alg == X509_KEY_EC_P384);
    CHECK("SHA256 by P-384 refused", !x509_verify_sig_cert(&leaf256, &root));

    /* time parser export (shared with OCSP): GeneralizedTime + UTCTime */
    {
        u64 e;
        CHECK("parse_time gen", x509_parse_time(0x18, (const u8 *)"20261116000000Z", 15, &e) &&
              e == 1794787200ull);
        CHECK("parse_time utc", x509_parse_time(0x17, (const u8 *)"261116000000Z", 13, &e) &&
              e == 1794787200ull);
        CHECK("parse_time bad tag", !x509_parse_time(0x19, (const u8 *)"20261116000000Z", 15, &e));
    }

    printf(fails ? "X509P384 HOST TEST: FAIL (%d)\n" : "X509P384 HOST TEST: PASS\n", fails);
    return fails != 0;
}
