/* O33: AES-128 (FIPS-197) block cipher + CBC helpers for the TLS
 * record layer. The S-box is derived at init from the GF(2^8)
 * definition instead of embedding a 256-entry table from memory;
 * correctness is pinned by the FIPS-197 vector in the host test. */
#ifndef LONGOS_AES_H
#define LONGOS_AES_H
#include "types.h"

typedef struct { u8 rk[176]; u8 irk[176]; } aes128_ctx;
typedef struct { u8 rk[240]; u8 irk[240]; } aes256_ctx;

void aes128_init(aes128_ctx *c, const u8 key[16]);
void aes128_encrypt_block(const aes128_ctx *c, const u8 in[16], u8 out[16]);
void aes128_decrypt_block(const aes128_ctx *c, const u8 in[16], u8 out[16]);
/* AES-256 (FIPS-197): same round machinery, Nk=8 / Nr=14 key schedule. */
void aes256_init(aes256_ctx *c, const u8 key[32]);
void aes256_encrypt_block(const aes256_ctx *c, const u8 in[16], u8 out[16]);
void aes256_decrypt_block(const aes256_ctx *c, const u8 in[16], u8 out[16]);
/* CBC over whole blocks (len % 16 == 0); iv is updated in place. */
void aes128_cbc_encrypt(const aes128_ctx *c, u8 iv[16], const u8 *in, u8 *out, u32 len);
void aes128_cbc_decrypt(const aes128_ctx *c, u8 iv[16], const u8 *in, u8 *out, u32 len);

#endif
