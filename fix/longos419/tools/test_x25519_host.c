/* O163 step 2 host test: X25519 vs RFC 7748 official vectors and a
 * pure-python independent ladder (vectors in /tmp/xvec, produced by
 * tools/test_x25519_host.sh; the python implementation self-asserts
 * against the RFC vectors before generating anything). Asserts:
 * RFC 7748 5.2 vectors 1+2, RFC 7748 6.1 DH example (C vs RFC hex vs
 * python files, three-way), random scalar/u pairs vs python, the
 * 5.2 iteration vector at 1 and 1000 iterations, the u bit-255
 * masking boundary, caller-buffer immutability, and timing. */
#define _POSIX_C_SOURCE 199309L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../src/types.h"
#include "../src/x25519.h"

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
static bool load32(const char *name, u8 out[32]) {
    char path[128];
    snprintf(path, sizeof path, "/tmp/xvec/%s", name);
    long n; u8 *b = slurp(path, &n);
    if (!b || n != 32) { free(b); return false; }
    memcpy(out, b, 32); free(b); return true;
}
static bool eq(const u8 *a, const u8 *b, u32 n) { return memcmp(a, b, n) == 0; }
static int hexval(char c) { return c <= '9' ? c - '0' : c <= 'F' ? c - 'A' + 10 : c - 'a' + 10; }
static void unhex32(const char *hex, u8 out[32]) {
    for (int i = 0; i < 32; i++) out[i] = (u8)(hexval(hex[2 * i]) * 16 + hexval(hex[2 * i + 1]));
}

/* RFC 7748 section 5.2 test vectors (byte strings as printed). */
static const char V1_K[] = "a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4";
static const char V1_U[] = "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c";
static const char V1_O[] = "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552";
static const char V2_K[] = "4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d";
static const char V2_U[] = "e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493";
static const char V2_O[] = "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957";
/* RFC 7748 section 6.1 Diffie-Hellman example. */
static const char ALICE_PRIV[] = "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a";
static const char ALICE_PUB[]  = "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a";
static const char BOB_PRIV[]   = "5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb";
static const char BOB_PUB[]    = "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f";
static const char SHARED[]     = "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742";
/* RFC 7748 section 5.2 iterated vector, k = u = 9 initially. */
static const char ITER1[]    = "422c8e7a6227d7bca1350b3e2bb7279f7897b87bb6854b783c60e80311ae3079";
static const char ITER1000[] = "684cf59ba83309552800ef566f2f4d3c1c3887c49360e3875f2eb94d99532c51";

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

int main(void) {
    u8 k[32], u[32], exp[32], out[32], out2[32];

    /* 1. RFC 7748 5.2 vectors */
    unhex32(V1_K, k); unhex32(V1_U, u); unhex32(V1_O, exp);
    CHECK("rfc5.2 vector 1", x25519(out, k, u) && eq(out, exp, 32));
    unhex32(V2_K, k); unhex32(V2_U, u); unhex32(V2_O, exp);
    CHECK("rfc5.2 vector 2", x25519(out, k, u) && eq(out, exp, 32));

    /* 2. boundary: u bit 255 set must be ignored (vector 1 again) */
    unhex32(V1_K, k); unhex32(V1_U, u); unhex32(V1_O, exp);
    u[31] |= 0x80;
    CHECK("u bit255 masked", x25519(out, k, u) && eq(out, exp, 32));

    /* 3. caller buffers are not modified (clamp works on a copy) */
    {
        u8 k0[32], u0[32];
        unhex32(V1_K, k); unhex32(V1_U, u);
        memcpy(k0, k, 32); memcpy(u0, u, 32);
        (void)x25519(out, k, u);
        CHECK("inputs unmodified", eq(k, k0, 32) && eq(u, u0, 32));
    }

    /* 4. RFC 7748 6.1: C vs RFC hex (hardcoded) */
    {
        u8 ap[32], bp[32], sh[32];
        unhex32(ALICE_PRIV, k);
        CHECK("6.1 alice pub (rfc)", x25519_base(out, k));
        unhex32(ALICE_PUB, exp);
        CHECK("6.1 alice pub value", eq(out, exp, 32));
        memcpy(ap, out, 32);
        unhex32(BOB_PRIV, k);
        (void)x25519_base(out, k);
        unhex32(BOB_PUB, exp);
        CHECK("6.1 bob pub value", eq(out, exp, 32));
        memcpy(bp, out, 32);
        unhex32(ALICE_PRIV, k);
        CHECK("6.1 shared a->b", x25519(sh, k, bp));
        unhex32(BOB_PRIV, k);
        CHECK("6.1 shared b->a", x25519(out2, k, ap) && eq(out2, sh, 32));
        unhex32(SHARED, exp);
        CHECK("6.1 shared value (rfc)", eq(sh, exp, 32));
    }

    /* 5. RFC 7748 6.1: python files agree (three-way) */
    {
        u8 pk[32], pk2[32];
        bool ok = load32("alice_pub_py.bin", pk) && load32("bob_pub_py.bin", pk2)
               && load32("shared_py.bin", exp);
        unhex32(ALICE_PUB, out); unhex32(BOB_PUB, out2);
        CHECK("6.1 python files == rfc", ok && eq(pk, out, 32) && eq(pk2, out2, 32));
        unhex32(SHARED, out);
        CHECK("6.1 python shared == rfc", eq(exp, out, 32));
    }

    /* 6. random scalar/u pairs vs the python ladder */
    for (int i = 0; i < 5; i++) {
        char name[64], nm[40];
        snprintf(name, sizeof name, "r%d_k.bin", i);
        bool ok = load32(name, k);
        snprintf(name, sizeof name, "r%d_u.bin", i);
        ok = ok && load32(name, u);
        snprintf(name, sizeof name, "r%d_o.bin", i);
        ok = ok && load32(name, exp);
        snprintf(nm, sizeof nm, "random pair %d vs python", i);
        CHECK(nm, ok && x25519(out, k, u) && eq(out, exp, 32));
    }

    /* 7. iteration vector: 1 and 1000 iterations */
    {
        u8 kk[32], uu[32];
        memset(kk, 0, 32); memset(uu, 0, 32);
        kk[0] = 9; uu[0] = 9;
        double t0 = now_ms();
        (void)x25519(out, kk, uu);
        unhex32(ITER1, exp);
        CHECK("iter 1", eq(out, exp, 32));
        for (int i = 1; i < 1000; i++) {
            memcpy(uu, kk, 32);
            memcpy(kk, out, 32);
            (void)x25519(out, kk, uu);
        }
        double dt = now_ms() - t0;
        unhex32(ITER1000, exp);
        CHECK("iter 1000", eq(out, exp, 32));
        printf("%-28s %.1f ms total\n", "iter 1000 wall time", dt);
    }

    /* 8. low-order peer point: u = 0 gives all-zero output, false */
    {
        u8 zero[32];
        memset(zero, 0, 32);
        unhex32(ALICE_PRIV, k);
        bool nz = x25519(out, k, zero);
        CHECK("u=0 -> zero + false", !nz && x25519_output_all_zero(out));
    }

    /* 9. timing: single x25519_base */
    {
        unhex32(ALICE_PRIV, k);
        (void)x25519_base(out, k);           /* warm-up */
        double t0 = now_ms();
        (void)x25519_base(out, k);
        double single = now_ms() - t0;
        t0 = now_ms();
        for (int i = 0; i < 100; i++) (void)x25519_base(out, k);
        double avg = (now_ms() - t0) / 100.0;
        printf("%-28s %.3f ms single, %.3f ms avg/100\n", "x25519_base timing", single, avg);
        CHECK("timing < 50 ms", avg < 50.0);
    }

    printf("X25519 HOST SUITE: %s (%d fails)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
