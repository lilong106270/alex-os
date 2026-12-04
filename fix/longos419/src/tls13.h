/* O164: TLS 1.3 (RFC 8446) client internals shared by tls13.c:
 * the RFC 8446 section 7.1 key schedule over HKDF-SHA-256/384 and
 * the TLS 1.3 Certificate message processing used by the handshake.
 *
 * Scope: full handshake only. Suites TLS_AES_128_GCM_SHA256
 * (0x1301) and TLS_AES_256_GCM_SHA384 (0x1302); groups x25519 and
 * secp256r1; signatures ecdsa_secp256r1_sha256,
 * ecdsa_secp256r1_sha384 (transcript truncated per FIPS 186-4),
 * rsa_pss_rsae_sha256, rsa_pss_rsae_sha384 and rsa_pkcs1_sha256
 * (the last for certificate chains only — 1.3 forbids PKCS#1 v1.5
 * in CertificateVerify). No PSK, no 0-RTT, no session resumption,
 * no client certificates, no HelloRetryRequest (both groups are
 * sent in the first ClientHello, so a conforming server never has
 * reason to send one). */
#ifndef LONGOS_TLS13_H
#define LONGOS_TLS13_H
#include "types.h"
#include "x509.h"
#include "sha256.h"
#include "sha512.h"
#include "gcm.h"

/* Hash-length-parameterized view of a TLS 1.3 cipher suite: all key
 * schedule sizes key off hlen (32 for SHA-256 suites, 48 SHA-384). */
#define T13_MAXH 48


/* Forward declaration: the per-session TLS state (defined in
 * tls_sess.h). The incremental 1.3 driver takes it explicitly. */
typedef struct tls_sess tls_sess_t;
typedef struct {
    u16 id;          /* 0x1301 / 0x1302 */
    int hlen;        /* 32 / 48 */
    int key_len;     /* 16 / 32 */
    bool sha384;     /* hash selection for every schedule step */
} t13_suite_t;
/* o188: the 1.3 record epoch and the transcript hash live in the
 * per-session struct (tls_sess.h) now, so the incremental handshake
 * driver can keep them across beats. Moved here from tls13.c so
 * both tls13.c and tls_sess.h see the same layout. */
typedef struct {
    gcm_ctx g;
    u8 iv[12];
    u64 seq;
    bool on;
} t13_epoch_t;

typedef struct {
    const t13_suite_t *su;
    sha256_ctx h256;
    sha384_ctx h384;
} t13_transcript_t;

/* HKDF-Expand-Label (RFC 8446 7.1): out = HKDF-Expand(secret,
 * HkdfLabel(L, "tls13 " || label, context), L). context may be a
 * transcript hash (hlen bytes) or empty (context_len 0, e.g. for
 * "key"/"iv"/"finished" derivations). */
void t13_expand_label(const t13_suite_t *su, const u8 *secret,
                      const char *label, const u8 *context, u32 context_len,
                      u8 *out, u32 out_len);

/* Derive-Secret(secret, label, transcript-so-far) where the
 * transcript is handed in as its already-computed hash. */
void t13_derive_secret_h(const t13_suite_t *su, const u8 *secret,
                         const char *label, const u8 *transcript_hash,
                         u8 *out /* hlen */);

/* Early Secret for the no-PSK case: HKDF-Extract(0, 0). */
void t13_early_secret(const t13_suite_t *su, u8 *out /* hlen */);

/* The handshake driver: entered from tls.c's tls_connect when the
 * ServerHello carries supported_versions = 0x0304. Everything up to
 * and including the ServerHello transcript bytes is handed over:
 * ch_msg/sh_msg are the exact handshake messages (4-byte headers
 * included) the transcript starts with; the x25519 and P-256
 * private keys are the ones whose public halves went into the
 * ClientHello key_share. On success the 1.3 data path owns the
 * connection (tls13_read/write/close) and the negotiated suite is
 * reported via *suite_out; tls.c's 1.2 record state stays untouched
 * (its seq counters are only meaningful in its own path). Return
 * labels mirror tls.h's error set. */
struct t13_ca_anchor;
const char *tls13_handshake(const char *host, bool host_is_ip,
                            const u8 *ch_msg, u32 ch_len,
                            const u8 *sh_msg, u32 sh_len,
                            const u8 *sh_body, u32 sh_body_len,
                            const u8 x25519_priv[32],
                            const u8 ec_priv[32],
                            const u8 ec384_priv[48],   /* O213: P-384 key_share */
                            const struct t13_ca_anchor *ca,
                            u16 *suite_out, bool *unpinned_out,
                            u8 peer_fp_out[32]);

/* Root store as tls.c loads it from /CA.BND (O166): the framed
 * bundle bytes and a presence flag. Mirrors tls.c's file-scope
 * statics. (The name is kept from the O164 pinned-anchor era.) */
struct t13_ca_anchor { const u8 *buf; u32 len; bool have; };

/* o188: incremental 1.3 handshake driver for wss://. tls13_hs_begin
 * parses the ServerHello (already framed by the 1.2 driver) and runs
 * the key schedule up to the handshake epoch; tls13_hs_step drives
 * the server flight (EE/Certificate/CV/Finished) one pump beat at a
 * time. Returns 0 = open, 1 = need more, -1 = failed (label in
 * s->hs_err); tls13_hs_begin returns an error label or 0. */
const char *tls13_hs_begin(tls_sess_t *s,
                           const u8 *sh_msg, u32 sh_len,
                           const u8 *sh_body, u32 sh_body_len,
                           const struct t13_ca_anchor *ca);
int tls13_hs_step(tls_sess_t *s);

/* o212: PSK / 0-RTT helpers for tls.c's ClientHello builder and the
 * handshake drivers. tls13_suite_by_id returns the suite record for
 * 0x1301/0x1302 or 0. tls13_psk_early_secret derives the PSK early
 * secret (HKDF-Extract(0, PSK)). tls13_early_setup derives the
 * client early traffic secret from the sent ClientHello transcript
 * and arms the session's early-data write epoch (hs13_eearly).
 * tls13_early_write sends one application-data record under the
 * early epoch (false when no early epoch is armed). */
const t13_suite_t *tls13_suite_by_id(u16 id);
void tls13_psk_early_secret(u16 suite_id, const u8 *psk, u32 psk_len, u8 *early_out);
void tls13_early_setup(tls_sess_t *s, const u8 *ch_msg, u32 ch_len);
bool tls13_early_write(tls_sess_t *s, const u8 *data, u32 len);

/* Data path (valid after a successful tls13_handshake). */
int  tls13_read(u8 *out, u32 cap);
/* o188: non-blocking 1.3 data read for the wss:// pump: >0 bytes,
   0 = nothing available yet, -1 = error/closed. Never sleeps. */
int  tls13_read_nb(u8 *out, u32 cap);
int  tls13_write(const u8 *data, u32 len);
void tls13_close(void);
bool tls13_active(void);

/* Process a TLS 1.3 Certificate message body: context string (must
 * be empty for a server certificate), certificate_request_context
 * length byte, then a 3-byte list length and CertificateEntry items
 * (cert_data vector + extensions vector each). Verifies the chain
 * signatures immediately and anchors the leaf key + fingerprint
 * into the caller's outputs, mirroring tls.c's 1.2 path. Error
 * labels mirror tls.h's set. */
const char *t13_process_certs(const u8 *p, u32 n,
                              x509_cert_t *certs, u32 *cert_count_out,
                              bool have_store, const u8 *store_buf, u32 store_len,
                              bool *chain_sig_ok_out, bool *anchored_out,
                              x509_cert_t *anchor_out,
                              int *peer_key_alg_out,
                              rsa_pub_t *peer_pub_out, bool *peer_pub_ok_out,
                              u8 peer_ec_x_out[48], u8 peer_ec_y_out[48],
                              u8 peer_fp_out[32],
                              u8 *staple_out, u32 staple_cap,
                              u32 *staple_len_out);   /* O213: leaf status_request ext */

#endif
