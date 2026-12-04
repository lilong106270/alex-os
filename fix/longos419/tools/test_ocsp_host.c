/* O213 host test: OCSP stapling verification on the o213 test assets.
 * Files in /tmp/ocspvec are copied from ~/workspace/.scratch-o61/o213-tls/
 * and anchored by tools/test_ocsp_host.sh with python3 cryptography.
 * Asserts: good (byName + byKey responder IDs) and delegated-responder
 * responses verify; expired / revoked / wrong-serial / wrong-leaf /
 * wrong-issuer / tampered / garbage / truncated responses all fail. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../src/types.h"
#include "../src/x509.h"
#include "../src/ocsp.h"

/* Host stub: the guest rtc_epoch_now reads CMOS; here, wall time. */
u64 rtc_epoch_now(void) { return (u64)time(0); }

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

#define V "/tmp/ocspvec/"
static bool load_cert(const char *name, x509_cert_t *c, u8 **keep) {
    char path[128];
    snprintf(path, sizeof path, V "%s.der", name);
    long n; u8 *der = slurp(path, &n);
    if (!der) return false;
    *keep = der;
    return x509_parse(c, der, (u32)n);
}

int main(void) {
    static x509_cert_t root, leaf, leaf256, resp;
    u8 *keep[4] = { 0 };
    CHECK("parse root384", load_cert("root384", &root, &keep[0]));
    CHECK("parse leaf384", load_cert("leaf384", &leaf, &keep[1]));
    CHECK("parse leaf384_sha256", load_cert("leaf384_sha256", &leaf256, &keep[2]));
    CHECK("parse responder384", load_cert("responder384", &resp, &keep[3]));

    struct { const char *file; bool want; } cases[] = {
        { "ocsp_good.der", true },
        { "ocsp_good_bykey.der", true },
        { "ocsp_delegated.der", true },
        { "ocsp_expired.der", false },
        { "ocsp_revoked.der", false },
        { "ocsp_wrong_serial.der", false },
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        char path[128];
        snprintf(path, sizeof path, V "%s", cases[i].file);
        long n; u8 *der = slurp(path, &n);
        char nm[64];
        snprintf(nm, sizeof nm, "%s -> %s", cases[i].file, cases[i].want ? "true" : "false");
        CHECK(nm, der && ocsp_verify_staple(der, (u32)n, &leaf, &root) == cases[i].want);
        free(der);
    }
    /* wrong leaf (different serial), wrong issuer, tamper, garbage */
    {
        long n; u8 *der = slurp(V "ocsp_good.der", &n);
        CHECK("good vs wrong leaf", der && !ocsp_verify_staple(der, (u32)n, &leaf256, &root));
        CHECK("good vs wrong issuer", der && !ocsp_verify_staple(der, (u32)n, &leaf, &resp));
        if (der) {
            der[100] ^= 0x01;   /* inside tbsResponseData: breaks the signature */
            CHECK("good tampered", !ocsp_verify_staple(der, (u32)n, &leaf, &root));
            der[100] ^= 0x01;
            CHECK("good truncated", !ocsp_verify_staple(der, (u32)n - 10, &leaf, &root));
        }
        free(der);
    }
    CHECK("empty input", !ocsp_verify_staple(0, 0, &leaf, &root));
    {
        u8 garbage[16] = { 0x30, 0x0E, 0x02, 0x01, 0x05, 0x05, 0x00, 0x30, 0x00, 0, 0, 0, 0, 0, 0, 0 };
        CHECK("garbage input", !ocsp_verify_staple(garbage, sizeof garbage, &leaf, &root));
    }

    printf(fails ? "OCSP HOST TEST: FAIL (%d)\n" : "OCSP HOST TEST: PASS\n", fails);
    return fails != 0;
}
