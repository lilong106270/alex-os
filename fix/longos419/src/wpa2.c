/* wpa2.c - see wpa2.h. */
#include "wpa2.h"
#include "sha1.h"
#include "aes.h"

static void cpy(u8 *d, const u8 *s, u32 n) { for (u32 i = 0; i < n; i++) d[i] = s[i]; }
static void zero(u8 *d, u32 n) { for (u32 i = 0; i < n; i++) d[i] = 0; }
static int slen_(const char *s) { int n = 0; while (s[n]) n++; return n; }

/* HMAC-SHA1 (RFC 2104), streaming over up to two segments. */
typedef struct { sha1_ctx inner, outer; } hmac1_ctx;
static void hmac1_init(hmac1_ctx *h, const u8 *key, u32 klen) {
    u8 k[64], pad[64];
    zero(k, 64);
    if (klen > 64) {
        sha1_ctx c; sha1_init(&c); sha1_update(&c, key, klen);
        sha1_final(&c, k);
    } else cpy(k, key, klen);
    for (int i = 0; i < 64; i++) pad[i] = (u8)(k[i] ^ 0x36);
    sha1_init(&h->inner); sha1_update(&h->inner, pad, 64);
    for (int i = 0; i < 64; i++) pad[i] = (u8)(k[i] ^ 0x5C);
    sha1_init(&h->outer); sha1_update(&h->outer, pad, 64);
}
static void hmac1_update(hmac1_ctx *h, const u8 *d, u32 n) { sha1_update(&h->inner, d, n); }
static void hmac1_final(hmac1_ctx *h, u8 out[20]) {
    u8 t[20];
    sha1_final(&h->inner, t);
    sha1_update(&h->outer, t, 20);
    sha1_final(&h->outer, out);
}
static void hmac1(const u8 *key, u32 klen, const u8 *d1, u32 n1,
                  const u8 *d2, u32 n2, u8 out[20]) {
    hmac1_ctx h; hmac1_init(&h, key, klen);
    if (n1) hmac1_update(&h, d1, n1);
    if (n2) hmac1_update(&h, d2, n2);
    hmac1_final(&h, out);
}

void wpa2_pmk(const char *passphrase, const char *ssid, u8 pmk[32]) {
    u32 plen = (u32)slen_(passphrase), sl = (u32)slen_(ssid);
    for (u32 block = 1; block <= 2; block++) {
        u8 u[20], t[20];
        u8 ctr[4] = { 0, 0, 0, (u8)block };
        hmac1_ctx h; hmac1_init(&h, (const u8 *)passphrase, plen);
        hmac1_update(&h, (const u8 *)ssid, sl);
        hmac1_update(&h, ctr, 4);
        hmac1_final(&h, u);
        cpy(t, u, 20);
        for (int i = 1; i < 4096; i++) {
            hmac1((const u8 *)passphrase, plen, u, 20, 0, 0, u);
            for (int k = 0; k < 20; k++) t[k] ^= u[k];
        }
        u32 off = (block - 1) * 20;
        u32 n = off + 20 <= 32 ? 20 : 32 - off;
        cpy(pmk + off, t, n);
    }
}

/* 802.11 PRF: HMAC-SHA1(K, label || 0x00 || data || counter). */
static void prf(const u8 *key, u32 klen, const char *label,
                const u8 *data, u32 dlen, u8 *out, u32 olen) {
    u32 ll = (u32)slen_(label), done = 0;
    u8 ctr = 0;
    while (done < olen) {
        u8 u[20], z = 0;
        hmac1_ctx h; hmac1_init(&h, key, klen);
        hmac1_update(&h, (const u8 *)label, ll);
        hmac1_update(&h, &z, 1);
        hmac1_update(&h, data, dlen);
        hmac1_update(&h, &ctr, 1);
        hmac1_final(&h, u);
        u32 n = olen - done < 20 ? olen - done : 20;
        cpy(out + done, u, n);
        done += n; ctr++;
    }
}

static int memcmp_(const u8 *a, const u8 *b, u32 n) {
    for (u32 i = 0; i < n; i++) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

void wpa2_ptk(const u8 pmk[32], const u8 aa[6], const u8 spa[6],
              const u8 anonce[32], const u8 snonce[32], u8 ptk[64]) {
    u8 data[76];
    const u8 *lo_mac = memcmp_(aa, spa, 6) < 0 ? aa : spa;
    const u8 *hi_mac = lo_mac == aa ? spa : aa;
    const u8 *lo_n = memcmp_(anonce, snonce, 32) < 0 ? anonce : snonce;
    const u8 *hi_n = lo_n == anonce ? snonce : anonce;
    cpy(data, lo_mac, 6); cpy(data + 6, hi_mac, 6);
    cpy(data + 12, lo_n, 32); cpy(data + 44, hi_n, 32);
    prf(pmk, 32, "Pairwise key expansion", data, 76, ptk, 64);
}

void wpa2_mic(const u8 kck[16], const u8 *frame, u32 len, u32 mic_off,
              u8 mic[16]) {
    u8 out[20], zeros[16];
    zero(zeros, 16);
    hmac1_ctx h; hmac1_init(&h, kck, 16);
    hmac1_update(&h, frame, mic_off);
    hmac1_update(&h, zeros, 16);
    if (len > mic_off + 16) hmac1_update(&h, frame + mic_off + 16, len - mic_off - 16);
    hmac1_final(&h, out);
    cpy(mic, out, 16);
}

long wpa2_unwrap(const u8 kek[16], const u8 *wrapped, u32 wlen, u8 *out) {
    if (wlen < 16 || (wlen & 7)) return -1;
    u32 n = wlen / 8 - 1;                    /* plaintext semiblocks */
    aes128_ctx aes; aes128_init(&aes, kek);
    u8 a[8];
    cpy(a, wrapped, 8);
    cpy(out, wrapped + 8, n * 8);
    for (int j = 5; j >= 0; j--) {
        for (u32 i = n; i >= 1; i--) {
            u8 b[16], t[8];
            u64 ctr = (u64)n * (u64)j + i;
            cpy(t, a, 8);
            for (int k = 7; k >= 0; k--) { t[k] ^= (u8)ctr; ctr >>= 8; }
            cpy(b, t, 8); cpy(b + 8, out + (i - 1) * 8, 8);
            aes128_decrypt_block(&aes, b, b);
            cpy(a, b, 8); cpy(out + (i - 1) * 8, b + 8, 8);
        }
    }
    static const u8 magic[8] = { 0xA6,0xA6,0xA6,0xA6,0xA6,0xA6,0xA6,0xA6 };
    if (memcmp_(a, magic, 8) != 0) { zero(out, n * 8); return -1; }
    return (long)(n * 8);
}

/* AES-CCM, L=2 (CCMP profile: 13-byte nonce, 8-byte tag). */
static void ccm_cbc_mac(const aes128_ctx *aes, const u8 nonce[13],
                        const u8 *aad, u32 aad_len,
                        const u8 *plain, u32 len, u8 tag[8]) {
    u8 b[16], x[16];
    zero(b, 16);
    b[0] = (u8)((aad_len ? 0x40 : 0) | (3 << 3) | 1);  /* Adata, M'=3 (8B tag), L'=1 */
    cpy(b + 1, nonce, 13);
    b[14] = (u8)(len >> 8); b[15] = (u8)len;
    aes128_encrypt_block(aes, b, x);
    if (aad_len) {
        u8 hdr[2] = { (u8)(aad_len >> 8), (u8)aad_len };
        u32 off = 0;
        /* AAD length prefix then AAD, zero-padded to block boundary. */
        u8 blk[16]; zero(blk, 16);
        blk[0] = hdr[0]; blk[1] = hdr[1];
        u32 take = aad_len < 14 ? aad_len : 14;
        cpy(blk + 2, aad, take); off = take;
        for (int k = 0; k < 16; k++) x[k] ^= blk[k];
        aes128_encrypt_block(aes, x, x);
        while (off < aad_len) {
            zero(blk, 16);
            take = aad_len - off < 16 ? aad_len - off : 16;
            cpy(blk, aad + off, take); off += take;
            for (int k = 0; k < 16; k++) x[k] ^= blk[k];
            aes128_encrypt_block(aes, x, x);
        }
    }
    u32 off = 0;
    while (off < len) {
        u8 blk[16]; zero(blk, 16);
        u32 take = len - off < 16 ? len - off : 16;
        cpy(blk, plain + off, take); off += take;
        for (int k = 0; k < 16; k++) x[k] ^= blk[k];
        aes128_encrypt_block(aes, x, x);
    }
    /* Mask with S0 = AES(K, flags||nonce||counter=0). */
    zero(b, 16); b[0] = 1; cpy(b + 1, nonce, 13);
    u8 s0[16]; aes128_encrypt_block(aes, b, s0);
    for (int k = 0; k < 8; k++) tag[k] = (u8)(x[k] ^ s0[k]);
}

static void ccm_ctr(const aes128_ctx *aes, const u8 nonce[13],
                    const u8 *in, u32 len, u8 *out) {
    u32 off = 0, ctr = 1;
    while (off < len) {
        u8 b[16], s[16];
        zero(b, 16); b[0] = 1; cpy(b + 1, nonce, 13);
        b[14] = (u8)(ctr >> 8); b[15] = (u8)ctr; ctr++;
        aes128_encrypt_block(aes, b, s);
        u32 take = len - off < 16 ? len - off : 16;
        for (u32 k = 0; k < take; k++) out[off + k] = (u8)(in[off + k] ^ s[k]);
        off += take;
    }
}

void wpa2_ccm_encrypt(const u8 key[16], const u8 nonce[13],
                      const u8 *aad, u32 aad_len,
                      const u8 *plain, u32 len, u8 *out, u8 mic[8]) {
    aes128_ctx aes; aes128_init(&aes, key);
    ccm_cbc_mac(&aes, nonce, aad, aad_len, plain, len, mic);
    ccm_ctr(&aes, nonce, plain, len, out);
}

bool wpa2_ccm_decrypt(const u8 key[16], const u8 nonce[13],
                      const u8 *aad, u32 aad_len,
                      const u8 *cipher, u32 len, const u8 mic[8], u8 *out) {
    aes128_ctx aes; aes128_init(&aes, key);
    ccm_ctr(&aes, nonce, cipher, len, out);
    u8 tag[8];
    ccm_cbc_mac(&aes, nonce, aad, aad_len, out, len, tag);
    u8 diff = 0;
    for (int k = 0; k < 8; k++) diff |= (u8)(tag[k] ^ mic[k]);
    if (diff) { zero(out, len); return false; }
    return true;
}
