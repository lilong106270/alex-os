/* O164 host test, part 1: RSA-PSS verify (src/rsa.c rsa_pss_verify)
 * against live openssl-produced signatures in /tmp/pssvec (driver:
 * tools/test_pss_host.sh). Asserts, for SHA-256 and SHA-384 and two
 * salt lengths each: openssl's signature verifies; a tampered
 * signature, a tampered digest, a wrong stated salt length and a
 * wrong digest algorithm are all rejected. The emLen ==
 * nbytes - 1 representative case (modulus bit length one below a
 * byte boundary) is inherent to 2048-bit keys with bit 2047 clear,
 * which is roughly half of all generated keys.
 *
 * Part 2: the TLS 1.3 key schedule (src/tls13.c helpers) against
 * RFC 8448 section 3's simple 1-RTT handshake: early secret,
 * handshake secret, both handshake traffic secrets, the server
 * handshake key/iv, the server finished key + Finished verify_data,
 * master secret and both application traffic secrets. The expected
 * values below are RFC 8448's printed ones, cross-validated by the
 * driver's python recomputation over the extracted RFC messages
 * before this program runs (single-anchor transcription of either
 * the messages or the secrets alone would not be trusted). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/types.h"
#include "../src/rsa.h"
#include "../src/sha256.h"
#include "../src/sha512.h"
#include "../src/tls13.h"
#include "../src/hmac.h"
#include "../src/hkdf.h"

static int fails;
#define CHECK(name, cond) do { int _c = (cond) ? 1 : 0; printf("%-30s %s\n", name, _c ? "ok" : "FAIL"); if (!_c) fails++; } while (0)
static int nchecks;
#define CHECKN(name, cond) do { nchecks++; CHECK(name, cond); } while (0)

static u8 *slurp(const char *path, long *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    u8 *b = malloc(n ? n : 1);
    if (n && fread(b, 1, n, f) != (size_t)n) { fclose(f); free(b); return 0; }
    fclose(f); *len = n; return b;
}
static bool eq(const u8 *a, const u8 *b, u32 n) { return memcmp(a, b, n) == 0; }
static int hexval(char c) { return c <= '9' ? c - '0' : c <= 'F' ? c - 'A' + 10 : c - 'a' + 10; }
static void unhex(const char *hex, u8 *out, u32 n) {
    for (u32 i = 0; i < n; i++) out[i] = (u8)(hexval(hex[2 * i]) * 16 + hexval(hex[2 * i + 1]));
}

/* ---------------- part 1: PSS ---------------- */
static void pss_one(const char *tag, int alg, int salt) {
    char path[160];
    long mlen, slen;
    snprintf(path, sizeof path, "/tmp/pssvec/mod_%s.bin", tag);
    u8 *mod = slurp(path, &mlen);
    snprintf(path, sizeof path, "/tmp/pssvec/sig_%s.bin", tag);
    u8 *sig = slurp(path, &slen);
    char lbl[64];
    if (!mod || !sig) { snprintf(lbl, sizeof lbl, "pss %s vectors present", tag); CHECK(lbl, 0); free(mod); free(sig); return; }
    rsa_pub_t k;
    snprintf(lbl, sizeof lbl, "pss %s key init", tag);
    CHECK(lbl, rsa_pub_init(&k, mod, (u32)mlen, 65537));
    static const char msg[] = "LongOS PSS test message";
    u8 dgst[48];
    if (alg == 256) { sha256_ctx h; sha256_init(&h); sha256_update(&h, (const u8 *)msg, strlen(msg)); sha256_final(&h, dgst); }
    else { sha384_ctx h; sha384_init(&h); sha384_update(&h, (const u8 *)msg, strlen(msg)); sha384_final(&h, dgst); }
    snprintf(lbl, sizeof lbl, "pss %s verify stated salt", tag);
    CHECK(lbl, rsa_pss_verify(&k, alg, salt, dgst, sig, (u32)slen));
    snprintf(lbl, sizeof lbl, "pss %s verify recovered salt", tag);
    CHECK(lbl, rsa_pss_verify(&k, alg, -1, dgst, sig, (u32)slen));
    u8 bad[600];
    memcpy(bad, sig, slen); bad[slen / 2] ^= 1;
    snprintf(lbl, sizeof lbl, "pss %s tampered sig rejected", tag);
    CHECK(lbl, !rsa_pss_verify(&k, alg, salt, dgst, bad, (u32)slen));
    u8 dg2[48]; memcpy(dg2, dgst, 48); dg2[0] ^= 1;
    snprintf(lbl, sizeof lbl, "pss %s tampered digest rejected", tag);
    CHECK(lbl, !rsa_pss_verify(&k, alg, salt, dg2, sig, (u32)slen));
    snprintf(lbl, sizeof lbl, "pss %s wrong salt rejected", tag);
    CHECK(lbl, !rsa_pss_verify(&k, alg, salt + 4, dgst, sig, (u32)slen));
    snprintf(lbl, sizeof lbl, "pss %s wrong hash rejected", tag);
    CHECK(lbl, !rsa_pss_verify(&k, alg == 256 ? 384 : 256, salt, dgst, sig, (u32)slen));
    free(mod); free(sig);
}

/* ---------------- part 2: RFC 8448 schedule ---------------- */
#include "rfc8448_msgs.h"

static const char X_SHARED[]  = "8bd4054fb55b9d63fdfbacf9f04b9f0d35e6d63f537563efd46272900f89492d";
static const char V_EARLY[]   = "33ad0a1c607ec03b09e6cd9893680ce210adf300aa1f2660e1b22e10f170f92a";
static const char V_DERIVED1[]= "6f2615a108c702c5678f54fc9dbab69716c076189c48250cebeac3576c3611ba";
static const char V_HS[]      = "1dc826e93606aa6fdc0aadc12f741b01046aa6b99f691ed221a9f0ca043fbeac";
static const char V_CHS[]     = "b3eddb126e067f35a780b3abf45e2d8f3b1a950738f52e9600746a0e27a55a21";
static const char V_SHS[]     = "b67b7d690cc16c4e75e54213cb2d37b4e9c912bc" "ded9105d42befd59d391ad38";
static const char V_HSKEY[]   = "3fce516009c21727d0f2e4e86ee403bc";
static const char V_HSIV[]    = "5d313eb2671276ee13000b30";
static const char V_FINKEY[]  = "008d3b66f816ea559f96b537e885c31fc068bf492c652f01f288a1d8cdc19fc8";
static const char V_FIN[]     = "9b9b141d906337fbd2cb" "dc" "e71df4deda4ab42c309572cb7fffee5454b78f0718";
static const char V_DERIVED2[]= "43de77e0c77713859a944db9db2590b53190a65b3ee2e4f12dd7a0bb7ce254b4";
static const char V_MASTER[]  = "18df06843d13a08bf2a449844c5f8a478001bc4d4c627984d5a41da8d0402919";
static const char V_CAP[]     = "9e40646ce79a7f9dc05af8889bce6552875afa0b06df0087f792ebb7c17504a5";
static const char V_SAP[]     = "a11af9f05531f856ad47116b45a950328204b4f44bfb6b3a4b4f1f3fcb631643";

static void schedule(void) {
    const t13_suite_t su = { 0x1301, 32, 16, false };
    u8 expect[48], a[48], b[48];
    sha256_ctx th; u8 thh[32];

    /* early secret = Extract(0, 0) */
    unhex(V_EARLY, expect, 32);
    t13_early_secret(&su, a);
    CHECKN("rfc8448 early secret", eq(a, expect, 32));

    /* derived (empty transcript) off the early secret */
    sha256_init(&th); u8 empty_hash[32]; sha256_final(&th, empty_hash);
    unhex(V_DERIVED1, expect, 32);
    t13_derive_secret_h(&su, a, "derived", empty_hash, b);
    CHECKN("rfc8448 derived #1", eq(b, expect, 32));

    /* handshake secret = Extract(derived, x25519 shared) */
    u8 shared[32]; unhex(X_SHARED, shared, 32);
    hkdf_sha256_extract(b, 32, shared, 32, a);
    unhex(V_HS, expect, 32);
    CHECKN("rfc8448 handshake secret", eq(a, expect, 32));

    /* traffic secrets over Hash(CH || SH) */
    sha256_init(&th); sha256_update(&th, RFC_CH, sizeof RFC_CH);
    sha256_update(&th, RFC_SH, sizeof RFC_SH); sha256_final(&th, thh);
    unhex(V_CHS, expect, 32);
    t13_derive_secret_h(&su, a, "c hs traffic", thh, b);
    CHECKN("rfc8448 c hs traffic", eq(b, expect, 32));
    unhex(V_SHS, expect, 32);
    t13_derive_secret_h(&su, a, "s hs traffic", thh, b);
    CHECKN("rfc8448 s hs traffic", eq(b, expect, 32));
    u8 shs[32]; memcpy(shs, b, 32);

    /* server handshake key / iv: Expand-Label with empty context */
    unhex(V_HSKEY, expect, 16);
    t13_expand_label(&su, shs, "key", 0, 0, b, 16);
    CHECKN("rfc8448 s hs key", eq(b, expect, 16));
    unhex(V_HSIV, expect, 12);
    t13_expand_label(&su, shs, "iv", 0, 0, b, 12);
    CHECKN("rfc8448 s hs iv", eq(b, expect, 12));

    /* finished key + server Finished verify_data over
     * Hash(CH || SH || EncryptedExtensions || Certificate ||
     * CertificateVerify) — the messages are RFC_MSGS[0..621). */
    unhex(V_FINKEY, expect, 32);
    t13_expand_label(&su, shs, "finished", 0, 0, b, 32);
    CHECKN("rfc8448 finished key", eq(b, expect, 32));
    u8 fkey[32]; memcpy(fkey, b, 32);
    sha256_init(&th); sha256_update(&th, RFC_CH, sizeof RFC_CH);
    sha256_update(&th, RFC_SH, sizeof RFC_SH);
    sha256_update(&th, RFC_MSGS, 621); sha256_final(&th, thh);
    hmac_sha256(fkey, 32, thh, 32, b);
    unhex(V_FIN, expect, 32);
    CHECKN("rfc8448 finished verify_data", eq(b, expect, 32));

    /* master secret chain */
    sha256_init(&th); sha256_final(&th, empty_hash);
    unhex(V_DERIVED2, expect, 32);
    t13_derive_secret_h(&su, a, "derived", empty_hash, b);
    CHECKN("rfc8448 derived #2", eq(b, expect, 32));
    u8 zeros[32] = { 0 };
    hkdf_sha256_extract(b, 32, zeros, 32, a);
    unhex(V_MASTER, expect, 32);
    CHECKN("rfc8448 master secret", eq(a, expect, 32));

    /* application traffic secrets over the full transcript
     * (RFC_MSGS is EE || Certificate || CV || Finished, 657 B) */
    sha256_init(&th); sha256_update(&th, RFC_CH, sizeof RFC_CH);
    sha256_update(&th, RFC_SH, sizeof RFC_SH);
    sha256_update(&th, RFC_MSGS, sizeof RFC_MSGS); sha256_final(&th, thh);
    unhex(V_CAP, expect, 32);
    t13_derive_secret_h(&su, a, "c ap traffic", thh, b);
    CHECKN("rfc8448 c ap traffic", eq(b, expect, 32));
    unhex(V_SAP, expect, 32);
    t13_derive_secret_h(&su, a, "s ap traffic", thh, b);
    CHECKN("rfc8448 s ap traffic", eq(b, expect, 32));
}

int main(void) {
    pss_one("rsa2048_sha256_s32", 256, 32);
    pss_one("rsa2048_sha256_s20", 256, 20);
    pss_one("rsa2048_sha384_s48", 384, 48);
    pss_one("rsa2048_sha384_s20", 384, 20);
    schedule();
    printf("checks: %d (schedule: %d)\n", 6 * 4 + nchecks, nchecks);
    if (fails) { printf("PSS+SCHEDULE HOST SUITE: %d FAIL\n", fails); return 1; }
    printf("PSS+SCHEDULE HOST SUITE: PASS\n");
    return 0;
}
