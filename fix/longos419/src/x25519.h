/* O163 step 2: X25519 (RFC 7748) ECDH primitive.
 * Self-contained field arithmetic mod p = 2^255 - 19 in radix-2^51
 * (five u64 limbs, __uint128_t multiply-accumulate). Deliberately NOT
 * shared with ec.c: P-256 and Curve25519 live in different fields and
 * ec.c's Montgomery machinery is curve-specific. No lazily derived
 * constants exist here (a24 and p are literal), so there is no static
 * initialization state to guard. NOT constant-time in the strict
 * sense (the inversion is a bit-loop exponentiation); same documented
 * boundary as ec.c / bignum.h.
 *
 * All byte strings are 32-byte little-endian, per RFC 7748.
 * The scalar is clamped internally on a private copy; the caller's
 * buffer is never modified. The input u-coordinate's bit 255 is
 * masked off, as RFC 7748 requires.
 *
 * All-zero output policy: when the peer's u-coordinate is a low-order
 * point, the shared output is all zero. This primitive only REPORTS
 * that case (the bool return is false, and x25519_output_all_zero()
 * can test a produced value); whether to reject is the caller's
 * decision. TLS 1.3 (RFC 8446 section 7.4.2) MUST reject an all-zero
 * X25519 shared secret, so the o164 TLS 1.3 step must check the
 * return value; the o163 TLS 1.2 step uses P-256 ECDHE primarily. */
#ifndef LONGOS_X25519_H
#define LONGOS_X25519_H
#include "types.h"

/* out = X25519(scalar, u). Returns false iff the resulting shared
 * value is all zero (low-order peer point); out is still written. */
bool x25519(u8 out[32], const u8 scalar[32], const u8 u[32]);

/* out = X25519(scalar, 9): the public key for scalar. Same all-zero
 * return convention (cannot trigger for a clamped scalar, kept for
 * symmetry). */
bool x25519_base(u8 out[32], const u8 scalar[32]);

/* true iff v is 32 zero bytes. */
bool x25519_output_all_zero(const u8 v[32]);

#endif
