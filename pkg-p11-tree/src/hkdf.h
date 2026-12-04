/* O163: HKDF (RFC 5869) over SHA-256 and SHA-384 — the key schedule
 * primitive for TLS 1.3 and TLS 1.2 ECDHE suites. Extract(salt, IKM)
 * -> PRK; Expand(PRK, info, L) -> OKM with L <= 255 * HashLen.
 * A NULL salt means HashLen zeros, per RFC 5869 §2.2. */
#ifndef LONGOS_HKDF_H
#define LONGOS_HKDF_H
#include "types.h"

void hkdf_sha256_extract(const u8 *salt, u32 salt_len, const u8 *ikm, u32 ikm_len, u8 prk[32]);
bool hkdf_sha256_expand(const u8 *prk, const u8 *info, u32 info_len, u8 *okm, u32 L);
bool hkdf_sha256(const u8 *salt, u32 salt_len, const u8 *ikm, u32 ikm_len,
                 const u8 *info, u32 info_len, u8 *okm, u32 L);

void hkdf_sha384_extract(const u8 *salt, u32 salt_len, const u8 *ikm, u32 ikm_len, u8 prk[48]);
bool hkdf_sha384_expand(const u8 *prk, const u8 *info, u32 info_len, u8 *okm, u32 L);
bool hkdf_sha384(const u8 *salt, u32 salt_len, const u8 *ikm, u32 ikm_len,
                 const u8 *info, u32 info_len, u8 *okm, u32 L);

#endif
