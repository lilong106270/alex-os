/* b64.c - base64 per RFC 4648. Added for the WebSocket handshake
 * (Sec-WebSocket-Key / Sec-WebSocket-Accept); reusable for HTTP Basic
 * auth and data: URLs later. No line breaks, strict alphabet. */
#include "b64.h"

static const char B64A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int b64_encode(const u8 *in, u32 len, char *out, u32 cap) {
    u32 need = ((len + 2) / 3) * 4 + 1;
    if (cap < need) return -1;
    u32 o = 0;
    for (u32 i = 0; i < len; i += 3) {
        u32 rem = len - i;
        u32 v = (u32)in[i] << 16;
        if (rem > 1) v |= (u32)in[i + 1] << 8;
        if (rem > 2) v |= in[i + 2];
        out[o++] = B64A[(v >> 18) & 63];
        out[o++] = B64A[(v >> 12) & 63];
        out[o++] = rem > 1 ? B64A[(v >> 6) & 63] : '=';
        out[o++] = rem > 2 ? B64A[v & 63] : '=';
    }
    out[o] = 0;
    return (int)o;
}

static int b64_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int b64_decode(const char *in, u8 *out, u32 cap) {
    u32 ilen = 0;
    while (in[ilen]) ilen++;
    if (ilen % 4) return -1;
    u32 pad = 0;
    if (ilen >= 1 && in[ilen - 1] == '=') pad++;
    if (ilen >= 2 && in[ilen - 2] == '=') pad++;
    u32 need = (ilen / 4) * 3 - pad;
    if (cap < need) return -1;
    u32 o = 0;
    for (u32 i = 0; i < ilen; i += 4) {
        int v0 = b64_val(in[i]), v1 = b64_val(in[i + 1]);
        int v2 = in[i + 2] == '=' ? 0 : b64_val(in[i + 2]);
        int v3 = in[i + 3] == '=' ? 0 : b64_val(in[i + 3]);
        if (v0 < 0 || v1 < 0 || v2 < 0 || v3 < 0) return -1;
        if (in[i + 2] == '=' && in[i + 3] != '=') return -1;
        u32 v = ((u32)v0 << 18) | ((u32)v1 << 12) | ((u32)v2 << 6) | (u32)v3;
        out[o++] = (u8)(v >> 16);
        if (in[i + 2] != '=') out[o++] = (u8)(v >> 8);
        if (in[i + 3] != '=') out[o++] = (u8)v;
    }
    return (int)o;
}
