/* lx_audio.c -- LX renderer audio proxy adapter (audio-pcm step).
 * Replaces the Stage 4 stubs in lx_shim.c. The renderer decodes WAV
 * to canonical PCM locally (browser_rend.c auds[]); this file carries
 * the stream calls to the host, which owns the real DAC:
 *   SBX_AUD_CMD  (R->H): u8 op (SBX_AUD_OP_*), op params
 *     BEGIN: u32 rate, u32 ch, u32 bits -- answered synchronously by
 *     an SBX_AUD_STATE kind=BEGIN_RC frame (nested reader, modelled
 *     on lx_fetch.c's sync-XHR wait: non-matching frames go through
 *     lx_rend_dispatch, the renderer's main loop is re-entered only
 *     via that dispatch, never recursively into the tick path).
 *     STOP: no params. VOLUME: u32 pct.
 *   SBX_AUD_DATA (R->H): u32 off, u32 len, PCM bytes (one
 *     audio_stream_write chunk, <= AUD_STREAM_CHUNK).
 *   SBX_AUD_STATE (H->R): u8 kind; BEGIN_RC: s32 rc + char name[24];
 *     STATE: u32 played, u8 active, u8 dead.
 * played()/active() answer from the STATE cache: played is a
 * diagnostic on both paths (the nominal clock in browser_rend.c
 * drives currentTime/ended), exactly as on the kernel path.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include "types.h"
#include "sbx_ipc.h"
#include "sbx_chan.h"
#include "browser_rend.h"  /* sbx_seq_rh */
#include "audio.h"
#include "lx_audio.h"

#define SBX_FD 3
#define LX_AUD_TX_CAP (SBX_HDR_LEN + 8 + AUD_STREAM_CHUNK)
#define LX_AUD_BEGIN_TIMEOUT_MS 5000

extern void lx_rend_dispatch(sbx_dec_t *d);

static char lx_aud_name[24];        /* backend name from BEGIN_RC */
static u32  lx_aud_played_cache;    /* last STATE played (diagnostic) */
static bool lx_aud_active_cache;
static bool lx_aud_dead_cache;      /* host latched the stream dead */
static u32  lx_aud_off;             /* stream offset of next write */
static int  lx_aud_begin_rc;        /* captured BEGIN_RC value */
static bool lx_aud_begin_pending;   /* a begin wait is in progress */

/* Send one encoded frame to the host (mirrors lx_media_send_frame). */
static int lx_aud_send_frame(u32 type, const u8 *pl, u32 plen) {
    static u8 txbuf[LX_AUD_TX_CAP];
    u32 n = sbx_frame_encode(txbuf, sizeof(txbuf), type, sbx_seq_rh++, pl, plen);
    if (!n) return -1;
    sbx_chan_send_rh(txbuf, n);
    return 0;
}

static int lx_aud_send_cmd(u8 op, const u8 *params, u32 plen) {
    u8 pl[16];
    sbx_w_t w;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u8(&w, op);
    if (plen) sbx_w_bytes(&w, params, plen);
    if (w.err) return -1;
    return lx_aud_send_frame(SBX_AUD_CMD, pl, w.len);
}

void lx_audio_on_state(const u8 *payload, u32 plen) {
    sbx_r_t r;
    u8 kind;
    sbx_r_init(&r, payload, plen);
    kind = sbx_r_u8(&r);
    if (r.err) return;
    if (kind == SBX_AUD_STATE_BEGIN_RC) {
        u32 raw = sbx_r_u32(&r);
        const u8 *nm = sbx_r_bytes(&r, 24);
        if (r.err) return;
        lx_aud_begin_rc = (int)raw;  /* u32 -> int: two's complement bits preserved */
        if (nm) { memcpy(lx_aud_name, nm, 24); lx_aud_name[23] = 0; }
        if (lx_aud_begin_rc == 0) {
            lx_aud_active_cache = true;
            lx_aud_dead_cache = false;
            lx_aud_played_cache = 0;
            lx_aud_off = 0;
        } else {
            lx_aud_active_cache = false;
        }
        lx_aud_begin_pending = false;
    } else if (kind == SBX_AUD_STATE_STATE) {
        u32 played = sbx_r_u32(&r);
        u8 active = sbx_r_u8(&r);
        u8 dead = sbx_r_u8(&r);
        if (r.err) return;
        /* played never rewinds within a stream (LPIB diagnostics). */
        if (played >= lx_aud_played_cache) lx_aud_played_cache = played;
        lx_aud_active_cache = active != 0;
        if (dead) { lx_aud_dead_cache = true; lx_aud_active_cache = false; }
    }
}

/* Nested reader for the synchronous begin: pump the socket until the
 * BEGIN_RC lands or the deadline passes. Other frames dispatch
 * normally; AUD_STATE frames feed lx_audio_on_state directly.
 * Modelled on lx_fetch.c's lx_sync_fetch reader (own decoder, main
 * loop decoder untouched). */
static int lx_aud_wait_begin(void) {
    static u8 rxbuf[8192];
    static u8 paybuf[SBX_MAX_PAYLOAD + 1024];
    sbx_dec_t dec;
    int waited = 0;
    sbx_dec_init(&dec, paybuf, sizeof(paybuf));
    while (lx_aud_begin_pending) {
        struct pollfd pfd;
        int pr;
        pfd.fd = SBX_FD; pfd.events = POLLIN; pfd.revents = 0;
        pr = poll(&pfd, 1, 100);
        if (pr == 0) {
            waited += 100;
            if (waited >= LX_AUD_BEGIN_TIMEOUT_MS) return -2; /* host gone/slow: no device */
            continue;
        }
        if (pr < 0) { if (errno == EINTR) continue; return -2; }
        {
            ssize_t n = recv(SBX_FD, rxbuf, sizeof(rxbuf), 0);
            u32 off = 0;
            if (n == 0) return -2; /* EOF: host closed the session */
            if (n < 0) { if (errno == EINTR) continue; return -2; }
            while (off < (u32)n) {
                u32 consumed = 0;
                int rc = sbx_dec_feed(&dec, rxbuf + off, (u32)n - off, &consumed);
                off += consumed;
                if (rc == 1) {
                    if (dec.type == SBX_AUD_STATE) lx_audio_on_state(dec.payload, dec.plen);
                    else lx_rend_dispatch(&dec);
                    sbx_dec_reset(&dec);
                    if (!lx_aud_begin_pending) break;
                } else if (rc < 0) {
                    sbx_dec_reset(&dec);
                    break;
                } else break;
            }
        }
    }
    return lx_aud_begin_rc;
}

const char *audio_name(void) { return lx_aud_name; }

void audio_set_volume(int pct) {
    u8 pl[16];
    sbx_w_t w;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u8(&w, SBX_AUD_OP_VOLUME);
    sbx_w_u32(&w, (u32)pct);
    if (!w.err) lx_aud_send_frame(SBX_AUD_CMD, pl, w.len);
}

int audio_stream_begin(u32 rate, u32 ch, u32 bits) {
    u8 params[12];
    sbx_w_t w;
    sbx_w_init(&w, params, sizeof(params));
    sbx_w_u32(&w, rate);
    sbx_w_u32(&w, ch);
    sbx_w_u32(&w, bits);
    if (w.err) return -2;
    lx_aud_begin_rc = -2;
    lx_aud_begin_pending = true;
    if (lx_aud_send_cmd(SBX_AUD_OP_BEGIN, params, w.len) != 0) {
        lx_aud_begin_pending = false;
        return -2;
    }
    return lx_aud_wait_begin();
}

int audio_stream_write(const u8 *data, u32 len) {
    static u8 plbuf[8 + AUD_STREAM_CHUNK];
    static u8 txbuf[LX_AUD_TX_CAP];
    sbx_w_t w;
    u32 n;
    if (!data || len == 0 || len > AUD_STREAM_CHUNK) return -1;
    if (lx_aud_dead_cache) return -1;
    sbx_w_init(&w, plbuf, sizeof(plbuf));
    sbx_w_u32(&w, lx_aud_off);
    sbx_w_u32(&w, len);
    sbx_w_bytes(&w, data, len);
    if (w.err) return -1;
    n = sbx_frame_encode(txbuf, sizeof(txbuf), SBX_AUD_DATA, sbx_seq_rh++,
                         plbuf, w.len);
    if (!n) return -1;
    sbx_chan_send_rh(txbuf, n);
    lx_aud_off += len;
    return 0;
}

u32 audio_stream_played(void) { return lx_aud_played_cache; }

void audio_stream_stop(void) {
    lx_aud_send_cmd(SBX_AUD_OP_STOP, 0, 0);
    lx_aud_active_cache = false;
    lx_aud_off = 0;
}

bool audio_stream_active(void) { return lx_aud_active_cache && !lx_aud_dead_cache; }
