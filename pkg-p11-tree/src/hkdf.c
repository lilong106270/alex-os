/* O163: HKDF (RFC 5869) — see hkdf.h. */
#include "hkdf.h"
#include "hmac.h"

void hkdf_sha256_extract(const u8 *salt, u32 salt_len, const u8 *ikm, u32 ikm_len, u8 prk[32]) {
    u8 zeros[32];
    if (!salt) {
        for (int i = 0; i < 32; i++) zeros[i] = 0;
        salt = zeros; salt_len = 32;
    }
    hmac_sha256(salt, salt_len, ikm, ikm_len, prk);
}

bool hkdf_sha256_expand(const u8 *prk, const u8 *info, u32 info_len, u8 *okm, u32 L) {
    if (L > 255u * 32u) return false;
    u8 t[32];
    u32 tlen = 0, done = 0;
    u8 ctr = 1;
    while (done < L) {
        hmac256_ctx h;
        hmac_sha256_init(&h, prk, 32);
        if (tlen) hmac_sha256_update(&h, t, tlen);
        if (info_len) hmac_sha256_update(&h, info, info_len);
        hmac_sha256_update(&h, &ctr, 1);
        hmac_sha256_final(&h, t);
        tlen = 32;
        u32 n = L - done < 32 ? L - done : 32;
        for (u32 i = 0; i < n; i++) okm[done + i] = t[i];
        done += n;
        ctr++;
    }
    return true;
}

bool hkdf_sha256(const u8 *salt, u32 salt_len, const u8 *ikm, u32 ikm_len,
                 const u8 *info, u32 info_len, u8 *okm, u32 L) {
    u8 prk[32];
    hkdf_sha256_extract(salt, salt_len, ikm, ikm_len, prk);
    return hkdf_sha256_expand(prk, info, info_len, okm, L);
}

void hkdf_sha384_extract(const u8 *salt, u32 salt_len, const u8 *ikm, u32 ikm_len, u8 prk[48]) {
    u8 zeros[48];
    if (!salt) {
        for (int i = 0; i < 48; i++) zeros[i] = 0;
        salt = zeros; salt_len = 48;
    }
    hmac_sha384(salt, salt_len, ikm, ikm_len, prk);
}

bool hkdf_sha384_expand(const u8 *prk, const u8 *info, u32 info_len, u8 *okm, u32 L) {
    if (L > 255u * 48u) return false;
    u8 t[48];
    u32 tlen = 0, done = 0;
    u8 ctr = 1;
    while (done < L) {
        hmac384_ctx h;
        hmac_sha384_init(&h, prk, 48);
        if (tlen) hmac_sha384_update(&h, t, tlen);
        if (info_len) hmac_sha384_update(&h, info, info_len);
        hmac_sha384_update(&h, &ctr, 1);
        hmac_sha384_final(&h, t);
        tlen = 48;
        u32 n = L - done < 48 ? L - done : 48;
        for (u32 i = 0; i < n; i++) okm[done + i] = t[i];
        done += n;
        ctr++;
    }
    return true;
}

bool hkdf_sha384(const u8 *salt, u32 salt_len, const u8 *ikm, u32 ikm_len,
                 const u8 *info, u32 info_len, u8 *okm, u32 L) {
    u8 prk[48];
    hkdf_sha384_extract(salt, salt_len, ikm, ikm_len, prk);
    return hkdf_sha384_expand(prk, info, info_len, okm, L);
}
