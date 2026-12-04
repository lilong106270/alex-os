/* O163: AES-GCM (SP 800-38D) — see gcm.h.
 *
 * GHASH multiplication follows SP 800-38D Algorithm 1 literally:
 * the 128-bit blocks are treated as bit strings, the bits of X are
 * taken MSB-first (bit 0 = MSB of byte 0), V starts as H and is
 * shifted RIGHT one bit at a time as a big-endian string, reducing
 * with R = 11100001 || 0^120 (0xE1 in byte 0) whenever a 1 bit falls
 * off the bottom. Working on the string form sidesteps the reflected
 * polynomial convention that makes register-based versions so easy
 * to get backwards; the host test pins it against NIST vectors.
 * Cost is 128 shift steps per block — simple and definitionally
 * right; a table-driven version can replace it behind this API. */
#include "gcm.h"

static void enc_block(const gcm_ctx *g, const u8 in[16], u8 out[16]) {
    if (g->is256) aes256_encrypt_block(&g->a256, in, out);
    else          aes128_encrypt_block(&g->a128, in, out);
}

bool gcm_init(gcm_ctx *g, const u8 *key, u32 klen) {
    u8 zero[16];
    for (int i = 0; i < 16; i++) zero[i] = 0;
    if (klen == 16) {
        g->is256 = false;
        aes128_init(&g->a128, key);
    } else if (klen == 32) {
        g->is256 = true;
        aes256_init(&g->a256, key);
    } else {
        return false;
    }
    enc_block(g, zero, g->h);
    return true;
}

/* z = x * h in GF(2^128), SP 800-38D Algorithm 1. */
static void gf_mul(u8 z[16], const u8 x[16], const u8 h[16]) {
    u8 v[16];
    for (int i = 0; i < 16; i++) { v[i] = h[i]; z[i] = 0; }
    for (int i = 0; i < 128; i++) {
        if ((x[i / 8] >> (7 - (i % 8))) & 1)
            for (int j = 0; j < 16; j++) z[j] ^= v[j];
        u8 lsb = (u8)(v[15] & 1);
        for (int j = 15; j > 0; j--) v[j] = (u8)((v[j] >> 1) | (v[j - 1] << 7));
        v[0] >>= 1;
        if (lsb) v[0] ^= 0xE1;
    }
}

/* y = GHASH step over one (possibly short, zero-padded) block. */
static void ghash_block(const gcm_ctx *g, u8 y[16], const u8 *data, u32 n) {
    u8 x[16];
    for (int i = 0; i < 16; i++) x[i] = (u8)(y[i] ^ (i < (int)n ? data[i] : 0));
    gf_mul(y, x, g->h);
}

static void ghash_data(const gcm_ctx *g, u8 y[16], const u8 *data, u32 len) {
    for (u32 off = 0; off < len; off += 16) {
        u32 n = len - off < 16 ? len - off : 16;
        ghash_block(g, y, data + off, n);
    }
}

/* S = GHASH_H(AAD || pad || CT || pad || len(AAD) || len(CT)) with
 * lengths in bits as 64-bit big-endian (SP 800-38D §7.1). */
static void ghash_tag_input(const gcm_ctx *g, const u8 *aad, u32 aad_len,
                            const u8 *ct, u32 ct_len, u8 s[16]) {
    u8 y[16], lenb[16];
    for (int i = 0; i < 16; i++) y[i] = 0;
    ghash_data(g, y, aad, aad_len);
    ghash_data(g, y, ct, ct_len);
    u64 abits = (u64)aad_len * 8, cbits = (u64)ct_len * 8;
    for (int i = 0; i < 8; i++) lenb[i]     = (u8)(abits >> (56 - 8 * i));
    for (int i = 0; i < 8; i++) lenb[8 + i] = (u8)(cbits >> (56 - 8 * i));
    ghash_block(g, y, lenb, 16);
    for (int i = 0; i < 16; i++) s[i] = y[i];
}

static void inc32(u8 ctr[16]) {
    for (int i = 15; i >= 12; i--) {
        ctr[i] = (u8)(ctr[i] + 1);
        if (ctr[i]) break;
    }
}

/* GCTR (SP 800-38D §7.1): the first block uses inc32(J0). */
static void gctr(const gcm_ctx *g, const u8 j0[16], const u8 *in, u32 len, u8 *out) {
    u8 ctr[16], ks[16];
    for (int i = 0; i < 16; i++) ctr[i] = j0[i];
    for (u32 off = 0; off < len; off += 16) {
        inc32(ctr);
        enc_block(g, ctr, ks);
        u32 n = len - off < 16 ? len - off : 16;
        for (u32 i = 0; i < n; i++) out[off + i] = (u8)(in[off + i] ^ ks[i]);
    }
}

static void make_j0(const u8 iv[12], u8 j0[16]) {
    for (int i = 0; i < 12; i++) j0[i] = iv[i];
    j0[12] = 0; j0[13] = 0; j0[14] = 0; j0[15] = 1;
}

static void compute_tag(const gcm_ctx *g, const u8 j0[16],
                        const u8 *aad, u32 aad_len, const u8 *ct, u32 ct_len,
                        u8 tag[16]) {
    u8 s[16], ej0[16];
    ghash_tag_input(g, aad, aad_len, ct, ct_len, s);
    enc_block(g, j0, ej0);
    for (int i = 0; i < 16; i++) tag[i] = (u8)(s[i] ^ ej0[i]);
}

void gcm_encrypt(const gcm_ctx *g, const u8 iv[12],
                 const u8 *aad, u32 aad_len, const u8 *pt, u32 pt_len,
                 u8 *ct, u8 tag[16]) {
    u8 j0[16];
    make_j0(iv, j0);
    gctr(g, j0, pt, pt_len, ct);
    compute_tag(g, j0, aad, aad_len, ct, pt_len, tag);
}

bool gcm_decrypt(const gcm_ctx *g, const u8 iv[12],
                 const u8 *aad, u32 aad_len, const u8 *ct, u32 ct_len,
                 const u8 tag[16], u8 *pt) {
    u8 j0[16], expect[16];
    make_j0(iv, j0);
    compute_tag(g, j0, aad, aad_len, ct, ct_len, expect);
    u8 diff = 0;
    for (int i = 0; i < 16; i++) diff |= (u8)(expect[i] ^ tag[i]);
    if (diff) return false;     /* pt untouched on authentication failure */
    gctr(g, j0, ct, ct_len, pt);
    return true;
}

bool aes_gcm_encrypt(const u8 *key, u32 klen, const u8 iv[12],
                     const u8 *aad, u32 aad_len, const u8 *pt, u32 pt_len,
                     u8 *ct, u8 tag[16]) {
    gcm_ctx g;
    if (!gcm_init(&g, key, klen)) return false;
    gcm_encrypt(&g, iv, aad, aad_len, pt, pt_len, ct, tag);
    return true;
}

bool aes_gcm_decrypt(const u8 *key, u32 klen, const u8 iv[12],
                     const u8 *aad, u32 aad_len, const u8 *ct, u32 ct_len,
                     const u8 tag[16], u8 *pt) {
    gcm_ctx g;
    if (!gcm_init(&g, key, klen)) return false;
    return gcm_decrypt(&g, iv, aad, aad_len, ct, ct_len, tag, pt);
}
