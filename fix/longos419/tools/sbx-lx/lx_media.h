/* lx_media.h -- LX renderer media adapter (Stage 5).
 * Implements the net_media_* APIs jsdom calls as protocol calls to
 * the host (MEDIA_CMD/MEDIA_STATE). The host owns the real MJPEG
 * engine (net.c med_tab); this file only translates between the
 * renderer's video slots and the socketpair protocol.
 *
 * Protocol (see checkpoint §3, MEDIA design):
 *   MEDIA_CMD  (R->H): u8 kind (0=video), u8 op, u32 rtag, op params
 *     (submit: u32 len + url bytes; pause: u8; seek: u64 off).
 *   MEDIA_STATE (H->R): u8 kind, u32 rtag, u8 ev (0=state update,
 *     else MED_EV_*), u32 time_ms, u32 dur_ms, u8 paused, u8 ended,
 *     u8 error, u64 bytes, u32 frames, u64 total, u32 fw, u32 fh.
 * The renderer never decodes: frame_peek is always false, the
 * host composites decoded fronts over the PRESENT video rects.
 */
#ifndef SBX_LX_MEDIA_H
#define SBX_LX_MEDIA_H
#include "types.h"
#include "sbx_ipc.h"

/* MEDIA_STATE (H->R) handler: update the job cache, push engine
 * events to the local queue, and note parsed-frame counts into the
 * video slots (browser_vid_note_frames). Called from main_full.c's
 * dispatch. */
void lx_media_on_state(const u8 *payload, u32 plen);

#endif /* SBX_LX_MEDIA_H */
