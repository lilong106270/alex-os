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
    u8 peer_ec_x[32], peer_ec_y[32];
    u16 chosen_suite;
    bool suite_is_gcm;
    gcm_ctx gcm_w, gcm_r;
    u8 salt_w[4], salt_r[4];
    u8 ske_x[32], ske_y[32];
    u8 ecdhe_priv[32], ecdhe_pub_x[32], ecdhe_pub_y[32];
    bool ske_ok;
    u16 ske_group;
    u8 ske_x25[32];
    u8 x25_priv[32], x25_pub[32];
    u8 ch_snap[768];
    u32 ch_snap_len;
    u8 ks_x_priv[32], ks_ec_priv[32];
    bool conn13;
    u16 suite13;
    /* 1.2 certificate chain */
    x509_cert_t certs[4];
    u32 cert_count;
    bool chain_sig_ok;
    x509_cert_t anchor_cert;
    bool chain_anchored;
    /* 1.2 incremental driver progress */
    bool hs12_got_sh, hs12_got_cert, hs12_got_ccs;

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
    u8 hs13_share[65];
    u32 hs13_share_len;
    u16 hs13_suite_id;
    int hs13_peer_key_alg;
    rsa_pub_t hs13_peer_pub;
    bool hs13_peer_pub_ok;
    u8 hs13_peer_ec_x[32], hs13_peer_ec_y[32], hs13_peer_fp[32];
    x509_cert_t hs13_certs[4];
    u32 hs13_cert_count;
    bool hs13_chain_sig_ok, hs13_chain_anchored;
    x509_cert_t hs13_anchor;
    bool hs13_got_ee, hs13_got_cert, hs13_got_cv, hs13_got_fin;
} tls_sess_t;

#endif
