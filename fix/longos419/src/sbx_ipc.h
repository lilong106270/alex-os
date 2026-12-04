/* sbx_ipc.h -- sandbox IPC protocol (step 2: local loopback).
 *
 * Pure C: only "types.h". No libc, no kernel headers, so the host
 * unit test compiles this file directly (gcc -I src).
 *
 * Frame (little-endian):
 *   [u32 magic 0x53425849 "SBXI"][u32 type][u32 len][u32 seq][payload]
 * len is the payload length, 0..SBX_MAX_PAYLOAD. seq is a per-direction
 * monotonic counter (tripwire: a gap is logged, never silently fixed).
 *
 * Draw commands live inside a SBX_PRESENT payload, after a fixed
 * header (gen/scroll/nlines/cheight/status/cmd_len). Command ops:
 *   RECT    -- fill rect (console_fill_rect path)
 *   TEXT    -- console_text path (fixed console font)
 *   TEXTRUN -- draw_text_run path (vector/bitmap glyph run; the host
 *              replays it through the same function, so the glyph
 *              rasterisation is never serialised)
 */
#ifndef SBX_IPC_H
#define SBX_IPC_H
#include "types.h"

#define SBX_MAGIC 0x53425849u /* "SBXI" */
#define SBX_HDR_LEN 16u
#define SBX_MAX_PAYLOAD (2097152u + 1024u) /* 2 MiB doc (PAGE_CAP) + slack */
#define SBX_MAX_FRAME (SBX_HDR_LEN + SBX_MAX_PAYLOAD)

/* message types: H->R 0x01..0x0F, R->H 0x81..0x8C.
 * Step 3 (LX renderer) additions: FETCH_RESP/WS_EVENT/MEDIA_STATE
 * (H->R) and HELLO/FETCH_REQ/WS_CLOSE/COOKIE_SET/MEDIA_CMD (R->H).
 * PRESENT keeps its type but its payload becomes a pixel header
 * (see SBX_PRESENT_PX_HDR) in LX mode. */
#define SBX_NAV_DOC      0x01u
#define SBX_INPUT_CLICK  0x02u
#define SBX_INPUT_KEY    0x03u
#define SBX_INPUT_SCROLL 0x04u
#define SBX_TICK         0x05u
#define SBX_VIEWPORT     0x06u
#define SBX_ZOOM         0x07u
#define SBX_FIND         0x08u
#define SBX_SCROLL_PAGE  0x09u
#define SBX_SCROLL_TO    0x0Au
#define SBX_FILE_COMMIT  0x0Bu
#define SBX_FETCH_RESP   0x0Cu
#define SBX_WS_EVENT     0x0Du
#define SBX_MEDIA_STATE  0x0Eu
#define SBX_AUD_STATE    0x0Fu
#define SBX_PRESENT      0x81u
#define SBX_CRASH        0x82u
#define SBX_NAV_DONE     0x83u
#define SBX_NAV_REQ      0x84u
#define SBX_HOST_ACT     0x85u
#define SBX_HELLO        0x86u
#define SBX_FETCH_REQ    0x87u
#define SBX_WS_CLOSE     0x88u
#define SBX_COOKIE_SET   0x89u
#define SBX_MEDIA_CMD    0x8Au
#define SBX_AUD_CMD      0x8Bu
#define SBX_AUD_DATA     0x8Cu

/* MEDIA_CMD ops (payload: u8 kind, u8 op, u32 rtag, op params).
 * submit: u32 len + url bytes; pause: u8 paused; seek: u64 off
 * (lo, hi u32); close_tag / close_all: no params. kind 0 = video;
 * kind 1 = audio (not proxied in Stage 5). */
/* MEDIA_STATE payload (H->R): u8 kind, u32 rtag, u8 ev (0 = state
 * update, else MED_EV_*), u32 time_ms, u32 dur_ms, u8 paused,
 * u8 ended, u8 error, u64 bytes, u32 frames, u64 total,
 * u32 fw, u32 fh (decoded frame size at the host; 0 = no frame yet). */
#define SBX_MEDIA_OP_SUBMIT    0u
#define SBX_MEDIA_OP_PAUSE     1u
#define SBX_MEDIA_OP_SEEK      2u
#define SBX_MEDIA_OP_CLOSE_TAG 3u
#define SBX_MEDIA_OP_CLOSE_ALL 4u

/* Audio proxy (audio-pcm step). AUD_CMD (R->H): u8 op + params
 * (BEGIN: u32 rate, u32 ch, u32 bits; STOP: none; VOLUME: u32 pct).
 * AUD_DATA (R->H): u32 off, u32 len, PCM bytes (one chunk,
 * <= AUD_STREAM_CHUNK from audio.h). AUD_STATE (H->R): u8 kind;
 * BEGIN_RC: int rc (as u32 bits), char name[24]; STATE: u32 played, u8 active,
 * u8 dead. */
#define SBX_AUD_OP_BEGIN   0u
#define SBX_AUD_OP_STOP    1u
#define SBX_AUD_OP_VOLUME  2u
#define SBX_AUD_STATE_BEGIN_RC 0u
#define SBX_AUD_STATE_STATE    1u

/* Step 3 pixel PRESENT payload: 9 x u32 header (gen, which, w, h,
 * scroll_lines, find_nmatch, find_idx, find_total, n_vid) followed
 * by n_vid video rects of 12 bytes each (u16 x, y, w, h, idx, res).
 * The pixels live in the renderer's pixel memfd (fd 4/5, `which`
 * selects); the host blits it into the content rect, then composites
 * the listed video frames over it. */
#define SBX_PRESENT_PX_HDR 36u
#define SBX_PRESENT_PX_RECT 12u

/* draw command ops (inside PRESENT) */
#define SBX_CMD_RECT    0x01u
#define SBX_CMD_TEXT    0x02u
#define SBX_CMD_TEXTRUN 0x03u

#define SBX_CMD_BUF_CAP 262144u /* 256 KiB: one encoded content frame */

/* PRESENT payload header: gen, scroll_lines, nlines, cheight,
 * find_nmatch, find_idx, find_total, cmd_len (8 x u32). */
#define SBX_PRESENT_HDR 32u

/* FIND ops */
#define SBX_FIND_SET    0u
#define SBX_FIND_NEXT   1u
#define SBX_FIND_PREV   2u
#define SBX_FIND_CLOSE  3u

/* HOST_ACT kinds */
#define SBX_ACT_SUBMIT_FORM 1u
#define SBX_ACT_DOWNLOAD    2u
#define SBX_ACT_EDIT_FILE   3u

/* ---- byte writer (encode side) ---- */
typedef struct { u8 *buf; u32 cap; u32 len; int err; } sbx_w_t;
void sbx_w_init(sbx_w_t *w, u8 *buf, u32 cap);
void sbx_w_u8(sbx_w_t *w, u8 v);
void sbx_w_u16(sbx_w_t *w, u16 v);
void sbx_w_u32(sbx_w_t *w, u32 v);
void sbx_w_bytes(sbx_w_t *w, const void *p, u32 n);
/* fixed-width string field: string bytes then NUL padding to maxlen */
void sbx_w_str(sbx_w_t *w, const char *s, u32 maxlen);

/* ---- byte reader (decode side) ---- */
typedef struct { const u8 *p; u32 len; u32 off; int err; } sbx_r_t;
void sbx_r_init(sbx_r_t *r, const u8 *p, u32 len);
u8 sbx_r_u8(sbx_r_t *r);
u16 sbx_r_u16(sbx_r_t *r);
u32 sbx_r_u32(sbx_r_t *r);
const u8 *sbx_r_bytes(sbx_r_t *r, u32 n);
void sbx_r_str(sbx_r_t *r, char *dst, u32 maxlen);

/* ---- whole-frame encode/decode ---- */
/* Writes header+payload into out. Returns total bytes, or 0 on error
 * (cap too small, or plen > SBX_MAX_PAYLOAD). */
u32 sbx_frame_encode(u8 *out, u32 cap, u32 type, u32 seq,
                     const u8 *payload, u32 plen);
/* Validates one flat frame. Returns 1 ok, 0 incomplete, -1 bad
 * (bad magic, plen > SBX_MAX_PAYLOAD, or truncated). On ok, *type,
 * *seq, *payload (points into buf) and *plen are filled. */
int sbx_frame_decode(const u8 *buf, u32 len, u32 *type, u32 *seq,
                     const u8 **payload, u32 *plen);

/* ---- streaming decoder (byte-stream transport) ---- */
typedef struct {
    u8 hdr[SBX_HDR_LEN];
    u32 hlen;          /* header bytes collected */
    u32 type;          /* current frame */
    u32 plen;
    u32 seq;
    u8 *payload;       /* caller buffer */
    u32 cap;           /* caller buffer capacity */
    u32 got;           /* payload bytes collected */
    int state;         /* 0 = header, 1 = payload */
    int err;           /* 0 ok, 1 bad magic, 2 oversize (plen > cap or > MAX) */
    u32 expect_seq;    /* next expected seq, or 0xFFFFFFFF to disable */
    int seq_gap;       /* set when a gap is seen (frame still delivered) */
} sbx_dec_t;
void sbx_dec_init(sbx_dec_t *d, u8 *payload_buf, u32 payload_cap);
void sbx_dec_reset(sbx_dec_t *d);
/* Feeds bytes. Consumes *consumed bytes. Returns 1 when a complete
 * frame is ready (d->type/seq/plen, payload in d->payload), 0 when
 * more data is needed, -1 on protocol error (d->err set). On 1 the
 * caller processes the frame, then calls sbx_dec_reset() and feeds
 * the remainder. */
int sbx_dec_feed(sbx_dec_t *d, const u8 *data, u32 n, u32 *consumed);

/* ---- draw commands ---- */
typedef struct {
    u8 op;
    u16 x, y, w, h;
    u32 color;
    u8 bold; u16 px; u32 fam; u8 ital;
    const u8 *text; u32 text_len;
} sbx_cmd_t;
void sbx_cmd_rect(sbx_w_t *w, u16 x, u16 y, u16 cw, u16 ch, u32 color);
void sbx_cmd_text(sbx_w_t *w, u16 x, u16 y, u32 color,
                  const char *s, u32 n);
void sbx_cmd_textrun(sbx_w_t *w, u16 x, u16 y, u32 color,
                     u8 bold, u16 px, u32 fam, u8 ital,
                     const char *s, u32 n);
/* Reads one command from r. Returns 1 ok, 0 end-of-buffer, -1 error
 * (truncated payload, unknown op, or text overrun). */
int sbx_cmd_next(sbx_r_t *r, sbx_cmd_t *c);

#endif /* SBX_IPC_H */
