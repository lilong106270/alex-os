/* sha1.c - SHA-1 per FIPS 180-1 (RFC 3174). Same shape as sha256.c
 * (streaming init/update/final, block buffer, final feeds the length
 * directly into the last block). Added for the WebSocket handshake
 * (RFC 6455 Sec-WebSocket-Accept); no other caller yet. */
#include "sha1.h"

#define ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

static void sha1_block(sha1_ctx *c, const u8 *p) {
    u32 w[80];
    for (int i = 0; i < 16; i++)
        w[i] = ((u32)p[i * 4] << 24) | ((u32)p[i * 4 + 1] << 16) | ((u32)p[i * 4 + 2] << 8) | (u32)p[i * 4 + 3];
    for (int i = 16; i < 80; i++)
        w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    u32 a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3], e = c->h[4];
    for (int i = 0; i < 80; i++) {
        u32 f, k;
        if (i < 20)      { f = (b & cc) | (~b & d);            k = 0x5A827999; }
        else if (i < 40) { f = b ^ cc ^ d;                     k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & cc) | (b & d) | (cc & d);  k = 0x8F1BBCDC; }
        else             { f = b ^ cc ^ d;                     k = 0xCA62C1D6; }
        u32 t = ROL(a, 5) + f + e + k + w[i];
        e = d; d = cc; cc = ROL(b, 30); b = a; a = t;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d; c->h[4] += e;
}

void sha1_init(sha1_ctx *c) {
    static const u32 H0[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    for (int i = 0; i < 5; i++) c->h[i] = H0[i];
    c->len = 0; c->blen = 0;
}

void sha1_update(sha1_ctx *c, const void *data, u64 n) {
    const u8 *p = (const u8 *)data;
    c->len += n;
    while (n) {
        u32 take = 64 - c->blen;
        if (take > n) take = (u32)n;
        for (u32 i = 0; i < take; i++) c->block[c->blen + i] = p[i];
        c->blen += take; p += take; n -= take;
        if (c->blen == 64) { sha1_block(c, c->block); c->blen = 0; }
    }
}

void sha1_final(sha1_ctx *c, u8 out[20]) {
    u64 bits = c->len * 8;
    u8 pad = 0x80;
    sha1_update(c, &pad, 1);
    u8 zero = 0;
    while (c->blen != 56) sha1_update(c, &zero, 1);
    u8 lb[8];
    for (int i = 0; i < 8; i++) lb[i] = (u8)(bits >> (56 - 8 * i));
    /* feed the length directly: it completes the final block */
    for (int i = 0; i < 8; i++) c->block[c->blen++] = lb[i];
    sha1_block(c, c->block);
    for (int i = 0; i < 5; i++) {
        out[i * 4] = (u8)(c->h[i] >> 24); out[i * 4 + 1] = (u8)(c->h[i] >> 16);
        out[i * 4 + 2] = (u8)(c->h[i] >> 8); out[i * 4 + 3] = (u8)(c->h[i]);
    }
}

void sha1_hex(const u8 digest[20], char out[41]) {
    static const char *hx = "0123456789abcdef";
    for (int i = 0; i < 20; i++) { out[i * 2] = hx[digest[i] >> 4]; out[i * 2 + 1] = hx[digest[i] & 15]; }
    out[40] = 0;
}
