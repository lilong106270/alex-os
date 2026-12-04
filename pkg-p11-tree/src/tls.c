/* O33: TLS 1.2 client — see tls.h for scope and boundaries. */
#include "tls.h"
#include "tls_sess.h"
#include "net.h"
#include "serial.h"
#include "sha256.h"
#include "hmac.h"
#include "aes.h"
#include "gcm.h"
#include "rsa.h"
#include "x509.h"
#include "ec.h"
#include "x25519.h"
#include "tls13.h"
#include "sha512.h"
#include "rng.h"
#include "vfs.h"
#include "rtc.h"

#define REC_PLAIN_MAX 16384
#define REC_CT_MAX    18432

/* o188: all per-connection state moved into struct tls_sess
 * (tls_sess.h). The names below are #define aliases onto the
 * current session (tls_cur_sess), so the handshake/record logic
 * runs unchanged on the legacy singleton or on any wss:// pool
 * session. The legacy entry points set tls_cur_sess to
 * &tls_legacy; the wss:// entry points set it to &tls_pool[idx].
 * sniff_copy/sniff_len are deleted: they were written by
 * read_record but never read anywhere (dead since O164). */
tls_sess_t *tls_cur_sess;
static tls_sess_t tls_pool[TLS_SESS_MAX];
static tls_sess_t tls_legacy;
static bool tls_pool_used[TLS_SESS_MAX];
static u32 tls_sess_magic;
#define TLS_SESS_MAGIC 0x54534C53u  /* "TSLS" */
#define rec_buf        (tls_cur_sess->rec_buf)
#define rec_hdr        (tls_cur_sess->rec_hdr)
#define rec_hdr_got    (tls_cur_sess->rec_hdr_got)
#define rec_got        (tls_cur_sess->rec_got)
#define hs_buf         (tls_cur_sess->hs_buf)
#define hs_len         (tls_cur_sess->hs_len)
#define hs_pos         (tls_cur_sess->hs_pos)
#define app_buf        (tls_cur_sess->app_buf)
#define app_len        (tls_cur_sess->app_len)
#define app_pos        (tls_cur_sess->app_pos)
#define sniff_pending  (tls_cur_sess->sniff_pending)
#define is_open        (tls_cur_sess->is_open)
#define keys_w         (tls_cur_sess->keys_w)
#define keys_r         (tls_cur_sess->keys_r)
#define seq_w          (tls_cur_sess->seq_w)
#define seq_r          (tls_cur_sess->seq_r)
#define client_random  (tls_cur_sess->client_random)
#define server_random  (tls_cur_sess->server_random)
#define master         (tls_cur_sess->master)
#define mac_w          (tls_cur_sess->mac_w)
#define mac_r          (tls_cur_sess->mac_r)
#define aes_w          (tls_cur_sess->aes_w)
#define aes_r          (tls_cur_sess->aes_r)
#define hs_hash        (tls_cur_sess->hs_hash)
#define unpinned       (tls_cur_sess->unpinned)
#define peer_fp        (tls_cur_sess->peer_fp)
#define peer_pub       (tls_cur_sess->peer_pub)
#define peer_pub_ok    (tls_cur_sess->peer_pub_ok)
#define peer_key_alg   (tls_cur_sess->peer_key_alg)
#define peer_ec_x      (tls_cur_sess->peer_ec_x)
#define peer_ec_y      (tls_cur_sess->peer_ec_y)
#define chosen_suite   (tls_cur_sess->chosen_suite)
#define suite_is_gcm   (tls_cur_sess->suite_is_gcm)
#define gcm_w          (tls_cur_sess->gcm_w)
#define gcm_r          (tls_cur_sess->gcm_r)
#define salt_w         (tls_cur_sess->salt_w)
#define salt_r         (tls_cur_sess->salt_r)
#define ske_x          (tls_cur_sess->ske_x)
#define ske_y          (tls_cur_sess->ske_y)
#define ecdhe_priv     (tls_cur_sess->ecdhe_priv)
#define ecdhe_pub_x    (tls_cur_sess->ecdhe_pub_x)
#define ecdhe_pub_y    (tls_cur_sess->ecdhe_pub_y)
#define ske_ok         (tls_cur_sess->ske_ok)
#define ske_group      (tls_cur_sess->ske_group)
#define ske_x25        (tls_cur_sess->ske_x25)
#define x25_priv       (tls_cur_sess->x25_priv)
#define x25_pub        (tls_cur_sess->x25_pub)
#define ch_snap        (tls_cur_sess->ch_snap)
#define ch_snap_len    (tls_cur_sess->ch_snap_len)
#define ks_x_priv      (tls_cur_sess->ks_x_priv)
#define ks_ec_priv     (tls_cur_sess->ks_ec_priv)
#define conn13         (tls_cur_sess->conn13)
#define suite13        (tls_cur_sess->suite13)
#define certs          (tls_cur_sess->certs)
#define cert_count     (tls_cur_sess->cert_count)
#define chain_sig_ok   (tls_cur_sess->chain_sig_ok)
#define anchor_cert    (tls_cur_sess->anchor_cert)
#define chain_anchored (tls_cur_sess->chain_anchored)

/* ---------- small helpers ---------- */
static void be16(u8 *p, u32 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static void be24(u8 *p, u32 v) { p[0] = (u8)(v >> 16); p[1] = (u8)(v >> 8); p[2] = (u8)v; }
static u32 rd16(const u8 *p) { return ((u32)p[0] << 8) | p[1]; }
static u32 rd24(const u8 *p) { return ((u32)p[0] << 16) | ((u32)p[1] << 8) | p[2]; }
static u32 rd32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }
static bool mem_eq(const u8 *a, const u8 *b, u32 n) {
    u8 d = 0; for (u32 i = 0; i < n; i++) d |= (u8)(a[i] ^ b[i]); return d == 0;
}

/* ---------- TCP byte stream ---------- */
static bool fill(u8 *dst, u32 n) {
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
/* o188: slot-aware transport for the record layers. A legacy
 * session (slot 0) sends through the ACK-awaited net_tcp_send; a
 * wss:// session sends fire-and-forget through the pump's nb slot
 * send (Part B, net_rx_lock held, never sleeps). */
bool tls_send_bytes(const u8 *data, u32 len) {
    if (!tls_cur_sess) return false;
    if (tls_cur_sess->slot > 0) return net_tcp_slot_send_nb(tls_cur_sess->slot, data, len);
    return net_tcp_send(data, len);
}
static bool send_all(const u8 *data, u32 n) { return tls_send_bytes(data, n); }

/* o188: non-blocking drain from the current session's slot (wss://
 * only). Caller holds net_rx_lock (pump Part B). Returns bytes
 * copied now (0 = nothing arrived yet), -1 if the slot is dead. */
int tls_recv_avail(u8 *dst, u32 cap) {
    if (!tls_cur_sess || tls_cur_sess->slot <= 0) return -1;
    return net_tcp_slot_read_nb(tls_cur_sess->slot, dst, cap);
}

/* ---------- records ---------- */
/* Read one record; decrypts when read keys are on. Returns the record
 * type (>0) with plaintext in rec_buf and *out_len set, or -1. */
/* Decrypt one staged record: type + ciphertext in rec_buf[0..len).
 * Returns the record type with plaintext in rec_buf and *out_len
 * set, or -1. Shared by the blocking reader (legacy) and the
 * incremental reader (wss://, o188). */
static int read_record_decrypt(u8 type, u32 len, u32 *out_len) {
    if (!keys_r) { *out_len = len; return type; }
    if (suite_is_gcm) {
        /* AEAD record: explicit nonce (8) || ciphertext || tag (16).
         * Plaintext lands at rec_buf[0..], the tag is verified by
         * gcm_decrypt before any plaintext is produced. */
        if (len < 8 + 16) return -1;
        u32 ct_len = len - 8 - 16;
        u8 iv[12];
        for (int i = 0; i < 4; i++) iv[i] = salt_r[i];
        for (int i = 0; i < 8; i++) iv[4 + i] = rec_buf[i];
        u8 aad[13];
        for (int i = 0; i < 8; i++) aad[i] = (u8)(seq_r >> (56 - i * 8));
        aad[8] = type; aad[9] = 0x03; aad[10] = 0x03;
        aad[11] = (u8)(ct_len >> 8); aad[12] = (u8)ct_len;
        if (!gcm_decrypt(&gcm_r, iv, aad, 13, rec_buf + 8, ct_len,
                         rec_buf + 8 + ct_len, rec_buf)) return -1;
        seq_r++;
        *out_len = ct_len;
        return type;
    }
    /* encrypted: explicit IV (16) || ciphertext || MAC is inside */
    if (len < 16 + 32 || (len - 16) % 16 != 0) return -1;
    u8 iv[16];
    for (int i = 0; i < 16; i++) iv[i] = rec_buf[i];
    u32 ct_len = len - 16;
    aes128_cbc_decrypt(&aes_r, iv, rec_buf + 16, rec_buf, ct_len);
    u32 pad = rec_buf[ct_len - 1];
    if (pad + 1 > ct_len - 32) return -1;
    u32 content = ct_len - 32 - (pad + 1);
    bool pad_ok = true;
    for (u32 i = 0; i <= pad; i++) if (rec_buf[ct_len - 1 - i] != pad) pad_ok = false;
    /* MAC over seq || type || version || len || content */
    u8 mac_in[13];
    for (int i = 0; i < 8; i++) mac_in[i] = (u8)(seq_r >> (56 - i * 8));
    mac_in[8] = type; mac_in[9] = 0x03; mac_in[10] = 0x03;
    mac_in[11] = (u8)(content >> 8); mac_in[12] = (u8)content;
    hmac256_ctx h;
    hmac_sha256_init(&h, mac_r, 32);
    hmac_sha256_update(&h, mac_in, 13);
    hmac_sha256_update(&h, rec_buf, content);
    u8 mac[32];
    hmac_sha256_final(&h, mac);
    bool mac_ok = mem_eq(mac, rec_buf + content, 32);
    seq_r++;
    if (!pad_ok || !mac_ok) return -1;
    *out_len = content;
    return type;
}

/* Read one record; decrypts when read keys are on. Returns the record
 * type (>0) with plaintext in rec_buf and *out_len set, or -1. */
static int read_record(u32 *out_len) {
    u8 hdr[5];
    if (!fill(hdr, 5)) return -1;
    u32 len = rd16(hdr + 3);
    if (len > REC_CT_MAX) return -1;
    if (!fill(rec_buf, len)) return -1;
    return read_record_decrypt(hdr[0], len, out_len);
}

/* o188: incremental record read for wss://. Stages the header +
 * payload across beats (rec_hdr/rec_got); returns TLS_NEED_MORE
 * when the next bytes have not arrived yet. */
static int read_record_nb(u32 *out_len) {
    while (rec_hdr_got < 5) {
        int n = tls_recv_avail(rec_hdr + rec_hdr_got, 5 - rec_hdr_got);
        if (n < 0) return -1;
        if (n == 0) return TLS_NEED_MORE;
        rec_hdr_got += (u32)n;
    }
    u32 len = rd16(rec_hdr + 3);
    if (len > REC_CT_MAX) return -1;
    while (rec_got < len) {
        int n = tls_recv_avail(rec_buf + rec_got, len - rec_got);
        if (n < 0) return -1;
        if (n == 0) return TLS_NEED_MORE;
        rec_got += (u32)n;
    }
    u8 type = rec_hdr[0];
    rec_hdr_got = 0; rec_got = 0;
    return read_record_decrypt(type, len, out_len);
}
static bool write_record(u8 type, const u8 *data, u32 len) {
    u8 hdr[5];
    hdr[0] = type; hdr[1] = 0x03; hdr[2] = 0x03;
    if (!keys_w) {
        be16(hdr + 3, len);
        if (!send_all(hdr, 5)) return false;
        if (len && !send_all(data, len)) return false;
        seq_w++;
        return true;
    }
    if (suite_is_gcm) {
        /* AEAD record: explicit nonce = sequence number (unique per
         * record, RFC 5288), salt from the key block as fixed part. */
        static u8 abody[REC_CT_MAX];
        if (8 + len + 16 > sizeof(abody)) return false;
        u8 iv[12];
        for (int i = 0; i < 4; i++) iv[i] = salt_w[i];
        for (int i = 0; i < 8; i++) {
            iv[4 + i] = (u8)(seq_w >> (56 - i * 8));
            abody[i] = iv[4 + i];
        }
        u8 aad[13];
        for (int i = 0; i < 8; i++) aad[i] = (u8)(seq_w >> (56 - i * 8));
        aad[8] = type; aad[9] = 0x03; aad[10] = 0x03;
        aad[11] = (u8)(len >> 8); aad[12] = (u8)len;
        u8 tag[16];
        gcm_encrypt(&gcm_w, iv, aad, 13, data, len, abody + 8, tag);
        for (int i = 0; i < 16; i++) abody[8 + len + i] = tag[i];
        be16(hdr + 3, 8 + len + 16);
        if (!send_all(hdr, 5)) return false;
        if (!send_all(abody, 8 + len + 16)) return false;
        seq_w++;
        return true;
    }
    /* MAC, pad, explicit IV, encrypt */
    static u8 body[REC_CT_MAX];
    u8 mac_in[13];
    for (int i = 0; i < 8; i++) mac_in[i] = (u8)(seq_w >> (56 - i * 8));
    mac_in[8] = type; mac_in[9] = 0x03; mac_in[10] = 0x03;
    mac_in[11] = (u8)(len >> 8); mac_in[12] = (u8)len;
    hmac256_ctx h;
    hmac_sha256_init(&h, mac_w, 32);
    hmac_sha256_update(&h, mac_in, 13);
    hmac_sha256_update(&h, data, len);
    u8 mac[32];
    hmac_sha256_final(&h, mac);
    u32 total = len + 32;
    u32 pad = (16 - ((total + 1) % 16)) % 16;
    u32 plain_len = total + pad + 1;
    if (16 + plain_len > sizeof(body)) return false;
    u8 iv[16];
    rng_bytes(iv, 16);
    for (u32 i = 0; i < 16; i++) body[i] = iv[i];
    u8 *pt = body + 16;
    for (u32 i = 0; i < len; i++) pt[i] = data[i];
    for (u32 i = 0; i < 32; i++) pt[len + i] = mac[i];
    for (u32 i = 0; i <= pad; i++) pt[total + i] = (u8)pad;
    u8 ivc[16];
    for (int i = 0; i < 16; i++) ivc[i] = iv[i];
    aes128_cbc_encrypt(&aes_w, ivc, pt, pt, plain_len);
    be16(hdr + 3, 16 + plain_len);
    if (!send_all(hdr, 5)) return false;
    if (!send_all(body, 16 + plain_len)) return false;
    seq_w++;
    return true;
}

/* ---------- handshake message pump ---------- */
/* Ensure hs_buf holds at least one complete handshake message.
 * Returns message type (>0), or -1 on error / non-handshake record. */
static int hs_next(void) {
    for (;;) {
        if (hs_len - hs_pos >= 4) {
            u32 mlen = 4 + rd24(hs_buf + hs_pos + 1);
            if (hs_len - hs_pos >= mlen) return hs_buf[hs_pos];
        }
        /* compact + read another record */
        if (hs_pos) {
            u32 left = hs_len - hs_pos;
            for (u32 i = 0; i < left; i++) hs_buf[i] = hs_buf[hs_pos + i];
            hs_len = left; hs_pos = 0;
        }
        if (hs_len >= sizeof(hs_buf)) return -1;
        u32 rlen;
        int t = read_record(&rlen);
        if (t < 0) return -1;
        if (t == 21) return -2;                    /* alert */
        if (t != 22) return -1;
        if (hs_len + rlen > sizeof(hs_buf)) return -1;
        for (u32 i = 0; i < rlen; i++) hs_buf[hs_len + i] = rec_buf[i];
        hs_len += rlen;
    }
}
/* o188: incremental hs_next for wss://. Same as hs_next but reads
 * through read_record_nb; returns TLS_NEED_MORE when the next record
 * has not fully arrived yet (the caller returns "need more" for this
 * beat). The hs_buf compaction is identical, so a partially staged
 * record survives across beats. */
static int hs_next_nb(void) {
    for (;;) {
        if (hs_len - hs_pos >= 4) {
            u32 mlen = 4 + rd24(hs_buf + hs_pos + 1);
            if (hs_len - hs_pos >= mlen) return hs_buf[hs_pos];
        }
        if (hs_pos) {
            u32 left = hs_len - hs_pos;
            for (u32 i = 0; i < left; i++) hs_buf[i] = hs_buf[hs_pos + i];
            hs_len = left; hs_pos = 0;
        }
        if (hs_len >= sizeof(hs_buf)) return -1;
        u32 rlen;
        int t = read_record_nb(&rlen);
        if (t == TLS_NEED_MORE) return TLS_NEED_MORE;
        if (t < 0) return -1;
        if (t == 21) return -2;                    /* alert */
        if (t != 22) return -1;
        if (hs_len + rlen > sizeof(hs_buf)) return -1;
        for (u32 i = 0; i < rlen; i++) hs_buf[hs_len + i] = rec_buf[i];
        hs_len += rlen;
    }
}

/* Consume the current message (length n incl. 4-byte header), hashing
 * it first if hash_it. */
static void hs_consume(u32 n, bool hash_it) {
    if (hash_it) sha256_update(&hs_hash, hs_buf + hs_pos, n);
    hs_pos += n;
}

static bool hs_send(u8 type, const u8 *body, u32 blen) {
    static u8 msg[4200];
    if (blen + 4 > sizeof(msg)) return false;
    msg[0] = type;
    be24(msg + 1, blen);
    for (u32 i = 0; i < blen; i++) msg[4 + i] = body[i];
    if (type == 1) {                                   /* O164: snapshot the ClientHello */
        if (4 + blen <= sizeof(ch_snap)) {
            for (u32 i = 0; i < 4 + blen; i++) ch_snap[i] = msg[i];
            ch_snap_len = 4 + blen;
        } else ch_snap_len = 0;
        sniff_pending = true;                          /* the next record read is the ServerHello */
    }
    sha256_update(&hs_hash, msg, 4 + blen);
    return write_record(22, msg, 4 + blen);
}

/* ---------- certificate chain processing ---------- */
/* O166: the root store replaces the O33 single pinned /CA.DER.
 * /CA.BND is a framed bundle (3-byte BE length || DER, repeated)
 * of trusted root CA certificates; a chain is trusted when it can
 * be built up to one of them (the server need not send the root).
 * There is no TOFU fallback any more: no store, no anchor — no
 * trust. Oversized or corrupt stores fail closed. */
#define STORE_CAP (512u * 1024u)
static u8 store_buf[STORE_CAP];
static u32 store_len;
static bool store_ok;

/* Process a Certificate message body; verifies the chain signatures
 * and the root-store anchor immediately (the DER bytes live in
 * hs_buf and are recycled). Returns an error label or 0. */
static const char *process_certs(const u8 *p, u32 n) {
    if (n < 3) return "cert-parse";
    u32 total = rd24(p);
    if (total + 3 != n) return "cert-parse";
    p += 3; n -= 3;
    cert_count = 0;
    while (n > 0) {
        if (n < 3) return "cert-parse";
        u32 cl = rd24(p);
        if (cl + 3 > n || cl < 64 || cl > 4096) return "cert-parse";
        if (cert_count >= 4) return "cert-parse";
        if (!x509_parse(&certs[cert_count], p + 3, cl)) return "cert-parse";
        cert_count++;
        p += 3 + cl; n -= 3 + cl;
    }
    if (cert_count == 0) return "cert-parse";
    chain_sig_ok = true;
    for (u32 i = 0; i + 1 < cert_count; i++) {
        if (!x509_issued_by(&certs[i], &certs[i + 1]) ||
            !x509_verify_sig_cert(&certs[i], &certs[i + 1])) chain_sig_ok = false;
    }
    /* O166: every certificate above the leaf must be a CA, and the
     * top of the sent chain must anchor into the root store (its
     * issuer is a stored CA that verifies its signature). The root
     * itself need not be sent. */
    for (u32 i = 1; i < cert_count; i++)
        if (!certs[i].is_ca) chain_sig_ok = false;
    chain_anchored = false;
    if (store_ok)
        chain_anchored = x509_store_anchor(&certs[cert_count - 1],
                                           store_buf, store_len, &anchor_cert);
    peer_key_alg = certs[0].key_alg;
    if (peer_key_alg == X509_KEY_RSA) {
        peer_pub = certs[0].pub;
        peer_pub_ok = true;
    } else if (peer_key_alg == X509_KEY_EC_P256) {
        for (int i = 0; i < 32; i++) { peer_ec_x[i] = certs[0].ec_x[i]; peer_ec_y[i] = certs[0].ec_y[i]; }
    }
    x509_fingerprint(&certs[0], peer_fp);
    return 0;
}

/* O163: parse + verify a ServerKeyExchange body for the ECDHE
 * suites (RFC 4492 5.4, RFC 8422 for x25519). named_curve
 * secp256r1 with an uncompressed point, or x25519 (O164-fix: the
 * o164 ClientHello offers x25519 in supported_groups for 1.2 too,
 * and a 1.2 server may pick it). The signature covers
 * client_random || server_random || the params bytes verbatim and
 * is checked against the leaf key: PKCS#1 v1.5 for RSA (0xC02F),
 * ECDSA/P-256 for 0xC02B. On success our ephemeral keypair is
 * generated and ske_ok set. Labels: "suite" (curve not offered),
 * "protocol" (malformed), "ske-sig" (signature/key mismatch). */
static const char *process_ske(const u8 *p, u32 n) {
    if (n < 4) return "protocol";
    if (p[0] != 3) return "suite";                     /* named_curve only */
    u16 grp = (u16)rd16(p + 1);
    if (grp != 0x0017 && grp != 0x001D) return "suite";   /* secp256r1 / x25519 */
    u32 plen = p[3];
    u32 params_len = 4 + plen;
    if (grp == 0x0017) {
        if (plen != 65 || params_len > n) return "protocol";
        if (p[4] != 0x04) return "protocol";           /* uncompressed only */
        for (int i = 0; i < 32; i++) { ske_x[i] = p[5 + i]; ske_y[i] = p[37 + i]; }
        if (!ec_p256_point_on_curve(ske_x, ske_y)) return "protocol";
    } else {
        if (plen != 32 || params_len > n) return "protocol";
        for (int i = 0; i < 32; i++) ske_x25[i] = p[4 + i];
    }
    ske_group = grp;
    const u8 *q = p + params_len;
    u32 left = n - params_len;
    if (left < 4) return "protocol";
    u16 pair = (u16)rd16(q);
    u32 sig_len = rd16(q + 2);
    if (sig_len == 0 || 4 + sig_len > left) return "protocol";
    const u8 *sig = q + 4;
    if (chosen_suite == 0xC02F) {
        if (peer_key_alg != X509_KEY_RSA || !peer_pub_ok) return "ske-sig";
        u8 dgst[48]; int alg; bool pss = false;
        if (pair == 0x0401) {                          /* rsa_pkcs1_sha256 */
            alg = 256;
            sha256_ctx h; sha256_init(&h);
            sha256_update(&h, client_random, 32); sha256_update(&h, server_random, 32);
            sha256_update(&h, p, params_len); sha256_final(&h, dgst);
        } else if (pair == 0x0501) {                   /* rsa_pkcs1_sha384 */
            alg = 384;
            sha384_ctx h; sha384_init(&h);
            sha384_update(&h, client_random, 32); sha384_update(&h, server_random, 32);
            sha384_update(&h, p, params_len); sha384_final(&h, dgst);
        } else if (pair == 0x0804) {                   /* rsa_pss_rsae_sha256 (RFC 8446
                                                          4.2.3: salt len = digest len).
                                                          Offered for 1.3; a 1.2 server
                                                          may pick it for the SKE. */
            alg = 256; pss = true;
            sha256_ctx h; sha256_init(&h);
            sha256_update(&h, client_random, 32); sha256_update(&h, server_random, 32);
            sha256_update(&h, p, params_len); sha256_final(&h, dgst);
        } else if (pair == 0x0805) {                   /* rsa_pss_rsae_sha384 */
            alg = 384; pss = true;
            sha384_ctx h; sha384_init(&h);
            sha384_update(&h, client_random, 32); sha384_update(&h, server_random, 32);
            sha384_update(&h, p, params_len); sha384_final(&h, dgst);
        } else return "ske-sig";
        bool sig_ok = pss ? rsa_pss_verify(&peer_pub, alg, alg == 256 ? 32 : 48,
                                           dgst, sig, sig_len)
                          : rsa_pkcs1_verify(&peer_pub, alg, dgst, sig, sig_len);
        if (!sig_ok) return "ske-sig";
    } else {                                           /* 0xC02B: ECDSA */
        if (peer_key_alg != X509_KEY_EC_P256) return "ske-sig";
        u8 r[32], sv[32];
        if (!x509_ecdsa_sig_decode(sig, sig_len, r, sv)) return "ske-sig";
        u8 dgst[32];
        if (pair == 0x0403) {                          /* ecdsa_secp256r1_sha256 */
            sha256_ctx h; sha256_init(&h);
            sha256_update(&h, client_random, 32); sha256_update(&h, server_random, 32);
            sha256_update(&h, p, params_len); sha256_final(&h, dgst);
        } else if (pair == 0x0503) {                   /* ecdsa_secp256r1_sha384 */
            u8 d48[48];
            sha384_ctx h; sha384_init(&h);
            sha384_update(&h, client_random, 32); sha384_update(&h, server_random, 32);
            sha384_update(&h, p, params_len); sha384_final(&h, d48);
            for (int i = 0; i < 32; i++) dgst[i] = d48[i];   /* FIPS 186-4: leftmost 32B */
        } else return "ske-sig";
        if (!ec_p256_ecdsa_verify(peer_ec_x, peer_ec_y, dgst, r, sv)) return "ske-sig";
    }
    /* our ephemeral keypair for the negotiated group */
    if (ske_group == 0x0017) {
        /* redraw until a usable scalar turns up */
        for (;;) {
            rng_bytes(ecdhe_priv, 32);
            if (ec_p256_base_mul(ecdhe_pub_x, ecdhe_pub_y, ecdhe_priv)) break;
        }
    } else {
        rng_bytes(x25_priv, 32);
        if (!x25519_base(x25_pub, x25_priv)) return "protocol";   /* unreachable for a clamped scalar */
    }
    ske_ok = true;
    return 0;
}

/* O164: true iff the buffered handshake bytes hold a ServerHello
 * whose extensions include supported_versions selecting TLS 1.3
 * (0x0304) — the diversion test for the tls13.c driver. */
static bool sniff_sh_is_13(const u8 *m, u32 n) {
    if (n < 4 + 34 + 1 + 2 + 1 + 2) return false;
    if (m[0] != 2) return false;                       /* ServerHello */
    const u8 *b = m + 4;
    u32 blen = n - 4;
    if (b[0] != 0x03 || b[1] != 0x03) return false;
    u32 sid = b[34];
    if (blen < 35 + sid + 2 + 1 + 2) return false;
    const u8 *q = b + 35 + sid + 2 + 1;                /* skip suite + compression */
    u32 ext_len = rd16(q);
    q += 2;
    if (q + ext_len > b + blen) return false;
    const u8 *end = q + ext_len;
    while (q + 4 <= end) {
        u16 et = (u16)rd16(q);
        u32 el = rd16(q + 2);
        if (q + 4 + el > end) return false;
        if (et == 43 && el == 2 && q[4] == 0x03 && q[5] == 0x04) return true;
        q += 4 + el;
    }
    return false;
}

/* ---------- connection ---------- */
static void fail_cleanup(void) {
    net_tcp_close();
    is_open = false; keys_w = keys_r = false;
    conn13 = false; sniff_pending = false;
}

static void derive_keys(const u8 *premaster, u32 plen) {
    u8 seed[64];
    for (int i = 0; i < 32; i++) { seed[i] = client_random[i]; seed[32 + i] = server_random[i]; }
    tls_prf(premaster, plen, "master secret", seed, 64, master, 48);
    for (int i = 0; i < 32; i++) { seed[i] = server_random[i]; seed[32 + i] = client_random[i]; }
    u8 kb[128];
    tls_prf(master, 48, "key expansion", seed, 64, kb, 128);
    if (suite_is_gcm) {
        /* GCM key block (RFC 5246 6.3 with MAC lengths 0):
         * client key (16) | server key (16) | client salt (4) |
         * server salt (4). No MAC keys, no CBC contexts. */
        u8 enc_w[16], enc_r[16];
        for (int i = 0; i < 16; i++) { enc_w[i] = kb[i]; enc_r[i] = kb[16 + i]; }
        for (int i = 0; i < 4; i++) { salt_w[i] = kb[32 + i]; salt_r[i] = kb[36 + i]; }
        gcm_init(&gcm_w, enc_w, 16);
        gcm_init(&gcm_r, enc_r, 16);
        return;
    }
    for (int i = 0; i < 32; i++) { mac_w[i] = kb[i]; mac_r[i] = kb[32 + i]; }
    aes128_init(&aes_w, kb + 64);
    aes128_init(&aes_r, kb + 80);
    /* kb[96..128) are the fixed IV slots; TLS 1.2 CBC uses explicit
     * per-record IVs, so they are generated but unused. */
}

static void load_store(void) {
    store_ok = false; store_len = 0;
    int fd = vfs_open("/CA.BND", VFS_O_RDONLY, 0);
    if (fd < 0) return;
    u32 total = 0;
    for (;;) {
        if (total == sizeof(store_buf)) {
            u8 probe;                       /* one byte more = oversized */
            long n = vfs_read(fd, &probe, 1);
            vfs_close(fd);
            if (n > 0) return;              /* fail closed, never truncate trust */
            break;
        }
        long n = vfs_read(fd, store_buf + total, sizeof(store_buf) - total);
        if (n < 0) { vfs_close(fd); return; }
        if (n == 0) break;
        total += (u32)n;
    }
    vfs_close(fd);
    if (total == 0) return;
    store_len = total; store_ok = true;
    serial_text("[TLS] castore bytes="); serial_hex32(store_len); serial_text("\r\n");
}

/* o188: session lifecycle. .bss is not guaranteed zeroed on
 * this boot chain, so the pool bookkeeping is guarded by a magic
 * cookie (the o165 SFRAME pattern) and every session is explicitly
 * reset before use; arrays are written before they are read in
 * every flow, so the reset only covers scalars, counters, flags
 * and pointers. slot/host are left to the caller. */
static void tls_sess_ensure_init(void) {
    if (tls_sess_magic == TLS_SESS_MAGIC) return;
    for (int i = 0; i < TLS_SESS_MAX; i++) {
        tls_pool_used[i] = false;
        tls_pool[i].slot = -1;
        tls_pool[i].hs_phase = TLS_HS_FAILED;
        tls_pool[i].hs_err = 0;
    }
    tls_legacy.slot = 0;
    tls_legacy.hs_phase = TLS_HS_FAILED;
    tls_legacy.hs_err = 0;
    tls_cur_sess = 0;
    tls_sess_magic = TLS_SESS_MAGIC;
}

static void tls_sess_reset(tls_sess_t *s) {
    /* Bare names below ARE the session fields (the #define aliases
     * onto tls_cur_sess); this function sets tls_cur_sess = s first
     * so they address this session. s-> is only used for fields
     * with no alias (hs_phase, hs_err, hs12_xxx, hs13_xxx). */
    tls_cur_sess = s;
    s->hs_phase = TLS_HS_12_SEND_CH;
    s->hs_err = 0;
    rec_hdr_got = 0; rec_got = 0;
    hs_len = 0; hs_pos = 0;
    app_len = 0; app_pos = 0;
    sniff_pending = false;
    is_open = false; keys_w = false; keys_r = false;
    seq_w = 0; seq_r = 0;
    sha256_init(&hs_hash);
    unpinned = false;
    peer_pub_ok = false;
    peer_key_alg = 0;
    chosen_suite = 0; suite_is_gcm = false;
    ske_ok = false; ske_group = 0;
    ch_snap_len = 0;
    conn13 = false; suite13 = 0;
    cert_count = 0; chain_sig_ok = false; chain_anchored = false;
    s->hs12_got_sh = false; s->hs12_got_cert = false; s->hs12_got_ccs = false;
    s->hs13_hdr_got = 0; s->hs13_rec_got = 0;
    s->hs13_len = 0; s->hs13_pos = 0;
    s->hs13_open = false;
    s->hs13_wr.on = false; s->hs13_wr.seq = 0;
    s->hs13_rd.on = false; s->hs13_rd.seq = 0;
    s->hs13_su = 0;
    s->hs13_app_len = 0; s->hs13_app_pos = 0;
    s->hs13_close_sent = false;
    s->hs13_erd.on = false; s->hs13_erd.seq = 0;
    s->hs13_ewr.on = false; s->hs13_ewr.seq = 0;
    s->hs13_ca_buf = 0; s->hs13_ca_len = 0; s->hs13_ca_have = false;
    s->hs13_sel_group = 0; s->hs13_share_len = 0; s->hs13_suite_id = 0;
    s->hs13_peer_key_alg = 0; s->hs13_peer_pub_ok = false;
    s->hs13_cert_count = 0; s->hs13_chain_sig_ok = false; s->hs13_chain_anchored = false;
    s->hs13_got_ee = false; s->hs13_got_cert = false; s->hs13_got_cv = false; s->hs13_got_fin = false;
}

int tls_sess_alloc(void) {
    tls_sess_ensure_init();
    for (int i = 0; i < TLS_SESS_MAX; i++)
        if (!tls_pool_used[i]) { tls_pool_used[i] = true; return i; }
    return -1;
}

void tls_sess_free(int idx) {
    if (idx < 0 || idx >= TLS_SESS_MAX) return;
    tls_sess_ensure_init();
    tls_pool_used[idx] = false;
}

void tls_sess_begin(int idx, const char *host, int slot) {
    tls_sess_t *s = &tls_pool[idx];
    tls_cur_sess = s;
    tls_sess_reset(s);
    s->slot = slot;
    u32 i = 0;
    while (host[i] && i + 1 < sizeof(s->host)) { s->host[i] = host[i]; i++; }
    s->host[i] = 0;
}

const char *tls_sess_err(int idx) {
    if (idx < 0 || idx >= TLS_SESS_MAX) return "?";
    return tls_pool[idx].hs_err ? tls_pool[idx].hs_err : "?";
}

bool tls_sess_open(int idx) {
    if (idx < 0 || idx >= TLS_SESS_MAX) return false;
    tls_cur_sess = &tls_pool[idx];
    return is_open;
}

/* Load /CA.BND once (idempotent: returns immediately when the store
 * is already loaded). Called from the WS pump's lock-free Part A so
 * the handshake in Part B never does VFS I/O under net_rx_lock. */
void tls_store_ensure(void) {
    if (store_ok) return;
    load_store();
}

/* Build + send the ClientHello (same bytes for the legacy blocking
 * path and the wss:// incremental driver). Returns false on a
 * send failure; the caller maps that to its own failure path. */
static bool tls12_send_ch(tls_sess_t *s, const char *host, bool host_is_ip) {
    tls_cur_sess = s;
    sha256_init(&hs_hash);
        static u8 ch[512];
        u32 n = 0;
        ch[n++] = 0x03; ch[n++] = 0x03;
        rng_bytes(client_random, 32);
        for (int i = 0; i < 32; i++) ch[n++] = client_random[i];
        ch[n++] = 0;                                   /* session id: empty */
        be16(ch + n, 10); n += 2;
        ch[n++] = 0x13; ch[n++] = 0x01;                /* O164: TLS_AES_128_GCM_SHA256 */
        ch[n++] = 0x13; ch[n++] = 0x02;                /* O164: TLS_AES_256_GCM_SHA384 */
        ch[n++] = 0xC0; ch[n++] = 0x2F;                /* ECDHE-RSA-AES128-GCM-SHA256 */
        ch[n++] = 0xC0; ch[n++] = 0x2B;                /* ECDHE-ECDSA-AES128-GCM-SHA256 */
        ch[n++] = 0x00; ch[n++] = 0x3C;                /* RSA-AES128-CBC-SHA256 fallback */
        ch[n++] = 1; ch[n++] = 0;                      /* compression: null */
        u32 ext_at = n;
        n += 2;                                        /* extensions length placeholder */
        u32 ext_len = 0;
        if (!host_is_ip) {                             /* server_name */
            u32 hl = 0; while (host[hl]) hl++;
            be16(ch + n, 0); be16(ch + n + 2, (u32)(hl + 3)); n += 4; ext_len += 4;
            be16(ch + n, (u32)(hl + 1)); n += 2; ext_len += 2;
            ch[n++] = 0; ext_len += 1;                 /* name_type host_name */
            for (u32 i = 0; i < hl; i++) ch[n++] = (u8)host[i];
            ext_len += hl;
        }
        /* signature_algorithms: sha256+rsa, sha512+rsa, sha1+rsa,
         * ecdsa_secp256r1_sha256, ecdsa_secp256r1_sha384.
         * ext_len must track n exactly (O33 debug): every byte
         * written below is counted once, in the line that writes it. */
        be16(ch + n, 13); be16(ch + n + 2, 18); n += 4; ext_len += 4;
        be16(ch + n, 16); n += 2; ext_len += 2;
        ch[n++] = 0x04; ch[n++] = 0x01; ch[n++] = 0x06; ch[n++] = 0x01; ch[n++] = 0x02; ch[n++] = 0x01;
        ch[n++] = 0x04; ch[n++] = 0x03; ch[n++] = 0x05; ch[n++] = 0x03;
        ch[n++] = 0x08; ch[n++] = 0x04; ch[n++] = 0x08; ch[n++] = 0x05; ch[n++] = 0x08; ch[n++] = 0x06;
        ext_len += 16;
        /* supported_groups (10): x25519 first (O164), then secp256r1 */
        be16(ch + n, 10); be16(ch + n + 2, 6); n += 4; ext_len += 4;
        be16(ch + n, 4); n += 2; ext_len += 2;
        be16(ch + n, 0x001D); n += 2; ext_len += 2;
        be16(ch + n, 0x0017); n += 2; ext_len += 2;
        /* ec_point_formats (11): uncompressed only */
        be16(ch + n, 11); be16(ch + n + 2, 2); n += 4; ext_len += 4;
        ch[n++] = 1; ext_len += 1;
        ch[n++] = 0; ext_len += 1;
        /* renegotiation_info */
        be16(ch + n, 0xFF01); be16(ch + n + 2, 1); n += 4; ext_len += 4;
        ch[n++] = 0; ext_len += 1;
        /* O164: supported_versions (43): TLS 1.3 + TLS 1.2 */
        be16(ch + n, 43); be16(ch + n + 2, 5); n += 4; ext_len += 4;
        ch[n++] = 4; ext_len += 1;                     /* list length: 2 versions x 2 bytes */
        ch[n++] = 0x03; ch[n++] = 0x04; ext_len += 2;
        ch[n++] = 0x03; ch[n++] = 0x03; ext_len += 2;
        /* O164: key_share (51): one KeyShareEntry per group for
         * x25519 (32-byte value) and secp256r1 (65-byte point), both
         * generated now and kept for the tls13.c driver; the 1.2
         * path ignores them (its SKE flow generates its own). */
        for (;;) {
            rng_bytes(ks_ec_priv, 32);
            if (ec_p256_base_mul(ecdhe_pub_x, ecdhe_pub_y, ks_ec_priv)) break;
        }
        u8 ks_x_pub[32];
        rng_bytes(ks_x_priv, 32);
        x25519_base(ks_x_pub, ks_x_priv);
        be16(ch + n, 51); be16(ch + n + 2, 107); n += 4; ext_len += 4;
        be16(ch + n, 105); n += 2; ext_len += 2;       /* client_shares length */
        be16(ch + n, 0x001D); be16(ch + n + 2, 32); n += 4; ext_len += 4;
        for (int i = 0; i < 32; i++) ch[n++] = ks_x_pub[i];
        ext_len += 32;
        be16(ch + n, 0x0017); be16(ch + n + 2, 65); n += 4; ext_len += 4;
        ch[n++] = 0x04; ext_len += 1;
        for (int i = 0; i < 32; i++) ch[n++] = ecdhe_pub_x[i];
        for (int i = 0; i < 32; i++) ch[n++] = ecdhe_pub_y[i];
        ext_len += 64;
        be16(ch + ext_at, ext_len);
    if (!hs_send(1, ch, n)) return false;
    return true;
}

/* Verify the chain (signatures, expiry, hostname, anchor) and
 * send ClientKeyExchange + ChangeCipherSpec + Finished. Shared by
 * the legacy blocking path and the wss:// incremental driver.
 * Returns an error label or 0. */
static const char *tls12_send_cke(tls_sess_t *s) {
    tls_cur_sess = s;
    /* ---- verify the chain ---- */
    if (!chain_sig_ok) { return "cert-chain"; }
    {
        u64 now = rtc_epoch_now();
        for (u32 i = 0; i < cert_count; i++)
            if (!x509_valid_at(&certs[i], now)) { return "cert-expired"; }
        if (chain_anchored && !x509_valid_at(&anchor_cert, now)) { return "cert-expired"; }
    }
    if (!x509_host_match(&certs[0], s->host)) { return "hostname"; }
    if (!chain_anchored) { return "untrusted"; }
    unpinned = false;                           /* O166: TOFU is gone */
    /* ---- ClientKeyExchange + CCS + Finished ---- */
    u8 premaster[48];
    u32 premaster_len;
    if (suite_is_gcm) {
        if (!ske_ok) { return "protocol"; }
        if (ske_group == 0x001D) {
            /* ECDHE over x25519 (RFC 8422): the premaster is the
             * raw 32-byte X25519 output (an all-zero result, i.e. a
             * low-order server share, is rejected); CKE carries our
             * 32-byte share behind a bare length byte (no 0x04 tag). */
            static u8 cke[33];
            if (!x25519(premaster, x25_priv, ske_x25)) { return "protocol"; }
            premaster_len = 32;
            cke[0] = 32;
            for (int i = 0; i < 32; i++) cke[1 + i] = x25_pub[i];
            if (!hs_send(16, cke, 33)) { return "tcp"; }
        } else {
            /* ECDHE over secp256r1: the premaster is the shared
             * point's x coordinate in its fixed 32-byte form
             * (RFC 4492 5.10 - no leading-zero stripping, unlike DH).
             * CKE carries our ephemeral point. */
            if (!ec_p256_ecdh(premaster, ecdhe_priv, ske_x, ske_y)) { return "protocol"; }
            premaster_len = 32;
            static u8 cke[68];
            cke[0] = 65; cke[1] = 0x04;                /* len + uncompressed tag */
            for (int i = 0; i < 32; i++) { cke[2 + i] = ecdhe_pub_x[i]; cke[34 + i] = ecdhe_pub_y[i]; }
            if (!hs_send(16, cke, 66)) { return "tcp"; }
        }
    } else {
        premaster[0] = 0x03; premaster[1] = 0x03;
        rng_bytes(premaster + 2, 46);
        premaster_len = 48;
        static u8 enc[512];
        if (peer_key_alg != X509_KEY_RSA || !peer_pub_ok ||
            !rsa_pkcs1_encrypt(&peer_pub, premaster, 48, enc, rng_bytes)) {
            return "protocol";
        }
        static u8 cke[514];
        be16(cke, peer_pub.nbytes);
        for (u32 i = 0; i < peer_pub.nbytes; i++) cke[2 + i] = enc[i];
        if (!hs_send(16, cke, 2 + peer_pub.nbytes)) { return "tcp"; }
    }
    derive_keys(premaster, premaster_len);
    {
        u8 one = 1;
        if (!write_record(20, &one, 1)) { return "tcp"; }
    }
    keys_w = true; seq_w = 0;
    /* client Finished (first encrypted record) */
    {
        sha256_ctx snap = hs_hash;
        u8 hd[32]; sha256_final(&snap, hd);
        u8 vd[12];
        tls_prf(master, 48, "client finished", hd, 32, vd, 12);
        if (!hs_send(20, vd, 12)) { return "tcp"; }
    }
    return 0;
}

/* o188: mark a session failed (label kept for the pump's serial log).
 * The TCP slot is NOT closed here: the WS engine owns the slot
 * lifecycle and tears it down when it sees the -1. */
int tls_sess_fail(tls_sess_t *s, const char *label) {
    s->hs_err = label;
    s->hs_phase = TLS_HS_FAILED;
    tls_cur_sess = s;
    is_open = false;
    return -1;
}

/* o188: incremental 1.2 handshake driver for wss://. Mirrors
 * tls_connect's server flight, but reads through hs_next_nb /
 * read_record_nb and returns to the pump whenever the next bytes
 * have not arrived yet (1 = need more). Returns 0 when the
 * handshake is open, -1 on failure (label in s->hs_err). */
static int tls12_hs_step(tls_sess_t *s) {
    tls_cur_sess = s;
    if (s->hs_phase == TLS_HS_12_SEND_CH) {
        u32 ip = 0;
        bool host_is_ip = net_parse_ip(s->host, &ip);
        if (!tls12_send_ch(s, s->host, host_is_ip)) return tls_sess_fail(s, "tcp");
        s->hs_phase = TLS_HS_12_WAIT;
        return 1;
    }
    if (s->hs_phase == TLS_HS_12_WAIT) {
        for (;;) {
            int t = hs_next_nb();
            if (t == TLS_NEED_MORE) return 1;
            if (t == -2) return tls_sess_fail(s, "alert");
            if (t < 0) return tls_sess_fail(s, "protocol");
            const u8 *msg = hs_buf + hs_pos;
            u32 mlen = 4 + rd24(msg + 1);
            const u8 *body = msg + 4;
            u32 blen = mlen - 4;
            if (t == 2) {                                  /* ServerHello */
                if (blen < 38) return tls_sess_fail(s, "protocol");
                if (body[0] != 0x03 || body[1] != 0x03) return tls_sess_fail(s, "protocol");
                for (int i = 0; i < 32; i++) server_random[i] = body[2 + i];
                if (sniff_pending) {
                    bool was_pending = sniff_pending;
                    sniff_pending = false;
                    if (was_pending && ch_snap_len && sniff_sh_is_13(hs_buf + hs_pos, mlen)) {
                        /* O164: TLS 1.3 selected. Hand the transcript
                         * seed + key shares to the 1.3 driver; the
                         * ServerHello stays in hs_buf until the 1.3
                         * driver has parsed it (it is not consumed). */
                        struct t13_ca_anchor ca;
                        ca.buf = store_buf; ca.len = store_len; ca.have = store_ok;
                        const char *e13 = tls13_hs_begin(s, hs_buf + hs_pos, mlen,
                            body, blen, &ca);
                        if (e13) return tls_sess_fail(s, e13);
                        conn13 = true;
                        s->hs_phase = TLS_HS_13_WAIT;
                        return tls13_hs_step(s);
                    }
                    /* RFC 8446 4.1.3: a TLS 1.2 ServerHello after a
                     * 1.3-capable ClientHello must not carry either
                     * downgrade sentinel in its random; if it does, the
                     * negotiation is being rolled back - abort. */
                    static const u8 DG1[8] = { 0x44, 0x4F, 0x57, 0x4E, 0x47, 0x52, 0x44, 0x01 };
                    static const u8 DG0[8] = { 0x44, 0x4F, 0x57, 0x4E, 0x47, 0x52, 0x44, 0x00 };
                    if (mem_eq(server_random + 24, DG1, 8) || mem_eq(server_random + 24, DG0, 8)) {
                        return tls_sess_fail(s, "protocol");
                    }
                }
                u32 sid = body[34];
                if (blen < 35 + sid + 3) return tls_sess_fail(s, "protocol");
                const u8 *q = body + 35 + sid;
                chosen_suite = (u16)rd16(q);
                if (chosen_suite != 0xC02F && chosen_suite != 0xC02B && chosen_suite != 0x003C) return tls_sess_fail(s, "suite");
                suite_is_gcm = chosen_suite != 0x003C;
                if (q[2] != 0) return tls_sess_fail(s, "suite");
                s->hs12_got_sh = true;
                hs_consume(mlen, true);
            } else if (t == 11) {                          /* Certificate */
                const char *ce = process_certs(body, blen);
                if (ce) return tls_sess_fail(s, ce);
                s->hs12_got_cert = true;
                hs_consume(mlen, true);
            } else if (t == 14) {                          /* ServerHelloDone */
                if (!s->hs12_got_sh || !s->hs12_got_cert || (suite_is_gcm && !ske_ok)) return tls_sess_fail(s, "protocol");
                hs_consume(mlen, true);
                const char *ce = tls12_send_cke(s);
                if (ce) return tls_sess_fail(s, ce);
                s->hs_phase = TLS_HS_12_WAIT_FIN;
                return 1;
            } else if (t == 12) {                          /* ServerKeyExchange */
                if (!suite_is_gcm) return tls_sess_fail(s, "suite");
                const char *se = process_ske(body, blen);
                if (se) return tls_sess_fail(s, se);
                hs_consume(mlen, true);
            } else if (t == 13) {                          /* cert request: unsupported */
                return tls_sess_fail(s, "suite");
            } else {
                hs_consume(mlen, true);                    /* unknown: hash + skip */
            }
        }
    }
    if (s->hs_phase == TLS_HS_12_WAIT_FIN) {
        if (!s->hs12_got_ccs) {
            u32 rlen;
            int t = read_record_nb(&rlen);
            if (t == TLS_NEED_MORE) return 1;
            if (t != 20 || rlen != 1) return tls_sess_fail(s, "protocol");
            keys_r = true; seq_r = 0; s->hs12_got_ccs = true;
        }
        int t = hs_next_nb();
        if (t == TLS_NEED_MORE) return 1;
        if (t != 20) return tls_sess_fail(s, "protocol");
        sha256_ctx snap = hs_hash;
        u8 hd[32]; sha256_final(&snap, hd);
        u8 want[12];
        tls_prf(master, 48, "server finished", hd, 32, want, 12);
        const u8 *msg = hs_buf + hs_pos;
        u32 mlen = 4 + rd24(msg + 1);
        if (mlen != 16 || !mem_eq(msg + 4, want, 12)) return tls_sess_fail(s, "finished");
        hs_consume(mlen, true);
        is_open = true; s->hs_phase = TLS_HS_DONE;
        serial_text("[TLS] handshake ok suite=0x");
        serial_hex32(chosen_suite);
        serial_text(" pinned=");
        serial_text(store_ok ? "1" : "0");
        serial_text("\r\n");
        return 0;
    }
    return tls_sess_fail(s, "protocol");
}

/* o188: drive one handshake beat for a wss:// session. Returns
 * 0 = open, 1 = need more (retry next beat), -1 = failed. */
int tls_sess_hs_step(int idx) {
    if (idx < 0 || idx >= TLS_SESS_MAX) return -1;
    tls_sess_t *s = &tls_pool[idx];
    tls_cur_sess = s;
    if (s->hs_phase == TLS_HS_DONE) return 0;
    if (s->hs_phase == TLS_HS_FAILED) return -1;
    if (s->hs_phase == TLS_HS_13_WAIT) return tls13_hs_step(s);
    return tls12_hs_step(s);
}

/* o188: non-blocking 1.2 data read for the wss:// pump. Returns
 * >0 bytes, 0 = nothing available yet, -1 = error/closed. */
static int tls12_read_nb(u8 *out, u32 cap) {
    if (!is_open) return -1;
    if (app_pos >= app_len) {
        u32 rlen;
        int t = read_record_nb(&rlen);
        if (t == TLS_NEED_MORE) return 0;
        if (t < 0) return -1;
        if (t == 21) { is_open = false; return 0; }
        if (t != 23) return -1;
        if (rlen > sizeof(app_buf)) return -1;
        for (u32 i = 0; i < rlen; i++) app_buf[i] = rec_buf[i];
        app_len = rlen; app_pos = 0;
        if (rlen == 0) return 0;
    }
    u32 n = app_len - app_pos;
    if (n > cap) n = cap;
    for (u32 i = 0; i < n; i++) out[i] = app_buf[app_pos + i];
    app_pos += n;
    return (int)n;
}

int tls_sess_read(int idx, u8 *out, u32 cap) {
    if (idx < 0 || idx >= TLS_SESS_MAX) return -1;
    tls_sess_t *s = &tls_pool[idx];
    tls_cur_sess = s;
    if (!is_open) return -1;
    int r = conn13 ? tls13_read_nb(out, cap) : tls12_read_nb(out, cap);
    if (r < 0) is_open = false;
    return r;
}

int tls_sess_write(int idx, const u8 *data, u32 len) {
    if (idx < 0 || idx >= TLS_SESS_MAX) return -1;
    tls_sess_t *s = &tls_pool[idx];
    tls_cur_sess = s;
    if (!is_open) return -1;
    if (len > 4096) len = 4096;
    if (conn13) {
        int r = tls13_write(data, len);
        if (r < 0) { is_open = false; return -1; }
        return r;
    }
    if (!write_record(23, data, len)) { is_open = false; return -1; }
    return (int)len;
}

void tls_sess_close(int idx) {
    if (idx < 0 || idx >= TLS_SESS_MAX) return;
    tls_sess_t *s = &tls_pool[idx];
    tls_cur_sess = s;
    if (conn13) {
        tls13_close();
        is_open = false;
        return;
    }
    if (is_open && keys_w) {
        u8 alert[2] = { 1, 0 };                           /* warning, close_notify */
        write_record(21, alert, 2);
    }
    is_open = false; keys_w = false; keys_r = false;
}

const char *tls_connect(const char *host, u16 port) {
    const char *err = 0;
    tls_sess_ensure_init();
    tls_cur_sess = &tls_legacy;
    tls_sess_reset(&tls_legacy);
    tls_legacy.slot = 0;
    {   /* o188: the 1.2 CKE helper verifies the chain against s->host;
         * reset() leaves host to the caller (same copy as tls_sess_begin). */
        u32 hi = 0;
        while (host[hi] && hi + 1 < sizeof(tls_legacy.host)) { tls_legacy.host[hi] = host[hi]; hi++; }
        tls_legacy.host[hi] = 0;
    }
    load_store();

    u32 ip;
    bool host_is_ip = net_parse_ip(host, &ip);
    if (!host_is_ip && !net_dns_resolve(host, &ip)) return "resolve";
    {
        char is[16]; net_format_ip(ip, is);
        serial_text("[TLS] connect "); serial_text(host); serial_text(" ("); serial_text(is);
        serial_text("):"); serial_hex32(port); serial_text("\r\n");
    }
    if (!net_tcp_connect(ip, port)) return "tcp";

    if (!tls12_send_ch(tls_cur_sess, host, host_is_ip)) { fail_cleanup(); return "tcp"; }
    /* ---- server flight ---- */
    bool got_sh = false, got_cert = false, got_done = false;
    while (!got_done) {
        int t = hs_next();
        if (t == -2) { fail_cleanup(); return "alert"; }
        if (t < 0) { fail_cleanup(); return "protocol"; }
        const u8 *msg = hs_buf + hs_pos;
        u32 mlen = 4 + rd24(msg + 1);
        const u8 *body = msg + 4;
        u32 blen = mlen - 4;
        if (t == 2) {                                  /* ServerHello */
            if (blen < 38) { fail_cleanup(); return "protocol"; }
            if (body[0] != 0x03 || body[1] != 0x03) { fail_cleanup(); return "protocol"; }
            for (int i = 0; i < 32; i++) server_random[i] = body[2 + i];
            if (sniff_pending) {
                bool was_pending = sniff_pending;
                sniff_pending = false;
                if (was_pending && ch_snap_len && sniff_sh_is_13(hs_buf + hs_pos, mlen)) {
                    /* O164: TLS 1.3 selected. The ServerHello is the
                     * only record read so far (hs_pos == 0, the pump
                     * holds exactly this message); hand the socket
                     * and the transcript seed to tls13.c. */
                    struct t13_ca_anchor ca;
                    ca.buf = store_buf; ca.len = store_len; ca.have = store_ok;
                    u16 su13 = 0; bool unp13 = false; u8 fp13[32];
                    const char *e13 = tls13_handshake(host, host_is_ip,
                        ch_snap, ch_snap_len, hs_buf + hs_pos, mlen,
                        body, blen, ks_x_priv, ks_ec_priv,
                        &ca, &su13, &unp13, fp13);
                    if (e13) { fail_cleanup(); return e13; }
                    conn13 = true; suite13 = su13;
                    unpinned = unp13;           /* O166: always false (no TOFU) */
                    for (int i = 0; i < 32; i++) peer_fp[i] = fp13[i];
                    is_open = true;
                    serial_text("[TLS] handshake ok ver=1.3 suite=0x");
                    serial_hex32(suite13);
                    serial_text(" pinned=");
                    serial_text(store_ok ? "1" : "0");
                    serial_text("\r\n");
                    return 0;
                }
                /* RFC 8446 4.1.3: a TLS 1.2 ServerHello after a
                 * 1.3-capable ClientHello must not carry either
                 * downgrade sentinel in its random; if it does, the
                 * negotiation is being rolled back - abort. */
                static const u8 DG1[8] = { 0x44, 0x4F, 0x57, 0x4E, 0x47, 0x52, 0x44, 0x01 };
                static const u8 DG0[8] = { 0x44, 0x4F, 0x57, 0x4E, 0x47, 0x52, 0x44, 0x00 };
                if (mem_eq(server_random + 24, DG1, 8) || mem_eq(server_random + 24, DG0, 8)) {
                    fail_cleanup(); return "protocol";   /* downgrade sentinel: abort */
                }
            }
            u32 sid = body[34];
            if (blen < 35 + sid + 3) { fail_cleanup(); return "protocol"; }
            const u8 *q = body + 35 + sid;
            chosen_suite = (u16)rd16(q);
            if (chosen_suite != 0xC02F && chosen_suite != 0xC02B && chosen_suite != 0x003C) { fail_cleanup(); return "suite"; }
            suite_is_gcm = chosen_suite != 0x003C;
            if (q[2] != 0) { fail_cleanup(); return "suite"; }
            got_sh = true;
            hs_consume(mlen, true);
        } else if (t == 11) {                          /* Certificate */
            const char *ce = process_certs(body, blen);
            if (ce) { fail_cleanup(); return ce; }
            got_cert = true;
            hs_consume(mlen, true);
        } else if (t == 14) {                          /* ServerHelloDone */
            if (!got_sh || !got_cert || (suite_is_gcm && !ske_ok)) { fail_cleanup(); return "protocol"; }
            got_done = true;
            hs_consume(mlen, true);
        } else if (t == 12) {                          /* ServerKeyExchange */
            if (!suite_is_gcm) { fail_cleanup(); return "suite"; }
            const char *se = process_ske(body, blen);
            if (se) { fail_cleanup(); return se; }
            hs_consume(mlen, true);
        } else if (t == 13) {                          /* cert request: unsupported */
            fail_cleanup(); return "suite";
        } else {
            hs_consume(mlen, true);                    /* unknown: hash + skip */
        }
    }
    { const char *ce = tls12_send_cke(tls_cur_sess); if (ce) { fail_cleanup(); return ce; } }
    /* ---- server CCS + Finished ---- */
    {
        u32 rlen;
        int t = read_record(&rlen);
        if (t != 20 || rlen != 1) { fail_cleanup(); return "protocol"; }
    }
    keys_r = true; seq_r = 0;
    {
        int t = hs_next();
        if (t != 20) { fail_cleanup(); return "protocol"; }
        sha256_ctx snap = hs_hash;
        u8 hd[32]; sha256_final(&snap, hd);
        u8 want[12];
        tls_prf(master, 48, "server finished", hd, 32, want, 12);
        const u8 *msg = hs_buf + hs_pos;
        u32 mlen = 4 + rd24(msg + 1);
        if (mlen != 16 || !mem_eq(msg + 4, want, 12)) { fail_cleanup(); return "finished"; }
        hs_consume(mlen, true);
    }
    is_open = true;
    serial_text("[TLS] handshake ok suite=0x");
    serial_hex32(chosen_suite);
    serial_text(" pinned=");
    serial_text(store_ok ? "1" : "0");
    serial_text("\r\n");
    return 0;
}

int tls_write(const u8 *data, u32 len) {
    tls_sess_ensure_init();
    tls_cur_sess = &tls_legacy;
    if (conn13) return tls13_write(data, len);
    if (!is_open) return -1;
    u32 off = 0;
    while (off < len) {
        u32 n = len - off > 4096 ? 4096 : len - off;
        if (!write_record(23, data + off, n)) { is_open = false; return -1; }
        off += n;
    }
    return (int)len;
}

int tls_read(u8 *out, u32 cap, u32 timeout_ticks) {
    (void)timeout_ticks;   /* record reads carry their own bounded waits in fill() */
    tls_sess_ensure_init();
    tls_cur_sess = &tls_legacy;
    if (conn13) {
        int r = tls13_read(out, cap);
        if (r <= 0) is_open = false;
        return r;
    }
    if (!is_open) return -1;
    if (app_pos >= app_len) {
        u32 rlen;
        int t = read_record(&rlen);
        if (t < 0) return -1;
        if (t == 21) { is_open = false; return 0; }        /* alert: treat as close */
        if (t != 23) return -1;
        if (rlen > sizeof(app_buf)) return -1;
        for (u32 i = 0; i < rlen; i++) app_buf[i] = rec_buf[i];
        app_len = rlen; app_pos = 0;
        if (rlen == 0) return 0;
    }
    u32 n = app_len - app_pos;
    if (n > cap) n = cap;
    for (u32 i = 0; i < n; i++) out[i] = app_buf[app_pos + i];
    app_pos += n;
    return (int)n;
}

void tls_close(void) {
    tls_sess_ensure_init();
    tls_cur_sess = &tls_legacy;
    if (conn13) {
        tls13_close();
        net_tcp_close();
        is_open = false; conn13 = false;
        return;
    }
    if (is_open && keys_w) {
        u8 alert[2] = { 1, 0 };                            /* warning, close_notify */
        write_record(21, alert, 2);
    }
    net_tcp_close();
    is_open = false; keys_w = keys_r = false;
}

bool tls_unpinned(void) { tls_sess_ensure_init(); tls_cur_sess = &tls_legacy; return unpinned; }
void tls_peer_fingerprint(u8 out[32]) { tls_sess_ensure_init(); tls_cur_sess = &tls_legacy; for (int i = 0; i < 32; i++) out[i] = peer_fp[i]; }
