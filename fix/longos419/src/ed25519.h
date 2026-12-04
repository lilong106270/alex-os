#ifndef ED25519_H
#define ED25519_H
#include "types.h"
#include "sha512.h"
/* Ed25519 signature verification (RFC 8032), verify-only (O17).
   One-shot: ed25519_verify(pk, sig, msg, len).
   Streaming: vbegin feeds SHA-512 with R || A; vupdate adds the
   message in chunks (e.g. a file read from disk); vend finishes. */
typedef struct { sha512_ctx h; } ed25519_vctx;
void ed25519_vbegin(ed25519_vctx *v, const u8 pk[32], const u8 sig[64]);
void ed25519_vupdate(ed25519_vctx *v, const u8 *data, u64 n);
bool ed25519_vend(ed25519_vctx *v, const u8 pk[32], const u8 sig[64]);
bool ed25519_verify(const u8 pk[32], const u8 sig[64], const u8 *msg, u64 len);
#endif
