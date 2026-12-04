/* O33: minimal X.509 certificate parser + chain verification.
 * Scope: RSA certificates signed with SHA-256/SHA-512 and, since
 * O163 step 4, EC certificates: P-256 subject keys and
 * ecdsa-with-SHA256/SHA384 signatures (other curves parse but leave
 * the key unusable). O213 adds P-384 subject keys and
 * ecdsa-with-SHA384 signatures verified against a P-384 issuer
 * (full 48-byte SHA-384 digest); ecdsa-with-SHA256 by a P-384
 * issuer is unsupported. SAN dNSName and CN hostname matching,
 * validity window. Enough for a TLS client that verifies a chain
 * up to a root in the /CA.BND root store (O166); not a general PKI. */
#ifndef LONGOS_X509_H
#define LONGOS_X509_H
#include "types.h"
#include "rsa.h"

#define X509_MAX_SAN 6

/* sig_alg values. The RSA family keeps the historical digest-size
 * codes (256 = sha256WithRSAEncryption, 512 = sha512WithRSAEncryption;
 * rsa_pkcs1_verify takes the same codes). The ECDSA family is
 * 1000 + digest bits, so the two families can never collide and an
 * ECDSA cert can never be fed to the RSA verifier by accident. */
#define X509_SIG_RSA_SHA256    256
#define X509_SIG_RSA_SHA384    384   /* O166: sha384WithRSAEncryption — 20 of the 121 public roots are self-signed with it; unmapped it made them unparseable */
#define X509_SIG_RSA_SHA512    512
#define X509_SIG_ECDSA_SHA256 1256   /* ecdsa-with-SHA256 (1.2.840.10045.4.3.2) */
#define X509_SIG_ECDSA_SHA384 1384   /* ecdsa-with-SHA384 (1.2.840.10045.4.3.3) */
/* O164: RSASSA-PSS (1.2.840.113549.1.1.10) certificate signatures.
 * The PSS parameters (hash, MGF1 hash, salt length) are parsed from
 * the AlgorithmIdentifier into the two fields below; the codes keep
 * the RSA family convention of naming the digest size. */
#define X509_SIG_PSS_SHA256   2256   /* RSASSA-PSS with SHA-256 */
#define X509_SIG_PSS_SHA384   2384   /* RSASSA-PSS with SHA-384 */

/* key_alg values: the subject public key type of this certificate. */
#define X509_KEY_NONE    0   /* unsupported curve/encoding: key unusable */
#define X509_KEY_RSA     1
#define X509_KEY_EC_P256 2
#define X509_KEY_EC_P384 3   /* O213: secp384r1 subject key */

typedef struct {
    const u8 *raw; u32 raw_len;
    const u8 *tbs; u32 tbs_len;
    const u8 *issuer; u32 issuer_len;     /* raw Name TLV */
    const u8 *serial; u32 serial_len;     /* O213: serialNumber INTEGER value bytes — a COPY in serial_buf (Fix F): the parse source is the handshake buffer, which t13_hs_next() compacts after the Certificate message, so a borrowed pointer dangles by the time the post-flight OCSP check reads it. */
    u8 serial_buf[20];                  /* O213 Fix F: owned copy of the serial (RFC 5280: at most 20 octets) */
    const u8 *spki_pub; u32 spki_pub_len; /* O213: subjectPublicKey BIT STRING value bytes (borrowed; SHA-1 of these is the OCSP responder key hash) */
    const u8 *subject; u32 subject_len;   /* raw Name TLV */
    char cn[64];
    char san[X509_MAX_SAN][64];
    u32 san_count;
    u64 not_before, not_after;            /* epoch seconds */
    rsa_pub_t pub;                        /* valid when key_alg == X509_KEY_RSA */
    u8 ec_x[48], ec_y[48];                /* valid when key_alg == X509_KEY_EC_P256 (first 32 bytes) or X509_KEY_EC_P384 */
    int key_alg;                          /* X509_KEY_* */
    int sig_alg;                          /* X509_SIG_*, 0 = unsupported */
    int is_ca;                            /* O166: BasicConstraints cA (1) or not (0; also when the extension is absent, e.g. v1 certs) */
    int pss_salt_len;                     /* RSASSA-PSS salt length (-1 = params absent) */
    int pss_mgf_hash;                     /* RSASSA-PSS MGF1 hash: 256 or 384 (0 = absent) */
    const u8 *sig; u32 sig_len;
} x509_cert_t;

bool x509_parse(x509_cert_t *c, const u8 *der, u32 len);
/* O213: X.509 time parser (UTCTime tag 0x17 / GeneralizedTime 0x18,
 * "…Z" only) to epoch seconds; shared with the OCSP module. */
bool x509_parse_time(u8 tag, const u8 *v, u32 n, u64 *epoch);
/* signature over TBS with the issuer's RSA public key (RSA sigs only) */
bool x509_verify_sig(const x509_cert_t *c, const rsa_pub_t *issuer_pub);
/* signature over TBS verified against the issuer *certificate*:
 * dispatches on c->sig_alg and issuer->key_alg — RSA sig x RSA key
 * (via x509_verify_sig), ECDSA sig x EC P-256 key, or (O213)
 * ecdsa-with-SHA384 x EC P-384 key (full 48-byte digest). Any
 * algorithm / key-type mismatch, or an unsupported combination,
 * is false. */
bool x509_verify_sig_cert(const x509_cert_t *c, const x509_cert_t *issuer);
/* Decode an ECDSA-Sig-Value (DER SEQUENCE of two INTEGERs, as found
 * in a certificate signatureValue and in a TLS ECDHE SKE signature)
 * into fixed 32-byte big-endian r and s. */
bool x509_ecdsa_sig_decode(const u8 *sig, u32 sig_len, u8 r[32], u8 s[32]);
/* O213: same, for a P-384 signature (48-byte r and s). */
bool x509_ecdsa_sig_decode48(const u8 *sig, u32 sig_len, u8 r[48], u8 s[48]);
/* chain building helper: c.issuer Name == issuer.subject Name (bytes) */
bool x509_issued_by(const x509_cert_t *c, const x509_cert_t *issuer);
/* O166: root-store anchor search. The store is a framed bundle of
 * root certificates (3-byte big-endian length || DER, repeated —
 * the /CA.BND file). Finds a stored CA certificate whose subject
 * equals top->issuer and whose key verifies top's signature; on
 * success *anchor_out holds the parsed anchor (its pointers borrow
 * the store buffer, which must outlive the caller). Corrupt framing
 * fails closed (no anchor). A stored certificate only qualifies
 * when its BasicConstraints say CA — a trust anchor is a CA. */
bool x509_store_anchor(const x509_cert_t *top, const u8 *store, u32 store_len,
                       x509_cert_t *anchor_out);
bool x509_is_self_signed(const x509_cert_t *c);
bool x509_valid_at(const x509_cert_t *c, u64 epoch_now);
bool x509_host_match(const x509_cert_t *c, const char *host);
/* SHA-256 fingerprint of the whole certificate (pinning / display). */
void x509_fingerprint(const x509_cert_t *c, u8 out[32]);

#endif
