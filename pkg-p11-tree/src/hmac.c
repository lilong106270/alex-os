/* O33: HMAC-SHA256 + TLS PRF — see hmac.h. */
#include "hmac.h"

static void kxor(const u8 *key, u32 klen, u8 pad, u8 out[64]) {
    u8 k[64];
    for (int i = 0; i < 64; i++) k[i] = 0;
    if (klen > 64) {
        sha256_ctx c; sha256_init(&c); sha256_update(&c, key, klen); sha256_final(&c, k);
        for (int i = 32; i < 64; i++) k[i] = 0;
    } else {
        for (u32 i = 0; i < klen; i++) k[i] = key[i];
    }
    for (int i = 0; i < 64; i++) out[i] = (u8)(k[i] ^ pad);
}

void hmac_sha256_init(hmac256_ctx *h, const u8 *key, u32 klen) {
    u8 pad[64];
    kxor(key, klen, 0x36, pad);
    sha256_init(&h->inner); sha256_update(&h->inner, pad, 64);
    kxor(key, klen, 0x5C, pad);
    sha256_init(&h->outer); sha256_update(&h->outer, pad, 64);
}

void hmac_sha256_update(hmac256_ctx *h, const void *data, u64 n) {
    sha256_update(&h->inner, data, n);
}

void hmac_sha256_final(hmac256_ctx *h, u8 out[32]) {
    u8 ih[32];
    sha256_final(&h->inner, ih);
    sha256_update(&h->outer, ih, 32);
    sha256_final(&h->outer, out);
}

void hmac_sha256(const u8 *key, u32 klen, const u8 *data, u32 dlen, u8 out[32]) {
    hmac256_ctx h;
    hmac_sha256_init(&h, key, klen);
    hmac_sha256_update(&h, data, dlen);
    hmac_sha256_final(&h, out);
}

/* HMAC-SHA384: same construction, 128-byte block (SHA-512 family). */
static void kxor384(const u8 *key, u32 klen, u8 pad, u8 out[128]) {
    u8 k[128];
    for (int i = 0; i < 128; i++) k[i] = 0;
    if (klen > 128) {
        sha384_ctx c; sha384_init(&c); sha384_update(&c, key, klen); sha384_final(&c, k);
        for (int i = 48; i < 128; i++) k[i] = 0;
    } else {
        for (u32 i = 0; i < klen; i++) k[i] = key[i];
    }
    for (int i = 0; i < 128; i++) out[i] = (u8)(k[i] ^ pad);
}

void hmac_sha384_init(hmac384_ctx *h, const u8 *key, u32 klen) {
    u8 pad[128];
    kxor384(key, klen, 0x36, pad);
    sha384_init(&h->inner); sha384_update(&h->inner, pad, 128);
    kxor384(key, klen, 0x5C, pad);
    sha384_init(&h->outer); sha384_update(&h->outer, pad, 128);
}

void hmac_sha384_update(hmac384_ctx *h, const void *data, u64 n) {
    sha384_update(&h->inner, data, n);
}

void hmac_sha384_final(hmac384_ctx *h, u8 out[48]) {
    u8 ih[48];
    sha384_final(&h->inner, ih);
    sha384_update(&h->outer, ih, 48);
    sha384_final(&h->outer, out);
}

void hmac_sha384(const u8 *key, u32 klen, const u8 *data, u32 dlen, u8 out[48]) {
    hmac384_ctx h;
    hmac_sha384_init(&h, key, klen);
    hmac_sha384_update(&h, data, dlen);
    hmac_sha384_final(&h, out);
}

static void p_hash(const u8 *secret, u32 slen, const u8 *seed, u32 seed_len,
                   u8 *out, u32 out_len) {
    /* A(1) = HMAC(secret, seed); A(i) = HMAC(secret, A(i-1));
     * output = HMAC(secret, A(1)||seed) || HMAC(secret, A(2)||seed) || ... */
    u8 a[32];
    hmac_sha256(secret, slen, seed, seed_len, a);
    u32 done = 0;
    while (done < out_len) {
        hmac256_ctx h;
        hmac_sha256_init(&h, secret, slen);
        hmac_sha256_update(&h, a, 32);
        hmac_sha256_update(&h, seed, seed_len);
        u8 blk[32];
        hmac_sha256_final(&h, blk);
        u32 n = out_len - done < 32 ? out_len - done : 32;
        for (u32 i = 0; i < n; i++) out[done + i] = blk[i];
        done += n;
        hmac_sha256(secret, slen, a, 32, a);
    }
}

void tls_prf(const u8 *secret, u32 slen, const char *label,
             const u8 *seed, u32 seed_len, u8 *out, u32 out_len) {
    /* seed' = label || seed; TLS 1.2 with SHA-256: PRF = P_hash(secret, seed')
     * (the MD5/SHA1 split-secret construction is TLS 1.0/1.1 only). */
    u8 ls[128];
    u32 ln = 0;
    while (label[ln] && ln < 64) { ls[ln] = (u8)label[ln]; ln++; }
    for (u32 i = 0; i < seed_len && ln < sizeof(ls); i++) ls[ln++] = seed[i];
    p_hash(secret, slen, ls, ln, out, out_len);
}
