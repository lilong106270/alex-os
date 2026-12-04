/* O164: TLS 1.3 (RFC 8446) client — the key schedule and message
 * processing; the handshake driver at the bottom is entered from
 * tls.c's tls_connect when the ServerHello carries the
 * supported_versions extension selecting 0x0304.
 *
 * Data path split: tls.c owns the socket, the record pump and the
 * 1.2 state machine (untouched). This file re-implements the small
 * transport pieces it needs (fill/send, record protection under the
 * 1.3 epoch keys) around the same net_tcp_* session tls.c opened;
 * tls.c hands over right after it has buffered the ServerHello.
 *
 * Scope (see tls13.h): full handshake, suites 0x1301/0x1302, groups
 * x25519 + secp256r1, no PSK/0-RTT/resumption/client certs/HRR. */
#include "tls13.h"
#include "tls_sess.h"
#include "tls.h"
#include "net.h"
#include "serial.h"
#include "sha256.h"
#include "sha512.h"
#include "hmac.h"
#include "hkdf.h"
#include "gcm.h"
#include "rsa.h"
#include "ec.h"
#include "ec384.h"   /* O213: P-384 ECDHE / CV verify */
#include "ocsp.h"    /* O213: stapled OCSP verification */
#include "x25519.h"
#include "rng.h"
#include "rtc.h"


/* o188: per-connection 1.3 state moved into struct tls_sess
 * (tls_sess.h); the names below alias onto the current session
 * (tls_cur_sess, defined in tls.c). The legacy entry points set it
 * to &tls_legacy; the wss:// entry points set it to &tls_pool[idx]. */
extern tls_sess_t *tls_cur_sess;
#define t13_rec        (tls_cur_sess->hs13_rec)
#define t13_plain      (tls_cur_sess->hs13_plain)
#define t13_hs         (tls_cur_sess->hs13_buf)
#define t13_hs_len     (tls_cur_sess->hs13_len)
#define t13_hs_pos     (tls_cur_sess->hs13_pos)
#define d_open         (tls_cur_sess->hs13_open)
#define d_wr           (tls_cur_sess->hs13_wr)
#define d_rd           (tls_cur_sess->hs13_rd)
#define d_su           (tls_cur_sess->hs13_su)
#define d_app          (tls_cur_sess->hs13_app)
#define d_app_len      (tls_cur_sess->hs13_app_len)
#define d_app_pos      (tls_cur_sess->hs13_app_pos)
#define d_close_sent   (tls_cur_sess->hs13_close_sent)
#define d_rd_secret    (tls_cur_sess->hs13_rd_secret)
#define d_wr_secret    (tls_cur_sess->hs13_wr_secret)
#define t13_certs      (tls_cur_sess->hs13_certs)
#define hs13_hdr       (tls_cur_sess->hs13_hdr)
#define hs13_hdr_got   (tls_cur_sess->hs13_hdr_got)
#define hs13_rec_got   (tls_cur_sess->hs13_rec_got)

/* ---------- shared helpers (local copies; tls.c's are static) --- */
static void t13_be16(u8 *p, u32 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static u32 t13_rd16(const u8 *p) { return ((u32)p[0] << 8) | p[1]; }
static u32 t13_rd24(const u8 *p) { return ((u32)p[0] << 16) | ((u32)p[1] << 8) | p[2]; }
static bool t13_mem_eq(const u8 *a, const u8 *b, u32 n) {
    u8 d = 0; for (u32 i = 0; i < n; i++) d |= (u8)(a[i] ^ b[i]); return d == 0;
}

static bool t13_fill(u8 *dst, u32 n) {
    u32 got = 0;
    int stalls = 0;
    while (got < n) {
        int r = net_tcp_read(dst + got, n - got, 400);
        if (r < 0) return false;
        if (r == 0) { if (++stalls > 8) return false; continue; }
        stalls = 0;
        got += (u32)r;
    }
    return true;
}

/* ---------- key schedule (RFC 8446 7.1) ---------- */
void t13_expand_label(const t13_suite_t *su, const u8 *secret,
                      const char *label, const u8 *context, u32 context_len,
                      u8 *out, u32 out_len) {
    /* HkdfLabel: uint16 length || opaque label<7..255> ||
     * opaque context<0..255>; label is "tls13 " + the bare label. */
    u8 info[2 + 1 + 6 + 24 + 1 + T13_MAXH];
    u32 n = 0;
    t13_be16(info + n, out_len); n += 2;
    u32 ll = 6; while (label[ll - 6]) ll++;
    info[n++] = (u8)(ll);                       /* 6 = strlen("tls13 ") */
    const char *pfx = "tls13 ";
    for (int i = 0; i < 6; i++) info[n++] = (u8)pfx[i];
    for (u32 i = 6; i < ll; i++) info[n++] = (u8)label[i - 6];
    info[n++] = (u8)context_len;
    for (u32 i = 0; i < context_len; i++) info[n++] = context[i];
    if (su->sha384) hkdf_sha384_expand(secret, info, n, out, out_len);
    else hkdf_sha256_expand(secret, info, n, out, out_len);
}

void t13_derive_secret_h(const t13_suite_t *su, const u8 *secret,
                         const char *label, const u8 *transcript_hash,
                         u8 *out) {
    t13_expand_label(su, secret, label, transcript_hash, (u32)su->hlen,
                     out, (u32)su->hlen);
}

void t13_early_secret(const t13_suite_t *su, u8 *out) {
    u8 zeros[T13_MAXH];
    for (int i = 0; i < su->hlen; i++) zeros[i] = 0;
    if (su->sha384) hkdf_sha384_extract(zeros, 48, zeros, 48, out);
    else hkdf_sha256_extract(zeros, 32, zeros, 32, out);
}

/* Extract with the suite hash: out = HKDF-Extract(salt, ikm). */
static void t13_extract_h(const t13_suite_t *su, const u8 *salt, const u8 *ikm, u8 *out) {
    if (su->sha384) hkdf_sha384_extract(salt, 48, ikm, 48, out);
    else hkdf_sha256_extract(salt, 32, ikm, 32, out);
}

static void t13_extract(const t13_suite_t *su, const u8 *salt, const u8 *ikm, u32 ikm_len, u8 *out) {
    /* IKM length is the (EC)DHE size: 32 bytes for x25519 / P-256,
     * 48 bytes for P-384 (O213), independent of the suite hash.
     * Only the salt is hlen long. (Was: ikm also hlen - for SHA-384
     * suites that fed 16 bytes of adjacent stack past the 32-byte
     * shared secret into the extract; found by o164 round-3 keylog
     * comparison.) */
    if (su->sha384) hkdf_sha384_extract(salt, 48, ikm, ikm_len, out);
    else hkdf_sha256_extract(salt, 32, ikm, ikm_len, out);
}

/* ---------- transcript hash ---------- */

static void t13_tr_init(t13_transcript_t *t, const t13_suite_t *su) {
    t->su = su;
    if (su->sha384) sha384_init(&t->h384); else sha256_init(&t->h256);
}
static void t13_tr_update(t13_transcript_t *t, const u8 *data, u32 n) {
    if (t->su->sha384) sha384_update(&t->h384, data, n);
    else sha256_update(&t->h256, data, n);
}
static void t13_tr_hash(t13_transcript_t *t, u8 *out) {
    if (t->su->sha384) { sha384_ctx c = t->h384; sha384_final(&c, out); }
    else { sha256_ctx c = t->h256; sha256_final(&c, out); }
}

/* ---------- Certificate message (RFC 8446 4.4.2) ---------- */
const char *t13_process_certs(const u8 *p, u32 n,
                              x509_cert_t *certs, u32 *cert_count_out,
                              bool have_store, const u8 *store_buf, u32 store_len,
                              bool *chain_sig_ok_out, bool *anchored_out,
                              x509_cert_t *anchor_out,
                              int *peer_key_alg_out,
                              rsa_pub_t *peer_pub_out, bool *peer_pub_ok_out,
                              u8 peer_ec_x_out[48], u8 peer_ec_y_out[48],
                              u8 peer_fp_out[32],
                              u8 *staple_out, u32 staple_cap, u32 *staple_len_out) {
    *staple_len_out = 0;   /* O213: no staple unless the leaf entry carries one */
    if (n < 1) return "cert-parse";
    u32 ctx_len = p[0];
    if (ctx_len != 0) return "cert-parse";       /* server cert: empty context */
    if (n < 1 + ctx_len + 3) return "cert-parse";
    const u8 *q = p + 1 + ctx_len;
    u32 total = t13_rd24(q);
    if (total + 3 != n - 1 - ctx_len) return "cert-parse";
    q += 3;
    u32 left = total;
    u32 count = 0;
    while (left > 0) {
        if (left < 3) return "cert-parse";
        u32 cl = t13_rd24(q);
        if (cl + 3 > left || cl < 64 || cl > 4096) return "cert-parse";
        const u8 *der = q + 3;
        u32 rest = left - 3 - cl;
        if (rest < 2) return "cert-parse";
        u32 ext_len = t13_rd16(der + cl);
        if (2 + ext_len > rest) return "cert-parse";
        if (count >= 4) return "cert-parse";
        if (!x509_parse(&certs[count], der, cl)) return "cert-parse";
        /* O213: capture the leaf entry's status_request extension
         * (type 5) — the stapled OCSP response. Only the first
         * (leaf) entry carries one. */
        if (count == 0 && ext_len > 0) {
            const u8 *e = der + cl + 2;
            const u8 *eend = e + ext_len;
            while (e + 4 <= eend) {
                u16 et = (u16)t13_rd16(e);
                u32 el = t13_rd16(e + 2);
                if (e + 4 + el > eend) return "cert-parse";
                if (et == 5) {
                    /* extension_data is a CertificateStatus struct:
                     * 1-byte type (1 = ocsp) + 3-byte response length
                     * + OCSPResponse DER. The verifier takes the bare
                     * DER — strip the 4-byte header here (wire-proven:
                     * s_server sends 01 000139 30820135...). */
                    if (el < 4 || e[4] != 1) return "cert-parse";
                    u32 rl = t13_rd24(e + 5);
                    if (4 + rl != el || rl > staple_cap) return "cert-parse";
                    for (u32 i = 0; i < rl; i++) staple_out[i] = e[8 + i];
                    *staple_len_out = rl;
                }
                e += 4 + el;
            }
        }
        count++;
        q += 3 + cl + 2 + ext_len;
        left -= 3 + cl + 2 + ext_len;
    }
    if (count == 0) return "cert-parse";
    *cert_count_out = count;
    bool ok = true;
    for (u32 i = 0; i + 1 < count; i++) {
        if (!x509_issued_by(&certs[i], &certs[i + 1]) ||
            !x509_verify_sig_cert(&certs[i], &certs[i + 1])) ok = false;
    }
    /* O166: same rules as the 1.2 path — intermediates must be CAs,
     * and the top of the sent chain must anchor into the /CA.BND
     * root store (the root itself need not be sent). */
    for (u32 i = 1; i < count; i++)
        if (!certs[i].is_ca) ok = false;
    *chain_sig_ok_out = ok;
    *anchored_out = have_store &&
        x509_store_anchor(&certs[count - 1], store_buf, store_len, anchor_out);
    *peer_key_alg_out = certs[0].key_alg;
    *peer_pub_ok_out = false;
    if (*peer_key_alg_out == X509_KEY_RSA) {
        *peer_pub_out = certs[0].pub;
        *peer_pub_ok_out = true;
    } else if (*peer_key_alg_out == X509_KEY_EC_P256) {
        for (int i = 0; i < 32; i++) {
            peer_ec_x_out[i] = certs[0].ec_x[i];
            peer_ec_y_out[i] = certs[0].ec_y[i];
        }
    } else if (*peer_key_alg_out == X509_KEY_EC_P384) {   /* O213 */
        for (int i = 0; i < 48; i++) {
            peer_ec_x_out[i] = certs[0].ec_x[i];
            peer_ec_y_out[i] = certs[0].ec_y[i];
        }
    }
    x509_fingerprint(&certs[0], peer_fp_out);
    return 0;
}

/* ---------- 1.3 record protection ---------- */
#define T13_REC_MAX 18432


/* The handshake parser must clear its entry state on entry: the
 * 1.2 half of a hybrid process leaves equivalent globals clean by
 * tls_connect's reset block, and t13_process_certs mirrors the 1.2
 * process_certs (which relies on tls_connect for the reset). A
 * stale cert_count from an earlier 1.3 handshake made the 1.2 path
 * report Certificate for a connection that had only received a
 * ServerHello when tls13_handshake was entered from the 1.2 SH
 * branch (o164 round 4). */

static void t13_epoch_keys(t13_epoch_t *e, const t13_suite_t *su,
                           const u8 *traffic_secret) {
    u8 key[32];
    t13_expand_label(su, traffic_secret, "key", 0, 0, key, (u32)su->key_len);
    gcm_init(&e->g, key, (u32)su->key_len);
    t13_expand_label(su, traffic_secret, "iv", 0, 0, e->iv, 12);
    e->seq = 0;
    e->on = true;
}

static void t13_nonce(const t13_epoch_t *e, u8 out[12]) {
    for (int i = 0; i < 12; i++) out[i] = e->iv[i];
    for (int i = 0; i < 8; i++) out[11 - i] ^= (u8)(e->seq >> (i * 8));
}

/* ---------- o212: PSK / 0-RTT helpers (called from tls.c) ---------- */
static bool t13_write_record(t13_epoch_t *e, u8 inner_type,
                             const u8 *data, u32 len);
const t13_suite_t *tls13_suite_by_id(u16 id) {
    static const t13_suite_t SUITE_1301 = { 0x1301, 32, 16, false };
    static const t13_suite_t SUITE_1302 = { 0x1302, 48, 32, true };
    if (id == 0x1301) return &SUITE_1301;
    if (id == 0x1302) return &SUITE_1302;
    return 0;
}

/* Early Secret for a PSK handshake: HKDF-Extract(0, PSK) (RFC 8446
 * 7.1). The PSK is the resumption secret's expanded form, hlen
 * bytes for the suite; anything else is rejected (no early secret). */
void tls13_psk_early_secret(u16 suite_id, const u8 *psk, u32 psk_len, u8 *early_out) {
    const t13_suite_t *su = tls13_suite_by_id(suite_id);
    if (!su || psk_len != (u32)su->hlen) return;
    u8 zeros[T13_MAXH];
    for (int i = 0; i < T13_MAXH; i++) zeros[i] = 0;
    t13_extract_h(su, zeros, psk, early_out);
}

/* Arm the session's early-data write epoch from the ClientHello the
 * caller just sent (ch_msg includes the 4-byte handshake header).
 * Derives the early secret from the offered PSK (kept in the
 * session for the handshake drivers) and the client early traffic
 * secret from the ClientHello transcript hash. No-op when no PSK
 * was offered. */
void tls13_early_setup(tls_sess_t *s, const u8 *ch_msg, u32 ch_len) {
    const t13_suite_t *su;
    if (!s->psk_offered) return;
    su = tls13_suite_by_id(s->psk_suite);
    if (!su || s->psk_len != (u32)su->hlen) return;
    tls13_psk_early_secret(s->psk_suite, s->psk, s->psk_len, s->early_secret);
    s->early_hlen = (u32)su->hlen;
    {
        t13_transcript_t tr;
        u8 th[T13_MAXH], c_early[T13_MAXH];
        t13_tr_init(&tr, su);
        t13_tr_update(&tr, ch_msg, ch_len);
        t13_tr_hash(&tr, th);
        t13_derive_secret_h(su, s->early_secret, "c e traffic", th, c_early);
        t13_epoch_keys(&s->hs13_eearly, su, c_early);
    }
    s->hs13_early_on = true;
}

/* Send one application-data record under the early epoch. The
 * caller must have armed the epoch with tls13_early_setup and must
 * hold no lock the record layer needs (tls_send_bytes is
 * slot-aware, same as the handshake records). */
bool tls13_early_write(tls_sess_t *s, const u8 *data, u32 len) {
    if (!s->hs13_early_on) return false;
    tls_cur_sess = s;
    return t13_write_record(&s->hs13_eearly, 23, data, len);
}

/* Read+decrypt one record under epoch e. Returns the inner content
 * type (>0) with plaintext in t13_plain and *out_len set (content
 * only, padding and the inner type stripped), or -1. */
/* Decrypt one staged record: hdr[5] + ciphertext in t13_rec[0..len).
 * Returns the inner content type (>0) with plaintext in t13_plain
 * and *out_len set (content only, padding and the inner type
 * stripped), or -1. Shared by the blocking reader (legacy) and
 * the incremental reader (wss://, o188). */
static int t13_read_record_decrypt(t13_epoch_t *e, const u8 *hdr, u32 len, u32 *out_len) {
    u8 nonce[12];
    t13_nonce(e, nonce);
    u8 aad[5];
    for (int i = 0; i < 5; i++) aad[i] = hdr[i];
    if (!gcm_decrypt(&e->g, nonce, aad, 5, t13_rec, len - 16,
                     t13_rec + len - 16, t13_plain)) return -1;
    e->seq++;
    /* strip zero padding; the last nonzero byte is the inner type */
    u32 n = len - 16;
    while (n > 0 && t13_plain[n - 1] == 0) n--;
    if (n == 0) return -1;                                   /* all padding */
    int type = t13_plain[n - 1];
    *out_len = n - 1;
    return type;
}

/* Read+decrypt one record under epoch e. Returns the inner content
 * type (>0) with plaintext in t13_plain and *out_len set (content
 * only, padding and the inner type stripped), or -1. */
static int t13_read_record(t13_epoch_t *e, u32 *out_len) {
    u8 hdr[5];
    if (!t13_fill(hdr, 5)) return -1;
    u32 len = t13_rd16(hdr + 3);
    if (hdr[0] == 20) {
        /* Plaintext record on a protected epoch: the only legal one
         * is the dummy CCS of RFC 8446 5.1 middlebox compatibility
         * (a single 0x01 byte). Peel and report it as outer type 20
         * WITHOUT decrypting and WITHOUT consuming a sequence
         * number; callers skip it. */
        if (len != 1) return -1;
        u8 b;
        if (!t13_fill(&b, 1)) return -1;
        if (b != 0x01) return -1;
        *out_len = 0;
        return 20;
    }
    if (hdr[0] != 23 && e->on) return -1;   /* protected records are type 23 */
    if (len > T13_REC_MAX) return -1;
    if (!t13_fill(t13_rec, len)) return -1;
    return t13_read_record_decrypt(e, hdr, len, out_len);
}

/* o188: incremental record read for wss://. Stages the header +
 * payload across beats (hs13_hdr/hs13_rec_got); returns
 * TLS_NEED_MORE when the next bytes have not arrived yet. The
 * dummy-CCS special case (outer type 20, one 0x01 byte) is
 * staged the same way. */
static int t13_read_record_nb(t13_epoch_t *e, u32 *out_len) {
    while (hs13_hdr_got < 5) {
        int n = tls_recv_avail(hs13_hdr + hs13_hdr_got, 5 - hs13_hdr_got);
        if (n < 0) return -1;
        if (n == 0) return TLS_NEED_MORE;
        hs13_hdr_got += (u32)n;
    }
    u32 len = t13_rd16(hs13_hdr + 3);
    if (hs13_hdr[0] == 20) {
        if (len != 1) return -1;
        while (hs13_rec_got < 1) {
            int n = tls_recv_avail(t13_rec + hs13_rec_got, 1 - hs13_rec_got);
            if (n < 0) return -1;
            if (n == 0) return TLS_NEED_MORE;
            hs13_rec_got += (u32)n;
        }
        if (t13_rec[0] != 0x01) return -1;
        hs13_hdr_got = 0; hs13_rec_got = 0;
        *out_len = 0;
        return 20;
    }
    if (hs13_hdr[0] != 23 && e->on) return -1;
    if (len > T13_REC_MAX) return -1;
    while (hs13_rec_got < len) {
        int n = tls_recv_avail(t13_rec + hs13_rec_got, len - hs13_rec_got);
        if (n < 0) return -1;
        if (n == 0) return TLS_NEED_MORE;
        hs13_rec_got += (u32)n;
    }
    hs13_hdr_got = 0; hs13_rec_got = 0;
    return t13_read_record_decrypt(e, hs13_hdr, len, out_len);
}
/* Encrypt+send one record under epoch e. */
static bool t13_write_record(t13_epoch_t *e, u8 inner_type,
                             const u8 *data, u32 len) {
    if (len + 1 + 16 > T13_REC_MAX) return false;
    for (u32 i = 0; i < len; i++) t13_plain[i] = data[i];
    t13_plain[len] = inner_type;
    u8 nonce[12];
    t13_nonce(e, nonce);
    u8 hdr[5];
    hdr[0] = 23; hdr[1] = 0x03; hdr[2] = 0x03;
    u32 total = len + 1 + 16;
    t13_be16(hdr + 3, total);
    u8 tag[16];
    gcm_encrypt(&e->g, nonce, hdr, 5, t13_plain, len + 1, t13_rec, tag);
    for (int i = 0; i < 16; i++) t13_rec[len + 1 + i] = tag[i];
    if (!tls_send_bytes(hdr, 5)) return false;
    if (!tls_send_bytes(t13_rec, total)) return false;
    e->seq++;
    return true;
}

/* ---------- handshake message pump over epoch records ---------- */

/* Next handshake message type (>0), -1 error, -2 alert. Messages
 * are consumed with t13_hs_take (which also feeds the transcript). */
static int t13_hs_next(t13_epoch_t *rd) {
    for (;;) {
        if (t13_hs_len - t13_hs_pos >= 4) {
            u32 mlen = 4 + t13_rd24(t13_hs + t13_hs_pos + 1);
            if (t13_hs_len - t13_hs_pos >= mlen) return t13_hs[t13_hs_pos];
        }
        if (t13_hs_pos) {
            u32 left = t13_hs_len - t13_hs_pos;
            for (u32 i = 0; i < left; i++) t13_hs[i] = t13_hs[t13_hs_pos + i];
            t13_hs_len = left; t13_hs_pos = 0;
        }
        if (t13_hs_len >= sizeof(t13_hs)) return -1;
        u32 rlen;
        int t = t13_read_record(rd, &rlen);            /* NOLINT */
        if (t < 0) return -1;
        if (t == 21) return -2;
        if (t == 20) {                                 /* O164: plaintext dummy CCS (RFC 8446 5.1 middlebox-compat): not a handshake message, does not consume an epoch sequence number - read_record already peeled it without touching seq; skip it */
            continue;
        }
        if (t != 22) return -1;
        if (t13_hs_len + rlen > sizeof(t13_hs)) return -1;
        for (u32 i = 0; i < rlen; i++) t13_hs[t13_hs_len + i] = t13_plain[i];
        t13_hs_len += rlen;
    }
}

/* o188: incremental t13_hs_next for wss://. Same as t13_hs_next but
 * reads through t13_read_record_nb; returns TLS_NEED_MORE when the
 * next record has not fully arrived yet. */
static int t13_hs_next_nb(t13_epoch_t *rd) {
    for (;;) {
        if (t13_hs_len - t13_hs_pos >= 4) {
            u32 mlen = 4 + t13_rd24(t13_hs + t13_hs_pos + 1);
            if (t13_hs_len - t13_hs_pos >= mlen) return t13_hs[t13_hs_pos];
        }
        if (t13_hs_pos) {
            u32 left = t13_hs_len - t13_hs_pos;
            for (u32 i = 0; i < left; i++) t13_hs[i] = t13_hs[t13_hs_pos + i];
            t13_hs_len = left; t13_hs_pos = 0;
        }
        if (t13_hs_len >= sizeof(t13_hs)) return -1;
        u32 rlen;
        int t = t13_read_record_nb(rd, &rlen);
        if (t == TLS_NEED_MORE) return TLS_NEED_MORE;
        if (t < 0) return -1;
        if (t == 21) return -2;
        if (t == 20) {                                 /* dummy CCS: skip it */
            continue;
        }
        if (t != 22) return -1;
        if (t13_hs_len + rlen > sizeof(t13_hs)) return -1;
        for (u32 i = 0; i < rlen; i++) t13_hs[t13_hs_len + i] = t13_plain[i];
        t13_hs_len += rlen;
    }
}

/* ---------- connection state handed back to tls.c ---------- */
/* After a successful 1.3 handshake this file owns the data path;
 * tls.c's tls_read/tls_write/tls_close dispatch here via the
 * tls13_* entry points below. */

/* Data-path entry points used by tls.c's dispatch (declared in
 * tls.h). */
int tls13_read(u8 *out, u32 cap);
int tls13_write(const u8 *data, u32 len);
void tls13_close(void);
bool tls13_active(void);

/* Post-handshake handshake message dispatch: returns 0 = handled/
 * ignored, -1 = fatal. KeyUpdate with update_requested asks for a
 * key flip and a reciprocal KeyUpdate (RFC 8446 4.6.3). */
/* Derive-Secret(secret, "traffic upd", Hash("")): the KeyUpdate
 * roll (RFC 8446 4.6.3 + 7.2). The expand context is the hash of
 * the empty string, NOT an empty context - using HKDF-Expand-Label
 * with a zero-length context here desynchronised the application
 * epochs from the first post-handshake record on (o164 rounds 3/4:
 * NST decryption failed right after a clean 1.3 handshake). */
static void t13_expand_label_h(const t13_suite_t *su, const u8 *secret,
                               const char *label, u8 *out) {
    u8 eh[T13_MAXH];
    if (su->sha384) { sha384_ctx h; sha384_init(&h); sha384_final(&h, eh); }
    else { sha256_ctx h; sha256_init(&h); sha256_final(&h, eh); }
    t13_expand_label(su, secret, label, eh, (u32)su->hlen, out, (u32)su->hlen);
}

static int t13_post_hs(const u8 *msg, u32 mlen, t13_epoch_t *wr,
                       t13_epoch_t *rd, const t13_suite_t *su,
                       u8 *rd_secret, u8 *wr_secret) {
    if (mlen < 4) return -1;
    u8 type = msg[0];
    u32 blen = t13_rd24(msg + 1);
    if (4 + blen != mlen) return -1;
    const u8 *body = msg + 4;
    if (type == 4) {                             /* NewSessionTicket (o212) */
        /* body: lifetime(4) || age_add(4) || nonce_len(1) || nonce ||
         * ticket_len(2) || ticket || extensions_len(2) || extensions.
         * The resumption PSK is HKDF-Expand-Label(resumption secret,
         * "resumption", ticket_nonce). A malformed ticket is ignored
         * (the handshake is already open); a well-formed one is
         * stored for the next handshake to the same host. */
        if (blen < 11 || !tls_cur_sess || !tls_cur_sess->res13_ok) {
            serial_text("[TLS] 1.3 NewSessionTicket ignored\r\n");
            return 0;
        }
        {
            u32 lifetime = ((u32)body[0] << 24) | ((u32)body[1] << 16) |
                           ((u32)body[2] << 8) | body[3];
            u32 age_add = ((u32)body[4] << 24) | ((u32)body[5] << 16) |
                          ((u32)body[6] << 8) | body[7];
            u32 nonce_len = body[8];
            const u8 *nonce, *ticket, *ext;
            u32 ticket_len, ext_len, max_early = 0;
            if (9 + nonce_len + 2 > blen) {
                serial_text("[TLS] 1.3 NST ignored (malformed)\r\n");
                return 0;
            }
            nonce = body + 9;
            ticket_len = t13_rd16(body + 9 + nonce_len);
            if (9 + nonce_len + 2 + ticket_len + 2 > blen) {
                serial_text("[TLS] 1.3 NST ignored (malformed)\r\n");
                return 0;
            }
            ticket = body + 9 + nonce_len + 2;
            ext_len = t13_rd16(ticket + ticket_len);
            ext = ticket + ticket_len + 2;
            if (ext_len > blen - (u32)(ext - body)) {
                serial_text("[TLS] 1.3 NST ignored (malformed)\r\n");
                return 0;
            }
            /* scan extensions for early_data (42): u32 max_early_data_size */
            {
                u32 pos = 0;
                while (pos + 4 <= ext_len) {
                    u16 et = (u16)t13_rd16(ext + pos);
                    u32 el = t13_rd16(ext + pos + 2);
                    if (pos + 4 + el > ext_len) break;
                    if (et == 42 && el == 4)
                        max_early = ((u32)ext[pos + 4] << 24) |
                                    ((u32)ext[pos + 5] << 16) |
                                    ((u32)ext[pos + 6] << 8) | ext[pos + 7];
                    pos += 4 + el;
                }
            }
            if (lifetime == 0) {
                serial_text("[TLS] 1.3 NST ignored (zero lifetime)\r\n");
                return 0;
            }
            {
                u8 psk[T13_MAXH];
                t13_expand_label(su, tls_cur_sess->res13, "resumption",
                                 nonce, nonce_len, psk, (u32)su->hlen);
                tls_ticket13_store(tls_cur_sess->host, su->id, psk,
                                   (u32)su->hlen, ticket, ticket_len,
                                   lifetime, age_add, max_early);
            }
        }
        return 0;
    }
    if (type == 24) {                            /* KeyUpdate */
        if (blen != 1 || body[0] > 1) return -1;
        /* roll the read epoch first (the peer already uses its new
         * send keys for everything after this message) */
        t13_expand_label_h(su, rd_secret, "traffic upd", rd_secret);
        t13_epoch_keys(rd, su, rd_secret);
        serial_text("[TLS] 1.3 KeyUpdate applied (read epoch rolled)\r\n");
        if (body[0] == 1) {                      /* update_requested */
            t13_expand_label_h(su, wr_secret, "traffic upd", wr_secret);
            t13_epoch_keys(wr, su, wr_secret);
            u8 ku[5] = { 24, 0, 0, 1, 0 };       /* KeyUpdate, update_not_requested */
            if (!t13_write_record(wr, 22, ku, 5)) return -1;
            serial_text("[TLS] 1.3 KeyUpdate answered (write epoch rolled)\r\n");
        }
        return 0;
    }
    return -1;                                   /* unknown post-handshake type */
}

/* o212: true iff the extension list (type/length/value walk) carries
 * an early_data extension (42) — the server's acceptance of 0-RTT
 * in EncryptedExtensions. */
static bool t13_ext_has_early(const u8 *ext, u32 elen) {
    u32 pos = 0;
    while (pos + 4 <= elen) {
        u16 et = (u16)t13_rd16(ext + pos);
        u32 el = t13_rd16(ext + pos + 2);
        if (pos + 4 + el > elen) return false;
        if (et == 42) return true;
        pos += 4 + el;
    }
    return false;
}

int tls13_read(u8 *out, u32 cap) {
    if (!d_open) return -1;
    if (d_app_pos >= d_app_len) {
        u32 rlen;
        int t = t13_read_record(&d_rd, &rlen);
        if (t < 0) return -1;
        if (t == 21) { d_open = false; return 0; }        /* alert: close */
        if (t == 22) {                                    /* post-handshake */
            /* content is one or more concatenated messages */
            u32 off = 0;
            while (off < rlen) {
                if (rlen - off < 4) return -1;
                u32 m = 4 + t13_rd24(t13_plain + off + 1);
                if (off + m > rlen) return -1;
                static u8 msgcopy[4200];
                if (m > sizeof(msgcopy)) return -1;
                for (u32 i = 0; i < m; i++) msgcopy[i] = t13_plain[off + i];
                if (t13_post_hs(msgcopy, m, &d_wr, &d_rd, d_su,
                                d_rd_secret, d_wr_secret) < 0) return -1;
                off += m;
            }
            return tls13_read(out, cap);                  /* tail-recurse: fetch real data */
        }
        if (t != 23) return -1;
        if (rlen > sizeof(d_app)) return -1;
        for (u32 i = 0; i < rlen; i++) d_app[i] = t13_plain[i];
        d_app_len = rlen; d_app_pos = 0;
        if (rlen == 0) return 0;
    }
    u32 n = d_app_len - d_app_pos;
    if (n > cap) n = cap;
    for (u32 i = 0; i < n; i++) out[i] = d_app[d_app_pos + i];
    d_app_pos += n;
    return (int)n;
}

/* o188: non-blocking 1.3 data read for the wss:// pump. Returns >0
 * bytes, 0 = nothing available yet, -1 = error/closed. Never sleeps.
 * Post-handshake messages are handled inline with a bounded loop (at
 * most 4 rounds per beat) instead of tls13_read's tail recursion. */
int tls13_read_nb(u8 *out, u32 cap) {
    if (!d_open) return -1;
    for (int iter = 0; iter < 4; iter++) {
        if (d_app_pos < d_app_len) {
            u32 n = d_app_len - d_app_pos;
            if (n > cap) n = cap;
            for (u32 i = 0; i < n; i++) out[i] = d_app[d_app_pos + i];
            d_app_pos += n;
            return (int)n;
        }
        u32 rlen;
        int t = t13_read_record_nb(&d_rd, &rlen);
        if (t == TLS_NEED_MORE) return 0;
        if (t < 0) return -1;
        if (t == 21) { d_open = false; return 0; }        /* alert: close */
        if (t == 22) {                                    /* post-handshake */
            u32 off = 0;
            while (off < rlen) {
                if (rlen - off < 4) return -1;
                u32 m = 4 + t13_rd24(t13_plain + off + 1);
                if (off + m > rlen) return -1;
                static u8 msgcopy[4200];
                if (m > sizeof(msgcopy)) return -1;
                for (u32 i = 0; i < m; i++) msgcopy[i] = t13_plain[off + i];
                if (t13_post_hs(msgcopy, m, &d_wr, &d_rd, d_su,
                                d_rd_secret, d_wr_secret) < 0) return -1;
                off += m;
            }
            continue;
        }
        if (t != 23) return -1;
        if (rlen > sizeof(d_app)) return -1;
        for (u32 i = 0; i < rlen; i++) d_app[i] = t13_plain[i];
        d_app_len = rlen; d_app_pos = 0;
        if (rlen == 0) return 0;
    }
    return 0;
}

int tls13_write(const u8 *data, u32 len) {
    if (!d_open) return -1;
    u32 off = 0;
    while (off < len) {
        u32 n = len - off > 4096 ? 4096 : len - off;
        if (!t13_write_record(&d_wr, 23, data + off, n)) { d_open = false; return -1; }
        off += n;
    }
    return (int)len;
}

void tls13_close(void) {
    if (d_open && !d_close_sent) {
        u8 alert[2] = { 1, 0 };                           /* warning close_notify */
        t13_write_record(&d_wr, 21, alert, 2);
        d_close_sent = true;
    }
    d_open = false;
}

bool tls13_active(void) { return d_open; }

/* ---------- CertificateVerify (RFC 8446 4.4.3) ---------- */
/* The signed content is 64 x 0x20 || context string || 0x00 ||
 * transcript hash, where the transcript covers CH..Certificate. */
static bool t13_verify_cv(const t13_suite_t *su, u16 scheme,
                          const u8 *sig, u32 sig_len,
                          t13_transcript_t *tr,
                          int peer_key_alg, const rsa_pub_t *peer_pub,
                          bool peer_pub_ok,
                          const u8 *peer_ec_x, const u8 *peer_ec_y) {
    u8 thash[T13_MAXH];
    t13_tr_hash(tr, thash);
    u8 content[64 + 34 + 1 + T13_MAXH];
    u32 cn = 0;
    for (int i = 0; i < 64; i++) content[cn++] = 0x20;
    const char *ctx = "TLS 1.3, server CertificateVerify";
    for (u32 i = 0; ctx[i]; i++) content[cn++] = (u8)ctx[i];
    content[cn++] = 0;
    if (scheme == 0x0403) {                              /* ecdsa_secp256r1_sha256 */
        if (peer_key_alg != X509_KEY_EC_P256) return false;
        u8 r[32], s[32];
        if (!x509_ecdsa_sig_decode(sig, sig_len, r, s)) return false;
        u8 d[32];
        if (su->sha384) {
            sha384_ctx h; sha384_init(&h);
            sha384_update(&h, content, cn);
            sha384_update(&h, thash, 48);
            u8 d48[48]; sha384_final(&h, d48);
            for (int i = 0; i < 32; i++) d[i] = d48[i];
        } else {
            sha256_ctx h; sha256_init(&h);
            sha256_update(&h, content, cn);
            sha256_update(&h, thash, 32);
            sha256_final(&h, d);
        }
        return ec_p256_ecdsa_verify(peer_ec_x, peer_ec_y, d, r, s);
    }
    if (scheme == 0x0503) {                              /* O213: ecdsa_secp384r1_sha384
                                                          * (RFC 8446 4.2.3): P-384 key +
                                                          * full 48-byte SHA-384 digest
                                                          * of the signed content. The
                                                          * old reading (P-256 key +
                                                          * truncated digest) was wrong. */
        if (peer_key_alg != X509_KEY_EC_P384) return false;
        u8 r[48], s[48];
        if (!x509_ecdsa_sig_decode48(sig, sig_len, r, s)) return false;
        u8 d48[48];
        sha384_ctx h; sha384_init(&h);
        sha384_update(&h, content, cn);
        sha384_update(&h, thash, (u32)su->hlen);
        sha384_final(&h, d48);
        return ec_p384_ecdsa_verify(peer_ec_x, peer_ec_y, d48, r, s);
    }
    if (scheme == 0x0804 || scheme == 0x0805) {          /* RSA-PSS */
        if (peer_key_alg != X509_KEY_RSA || !peer_pub_ok) return false;
        int alg = scheme == 0x0804 ? 256 : 384;
        u8 dgst[48];
        if (alg == 256) {
            sha256_ctx h; sha256_init(&h);
            sha256_update(&h, content, cn);
            sha256_update(&h, thash, (u32)su->hlen);
            sha256_final(&h, dgst);
        } else {
            sha384_ctx h; sha384_init(&h);
            sha384_update(&h, content, cn);
            sha384_update(&h, thash, (u32)su->hlen);
            sha384_final(&h, dgst);
        }
        /* CertificateVerify PSS parameters fix salt length = hash
         * length and MGF1 = the same hash (RFC 8446 4.4.3). */
        return rsa_pss_verify(peer_pub, alg, alg == 256 ? 32 : 48,
                              dgst, sig, sig_len);
    }
    return false;
}


/* ---------- the handshake driver ---------- */

/* o188: incremental 1.3 handshake driver for wss://.
 * tls13_hs_begin parses the ServerHello (already framed by the 1.2
 * driver) and runs the key schedule up to the handshake epoch; the
 * shared secret, transcript, epochs and peer key material persist in
 * the session. tls13_hs_step drives the server flight
 * (EE/Certificate/CV/Finished) one pump beat at a time and finishes
 * the handshake (chain checks, master secret, client Finished,
 * application epoch handover). Both mirror tls13_handshake, which
 * stays as the legacy blocking path. */
const char *tls13_hs_begin(tls_sess_t *s,
                           const u8 *sh_msg, u32 sh_len,
                           const u8 *sh_body, u32 sh_body_len,
                           const struct t13_ca_anchor *ca) {
    tls_cur_sess = s;
    if (sh_body_len < 34 + 2 + 1) return "protocol";
    u32 sid_len = sh_body[34];
    if (sh_body_len < 35 + sid_len + 2 + 1) return "protocol";
    const u8 *q = sh_body + 35 + sid_len;
    u16 suite_id = (u16)t13_rd16(q);
    if (q[2] != 0) return "suite";
    q += 3;
    u32 ext_total = sh_body + sh_body_len - q;
    if (ext_total < 2) return "protocol";
    u32 ext_len = t13_rd16(q);
    if (2 + ext_len > ext_total) return "protocol";
    q += 2;
    const u8 *ext_end = q + ext_len;
    u16 sel_group = 0;
    const u8 *sel_share = 0;
    u32 sel_share_len = 0;
    bool have_sv = false;
    /* o212: pre_shared_key selection (41). The server selects the
     * single identity we offered (index 0) to resume; anything else
     * is a protocol error. */
    bool have_psk_ext = false;
    u16 sel_psk = 0xFFFF;
    while (q + 4 <= ext_end) {
        u16 et = (u16)t13_rd16(q);
        u32 el = t13_rd16(q + 2);
        if (q + 4 + el > ext_end) return "protocol";
        const u8 *ev = q + 4;
        if (et == 43) {
            if (el != 2 || t13_rd16(ev) != 0x0304) return "protocol";
            have_sv = true;
        } else if (et == 41) {
            if (el != 2) return "protocol";
            sel_psk = (u16)t13_rd16(ev);
            have_psk_ext = true;
        } else if (et == 51) {
            if (el < 2) return "protocol";
            sel_group = (u16)t13_rd16(ev);
            sel_share_len = t13_rd16(ev + 2);
            if (4 + sel_share_len != el) return "protocol";
            sel_share = ev + 4;
        }
        q += 4 + el;
    }
    if (!have_sv) return "protocol";
    if (have_psk_ext) {
        if (sel_psk != 0 || !s->psk_offered) return "protocol";
        s->psk_selected = true;
    }
    const t13_suite_t *su;
    static const t13_suite_t SUITE_1301 = { 0x1301, 32, 16, false };
    static const t13_suite_t SUITE_1302 = { 0x1302, 48, 32, true };
    if (suite_id == 0x1301) su = &SUITE_1301;
    else if (suite_id == 0x1302) su = &SUITE_1302;
    else return "suite";
    if (sel_group == 0) return "protocol";

    /* (EC)DHE shared secret (the peer share is copied into the
     * session: the ServerHello buffer belongs to the 1.2 phase). */
    u8 shared[T13_MAXH];
    if (sel_group == 0x001D) {
        if (sel_share_len != 32) return "protocol";
        if (!x25519(shared, s->ks_x_priv, sel_share)) return "protocol";
    } else if (sel_group == 0x0017) {
        if (sel_share_len != 65 || sel_share[0] != 0x04) return "protocol";
        if (!ec_p256_point_on_curve(sel_share + 1, sel_share + 33)) return "protocol";
        if (!ec_p256_ecdh(shared, s->ks_ec_priv, sel_share + 1, sel_share + 33)) return "protocol";
    } else if (sel_group == 0x0018) {                   /* O213: secp384r1 */
        if (sel_share_len != 97 || sel_share[0] != 0x04) return "protocol";
        if (!ec_p384_point_on_curve(sel_share + 1, sel_share + 49)) return "protocol";
        if (!ec_p384_ecdh(shared, s->ks_ec384_priv, sel_share + 1, sel_share + 49)) return "protocol";
    } else return "suite";
    s->hs13_sel_group = sel_group;
    for (u32 i = 0; i < sel_share_len && i < sizeof(s->hs13_share); i++) s->hs13_share[i] = sel_share[i];
    s->hs13_share_len = sel_share_len;
    s->hs13_suite_id = suite_id;
    s->hs13_su = su;

    /* key schedule to the handshake epoch */
    t13_tr_init(&s->hs13_tr, su);
    t13_tr_update(&s->hs13_tr, s->ch_snap, s->ch_snap_len);
    t13_tr_update(&s->hs13_tr, sh_msg, sh_len);
    u8 th1[T13_MAXH]; t13_tr_hash(&s->hs13_tr, th1);
    u8 early[T13_MAXH], derived[T13_MAXH];
    /* o212: with a selected PSK the early secret comes from the PSK
     * (derived at ClientHello build time, kept in the session);
     * without one it is the all-zero extract as before. */
    if (s->psk_selected) {
        for (int i = 0; i < su->hlen; i++) early[i] = s->early_secret[i];
    } else t13_early_secret(su, early);
    u8 empty_hash[T13_MAXH];
    {
        t13_transcript_t et; t13_tr_init(&et, su); t13_tr_hash(&et, empty_hash);
    }
    for (int i = 0; i < T13_MAXH; i++) s->hs13_empty_hash[i] = empty_hash[i];
    t13_derive_secret_h(su, early, "derived", empty_hash, derived);
    t13_extract(su, derived, shared,
                sel_group == 0x0018 ? 48 : 32, s->hs13_hs_secret);   /* O213: P-384 IKM is 48 bytes */
    t13_derive_secret_h(su, s->hs13_hs_secret, "c hs traffic", th1, s->hs13_c_hs);
    t13_derive_secret_h(su, s->hs13_hs_secret, "s hs traffic", th1, s->hs13_s_hs);
    t13_epoch_keys(&s->hs13_erd, su, s->hs13_s_hs);
    t13_epoch_keys(&s->hs13_ewr, su, s->hs13_c_hs);

    /* flight state */
    s->hs13_ca_buf = ca->buf; s->hs13_ca_len = ca->len; s->hs13_ca_have = ca->have;
    s->hs13_len = 0; s->hs13_pos = 0;
    s->hs13_cert_count = 0;
    s->hs13_chain_sig_ok = false; s->hs13_chain_anchored = false;
    s->hs13_got_ee = false; s->hs13_got_cert = false; s->hs13_got_cv = false; s->hs13_got_fin = false;
    return 0;
}

int tls13_hs_step(tls_sess_t *s) {
    tls_cur_sess = s;
    const t13_suite_t *su = s->hs13_su;
    if (!su) return tls_sess_fail(s, "protocol");
    while (!s->hs13_got_fin) {
        int t = t13_hs_next_nb(&s->hs13_erd);
        if (t == TLS_NEED_MORE) return 1;
        if (t == -2) return tls_sess_fail(s, "alert");
        if (t < 0) return tls_sess_fail(s, "protocol");
        const u8 *msg = t13_hs + t13_hs_pos;
        u32 mlen = 4 + t13_rd24(msg + 1);
        const u8 *body = msg + 4;
        u32 blen = mlen - 4;
        if (t == 8) {                                    /* EncryptedExtensions */
            if (s->hs13_got_ee) return tls_sess_fail(s, "protocol");
            s->hs13_got_ee = true;
            /* o210: ALPN lives in the EncryptedExtensions. */
            if (blen >= 2) {
                u32 eel = t13_rd16(body);
                if (eel > blen - 2) eel = blen - 2;
                tls_parse_alpn(body + 2, eel, s->alpn);
                /* o212: early_data in the EE means the server
                 * accepted our 0-RTT flight. */
                if (t13_ext_has_early(body + 2, eel)) s->early_accepted = true;
            }
            t13_tr_update(&s->hs13_tr, msg, mlen);
            t13_hs_pos += mlen;
        } else if (t == 11) {                            /* Certificate */
            if (!s->hs13_got_ee || s->hs13_got_cert) return tls_sess_fail(s, "protocol");
            u32 ocsp_len = 0;   /* O213: stapled OCSP response, if any */
            const char *ce = t13_process_certs(body, blen, s->hs13_certs, &s->hs13_cert_count,
                                               s->hs13_ca_have, s->hs13_ca_buf, s->hs13_ca_len,
                                               &s->hs13_chain_sig_ok, &s->hs13_chain_anchored,
                                               &s->hs13_anchor,
                                               &s->hs13_peer_key_alg, &s->hs13_peer_pub, &s->hs13_peer_pub_ok,
                                               s->hs13_peer_ec_x, s->hs13_peer_ec_y, s->hs13_peer_fp,
                                               s->ocsp_staple, sizeof(s->ocsp_staple), &ocsp_len);
            if (ce) return tls_sess_fail(s, ce);
            if (ocsp_len > 0) {
                s->ocsp_staple_len = ocsp_len;
                s->ocsp_staple_present = true;
            }
            s->hs13_got_cert = true;
            t13_tr_update(&s->hs13_tr, msg, mlen);
            t13_hs_pos += mlen;
        } else if (t == 15) {                            /* CertificateVerify */
            if (!s->hs13_got_cert || s->hs13_got_cv) return tls_sess_fail(s, "protocol");
            if (blen < 4) return tls_sess_fail(s, "protocol");
            u16 scheme = (u16)t13_rd16(body);
            u32 sl = t13_rd16(body + 2);
            if (4 + sl != blen) return tls_sess_fail(s, "protocol");
            if (!t13_verify_cv(su, scheme, body + 4, sl, &s->hs13_tr, s->hs13_peer_key_alg,
                               &s->hs13_peer_pub, s->hs13_peer_pub_ok, s->hs13_peer_ec_x, s->hs13_peer_ec_y))
                return tls_sess_fail(s, "cert-chain");
            s->hs13_got_cv = true;
            t13_tr_update(&s->hs13_tr, msg, mlen);
            t13_hs_pos += mlen;
        } else if (t == 20) {                            /* Finished */
            /* o212: a resumed handshake carries no Certificate /
             * CertificateVerify flight; the Finished follows the EE
             * directly. */
            if (!s->hs13_got_cv && !s->psk_selected) return tls_sess_fail(s, "protocol");
            u8 thash[T13_MAXH]; t13_tr_hash(&s->hs13_tr, thash);
            u8 fkey[T13_MAXH];
            t13_expand_label(su, s->hs13_s_hs, "finished", 0, 0, fkey, (u32)su->hlen);
            u8 want[T13_MAXH];
            if (su->sha384) hmac_sha384(fkey, 48, thash, 48, want);
            else hmac_sha256(fkey, 32, thash, 32, want);
            if (blen != (u32)su->hlen || !t13_mem_eq(body, want, blen))
                return tls_sess_fail(s, "finished");
            s->hs13_got_fin = true;
            t13_tr_update(&s->hs13_tr, msg, mlen);
            t13_hs_pos += mlen;
        } else {
            return tls_sess_fail(s, "protocol");         /* unexpected in the flight */
        }
    }
    /* --- chain trust checks (mirror the 1.2 path). A resumed
     * handshake carries no certificates, so there is nothing to
     * check: the PSK itself is the authentication (it could only
     * have come from the server that issued the ticket). --- */
    if (!s->psk_selected) {
        if (!s->hs13_chain_sig_ok) return tls_sess_fail(s, "cert-chain");
        {
            u64 now = rtc_epoch_now();
            for (u32 i = 0; i < s->hs13_cert_count; i++)
                if (!x509_valid_at(&s->hs13_certs[i], now)) return tls_sess_fail(s, "cert-expired");
            if (s->hs13_chain_anchored && !x509_valid_at(&s->hs13_anchor, now)) return tls_sess_fail(s, "cert-expired");
        }
        if (!x509_host_match(&s->hs13_certs[0], s->host)) return tls_sess_fail(s, "hostname");
        if (!s->hs13_chain_anchored) return tls_sess_fail(s, "untrusted");
        /* O213: stapled OCSP response (captured in process_certs);
         * present-but-invalid fails the handshake ("ocsp"). */
        if (s->ocsp_staple_present) {
            const x509_cert_t *iss = s->hs13_cert_count > 1 ? &s->hs13_certs[1]
                : (s->hs13_chain_anchored ? &s->hs13_anchor : 0);
            if (!iss || !ocsp_verify_staple(s->ocsp_staple, s->ocsp_staple_len,
                                            &s->hs13_certs[0], iss))
                return tls_sess_fail(s, "ocsp");
        }
    }
    s->unpinned = false;                       /* O166: no TOFU */
    s->hs_resumed = s->psk_selected;
    s->resumed_kind[0] = 0;
    if (s->psk_selected) {
        s->resumed_kind[0] = 'p'; s->resumed_kind[1] = 's';
        s->resumed_kind[2] = 'k'; s->resumed_kind[3] = 0;
    }

    /* --- master secret + application epoch --- */
    u8 th2[T13_MAXH]; t13_tr_hash(&s->hs13_tr, th2);
    u8 derived[T13_MAXH];
    t13_derive_secret_h(su, s->hs13_hs_secret, "derived", s->hs13_empty_hash, derived);
    u8 zeros[T13_MAXH];
    for (int i = 0; i < T13_MAXH; i++) zeros[i] = 0;
    u8 master[T13_MAXH];
    t13_extract_h(su, derived, zeros, master);
    u8 c_ap[T13_MAXH], s_ap[T13_MAXH];
    t13_derive_secret_h(su, master, "c ap traffic", th2, c_ap);
    t13_derive_secret_h(su, master, "s ap traffic", th2, s_ap);

    /* --- client Finished under the client handshake epoch --- */
    /* o212 fix8: when early data was sent and accepted,
     * EndOfEarlyData goes first under the EARLY epoch (the
     * early-data record was its seq 0, EOE is seq 1; RFC 8446
     * 4.6.1, s_client tap proof) and joins the transcript the
     * client Finished is computed over. When early data was sent
     * but NOT accepted, no EndOfEarlyData is sent and the caller
     * must replay the request as 1-RTT data. */
    u8 fin[4 + T13_MAXH];
    u32 fin_len = 4 + (u32)su->hlen;
    {
        u8 th_fin[T13_MAXH];
        for (int i = 0; i < su->hlen; i++) th_fin[i] = th2[i];
        if (s->early_sent && s->early_accepted) {
            u8 eoe[4] = { 5, 0, 0, 0 };             /* EndOfEarlyData */
            if (!t13_write_record(&s->hs13_eearly, 22, eoe, 4)) return tls_sess_fail(s, "tcp");
            t13_tr_update(&s->hs13_tr, eoe, 4);
            t13_tr_hash(&s->hs13_tr, th_fin);
        }
        u8 fkey[T13_MAXH];
        t13_expand_label(su, s->hs13_c_hs, "finished", 0, 0, fkey, (u32)su->hlen);
        u8 vd[T13_MAXH];
        if (su->sha384) hmac_sha384(fkey, 48, th_fin, 48, vd);
        else hmac_sha256(fkey, 32, th_fin, 32, vd);
        fin[0] = 20;
        fin[1] = 0; fin[2] = 0; fin[3] = (u8)su->hlen;
        for (int i = 0; i < su->hlen; i++) fin[4 + i] = vd[i];
        if (!t13_write_record(&s->hs13_ewr, 22, fin, fin_len)) return tls_sess_fail(s, "tcp");
    }
    /* o212: resumption master secret over the transcript including
     * the client Finished (and EndOfEarlyData, when sent). A later
     * NewSessionTicket expands this with its nonce into the PSK. */
    {
        t13_tr_update(&s->hs13_tr, fin, fin_len);
        u8 th3[T13_MAXH];
        t13_tr_hash(&s->hs13_tr, th3);
        t13_derive_secret_h(su, master, "res master", th3, s->res13);
        s->res13_suite = su->id;
        s->res13_ok = true;
    }

    /* --- hand the data path over --- */
    s->hs13_su = su;
    for (int i = 0; i < su->hlen; i++) {
        s->hs13_rd_secret[i] = s_ap[i];
        s->hs13_wr_secret[i] = c_ap[i];
    }
    t13_epoch_keys(&s->hs13_rd, su, s_ap);
    t13_epoch_keys(&s->hs13_wr, su, c_ap);
    s->hs13_app_len = 0; s->hs13_app_pos = 0;
    s->hs13_close_sent = false;
    s->hs13_open = true;
    /* o212: a resumed handshake saw no certificate, so there is no
     * fresh fingerprint to report. */
    if (s->psk_selected) {
        for (int i = 0; i < 32; i++) s->peer_fp[i] = 0;
    } else {
        for (int i = 0; i < 32; i++) s->peer_fp[i] = s->hs13_peer_fp[i];
    }
    s->suite13 = s->hs13_suite_id;
    s->is_open = true; s->hs_phase = TLS_HS_DONE;
    serial_text("[TLS] handshake ok ver=1.3 suite=0x");
    serial_hex32(s->hs13_suite_id);
    serial_text(" pinned=");
    serial_text(s->hs13_ca_have ? "1" : "0");
    serial_text(" alpn=");
    serial_text(s->alpn);
    serial_text(" resumed=");
    serial_text(s->psk_selected ? "psk" : "0");
    serial_text("\r\n");
    return 0;
}

const char *tls13_handshake(const char *host, bool host_is_ip,
                            const u8 *ch_msg, u32 ch_len,
                            const u8 *sh_msg, u32 sh_len,
                            const u8 *sh_body, u32 sh_body_len,
                            const u8 x25519_priv[32],
                            const u8 ec_priv[32],
                            const u8 ec384_priv[48],   /* O213 */
                            const struct t13_ca_anchor *ca,
                            u16 *suite_out, bool *unpinned_out,
                            u8 peer_fp_out[32]) {
    (void)host_is_ip;
    /* --- parse the ServerHello body (tls.c already framed it) --- */
    
    if (sh_body_len < 34 + 2 + 1) return "protocol";
    (void)sh_body;  /* random not needed: 1.3 ServerHellos carry no downgrade sentinel */
    u32 sid_len = sh_body[34];
    if (sh_body_len < 35 + sid_len + 2 + 1) return "protocol";
    const u8 *q = sh_body + 35 + sid_len;
    u16 suite_id = (u16)t13_rd16(q);
    if (q[2] != 0) return "suite";                       /* compression must be null */
    q += 3;
    u32 ext_total = sh_body + sh_body_len - q;
    if (ext_total < 2) { return "protocol"; }
    u32 ext_len = t13_rd16(q);
    if (2 + ext_len > ext_total) { return "protocol"; }
    q += 2;
    const u8 *ext_end = q + ext_len;
    u16 sel_group = 0;
    const u8 *sel_share = 0;
    u32 sel_share_len = 0;
    bool have_sv = false;
    /* o212: pre_shared_key selection (41). */
    bool have_psk_ext = false;
    u16 sel_psk = 0xFFFF;
    bool psk_selected = false;
    while (q + 4 <= ext_end) {
        u16 et = (u16)t13_rd16(q);
        u32 el = t13_rd16(q + 2);
        if (q + 4 + el > ext_end) return "protocol";
        const u8 *ev = q + 4;
        if (et == 43) {                                  /* supported_versions */
            if (el != 2 || t13_rd16(ev) != 0x0304) { return "protocol"; }
            have_sv = true;
        } else if (et == 41) {                           /* pre_shared_key */
            if (el != 2) { return "protocol"; }
            sel_psk = (u16)t13_rd16(ev);
            have_psk_ext = true;
        } else if (et == 51) {                           /* key_share */
            if (el < 2) { return "protocol"; }
            sel_group = (u16)t13_rd16(ev);
            sel_share_len = t13_rd16(ev + 2);
            if (4 + sel_share_len != el) { return "protocol"; }
            sel_share = ev + 4;   /* skip group(2) || key_exchange length(2) */
        }
        q += 4 + el;
    }
    if (!have_sv) { return "protocol"; }
    if (have_psk_ext) {
        if (sel_psk != 0 || !tls_cur_sess->psk_offered) { return "protocol"; }
        psk_selected = true;
        tls_cur_sess->psk_selected = true;
    }
    const t13_suite_t *su;
    static const t13_suite_t SUITE_1301 = { 0x1301, 32, 16, false };
    static const t13_suite_t SUITE_1302 = { 0x1302, 48, 32, true };
    if (suite_id == 0x1301) su = &SUITE_1301;
    else if (suite_id == 0x1302) su = &SUITE_1302;
    else return "suite";
    if (sel_group == 0) { return "protocol"; }

    /* --- (EC)DHE shared secret --- */
    u8 shared[T13_MAXH];
    u32 shared_len = sel_group == 0x0018 ? 48 : 32;     /* O213: P-384 IKM is 48 bytes */
    if (sel_group == 0x001D) {                           /* x25519 */
        if (sel_share_len != 32) { return "protocol"; }
        if (!x25519(shared, x25519_priv, sel_share)) { return "protocol"; }  /* all-zero rejected */
    } else if (sel_group == 0x0017) {                    /* secp256r1 */
        if (sel_share_len != 65 || sel_share[0] != 0x04) { return "protocol"; }
        if (!ec_p256_point_on_curve(sel_share + 1, sel_share + 33)) { return "protocol"; }
        if (!ec_p256_ecdh(shared, ec_priv, sel_share + 1, sel_share + 33)) { return "protocol"; }
    } else if (sel_group == 0x0018) {                    /* O213: secp384r1 */
        if (sel_share_len != 97 || sel_share[0] != 0x04) { return "protocol"; }
        if (!ec_p384_point_on_curve(sel_share + 1, sel_share + 49)) { return "protocol"; }
        if (!ec_p384_ecdh(shared, ec384_priv, sel_share + 1, sel_share + 49)) { return "protocol"; }
    } else return "suite";

    /* --- key schedule to the handshake epoch --- */
    t13_transcript_t tr;
    t13_tr_init(&tr, su);
    t13_tr_update(&tr, ch_msg, ch_len);
    t13_tr_update(&tr, sh_msg, sh_len);
    u8 th1[T13_MAXH]; t13_tr_hash(&tr, th1);
    u8 early[T13_MAXH], derived[T13_MAXH], hs_secret[T13_MAXH];
    /* o212: PSK early secret (kept in the session at ClientHello
     * build time) when the server selected our PSK. */
    if (psk_selected) {
        for (int i = 0; i < su->hlen; i++) early[i] = tls_cur_sess->early_secret[i];
    } else t13_early_secret(su, early);
    u8 empty_hash[T13_MAXH];
    {
        t13_transcript_t et; t13_tr_init(&et, su); t13_tr_hash(&et, empty_hash);
    }
    t13_derive_secret_h(su, early, "derived", empty_hash, derived);
    t13_extract(su, derived, shared, shared_len, hs_secret);
    u8 c_hs[T13_MAXH], s_hs[T13_MAXH];
    t13_derive_secret_h(su, hs_secret, "c hs traffic", th1, c_hs);
    t13_derive_secret_h(su, hs_secret, "s hs traffic", th1, s_hs);
    t13_epoch_t rd, wr;
    t13_epoch_keys(&rd, su, s_hs);
    t13_epoch_keys(&wr, su, c_hs);
    {
        u8 dk[32];
        t13_expand_label(su, s_hs, "key", 0, 0, dk, (u32)su->key_len);
        
        
        
        
        
    }

    /* --- server flight: EE, Certificate, CV, Finished --- */
    
    t13_hs_len = t13_hs_pos = 0;
    int peer_key_alg = 0;
    rsa_pub_t peer_pub; bool peer_pub_ok = false;
    u8 peer_ec_x[48], peer_ec_y[48], peer_fp[32];   /* O213: 48 for P-384 */
    u32 cert_count = 0;
    bool chain_sig_ok = false, chain_anchored = false;
    x509_cert_t anchor_cert;
    bool got_ee = false, got_cert = false, got_cv = false, got_fin = false;
    (void)cert_count;   /* state above is function-local since o164 cleanup */
    while (!got_fin) {
        int t = t13_hs_next(&rd);
        if (t == -2) return "alert";
        if (t < 0) return "protocol";
        const u8 *msg = t13_hs + t13_hs_pos;
        u32 mlen = 4 + t13_rd24(msg + 1);
        const u8 *body = msg + 4;
        u32 blen = mlen - 4;
        if (t == 8) {                                    /* EncryptedExtensions */
            if (got_ee) { return "protocol"; }
            got_ee = true;
            /* o210: ALPN lives in the EncryptedExtensions. */
            if (blen >= 2) {
                u32 eel = t13_rd16(body);
                if (eel > blen - 2) eel = blen - 2;
                tls_parse_alpn(body + 2, eel, tls_cur_sess->alpn);
                /* o212: early_data in the EE = server accepted 0-RTT. */
                if (t13_ext_has_early(body + 2, eel)) tls_cur_sess->early_accepted = true;
            }
            t13_tr_update(&tr, msg, mlen);
            t13_hs_pos += mlen;
        } else if (t == 11) {                            /* Certificate */
            if (!got_ee || got_cert) { return "protocol"; }
            u32 ocsp_len = 0;   /* O213: stapled OCSP response, if any */
            const char *ce = t13_process_certs(body, blen, t13_certs, &cert_count,
                                               ca->have, ca->buf, ca->len,
                                               &chain_sig_ok, &chain_anchored,
                                               &anchor_cert,
                                               &peer_key_alg, &peer_pub, &peer_pub_ok,
                                               peer_ec_x, peer_ec_y, peer_fp,
                                               tls_cur_sess->ocsp_staple,
                                               sizeof(tls_cur_sess->ocsp_staple), &ocsp_len);
            if (ce) return ce;
            if (ocsp_len > 0) {
                tls_cur_sess->ocsp_staple_len = ocsp_len;
                tls_cur_sess->ocsp_staple_present = true;
            }
            got_cert = true;
            t13_tr_update(&tr, msg, mlen);
            t13_hs_pos += mlen;
        } else if (t == 15) {                            /* CertificateVerify */
            if (!got_cert || got_cv) { return "protocol"; }
            if (blen < 4) { return "protocol"; }
            u16 scheme = (u16)t13_rd16(body);
            u32 sl = t13_rd16(body + 2);
            if (4 + sl != blen) { return "protocol"; }
            if (!t13_verify_cv(su, scheme, body + 4, sl, &tr, peer_key_alg,
                               &peer_pub, peer_pub_ok, peer_ec_x, peer_ec_y))
                return "cert-chain";
            got_cv = true;
            t13_tr_update(&tr, msg, mlen);
            t13_hs_pos += mlen;
        } else if (t == 20) {                            /* Finished */
            /* o212: a resumed handshake carries no Certificate /
             * CertificateVerify flight; the Finished follows the EE
             * directly. */
            if (!got_cv && !psk_selected) { return "protocol"; }
            u8 thash[T13_MAXH]; t13_tr_hash(&tr, thash);
            u8 fkey[T13_MAXH];
            t13_expand_label(su, s_hs, "finished", 0, 0, fkey, (u32)su->hlen);
            u8 want[T13_MAXH];
            if (su->sha384) hmac_sha384(fkey, 48, thash, 48, want);
            else hmac_sha256(fkey, 32, thash, 32, want);
            if (blen != (u32)su->hlen || !t13_mem_eq(body, want, blen))
                return "finished";
            got_fin = true;
            t13_tr_update(&tr, msg, mlen);
            t13_hs_pos += mlen;
        } else {
            { return "protocol"; }  /* unexpected in the flight */
        }
    }
    /* --- chain trust checks (mirror the 1.2 path). A resumed
     * handshake carries no certificates; the PSK itself is the
     * authentication. --- */
    if (!psk_selected) {
        if (!chain_sig_ok) return "cert-chain";
        {
            u64 now = rtc_epoch_now();
            for (u32 i = 0; i < cert_count; i++)
                if (!x509_valid_at(&t13_certs[i], now)) return "cert-expired";
            if (chain_anchored && !x509_valid_at(&anchor_cert, now)) return "cert-expired";
        }
        if (!x509_host_match(&t13_certs[0], host)) return "hostname";
        if (!chain_anchored) return "untrusted";
        /* O213: stapled OCSP response (captured in process_certs);
         * present-but-invalid fails the handshake ("ocsp"). */
        if (tls_cur_sess->ocsp_staple_present) {
            const x509_cert_t *iss = cert_count > 1 ? &t13_certs[1]
                : (chain_anchored ? &anchor_cert : 0);
            if (!iss || !ocsp_verify_staple(tls_cur_sess->ocsp_staple,
                                            tls_cur_sess->ocsp_staple_len,
                                            &t13_certs[0], iss))
                return "ocsp";
        }
    }
    *unpinned_out = false;                       /* O166: no TOFU */
    /* o212: a resumed handshake saw no certificate, so there is no
     * fresh fingerprint to report. */
    if (psk_selected) for (int i = 0; i < 32; i++) peer_fp_out[i] = 0;
    else for (int i = 0; i < 32; i++) peer_fp_out[i] = peer_fp[i];

    /* --- master secret + application epoch --- */
    u8 th2[T13_MAXH]; t13_tr_hash(&tr, th2);
    t13_derive_secret_h(su, hs_secret, "derived", empty_hash, derived);
    u8 zeros[T13_MAXH];
    for (int i = 0; i < T13_MAXH; i++) zeros[i] = 0;
    u8 master[T13_MAXH];
    /* Master extract IKM is hlen zero bytes (RFC 8446 7.1) - unlike
     * the handshake extract, whose IKM is the 32-byte (EC)DHE. */
    t13_extract_h(su, derived, zeros, master);
    u8 c_ap[T13_MAXH], s_ap[T13_MAXH];
    t13_derive_secret_h(su, master, "c ap traffic", th2, c_ap);
    t13_derive_secret_h(su, master, "s ap traffic", th2, s_ap);

    /* --- client Finished under the client handshake epoch --- */
    /* o212: EndOfEarlyData first when early data was sent and
     * accepted (it joins the transcript the Finished is computed
     * over); the resumption master secret is derived over the
     * transcript including the client Finished. */
    u8 fin[4 + T13_MAXH];
    u32 fin_len = 4 + (u32)su->hlen;
    {
        u8 th_fin[T13_MAXH];
        for (int i = 0; i < su->hlen; i++) th_fin[i] = th2[i];
        if (tls_cur_sess->early_sent && tls_cur_sess->early_accepted) {
            u8 eoe[4] = { 5, 0, 0, 0 };             /* EndOfEarlyData */
            if (!t13_write_record(&tls_cur_sess->hs13_eearly, 22, eoe, 4)) return "tcp";
            t13_tr_update(&tr, eoe, 4);
            t13_tr_hash(&tr, th_fin);
        }
        u8 fkey[T13_MAXH];
        t13_expand_label(su, c_hs, "finished", 0, 0, fkey, (u32)su->hlen);
        u8 vd[T13_MAXH];
        if (su->sha384) hmac_sha384(fkey, 48, th_fin, 48, vd);
        else hmac_sha256(fkey, 32, th_fin, 32, vd);
        fin[0] = 20;
        fin[1] = 0; fin[2] = 0; fin[3] = (u8)su->hlen;
        for (int i = 0; i < su->hlen; i++) fin[4 + i] = vd[i];
        if (!t13_write_record(&wr, 22, fin, fin_len)) return "tcp";
    }
    {
        t13_tr_update(&tr, fin, fin_len);
        u8 th3[T13_MAXH];
        t13_tr_hash(&tr, th3);
        t13_derive_secret_h(su, master, "res master", th3, tls_cur_sess->res13);
        tls_cur_sess->res13_suite = su->id;
        tls_cur_sess->res13_ok = true;
    }

    /* --- hand the data path over --- */
    d_su = su;
    for (int i = 0; i < su->hlen; i++) {
        d_rd_secret[i] = s_ap[i];
        d_wr_secret[i] = c_ap[i];
    }
    t13_epoch_keys(&d_rd, su, s_ap);
    t13_epoch_keys(&d_wr, su, c_ap);
    d_app_len = d_app_pos = 0;
    d_close_sent = false;
    d_open = true;
    /* o212: record the outcome for the caller's handshake ok line. */
    tls_cur_sess->hs_resumed = psk_selected;
    tls_cur_sess->resumed_kind[0] = 0;
    if (psk_selected) {
        tls_cur_sess->resumed_kind[0] = 'p'; tls_cur_sess->resumed_kind[1] = 's';
        tls_cur_sess->resumed_kind[2] = 'k'; tls_cur_sess->resumed_kind[3] = 0;
    }
    *suite_out = suite_id;
    return 0;
}
