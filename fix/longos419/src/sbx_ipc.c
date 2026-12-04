/* sbx_ipc.c -- sandbox IPC protocol codec (step 2: local loopback).
 *
 * Pure C: only "types.h". No libc calls anywhere (the kernel has no
 * libc; the host test links this file with plain gcc). All copies
 * are explicit loops.
 */
#include "sbx_ipc.h"

/* ---- writer ---- */
void sbx_w_init(sbx_w_t *w, u8 *buf, u32 cap) {
    w->buf = buf; w->cap = cap; w->len = 0; w->err = 0;
}
void sbx_w_u8(sbx_w_t *w, u8 v) {
    if (w->len + 1 > w->cap) { w->err = 1; return; }
    w->buf[w->len++] = v;
}
void sbx_w_u16(sbx_w_t *w, u16 v) {
    sbx_w_u8(w, (u8)(v & 0xFF));
    sbx_w_u8(w, (u8)((v >> 8) & 0xFF));
}
void sbx_w_u32(sbx_w_t *w, u32 v) {
    sbx_w_u8(w, (u8)(v & 0xFF));
    sbx_w_u8(w, (u8)((v >> 8) & 0xFF));
    sbx_w_u8(w, (u8)((v >> 16) & 0xFF));
    sbx_w_u8(w, (u8)((v >> 24) & 0xFF));
}
void sbx_w_bytes(sbx_w_t *w, const void *p, u32 n) {
    const u8 *s = (const u8 *)p;
    u32 i;
    if (w->len + n > w->cap) { w->err = 1; return; }
    for (i = 0; i < n; i++) w->buf[w->len++] = s[i];
}
void sbx_w_str(sbx_w_t *w, const char *s, u32 maxlen) {
    u32 i = 0;
    while (i < maxlen) {
        u8 c = (u8)s[i];
        sbx_w_u8(w, c);
        if (w->err) return;
        i++;
        if (!c) break;
    }
    while (i < maxlen) { sbx_w_u8(w, 0); if (w->err) return; i++; }
}

/* ---- reader ---- */
void sbx_r_init(sbx_r_t *r, const u8 *p, u32 len) {
    r->p = p; r->len = len; r->off = 0; r->err = 0;
}
u8 sbx_r_u8(sbx_r_t *r) {
    if (r->off + 1 > r->len) { r->err = 1; return 0; }
    return r->p[r->off++];
}
u16 sbx_r_u16(sbx_r_t *r) {
    u16 a = sbx_r_u8(r), b = sbx_r_u8(r);
    return (u16)(a | (b << 8));
}
u32 sbx_r_u32(sbx_r_t *r) {
    u32 a = sbx_r_u8(r), b = sbx_r_u8(r), c = sbx_r_u8(r), d = sbx_r_u8(r);
    return a | (b << 8) | (c << 16) | (d << 24);
}
const u8 *sbx_r_bytes(sbx_r_t *r, u32 n) {
    const u8 *p;
    if (r->off + n > r->len) { r->err = 1; return 0; }
    p = r->p + r->off;
    r->off += n;
    return p;
}
void sbx_r_str(sbx_r_t *r, char *dst, u32 maxlen) {
    u32 i;
    const u8 *p = sbx_r_bytes(r, maxlen);
    if (!p) { dst[0] = 0; return; }
    for (i = 0; i < maxlen; i++) {
        dst[i] = (char)p[i];
        if (!p[i]) break;
    }
    dst[maxlen - 1] = 0;
}

/* ---- whole-frame encode/decode ---- */
u32 sbx_frame_encode(u8 *out, u32 cap, u32 type, u32 seq,
                     const u8 *payload, u32 plen) {
    sbx_w_t w;
    if (plen > SBX_MAX_PAYLOAD) return 0;
    if (SBX_HDR_LEN + plen > cap) return 0;
    sbx_w_init(&w, out, cap);
    sbx_w_u32(&w, SBX_MAGIC);
    sbx_w_u32(&w, type);
    sbx_w_u32(&w, plen);
    sbx_w_u32(&w, seq);
    if (plen) sbx_w_bytes(&w, payload, plen);
    if (w.err) return 0;
    return w.len;
}

int sbx_frame_decode(const u8 *buf, u32 len, u32 *type, u32 *seq,
                     const u8 **payload, u32 *plen) {
    u32 magic, pl;
    if (len < SBX_HDR_LEN) return 0;
    magic = (u32)buf[0] | ((u32)buf[1] << 8) | ((u32)buf[2] << 16) |
            ((u32)buf[3] << 24);
    if (magic != SBX_MAGIC) return -1;
    *type = (u32)buf[4] | ((u32)buf[5] << 8) | ((u32)buf[6] << 16) |
            ((u32)buf[7] << 24);
    pl = (u32)buf[8] | ((u32)buf[9] << 8) | ((u32)buf[10] << 16) |
         ((u32)buf[11] << 24);
    *seq = (u32)buf[12] | ((u32)buf[13] << 8) | ((u32)buf[14] << 16) |
           ((u32)buf[15] << 24);
    if (pl > SBX_MAX_PAYLOAD) return -1;
    if (len < SBX_HDR_LEN + pl) return 0;
    *payload = buf + SBX_HDR_LEN;
    *plen = pl;
    return 1;
}

/* ---- streaming decoder ---- */
void sbx_dec_init(sbx_dec_t *d, u8 *payload_buf, u32 payload_cap) {
    d->payload = payload_buf;
    d->cap = payload_cap;
    d->expect_seq = 0xFFFFFFFFu;
    d->seq_gap = 0;
    sbx_dec_reset(d);
}
void sbx_dec_reset(sbx_dec_t *d) {
    d->hlen = 0; d->got = 0; d->state = 0; d->err = 0;
    d->type = 0; d->plen = 0; d->seq = 0;
}
int sbx_dec_feed(sbx_dec_t *d, const u8 *data, u32 n, u32 *consumed) {
    u32 i = 0;
    *consumed = 0;
    if (d->err) return -1;
    while (i < n) {
        if (d->state == 0) {
            /* collect header */
            while (i < n && d->hlen < SBX_HDR_LEN)
                d->hdr[d->hlen++] = data[i++];
            if (d->hlen < SBX_HDR_LEN) { *consumed = i; return 0; }
            {
                u32 magic = (u32)d->hdr[0] | ((u32)d->hdr[1] << 8) |
                            ((u32)d->hdr[2] << 16) | ((u32)d->hdr[3] << 24);
                if (magic != SBX_MAGIC) { d->err = 1; *consumed = i; return -1; }
                d->type = (u32)d->hdr[4] | ((u32)d->hdr[5] << 8) |
                          ((u32)d->hdr[6] << 16) | ((u32)d->hdr[7] << 24);
                d->plen = (u32)d->hdr[8] | ((u32)d->hdr[9] << 8) |
                          ((u32)d->hdr[10] << 16) | ((u32)d->hdr[11] << 24);
                d->seq = (u32)d->hdr[12] | ((u32)d->hdr[13] << 8) |
                         ((u32)d->hdr[14] << 16) | ((u32)d->hdr[15] << 24);
            }
            if (d->plen > SBX_MAX_PAYLOAD || d->plen > d->cap) {
                d->err = 2; *consumed = i; return -1;
            }
            d->got = 0;
            d->state = 1;
            if (d->plen == 0) {
                /* empty payload: frame is complete now */
                if (d->expect_seq != 0xFFFFFFFFu) {
                    if (d->seq != d->expect_seq) d->seq_gap = 1;
                    d->expect_seq = d->seq + 1;
                }
                *consumed = i;
                return 1;
            }
        } else {
            /* collect payload */
            u32 need = d->plen - d->got;
            u32 avail = n - i;
            u32 take = need < avail ? need : avail;
            u32 j;
            for (j = 0; j < take; j++) d->payload[d->got++] = data[i++];
            if (d->got < d->plen) { *consumed = i; return 0; }
            if (d->expect_seq != 0xFFFFFFFFu) {
                if (d->seq != d->expect_seq) d->seq_gap = 1;
                d->expect_seq = d->seq + 1;
            }
            *consumed = i;
            return 1;
        }
    }
    *consumed = i;
    return 0;
}

/* ---- draw commands ---- */
void sbx_cmd_rect(sbx_w_t *w, u16 x, u16 y, u16 cw, u16 ch, u32 color) {
    sbx_w_u8(w, SBX_CMD_RECT);
    sbx_w_u16(w, x); sbx_w_u16(w, y);
    sbx_w_u16(w, cw); sbx_w_u16(w, ch);
    sbx_w_u32(w, color);
}
void sbx_cmd_text(sbx_w_t *w, u16 x, u16 y, u32 color,
                  const char *s, u32 n) {
    sbx_w_u8(w, SBX_CMD_TEXT);
    sbx_w_u16(w, x); sbx_w_u16(w, y);
    sbx_w_u32(w, color);
    sbx_w_u16(w, (u16)n);
    if (n) sbx_w_bytes(w, s, n);
}
void sbx_cmd_textrun(sbx_w_t *w, u16 x, u16 y, u32 color,
                     u8 bold, u16 px, u32 fam, u8 ital,
                     const char *s, u32 n) {
    sbx_w_u8(w, SBX_CMD_TEXTRUN);
    sbx_w_u16(w, x); sbx_w_u16(w, y);
    sbx_w_u32(w, color);
    sbx_w_u8(w, bold);
    sbx_w_u16(w, px);
    sbx_w_u32(w, fam);
    sbx_w_u8(w, ital);
    sbx_w_u16(w, (u16)n);
    if (n) sbx_w_bytes(w, s, n);
}
int sbx_cmd_next(sbx_r_t *r, sbx_cmd_t *c) {
    u8 op;
    if (r->off >= r->len) return 0;
    if (r->err) return -1;
    op = sbx_r_u8(r);
    c->op = op;
    c->x = c->y = c->w = c->h = 0;
    c->color = 0; c->bold = 0; c->px = 0; c->fam = 0; c->ital = 0;
    c->text = 0; c->text_len = 0;
    if (op == SBX_CMD_RECT) {
        c->x = sbx_r_u16(r); c->y = sbx_r_u16(r);
        c->w = sbx_r_u16(r); c->h = sbx_r_u16(r);
        c->color = sbx_r_u32(r);
    } else if (op == SBX_CMD_TEXT) {
        u16 n;
        c->x = sbx_r_u16(r); c->y = sbx_r_u16(r);
        c->color = sbx_r_u32(r);
        n = sbx_r_u16(r);
        c->text = sbx_r_bytes(r, n);
        c->text_len = n;
    } else if (op == SBX_CMD_TEXTRUN) {
        u16 n;
        c->x = sbx_r_u16(r); c->y = sbx_r_u16(r);
        c->color = sbx_r_u32(r);
        c->bold = sbx_r_u8(r);
        c->px = sbx_r_u16(r);
        c->fam = sbx_r_u32(r);
        c->ital = sbx_r_u8(r);
        n = sbx_r_u16(r);
        c->text = sbx_r_bytes(r, n);
        c->text_len = n;
    } else {
        return -1;
    }
    if (r->err) return -1;
    return 1;
}
