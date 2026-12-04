/* O33: RSA public ops — see rsa.h. */
#include "rsa.h"
#include "sha256.h"
#include "sha512.h"

bool rsa_pub_init(rsa_pub_t *k, const u8 *n_be, u32 n_len, u32 e) {
    while (n_len > 1 && n_be[0] == 0) { n_be++; n_len--; }   /* DER INTEGER pad */
    if (n_len == 0 || n_len > BN_LIMBS * 4) return false;
    bn_from_bytes(&k->n, n_be, n_len);
    if (bn_is_zero(&k->n)) return false;
    k->e = e;
    k->nbytes = n_len;
    return e >= 3;
}

bool rsa_pub_apply(const rsa_pub_t *k, const u8 *in, u8 *out) {
    bn_t m, r;
    bn_from_bytes(&m, in, k->nbytes);
    if (bn_cmp(&m, &k->n) >= 0) return false;
    u8 eb[4] = { (u8)(k->e >> 24), (u8)(k->e >> 16), (u8)(k->e >> 8), (u8)k->e };
    u32 off = 0;
    while (off < 3 && eb[off] == 0) off++;
    bn_modexp(&r, &m, eb + off, 4 - off, &k->n);
    bn_to_bytes(&r, out, k->nbytes);
    return true;
}

/* DigestInfo prefixes (DER) for the supported algorithms. */
static const u8 DI_SHA256[19] = { 0x30, 0x31, 0x30, 0x0D, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20 };
static const u8 DI_SHA512[19] = { 0x30, 0x51, 0x30, 0x0D, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x03, 0x05, 0x00, 0x04, 0x40 };
static const u8 DI_SHA384[19] = { 0x30, 0x41, 0x30, 0x0D, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x02, 0x05, 0x00, 0x04, 0x30 };

static bool bytes_eq(const u8 *a, const u8 *b, u32 n) {
    u8 d = 0;
    for (u32 i = 0; i < n; i++) d |= (u8)(a[i] ^ b[i]);
    return d == 0;
}

bool rsa_pkcs1_verify(const rsa_pub_t *k, int digest_alg, const u8 *digest,
                      const u8 *sig, u32 sig_len) {
    if (sig_len != k->nbytes) return false;
    const u8 *di; u32 di_len, dg_len;
    if (digest_alg == 256) { di = DI_SHA256; di_len = 19; dg_len = 32; }
    else if (digest_alg == 384) { di = DI_SHA384; di_len = 19; dg_len = 48; }
    else if (digest_alg == 512) { di = DI_SHA512; di_len = 19; dg_len = 64; }
    else return false;
    if (k->nbytes < di_len + dg_len + 11) return false;
    u8 em[BN_LIMBS * 4];
    if (!rsa_pub_apply(k, sig, em)) return false;
    if (em[0] != 0x00 || em[1] != 0x01) return false;
    u32 i = 2;
    while (i < k->nbytes && em[i] == 0xFF) i++;
    if (i < 10 || i >= k->nbytes || em[i] != 0x00) return false;   /* PS >= 8 bytes */
    i++;
    if (k->nbytes - i != di_len + dg_len) return false;
    if (!bytes_eq(em + i, di, di_len)) return false;
    return bytes_eq(em + i + di_len, digest, dg_len);
}

bool rsa_pkcs1_encrypt(const rsa_pub_t *k, const u8 *in, u32 in_len,
                       u8 *out, void (*rng)(u8 *, u32)) {
    if (in_len > k->nbytes - 11) return false;
    u8 em[BN_LIMBS * 4];
    em[0] = 0x00; em[1] = 0x02;
    u32 ps = k->nbytes - in_len - 3;
    rng(em + 2, ps);
    for (u32 i = 0; i < ps; i++) if (em[2 + i] == 0) em[2 + i] = 0xA7;   /* PS must be nonzero */
    em[2 + ps] = 0x00;
    for (u32 i = 0; i < in_len; i++) em[3 + ps + i] = in[i];
    return rsa_pub_apply(k, em, out);
}

/* ---------- O164: EMSA-PSS verify (RFC 8017 9.1.2) ---------- */
/* MGF1 with the message hash: mgf(seed) -> out[0..out_len). */
static void pss_mgf1(int alg, const u8 *seed, u32 seed_len, u8 *out, u32 out_len) {
    u32 hlen = alg == 256 ? 32u : 48u;
    u8 ctr[4] = { 0, 0, 0, 0 };
    u32 done = 0;
    while (done < out_len) {
        u8 block[48];
        if (alg == 256) {
            sha256_ctx h; sha256_init(&h);
            sha256_update(&h, seed, seed_len); sha256_update(&h, ctr, 4);
            sha256_final(&h, block);
        } else {
            sha384_ctx h; sha384_init(&h);
            sha384_update(&h, seed, seed_len); sha384_update(&h, ctr, 4);
            sha384_final(&h, block);
        }
        u32 n = out_len - done < hlen ? out_len - done : hlen;
        for (u32 i = 0; i < n; i++) out[done + i] = block[i];
        done += n;
        ctr[3]++;                                    /* counter fits in the low byte for our sizes */
    }
}

bool rsa_pss_verify(const rsa_pub_t *k, int digest_alg, int salt_len,
                    const u8 *digest, const u8 *sig, u32 sig_len) {
    if (digest_alg != 256 && digest_alg != 384) return false;
    if (sig_len != k->nbytes) return false;
    u32 hlen = digest_alg == 256 ? 32u : 48u;
    u32 em_bits = 0;                                 /* modBits - 1 */
    {
        /* bit length of n: scan limbs from the top, then subtract 1 */
        int limb = BN_LIMBS - 1;
        while (limb > 0 && k->n.w[limb] == 0) limb--;
        u32 w = k->n.w[limb];
        em_bits = (u32)limb * 32;
        while (w) { em_bits++; w >>= 1; }
        em_bits -= 1;
    }
    u32 em_len = (em_bits + 7) / 8;
    if (em_len > k->nbytes || em_len < hlen + 2) return false;
    /* s^e mod n, then take the rightmost em_len bytes of the
     * nbytes-wide representative (RFC 8017 9.1.2 step 3: the I2OSP
     * length is emLen, and m < 2^(modBits-1) guarantees the top
     * nbytes-emLen bytes are zero). */
    u8 em_full[BN_LIMBS * 4];
    if (!rsa_pub_apply(k, sig, em_full)) return false;
    if (em_len < k->nbytes) {
        for (u32 i = 0; i < k->nbytes - em_len; i++) if (em_full[i] != 0) return false;
    }
    const u8 *em = em_full + (k->nbytes - em_len);
    if (em[em_len - 1] != 0xBC) return false;
    u32 db_len = em_len - hlen - 1;
    if (db_len > sizeof(em_full)) return false;
    u8 db[BN_LIMBS * 4];
    pss_mgf1(digest_alg, em + db_len, hlen, db, db_len);
    for (u32 i = 0; i < db_len; i++) db[i] ^= em[i];
    u32 unused = 8 * em_len - em_bits;               /* 1..8 leftmost bits to clear */
    db[0] &= (u8)(0xFF >> unused);
    /* PS is all zeros, then 0x01, then the salt. */
    u32 i = 0;
    while (i < db_len && db[i] == 0) i++;
    if (i >= db_len || db[i] != 0x01) return false;
    i++;
    u32 slen = db_len - i;
    if (salt_len >= 0 && (u32)salt_len != slen) return false;
    const u8 *salt = db + i;
    /* H' = Hash(0x00*8 || digest || salt) must equal the embedded H. */
    u8 hp[48];
    static const u8 zeros8[8] = { 0 };
    if (digest_alg == 256) {
        sha256_ctx h; sha256_init(&h);
        sha256_update(&h, zeros8, 8); sha256_update(&h, digest, 32); sha256_update(&h, salt, slen);
        sha256_final(&h, hp);
    } else {
        sha384_ctx h; sha384_init(&h);
        sha384_update(&h, zeros8, 8); sha384_update(&h, digest, 48); sha384_update(&h, salt, slen);
        sha384_final(&h, hp);
    }
    return bytes_eq(hp, em + db_len, hlen);
}
