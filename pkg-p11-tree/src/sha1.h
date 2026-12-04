/* sha1.h - SHA-1 (FIPS 180-1 / RFC 3174), streaming init/update/final. */
#ifndef SHA1_H
#define SHA1_H
#include "types.h"

typedef struct {
    u32 h[5];
    u64 len;          /* total bytes fed */
    u8  block[64];    /* partial block */
    u32 blen;
} sha1_ctx;

void sha1_init(sha1_ctx *c);
void sha1_update(sha1_ctx *c, const void *data, u64 n);
void sha1_final(sha1_ctx *c, u8 out[20]);
void sha1_hex(const u8 digest[20], char out[41]);

#endif
