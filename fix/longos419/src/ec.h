/* O163 step 1: NIST P-256 (secp256r1) primitives + ECDSA verify + ECDH.
 * Self-contained fixed-size 256-bit arithmetic (8 u32 limbs):
 * field operations mod p use Montgomery multiplication (the np0 and
 * R^2 mod p constants are derived at first use, not transcribed);
 * the handful of scalar operations mod n (one Fermat inversion and
 * two multiplies per verify) use plain binary long division over
 * 8/9 limbs. Deliberately NOT built on bn_t: bn_mod reduces over the
 * full 2560-bit width by binary long division, which puts a single
 * ECDSA verify (2 scalar multiplies, ~6000 modular multiplies) in
 * the tens-of-seconds range; this implementation verifies in
 * milliseconds on the host. NOT constant-time (timing depends on
 * scalar bits in the double-and-add ladder); acceptable for the TLS
 * client verify/ECDH use it is built for, same documented boundary
 * as bignum.h. All byte strings are 32-byte big-endian. */
#ifndef LONGOS_EC_H
#define LONGOS_EC_H
#include "types.h"

/* true iff (x, y) is a valid affine point on P-256: coordinates < p
 * and y^2 == x^3 - 3x + b (mod p). */
bool ec_p256_point_on_curve(const u8 x[32], const u8 y[32]);

/* out = k * (px, py). k is reduced mod n; false if k == 0 (mod n)
 * or the input point is not on the curve. */
bool ec_p256_scalarmult(u8 out_x[32], u8 out_y[32], const u8 k[32],
                        const u8 px[32], const u8 py[32]);

/* out = k * G. Same scalar rules as ec_p256_scalarmult. */
bool ec_p256_base_mul(u8 out_x[32], u8 out_y[32], const u8 k[32]);

/* ECDSA/SHA-256 verify: digest is the 32-byte SHA-256 of the message
 * (used whole as e, per FIPS 186-4 for a 256-bit curve + SHA-256). */
bool ec_p256_ecdsa_verify(const u8 pub_x[32], const u8 pub_y[32],
                          const u8 digest[32], const u8 r[32], const u8 s[32]);

/* ECDH: shared_x = x-coordinate of my_priv * peer point. false if
 * my_priv == 0 (mod n) or the peer point is not on the curve. */
bool ec_p256_ecdh(u8 shared_x[32], const u8 my_priv[32],
                  const u8 peer_x[32], const u8 peer_y[32]);

#endif
