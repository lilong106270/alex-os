/* o188: per-session TLS state for wss://.
 *
 * TLS used to be a singleton (one static set of state in tls.c /
 * tls13.c, one TCP slot 0, net_busy-guarded). wss:// needs up to 4
 * concurrent sessions (WS_MAX), each riding its own TCP slot, with
 * the handshake driven incrementally from the WS pump (one beat at
 * a time, never blocking). All per-connection state therefore lives
 * in this struct; tls.c / tls13.c keep a single "current session"
 * pointer (tls_cur_sess) and access the old static names through
 * #define aliases, so the existing handshake/record logic runs
 * unchanged on whichever session is current. The only state that
 * stays global is the CA root store (store_buf/store_ok/store_len
 * in tls.c): it is read-only after load and shared by all sessions.
 *
 * The struct is large (~100 KiB: record buffers dominate) and lives
 * in .bss, which this boot chain does not guarantee zeroed: every
 * session is explicitly reset by tls_sess_reset() before use (see
 * tls.c), and the pool bookkeeping is guarded by a magic cookie.
 * Arrays are written before they are read in every flow, so the
 * reset only has to cover scalars, counters, flags and pointers. */
#ifndef LONGOS_TLS_SESS_H
#define LONGOS_TLS_SESS_H
#include "types.h"
#include "aes.h"
#include "gcm.h"
#include "sha256.h"
#include "sha512.h"
#include "rsa.h"
#include "x509.h"
#include "tls13.h"

/* Handshake phases (tls_sess_hs_step drives them one beat at a time). */
#define TLS_HS_12_SEND_CH  0
#define TLS_HS_12_WAIT     1
#define TLS_HS_12_WAIT_FIN 2
#define TLS_HS_13_WAIT     3
#define TLS_HS_DONE        4
#define TLS_HS_FAILED      5
/* Returned by the incremental record readers when the next bytes
 * have not arrived yet: the caller must return "need more" for this
 * beat and retry on the next one. */
#define TLS_NEED_MORE      (-3)

#define TLS_REC_MAX 18432u

typedef struct tls_sess {
    /* Transport: 0 = the legacy singleton (net_tcp_* slot 0),
     * 1..7 = the WS TCP slot this session rides. */
    int slot;
    char host[96];
    int hs_phase;
    const char *hs_err;       /* failure label, valid when FAILED */

    /* ---- TLS 1.2 record layer (tls.c) ---- */
    u8 rec_buf[TLS_REC_MAX];
    u8 rec_hdr[5];            /* staged record header (nb path) */
    u32 rec_hdr_got, rec_got;
    u8 hs_buf[8192];
    u32 hs_len, hs_pos;
    u8 app_buf[18432];   /* o188: was 8192; a TLS record carries up to 16384 B of plaintext, and the read path rejects rlen > sizeof(app_buf) (W2 70 KiB echo died on a 16 KiB record) */
    u32 app_len, app_pos;
    bool sniff_pending;       /* next record read is the ServerHello */
    bool is_open;
    bool keys_w, keys_r;
    u64 seq_w, seq_r;
    u8 client_random[32], server_random[32];
    u8 master[48];
    u8 mac_w[32], mac_r[32];
    aes128_ctx aes_w, aes_r;
    sha256_ctx hs_hash;
    bool unpinned;
    u8 peer_fp[32];
    rsa_pub_t peer_pub;
    bool peer_pub_ok;
    int peer_key_alg;
    u8 peer_ec_x[48], peer_ec_y[48];   /* O213: 32 for P-256, 48 for P-384 */
    u16 chosen_suite;
    bool suite_is_gcm;
    gcm_ctx gcm_w, gcm_r;
    u8 salt_w[4], salt_r[4];
    u8 ske_x[48], ske_y[48];           /* O213: SKE point, 32 or 48 bytes by group */
    u8 ecdhe_priv[48], ecdhe_pub_x[48], ecdhe_pub_y[48];
    bool ske_ok;
    u16 ske_group;
    u8 ske_x25[32];
    u8 x25_priv[32], x25_pub[32];
    u8 ch_snap[1024];
    u32 ch_snap_len;
    /* o212: TLS session resumption + 0-RTT. psk/psk_suite are the
     * offered resumption PSK for this handshake (copied from the
     * ticket table at ClientHello build time); res13 is the
     * resumption master secret derived at handshake completion
     * (used to unwrap the PSK when a NewSessionTicket arrives).
     * early_secret is the PSK early secret (reused by the 1.3
     * drivers when the server selects the PSK). hs13_eearly is the
     * early-data write epoch; early_buf holds the caller-supplied
     * 0-RTT payload (GET request bytes, set before the handshake).
     * sh_sid is the session id echoed by the server in its
     * ServerHello (1.2 resumption decision). hs_resumed /
     * resumed_kind ("psk"/"sid"/"") describe this handshake for
     * the diagnostic log lines. */
    u8 psk[48]; u32 psk_len; u16 psk_suite;
    bool psk_offered; bool psk_selected;
    u8 res13[48]; u16 res13_suite; bool res13_ok;
    u8 early_secret[48]; u32 early_hlen;
    t13_epoch_t hs13_eearly; bool hs13_early_on;
    u8 early_buf[2048]; u32 early_len;
    bool early_want; bool early_sent; bool early_accepted;
    u8 sh_sid[32]; u32 sh_sid_len; bool sid12_resumed;
    u8 offer_sid[32]; u32 offer_sid_len;
    /* o212-fix6a: abbreviated 1.2 server-Finished transcript. The
     * server computes its Finished over CH+SH only (its hash
     * excludes our Finished), while the full handshake's includes
     * it (both proven by wire decryption + host PRF recomputation).
     * The ServerHello branch snapshots the hash (CH+SH) when an
     * abbreviated handshake is accepted; the verify sites use this
     * snapshot when sid12_resumed. Our Finished is sent only after
     * the server's Finished is consumed (fix9), so its verify_data
     * covers CH+SH+ServerFinished as RFC 5246 7.4.9 requires. */
    u8 abbr_hd[32]; bool abbr_hd_valid;
    bool hs_resumed; char resumed_kind[8];
    u8 ks_x_priv[32], ks_ec_priv[32];
    u8 ks_ec384_priv[48];             /* O213: P-384 key_share private scalar */
    bool conn13;
    u16 suite13;
    /* o210: ALPN negotiated by the last handshake on this session
     * ("h2", "http/1.1", or "" when none was negotiated). Cleared
     * in tls_sess_reset; written by the ServerHello (1.2) or
     * EncryptedExtensions (1.3) parsers. */
    char alpn[16];
    /* o212-fix7: Extended Master Secret negotiated for this
     * handshake (RFC 7627): the server echoed the EMS extension
     * in its ServerHello. When true, derive_keys uses the EMS
     * derivation (session hash) instead of the randoms. */
    bool ems_ok;
    /* o212-fix6b: when true the ClientHello offers h2 (o210
     * default); WebSocket connections set it false (http/1.1 only):
     * the WS upgrade is HTTP/1.1 and must never run on an h2
     * connection (server rejects it as a bad preface). */
    bool alpn_h2_ok;
    /* 1.2 certificate chain */
    x509_cert_t certs[4];
    u32 cert_count;
    bool chain_sig_ok;
    x509_cert_t anchor_cert;
    bool chain_anchored;
    /* 1.2 incremental driver progress */
    bool hs12_got_sh, hs12_got_cert, hs12_got_ccs;
    /* O213: OCSP staple (DER OCSPResponse) captured during the
     * handshake; verified before the handshake is accepted. */
    u8 ocsp_staple[2048];
    u32 ocsp_staple_len;
    bool ocsp_staple_present;

    /* ---- TLS 1.3 (tls13.c) ---- */
    u8 hs13_rec[TLS_REC_MAX];
    u8 hs13_plain[TLS_REC_MAX];
    u8 hs13_hdr[5];
    u32 hs13_hdr_got, hs13_rec_got;
    u8 hs13_buf[16384];
    u32 hs13_len, hs13_pos;
    /* data path (was d_* in tls13.c) */
    bool hs13_open;
    t13_epoch_t hs13_wr, hs13_rd;
    const t13_suite_t *hs13_su;
    u8 hs13_app[18432];  /* o188: same as app_buf (1.3 side) */
    u32 hs13_app_len, hs13_app_pos;
    bool hs13_close_sent;
    u8 hs13_rd_secret[T13_MAXH], hs13_wr_secret[T13_MAXH];
    /* incremental handshake driver (was function-local in
     * tls13_handshake) */
    t13_transcript_t hs13_tr;
    t13_epoch_t hs13_erd, hs13_ewr;      /* handshake epochs */
    u8 hs13_c_hs[T13_MAXH], hs13_s_hs[T13_MAXH];
    u8 hs13_hs_secret[T13_MAXH], hs13_empty_hash[T13_MAXH];
    /* CA store snapshot for the flight's chain anchor check
     * (the store itself is global in tls.c; this is just the
     * pointer/length/presence captured at begin time). */
    const u8 *hs13_ca_buf;
    u32 hs13_ca_len;
    bool hs13_ca_have;
    u16 hs13_sel_group;
    u8 hs13_share[97];              /* O213: 65 for P-256, 97 for P-384 */
    u32 hs13_share_len;
    u16 hs13_suite_id;
    int hs13_peer_key_alg;
    rsa_pub_t hs13_peer_pub;
    bool hs13_peer_pub_ok;
    u8 hs13_peer_ec_x[48], hs13_peer_ec_y[48], hs13_peer_fp[32];
    x509_cert_t hs13_certs[4];
    u32 hs13_cert_count;
    bool hs13_chain_sig_ok, hs13_chain_anchored;
    x509_cert_t hs13_anchor;
    bool hs13_got_ee, hs13_got_cert, hs13_got_cv, hs13_got_fin;
} tls_sess_t;

#endif
