/* ime_service.h - system-level pinyin IME service (D2, stage 92).
   One composition state per input context (editor / AI / browser /
   terminal / modal prompt / native user app), all driven by the
   shared D1 state machine (ime_state.c). Consumers feed raw
   keycodes and apply the returned UTF-8 commit bytes to their own
   text buffer; the candidate bar is drawn once by the desktop
   overlay (desktop.c render_ime_bar), not by each consumer.
   Ctrl+Space toggles per context. Contexts are independent: turning
   the IME on in the editor does not turn it on in the terminal. */
#ifndef IME_SERVICE_H
#define IME_SERVICE_H
#include "types.h"
#include "ime_state.h"

enum {
    IME_CTX_EDITOR = 0,
    IME_CTX_AI,
    IME_CTX_BROWSER,
    IME_CTX_TERM,
    IME_CTX_PRM,
    IME_CTX_USER,
    IME_CTX_N
};

typedef struct {
    int consumed;       /* 1 = IME took the key, caller must not apply it */
    int toggled;        /* +1 turned on, -1 turned off, 0 no toggle */
    char utf8[16];      /* committed bytes (candidate or literal), NUL-term */
    int nutf8;
} ime_svc_key_t;

/* Feed one raw keycode to a context. Returns consumed (also in *out).
   When not consumed the composition (if any) was already cancelled
   by the state machine and the caller applies the key itself. */
int ime_svc_key(int ctx, u8 code, u8 mods, ime_svc_key_t *out);
/* Read-only view of a context's composition state (candidate bar,
   status indicators). Never NULL for a valid ctx. */
const ime_state_t *ime_svc_state(int ctx);
bool ime_svc_on(int ctx);
/* Drop any live composition in a context (focus loss, field close). */
void ime_svc_cancel(int ctx);
/* The context whose candidate bar should be on screen right now:
   the most recently fed context with a live composition/association,
   or -1. The desktop overlay polls this every render. */
int ime_svc_bar_ctx(void);
/* Monotonic counter bumped on every state change; the desktop
   overlay uses it to know the bar needs a repaint/erase pass. */
u32 ime_svc_gen(void);
/* s93: mouse-pick candidate idx (0-based, current page) in a context:
   identical semantics to pressing digit idx+1. The committed UTF-8
   lands in the context's pending slot; the consumer drains it with
   ime_svc_take_pending at its next render/poll (the click happens in
   the desktop, outside every consumer's key handler). Returns 1 when
   a candidate was committed. */
int ime_svc_click_candidate(int ctx, int idx);
/* Drain pending committed bytes for a context into out[16]; returns
   byte count (0 = none). */
int ime_svc_take_pending(int ctx, char *out);
#endif
