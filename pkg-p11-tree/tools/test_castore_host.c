/* O166 host pre-test: the real src/x509.c against (a) the host's
 * public CA bundle framed as /CA.BND (counts: how many roots the
 * minimal parser accepts, how many carry BasicConstraints CA, how
 * many have a usable key) and (b) the o166 acceptance hierarchy
 * (rootA -> interA -> leaf1, rootA -> leafDirect, stranger leafB):
 * x509_store_anchor verdicts for the full chain, the two-tier
 * chain, the broken chain and the stranger root. Files in
 * /tmp/castore are produced by the o166 workbench (openssl DER
 * conversions + a python framing of the bundles). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/types.h"
#include "../src/x509.h"

static int fails;
#define CHECK(name, cond) do { int _c = (cond) ? 1 : 0; printf("%-30s %s\n", name, _c ? "ok" : "FAIL"); if (!_c) fails++; } while (0)

static u8 *slurp(const char *path, long *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    u8 *b = malloc(n);
    if (fread(b, 1, n, f) != (size_t)n) { fclose(f); free(b); return 0; }
    fclose(f); *len = n; return b;
}

#define V "/tmp/castore/"
static bool load_cert(const char *name, x509_cert_t *c, u8 **keep) {
    char path[160];
    snprintf(path, sizeof path, V "%s.der", name);
    long n; u8 *der = slurp(path, &n);
    if (!der) return false;
    *keep = der;
    return x509_parse(c, der, (u32)n);
}

int main(void) {
    long blen; u8 *bnd = slurp(V "CA.BND", &blen);
    if (!bnd) { printf("no CA.BND\n"); return 1; }
    u32 total = 0, parsed = 0, isca = 0, keyok = 0, rsa = 0, ecp256 = 0;
    u32 off = 0; bool framing_ok = true;
    static x509_cert_t c;
    while (off + 3 <= (u32)blen) {
        u32 cl = ((u32)bnd[off] << 16) | ((u32)bnd[off + 1] << 8) | bnd[off + 2];
        off += 3;
        if (cl == 0 || cl > (u32)blen - off) { framing_ok = false; break; }
        total++;
        if (x509_parse(&c, bnd + off, cl)) {
            parsed++;
            if (c.is_ca) isca++;
            if (c.key_alg == X509_KEY_RSA) { keyok++; rsa++; }
            else if (c.key_alg == X509_KEY_EC_P256) { keyok++; ecp256++; }
        }
        off += cl;
    }
    if (off != (u32)blen) framing_ok = false;
    printf("bundle: entries=%u parsed=%u is_ca=%u key_ok=%u (rsa=%u ecp256=%u) bytes=%ld\n",
           total, parsed, isca, keyok, rsa, ecp256, blen);
    CHECK("framing exact", framing_ok);
    CHECK("entries == 124", total == 124);
    CHECK("parsed >= 110", parsed >= 110);
    CHECK("is_ca >= 100", isca >= 100);

    /* o166 hierarchy against a store that has rootA (+ public roots) */
    u8 *k1, *k2, *k3, *k4, *k5;
    static x509_cert_t rootA, interA, leaf1, leafD, leafB, anch;
    CHECK("parse rootA", load_cert("rootA", &rootA, &k1));
    CHECK("parse interA", load_cert("interA", &interA, &k2));
    CHECK("parse leaf1", load_cert("leaf1", &leaf1, &k3));
    CHECK("parse leafDirect", load_cert("leafDirect", &leafD, &k4));
    CHECK("parse leafB", load_cert("leafB", &leafB, &k5));
    CHECK("rootA is_ca", rootA.is_ca == 1);
    CHECK("interA is_ca", interA.is_ca == 1);
    CHECK("leaf1 not ca", leaf1.is_ca == 0);
    CHECK("anchor(interA)=rootA", x509_store_anchor(&interA, bnd, (u32)blen, &anch) &&
          anch.subject_len == rootA.subject_len &&
          memcmp(anch.subject, rootA.subject, anch.subject_len) == 0);
    CHECK("anchor(leafDirect)=rootA", x509_store_anchor(&leafD, bnd, (u32)blen, &anch));
    CHECK("anchor(leaf1)=none (broken)", !x509_store_anchor(&leaf1, bnd, (u32)blen, &anch));
    CHECK("anchor(leafB)=none (stranger)", !x509_store_anchor(&leafB, bnd, (u32)blen, &anch));
    CHECK("anchor(rootA)=itself", x509_store_anchor(&rootA, bnd, (u32)blen, &anch));
    printf(fails ? "CASTORE HOST: FAIL (%d)\n" : "CASTORE HOST: PASS\n", fails);
    return fails ? 1 : 0;
}
