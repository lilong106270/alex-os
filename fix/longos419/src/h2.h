/* h2.h - HTTP/2 frame layer (RFC 7540) for o210, transport-agnostic.
 * The caller supplies send/recv_some over a connected byte stream
 * (plain TCP for h2c, TLS records for h2). Single stream only: one
 * GET, stream 1, synchronous - connection reuse / multiplexing is
 * o211. GOAWAY before the response completes returns H2_GOAWAY so
 * the caller can downgrade to HTTP/1.1. */
#ifndef LONGOS_H2_H
#define LONGOS_H2_H
#include "types.h"
#include "hpack.h"

typedef struct {
    /* send: 0 ok, <0 error. recv_some: >0 bytes read, 0 nothing yet,
     * <0 error/closed. recv_some must return promptly (bounded wait)
     * so h2_get can enforce its own deadlines. */
    int (*send)(void *ctx, const u8 *data, u32 len);
    int (*recv_some)(void *ctx, u8 *out, u32 cap);
    void *ctx;
} h2_io_t;

#define H2_OK 0
#define H2_ERR (-1)
#define H2_GOAWAY (-2)

/* Fetch one resource. On H2_OK, *outlen bytes of body are in out and
 * *status is the :status value. Body is capped at cap; overlong bodies
 * fail honestly (H2_ERR). */
int h2_get(h2_io_t *io, const char *method, const char *scheme,
           const char *path, const char *authority,
           u8 *out, u32 cap, u32 *outlen, int *status);

/* o211: multiplexed session (RFC 7540 multi-stream) on the o210 frame
 * layer. One connection, up to H2M_MAX_STREAMS concurrent streams;
 * per-stream bodies land in caller-owned buffers (regular streams) or
 * a session kmalloc buffer (pushed streams, freed after the push
 * callback). Priority is expressed on HEADERS (PRIORITY flag + weight
 * by resource class). PUSH_PROMISE registers promised (server-initiated,
 * even-id) streams; a completed pushed body is delivered through
 * on_push_complete (the net layer stores it in the HTTP cache).
 * The session holds no locks: the caller drives it synchronously from
 * one thread, exactly like h2_get. */
#define H2M_MAX_STREAMS 8
#define H2M_URL_CAP 384
#define H2M_PUSH_CAP 65536

/* Priority classes (o211): 0 CSS, 1 JS, 2 image, 3 other. */
#define H2M_CLS_CSS 0
#define H2M_CLS_JS 1
#define H2M_CLS_IMG 2
#define H2M_CLS_OTHER 3

typedef struct {
    u32 id;             /* 0 = slot free */
    u8 *out; u32 cap, len;
    int status;         /* :status, 0 = headers not seen */
    bool headers_done, done, failed, is_push, push_buf_owned;
    u64 done_tick;
    char url[H2M_URL_CAP];
    u32 weight;
    u8 cls;
    u32 cc_max_age;         /* cache-control max-age from HEADERS */
    bool cc_has_max_age;    /* false: no max-age (or no-store) */
} h2m_stream_t;

typedef struct h2m_sess h2m_sess_t;
struct h2m_sess {
    h2_io_t io;
    hpack_dec_t dec;
    u32 next_id;        /* next client stream id (odd) */
    u32 peer_max_conc;  /* peer SETTINGS MAX_CONCURRENT_STREAMS */
    u32 open_count;
    bool goaway, settings_seen, dead;
    h2m_stream_t streams[H2M_MAX_STREAMS];
    void (*on_push_complete)(void *ctx, const char *url,
                             const u8 *body, u32 len, int status,
                             u32 max_age, bool has_max_age);
    void *push_ctx;
    u64 deadline;
    /* Header-block reassembly (HEADERS/PUSH_PROMISE + CONTINUATION). */
    bool hb_active, hb_is_push;
    u32 hb_stream, hb_len;
    u32 hb_promised;        /* promised stream id for a PUSH_PROMISE block */
};

/* Send the connection preface + empty SETTINGS; read until the peer
 * SETTINGS arrives (ACK it, record MAX_CONCURRENT_STREAMS). Returns
 * 0 or -1. */
int h2m_open(h2m_sess_t *s, h2_io_t *io, u64 deadline_ticks);
/* Open one stream: send HEADERS (END_HEADERS, PRIORITY flag + weight
 * by class; END_STREAM set: GET has no body). Returns 0 with *stream_id,
 * -1 on error, -2 when the peer concurrent-stream limit is hit (drive
 * an open stream to completion, then retry). */
int h2m_request(h2m_sess_t *s, const char *method, const char *scheme,
                const char *path, const char *authority, u8 cls,
                u8 *out, u32 cap, u32 *stream_id);
/* Drive the frame loop until the target stream completes (0), fails
 * (-1: RST / protocol error / GOAWAY with nothing left), or the
 * session deadline passes (-2). Frames for other streams are demuxed
 * into their buffers meanwhile; pushed streams complete through
 * on_push_complete. */
int h2m_drive(h2m_sess_t *s, u32 target_id);
/* Read back a stream's state. Returns 0 done, 1 still open, -1 failed
 * or no such stream. */
int h2m_stream_state(h2m_sess_t *s, u32 id, u32 *len, int *status);
/* Free a stream slot after the caller has consumed its body (also
 * frees a pushed stream's kmalloc buffer). */
void h2m_release(h2m_sess_t *s, u32 id);
/* Read a stream's parsed cache-control (0 ok, -1 no such stream).
 * max_age is valid only when *has_max_age is true. */
int h2m_stream_cc(h2m_sess_t *s, u32 id, u32 *max_age, bool *has_max_age);
/* Mark the session dead (transport gone); the caller closes the
 * transport itself. */
void h2m_mark_dead(h2m_sess_t *s);

#endif
