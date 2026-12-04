/* O163: AES-GCM AEAD (NIST SP 800-38D) for AES-128 and AES-256 keys,
 * 96-bit IV, full 128-bit tag — the record protection for TLS 1.2
 * ECDHE suites and TLS 1.3. The TLS nonce construction (4-byte salt
 * XOR the 8-byte sequence number) belongs to the record layer; this
 * API takes the finished 12-byte IV.
 *
 * gcm_decrypt verifies the tag BEFORE writing any plaintext: on a
 * tag mismatch it returns false and the output buffer is untouched. */
#ifndef LONGOS_GCM_H
#define LONGOS_GCM_H
#include "types.h"
#include "aes.h"

typedef struct {
    bool is256;
    aes128_ctx a128;
    aes256_ctx a256;
    u8 h[16];           /* H = E(K, 0^128), the GHASH key */
} gcm_ctx;

/* klen must be 16 (AES-128) or 32 (AES-256); anything else -> false. */
bool gcm_init(gcm_ctx *g, const u8 *key, u32 klen);
void gcm_encrypt(const gcm_ctx *g, const u8 iv[12],
                 const u8 *aad, u32 aad_len, const u8 *pt, u32 pt_len,
                 u8 *ct, u8 tag[16]);
bool gcm_decrypt(const gcm_ctx *g, const u8 iv[12],
                 const u8 *aad, u32 aad_len, const u8 *ct, u32 ct_len,
                 const u8 tag[16], u8 *pt);

/* One-shot wrappers (init + single record). */
bool aes_gcm_encrypt(const u8 *key, u32 klen, const u8 iv[12],
                     const u8 *aad, u32 aad_len, const u8 *pt, u32 pt_len,
                     u8 *ct, u8 tag[16]);
bool aes_gcm_decrypt(const u8 *key, u32 klen, const u8 iv[12],
                     const u8 *aad, u32 aad_len, const u8 *ct, u32 ct_len,
                     const u8 tag[16], u8 *pt);

#endif
