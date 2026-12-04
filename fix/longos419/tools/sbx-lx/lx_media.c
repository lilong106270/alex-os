/* lx_media.c -- LX renderer media adapter (Stage 5).
 * Implements the net_media_* APIs the renderer-side video slots call
 * (browser_rend.c), as protocol calls to the host (MEDIA_CMD /
 * MEDIA_STATE). The host owns the real MJPEG engine (net.c med_tab);
 * this file only translates between jsdom's video interface and the
 * socketpair protocol.
 *
 * The renderer never decodes: frame_peek always returns false and
 * frame_done is a no-op (the host decodes and composites fronts over
 * the PRESENT video rects). Stats (bytes/frames/total) are cached
 * from MEDIA_STATE frames the host pushes each beat; the event queue
 * feeds vid_pump_settle via net_media_take_event. The nominal clock
 * is the engine's parsed-frame count: 1 frame = 1 s, noted into the
 * video slot as v->seq (browser_vid_note_frames). The decoded frame
 * size rides MEDIA_STATE as fw/fh and lands in the slot's natural
 * size (browser_vid_note_dims) for videoWidth/videoHeight. The engine's
 * counters are cumulative across seeks, so seq stays monotonic and
 * the seek_base/seek_seq arithmetic in browser_vid_seek holds.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include "types.h"
#include "sbx_ipc.h"
#include "net.h"
#include "browser_rend.h"
#include "lx_shim.h"
#include "lx_media.h"

#define LX_MED_MAX 4
#define LX_MED_EVQ 16
#define LX_MED_TX_CAP (SBX_MAX_PAYLOAD + 1024)

typedef struct {
    bool used;
    u32 rtag;
    u64 bytes;
    u32 frames;
    u64 total;
    bool paused, ended, error;
} lx_med_job_t;

typedef struct { u32 rtag; u8 ev; } lx_med_ev_t;

static lx_med_job_t lx_med_jobs[LX_MED_MAX];
static lx_med_ev_t lx_med_evq[LX_MED_EVQ];
static int lx_med_ev_head = 0, lx_med_ev_tail = 0;
static u32 lx_med_next_rtag = 1; /* monotonic, never reused, never 0 */

/* Send one encoded frame to the host (mirrors lx_fetch_send_frame). */
static int lx_media_send_frame(u32 type, const u8 *pl, u32 plen) {
    static u8 txbuf[LX_MED_TX_CAP];
    u32 n = sbx_frame_encode(txbuf, sizeof(txbuf), type, sbx_seq_rh++, pl, plen);
    if (!n) return -1;
    sbx_chan_send_rh(txbuf, n);
    return 0;
}

static lx_med_job_t *lx_med_find(u32 rtag) {
    for (int i = 0; i < LX_MED_MAX; i++)
        if (lx_med_jobs[i].used && lx_med_jobs[i].rtag == rtag) return &lx_med_jobs[i];
    return 0;
}

static lx_med_job_t *lx_med_alloc(u32 rtag) {
    for (int i = 0; i < LX_MED_MAX; i++) {
        if (!lx_med_jobs[i].used) {
            memset(&lx_med_jobs[i], 0, sizeof(lx_med_jobs[i]));
            lx_med_jobs[i].used = true;
            lx_med_jobs[i].rtag = rtag;
            return &lx_med_jobs[i];
        }
    }
    return 0;
}

static void lx_med_free(lx_med_job_t *j) { memset(j, 0, sizeof(*j)); }

int net_media_submit(const char *url) {
    u32 rtag = lx_med_next_rtag++;
    u8 pl[2048];
    sbx_w_t w;
    u32 ul;
    lx_med_job_t *j;
    if (!lx_med_next_rtag) lx_med_next_rtag = 1;
    j = lx_med_alloc(rtag);
    if (!j) return -1;
    ul = (u32)strlen(url);
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u8(&w, 0); /* kind: video */
    sbx_w_u8(&w, SBX_MEDIA_OP_SUBMIT);
    sbx_w_u32(&w, rtag);
    sbx_w_u32(&w, ul);
    if (ul) sbx_w_bytes(&w, url, ul);
    if (w.err || lx_media_send_frame(SBX_MEDIA_CMD, pl, w.len) != 0) {
        lx_med_free(j);
        return -1;
    }
    return (int)rtag;
}

bool net_media_pending(void) {
    for (int i = 0; i < LX_MED_MAX; i++)
        if (lx_med_jobs[i].used) return true;
    return false;
}

void net_media_pump(void) {}

void net_media_close_all(void) {
    u8 pl[16];
    sbx_w_t w;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u8(&w, 0); /* kind: video */
    sbx_w_u8(&w, SBX_MEDIA_OP_CLOSE_ALL);
    sbx_w_u32(&w, 0);
    if (!w.err) lx_media_send_frame(SBX_MEDIA_CMD, pl, w.len);
    memset(lx_med_jobs, 0, sizeof(lx_med_jobs));
    lx_med_ev_head = lx_med_ev_tail = 0;
}

void net_media_pause(int tag, bool pause) {
    u8 pl[16];
    sbx_w_t w;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u8(&w, 0); /* kind: video */
    sbx_w_u8(&w, SBX_MEDIA_OP_PAUSE);
    sbx_w_u32(&w, (u32)tag);
    sbx_w_u8(&w, pause ? 1 : 0);
    if (!w.err) lx_media_send_frame(SBX_MEDIA_CMD, pl, w.len);
}

/* The renderer never decodes (host composites the frames). */
bool net_media_frame_peek(int tag, const u8 **data, u32 *len) {
    (void)tag; (void)data; (void)len;
    return false;
}

void net_media_frame_done(int tag) { (void)tag; }

void net_media_close_tag(int tag) {
    lx_med_job_t *j = lx_med_find((u32)tag);
    u8 pl[16];
    sbx_w_t w;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u8(&w, 0); /* kind: video */
    sbx_w_u8(&w, SBX_MEDIA_OP_CLOSE_TAG);
    sbx_w_u32(&w, (u32)tag);
    if (!w.err) lx_media_send_frame(SBX_MEDIA_CMD, pl, w.len);
    if (j) lx_med_free(j);
}

bool net_media_seek(int tag, u64 byte_off) {
    u8 pl[24];
    sbx_w_t w;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u8(&w, 0); /* kind: video */
    sbx_w_u8(&w, SBX_MEDIA_OP_SEEK);
    sbx_w_u32(&w, (u32)tag);
    sbx_w_u32(&w, (u32)byte_off);
    sbx_w_u32(&w, (u32)(byte_off >> 32));
    if (w.err) return false;
    return lx_media_send_frame(SBX_MEDIA_CMD, pl, w.len) == 0;
}

/* No renderer caller (o215 Range re-open is host-driven via seek). */
int net_media_submit_range(const char *url, u64 byte_off) {
    (void)url; (void)byte_off;
    return -1;
}

bool net_media_stats(int tag, u64 *bytes_out, u32 *frames_out, u64 *total_out) {
    lx_med_job_t *j = lx_med_find((u32)tag);
    if (!j) return false;
    if (bytes_out) *bytes_out = j->bytes;
    if (frames_out) *frames_out = j->frames;
    if (total_out) *total_out = j->total;
    return true;
}

bool net_media_take_event(int *tag_out, int *type_out) {
    lx_med_ev_t *e;
    if (lx_med_ev_head == lx_med_ev_tail) return false;
    e = &lx_med_evq[lx_med_ev_tail];
    if (tag_out) *tag_out = (int)e->rtag;
    if (type_out) *type_out = e->ev;
    lx_med_ev_tail = (lx_med_ev_tail + 1) % LX_MED_EVQ;
    return true;
}

bool net_media_events_pending(void) { return lx_med_ev_head != lx_med_ev_tail; }

/* MEDIA_STATE (H->R): update the job cache, queue engine events,
 * and note the engine's parsed-frame count into the video slot
 * (nominal clock). paused is cached but NOT written into v->paused:
 * the renderer's own UI/JS action is authoritative for that flag
 * (the host echo can lag by a beat; the next state push self-heals).
 * ended/error are latched here and surfaced to the slot only via
 * the event queue (vid_pump_settle -> browser_vid_note_ended/error).
 */
void lx_media_on_state(const u8 *payload, u32 plen) {
    sbx_r_t r;
    u8 kind, ev, paused, ended, error;
    u32 rtag, time_ms, dur_ms, frames, fw, fh;
    u64 bytes, total;
    lx_med_job_t *j;
    sbx_r_init(&r, payload, plen);
    kind = sbx_r_u8(&r);
    rtag = sbx_r_u32(&r);
    ev = sbx_r_u8(&r);
    time_ms = sbx_r_u32(&r);
    dur_ms = sbx_r_u32(&r);
    paused = sbx_r_u8(&r);
    ended = sbx_r_u8(&r);
    error = sbx_r_u8(&r);
    bytes = (u64)sbx_r_u32(&r) | ((u64)sbx_r_u32(&r) << 32);
    frames = sbx_r_u32(&r);
    total = (u64)sbx_r_u32(&r) | ((u64)sbx_r_u32(&r) << 32);
    (void)kind; (void)time_ms; (void)dur_ms;
    if (r.err) return;
    /* fw/fh trail the original payload; a short frame just means
       "dims unknown" (the host appends them since the video-dims
       step; sbx_r_u32 returns 0 and sets err past the end). */
    fw = sbx_r_u32(&r); fh = sbx_r_u32(&r);
    if (r.err) { fw = 0; fh = 0; r.err = 0; }
    j = lx_med_find(rtag);
    if (!j) return; /* stale state for a closed job */
    /* The nominal clock must never rewind: only accept forward
       motion (a final state can arrive after the engine freed its
       record; a stale frame can carry older counters). A fresh job
       starts at 0, so this never blocks legitimate progress. */
    if (bytes >= j->bytes) j->bytes = bytes;
    if (frames >= j->frames) j->frames = frames;
    if (total >= j->total) j->total = total;
    j->paused = paused != 0;
    if (ended) j->ended = true;
    if (error) j->error = true;
    browser_vid_note_frames((int)rtag, j->frames);
    if (fw && fh) browser_vid_note_dims((int)rtag, (int)fw, (int)fh);
    if (ev) {
        int nx = (lx_med_ev_head + 1) % LX_MED_EVQ;
        if (nx != lx_med_ev_tail) {
            lx_med_evq[lx_med_ev_head].rtag = rtag;
            lx_med_evq[lx_med_ev_head].ev = ev;
            lx_med_ev_head = nx;
        }
    }
}
