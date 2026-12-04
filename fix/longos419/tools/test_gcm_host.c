/* O163 step 3 host test: AES-256, AES-GCM, SHA-384, HMAC-SHA384 and
 * HKDF vs independent vectors. Files in /tmp/gcmvec are produced by
 * tools/test_gcm_host.sh with openssl (AES-256-ECB) and python3
 * (cryptography AESGCM, hashlib, hand-rolled RFC 5869 HKDF). The
 * hardcoded anchors below are transcribed from the standards:
 * FIPS-197 (AES), FIPS 180-4 (SHA-384), NIST SP 800-38D / the GCM
 * spec test cases 1/3/4, draft-mcgrew-gcm-test-01 (AES-256 ESP case)
 * and RFC 5869 test cases 1/6 — and the generator re-derives every
 * hardcoded GCM/HKDF/SHA-384 expectation with the independent python
 * implementation before this program runs, so a transcription slip
 * fails the suite at generation time, not silently here. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../src/types.h"
#include "../src/aes.h"
#include "../src/gcm.h"
#include "../src/sha512.h"
#include "../src/hmac.h"
#include "../src/hkdf.h"

static int fails;
#define CHECK(name, cond) do { int _c = (cond) ? 1 : 0; printf("%-30s %s\n", name, _c ? "ok" : "FAIL"); if (!_c) fails++; } while (0)

static u8 *slurp(const char *name, long *len) {
    char path[160];
    snprintf(path, sizeof path, "/tmp/gcmvec/%s", name);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    u8 *b = malloc(n > 0 ? n : 1);
    if (n > 0 && fread(b, 1, n, f) != (size_t)n) { fclose(f); free(b); return 0; }
    fclose(f); *len = n; return b;
}
static bool eq(const u8 *a, const u8 *b, u32 n) { return memcmp(a, b, n) == 0; }
static int hexval(char c) { return c <= '9' ? c - '0' : c <= 'F' ? c - 'A' + 10 : c - 'a' + 10; }
static u32 unhex(const char *hex, u8 *out) {
    u32 n = 0;
    while (hex[2 * n]) { out[n] = (u8)(hexval(hex[2 * n]) * 16 + hexval(hex[2 * n + 1])); n++; }
    return n;
}

/* ---- hardcoded standard vectors (see header comment) ---- */
static const char FIPS_PT[] = "00112233445566778899aabbccddeeff";
static const char A128_KEY[] = "000102030405060708090a0b0c0d0e0f";
static const char A128_CT[]  = "69c4e0d86a7b0430d8cdb78070b4c55a";
static const char A256_KEY[] = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";
static const char A256_CT[]  = "8ea2b7ca516745bfeafc49904b496089";

static const char S384_ABC[] =
    "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded163"
    "1a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7";
static const char S384_MSG112[] =
    "abcdefghbcdefghicdefghijdefghijkefghijklfghijklm"
    "ghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqr"
    "smnopqrstnopqrstu";
static const char S384_112[] =
    "09330c33f71147e83d192fc782cd1b4753111b173b3b05d2"
    "2fa08086e3b0f712fcc7c71a557e2db966c3e9fa91746039";

/* GCM spec test case 3: AES-128, no AAD, 64-byte plaintext. */
static const char G3_KEY[] = "feffe9928665731c6d6a8f9467308308";
static const char G3_IV[]  = "cafebabefacedbaddecaf888";
static const char G3_PT[]  =
    "d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
    "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b391aafd255";
static const char G3_CT[]  =
    "42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e"
    "21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091473f5985";
static const char G3_TAG[] = "4d5c2af327cd64a62cf35abd2ba6fab4";
/* GCM spec test case 4: AES-128, 20-byte AAD, 60-byte plaintext. */
static const char G4_AAD[] = "feedfacedeadbeeffeedfacedeadbeefabaddad2";
static const char G4_PT[]  =
    "d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
    "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39";
static const char G4_CT[]  =
    "42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e"
    "21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091";
static const char G4_TAG[] = "5bc94fbc3221a5db94fae95ae7121a47";
/* draft-mcgrew-gcm-test-01 AES-GCM-ESP case: AES-256, 8-byte AAD,
 * 52-byte plaintext. */
static const char GM_KEY[] =
    "abbccddef00112233445566778899aababbccddef00112233445566778899aab";
static const char GM_IV[]  = "112233440102030405060708";
static const char GM_AAD[] = "4a2cbfe300000002";
static const char GM_PT[]  =
    "4500003069a6400080062690c0a801029389155e0a9e008b2dc57ee000000000"
    "7002400020bf0000020405b40101040201020201";
static const char GM_CT[]  =
    "ff425c9b724599df7a3bcd510194e00d6a78107f1b0b1cbf06efae9d65a5d763"
    "748a637985771d347f0545659f14e99def842d8e";
static const char GM_TAG[] = "b335f4eecfdbf831824b4c4915956c96";

/* RFC 5869 test case 1 (SHA-256) and case 6 (SHA-256, no salt/info). */
static const char HK1_SALT[] = "000102030405060708090a0b0c";
static const char HK1_INFO[] = "f0f1f2f3f4f5f6f7f8f9";
static const char HK1_PRK[]  = "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5";
static const char HK1_OKM[]  =
    "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf"
    "34007208d5b887185865";
static const char HK6_PRK[]  = "19ef24a32c717b167f33a91d6f648bdf96596776afdb6377ac434c1c293ccb04";
static const char HK6_OKM[]  =
    "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d"
    "9d201395faa4b61a96c8";

static void test_aes(void) {
    u8 key[32], pt[16], ct[16], out[16];
    aes128_ctx a1;
    aes256_ctx a2;
    unhex(FIPS_PT, pt);
    unhex(A128_KEY, key);
    aes128_init(&a1, key);
    aes128_encrypt_block(&a1, pt, out);
    unhex(A128_CT, ct);
    CHECK("aes128 fips197 enc", eq(out, ct, 16));
    aes128_decrypt_block(&a1, ct, out);
    CHECK("aes128 fips197 dec", eq(out, pt, 16));

    unhex(A256_KEY, key);
    aes256_init(&a2, key);
    aes256_encrypt_block(&a2, pt, out);
    unhex(A256_CT, ct);
    CHECK("aes256 fips197 enc", eq(out, ct, 16));
    aes256_decrypt_block(&a2, ct, out);
    CHECK("aes256 fips197 dec", eq(out, pt, 16));

    /* openssl enc -aes-256-ecb random block */
    long kl, pl, cl;
    u8 *k = slurp("a256_key.bin", &kl), *p = slurp("a256_pt.bin", &pl), *c = slurp("a256_ct.bin", &cl);
    CHECK("aes256 openssl vec load", k && p && c && kl == 32 && pl == 16 && cl == 16);
    if (k && p && c) {
        aes256_ctx a;
        aes256_init(&a, k);
        aes256_encrypt_block(&a, p, out);
        CHECK("aes256 openssl enc", eq(out, c, 16));
        aes256_decrypt_block(&a, c, out);
        CHECK("aes256 openssl dec", eq(out, p, 16));
    }
    free(k); free(p); free(c);
}

static void test_sha384(void) {
    u8 out[48], want[48];
    sha384_ctx c;
    sha384_init(&c);
    sha384_update(&c, (const u8 *)"abc", 3);
    sha384_final(&c, out);
    unhex(S384_ABC, want);
    CHECK("sha384 fips abc", eq(out, want, 48));

    sha384_init(&c);
    sha384_update(&c, (const u8 *)S384_MSG112, strlen(S384_MSG112));
    sha384_final(&c, out);
    unhex(S384_112, want);
    CHECK("sha384 fips 112B", eq(out, want, 48));

    /* python hashlib vector, fed in 7-byte chunks (streaming path) */
    long ml, dl;
    u8 *m = slurp("sha384_msg.bin", &ml), *d = slurp("sha384_dig.bin", &dl);
    CHECK("sha384 python vec load", m && d && dl == 48);
    if (m && d) {
        sha384_init(&c);
        for (long off = 0; off < ml; off += 7) {
            long n = ml - off < 7 ? ml - off : 7;
            sha384_update(&c, m + off, n);
        }
        sha384_final(&c, out);
        CHECK("sha384 python 1000B stream", eq(out, d, 48));
    }
    free(m); free(d);

    /* HMAC-SHA384 vs python hmac: short key and >block-size key */
    for (int t = 0; t < 2; t++) {
        char nm[64];
        long kl, ml2, al;
        snprintf(nm, sizeof nm, "hmac384_%d_key.bin", t); u8 *k = slurp(nm, &kl);
        snprintf(nm, sizeof nm, "hmac384_%d_msg.bin", t); u8 *mm = slurp(nm, &ml2);
        snprintf(nm, sizeof nm, "hmac384_%d_mac.bin", t); u8 *mac = slurp(nm, &al);
        snprintf(nm, sizeof nm, "hmac384 python %s key", t ? "long" : "short");
        CHECK(nm, k && mm && mac && al == 48);
        if (k && mm && mac) {
            u8 o[48];
            hmac_sha384(k, kl, mm, ml2, o);
            snprintf(nm, sizeof nm, "hmac384 python %s mac", t ? "long" : "short");
            CHECK(nm, eq(o, mac, 48));
        }
        free(k); free(mm); free(mac);
    }
}

static void gcm_case(const char *name, const char *khex, const char *ivhex,
                     const char *aadhex, const char *pthex,
                     const char *cthex, const char *taghex) {
    u8 key[32], iv[12], aad[64], pt[128], ct[128], tag[16];
    u8 oct[128], otag[16], opt[128];
    char nm[64];
    u32 kl = unhex(khex, key), al = aadhex ? unhex(aadhex, aad) : 0;
    u32 pl = unhex(pthex, pt), cl = unhex(cthex, ct);
    unhex(ivhex, iv);
    unhex(taghex, tag);
    snprintf(nm, sizeof nm, "%s enc", name);
    bool okinit = aes_gcm_encrypt(key, kl, iv, aad, al, pt, pl, oct, otag);
    CHECK(nm, okinit && eq(oct, ct, cl) && eq(otag, tag, 16));
    snprintf(nm, sizeof nm, "%s dec", name);
    bool okdec = aes_gcm_decrypt(key, kl, iv, aad, al, ct, cl, tag, opt);
    CHECK(nm, okdec && eq(opt, pt, pl));
}

static void test_gcm_vectors(void) {
    /* case 1: all-zero key/IV, empty plaintext and AAD */
    {
        u8 key[16] = {0}, iv[12] = {0}, tag[16], want[16];
        CHECK("gcm case1 empty tag", aes_gcm_encrypt(key, 16, iv, 0, 0, 0, 0, 0, tag)
              && unhex("58e2fccefa7e3061367f1d57a4e7455a", want) == 16 && eq(tag, want, 16));
    }
    gcm_case("gcm nist case3", G3_KEY, G3_IV, 0, G3_PT, G3_CT, G3_TAG);
    gcm_case("gcm nist case4", G3_KEY, G3_IV, G4_AAD, G4_PT, G4_CT, G4_TAG);
    gcm_case("gcm mcgrew aes256", GM_KEY, GM_IV, GM_AAD, GM_PT, GM_CT, GM_TAG);

    /* bad key length is rejected */
    {
        gcm_ctx g;
        u8 key[24] = {0};
        CHECK("gcm init klen24 rejected", !gcm_init(&g, key, 24));
    }
}

static void test_gcm_files(void) {
    for (int t = 1; t <= 4; t++) {
        char nm[64];
        long kl, il, al, pl, ol;
        snprintf(nm, sizeof nm, "g%d_key.bin", t); u8 *k = slurp(nm, &kl);
        snprintf(nm, sizeof nm, "g%d_iv.bin", t);  u8 *iv = slurp(nm, &il);
        snprintf(nm, sizeof nm, "g%d_aad.bin", t); u8 *aad = slurp(nm, &al);
        snprintf(nm, sizeof nm, "g%d_pt.bin", t);  u8 *pt = slurp(nm, &pl);
        snprintf(nm, sizeof nm, "g%d_out.bin", t); u8 *o = slurp(nm, &ol);   /* ct || tag */
        snprintf(nm, sizeof nm, "gcm py case%d load", t);
        CHECK(nm, k && iv && aad && pt && o && il == 12 && ol == pl + 16);
        if (k && iv && aad && pt && o && ol == pl + 16) {
            u8 *ct = malloc(pl > 0 ? pl : 1), *back = malloc(pl > 0 ? pl : 1), tag[16];
            bool oke = aes_gcm_encrypt(k, kl, iv, aad, al, pt, pl, ct, tag);
            snprintf(nm, sizeof nm, "gcm py case%d enc", t);
            CHECK(nm, oke && eq(ct, o, pl) && eq(tag, o + pl, 16));
            bool okd = aes_gcm_decrypt(k, kl, iv, aad, al, ct, pl, tag, back);
            snprintf(nm, sizeof nm, "gcm py case%d dec", t);
            CHECK(nm, okd && eq(back, pt, pl));
            free(ct); free(back);
        }
        free(k); free(iv); free(aad); free(pt); free(o);
    }
}

static void test_gcm_negatives(void) {
    u8 key[16], iv[12], aad[20], ct[60], tag[16], pt[60];
    unhex(G3_KEY, key); unhex(G3_IV, iv); unhex(G4_AAD, aad);
    u32 cl = unhex(G4_CT, ct);
    unhex(G4_TAG, tag);

    /* tampered tag: reject, and plaintext buffer stays untouched */
    {
        u8 bad[16], out[60];
        memcpy(bad, tag, 16); bad[3] ^= 0x01;
        for (int i = 0; i < 60; i++) out[i] = 0xA5;
        bool ok = aes_gcm_decrypt(key, 16, iv, aad, 20, ct, cl, bad, out);
        bool untouched = true;
        for (int i = 0; i < 60; i++) if (out[i] != 0xA5) untouched = false;
        CHECK("gcm neg bad tag", !ok && untouched);
    }
    /* tampered ciphertext */
    {
        u8 badct[60], out[60];
        memcpy(badct, ct, 60); badct[59] ^= 0x80;
        CHECK("gcm neg bad ct", !aes_gcm_decrypt(key, 16, iv, aad, 20, badct, cl, tag, out));
    }
    /* AAD mismatch */
    {
        u8 badaad[20], out[60];
        memcpy(badaad, aad, 20); badaad[0] ^= 0x01;
        CHECK("gcm neg bad aad", !aes_gcm_decrypt(key, 16, iv, badaad, 20, ct, cl, tag, out));
    }
    (void)pt;
}

static void test_hkdf(void) {
    u8 ikm[22], salt[13], info[10], prk[48], okm[8192], want[12288];
    for (int i = 0; i < 22; i++) ikm[i] = 0x0b;

    unhex(HK1_SALT, salt); unhex(HK1_INFO, info);
    hkdf_sha256_extract(salt, 13, ikm, 22, prk);
    unhex(HK1_PRK, want);
    CHECK("hkdf256 rfc1 extract", eq(prk, want, 32));
    bool ok = hkdf_sha256_expand(prk, info, 10, okm, 42);
    unhex(HK1_OKM, want);
    CHECK("hkdf256 rfc1 expand", ok && eq(okm, want, 42));
    ok = hkdf_sha256(salt, 13, ikm, 22, info, 10, okm, 42);
    CHECK("hkdf256 rfc1 one-shot", ok && eq(okm, want, 42));

    /* case 6: no salt (NULL), no info */
    hkdf_sha256_extract(0, 0, ikm, 22, prk);
    unhex(HK6_PRK, want);
    CHECK("hkdf256 rfc6 extract", eq(prk, want, 32));
    ok = hkdf_sha256_expand(prk, 0, 0, okm, 42);
    unhex(HK6_OKM, want);
    CHECK("hkdf256 rfc6 expand", ok && eq(okm, want, 42));

    /* length limits: 255*HashLen ok (prefix must match the L=42 run),
     * one past the limit rejected, for both hashes */
    unhex(HK1_PRK, prk);
    ok = hkdf_sha256_expand(prk, info, 10, okm, 255 * 32);
    unhex(HK1_OKM, want);
    CHECK("hkdf256 expand max L", ok && eq(okm, want, 42));
    CHECK("hkdf256 expand over L", !hkdf_sha256_expand(prk, info, 10, okm, 255 * 32 + 1));
    CHECK("hkdf384 expand over L", !hkdf_sha384_expand(prk, info, 10, okm, 255 * 48 + 1));

    /* python hand-rolled HKDF files (sha256 + sha384, incl. NULL salt) */
    static const char *tags[3] = { "hk1", "hk2", "hk3" };
    for (int t = 0; t < 3; t++) {
        char nm[64];
        long sl, il, fl, ol;
        snprintf(nm, sizeof nm, "%s_salt.bin", tags[t]); u8 *s = slurp(nm, &sl);
        snprintf(nm, sizeof nm, "%s_ikm.bin", tags[t]);  u8 *i2 = slurp(nm, &il);
        snprintf(nm, sizeof nm, "%s_info.bin", tags[t]); u8 *f = slurp(nm, &fl);
        snprintf(nm, sizeof nm, "%s_okm.bin", tags[t]);  u8 *o = slurp(nm, &ol);
        snprintf(nm, sizeof nm, "hkdf py %s load", tags[t]);
        CHECK(nm, s && i2 && f && o);
        if (s && i2 && f && o) {
            u8 *mine = malloc(ol);
            bool okc;
            if (t == 0) okc = hkdf_sha256(sl ? s : 0, sl, i2, il, f, fl, mine, ol);
            else        okc = hkdf_sha384(sl ? s : 0, sl, i2, il, f, fl, mine, ol);
            if (sl == 0) { /* empty salt file exercises the NULL path */
                if (t == 0) okc = hkdf_sha256(0, 0, i2, il, f, fl, mine, ol);
                else        okc = hkdf_sha384(0, 0, i2, il, f, fl, mine, ol);
            }
            snprintf(nm, sizeof nm, "hkdf py %s match", tags[t]);
            CHECK(nm, okc && eq(mine, o, ol));
            free(mine);
        }
        free(s); free(i2); free(f); free(o);
    }
}

static void test_perf(void) {
    enum { N = 16384 };
    u8 *pt = malloc(N), *ct = malloc(N), *back = malloc(N), tag[16];
    u8 key[32], iv[12];
    for (int i = 0; i < N; i++) pt[i] = (u8)(i * 31 + 7);
    for (int i = 0; i < 32; i++) key[i] = (u8)(i * 3 + 1);
    for (int i = 0; i < 12; i++) iv[i] = (u8)(0xA0 + i);
    gcm_ctx g;
    gcm_init(&g, key, 32);
    clock_t t0 = clock();
    gcm_encrypt(&g, iv, (const u8 *)"perf-aad", 8, pt, N, ct, tag);
    clock_t t1 = clock();
    double ms = 1000.0 * (double)(t1 - t0) / CLOCKS_PER_SEC;
    printf("%-30s %.1f ms (AES-256-GCM, one init)\n", "gcm enc 16KiB time", ms);
    CHECK("gcm 16KiB roundtrip", gcm_decrypt(&g, iv, (const u8 *)"perf-aad", 8, ct, N, tag, back)
          && eq(back, pt, N));
    free(pt); free(ct); free(back);
}

int main(void) {
    test_aes();
    test_sha384();
    test_gcm_vectors();
    test_gcm_files();
    test_gcm_negatives();
    test_hkdf();
    test_perf();
    printf("fails: %d\n", fails);
    return fails ? 1 : 0;
}
