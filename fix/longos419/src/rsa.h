/* O33: RSA public-key operations (PKCS#1 v1.5) over bignum.
 * The client side only ever needs the public exponent: certificate
 * signature verification and premaster encryption. */
#ifndef LONGOS_RSA_H
#define LONGOS_RSA_H
#include "types.h"
#include "bignum.h"

typedef struct { bn_t n; u32 e; u32 nbytes; } rsa_pub_t;

/* n_be: modulus big-endian (leading zero byte allowed); e: 3..2^31-1. */
bool rsa_pub_init(rsa_pub_t *k, const u8 *n_be, u32 n_len, u32 e);
/* out = in^e mod n, fixed width nbytes. in must be < n. */
bool rsa_pub_apply(const rsa_pub_t *k, const u8 *in, u8 *out);
/* EMSA-PKCS1-v1_5 verify for SHA-256 / SHA-384 / SHA-512 digests.
 * digest_alg: 256, 384 or 512. sig must be exactly nbytes. */
bool rsa_pkcs1_verify(const rsa_pub_t *k, int digest_alg, const u8 *digest,
                      const u8 *sig, u32 sig_len);
/* EME-PKCS1-v1_5 encrypt (used for the TLS premaster secret). */
bool rsa_pkcs1_encrypt(const rsa_pub_t *k, const u8 *in, u32 in_len,
                       u8 *out, void (*rng)(u8 *, u32));
/* O164: EMSA-PSS verify (RFC 8017 section 9.1.2) for SHA-256 /
 * SHA-384 digests with MGF1 over the same hash. salt_len is the
 * expected salt length in bytes (-1 = recover it from the encoded
 * message, as X.509 RSASSA-PSS parameters prescribe); trailer field
 * must be 0xBC. sig must be exactly nbytes. Needed by TLS 1.3
 * CertificateVerify and by PSS-signed certificates. */
bool rsa_pss_verify(const rsa_pub_t *k, int digest_alg, int salt_len,
                    const u8 *digest, const u8 *sig, u32 sig_len);

#endif
