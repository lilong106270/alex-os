/* O163 step 1 host test: P-256 primitives vs independent vectors.
 * Files in /tmp/ecvec are produced by tools/test_ec_host.sh with
 * openssl (ECDSA key + signature) and python3 (pure-python integer
 * EC arithmetic for base_mul / ECDH expectations). Asserts:
 * base-point multiplication (k = 1, 2, random), on-curve checks,
 * ECDSA verify (openssl vector + tamper/digest/range negatives +
 * the RFC 6979 A.2.5 anchor vector), ECDH both directions vs python,
 * and the wall time of 3 verifies. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../src/types.h"
#include "../src/ec.h"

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
static bool load32(const char *name, u8 out[32]) {
    char path[128];
    snprintf(path, sizeof path, "/tmp/ecvec/%s", name);
    long n; u8 *b = slurp(path, &n);
    if (!b || n != 32) { free(b); return false; }
    memcpy(out, b, 32); free(b); return true;
}
static bool eq(const u8 *a, const u8 *b, u32 n) { return memcmp(a, b, n) == 0; }
static int hexval(char c) { return c <= '9' ? c - '0' : c <= 'F' ? c - 'A' + 10 : c - 'a' + 10; }
static void unhex32(const char *hex, u8 out[32]) {
    for (int i = 0; i < 32; i++) out[i] = (u8)(hexval(hex[2 * i]) * 16 + hexval(hex[2 * i + 1]));
}

/* RFC 6979 appendix A.2.5, P-256 with SHA-256, message "sample".
 * Source: RFC 6979, section A.2.5 (public key U and signature r, s). */
static const char RFC_UX[] = "60FED4BA255A9D31C961EB74C6356D68C049B8923B61FA6CE669622E60F29FB6";
static const char RFC_UY[] = "7903FE1008B8BC99A41AE9E95628BC64F2F1B20C2D7E9F5177A3C294D4462299";
static const char RFC_R[]  = "EFD48B2AACB6A8FD1140DD9CD45E81D69D2C877B56AAF991C34D0EA84EAF3716";
static const char RFC_S[]  = "F7CB1C942D657C41D436C7A1B6E29F65F3E900DBB9AFF4064DC4AB2F843ACDA8";

int main(void) {
    u8 gx[32], gy[32];
    CHECK("vec gx/gy load", load32("gx.bin", gx) && load32("gy.bin", gy));

    /* 1. base-point multiplication vs pure-python EC */
    {
        static const char *tags[3] = { "1", "2", "r" };
        for (int t = 0; t < 3; t++) {
            char name[64], nm[32];
            u8 k[32], ex[32], ey[32], ox[32], oy[32];
            snprintf(name, sizeof name, "k%s.bin", tags[t]);
            bool ok = load32(name, k);
            snprintf(name, sizeof name, "k%s_x.bin", tags[t]);
            ok = ok && load32(name, ex);
            snprintf(name, sizeof name, "k%s_y.bin", tags[t]);
            ok = ok && load32(name, ey);
            snprintf(nm, sizeof nm, "base_mul k=%s", tags[t]);
            CHECK(nm, ok && ec_p256_base_mul(ox, oy, k) && eq(ox, ex, 32) && eq(oy, ey, 32));
        }
        /* generic scalarmult on G must match base_mul for the random k */
        u8 k[32], ex[32], ey[32], ox[32], oy[32];
        bool ok = load32("kr.bin", k) && load32("kr_x.bin", ex) && load32("kr_y.bin", ey);
        CHECK("scalarmult G == base", ok && ec_p256_scalarmult(ox, oy, k, gx, gy)
              && eq(ox, ex, 32) && eq(oy, ey, 32));
        /* k = 0 rejected */
        u8 zero[32] = { 0 };
        CHECK("base_mul k=0 rejected", !ec_p256_base_mul(ox, oy, zero));
    }

    /* 5. point validation */
    {
        u8 bad[32];
        memcpy(bad, gy, 32);
        bad[31] = (u8)(bad[31] + 1);        /* Gy + 1 (no carry: Gy ends 0xF5) */
        CHECK("G on curve", ec_p256_point_on_curve(gx, gy));
        CHECK("(Gx, Gy+1) rejected", !ec_p256_point_on_curve(gx, bad));
    }

    /* 2./3. ECDSA verify: openssl vector + negatives + timing */
    {
        u8 px[32], py[32], dg[32], dg2[32], r[32], s[32], nn[32];
        bool ok = load32("pub_x.bin", px) && load32("pub_y.bin", py)
               && load32("digest.bin", dg) && load32("digest2.bin", dg2)
               && load32("r.bin", r) && load32("s.bin", s) && load32("n.bin", nn);
        CHECK("vec ecdsa load", ok);

        clock_t t0 = clock();
        bool v1 = ec_p256_ecdsa_verify(px, py, dg, r, s);
        bool v2 = ec_p256_ecdsa_verify(px, py, dg, r, s);
        bool v3 = ec_p256_ecdsa_verify(px, py, dg, r, s);
        clock_t t1 = clock();
        long ms = (long)((t1 - t0) * 1000 / CLOCKS_PER_SEC);
        printf("%-24s %ld ms (3 verifies)\n", "ecdsa verify time", ms);
        CHECK("ecdsa openssl verify", v1 && v2 && v3);
        CHECK("verify time < 5s", ms < 5000);

        u8 bad[32];
        memcpy(bad, s, 32); bad[17] ^= 0x01;
        CHECK("ecdsa tampered s", !ec_p256_ecdsa_verify(px, py, dg, r, bad));
        CHECK("ecdsa wrong digest", !ec_p256_ecdsa_verify(px, py, dg2, r, s));
        u8 zero[32] = { 0 };
        CHECK("ecdsa r = 0", !ec_p256_ecdsa_verify(px, py, dg, zero, s));
        CHECK("ecdsa s = 0", !ec_p256_ecdsa_verify(px, py, dg, r, zero));
        CHECK("ecdsa r = n", !ec_p256_ecdsa_verify(px, py, dg, nn, s));
        CHECK("ecdsa s = n", !ec_p256_ecdsa_verify(px, py, dg, r, nn));
    }

    /* 4. RFC 6979 A.2.5 anchor vector: message "sample", SHA-256 */
    {
        u8 ux[32], uy[32], r[32], s[32], dg[32];
        unhex32(RFC_UX, ux); unhex32(RFC_UY, uy);
        unhex32(RFC_R, r);   unhex32(RFC_S, s);
        /* SHA-256("sample"), from RFC 6979 A.2.5 (h1) */
        unhex32("AF2BDBE1AA9B6EC1E2ADE1D694F41FC71A831D0268E9891562113D8A62ADD1BF", dg);
        CHECK("rfc6979 A.2.5 verify", ec_p256_ecdsa_verify(ux, uy, dg, r, s));
    }

    /* 6. ECDH vs python, both directions */
    {
        u8 da[32], db[32], pax[32], pay[32], pbx[32], pby[32], sh[32], got[32];
        bool ok = load32("priv_a.bin", da) && load32("priv_b.bin", db)
               && load32("puba_x.bin", pax) && load32("puba_y.bin", pay)
               && load32("pubb_x.bin", pbx) && load32("pubb_y.bin", pby)
               && load32("shared.bin", sh);
        CHECK("vec ecdh load", ok);
        CHECK("ecdh a->b", ok && ec_p256_ecdh(got, da, pbx, pby) && eq(got, sh, 32));
        CHECK("ecdh b->a", ok && ec_p256_ecdh(got, db, pax, pay) && eq(got, sh, 32));
        u8 zero[32] = { 0 };
        CHECK("ecdh priv 0 rejected", !ec_p256_ecdh(got, zero, pbx, pby));
    }

    printf(fails ? "EC HOST TEST: FAIL (%d)\n" : "EC HOST TEST: PASS\n", fails);
    return fails != 0;
}
