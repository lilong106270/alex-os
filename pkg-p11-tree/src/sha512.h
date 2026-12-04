#ifndef SHA512_H
#define SHA512_H
#include "types.h"
/* SHA-512 (FIPS 180-4), streaming - needed by Ed25519 (O17). */
typedef struct {
    u64 h[8];
    u64 len;            /* total message bytes fed so far */
    u8 block[128];
    u32 blen;
} sha512_ctx;
void sha512_init(sha512_ctx *c);
void sha512_update(sha512_ctx *c, const u8 *data, u64 n);
void sha512_final(sha512_ctx *c, u8 out[64]);

/* SHA-384 (FIPS 180-4 §6.5): the SHA-512 compression core with a
 * different initial value, output truncated to 48 bytes. Same ctx. */
typedef sha512_ctx sha384_ctx;
void sha384_init(sha384_ctx *c);
void sha384_update(sha384_ctx *c, const u8 *data, u64 n);
void sha384_final(sha384_ctx *c, u8 out[48]);
#endif
