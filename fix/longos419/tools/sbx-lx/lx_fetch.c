/* lx_fetch.c -- LX renderer fetch adapter (Stage 5).
 * Implements the net_async and net_http APIs jsdom calls, as protocol
 * calls to the host (FETCH_REQ/FETCH_RESP). The host owns the real
 * network (net_async engine, cookie jar, HSTS); this file only
 * translates between jsdom's async-engine interface and the
 * socketpair protocol.
 *
 * Protocol (see checkpoint §1.4):
 *   FETCH_REQ  (R->H): u64 tag, u8 kind (0=async, 1=sync XHR),
 *     u32 len + bytes x4 (url, method, headers, body).
 *   FETCH_RESP (H->R): u64 tag, u8 kind (0=headers: i32 status +
 *     headers; 1=chunk: u32 len + bytes; 2=done: i32 status, i32 fail,
 *     u64 delivered, location, headers).
 * The tag is jsdom's tag (ajob slot for fetch/XHR, ES_TAG_BASE+ for
 * EventSource). Jobs are looked up by tag; completions are queued for
 * net_async_take_done. The sink is invoked (single-threaded renderer,
 * no lock needed) as chunks arrive. net_async_pump is a no-op: the
 * main loop's recv drives delivery.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <poll.h>
#include "types.h"
#include "sbx_ipc.h"
#include "net.h"
#include "browser_rend.h"
#include "lx_shim.h"

#define SBX_FD 3
#define LX_FETCH_MAX 32
#define LX_FETCH_HDR_CAP 1024
#define LX_FETCH_LOC_CAP 256
#define LX_FETCH_TX_CAP (SBX_MAX_PAYLOAD + 1024)

typedef struct {
    bool used;
    int tag;
    http_sink_fn sink;
    void *sink_ctx;
    bool headers_done;
    int status;
    char headers[LX_FETCH_HDR_CAP];
    u64 delivered;
    bool done;
    int fail;
    bool async;         /* submitted via net_async_submit_* (counts vs NET_ASYNC_MAX) */
    bool aborted;       /* abort_tag landed: completion queued (fail=2), late frames dropped */
    bool sink_failed;   /* jsdom sink refused a chunk: job must fail */
    char location[LX_FETCH_LOC_CAP];
} lx_fetch_job_t;

static lx_fetch_job_t lx_jobs[LX_FETCH_MAX];
static int lx_fetch_last_status;
static char lx_fetch_last_headers[LX_FETCH_HDR_CAP];
static char lx_fetch_last_location[LX_FETCH_LOC_CAP];
/* sync-XHR wait state: the tag the nested recv loop is waiting for. */
static int lx_sync_wait_tag = -1;
static int lx_sync_status, lx_sync_fail;
static char lx_sync_headers[LX_FETCH_HDR_CAP];
static char lx_sync_location[LX_FETCH_LOC_CAP];
static u64 lx_sync_delivered;
/* Forensic counters (aud_open wedge hunt follow-up): plain increments
 * on the single renderer thread; read by the SYNC-TIMEOUT diagnostic
 * to discriminate done-never-sent (host) vs done-seen-not-captured
 * (sync-wait clobber) vs decoder desync. */
static u64 lx_stat_resp_all;        /* lx_fetch_on_resp calls */
static u64 lx_stat_tag_frames;      /* resp frames for the waited tag */
static u64 lx_stat_done_missed;     /* kind=2 frames not captured while a sync fetch was in flight */
static int lx_stat_done_missed_tag = -1;
static int lx_sync_active;          /* lx_sync_fetch call depth */
/* Bounded sync wait: no-progress (idle) deadline + total backstop.
 * Progress = a resp frame for the waited tag or delivered growth.
 * 30 s idle is 6x the lx_aud_wait_begin 5 s precedent and >10x any
 * observed legitimate inter-chunk gap; 600 s total only bounds a
 * pathological drip-feed. See checkpoint lx-sync-fetch-bounded §2. */
#define LX_SYNC_IDLE_MS 30000
#define LX_SYNC_TOTAL_MS 600000

static lx_fetch_job_t *lx_job_find(int tag) {
    int i;
    for (i = 0; i < LX_FETCH_MAX; i++)
        if (lx_jobs[i].used && lx_jobs[i].tag == tag) return &lx_jobs[i];
    return 0;
}
static lx_fetch_job_t *lx_job_alloc(int tag, http_sink_fn sink, void *sink_ctx) {
    int i;
    if (lx_job_find(tag)) return 0; /* duplicate tag */
    for (i = 0; i < LX_FETCH_MAX; i++) {
        if (lx_jobs[i].used) continue;
        memset(&lx_jobs[i], 0, sizeof(lx_jobs[i]));
        lx_jobs[i].used = true;
        lx_jobs[i].tag = tag;
        lx_jobs[i].sink = sink;
        lx_jobs[i].sink_ctx = sink_ctx;
        return &lx_jobs[i];
    }
    return 0;
}
static void lx_job_free(lx_fetch_job_t *j) { memset(j, 0, sizeof(*j)); }

/* Send one encoded frame to the host. */
static int lx_fetch_send_frame(u32 type, const u8 *pl, u32 plen) {
    static u8 txbuf[LX_FETCH_TX_CAP];
    u32 n = sbx_frame_encode(txbuf, sizeof(txbuf), type, sbx_seq_rh++, pl, plen);
    if (!n) return -1;
    sbx_chan_send_rh(txbuf, n);
    return 0;
}
/* Encode + send a FETCH_REQ. body may be NULL (len 0). */
static int lx_fetch_send_req(int tag, u8 kind, const char *url, const char *method,
                             const char *headers, const u8 *body, u32 body_len) {
    static u8 pl[LX_FETCH_TX_CAP];
    sbx_w_t w;
    u32 ul = url ? (u32)strlen(url) : 0;
    u32 ml = method ? (u32)strlen(method) : 0;
    u32 hl = headers ? (u32)strlen(headers) : 0;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u32(&w, (u32)tag); /* tag is 64-bit on the wire: low, high */
    sbx_w_u32(&w, 0u);
    sbx_w_u8(&w, kind);
    sbx_w_u32(&w, ul); if (ul) sbx_w_bytes(&w, url, ul);
    sbx_w_u32(&w, ml); if (ml) sbx_w_bytes(&w, method, ml);
    sbx_w_u32(&w, hl); if (hl) sbx_w_bytes(&w, headers, hl);
    sbx_w_u32(&w, body_len); if (body_len) sbx_w_bytes(&w, body, body_len);
    if (w.err) return -1;
    return lx_fetch_send_frame(SBX_FETCH_REQ, pl, w.len);
}

/* ---- FETCH_RESP dispatch (called from main.c's dispatch) ---- */
void lx_fetch_on_resp(const u8 *payload, u32 plen) {
    sbx_r_t r;
    u64 tag64;
    u8 kind;
    int tag;
    lx_fetch_job_t *j;
    sbx_r_init(&r, payload, plen);
    { u32 lo = sbx_r_u32(&r), hi = sbx_r_u32(&r); tag64 = ((u64)hi << 32) | lo; }
    kind = sbx_r_u8(&r);
    tag = (int)tag64;
    if (r.err) return;
    lx_stat_resp_all++;
    if (lx_sync_wait_tag >= 0 && tag == lx_sync_wait_tag) lx_stat_tag_frames++;
    /* sync-XHR wait: capture the done frame for the nested reader. */
    if (lx_sync_wait_tag >= 0 && tag == lx_sync_wait_tag && kind == 2) {
        lx_sync_status = (int)sbx_r_u32(&r);
        lx_sync_fail = (int)sbx_r_u32(&r);
        lx_sync_delivered = ((u64)sbx_r_u32(&r) | ((u64)sbx_r_u32(&r) << 32));
        { u32 n = sbx_r_u32(&r); const u8 *b = sbx_r_bytes(&r, n);
          if (!r.err && b && n < sizeof(lx_sync_location)) { memcpy(lx_sync_location, b, n); lx_sync_location[n] = 0; } }
        { u32 n = sbx_r_u32(&r); const u8 *b = sbx_r_bytes(&r, n);
          if (!r.err && b && n < sizeof(lx_sync_headers)) { memcpy(lx_sync_headers, b, n); lx_sync_headers[n] = 0; } }
        /* body chunks for a sync job were already sunk by kind=1. */
        { lx_fetch_job_t *sj = lx_job_find(tag);
          if (sj && sj->sink_failed) lx_sync_fail = 1; }
        lx_sync_wait_tag = -2; /* done marker */
        return;
    }
    /* A done frame that reaches here while a sync fetch is in flight
       was not captured for it (tag mismatch, or the wait tag was
       clobbered by a reentrant sync fetch): count it for forensics. */
    if (kind == 2 && lx_sync_active > 0) {
        lx_stat_done_missed++;
        lx_stat_done_missed_tag = tag;
    }
    j = lx_job_find(tag);
    if (!j) return;
    if (j->aborted) return; /* completion already queued by abort_tag */
    if (kind == 0) { /* headers */
        j->status = (int)sbx_r_u32(&r);
        { u32 n = sbx_r_u32(&r); const u8 *b = sbx_r_bytes(&r, n);
          if (!r.err && b) { u32 c = n < sizeof(j->headers) - 1 ? n : sizeof(j->headers) - 1; memcpy(j->headers, b, c); j->headers[c] = 0; } }
        j->headers_done = true;
    } else if (kind == 1) { /* body chunk -> sink */
        u32 n = sbx_r_u32(&r);
        const u8 *b = sbx_r_bytes(&r, n);
        if (!r.err && b && n) {
            /* Honor the sink's verdict: a refusal (body over the
               renderer's ceiling) dooms the job -- the remaining
               chunks are dropped and the completion reports fail,
               never a silently truncated success. */
            bool ok = true;
            if (j->sink && !j->sink_failed) ok = j->sink(j->sink_ctx, b, n);
            if (!ok) j->sink_failed = true;
            else if (!j->sink_failed) j->delivered += n;
        }
    } else if (kind == 2) { /* done */
        j->status = (int)sbx_r_u32(&r);
        j->fail = (int)sbx_r_u32(&r);
        j->delivered = ((u64)sbx_r_u32(&r) | ((u64)sbx_r_u32(&r) << 32));
        { u32 n = sbx_r_u32(&r); const u8 *b = sbx_r_bytes(&r, n);
          if (!r.err && b && n < sizeof(j->location)) { memcpy(j->location, b, n); j->location[n] = 0; } }
        { u32 n = sbx_r_u32(&r); const u8 *b = sbx_r_bytes(&r, n);
          if (!r.err && b) { u32 c = n < sizeof(j->headers) - 1 ? n : sizeof(j->headers) - 1; memcpy(j->headers, b, c); j->headers[c] = 0; } }
        if (j->sink_failed) j->fail = 1;
        j->headers_done = true;
        j->done = true;
        lx_fetch_last_status = j->status;
        { size_t n = strlen(j->headers); if (n >= sizeof(lx_fetch_last_headers)) n = sizeof(lx_fetch_last_headers) - 1; memcpy(lx_fetch_last_headers, j->headers, n); lx_fetch_last_headers[n] = 0; }
        { size_t n = strlen(j->location); if (n >= sizeof(lx_fetch_last_location)) n = sizeof(lx_fetch_last_location) - 1; memcpy(lx_fetch_last_location, j->location, n); lx_fetch_last_location[n] = 0; }
    }
}

/* ---- net_async_* (renderer side) ---- */
static int lx_async_outstanding(void) {
    /* Kernel parity: net.c counts every used anet record (done ones
       included until take_done) against NET_ASYNC_MAX. Sync-XHR scratch
       jobs share lx_jobs but are not async submits and never counted
       there either (the kernel sync path bypasses net_async). */
    int i, n = 0;
    for (i = 0; i < LX_FETCH_MAX; i++)
        if (lx_jobs[i].used && lx_jobs[i].async) n++;
    return n;
}
int net_async_submit_ex(const char *url, const char *method, const char *body, u32 body_len, const char *extra_headers, http_sink_fn sink, void *sink_ctx, int tag, bool cred_omit, bool stream) {
    lx_fetch_job_t *j;
    (void)cred_omit; (void)stream;
    if (!url || !method || !sink) return -1;
    if (lx_async_outstanding() >= NET_ASYNC_MAX) return -1; /* queue full: jsdom maps -1 to "too many requests", as on the kernel path */
    j = lx_job_alloc(tag, sink, sink_ctx);
    if (!j) return -1;
    j->async = true;
    if (lx_fetch_send_req(tag, 0, url, method, extra_headers, (const u8 *)body, body_len) != 0) {
        lx_job_free(j);
        return -1;
    }
    return 0;
}
int net_async_submit(const char *url, const char *method, const char *body, u32 body_len, const char *extra_headers, http_sink_fn sink, void *sink_ctx, int tag) {
    return net_async_submit_ex(url, method, body, body_len, extra_headers, sink, sink_ctx, tag, false, false);
}
int net_async_submit_mp_ex(const char *url, const char *method, void *mp, const char *extra_headers, http_sink_fn sink, void *sink_ctx, int tag, bool cred_omit) {
    /* Multipart body is pre-built by lx_mp_build (see below); send it
       as a plain body with the multipart content-type header. */
    extern u32 lx_mp_build(void *mp, u8 *out, u32 cap, char *ctype_out, u32 ctype_cap);
    static u8 mbuf[262144];
    char ctype[128];
    u32 n;
    char hdrs[512];
    (void)cred_omit;
    if (!url || !method || !mp || !sink) return -1;
    n = lx_mp_build(mp, mbuf, sizeof(mbuf), ctype, sizeof(ctype));
    if (!n) return -1;
    /* merge the multipart content-type into the extra headers */
    if (extra_headers && *extra_headers)
        snprintf(hdrs, sizeof(hdrs), "%s\r\nContent-Type: %s", extra_headers, ctype);
    else
        snprintf(hdrs, sizeof(hdrs), "Content-Type: %s", ctype);
    if (lx_async_outstanding() >= NET_ASYNC_MAX) return -1;
    { lx_fetch_job_t *j = lx_job_alloc(tag, sink, sink_ctx);
      if (!j) return -1;
      j->async = true;
      if (lx_fetch_send_req(tag, 0, url, method, hdrs, mbuf, n) != 0) { lx_job_free(j); return -1; } }
    return 0;
}
int net_async_submit_mp(const char *url, const char *method, void *mp, const char *extra_headers, http_sink_fn sink, void *sink_ctx, int tag) {
    return net_async_submit_mp_ex(url, method, mp, extra_headers, sink, sink_ctx, tag, false);
}
bool net_async_pending(void) {
    int i;
    for (i = 0; i < LX_FETCH_MAX; i++)
        if (lx_jobs[i].used && !lx_jobs[i].done) return true;
    return false;
}
void net_async_pump(void) { /* delivery is driven by the main recv loop */ }
bool net_async_take_done(int *tag_out, int *status_out, long *delivered_out, int *fail_out, char *location_out, int location_cap, char *headers_out, int headers_cap) {
    int i;
    for (i = 0; i < LX_FETCH_MAX; i++) {
        lx_fetch_job_t *j = &lx_jobs[i];
        if (!j->used || !j->done) continue;
        if (tag_out) *tag_out = j->tag;
        if (status_out) *status_out = j->status;
        if (delivered_out) *delivered_out = (long)j->delivered;
        if (fail_out) *fail_out = j->fail;
        if (location_out && location_cap > 0) {
            size_t n = strlen(j->location);
            if (n >= (size_t)location_cap) n = (size_t)location_cap - 1;
            memcpy(location_out, j->location, n); location_out[n] = 0;
        }
        if (headers_out && headers_cap > 0) {
            size_t n = strlen(j->headers);
            if (n >= (size_t)headers_cap) n = (size_t)headers_cap - 1;
            memcpy(headers_out, j->headers, n); headers_out[n] = 0;
        }
        lx_job_free(j);
        return true;
    }
    return false;
}
bool net_async_query(int tag, bool *headers_done, int *status_out, u64 *delivered_out) {
    lx_fetch_job_t *j = lx_job_find(tag);
    if (!j) return false;
    if (headers_done) *headers_done = j->headers_done;
    if (status_out) *status_out = j->status;
    if (delivered_out) *delivered_out = j->delivered;
    return true;
}
bool net_async_query_headers(int tag, char *out, int cap) {
    lx_fetch_job_t *j = lx_job_find(tag);
    size_t n;
    if (!j || !out || cap <= 0) return false;
    n = strlen(j->headers);
    if (n >= (size_t)cap) n = (size_t)cap - 1;
    memcpy(out, j->headers, n); out[n] = 0;
    return true;
}
bool net_async_is_done(int tag) {
    lx_fetch_job_t *j = lx_job_find(tag);
    return j ? j->done : false;
}
void net_async_abort_tag(int tag) {
    lx_fetch_job_t *j = lx_job_find(tag);
    if (j && !j->done) {
        /* Kernel parity: net.c only marks the record; the engine then
           completes it and take_done hands jsdom a fail=2 completion
           (XHR settles readyState 4 / status 0, aborted fetches reject
           as AbortError). Freeing the job here instead left the XHR
           unsettled forever (o182 A3: readyState stuck at 1). */
        j->aborted = true;
        j->status = 0;
        j->fail = 2;
        j->done = true;
    }
    /* best-effort: tell the host to drop it (a FETCH_REQ kind=4). */
    lx_fetch_send_req(tag, 4, "", "", "", 0, 0);
}
void net_async_cancel_all(void) {
    int i;
    for (i = 0; i < LX_FETCH_MAX; i++)
        if (lx_jobs[i].used) lx_job_free(&lx_jobs[i]);
}
int net_http_last_status(void) { return lx_fetch_last_status; }
const char *net_http_last_location(void) { return lx_fetch_last_location; }
const char *net_http_last_charset(void) { return ""; }
const char *net_http_last_headers(void) { return lx_fetch_last_headers; }
long net_http_cache_lookup(const char *url, u8 *out, u32 cap) {
    (void)url; (void)out; (void)cap; return -1; /* no renderer-side cache */
}

/* ---- sync XHR / sync GET (blocking, nested recv) ---- */
/* The nested reader uses its own decoder so the main loop's decoder
 * state is untouched. Non-matching frames are dispatched normally
 * (lx_rend_dispatch, exposed by main_full.c); the awaited FETCH_RESP
 * done frame is captured by lx_fetch_on_resp (sync-wait path). */
extern void lx_rend_dispatch(sbx_dec_t *d);
static long lx_sync_fetch(const char *url, const char *method, const u8 *body, u32 body_len,
                          const char *extra_headers, http_sink_fn sink, void *sink_ctx, int tag) {
    static u8 rxbuf[8192];
    static u8 paybuf[SBX_MAX_PAYLOAD + 1024];
    sbx_dec_t dec;
    long got = -1;
    if (!url || !method) return -1;
    /* a scratch job so kind=1 chunks reach the sink */
    { lx_fetch_job_t *j = lx_job_alloc(tag, sink, sink_ctx);
      if (!j) return -1; }
    lx_sync_wait_tag = tag;
    lx_sync_status = 0; lx_sync_fail = 1; lx_sync_delivered = 0;
    lx_sync_headers[0] = 0; lx_sync_location[0] = 0;
    lx_sync_active++;
    if (lx_fetch_send_req(tag, 1, url, method, extra_headers, body, body_len) != 0) {
        lx_fetch_job_t *j = lx_job_find(tag); if (j) lx_job_free(j);
        lx_sync_wait_tag = -1;
        lx_sync_active--;
        return -1;
    }
    sbx_dec_init(&dec, paybuf, sizeof(paybuf));
    /* Bounded wait (was: blocking recv with no deadline -- a done
     * frame that never lands wedged the renderer main thread for
     * good; aud_open hunt 2026-11-27). Poll in 100 ms slices like
     * lx_aud_wait_begin; progress (a resp frame for our tag, or
     * delivered growth) resets the idle clock. On timeout the fetch
     * fails through the normal epilogue (lx_sync_fail stays 1) and a
     * SYNC-TIMEOUT line carries the forensic counters. */
    {
        u64 frames0 = lx_stat_tag_frames;
        u64 miss0 = lx_stat_done_missed;
        u64 prog_frames = lx_stat_tag_frames;
        u64 prog_delivered = 0;
        long idle_ms = 0, total_ms = 0;
        int dec_err = 0;
        int timed_out = 0;
        int eof_seen = 0;
        while (lx_sync_wait_tag != -2) {
            struct pollfd pfd;
            int pr;
            pfd.fd = SBX_FD; pfd.events = POLLIN; pfd.revents = 0;
            pr = poll(&pfd, 1, 100);
            if (pr == 0) {
                idle_ms += 100; total_ms += 100;
                if (idle_ms >= LX_SYNC_IDLE_MS || total_ms >= LX_SYNC_TOTAL_MS) { timed_out = 1; break; }
                continue;
            }
            if (pr < 0) { if (errno == EINTR) continue; break; }
            {
                ssize_t n = recv(SBX_FD, rxbuf, sizeof(rxbuf), 0);
                u32 off = 0;
                if (n == 0) { eof_seen = 1; break; } /* EOF */
                if (n < 0) { if (errno == EINTR) continue; break; }
                while (off < (u32)n) {
                    u32 consumed = 0;
                    int rc = sbx_dec_feed(&dec, rxbuf + off, (u32)n - off, &consumed);
                    off += consumed;
                    if (rc == 1) {
                        if (dec.type == SBX_FETCH_RESP) lx_fetch_on_resp(dec.payload, dec.plen);
                        else lx_rend_dispatch(&dec);
                        sbx_dec_reset(&dec);
                        if (lx_sync_wait_tag == -2) break;
                    } else if (rc < 0) {
                        dec_err++;
                        sbx_dec_reset(&dec);
                        break;
                    } else break;
                }
            }
            { lx_fetch_job_t *pj = lx_job_find(tag);
              u64 dnow = pj ? pj->delivered : prog_delivered;
              if (lx_stat_tag_frames != prog_frames || dnow != prog_delivered) {
                  prog_frames = lx_stat_tag_frames;
                  prog_delivered = dnow;
                  idle_ms = 0;
              } }
        }
        if (lx_sync_wait_tag != -2 && !eof_seen) {
            /* Abandoned wait (timeout or channel error): the host
             * job is still alive, and its late done frame would be
             * captured by the NEXT sync fetch reusing this tag
             * (o223 bootA: a timed-out stall fetch's fail-done
             * poisoned the following page's good fetch). Tell the
             * host to drop the job (kind=4: the host frees the
             * session slot and never sends that done), then drain
             * briefly to consume a done already in flight. */
            int drained = 0;
            long drain_ms = 0;
            u64 miss1 = lx_stat_done_missed;
            lx_fetch_send_req(tag, 4, "", "", "", 0, 0);
            while (drain_ms < 1000) {
                struct pollfd pfd;
                int pr;
                if (lx_sync_wait_tag == -2) { drained = 1; break; }
                if (lx_stat_done_missed != miss1 && lx_stat_done_missed_tag == tag) { drained = 1; break; }
                { lx_fetch_job_t *dj = lx_job_find(tag); if (dj && dj->done) { drained = 1; break; } }
                pfd.fd = SBX_FD; pfd.events = POLLIN; pfd.revents = 0;
                pr = poll(&pfd, 1, 100);
                if (pr == 0) { drain_ms += 100; continue; }
                if (pr < 0) { if (errno == EINTR) continue; break; }
                {
                    ssize_t n = recv(SBX_FD, rxbuf, sizeof(rxbuf), 0);
                    u32 off = 0;
                    if (n == 0) break; /* EOF */
                    if (n < 0) { if (errno == EINTR) continue; break; }
                    while (off < (u32)n) {
                        u32 consumed = 0;
                        int rc = sbx_dec_feed(&dec, rxbuf + off, (u32)n - off, &consumed);
                        off += consumed;
                        if (rc == 1) {
                            if (dec.type == SBX_FETCH_RESP) lx_fetch_on_resp(dec.payload, dec.plen);
                            else lx_rend_dispatch(&dec);
                            sbx_dec_reset(&dec);
                        } else if (rc < 0) {
                            dec_err++;
                            sbx_dec_reset(&dec);
                            break;
                        } else break;
                    }
                }
            }
            if (timed_out) {
                lx_fetch_job_t *tj = lx_job_find(tag);
                printf("[LXFETCH] SYNC-TIMEOUT tag=%d got=%llu idle_ms=%ld total_ms=%ld wait=%d resp_all=%llu tag_frames=%llu done_missed=%llu missed_tag=%d dec_err=%d drained=%d\n",
                       tag, tj ? (unsigned long long)tj->delivered : 0ULL,
                       idle_ms, total_ms, lx_sync_wait_tag,
                       (unsigned long long)lx_stat_resp_all,
                       (unsigned long long)(lx_stat_tag_frames - frames0),
                       (unsigned long long)(lx_stat_done_missed - miss0),
                       lx_stat_done_missed_tag, dec_err, drained);
                fflush(stdout);
            }
        }
    }
    { lx_fetch_job_t *j = lx_job_find(tag);
      if (j) { got = lx_sync_fail ? -1 : (long)j->delivered; lx_job_free(j); } }
    lx_sync_wait_tag = -1;
    lx_fetch_last_status = lx_sync_status;
    { size_t n = strlen(lx_sync_headers); if (n >= sizeof(lx_fetch_last_headers)) n = sizeof(lx_fetch_last_headers) - 1; memcpy(lx_fetch_last_headers, lx_sync_headers, n); lx_fetch_last_headers[n] = 0; }
    { size_t n = strlen(lx_sync_location); if (n >= sizeof(lx_fetch_last_location)) n = sizeof(lx_fetch_last_location) - 1; memcpy(lx_fetch_last_location, lx_sync_location, n); lx_fetch_last_location[n] = 0; }
    lx_sync_active--;
    return got;
}
long net_http_xhr_cb(const char *url, const char *method, const char *body, u32 body_len, const char *extra_headers, http_sink_fn sink, void *ctx) {
    /* tag: use a dedicated sync tag outside the ajob range. */
    return lx_sync_fetch(url, method, (const u8 *)body, body_len, extra_headers, sink, ctx, 1000);
}
long net_http_mp_cb(const char *url, const char *method, void *mp, const char *extra_headers, http_sink_fn sink, void *ctx) {
    extern u32 lx_mp_build(void *mp, u8 *out, u32 cap, char *ctype_out, u32 ctype_cap);
    static u8 mbuf[262144];
    char ctype[128];
    u32 n;
    char hdrs[512];
    if (!url || !method || !mp) return -1;
    n = lx_mp_build(mp, mbuf, sizeof(mbuf), ctype, sizeof(ctype));
    if (!n) return -1;
    if (extra_headers && *extra_headers)
        snprintf(hdrs, sizeof(hdrs), "%s\r\nContent-Type: %s", extra_headers, ctype);
    else
        snprintf(hdrs, sizeof(hdrs), "Content-Type: %s", ctype);
    return lx_sync_fetch(url, method, mbuf, n, hdrs, sink, ctx, 1001);
}
long net_http_get_cb_nc(const char *url, http_sink_fn sink, void *ctx) {
    return lx_sync_fetch(url, "GET", 0, 0, 0, sink, ctx, 1002);
}
long net_https_get(const char *url, char *out, u64 cap) {
    /* sync GET into a flat buffer via a collecting sink. */
    typedef struct { char *out; u64 cap; u64 len; } cap_t;
    static cap_t c;
    /* local sink: append to c.out */
    extern bool lx_cap_sink(void *ctx, const u8 *data, u32 n);
    c.out = out; c.cap = cap; c.len = 0;
    { long r = lx_sync_fetch(url, "GET", 0, 0, 0, lx_cap_sink, &c, 1003);
      if (r < 0) return -1;
      return (long)c.len; }
}
long net_h2c_get(const char *url, char *out, u64 cap) {
    return net_https_get(url, out, cap); /* host decides h2 vs h1 */
}
int net_h2_multi_fetch(const char **urls, int n) {
    (void)urls; (void)n; return -1; /* batch h2 not proxied in Stage 5 */
}
bool lx_cap_sink(void *ctx, const u8 *data, u32 n) {
    typedef struct { char *out; u64 cap; u64 len; } cap_t;
    cap_t *c = (cap_t *)ctx;
    u64 room;
    if (!c || !c->out) return false;
    room = c->cap > c->len ? c->cap - c->len : 0;
    if ((u64)n > room) return false;
    memcpy(c->out + c->len, data, n);
    c->len += n;
    return true;
}

/* ---- multipart builder (net_mp_*) ---- */
typedef struct lx_mp_part {
    char name[64];
    char filename[128];
    char type[64];
    const u8 *data;
    u32 len;
    bool is_file; /* data is a path to read (add_file) */
    struct lx_mp_part *next;
} lx_mp_part_t;
typedef struct {
    char boundary[64];
    lx_mp_part_t *parts;
    u32 total; /* precomputed body length */
} lx_mp_t;
static u32 lx_mp_seq;
void *net_mp_new(void) {
    lx_mp_t *h = (lx_mp_t *)malloc(sizeof(lx_mp_t));
    u64 t;
    u32 x;
    int i, o;
    static const char *hx = "0123456789ABCDEF";
    char b[64];
    if (!h) return 0;
    memset(h, 0, sizeof(*h));
    lx_mp_seq++;
    t = (u64)sched_ticks_count();
    x = (u32)t ^ (u32)(t >> 32) ^ (lx_mp_seq * 2654435761u);
    strcpy(b, "----AlexOSFormBoundary");
    o = (int)strlen(b);
    for (i = 7; i >= 0; i--) b[o++] = hx[(x >> (i * 4)) & 15];
    b[o] = 0;
    strcpy(h->boundary, b);
    h->total = 2 + (u32)strlen(h->boundary) + 2 + 2; /* closing line */
    return h;
}
void net_mp_free(void *vh) {
    lx_mp_t *h = (lx_mp_t *)vh;
    lx_mp_part_t *p, *nx;
    if (!h) return;
    for (p = h->parts; p; p = nx) { nx = p->next; free(p); }
    free(h);
}
static bool lx_mp_add(lx_mp_t *h, const char *name, const char *filename, const char *type, const u8 *data, u32 len, bool is_file) {
    lx_mp_part_t *p = (lx_mp_part_t *)malloc(sizeof(lx_mp_part_t));
    u32 bl = (u32)strlen(h->boundary);
    u32 hdr = 0;
    if (!h || !p || !name) { free(p); return false; }
    memset(p, 0, sizeof(*p));
    { size_t n = strlen(name); if (n >= sizeof(p->name)) n = sizeof(p->name) - 1; memcpy(p->name, name, n); }
    if (filename) { size_t n = strlen(filename); if (n >= sizeof(p->filename)) n = sizeof(p->filename) - 1; memcpy(p->filename, filename, n); }
    if (type) { size_t n = strlen(type); if (n >= sizeof(p->type)) n = sizeof(p->type) - 1; memcpy(p->type, type, n); }
    p->data = data; p->len = len; p->is_file = is_file;
    /* header: --boundary\r\n Content-Disposition: form-data; name=".." [; filename=".."]\r\n [Content-Type: .. \r\n] \r\n */
    hdr = 2 + bl + 2;
    hdr += 38 + (u32)strlen(p->name) + 2; /* Content-Disposition: form-data; name="x"\r\n (approx incl quotes) */
    if (filename) hdr += 12 + (u32)strlen(p->filename) + 2;
    if (type && *type) hdr += 14 + (u32)strlen(p->type) + 2;
    hdr += 2; /* blank line */
    h->total += hdr + len + 2;
    p->next = 0;
    if (!h->parts) h->parts = p;
    else { lx_mp_part_t *q = h->parts; while (q->next) q = q->next; q->next = p; }
    return true;
}
bool net_mp_add_text(void *vh, const char *name, const char *value) {
    if (!vh || !name || !value) return false;
    return lx_mp_add((lx_mp_t *)vh, name, 0, 0, (const u8 *)value, (u32)strlen(value), false);
}
bool net_mp_add_file(void *vh, const char *name, const char *path) {
    if (!vh || !name || !path) return false;
    /* data = the path; lx_mp_build reads it (POSIX) at build time. */
    return lx_mp_add((lx_mp_t *)vh, name, path, "application/octet-stream", (const u8 *)path, 0, true);
}
bool net_mp_add_blob(void *vh, const char *name, const void *data, u32 len, const char *filename, const char *type) {
    if (!vh || !name || !data) return false;
    return lx_mp_add((lx_mp_t *)vh, name, filename, type, (const u8 *)data, len, false);
}
/* Format the multipart body into out (cap). Returns length, or 0. */
u32 lx_mp_build(void *vh, u8 *out, u32 cap, char *ctype_out, u32 ctype_cap) {
    lx_mp_t *h = (lx_mp_t *)vh;
    lx_mp_part_t *p;
    u32 o = 0;
    if (!h || !out) return 0;
    if (ctype_out && ctype_cap) snprintf(ctype_out, ctype_cap, "multipart/form-data; boundary=%s", h->boundary);
    for (p = h->parts; p; p = p->next) {
        int w;
        /* --boundary\r\n */
        w = snprintf((char *)out + o, cap - o, "--%s\r\n", h->boundary); if (w < 0 || (u32)w >= cap - o) return 0; o += (u32)w;
        if (p->filename[0])
            w = snprintf((char *)out + o, cap - o, "Content-Disposition: form-data; name=\"%s\"; filename=\"%s\"\r\n", p->name, p->filename);
        else
            w = snprintf((char *)out + o, cap - o, "Content-Disposition: form-data; name=\"%s\"\r\n", p->name);
        if (w < 0 || (u32)w >= cap - o) return 0; o += (u32)w;
        if (p->type[0]) {
            w = snprintf((char *)out + o, cap - o, "Content-Type: %s\r\n", p->type);
            if (w < 0 || (u32)w >= cap - o) return 0; o += (u32)w;
        }
        w = snprintf((char *)out + o, cap - o, "\r\n"); if (w < 0 || (u32)w >= cap - o) return 0; o += (u32)w;
        if (p->is_file) {
            /* read the file (POSIX) and append */
            int fd = open((const char *)p->data, O_RDONLY);
            u8 buf[8192];
            if (fd < 0) return 0;
            for (;;) {
                ssize_t r = read(fd, buf, sizeof(buf));
                if (r > 0) { if (o + (u32)r > cap) { close(fd); return 0; } memcpy(out + o, buf, (size_t)r); o += (u32)r; continue; }
                if (r < 0 && errno == EINTR) continue;
                break;
            }
            close(fd);
        } else {
            if (o + p->len > cap) return 0;
            memcpy(out + o, p->data, p->len); o += p->len;
        }
        w = snprintf((char *)out + o, cap - o, "\r\n"); if (w < 0 || (u32)w >= cap - o) return 0; o += (u32)w;
    }
    { int w = snprintf((char *)out + o, cap - o, "--%s--\r\n", h->boundary);
      if (w < 0 || (u32)w >= cap - o) return 0; o += (u32)w; }
    return o;
}

/* ---- document.cookie (Stage 5) ----
 * Reads come from the per-page cache (sbx_cookie_cache, filled from
 * the DOC trailing field). Writes send COOKIE_SET to the host (which
 * owns the jar) and merge into the local cache so later reads on the
 * same page see the new value. */
u32 net_cookie_document(const char *host, const char *path, bool is_secure, char *out, u32 cap) {
    size_t n;
    (void)host; (void)path; (void)is_secure; /* cache is per-current-page */
    if (!out || cap == 0) return 0;
    n = strlen(sbx_cookie_cache);
    if (n >= cap) n = cap - 1;
    memcpy(out, sbx_cookie_cache, n);
    out[n] = 0;
    return (u32)n;
}
static void lx_cookie_cache_merge(const char *str) {
    /* str is "name=value[; attrs...]". Replace or append name=value
       in sbx_cookie_cache ("n1=v1; n2=v2"). Empty value deletes. */
    const char *eq = strchr(str, '=');
    const char *semi;
    size_t nlen, vlen;
    char name[128];
    char *dst;
    if (!eq || eq == str) return;
    nlen = (size_t)(eq - str);
    if (nlen >= sizeof(name)) return;
    memcpy(name, str, nlen); name[nlen] = 0;
    semi = strchr(eq + 1, ';');
    vlen = semi ? (size_t)(semi - (eq + 1)) : strlen(eq + 1);
    /* find "name=" in the cache */
    dst = sbx_cookie_cache;
    for (;;) {
        char *hit = strstr(dst, name);
        size_t hlen;
        if (!hit) break;
        /* must be at a cookie boundary: start or after "; " */
        if (hit != sbx_cookie_cache && !(hit[-1] == ' ' && hit[-2] == ';')) { dst = hit + 1; continue; }
        if (hit[nlen] != '=') { dst = hit + 1; continue; }
        /* replace the value in place */
        { char *val = hit + nlen + 1;
          char *end = strchr(val, ';');
          size_t old_vlen = end ? (size_t)(end - val) : strlen(val);
          size_t tail_len = strlen(val + old_vlen);
          if (vlen == 0) {
              /* delete: remove "name=value" plus a following "; " */
              char *after = val + old_vlen;
              if (after[0] == ';' && after[1] == ' ') after += 2;
              else if (hit != sbx_cookie_cache && hit[-2] == ';' && hit[-1] == ' ') { hit -= 2; }
              memmove(hit, after, strlen(after) + 1);
          } else if (vlen <= old_vlen) {
              memcpy(val, eq + 1, vlen);
              memmove(val + vlen, val + old_vlen, tail_len + 1);
          } else {
              size_t need = strlen(sbx_cookie_cache) + (vlen - old_vlen);
              if (need >= sizeof(sbx_cookie_cache)) return;
              memmove(val + vlen, val + old_vlen, tail_len + 1);
              memcpy(val, eq + 1, vlen);
          }
          (void)hlen;
          return; }
    }
    /* not found: append */
    if (vlen == 0) return;
    { size_t cur = strlen(sbx_cookie_cache);
      size_t need = cur + (cur ? 2 : 0) + nlen + 1 + vlen;
      if (need >= sizeof(sbx_cookie_cache)) return;
      if (cur) { strcat(sbx_cookie_cache, "; "); cur += 2; }
      memcpy(sbx_cookie_cache + cur, name, nlen); cur += nlen;
      sbx_cookie_cache[cur++] = '=';
      memcpy(sbx_cookie_cache + cur, eq + 1, vlen); cur += vlen;
      sbx_cookie_cache[cur] = 0; }
}
bool net_cookie_set_js(const char *host, const char *path, bool is_secure, const char *str) {
    static u8 pl[2048];
    sbx_w_t w;
    u32 hl, pln, cl;
    if (!host || !path || !str) return false;
    hl = (u32)strlen(host);
    pln = (u32)strlen(path);
    cl = (u32)strlen(str);
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u32(&w, hl); if (hl) sbx_w_bytes(&w, host, hl);
    sbx_w_u32(&w, pln); if (pln) sbx_w_bytes(&w, path, pln);
    sbx_w_u8(&w, is_secure ? 1 : 0);
    sbx_w_u32(&w, cl); if (cl) sbx_w_bytes(&w, str, cl);
    if (w.err) return false;
    if (lx_fetch_send_frame(SBX_COOKIE_SET, pl, w.len) != 0) return false;
    lx_cookie_cache_merge(str);
    return true;
}

/* ---- WebSocket (Stage 5) ----
 * submit/send go out as FETCH_REQ kind=2 (open: url+protocols) and
 * kind=3 (send: body = [opcode][message]); close goes out as
 * WS_CLOSE. Incoming WS_EVENT frames are queued; net_ws_take_event
 * hands them out one at a time (data is malloc'd, jsdom kfree()s it).
 * The host owns the real socket; this side only translates. */
#define LX_WS_MAX 4
#define LX_WS_EVQ 16
typedef struct {
    bool used;
    int tag;
    char protocol[64];
} lx_ws_t;
typedef struct {
    bool used;
    int tag, type, opcode, code;
    u8 *data;
    u32 len;
    char reason[64];
} lx_ws_ev_t;
static lx_ws_t lx_ws_tab[LX_WS_MAX];
static lx_ws_ev_t lx_ws_evq[LX_WS_EVQ];
static int lx_ws_ev_head, lx_ws_ev_tail, lx_ws_ev_n;

static lx_ws_t *lx_ws_find(int tag) {
    int i;
    for (i = 0; i < LX_WS_MAX; i++)
        if (lx_ws_tab[i].used && lx_ws_tab[i].tag == tag) return &lx_ws_tab[i];
    return 0;
}
void lx_ws_on_event(const u8 *payload, u32 plen) {
    sbx_r_t r;
    u64 tag64;
    int tag, type, opcode, code;
    u32 rlen, dlen;
    const u8 *rb, *db;
    lx_ws_ev_t *e;
    lx_ws_t *w;
    sbx_r_init(&r, payload, plen);
    { u32 lo = sbx_r_u32(&r), hi = sbx_r_u32(&r); tag64 = ((u64)hi << 32) | lo; }
    type = sbx_r_u8(&r);
    opcode = sbx_r_u8(&r);
    code = (int)sbx_r_u32(&r);
    rlen = sbx_r_u32(&r); rb = sbx_r_bytes(&r, rlen);
    dlen = sbx_r_u32(&r); db = sbx_r_bytes(&r, dlen);
    if (r.err || !rb || !db) return;
    tag = (int)tag64;
    if (lx_ws_ev_n >= LX_WS_EVQ) return; /* drop when full */
    e = &lx_ws_evq[lx_ws_ev_tail];
    memset(e, 0, sizeof(*e));
    e->used = true;
    e->tag = tag; e->type = type; e->opcode = opcode; e->code = code;
    if (rlen >= sizeof(e->reason)) rlen = sizeof(e->reason) - 1;
    memcpy(e->reason, rb, rlen);
    if (dlen) {
        e->data = (u8 *)malloc(dlen);
        if (!e->data) return;
        memcpy(e->data, db, dlen);
        e->len = dlen;
    }
    lx_ws_ev_tail = (lx_ws_ev_tail + 1) % LX_WS_EVQ;
    lx_ws_ev_n++;
    /* capture the negotiated subprotocol on OPEN (the host puts it in
       the reason field for OPEN events). */
    if (type == WS_EV_OPEN) {
        w = lx_ws_find(tag);
        if (w) { size_t n = strlen(e->reason); if (n >= sizeof(w->protocol)) n = sizeof(w->protocol) - 1; memcpy(w->protocol, e->reason, n); w->protocol[n] = 0; }
    }
}
int net_ws_submit(const char *url, int tag, const char *protocols) {
    lx_ws_t *w;
    int i;
    if (!url) return -1;
    if (lx_ws_find(tag)) return -1;
    for (i = 0; i < LX_WS_MAX; i++) if (!lx_ws_tab[i].used) break;
    if (i >= LX_WS_MAX) return -1;
    memset(&lx_ws_tab[i], 0, sizeof(lx_ws_tab[i]));
    lx_ws_tab[i].used = true;
    lx_ws_tab[i].tag = tag;
    w = &lx_ws_tab[i];
    (void)w;
    if (lx_fetch_send_req(tag, 2, url, "", protocols ? protocols : "", 0, 0) != 0) {
        memset(&lx_ws_tab[i], 0, sizeof(lx_ws_tab[i]));
        return -1;
    }
    return 0;
}
int net_ws_get_protocol(int tag, char *out, u32 cap) {
    lx_ws_t *w = lx_ws_find(tag);
    size_t n;
    if (!w || !out || cap == 0) return -1;
    n = strlen(w->protocol);
    if (n >= cap) n = cap - 1;
    memcpy(out, w->protocol, n); out[n] = 0;
    return 0;
}
int net_ws_send(int tag, const u8 *data, u32 len, int opcode) {
    static u8 buf[262144 + 1];
    if (!lx_ws_find(tag)) return -1;
    if (len > sizeof(buf) - 1) return -1;
    buf[0] = (u8)opcode;
    if (len) memcpy(buf + 1, data, len);
    if (lx_fetch_send_req(tag, 3, "", "", "", buf, len + 1) != 0) return -1;
    return 0;
}
int net_ws_close(int tag, u16 code, const char *reason) {
    static u8 pl[256];
    sbx_w_t w;
    u32 rl = reason ? (u32)strlen(reason) : 0;
    if (!lx_ws_find(tag)) return -1;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u32(&w, (u32)tag);
    sbx_w_u32(&w, 0u);
    sbx_w_u16(&w, code);
    sbx_w_u32(&w, rl);
    if (rl) sbx_w_bytes(&w, reason, rl);
    if (w.err) return -1;
    if (lx_fetch_send_frame(SBX_WS_CLOSE, pl, w.len) != 0) return -1;
    return 0;
}
void net_ws_abort_tag(int tag) {
    lx_ws_t *w = lx_ws_find(tag);
    if (w) memset(w, 0, sizeof(*w));
    net_ws_close(tag, 1006, "");
}
void net_ws_close_all(void) {
    int i;
    for (i = 0; i < LX_WS_MAX; i++) {
        if (lx_ws_tab[i].used) net_ws_close(lx_ws_tab[i].tag, 1000, "");
        memset(&lx_ws_tab[i], 0, sizeof(lx_ws_tab[i]));
    }
    lx_ws_ev_head = lx_ws_ev_tail = lx_ws_ev_n = 0;
}
bool net_ws_take_event(int *tag_out, int *type_out, int *opcode_out, u8 **data_out, u32 *len_out, int *code_out, char *reason_out, u32 reason_cap) {
    lx_ws_ev_t *e;
    if (lx_ws_ev_n <= 0) return false;
    e = &lx_ws_evq[lx_ws_ev_head];
    if (tag_out) *tag_out = e->tag;
    if (type_out) *type_out = e->type;
    if (opcode_out) *opcode_out = e->opcode;
    if (data_out) *data_out = e->data;
    if (len_out) *len_out = e->len;
    if (code_out) *code_out = e->code;
    if (reason_out && reason_cap > 0) {
        size_t n = strlen(e->reason);
        if (n >= (size_t)reason_cap) n = (size_t)reason_cap - 1;
        memcpy(reason_out, e->reason, n); reason_out[n] = 0;
    }
    memset(e, 0, sizeof(*e));
    lx_ws_ev_head = (lx_ws_ev_head + 1) % LX_WS_EVQ;
    lx_ws_ev_n--;
    return true;
}
bool net_ws_pending(void) {
    int i;
    if (lx_ws_ev_n > 0) return true;
    for (i = 0; i < LX_WS_MAX; i++) if (lx_ws_tab[i].used) return true;
    return false;
}
u32 net_ws_buffered(int tag) { (void)tag; return 0; }
void net_ws_pump(void) { /* delivery is driven by the main recv loop */ }
