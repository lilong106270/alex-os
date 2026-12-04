/* O213: NIST P-384 (secp384r1) primitives + ECDSA verify + ECDH.
 * Parallel 12-limb implementation of the P-256 shape in ec.h/ec.c:
 * field operations mod p use Montgomery multiplication (the np0 and
 * R^2 mod p constants are derived at first use, not transcribed);
 * the handful of scalar operations mod n (one Fermat inversion and
 * two multiplies per verify) use plain binary long division over
 * 12/13 limbs. Deliberately NOT built on bn_t: bn_mod reduces over
 * the full 2560-bit width by binary long division, which puts a single
 * ECDSA verify (2 scalar multiplies, ~20000 modular multiplies) in
 * the tens-of-seconds range; this implementation verifies in
 * milliseconds on the host. NOT constant-time (timing depends on
 * scalar bits in the double-and-add ladder); acceptable for the TLS
 * client verify/ECDH use it is built for, same documented boundary
 * as bignum.h. All byte strings are 48-byte big-endian. */
#ifndef LONGOS_EC384_H
#define LONGOS_EC384_H
#include "types.h"

/* true iff (x, y) is a valid affine point on P-384: coordinates < p
 * and y^2 == x^3 - 3x + b (mod p). */
bool ec_p384_point_on_curve(const u8 x[48], const u8 y[48]);

/* out = k * (px, py). k is reduced mod n; false if k == 0 (mod n)
 * or the input point is not on the curve. */
bool ec_p384_scalarmult(u8 out_x[48], u8 out_y[48], const u8 k[48],
                        const u8 px[48], const u8 py[48]);

/* out = k * G. Same scalar rules as ec_p384_scalarmult. */
bool ec_p384_base_mul(u8 out_x[48], u8 out_y[48], const u8 k[48]);

/* ECDSA/SHA-384 verify: digest is the 48-byte SHA-384 of the message
 * (used whole as e, per FIPS 186-4 for a 384-bit curve + SHA-384). */
bool ec_p384_ecdsa_verify(const u8 pub_x[48], const u8 pub_y[48],
                          const u8 digest[48], const u8 r[48], const u8 s[48]);

/* ECDH: shared_x = x-coordinate of my_priv * peer point. false if
 * my_priv == 0 (mod n) or the peer point is not on the curve. */
bool ec_p384_ecdh(u8 shared_x[48], const u8 my_priv[48],
                  const u8 peer_x[48], const u8 peer_y[48]);

#endif
