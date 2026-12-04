/* O163 step 4 host test: X.509 ECDSA extension (P-256 subject keys,
 * ecdsa-with-SHA256/SHA384 chain verification, mixed RSA/EC chains).
 * Files in /tmp/x509ecvec are produced by tools/test_x509ec_host.sh
 * with openssl (all certificates) and python3 cryptography (public
 * key coordinates, decoded r/s, and independent chain verdicts as a
 * second anchor). This program asserts: EC SPKI parsing against the
 * python coordinates, ECDSA-Sig-Value decoding against python's
 * decode_dss_signature, chain verification for EC/EC, RSA/EC mixed
 * chains, tamper and wrong-CA rejection, algorithm/key-type mismatch
 * rejection, and clean "unsupported" handling of P-384 keys. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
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

#define V "/tmp/x509ecvec/"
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
/* python verdicts file: lines "<key> OK" / "<key> FAIL". 1/0/-1. */
static int py_verdict(const char *key) {
    long n; char *txt = (char *)slurp(V "pyverdicts.txt", &n);
    if (!txt) return -1;
    char pat[64];
    snprintf(pat, sizeof pat, "%s OK", key);
    int r = strstr(txt, pat) ? 1 : -1;
    if (r < 0) {
        snprintf(pat, sizeof pat, "%s FAIL", key);
        if (strstr(txt, pat)) r = 0;
    }
    free(txt);
    return r;
}

int main(void) {
    static x509_cert_t ecca, leaf, leaf384, rsaca, leaf_rs, wrongca, p384ss, leaf_p384ca;
    u8 *keep[8] = { 0 };

    /* ---- EC CA (P-256, ecdsa-with-SHA256 self-signed) ---- */
    CHECK("parse ecca", load_cert("ecca", &ecca, &keep[0]));
    CHECK("ecca key_alg EC", ecca.key_alg == X509_KEY_EC_P256);
    CHECK("ecca sig_alg ECDSA-256", ecca.sig_alg == X509_SIG_ECDSA_SHA256);
    CHECK("ecca X vs python", bin_eq("ecca_x.bin", ecca.ec_x, 32));
    CHECK("ecca Y vs python", bin_eq("ecca_y.bin", ecca.ec_y, 32));
    CHECK("ecca self-signed", x509_is_self_signed(&ecca));
    CHECK("ecca self verify_cert", x509_verify_sig_cert(&ecca, &ecca));
    CHECK("py ecca_self agrees", py_verdict("ecca_self") == 1);

    /* ---- EC leaf issued by EC CA (ecdsa-with-SHA256) ---- */
    CHECK("parse leaf", load_cert("leaf", &leaf, &keep[1]));
    CHECK("leaf key_alg EC", leaf.key_alg == X509_KEY_EC_P256);
    CHECK("leaf sig_alg ECDSA-256", leaf.sig_alg == X509_SIG_ECDSA_SHA256);
    CHECK("leaf X vs python", bin_eq("leaf_x.bin", leaf.ec_x, 32));
    CHECK("leaf Y vs python", bin_eq("leaf_y.bin", leaf.ec_y, 32));
    {
        u8 r[32], s[32];
        CHECK("leaf sig decode", x509_ecdsa_sig_decode(leaf.sig, leaf.sig_len, r, s));
        CHECK("leaf r vs python", bin_eq("leaf_r.bin", r, 32));
        CHECK("leaf s vs python", bin_eq("leaf_s.bin", s, 32));
    }
    CHECK("leaf issued_by ecca", x509_issued_by(&leaf, &ecca));
    CHECK("leaf chain verify", x509_verify_sig_cert(&leaf, &ecca));
    CHECK("py leaf_by_ecca agrees", py_verdict("leaf_by_ecca") == 1);
    CHECK("leaf host example.com", x509_host_match(&leaf, "example.com"));
    CHECK("leaf host other fails", !x509_host_match(&leaf, "other.com"));
    CHECK("leaf valid now", x509_valid_at(&leaf, (u64)time(0)));

    /* ---- EC leaf issued by EC CA with ecdsa-with-SHA384 ---- */
    CHECK("parse leaf384", load_cert("leaf384", &leaf384, &keep[2]));
    CHECK("leaf384 sig_alg ECDSA-384", leaf384.sig_alg == X509_SIG_ECDSA_SHA384);
    {
        u8 r[32], s[32];
        CHECK("leaf384 sig decode", x509_ecdsa_sig_decode(leaf384.sig, leaf384.sig_len, r, s));
        CHECK("leaf384 r vs python", bin_eq("leaf384_r.bin", r, 32));
        CHECK("leaf384 s vs python", bin_eq("leaf384_s.bin", s, 32));
    }
    CHECK("leaf384 chain verify", x509_verify_sig_cert(&leaf384, &ecca));
    CHECK("py leaf384 agrees", py_verdict("leaf384_by_ecca") == 1);

    /* ---- mixed chain: RSA CA signs an EC leaf (RSA sig, EC key) ---- */
    CHECK("parse rsaca", load_cert("rsaca", &rsaca, &keep[3]));
    CHECK("rsaca key_alg RSA", rsaca.key_alg == X509_KEY_RSA);
    CHECK("rsaca self-signed", x509_is_self_signed(&rsaca));
    CHECK("parse leaf_rs", load_cert("leaf_rs", &leaf_rs, &keep[4]));
    CHECK("leaf_rs key is EC", leaf_rs.key_alg == X509_KEY_EC_P256);
    CHECK("leaf_rs sig is RSA-256", leaf_rs.sig_alg == X509_SIG_RSA_SHA256);
    CHECK("leaf_rs X vs python", bin_eq("leaf_rs_x.bin", leaf_rs.ec_x, 32));
    CHECK("leaf_rs Y vs python", bin_eq("leaf_rs_y.bin", leaf_rs.ec_y, 32));
    CHECK("leaf_rs chain verify", x509_verify_sig_cert(&leaf_rs, &rsaca));
    CHECK("py leaf_rs agrees", py_verdict("leaf_rs_by_rsaca") == 1);

    /* ---- negative: tampered TBS ---- */
    {
        long n; u8 *der = slurp(V "leaf.der", &n);
        bool flipped = false;
        for (long i = 0; i + 11 < n; i++) {
            if (memcmp(der + i, "example.com", 11) == 0) { der[i] ^= 0x01; flipped = true; break; }
        }
        static x509_cert_t tc;
        bool ok = flipped && x509_parse(&tc, der, (u32)n) && x509_verify_sig_cert(&tc, &ecca);
        CHECK("tampered leaf rejected", !ok);
        free(der);
    }

    /* ---- negative: wrong EC CA ---- */
    CHECK("parse wrongca", load_cert("wrongca", &wrongca, &keep[5]));
    CHECK("leaf not issued_by wrongca", !x509_issued_by(&leaf, &wrongca));
    CHECK("leaf vs wrongca fails", !x509_verify_sig_cert(&leaf, &wrongca));
    CHECK("py wrongca agrees", py_verdict("leaf_by_wrongca") == 0);

    /* ---- negative: sig/key-type mismatches ---- */
    CHECK("ECDSA sig x RSA key fails", !x509_verify_sig_cert(&leaf, &rsaca));
    CHECK("RSA sig x EC key fails", !x509_verify_sig_cert(&leaf_rs, &ecca));

    /* ---- P-384: parses, key marked unsupported, verify false ---- */
    CHECK("parse p384ss", load_cert("p384ss", &p384ss, &keep[6]));
    CHECK("p384ss sig_alg ECDSA-384", p384ss.sig_alg == X509_SIG_ECDSA_SHA384);
    CHECK("p384ss key unsupported", p384ss.key_alg == X509_KEY_NONE);
    CHECK("p384ss not self-signed", !x509_is_self_signed(&p384ss));
    CHECK("p384ss self verify false", !x509_verify_sig_cert(&p384ss, &p384ss));
    CHECK("parse leaf_p384ca", load_cert("leaf_p384ca", &leaf_p384ca, &keep[7]));
    CHECK("leaf_p384ca sig ECDSA-384", leaf_p384ca.sig_alg == X509_SIG_ECDSA_SHA384);
    /* python confirms the signature math is valid; the C side must
     * still refuse because the issuer key type is unsupported. */
    CHECK("py p384ca math is OK", py_verdict("leaf_p384ca_math") == 1);
    CHECK("leaf by P-384 CA refused", !x509_verify_sig_cert(&leaf_p384ca, &p384ss));

    /* ---- ECDSA-Sig-Value decode edges: 33-byte r (sign pad),
     * 31-byte s (short), and an over-wide magnitude ---- */
    {
        u8 rbig[32], sshort[31];
        for (int i = 0; i < 32; i++) rbig[i] = (u8)(0x80 + i);
        for (int i = 0; i < 31; i++) sshort[i] = (u8)(0x40 + i);
        u8 der[2 + 2 + 33 + 2 + 31];
        der[0] = 0x30; der[1] = (u8)(2 + 33 + 2 + 31);
        der[2] = 0x02; der[3] = 33; der[4] = 0x00;
        memcpy(der + 5, rbig, 32);
        der[37] = 0x02; der[38] = 31;
        memcpy(der + 39, sshort, 31);
        u8 r[32], s[32], want_s[32] = { 0 };
        memcpy(want_s + 1, sshort, 31);
        CHECK("decode 33/31 edge", x509_ecdsa_sig_decode(der, sizeof der, r, s));
        CHECK("decode 33-byte r value", eq(r, rbig, 32));
        CHECK("decode 31-byte s padded", eq(s, want_s, 32));
        der[4] = 0x01;   /* magnitude now 33 significant bytes */
        CHECK("decode over-wide r fails", !x509_ecdsa_sig_decode(der, sizeof der, r, s));
    }

    for (int i = 0; i < 8; i++) free(keep[i]);
    printf("fails: %d\n", fails);
    return fails ? 1 : 0;
}
