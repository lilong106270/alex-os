/* sha256.h - SHA-256 (FIPS 180-4), streaming init/update/final. */
#ifndef SHA256_H
#define SHA256_H
#include "types.h"

typedef struct {
    u32 h[8];
    u64 len;          /* total bytes fed */
    u8  block[64];    /* partial block */
    u32 blen;
} sha256_ctx;

void sha256_init(sha256_ctx *c);
void sha256_update(sha256_ctx *c, const void *data, u64 n);
void sha256_final(sha256_ctx *c, u8 out[32]);
void sha256_hex(const u8 digest[32], char out[65]);

#endif
