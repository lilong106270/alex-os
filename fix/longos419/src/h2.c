/* h2.c - HTTP/2 frame layer (RFC 7540) for o210. Single stream,
 * synchronous GET on stream 1, over a caller-supplied byte stream.
 * SETTINGS / HEADERS / DATA / WINDOW_UPDATE / PING / GOAWAY /
 * CONTINUATION / RST_STREAM handled; unknown frames skipped by
 * length. Flow control: WINDOW_UPDATE (connection + stream) is sent
 * for every DATA chunk consumed, so bodies larger than the 64 KiB
 * default window still flow. No .bss assumptions: all state is
 * function-local or explicitly initialised per call. */
#include "h2.h"
#include "hpack.h"
#include "serial.h"
#include "sched.h"
#include "memory.h"     /* o211: kmalloc/kfree for pushed-stream buffers */

#define H2_F_DATA 0x0
#define H2_F_HEADERS 0x1
#define H2_F_PRIORITY 0x2
#define H2_F_RST 0x3
#define H2_F_SETTINGS 0x4
#define H2_F_PUSH 0x5
#define H2_F_PING 0x6
#define H2_F_GOAWAY 0x7
#define H2_F_WINUPD 0x8
#define H2_F_CONT 0x9

#define H2_MAX_FRAME 16384
#define H2_HBLK_CAP 16384
#define H2_TOTAL_TICKS 12000   /* 120 s for the whole exchange */
#define H2_FRAME_TICKS 1500    /* 15 s per frame read */

static u8 h2_fbuf[H2_MAX_FRAME];
static u8 h2_hblk[H2_HBLK_CAP];
static u8 h2_sbuf[2048];

static void h2_put_u32(u32 v) {
    char b[12]; int i = 0, j;
    if (v == 0) { serial_text("0"); return; }
    while (v) { b[i++] = (char)('0' + v % 10); v /= 10; }
    b[i] = 0;
    for (j = 0; j < i / 2; j++) { char t = b[j]; b[j] = b[i - 1 - j]; b[i - 1 - j] = t; }
    serial_text(b);
}

static void h2_put_hdr(const char *name, const char *value) {
    /* [HPACK] name=value, value truncated to 48 chars. Values from a
     * live peer are printable ASCII in practice; non-printables are
     * passed through (serial only). */
    int n = 0;
    serial_text("[HPACK] ");
    serial_text(name);
    serial_text("=");
    while (value[n] && n < 48) {
        char s[2]; s[0] = value[n]; s[1] = 0; serial_text(s); n++;
    }
    if (value[n]) serial_text("...");
    serial_text("\r\n");
}

static int h2_recv_exact(h2_io_t *io, u8 *out, u32 len, u64 deadline) {
    u32 got = 0;
    while (got < len) {
        int r = io->recv_some(io->ctx, out + got, len - got);
        if (r < 0) return -1;
        if (r == 0) {
            if (sched_ticks_count() >= deadline) return -1;
            thread_sleep_ticks(1);
            continue;
        }
        got += (u32)r;
    }
    return 0;
}

static int h2_send_frame(h2_io_t *io, u8 type, u8 flags, u32 stream,
                         const u8 *payload, u32 plen) {
    u8 hdr[9];
    u32 n = 0, i;
    if (plen > sizeof(h2_sbuf) - 9) return -1;
    hdr[0] = (u8)((plen >> 16) & 0xff);
    hdr[1] = (u8)((plen >> 8) & 0xff);
    hdr[2] = (u8)(plen & 0xff);
    hdr[3] = type;
    hdr[4] = flags;
    hdr[5] = (u8)((stream >> 24) & 0x7f);
    hdr[6] = (u8)((stream >> 16) & 0xff);
    hdr[7] = (u8)((stream >> 8) & 0xff);
    hdr[8] = (u8)(stream & 0xff);
    for (i = 0; i < 9; i++) h2_sbuf[n++] = hdr[i];
    for (i = 0; i < plen; i++) h2_sbuf[n++] = payload[i];
    return io->send(io->ctx, h2_sbuf, n);
}

static int h2_send_winupd(h2_io_t *io, u32 stream, u32 inc) {
    u8 p[4];
    p[0] = (u8)((inc >> 24) & 0xff);
    p[1] = (u8)((inc >> 16) & 0xff);
    p[2] = (u8)((inc >> 8) & 0xff);
    p[3] = (u8)(inc & 0xff);
    return h2_send_frame(io, H2_F_WINUPD, 0, stream, p, 4);
}

/* Read and discard a frame payload of `len` bytes. */
static int h2_skip_payload(h2_io_t *io, u32 len, u64 deadline) {
    while (len > 0) {
        u32 n = len > sizeof(h2_fbuf) ? sizeof(h2_fbuf) : len;
        if (h2_recv_exact(io, h2_fbuf, n, deadline) < 0) return -1;
        len -= n;
    }
    return 0;
}

int h2_get(h2_io_t *io, const char *method, const char *scheme,
           const char *path, const char *authority,
           u8 *out, u32 cap, u32 *outlen, int *status) {
    static const char preface[] = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
    hpack_dec_t dec;
    hpack_hdr_t hdrs[HPACK_HDR_MAX];
    u8 reqblk[512];
    u64 total_dl;
    u32 hblk_len = 0, body_len = 0;
    int st = 0, rc = H2_ERR;
    bool got_headers = false, done = false, expect_cont = false;
    bool complete = false;
    int hlen;

    *outlen = 0; *status = 0;
    hpack_huff_build();
    hpack_dec_init(&dec);

    total_dl = sched_ticks_count() + H2_TOTAL_TICKS;

    /* Connection preface + empty SETTINGS. */
    if (io->send(io->ctx, (const u8 *)preface, 24) < 0) return H2_ERR;
    if (h2_send_frame(io, H2_F_SETTINGS, 0, 0, 0, 0) < 0) return H2_ERR;

    /* HEADERS stream 1: END_STREAM | END_HEADERS. */
    hlen = hpack_encode_req(reqblk, sizeof(reqblk), method, scheme, path,
                            authority);
    if (hlen < 0) return H2_ERR;
    if (h2_send_frame(io, H2_F_HEADERS, 0x5, 1, reqblk, (u32)hlen) < 0)
        return H2_ERR;

    while (!done) {
        u8 fh[9];
        u32 flen, fstream;
        u8 ftype, fflags;
        u64 fdl;
        if (sched_ticks_count() >= total_dl) { rc = H2_ERR; break; }
        fdl = sched_ticks_count() + H2_FRAME_TICKS;
        if (fdl > total_dl) fdl = total_dl;
        if (h2_recv_exact(io, fh, 9, fdl) < 0) { rc = H2_ERR; break; }
        flen = ((u32)fh[0] << 16) | ((u32)fh[1] << 8) | (u32)fh[2];
        ftype = fh[3];
        fflags = fh[4];
        fstream = ((u32)(fh[5] & 0x7f) << 24) | ((u32)fh[6] << 16) |
                  ((u32)fh[7] << 8) | (u32)fh[8];
        if (flen > H2_MAX_FRAME) { rc = H2_ERR; break; }

        switch (ftype) {
        case H2_F_SETTINGS:
            if (h2_skip_payload(io, flen, fdl) < 0) { rc = H2_ERR; done = true; break; }
            if (!(fflags & 0x1)) {
                if (h2_send_frame(io, H2_F_SETTINGS, 0x1, 0, 0, 0) < 0) {
                    rc = H2_ERR; done = true; break;
                }
                serial_text("[H2] settings ok\r\n");
            }
            break;
        case H2_F_HEADERS:
        case H2_F_CONT:
            if (ftype == H2_F_CONT && !expect_cont) { rc = H2_ERR; done = true; break; }
            if (ftype == H2_F_HEADERS && expect_cont) { rc = H2_ERR; done = true; break; }
            if (hblk_len + flen > H2_HBLK_CAP) { rc = H2_ERR; done = true; break; }
            if (h2_recv_exact(io, h2_hblk + hblk_len, flen, fdl) < 0) {
                rc = H2_ERR; done = true; break;
            }
            hblk_len += flen;
            if (fflags & 0x4) {   /* END_HEADERS: decode the block */
                int nh, i;
                const char *sv;
                expect_cont = false;
                nh = hpack_decode(&dec, h2_hblk, hblk_len, hdrs, HPACK_HDR_MAX);
                hblk_len = 0;
                if (nh < 0) { rc = H2_ERR; done = true; break; }
                sv = hpack_find(hdrs, nh, ":status");
                if (sv && !got_headers) {
                    st = 0;
                    for (i = 0; sv[i] >= '0' && sv[i] <= '9'; i++)
                        st = st * 10 + (sv[i] - '0');
                    *status = st;
                    serial_text("[H2] status=");
                    h2_put_u32((u32)st);
                    serial_text("\r\n");
                }
                for (i = 0; i < nh; i++) h2_put_hdr(hdrs[i].name, hdrs[i].value);
                if (!got_headers) got_headers = true;
                if (fflags & 0x1) {   /* END_STREAM: no body (or trailers) */
                    done = true; rc = H2_OK; complete = true;
                }
            } else {
                expect_cont = true;
            }
            break;
        case H2_F_DATA: {
            u32 left = flen, chunk;
            if (fstream != 1 || !got_headers) {
                if (h2_skip_payload(io, flen, fdl) < 0) { rc = H2_ERR; done = true; }
                break;
            }
            while (left > 0) {
                chunk = left > sizeof(h2_fbuf) ? sizeof(h2_fbuf) : left;
                if (h2_recv_exact(io, h2_fbuf, chunk, fdl) < 0) {
                    rc = H2_ERR; done = true; break;
                }
                if (body_len + chunk > cap) { rc = H2_ERR; done = true; break; }
                {
                    u32 i;
                    for (i = 0; i < chunk; i++) out[body_len + i] = h2_fbuf[i];
                }
                body_len += chunk;
                left -= chunk;
                /* Reopen both flow-control windows for what we took. */
                if (h2_send_winupd(io, 0, chunk) < 0 ||
                    h2_send_winupd(io, 1, chunk) < 0) {
                    rc = H2_ERR; done = true; break;
                }
            }
            if (done) break;
            serial_text("[H2] data chunk=");
            h2_put_u32(flen);
            serial_text(" total=");
            h2_put_u32(body_len);
            serial_text("\r\n");
            if (fflags & 0x1) { done = true; rc = H2_OK; complete = true; }
            break;
        }
        case H2_F_PING:
            if (flen != 8) { rc = H2_ERR; done = true; break; }
            if (h2_recv_exact(io, h2_fbuf, 8, fdl) < 0) { rc = H2_ERR; done = true; break; }
            if (!(fflags & 0x1)) {
                if (h2_send_frame(io, H2_F_PING, 0x1, 0, h2_fbuf, 8) < 0) {
                    rc = H2_ERR; done = true; break;
                }
            }
            break;
        case H2_F_GOAWAY:
            if (h2_skip_payload(io, flen, fdl) < 0) { rc = H2_ERR; done = true; break; }
            serial_text("[H2] goaway\r\n");
            done = true;
            /* GOAWAY before END_STREAM: the response is incomplete,
             * the caller downgrades to HTTP/1.1. */
            rc = complete ? H2_OK : H2_GOAWAY;
            break;
        case H2_F_RST:
            if (h2_skip_payload(io, flen, fdl) < 0) { rc = H2_ERR; done = true; break; }
            if (fstream == 1 && !done) { rc = H2_ERR; done = true; }
            break;
        case H2_F_WINUPD:
        case H2_F_PRIORITY:
        case H2_F_PUSH:
        default:
            if (h2_skip_payload(io, flen, fdl) < 0) { rc = H2_ERR; done = true; break; }
            break;
        }
    }

    if (rc == H2_OK) {
        /* A complete response needs headers + :status + END_STREAM. */
        if (!complete || !got_headers || *status == 0) rc = H2_ERR;
        else { *outlen = body_len; }
    }
    return rc;
}

/* ---------------- o211: multiplexed session ----------------
 * One connection, several streams. The frame loop (h2m_drive) demuxes
 * by stream id; per-stream bodies land in caller-owned buffers
 * (regular streams) or a kmalloc buffer (pushed streams, freed after
 * the push callback). Priority is expressed on HEADERS (PRIORITY flag
 * + weight by resource class). No locks are held here: the caller
 * drives the session synchronously from one thread, like h2_get. */

#define H2M_WEIGHT_CSS 220
#define H2M_WEIGHT_JS 200
#define H2M_WEIGHT_IMG 100
#define H2M_WEIGHT_OTHER 80

static u32 h2m_weight_for_cls(u8 cls) {
    switch (cls) {
    case H2M_CLS_CSS: return H2M_WEIGHT_CSS;
    case H2M_CLS_JS: return H2M_WEIGHT_JS;
    case H2M_CLS_IMG: return H2M_WEIGHT_IMG;
    default: return H2M_WEIGHT_OTHER;
    }
}

static h2m_stream_t *h2m_find(h2m_sess_t *s, u32 id) {
    int i;
    for (i = 0; i < H2M_MAX_STREAMS; i++)
        if (s->streams[i].id == id) return &s->streams[i];
    return 0;
}

static h2m_stream_t *h2m_alloc(h2m_sess_t *s, u32 id) {
    int i;
    for (i = 0; i < H2M_MAX_STREAMS; i++) {
        if (s->streams[i].id == 0) {
            h2m_stream_t *st = &s->streams[i];
            st->id = id; st->out = 0; st->cap = 0; st->len = 0;
            st->status = 0; st->headers_done = false; st->done = false;
            st->failed = false; st->is_push = false;
            st->push_buf_owned = false;
            st->done_tick = 0; st->url[0] = 0; st->weight = 0;
            st->cls = H2M_CLS_OTHER;
            st->cc_max_age = 0; st->cc_has_max_age = false;
            return st;
        }
    }
    return 0;
}

static void h2m_free_stream(h2m_sess_t *s, h2m_stream_t *st) {
    if (st->push_buf_owned && st->out) { kfree(st->out); st->out = 0; }
    st->push_buf_owned = false;
    st->id = 0;
    if (s->open_count > 0) s->open_count--;
}

static void h2m_build_url(char *dst, u32 cap, const char *scheme,
                          const char *authority, const char *path) {
    u32 o = 0;
    const char *parts[3];
    int pi;
    parts[0] = scheme; parts[1] = "://"; parts[2] = authority;
    for (pi = 0; pi < 3; pi++) {
        const char *q = parts[pi];
        while (*q && o + 1 < cap) dst[o++] = *q++;
    }
    while (*path && o + 1 < cap) dst[o++] = *path++;
    dst[o] = 0;
}

static int h2m_send_rst(h2m_sess_t *s, u32 stream, u32 code) {
    u8 p[4];
    p[0] = (u8)((code >> 24) & 0xff);
    p[1] = (u8)((code >> 16) & 0xff);
    p[2] = (u8)((code >> 8) & 0xff);
    p[3] = (u8)(code & 0xff);
    return h2_send_frame(&s->io, H2_F_RST, 0, stream, p, 4);
}

int h2m_open(h2m_sess_t *s, h2_io_t *io, u64 deadline_ticks) {
    static const char preface[] = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
    int i;
    s->io = *io;
    s->next_id = 1;
    s->peer_max_conc = 100;
    s->open_count = 0;
    s->goaway = false; s->settings_seen = false; s->dead = false;
    s->on_push_complete = 0; s->push_ctx = 0;
    s->deadline = deadline_ticks;
    s->hb_active = false; s->hb_is_push = false;
    s->hb_stream = 0; s->hb_len = 0; s->hb_promised = 0;
    for (i = 0; i < H2M_MAX_STREAMS; i++) s->streams[i].id = 0;
    hpack_huff_build();
    hpack_dec_init(&s->dec);
    if (io->send(io->ctx, (const u8 *)preface, 24) < 0) return -1;
    if (h2_send_frame(io, H2_F_SETTINGS, 0, 0, 0, 0) < 0) return -1;
    /* Read frames until the peer SETTINGS arrives; anything else is
     * skipped by length (a peer may send WINDOW_UPDATE first). */
    while (!s->settings_seen) {
        u8 fh[9];
        u32 flen, fstream;
        u8 ftype, fflags;
        u64 fdl;
        if (sched_ticks_count() >= s->deadline) return -1;
        fdl = sched_ticks_count() + H2_FRAME_TICKS;
        if (fdl > s->deadline) fdl = s->deadline;
        if (h2_recv_exact(io, fh, 9, fdl) < 0) return -1;
        flen = ((u32)fh[0] << 16) | ((u32)fh[1] << 8) | (u32)fh[2];
        ftype = fh[3]; fflags = fh[4];
        fstream = ((u32)(fh[5] & 0x7f) << 24) | ((u32)fh[6] << 16) |
                  ((u32)fh[7] << 8) | (u32)fh[8];
        (void)fstream;
        if (flen > H2_MAX_FRAME) return -1;
        if (ftype == H2_F_SETTINGS) {
            u32 got = 0;
            if (flen % 6 != 0) return -1;
            while (got < flen) {
                u8 pb[6];
                u32 sid, val;
                if (h2_recv_exact(io, pb, 6, fdl) < 0) return -1;
                sid = ((u32)pb[0] << 8) | pb[1];
                val = ((u32)pb[2] << 24) | ((u32)pb[3] << 16) |
                      ((u32)pb[4] << 8) | pb[5];
                if (sid == 0x3) s->peer_max_conc = val;
                got += 6;
            }
            if (!(fflags & 0x1)) {
                if (h2_send_frame(io, H2_F_SETTINGS, 0x1, 0, 0, 0) < 0)
                    return -1;
                serial_text("[H2M] settings ok maxconc=");
                h2_put_u32(s->peer_max_conc);
                serial_text("\r\n");
            }
            s->settings_seen = true;
        } else {
            if (h2_skip_payload(io, flen, fdl) < 0) return -1;
        }
    }
    return 0;
}

int h2m_request(h2m_sess_t *s, const char *method, const char *scheme,
                const char *path, const char *authority, u8 cls,
                u8 *out, u32 cap, u32 *stream_id) {
    u8 reqblk[512];
    u8 payload[512 + 5];
    h2m_stream_t *st;
    int hlen, i;
    u32 id, weight;
    if (s->dead || s->goaway) return -1;
    if (s->open_count >= s->peer_max_conc) return -2;
    if (s->open_count >= H2M_MAX_STREAMS) return -2;
    id = s->next_id;
    s->next_id += 2;
    weight = h2m_weight_for_cls(cls);
    hlen = hpack_encode_req(reqblk, sizeof(reqblk), method, scheme, path,
                            authority);
    if (hlen < 0) return -1;
    /* HEADERS payload: 5-byte PRIORITY (E=0, dep=0, weight-1) + block. */
    payload[0] = 0; payload[1] = 0; payload[2] = 0; payload[3] = 0;
    payload[4] = (u8)(weight - 1);
    for (i = 0; i < hlen; i++) payload[5 + i] = reqblk[i];
    st = h2m_alloc(s, id);
    if (!st) return -1;
    st->out = out; st->cap = cap; st->weight = weight; st->cls = cls;
    h2m_build_url(st->url, H2M_URL_CAP, scheme, authority, path);
    /* flags: END_STREAM (0x1) | END_HEADERS (0x4) | PRIORITY (0x20). */
    if (h2_send_frame(&s->io, H2_F_HEADERS, 0x25, id, payload,
                      (u32)(hlen + 5)) < 0) {
        st->id = 0;
        return -1;
    }
    s->open_count++;
    *stream_id = id;
    serial_text("[H2M] open stream id=");
    h2_put_u32(id);
    serial_text(" cls=");
    h2_put_u32(cls);
    serial_text(" weight=");
    h2_put_u32(weight);
    serial_text("\r\n");
    return 0;
}

static void h2m_print_done(h2m_stream_t *st) {
    serial_text("[H2M] stream done id=");
    h2_put_u32(st->id);
    serial_text(" cls=");
    h2_put_u32(st->cls);
    serial_text(" bytes=");
    h2_put_u32(st->len);
    serial_text(" tick=");
    h2_put_u32((u32)st->done_tick);
    serial_text("\r\n");
}

static void h2m_complete_stream(h2m_sess_t *s, h2m_stream_t *st) {
    st->done = true;
    st->done_tick = sched_ticks_count();
    h2m_print_done(st);
    if (st->is_push && s->on_push_complete) {
        s->on_push_complete(s->push_ctx, st->url, st->out, st->len,
                            st->status, st->cc_max_age,
                            st->cc_has_max_age);
        h2m_free_stream(s, st);
    }
}

/* Case-insensitive prefix match (header names/directives are ASCII). */
static bool h2m_ci_start(const char *s, const char *word) {
    while (*word) {
        char a = *s, b = *word;
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a != b) return false;
        s++; word++;
    }
    return true;
}

/* Parse cache-control from a decoded header block: "no-store" vetoes
 * caching outright; "max-age=N" sets the TTL. Only the first
 * cache-control header is consulted. */
static void h2m_parse_cc(hpack_hdr_t *hdrs, int nh,
                         u32 *max_age, bool *has) {
    int i;
    *max_age = 0; *has = false;
    for (i = 0; i < nh; i++) {
        const char *v;
        if (!h2m_ci_start(hdrs[i].name, "cache-control")) continue;
        v = hdrs[i].value;
        while (*v) {
            while (*v == ' ' || *v == ',') v++;
            if (h2m_ci_start(v, "no-store")) return;
            if (h2m_ci_start(v, "max-age=")) {
                u32 m = 0;
                const char *q = v + 8;
                while (*q >= '0' && *q <= '9') {
                    m = m * 10 + (u32)(*q - '0');
                    q++;
                }
                *max_age = m; *has = true;
                return;
            }
            while (*v && *v != ',') v++;
        }
        return;
    }
}

/* Decode the pending header block (END_HEADERS seen). Regular HEADERS
 * set :status / headers_done (+ complete on END_STREAM); PUSH_PROMISE
 * registers the promised stream. Returns 0 or -1 (decode error). */
static int h2m_finish_hblk(h2m_sess_t *s, u8 fflags) {
    hpack_hdr_t hdrs[HPACK_HDR_MAX];
    int nh;
    u32 sid = s->hb_stream;
    u32 blen = s->hb_len;
    bool is_push = s->hb_is_push;
    s->hb_active = false;
    s->hb_len = 0;
    nh = hpack_decode(&s->dec, h2_hblk, blen, hdrs, HPACK_HDR_MAX);
    if (nh < 0) return -1;
    if (is_push) {
        const char *method = hpack_find(hdrs, nh, ":method");
        const char *scheme = hpack_find(hdrs, nh, ":scheme");
        const char *path = hpack_find(hdrs, nh, ":path");
        const char *auth = hpack_find(hdrs, nh, ":authority");
        h2m_stream_t *st;
        u32 pid = s->hb_promised;
        if (!method || !scheme || !path || !auth) return -1;
        if ((pid & 1) || pid == 0 || h2m_find(s, pid)) return -1;
        st = h2m_alloc(s, pid);
        if (!st) {
            h2m_send_rst(s, pid, 0x8);   /* no slot: honest decline */
            return 0;
        }
        st->out = (u8 *)kmalloc(H2M_PUSH_CAP);
        if (!st->out) {
            st->id = 0;
            h2m_send_rst(s, pid, 0x8);
            return 0;
        }
        st->cap = H2M_PUSH_CAP; st->push_buf_owned = true;
        st->is_push = true;
        h2m_parse_cc(hdrs, nh, &st->cc_max_age, &st->cc_has_max_age);
        h2m_build_url(st->url, H2M_URL_CAP, scheme, auth, path);
        s->open_count++;
        serial_text("[H2M] push promised id=");
        h2_put_u32(pid);
        serial_text(" url=");
        serial_text(st->url);
        serial_text("\r\n");
        return 0;
    }
    {
        h2m_stream_t *st = h2m_find(s, sid);
        const char *sv;
        int i, stt = 0;
        if (!st) return -1;
        sv = hpack_find(hdrs, nh, ":status");
        if (sv && !st->headers_done) {
            for (i = 0; sv[i] >= '0' && sv[i] <= '9'; i++)
                stt = stt * 10 + (sv[i] - '0');
            st->status = stt;
        }
        for (i = 0; i < nh; i++) h2_put_hdr(hdrs[i].name, hdrs[i].value);
        if (!st->headers_done) {
            st->headers_done = true;
            h2m_parse_cc(hdrs, nh, &st->cc_max_age, &st->cc_has_max_age);
        }
        if (fflags & 0x1) h2m_complete_stream(s, st);   /* END_STREAM */
        return 0;
    }
}

int h2m_drive(h2m_sess_t *s, u32 target_id) {
    int rc = 0;
    bool done = false;
    u64 grace_dl = 0;   /* o211: push grace window after the target ends */
    if (!h2m_find(s, target_id)) return -1;
    while (!done) {
        h2m_stream_t *tgt = h2m_find(s, target_id);
        u8 fh[9];
        u32 flen, fstream;
        u8 ftype, fflags;
        u64 fdl;
        if (!tgt) { rc = -1; break; }
        if (tgt->done) {
            /* Target done: keep driving briefly so promised streams
             * whose DATA trails the page can finish and land in the
             * cache; a server that never sends them costs at most
             * the 200-tick grace window. */
            bool push_open = false;
            int i;
            for (i = 0; i < H2M_MAX_STREAMS; i++)
                if (s->streams[i].id && s->streams[i].is_push &&
                    !s->streams[i].done && !s->streams[i].failed)
                    push_open = true;
            if (!push_open) { rc = 0; break; }
            if (grace_dl == 0) grace_dl = sched_ticks_count() + 200;
            if (sched_ticks_count() >= grace_dl) { rc = 0; break; }
            /* else: fall through and read another frame */
        }
        if (tgt->failed) { rc = -1; break; }
        if (s->dead) { rc = -1; break; }
        if (sched_ticks_count() >= s->deadline) { rc = -2; break; }
        if (s->goaway && s->open_count == 0) { rc = -1; break; }
        fdl = sched_ticks_count() + H2_FRAME_TICKS;
        if (fdl > s->deadline) fdl = s->deadline;
        if (h2_recv_exact(&s->io, fh, 9, fdl) < 0) {
            /* A read timeout during the push grace drain (target
             * already done) is not a failure: the promised streams
             * simply did not arrive in time. */
            if (tgt->done) { rc = 0; break; }
            rc = -1; break;
        }
        flen = ((u32)fh[0] << 16) | ((u32)fh[1] << 8) | (u32)fh[2];
        ftype = fh[3];
        fflags = fh[4];
        fstream = ((u32)(fh[5] & 0x7f) << 24) | ((u32)fh[6] << 16) |
                  ((u32)fh[7] << 8) | (u32)fh[8];
        if (flen > H2_MAX_FRAME) { rc = -1; break; }

        switch (ftype) {
        case H2_F_SETTINGS: {
            u32 got = 0;
            bool bad = false;
            if (flen % 6 != 0) { rc = -1; done = true; break; }
            while (got < flen) {
                u8 pb[6];
                u32 sid, val;
                if (h2_recv_exact(&s->io, pb, 6, fdl) < 0) {
                    rc = -1; done = true; bad = true; break;
                }
                sid = ((u32)pb[0] << 8) | pb[1];
                val = ((u32)pb[2] << 24) | ((u32)pb[3] << 16) |
                      ((u32)pb[4] << 8) | pb[5];
                if (sid == 0x3) s->peer_max_conc = val;
                got += 6;
            }
            if (bad || done) break;
            if (!(fflags & 0x1)) {
                if (h2_send_frame(&s->io, H2_F_SETTINGS, 0x1, 0, 0, 0) < 0) {
                    rc = -1; done = true; break;
                }
            }
            break;
        }
        case H2_F_HEADERS:
        case H2_F_CONT: {
            if (ftype == H2_F_CONT && !s->hb_active) {
                rc = -1; done = true; break;
            }
            if (ftype == H2_F_HEADERS && s->hb_active) {
                rc = -1; done = true; break;
            }
            if (ftype == H2_F_HEADERS) {
                u32 blk = flen;
                if (fflags & 0x20) {   /* PRIORITY: 5-byte prefix */
                    if (flen < 5) { rc = -1; done = true; break; }
                    if (h2_skip_payload(&s->io, 5, fdl) < 0) {
                        rc = -1; done = true; break;
                    }
                    blk -= 5;
                }
                if (s->hb_len + blk > H2_HBLK_CAP) {
                    rc = -1; done = true; break;
                }
                if (h2_recv_exact(&s->io, h2_hblk + s->hb_len, blk, fdl) < 0) {
                    rc = -1; done = true; break;
                }
                s->hb_len += blk;
                s->hb_active = true; s->hb_is_push = false;
                s->hb_stream = fstream;
            } else {
                if (s->hb_len + flen > H2_HBLK_CAP) {
                    rc = -1; done = true; break;
                }
                if (h2_recv_exact(&s->io, h2_hblk + s->hb_len, flen, fdl) < 0) {
                    rc = -1; done = true; break;
                }
                s->hb_len += flen;
            }
            if (fflags & 0x4) {   /* END_HEADERS: decode the block */
                if (h2m_finish_hblk(s, fflags) < 0) {
                    rc = -1; done = true; break;
                }
            }
            break;
        }
        case H2_F_DATA: {
            h2m_stream_t *st = h2m_find(s, fstream);
            u32 left = flen;
            if (!st || !st->headers_done || st->done) {
                if (h2_skip_payload(&s->io, flen, fdl) < 0) {
                    rc = -1; done = true;
                }
                break;
            }
            while (left > 0) {
                u32 chunk = left > sizeof(h2_fbuf) ? sizeof(h2_fbuf) : left;
                u32 i;
                if (st->len + chunk > st->cap) {
                    /* Overlong body: RST the stream, fail it honestly. */
                    h2m_send_rst(s, fstream, 0x8);
                    st->failed = true;
                    if (h2_skip_payload(&s->io, left, fdl) < 0) {
                        rc = -1; done = true;
                    }
                    break;
                }
                if (h2_recv_exact(&s->io, h2_fbuf, chunk, fdl) < 0) {
                    rc = -1; done = true; break;
                }
                for (i = 0; i < chunk; i++) st->out[st->len + i] = h2_fbuf[i];
                st->len += chunk;
                left -= chunk;
                /* Reopen both flow-control windows for what we took. */
                if (h2_send_winupd(&s->io, 0, chunk) < 0 ||
                    h2_send_winupd(&s->io, fstream, chunk) < 0) {
                    rc = -1; done = true; break;
                }
            }
            if (done) break;
            if (fflags & 0x1) h2m_complete_stream(s, st);   /* END_STREAM */
            break;
        }
        case H2_F_PUSH: {
            u8 pidb[4];
            u32 pid, blk;
            if (s->hb_active) { rc = -1; done = true; break; }
            if (flen < 4) { rc = -1; done = true; break; }
            if (h2_recv_exact(&s->io, pidb, 4, fdl) < 0) {
                rc = -1; done = true; break;
            }
            pid = ((u32)(pidb[0] & 0x7f) << 24) | ((u32)pidb[1] << 16) |
                  ((u32)pidb[2] << 8) | pidb[3];
            if (fflags & 0x8) {   /* PADDED: our station never pads */
                rc = -1; done = true; break;
            }
            blk = flen - 4;
            if (fflags & 0x20) {   /* PRIORITY: 5-byte prefix */
                if (blk < 5) { rc = -1; done = true; break; }
                if (h2_skip_payload(&s->io, 5, fdl) < 0) {
                    rc = -1; done = true; break;
                }
                blk -= 5;
            }
            if (blk > H2_HBLK_CAP) { rc = -1; done = true; break; }
            if (h2_recv_exact(&s->io, h2_hblk, blk, fdl) < 0) {
                rc = -1; done = true; break;
            }
            s->hb_len = blk; s->hb_active = true; s->hb_is_push = true;
            s->hb_stream = fstream; s->hb_promised = pid;
            if (fflags & 0x4) {   /* END_HEADERS: register the push */
                if (h2m_finish_hblk(s, fflags) < 0) {
                    rc = -1; done = true; break;
                }
            }
            break;
        }
        case H2_F_PING:
            if (flen != 8) { rc = -1; done = true; break; }
            if (h2_recv_exact(&s->io, h2_fbuf, 8, fdl) < 0) {
                rc = -1; done = true; break;
            }
            if (!(fflags & 0x1)) {
                if (h2_send_frame(&s->io, H2_F_PING, 0x1, 0, h2_fbuf, 8) < 0) {
                    rc = -1; done = true; break;
                }
            }
            break;
        case H2_F_GOAWAY:
            if (h2_skip_payload(&s->io, flen, fdl) < 0) {
                rc = -1; done = true; break;
            }
            serial_text("[H2M] goaway\r\n");
            s->goaway = true;
            if (s->open_count == 0) { rc = -1; done = true; }
            break;
        case H2_F_RST: {
            h2m_stream_t *st = h2m_find(s, fstream);
            if (h2_skip_payload(&s->io, flen, fdl) < 0) {
                rc = -1; done = true; break;
            }
            if (st) {
                st->failed = true;
                serial_text("[H2M] rst id=");
                h2_put_u32(fstream);
                serial_text("\r\n");
                if (st->is_push) h2m_free_stream(s, st);
            }
            break;
        }
        case H2_F_WINUPD:
        case H2_F_PRIORITY:
        default:
            if (h2_skip_payload(&s->io, flen, fdl) < 0) {
                rc = -1; done = true; break;
            }
            break;
        }
    }
    return rc;
}

int h2m_stream_state(h2m_sess_t *s, u32 id, u32 *len, int *status) {
    h2m_stream_t *st = h2m_find(s, id);
    if (!st) return -1;
    if (st->failed) return -1;
    if (len) *len = st->len;
    if (status) *status = st->status;
    return st->done ? 0 : 1;
}

void h2m_release(h2m_sess_t *s, u32 id) {
    h2m_stream_t *st = h2m_find(s, id);
    if (st) h2m_free_stream(s, st);
}

int h2m_stream_cc(h2m_sess_t *s, u32 id, u32 *max_age, bool *has_max_age) {
    h2m_stream_t *st = h2m_find(s, id);
    if (!st) return -1;
    if (max_age) *max_age = st->cc_max_age;
    if (has_max_age) *has_max_age = st->cc_has_max_age;
    return 0;
}

void h2m_mark_dead(h2m_sess_t *s) {
    s->dead = true;
}
