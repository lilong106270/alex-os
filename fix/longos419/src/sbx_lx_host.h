/* sbx_lx_host.h -- host-side sessions for the LX renderers (step 3,
 * step 4: one session per site + warm pool).
 * Each session owns its socketpair + pixel memfds + renderer tid,
 * drives its socketpair from the kernel, blits pixel PRESENTs into
 * the content rect. The browser host calls these; the loopback
 * transport keeps working when no LX session exists. */
#ifndef SBX_LX_HOST_H
#define SBX_LX_HOST_H
#include "types.h"

/* Pixel surface geometry (the browser content area, fixed). */
#define SBX_LX_PX_W 800u
#define SBX_LX_PX_H 400u
#define SBX_LX_PX_BYTES (SBX_LX_PX_W * SBX_LX_PX_H * 4u)

/* Sessions: 4 site sessions + 1 warm-pool slot. */
#define SBX_LX_SESS_MAX 5

/* One video rect from a pixel PRESENT header (content coords). */
typedef struct { u16 x, y, w, h, idx, res; } sbx_px_rect_t;

/* Decoded pixel PRESENT header (host shadows + log fields). */
typedef struct {
    u32 gen, which, w, h;
    int scroll, fnm, fidx, ftot;
    u32 nvid;
} sbx_px_present_t;

/* Explicit init (the boot chain does not zero .bss). */
void sbx_lx_sessions_init(void);
/* Index of the active (visible) session, or -1 when none. */
int sbx_lx_active_sess(void);
/* Number of live LX sessions (site + pool). */
int sbx_lx_sess_count(void);
/* 1 when an LX renderer session is active. */
int sbx_lx_mode(void);
/* 1 when the active session got HELLO (loopback mode always 1). */
int sbx_lx_ready(void);
/* Spawn /sbxrend for an origin; returns the session index, or -1.
   Evicts the LRU inactive site session when the table is full. */
int sbx_lx_start_sess(const char *origin);
/* Spawn an unassigned warm-pool session; returns its index, or -1. */
int sbx_lx_start_pool(void);
/* Find a live session by origin, or -1. */
int sbx_lx_find_origin(const char *origin);
/* Find the warm-pool session, or -1. */
int sbx_lx_find_pool(void);
/* Assign an origin to a pool session (adoption). */
void sbx_lx_assign_origin(int sess, const char *origin);
/* Make sess the active (visible) session. */
void sbx_lx_activate(int sess);
/* Teardown one session: release the pair + memfds + protocol state.
   If it was active, the MRU live session becomes active. */
void sbx_lx_stop_sess(int sess);
/* Per-session state queries (sess = index from start/find). */
int sbx_lx_sess_used(int sess);
int sbx_lx_sess_is_pool(int sess);
int sbx_lx_sess_ready(int sess);
int sbx_lx_sess_presented(int sess); /* gen > 0: a pixel PRESENT arrived */
int sbx_lx_sess_eof(int sess);
int sbx_lx_sess_alive(int sess);
int sbx_lx_sess_origin_eq(int sess, const char *origin);
int sbx_lx_sess_url_eq(int sess, const char *url);
void sbx_lx_sess_set_url(int sess, const char *url);
const char *sbx_lx_sess_title(int sess);
void sbx_lx_sess_set_title(int sess, const char *title);
int sbx_lx_sess_crashed(int sess);
void sbx_lx_sess_set_crashed(int sess, int v);
int sbx_lx_sess_pend_doc(int sess);
void sbx_lx_sess_set_pend_doc(int sess, int v);
void sbx_lx_sess_touch(int sess);
u64 sbx_lx_sess_last_used(int sess);
u32 sbx_lx_seq_next(int sess);
/* Stage 5 test hook: SIGKILL the active renderer's process. */
int sbx_lx_kill(void);

/* Transport endpoints for one session (LX mode only).
 * send_hr_sess blocks (sleeps 1 tick when the 4 KiB ring is full)
 * like the loopback ring_send; recv_rh_sess is non-blocking
 * (0 = empty). The no-sess forms target the active session. */
void sbx_lx_send_hr_sess(int sess, const u8 *data, u32 n);
void sbx_lx_send_hr(const u8 *data, u32 n);
u32 sbx_lx_recv_rh_sess(int sess, u8 *out, u32 max);
u32 sbx_lx_recv_rh(u8 *out, u32 max);

/* HELLO handler for one session: validates the payload, marks
   ready. Returns 1 on the first HELLO (ready transition). */
int sbx_lx_on_hello_sess(int sess, const u8 *pl, u32 plen);
/* Pixel PRESENT handler for one session: validates the header,
   stores gen/which/geometry + video rects, fills the decoded
   header. Returns 1 when the frame is a valid pixel PRESENT. */
int sbx_lx_on_present_sess(int sess, const u8 *pl, u32 plen, sbx_px_present_t *out);
/* Blit one session's current pixel memfd into the content rect. */
void sbx_lx_blit_content_sess(int sess, int cx, int ctop, int cw, int ch);
void sbx_lx_blit_content(int cx, int ctop, int cw, int ch);
/* Number of video rects in one session's last PRESENT, and the rects. */
u32 sbx_lx_vid_rects_sess(int sess, const sbx_px_rect_t **out);

/* Locked host->renderer send (browser.c). sbx_host_send targets the
   active session; sbx_host_send_sess targets one session. Used by
   the LX fetch/WS/media proxies to emit protocol frames. */
void sbx_host_send(u32 type, const u8 *payload, u32 plen);
void sbx_host_send_sess(int sess, u32 type, const u8 *payload, u32 plen);
/* Stage 5: FETCH proxy. fetch_req handles one SBX_FETCH_REQ frame
 * (drain context, sess = the sending renderer); fetch_pump forwards
 * headers/chunks/completions (beat context, all sessions). */
void sbx_lx_fetch_req(int sess, const u8 *payload, u32 plen);
void sbx_lx_fetch_pump(void);
/* Stage 5: COOKIE_SET handler (writes the host cookie jar). */
void sbx_lx_cookie_set(const u8 *payload, u32 plen);
/* Stage 5: WS_CLOSE handler + WS event pump (beat context). */
void sbx_lx_ws_close(int sess, const u8 *payload, u32 plen);
void sbx_lx_ws_pump(void);

/* Stage 5: MEDIA proxy. media_cmd handles one SBX_MEDIA_CMD frame
 * (drain context, sess = the sending renderer); media_pump decodes
 * host-side frames, forwards engine events and pushes state (beat
 * context, all sessions); video_overlay composites decoded fronts
 * over one session's last PRESENT video rects (render context,
 * after blit). */
void sbx_lx_media_cmd(int sess, const u8 *payload, u32 plen);
void sbx_lx_media_pump(void);
void sbx_lx_video_overlay_sess(int sess, int cx, int ctop, int cw, int ch);
void sbx_lx_video_overlay(int cx, int ctop, int cw, int ch);

/* audio-pcm step: PCM proxy. aud_cmd/aud_data handle SBX_AUD_CMD /
 * SBX_AUD_DATA frames (drain context); aud_pump pushes played state
 * (beat context); aud_close_sess tears a session's stream down with
 * the rest of its proxy state. */
void sbx_lx_aud_cmd(int sess, const u8 *payload, u32 plen);
void sbx_lx_aud_data(int sess, const u8 *payload, u32 plen);
void sbx_lx_aud_host_pump(void);
void sbx_lx_aud_close_sess(int sess);

#endif /* SBX_LX_HOST_H */
