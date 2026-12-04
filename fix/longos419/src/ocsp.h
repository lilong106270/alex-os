/* O213: OCSP stapling verification (RFC 6960, client side).
 * Verifies a stapled OCSPResponse (DER) for one leaf certificate:
 * response status successful, BasicOCSPResponse type, responder
 * identity (byName or byKey) matching the signer, certID matching
 * the leaf (SHA-1 issuer name/key hashes + serial), certStatus
 * good, thisUpdate/nextUpdate bracketing now, and the signature
 * over tbsResponseData with the signer's key (RSA PKCS#1 v1.5
 * SHA-256/384/512, ECDSA P-256/P-384 with SHA-384; ECDSA-SHA256
 * by a P-384 key is unsupported, as in x509). A delegated
 * responder (certs[0] inside the response) is chain-verified
 * against the issuer; its EKU (id-kp-OCSPSigning) is NOT checked
 * (documented boundary). No online OCSP queries are ever made:
 * a stapled-but-invalid response fails closed; absence of a
 * staple is the caller's decision (allowed), not this module's. */
#ifndef LONGOS_OCSP_H
#define LONGOS_OCSP_H
#include "types.h"
#include "x509.h"

/* Verify a stapled OCSPResponse for `leaf` (issued by `issuer`).
 * Returns true only when every check passes. Any malformed input,
 * status other than good, expired response, unknown/revoked cert,
 * responder mismatch, or bad signature is false. */
bool ocsp_verify_staple(const u8 *der, u32 len,
                        const x509_cert_t *leaf,
                        const x509_cert_t *issuer);

#endif
