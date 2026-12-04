/* O213 host test: P-384 primitives vs independent vectors.
 * Files in /tmp/ec384vec are produced by tools/test_ec384_host.sh with
 * openssl (ECDSA key + signatures) and python3 (pure-python integer
 * EC arithmetic for base_mul / ECDH expectations; the domain constants
 * in ec384.c are also cross-checked against the OpenSSL explicit
 * parameter dump there). Asserts: base-point multiplication
 * (k = 1, 2, random), on-curve checks, ECDSA verify (two openssl
 * vectors + tamper/digest/range negatives + timing), ECDH both
 * directions vs python. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../src/types.h"
#include "../src/ec384.h"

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
static bool load48(const char *name, u8 out[48]) {
    char path[128];
    snprintf(path, sizeof path, "/tmp/ec384vec/%s", name);
    long n; u8 *b = slurp(path, &n);
    if (!b || n != 48) { free(b); return false; }
    memcpy(out, b, 48); free(b); return true;
}
static bool eq(const u8 *a, const u8 *b, u32 n) { return memcmp(a, b, n) == 0; }

int main(void) {
    u8 gx[48], gy[48];
    CHECK("vec gx/gy load", load48("gx.bin", gx) && load48("gy.bin", gy));

    /* 1. base-point multiplication vs pure-python EC */
    {
        static const char *tags[3] = { "1", "2", "r" };
        for (int t = 0; t < 3; t++) {
            char name[64], nm[32];
            u8 k[48], ex[48], ey[48], ox[48], oy[48];
            snprintf(name, sizeof name, "k%s.bin", tags[t]);
            bool ok = load48(name, k);
            snprintf(name, sizeof name, "k%s_x.bin", tags[t]);
            ok = ok && load48(name, ex);
            snprintf(name, sizeof name, "k%s_y.bin", tags[t]);
            ok = ok && load48(name, ey);
            snprintf(nm, sizeof nm, "base_mul k=%s", tags[t]);
            CHECK(nm, ok && ec_p384_base_mul(ox, oy, k) && eq(ox, ex, 48) && eq(oy, ey, 48));
        }
        /* generic scalarmult on G must match base_mul for the random k */
        u8 k[48], ex[48], ey[48], ox[48], oy[48];
        bool ok = load48("kr.bin", k) && load48("kr_x.bin", ex) && load48("kr_y.bin", ey);
        CHECK("scalarmult G == base", ok && ec_p384_scalarmult(ox, oy, k, gx, gy)
              && eq(ox, ex, 48) && eq(oy, ey, 48));
        /* k = 0 rejected */
        u8 zero[48] = { 0 };
        CHECK("base_mul k=0 rejected", !ec_p384_base_mul(ox, oy, zero));
    }

    /* 5. point validation */
    {
        u8 bad[48];
        memcpy(bad, gy, 48);
        bad[47] = (u8)(bad[47] + 1);        /* Gy + 1 (no carry: Gy ends 0x5F) */
        CHECK("G on curve", ec_p384_point_on_curve(gx, gy));
        CHECK("(Gx, Gy+1) rejected", !ec_p384_point_on_curve(gx, bad));
    }

    /* 2./3. ECDSA verify: two openssl vectors + negatives + timing */
    {
        u8 px[48], py[48], dg[48], dg2[48], dgw[48], r[48], s[48], r2[48], s2[48], nn[48];
        bool ok = load48("pub_x.bin", px) && load48("pub_y.bin", py)
               && load48("digest.bin", dg) && load48("digest2.bin", dg2)
               && load48("digest_wrong.bin", dgw)
               && load48("r.bin", r) && load48("s.bin", s)
               && load48("r2.bin", r2) && load48("s2.bin", s2) && load48("n.bin", nn);
        CHECK("vec ecdsa load", ok);

        clock_t t0 = clock();
        bool v1 = ec_p384_ecdsa_verify(px, py, dg, r, s);
        bool v2 = ec_p384_ecdsa_verify(px, py, dg2, r2, s2);
        bool v3 = ec_p384_ecdsa_verify(px, py, dg, r, s);
        clock_t t1 = clock();
        long ms = (long)((t1 - t0) * 1000 / CLOCKS_PER_SEC);
        printf("%-24s %ld ms (3 verifies)\n", "ecdsa verify time", ms);
        CHECK("ecdsa openssl verify #1", v1);
        CHECK("ecdsa openssl verify #2", v2);
        CHECK("ecdsa openssl verify #1 again", v3);
        CHECK("verify time < 10s", ms < 10000);

        u8 bad[48];
        memcpy(bad, s, 48); bad[17] ^= 0x01;
        CHECK("ecdsa tampered s", !ec_p384_ecdsa_verify(px, py, dg, r, bad));
        CHECK("ecdsa wrong digest", !ec_p384_ecdsa_verify(px, py, dgw, r, s));
        CHECK("ecdsa sig/digest crossed", !ec_p384_ecdsa_verify(px, py, dg2, r, s));
        u8 zero[48] = { 0 };
        CHECK("ecdsa r = 0", !ec_p384_ecdsa_verify(px, py, dg, zero, s));
        CHECK("ecdsa s = 0", !ec_p384_ecdsa_verify(px, py, dg, r, zero));
        CHECK("ecdsa r = n", !ec_p384_ecdsa_verify(px, py, dg, nn, s));
        CHECK("ecdsa s = n", !ec_p384_ecdsa_verify(px, py, dg, r, nn));
    }

    /* 6. ECDH vs python, both directions */
    {
        u8 da[48], db[48], pax[48], pay[48], pbx[48], pby[48], sh[48], got[48];
        bool ok = load48("priv_a.bin", da) && load48("priv_b.bin", db)
               && load48("puba_x.bin", pax) && load48("puba_y.bin", pay)
               && load48("pubb_x.bin", pbx) && load48("pubb_y.bin", pby)
               && load48("shared.bin", sh);
        CHECK("vec ecdh load", ok);
        CHECK("ecdh a->b", ok && ec_p384_ecdh(got, da, pbx, pby) && eq(got, sh, 48));
        CHECK("ecdh b->a", ok && ec_p384_ecdh(got, db, pax, pay) && eq(got, sh, 48));
        u8 zero[48] = { 0 };
        CHECK("ecdh priv 0 rejected", !ec_p384_ecdh(got, zero, pbx, pby));
    }

    printf(fails ? "EC384 HOST TEST: FAIL (%d)\n" : "EC384 HOST TEST: PASS\n", fails);
    return fails != 0;
}
