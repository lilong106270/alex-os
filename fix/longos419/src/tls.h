/* O33 + O163 + O164: TLS client. The ClientHello offers TLS 1.3
 * first (tls13.c): suites TLS_AES_128_GCM_SHA256 (0x1301) and
 * TLS_AES_256_GCM_SHA384 (0x1302), groups x25519 and secp256r1
 * (both key shares sent up front), RSA-PSS/ECDSA CertificateVerify
 * verification, HKDF key schedule, downgrade-sentinel check on the
 * 1.2 path. When the server does not select 1.3, the TLS 1.2 path
 * below runs unchanged: ECDHE-RSA-AES128-GCM-SHA256 (0xC02F) and
 * ECDHE-ECDSA-AES128-GCM-SHA256 (0xC02B) - P-256 ECDHE key exchange
 * (forward secrecy) with AES-128-GCM AEAD records - plus the legacy
 * TLS_RSA_WITH_AES_128_CBC_SHA256 (0x003C: static RSA, CBC with
 * HMAC-SHA256) as fallback. SHA-256 PRF throughout the 1.2 path.
 * Certificate chains are verified with x509.c (RSA, ECDSA and,
 * since O164, RSASSA-PSS signatures). Since O166 the trust model
 * is a real root store: /CA.BND on the system volume holds a
 * framed bundle (3-byte BE length || DER, repeated) of trusted
 * root CA certificates, and a chain is accepted when it builds —
 * issuer-name match plus signature — up to one of them; the
 * server need not send the root. Intermediates and the anchor
 * must carry BasicConstraints CA. There is no TOFU fallback:
 * without a store, or without an anchor in it, the handshake
 * fails "untrusted", and tls_unpinned() is always false. No
 * revocation (CRL/OCSP), no CT, no AIA chasing — the chain must
 * arrive complete, as with any browser. One connection at a
 * time over the single TCP session (net_busy), like HTTP.
 *
 * Boundaries: TLS 1.3 is full-handshake only - no PSK, no 0-RTT,
 * no session resumption/tickets (NewSessionTicket is parsed and
 * ignored), no HelloRetryRequest (both groups are offered, so a
 * conforming server never sends one), no client certificates, no
 * middlebox-compatibility mode of our own (we never send a dummy
 * CCS; a peer's dummy CCS is recognised and skipped, as RFC 8446
 * 5.1 requires of receivers), KeyUpdate is honoured (epochs roll,
 * a requested reciprocal update is sent).
 * TLS 1.2: no session resumption, no renegotiation, no client
 * certificates. */
#ifndef LONGOS_TLS_H
#define LONGOS_TLS_H
#include "types.h"
typedef struct tls_sess tls_sess_t;

/* NULL on success; a static label on failure ("resolve", "tcp",
 * "protocol", "alert", "suite", "ske-sig", "cert-parse", "cert-chain",
 * "cert-expired", "hostname", "untrusted", "finished", "record"). */
const char *tls_connect(const char *host, u16 port);
int  tls_write(const u8 *data, u32 len);                 /* >=0 ok, -1 error */
int  tls_read(u8 *out, u32 cap, u32 timeout_ticks);      /* >0 data, 0 closed/timeout, -1 error */
void tls_close(void);
bool tls_unpinned(void);
void tls_peer_fingerprint(u8 out[32]);

/* o210: ALPN negotiated by the legacy session's last handshake
 * ("h2", "http/1.1", or "" when none). */
const char *tls_get_alpn(void);
/* o210: scan an extension list for ALPN (type 16) and copy the first
 * offered protocol into out (16 bytes incl. NUL). Only "h2" and
 * "http/1.1"-family names are recorded; anything else, a malformed
 * list, or no ALPN extension leaves out empty. Shared by the TLS
 * 1.2 ServerHello parser (tls.c) and the TLS 1.3
 * EncryptedExtensions parser (tls13.c). */
void tls_parse_alpn(const u8 *ext, u32 elen, char *out);

/* o188: per-session TLS for wss:// (TLS_SESS_MAX mirrors WS_MAX).
 * A session rides one WS TCP slot (1..7) and its handshake is driven
 * incrementally from the WS pump (tls_sess_hs_step, one beat at a
 * time, never blocking, never sleeping). The legacy singleton
 * (tls_connect/read/write/close over slot 0) is untouched. The CA
 * store is loaded once, lock-free, via tls_store_ensure() before the
 * first handshake step; the store itself stays shared/global.
 * Callers: tls_sess_* may only be called from the WS pump (Part B,
 * net_rx_lock held, net_busy held by the pump's test-and-set).
 * tls_sess_hs_step returns 0 = open, 1 = need more (retry next
 * beat), -1 = failed (label via tls_sess_err). tls_sess_read returns
 * >0 bytes, 0 = nothing available yet, -1 = error/closed.
 * tls_sess_write sends one TLS record (len capped at 4096) and
 * returns the bytes written or -1. tls_sess_close sends a
 * best-effort close_notify; it does not close the TCP slot (the WS
 * engine owns the slot lifecycle). */
#define TLS_SESS_MAX 4
int  tls_sess_alloc(void);                       /* >=0 index, -1 none free */
void tls_sess_free(int idx);
void tls_sess_begin(int idx, const char *host, int slot);
int  tls_sess_hs_step(int idx);
const char *tls_sess_err(int idx);
int  tls_sess_read(int idx, u8 *out, u32 cap);
int  tls_sess_write(int idx, const u8 *data, u32 len);
void tls_sess_close(int idx);
bool tls_sess_open(int idx);
const char *tls_sess_alpn(int idx);          /* o211: pool session ALPN */
void tls_sess_no_h2(int idx);               /* o212-fix6b: WS offers http/1.1 only */
/* o212: per-session resumption / 0-RTT outcome (pool sessions). */
bool tls_sess_is_resumed(int idx);
const char *tls_sess_resumed_kind(int idx);
bool tls_sess_set_early_data(int idx, const u8 *data, u32 len);
bool tls_sess_get_early_accepted(int idx);

/* o212: TLS session resumption tickets. Both tables are memory
 * only: never written to disk, never printed (not even their secret
 * bytes). A ticket is opaque server state, valid only for the host
 * that issued it. Table sizes: 4 entries each; a 1.2 entry lives
 * 3600 s locally, a 1.3 entry lives its server-advertised lifetime
 * (capped at 7 days). */
void tls_ticket13_store(const char *host, u16 suite_id, const u8 *psk, u32 psk_len,
                        const u8 *ticket, u32 ticket_len, u32 lifetime_s,
                        u32 age_add, u32 max_early);
bool tls_ticket13_lookup(const char *host, u16 *suite_id_out, u8 *psk_out, u32 *psk_len_out,
                         u8 *ticket_out, u32 *ticket_len_out, u32 *max_early_out,
                         u32 *obfuscated_age_out);
void tls_ticket12_store(const char *host, u16 suite_id, const u8 *sid, u32 sid_len,
                        const u8 *master, u32 master_len);
bool tls_ticket12_lookup(const char *host, u16 *suite_id_out, u8 *sid_out, u32 *sid_len_out,
                         u8 *master_out, u32 *master_len_out);
void tls_tickets_clear(void);
void tls_tickets_dump(void);

/* o212: 0-RTT early data. Off by default; only GET (idempotent)
 * requests may ride it, and only when the offered ticket advertises
 * max_early_data > 0. Early data is replayable by design — the
 * caller opts in knowing that. */
void tls_set_early_data_enabled(bool on);
bool tls_early_data_enabled(void);
void tls_set_early_data(const u8 *data, u32 len);
/* o212: legacy (tlsget) session 0-RTT outcome, for the shell driver. */
bool tls_legacy_early_sent(void);
bool tls_legacy_early_accepted(void);
/* Mark a session failed (label kept for the pump's serial log). The
 * TCP slot is NOT closed here: the WS engine owns the slot
 * lifecycle. Returns -1. */
int  tls_sess_fail(tls_sess_t *s, const char *label);
void tls_store_ensure(void);                     /* load /CA.BND once */

/* Slot-aware transport used by the record layers: legacy sessions
 * (slot 0) use the ACK-awaited net_tcp_send; WS sessions use the
 * fire-and-forget nb slot send. Only valid with net_rx_lock held
 * (pump Part B) or from the legacy blocking path (slot 0). */
bool tls_send_bytes(const u8 *data, u32 len);
/* Non-blocking drain from the current session's slot (wss:// only):
 * bytes copied now (0 = nothing yet), -1 if the slot is dead.
 * Caller holds net_rx_lock (pump Part B). */
int  tls_recv_avail(u8 *dst, u32 cap);

/* O164: TLS 1.3 data path, implemented in tls13.c. tls_read /
 * tls_write / tls_close dispatch to these whenever the negotiated
 * connection is 1.3; they are not called directly by consumers. */
int  tls13_read(u8 *out, u32 cap);
int  tls13_write(const u8 *data, u32 len);
void tls13_close(void);
bool tls13_active(void);

#endif
