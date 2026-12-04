/* O33: fixed-size bignum for RSA (verify/encrypt with small public
 * exponents). u32 limbs, little-endian; products and the modular
 * reduction use binary long division — simple and obviously correct,
 * fast enough for e in {3, 17, 257, 65537} (a 2048-bit verify is
 * ~17 modular multiplications). NOT constant-time; this is a client
 * doing public-key operations only, and the boundary is documented. */
#ifndef LONGOS_BIGNUM_H
#define LONGOS_BIGNUM_H
#include "types.h"

#define BN_LIMBS 128  /* 4096 bits: O166 — RSA-4096 roots are the common
                       * case in the public CA bundle (59 of 121); the
                       * O33 2560-bit cap made them unparseable. Verify
                       * cost grows (binary long division), acceptable
                       * for handshake-rate public-key operations. */
typedef struct { u32 w[BN_LIMBS]; } bn_t;

void bn_zero(bn_t *a);
void bn_from_bytes(bn_t *a, const u8 *be, u32 len);        /* big-endian in */
void bn_to_bytes(const bn_t *a, u8 *be, u32 len);          /* exactly len bytes BE */
int  bn_cmp(const bn_t *a, const bn_t *b);
bool bn_is_zero(const bn_t *a);
u32  bn_bits(const bn_t *a);
void bn_mod(bn_t *out, const bn_t *a, const bn_t *mod);    /* a may exceed mod */
void bn_modexp(bn_t *out, const bn_t *base, const u8 *exp_be, u32 exp_len, const bn_t *mod);

#endif
