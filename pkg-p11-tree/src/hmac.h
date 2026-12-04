/* O33: HMAC-SHA256 (RFC 2104) and the TLS 1.2 PRF (RFC 5246 §5). */
#ifndef LONGOS_HMAC_H
#define LONGOS_HMAC_H
#include "types.h"
#include "sha256.h"
#include "sha512.h"

typedef struct { sha256_ctx inner, outer; } hmac256_ctx;

void hmac_sha256_init(hmac256_ctx *h, const u8 *key, u32 klen);
void hmac_sha256_update(hmac256_ctx *h, const void *data, u64 n);
void hmac_sha256_final(hmac256_ctx *h, u8 out[32]);
void hmac_sha256(const u8 *key, u32 klen, const u8 *data, u32 dlen, u8 out[32]);
/* HMAC-SHA384 (RFC 2104 over SHA-384; block size 128 like SHA-512).
 * Needed by HKDF-SHA384 for TLS 1.3 / ECDHE cipher suites. */
typedef struct { sha384_ctx inner, outer; } hmac384_ctx;

void hmac_sha384_init(hmac384_ctx *h, const u8 *key, u32 klen);
void hmac_sha384_update(hmac384_ctx *h, const void *data, u64 n);
void hmac_sha384_final(hmac384_ctx *h, u8 out[48]);
void hmac_sha384(const u8 *key, u32 klen, const u8 *data, u32 dlen, u8 out[48]);

/* TLS PRF: secret split in halves, P_hash with label || seed. */
void tls_prf(const u8 *secret, u32 slen, const char *label,
             const u8 *seed, u32 seed_len, u8 *out, u32 out_len);

#endif
