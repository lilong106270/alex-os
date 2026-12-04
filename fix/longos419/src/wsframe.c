/* wsframe.c - WebSocket frame codec (RFC 6455 §5.2). */
#include "wsframe.h"

int ws_parse_hdr(const u8 *p, u32 n, ws_hdr_t *out) {
    if (n < 2) return 0;
    u8 b0 = p[0], b1 = p[1];
    if (b0 & 0x60) return -1;                       /* RSV2/RSV3 must be 0; RSV1 is allowed (o217: permessage-deflate) */
    u8 op = b0 & 0x0F;
    if (op != 0x0 && op != 0x1 && op != 0x2 && op != 0x8 && op != 0x9 && op != 0xA)
        return -1;                                  /* unknown opcode */
    bool fin = (b0 & 0x80) != 0;
    bool is_ctl = op >= 0x8;
    if (is_ctl && !fin) return -1;                 /* control frames must not fragment */
    bool masked = (b1 & 0x80) != 0;
    u64 len = b1 & 0x7F;
    u32 hdr = 2;
    if (len == 126) {
        if (n < 4) return 0;
        len = ((u64)p[2] << 8) | p[3];
        if (len < 126) return -1;               /* minimal length encoding */
        hdr = 4;
    } else if (len == 127) {
        if (n < 10) return 0;
        len = 0;
        for (int i = 0; i < 8; i++) len = (len << 8) | p[2 + i];
        if (len & 0x8000000000000000ULL) return -1; /* top bit must be 0 */
        if (len < 65536) return -1;            /* minimal length encoding */
        hdr = 10;
    }
    if (is_ctl && len > 125) return -1;            /* control payload <= 125 */
    if (masked) {
        if (n < hdr + 4) return 0;
        for (int i = 0; i < 4; i++) out->mask[i] = p[hdr + i];
        hdr += 4;
    } else {
        for (int i = 0; i < 4; i++) out->mask[i] = 0;
    }
    out->fin = fin;
    out->rsv1 = (b0 & 0x10) != 0;
    out->op = op;
    out->masked = masked;
    out->len = len;
    out->hdr_len = hdr;
    return (int)hdr;
}

u32 ws_build_hdr(u8 *out, u32 cap, bool fin, u8 op, u64 len, const u8 *mask_key) {
    u32 hdr;
    if (len < 126) hdr = 2;
    else if (len < 65536) hdr = 4;
    else hdr = 10;
    if (mask_key) hdr += 4;
    if (cap < hdr) return 0;
    out[0] = (u8)((fin ? 0x80 : 0) | (op & 0x0F));
    if (len < 126) {
        out[1] = (u8)(len | (mask_key ? 0x80 : 0));
    } else if (len < 65536) {
        out[1] = (u8)(126 | (mask_key ? 0x80 : 0));
        out[2] = (u8)(len >> 8); out[3] = (u8)len;
    } else {
        out[1] = (u8)(127 | (mask_key ? 0x80 : 0));
        for (int i = 0; i < 8; i++) out[2 + i] = (u8)(len >> (56 - 8 * i));
    }
    if (mask_key) {
        u32 m = hdr - 4;
        for (int i = 0; i < 4; i++) out[m + i] = mask_key[i];
    }
    return hdr;
}

void ws_apply_mask(u8 *data, u32 len, const u8 *mask_key) {
    for (u32 i = 0; i < len; i++) data[i] ^= mask_key[i & 3];
}
