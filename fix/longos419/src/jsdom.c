/* jsdom.c — JavaScript for the Alex OS browser (O41-3).
 *
 * Phase 3a: the vendored QuickJS engine running inside the kernel.
 * Phase 3b: DOM bindings over browser.c's element registry — scripts
 * run after layout, element writes become patches that browser.c
 * applies on re-layout, clicks dispatch back here, and timers are
 * pumped from browser_render. print()/console go to the serial log. */
#include "types.h"
#include "serial.h"
#include "quickjs.h"
#include "net.h"
#include "memory.h"  /* o184: kfree for WS event payloads */
#include "wsframe.h" /* o184: WS_OP_* */
#include "fs.h"      /* o185: IndexedDB disk files */
#include "sha256.h"  /* o185: IndexedDB file hash */
#include "hsts.h"    /* o214: HSTS upgrade for fetch/XHR */
#include "urlutil.h" /* o214: site/origin helpers */
#include "fmp4.h"    /* G4: MSE SourceBuffer segment parser */
#include "av1dec.h"  /* G2: AV1 decode glue (vendored dav1d) */
#include "aacdec_glue.h"  /* G3: AAC decode glue (self-developed aacdec) */
#include "img.h"     /* G5: img_t (vid front/back frames) */
#include "yuv2rgb.h" /* G5: YUV->RGB for the presentation path */
#include "audio.h"   /* G5: PCM stream output (o194 facade) */

extern void *memcpy(void *, const void *, u64);
extern void *memset(void *, int, u64);
extern void *malloc(u64);
extern void free(void *);
extern u64 sched_ticks_count(void);

/* browser.c DOM API */
extern int browser_el_by_id(const char *id);
extern int browser_el_by_selector(const char *sel, int nth);
extern int browser_el_count(void);
extern bool browser_el_info(int idx, char *tag, int tc, char *id, int ic, char *cls, int cc, char *onclick, int oc);
extern const char *browser_el_text(int idx);
extern void browser_el_set_text(int idx, const char *text, bool is_html);
extern void browser_el_set_style_prop(int idx, const char *prop, const char *val);
extern bool browser_el_get_style_prop(int idx, const char *prop, char *out, int cap);
extern void browser_el_set_attr(int idx, const char *name, const char *val);
extern int browser_vid_by_el(int elidx);
extern bool browser_vid_get(int elidx, int *tag, bool *paused, bool *ended, bool *error,
                            u32 *seq, bool *has_front, int *vw, int *vh, bool *controls);
extern void browser_vid_play(int elidx);
extern void browser_vid_pause(int elidx);
extern void browser_vid_toggle(int elidx);
extern void browser_vid_replay(int elidx);
extern bool browser_vid_seek(int elidx, u32 t_sec);
extern bool browser_vid_ctime(int elidx, u32 *sec_out);
extern int browser_vid_set_src(int elidx, const char *src);
extern int browser_vid_mse_attach(int elidx, const char *url);
extern int browser_aud_mse_attach(int elidx, const char *url);
extern bool browser_med_is_mse(int elidx, bool is_audio, double *dur_out);
extern void browser_med_mse_set_dur(int elidx, bool is_audio, double dur);
extern void browser_vid_mse_frame(int elidx, img_t *im);
extern void browser_med_mse_set_ended(int elidx, bool is_audio);
extern void browser_med_mse_set_error(int elidx, bool is_audio);
/* G4 (MSE): defined with the MSE classes, below. */
static bool mse_try_attach_src(JSContext *ctx, const char *src, int elidx, bool is_audio);
static void mse_detach_el(int elidx);
static double mse_clock_for_el(int elidx);   /* G5 */
static void mse_pump_settle(void);
static void mse_pre_reset(void);
extern int browser_vid_elidx_by_tag(int tag);
extern void browser_vid_note_ended(int tag);
extern void browser_vid_note_error(int tag);
extern void browser_vid_url(int elidx, char *out, int cap);
/* o194: audio element API (browser.c) */
extern bool browser_aud_get(int elidx, bool *paused, bool *ended, bool *error,
                            u32 *played_frames, u32 *total_frames, u32 *rate,
                            bool *started, int *volume, bool *muted, bool *controls);
extern void browser_aud_play(int elidx);
extern void browser_aud_pause(int elidx);
extern void browser_aud_toggle(int elidx);
extern void browser_aud_replay(int elidx);
extern bool browser_aud_seek(int elidx, u32 t_sec);
extern int browser_aud_set_src(int elidx, const char *src);
extern void browser_aud_url(int elidx, char *out, int cap);
extern int browser_aud_elidx_by_idx(int idx);
extern void browser_aud_note_ended(int idx);
extern void browser_aud_note_error(int idx);
extern void browser_aud_set_volume(int elidx, int pct);
extern void browser_aud_set_muted(int elidx, bool muted);
extern bool browser_aud_take_event(int *idx_out, int *type_out);
extern const char *browser_cur_url(void);
extern void browser_resolve(const char *rel, char *out, int cap);
extern void browser_resolve_base(const char *base, const char *rel, char *out, int cap);
extern void browser_resolve_ws(const char *rel, char *out, int cap);
extern const char *browser_page_title(void);
extern int sched_current_tid(void);
extern u64 sched_stack_hwm(int tid);
extern int sched_state_of(int tid);
extern void thread_sleep_ticks(u64 ticks);
/* o151: serialize ALL JavaScript execution. The browser is driven from
   TWO threads - the shell thread (keys/clicks -> browser_navigate ->
   browser_load -> layout -> jsdom_eval) and the beat thread
   (desktop_tick -> browser_tick -> jsdom_pump + script navs ->
   browser_load -> jsdom_eval) - and QuickJS contexts are
   single-threaded. Concurrent JS_Eval/pump corrupts the JS heap and
   the next call jumps to a heap address: the o150 #GPs (wild RIPs
   0x36E532B8/0x36E5331C/0x4611561, faulting thread tid 1 = shell).
   Recursive sleep mutex, same shape as fs_lock (owner tid + depth +
   dead-owner steal); browser_load holds it across fetch+layout so the
   DOM element table cannot be rebuilt under a running timer callback. */
static volatile int js_mtx_gate;
static volatile int js_mtx_owner = -1;
static volatile int js_mtx_depth;
static void js_stack_top_refresh(void);
/* B-1: per-page JS watchdog. Budget is wall time per JS task (one
   eval / one timer callback / one event handler / one promise job);
   the engine polls the interrupt handler every 10000 bytecode ops,
   so a tight loop trips promptly after the budget expires. The
   handler runs on the executing thread: it only reads the clock and
   sets flags -- no locks, no allocation, no serial output. */
#define JS_WD_BUDGET_TICKS 3000u   /* 30 s wall time per JS task */
#define JS_CRASH_WATCHDOG 1
#define JS_CRASH_OOM 2
#define JS_CRASH_STACK 3
/* JS-stack step (2026-11-24): C-stack budget for JS, raised from
   96 KiB (o151) to 768 KiB. Measured cost on this build is roughly
   1 KiB per pure JS frame and >2 KiB per JS->C->JS frame, so the
   old budget capped pure recursion at ~64-96 levels and killed
   Gmail-class load chains deterministically. Host stacks are
   sized to match: kernel threads 1 MiB (sched STACK_FRAMES),
   LX renderer main stack 1 MiB (sbx_spawn stack_pages). The
   budget window is measured from the outermost js_lock entry SP;
   the 256 KiB of host stack above the window covers the entry
   chain, C descents below JS (DOM/layout bindings) and frame
   saves -- 2.7x the worst total excursion (94 KiB) o151 measured
   under the old budget. B-1 semantics unchanged: unbounded
   recursion still raises InternalError at the limit and is
   classified as a page crash. */
#define JS_STACK_BUDGET (768u * 1024u)
#define JS_HEAP_LIMIT (128u * 1024u * 1024u)   /* qjs-heap step: per-runtime counted-heap cap. 64 MiB starved two live 32 MiB response copies (BODY_CAP_MAX) plus page baseline; 128 MiB = 4x the single-response cap admits 3 copies, 4th still fails loudly. Cap is a ceiling, not a reservation (demand-materialised). */
static volatile u64 js_wd_start;
static volatile int js_crash_pending;
static volatile int js_crash_reason;
static int js_wd_interrupt(JSRuntime *rt, void *opaque) {
    (void)rt; (void)opaque;
    if ((u64)(sched_ticks_count() - js_wd_start) > JS_WD_BUDGET_TICKS) {
        js_crash_pending = 1;
        js_crash_reason = JS_CRASH_WATCHDOG;
        return 1;
    }
    return 0;
}
static void js_wd_arm(void) { js_wd_start = sched_ticks_count(); }
static bool js_crash_tripped(void) { return js_crash_pending != 0; }
void js_lock(void){
 int me = sched_current_tid();
 for(;;){
  while(__sync_lock_test_and_set(&js_mtx_gate, 1)) { }
  if(js_mtx_owner == me){ js_mtx_depth++; __sync_lock_release(&js_mtx_gate); return; }
  if(js_mtx_owner == -1){ js_mtx_owner = me; js_mtx_depth = 1; __sync_lock_release(&js_mtx_gate); js_stack_top_refresh(); js_wd_arm(); return; }
  if(js_mtx_owner != me && (sched_state_of(js_mtx_owner) == 0 || sched_state_of(js_mtx_owner) == 2)){ js_mtx_owner = me; js_mtx_depth = 1; __sync_lock_release(&js_mtx_gate); js_stack_top_refresh(); js_wd_arm(); return; }
  __sync_lock_release(&js_mtx_gate);
  thread_sleep_ticks(1);
 }
}
void js_unlock(void){
 while(__sync_lock_test_and_set(&js_mtx_gate, 1)) { }
 if(js_mtx_owner == sched_current_tid() && --js_mtx_depth <= 0){ js_mtx_depth = 0; js_mtx_owner = -1; }
 __sync_lock_release(&js_mtx_gate);
}
extern void browser_set_title(const char *t);
extern int browser_layout_gen(void);
extern void browser_show_crash_page(int reason);   /* B-1: renders about:crash-style page */

static JSRuntime *js_rt;
static JSContext *js_ctx;

/* o200-F2: QuickJS records the creating thread's stack pointer as
   rt->stack_top (JS_NewRuntime) and faults any JS entry whose stack
   pointer falls below stack_top - max_stack_size. Page loads now
   settle on the beat thread while native clicks evaluate on the
   shell thread, so the top must be re-recorded per outermost JS
   entry (see js_lock). No-op before any runtime exists. */
static void js_stack_top_refresh(void) {
    if (js_rt) JS_UpdateStackTop(js_rt);
}

static int s_len(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void s_copy(char *d, const char *s, int cap) { int i = 0; while (s[i] && i < cap - 1) { d[i] = s[i]; i++; } d[i] = 0; }

/* ---------------- printing / exceptions ---------------- */
static JSValue js_print(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    serial_text("[JS] ");
    for (int i = 0; i < argc; i++) {
        if (i) serial_putc(' ');
        const char *s = JS_ToCString(ctx, argv[i]);
        if (s) { serial_text(s); JS_FreeCString(ctx, s); }
    }
    serial_text("\r\n");
    return JS_UNDEFINED;
}

static int js_contains(const char *s, const char *sub) {
    if (!s || !sub || !*sub) return 0;
    for (int i = 0; s[i]; i++) {
        int j = 0;
        while (sub[j] && s[i + j] == sub[j]) j++;
        if (!sub[j]) return 1;
    }
    return 0;
}
static void js_report_exception(JSContext *ctx) {
    JSValue exc = JS_GetException(ctx);
    const char *s = JS_ToCString(ctx, exc);
    /* B-1: fatal JS failures crash the page (not just a console line):
       out-of-memory (128 MiB quota) and stack overflow (JS_STACK_BUDGET). The
       watchdog trip is flagged by its own handler; ordinary errors
       (TypeError etc.) never match and keep the old behavior. Observed
       strings (baseline t3): "InternalError: stack overflow" -- the
       C-stack limit throws InternalError, not the RangeError text, and
       the page's try/catch does NOT catch it (no T3-CAUGHT, exception
       reaches the top level). */
    if (s) {
        if (js_contains(s, "out of memory")) { js_crash_pending = 1; js_crash_reason = JS_CRASH_OOM; }
        else if (js_contains(s, "stack overflow") || js_contains(s, "Maximum call stack size exceeded")) { js_crash_pending = 1; js_crash_reason = JS_CRASH_STACK; }
    }
    serial_text("[JS] EXCEPTION: ");
    serial_text(s ? s : "?");
    serial_text("\r\n");
    if (s) JS_FreeCString(ctx, s);
    JSValue st = JS_GetPropertyStr(ctx, exc, "stack");
    if (!JS_IsUndefined(st)) {
        const char *ss = JS_ToCString(ctx, st);
        if (ss) { serial_text(ss); serial_text("\r\n"); JS_FreeCString(ctx, ss); }
    }
    JS_FreeValue(ctx, st);
    JS_FreeValue(ctx, exc);
}

static void pump_jobs(void) {
    for (int i = 0; i < 64; i++) {
        if (js_crash_tripped()) break;
        js_wd_arm();
        JSContext *pctx = 0;
        int r = JS_ExecutePendingJob(js_rt, &pctx);
        if (r < 0) { js_report_exception(pctx ? pctx : js_ctx); break; }
        if (r == 0) break;
    }
}
/* o182: async fetch/XHR jobs — implemented after the XHR section (they
   need xhr_fire/xhr_this); forward declarations for the call sites. */
static void ajob_pump_settle(void);
static void ajob_cancel_all(void);
static void jsdom_crash_page(void);   /* B-1: defined just above jsdom_eval */
static void ws_pump_settle(void);
static void vid_pump_settle(void);   /* o193: defined below (media settle) */
static void ws_close_all(void);
static int ajob_submit_fetch(JSContext *ctx, JSValue *resolving, const char *abs_url, const char *method, const char *body_buf, u32 body_len, const char *extra_headers, u8 cred_mode, u8 cors_mode, JSValueConst signal_obj, u32 timeout_ms);
static int ajob_submit_xhr(JSContext *ctx, JSValueConst xhr_obj, const char *body_buf, u32 body_len, u8 cred_mode, u32 timeout_ms);
static int ajob_submit_fetch_mp(JSContext *ctx, JSValue *resolving, const char *abs_url, const char *method, void *mp, const char *extra_headers, u8 cred_mode, u8 cors_mode, JSValueConst signal_obj, u32 timeout_ms);
static int ajob_submit_xhr_mp(JSContext *ctx, JSValueConst xhr_obj, void *mp, u8 cred_mode, u32 timeout_ms);
/* o214: EventSource (defined with the classes, below). */
#define ES_TAG_BASE 8
static void es_pump(void);
static void es_settle_one(int tag, int fail);
static void es_close_all(void);
/* o186: Blob / FormData helpers (defined with the classes, below). */
static void *fd_this(JSValueConst v);
static void *fd_to_mp(JSContext *ctx, JSValueConst fd_obj);
static bool blob_is_blob(JSValueConst v);
static bool blob_data_of(JSValueConst v, const u8 **data, u32 *len, const char **type);

/* ---------------- timers ---------------- */
typedef struct { int id; u64 due; u32 interval; JSValue cb; bool active; } jstimer_t;
#define MAXTIMERS 24
static jstimer_t timers[MAXTIMERS];
static int timer_seq;
static u64 js_now_ms(void) { return sched_ticks_count() * 10; }

static JSValue js_set_timer(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv, int magic) {
    (void)this_val;
    if (argc < 1 || (!JS_IsFunction(ctx, argv[0]) && !JS_IsString(argv[0]))) return JS_NewInt32(ctx, -1);
    long long dly = 0;
    if (argc >= 2) JS_ToInt64(ctx, &dly, argv[1]);
    if (dly < 0) dly = 0;
    if (dly > 3600000) dly = 3600000;
    if (magic == 1 && dly < 10) dly = 10;
    for (int i = 0; i < MAXTIMERS; i++) {
        if (timers[i].active) continue;
        timers[i].id = ++timer_seq;
        timers[i].due = js_now_ms() + (u64)dly;
        timers[i].interval = magic == 1 ? (u32)dly : 0;
        timers[i].cb = JS_DupValue(ctx, argv[0]);
        timers[i].active = true;
        return JS_NewInt32(ctx, timers[i].id);
    }
    return JS_NewInt32(ctx, -1);
}
static JSValue js_clear_timer(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_UNDEFINED;
    int id = 0; JS_ToInt32(ctx, &id, argv[0]);
    for (int i = 0; i < MAXTIMERS; i++) {
        if (timers[i].active && timers[i].id == id) {
            JS_FreeValue(ctx, timers[i].cb);
            timers[i].cb = JS_UNDEFINED;
            timers[i].active = false;
        }
    }
    return JS_UNDEFINED;
}
bool jsdom_timers_pending(void) {
    for (int i = 0; i < MAXTIMERS; i++) if (timers[i].active) return true;
    return false;
}
void jsdom_pump(void) {
    if (!js_ctx) return;
    js_lock();
    u64 now = js_now_ms();
    for (int i = 0; i < MAXTIMERS; i++) {
        if (!timers[i].active || timers[i].due > now) continue;
        /* Dup before the call: the callback may clearInterval()
           itself (or another timer) while it runs, and js_clear_timer
           frees the slot's reference -- for an inline callback the
           slot holds the ONLY reference, so the function object and
           its closure were freed under their own running frame and
           the next global lookup walked a corrupted heap (the
           gpu-bench gen-60 crash: __JS_AtomToValue reading
           atom_array[atom] == 0x601). The pump's own reference keeps
           the callback alive until the call returns, which is also
           what browsers guarantee. */
        JSValue cb = JS_DupValue(js_ctx, timers[i].cb);
        bool oneshot = timers[i].interval == 0;
        if (oneshot) { timers[i].active = false; JS_FreeValue(js_ctx, timers[i].cb); timers[i].cb = JS_UNDEFINED; }
        else timers[i].due = now + timers[i].interval;
        js_wd_arm();
        if (JS_IsFunction(js_ctx, cb)) {
            JSValue r = JS_Call(js_ctx, cb, JS_UNDEFINED, 0, 0);
            if (JS_IsException(r)) js_report_exception(js_ctx);
            JS_FreeValue(js_ctx, r);
        } else if (JS_IsString(cb)) {
            const char *s = JS_ToCString(js_ctx, cb);
            if (s) {
                JSValue r = JS_Eval(js_ctx, s, s_len(s), "timer", 0);
                if (JS_IsException(r)) js_report_exception(js_ctx);
                JS_FreeValue(js_ctx, r);
                JS_FreeCString(js_ctx, s);
            }
        }
        JS_FreeValue(js_ctx, cb);
        pump_jobs();
        if (js_crash_tripped()) { jsdom_crash_page(); js_unlock(); return; }
    }
    pump_jobs();
    ajob_pump_settle();   /* o182: resolve/reject async fetch promises, fire XHR progress */
    es_pump();            /* o214: fire EventSource open/message/error, reconnect */
    ws_pump_settle();   /* o184: fire WebSocket open/message/error/close */
    vid_pump_settle();  /* o193: fire media play/pause/ended/error */
    mse_pump_settle();  /* G4: MSE sourceopen + SourceBuffer update cycles */
    pump_jobs();   /* o182: run the .then/.catch jobs the settle just queued (run1/A2: without this they strand -- the beat guard sees nothing pending afterwards) */
    if (js_crash_tripped()) { jsdom_crash_page(); js_unlock(); return; }
    js_unlock();
}

/* ---------------- navigation requests ---------------- */
static char nav_req[2048];
static bool nav_req_set;
static void nav_request(const char *url) {
    browser_resolve(url, nav_req, 2048);
    nav_req_set = true;
}
bool jsdom_nav_peek(void) { return nav_req_set; }
bool jsdom_nav_pending(char *out, int cap) {
    js_lock();
    if (!nav_req_set) { js_unlock(); return false; }
    nav_req_set = false;
    s_copy(out, nav_req, cap);
    js_unlock();
    return true;
}

/* ---------------- element / style objects ---------------- */
typedef struct { int idx; int gen; char id[48]; } elref_t;
static JSClassID el_class_id, style_class_id;
#define MAXELC 1024   /* o172: sync with browser.c MAXEL */
static JSValue el_cache[MAXELC];
static bool el_cache_filled[MAXELC];
static JSValue style_cache[MAXELC];
static bool style_cache_filled[MAXELC];

static int el_resolve(elref_t *r) {
    if (!r) return -1;
    int gen = browser_layout_gen();
    if (r->gen == gen && r->idx >= 0 && r->idx < browser_el_count()) return r->idx;
    if (r->id[0]) {
        int i = browser_el_by_id(r->id);
        if (i >= 0) { r->idx = i; r->gen = gen; return i; }
    }
    return -1;
}
static void el_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    elref_t *r = (elref_t *)JS_GetOpaque(val, el_class_id);
    if (r) free(r);
}
static void style_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    elref_t *r = (elref_t *)JS_GetOpaque(val, style_class_id);
    if (r) free(r);
}
static elref_t *elref_new(int idx) {
    elref_t *r = (elref_t *)malloc(sizeof(elref_t));
    if (!r) return 0;
    r->idx = idx; r->gen = browser_layout_gen(); r->id[0] = 0;
    char idb[48];
    if (browser_el_info(idx, 0, 0, idb, 48, 0, 0, 0, 0)) s_copy(r->id, idb, 48);
    return r;
}
static JSValue js_el_obj(int idx) {
    int gen = browser_layout_gen();
    if (idx < 0 || idx >= MAXELC) return JS_NULL;
    static int cache_gen = -1;
    if (gen != cache_gen) {
        cache_gen = gen;
        for (int i = 0; i < MAXELC; i++) {
            if (el_cache_filled[i]) { JS_FreeValue(js_ctx, el_cache[i]); el_cache_filled[i] = false; }
            if (style_cache_filled[i]) { JS_FreeValue(js_ctx, style_cache[i]); style_cache_filled[i] = false; }
        }
    }
    if (!el_cache_filled[idx]) {
        JSValue o = JS_NewObjectClass(js_ctx, el_class_id);
        if (JS_IsException(o)) return JS_NULL;
        JS_SetOpaque(o, elref_new(idx));
        el_cache[idx] = o;
        el_cache_filled[idx] = true;
    }
    return JS_DupValue(js_ctx, el_cache[idx]);
}
static JSValue js_style_obj(int idx) {
    int gen = browser_layout_gen();
    (void)gen;
    if (idx < 0 || idx >= MAXELC) return JS_NULL;
    if (!style_cache_filled[idx]) {
        JSValue o = JS_NewObjectClass(js_ctx, style_class_id);
        if (JS_IsException(o)) return JS_NULL;
        JS_SetOpaque(o, elref_new(idx));
        style_cache[idx] = o;
        style_cache_filled[idx] = true;
    }
    return JS_DupValue(js_ctx, style_cache[idx]);
}

/* handlers: listeners (kind 0), onclick property (kind 1), and o193
   media on* properties (kind 2 onplay, 3 onpause, 4 onended, 5 onerror).
   evtype: 0 click, 1 play, 2 pause, 3 ended, 4 error. */
typedef struct { char id[48]; int gen; int idx; JSValue fn; u8 kind; u8 evtype; bool used; u32 serial; } handler_t;
#define MAXHANDLERS 32
static handler_t handlers[MAXHANDLERS];
static u32 handler_serial_ctr;
static int handler_resolve(handler_t *hd) {
    int gen = browser_layout_gen();
    if (hd->gen == gen && hd->idx >= 0 && hd->idx < browser_el_count()) return hd->idx;
    if (hd->id[0]) {
        int i = browser_el_by_id(hd->id);
        if (i >= 0) { hd->idx = i; hd->gen = gen; return i; }
    }
    return -1;
}
static void handler_set(int idx, JSValue fn, u8 kind) {
    char idb[48] = "";
    browser_el_info(idx, 0, 0, idb, 48, 0, 0, 0, 0);
    if (kind >= 1) {
        for (int i = 0; i < MAXHANDLERS; i++) {
            if (handlers[i].used && handlers[i].kind == kind && handler_resolve(&handlers[i]) == idx) {
                JS_FreeValue(js_ctx, handlers[i].fn);
                handlers[i].fn = JS_DupValue(js_ctx, fn);
                handlers[i].serial = ++handler_serial_ctr;
                return;
            }
        }
    }
    for (int i = 0; i < MAXHANDLERS; i++) {
        if (handlers[i].used) continue;
        handlers[i].used = true; handlers[i].kind = kind;
        handlers[i].evtype = kind >= 1 ? (u8)(kind - 1) : 0;
        s_copy(handlers[i].id, idb, 48);
        handlers[i].gen = browser_layout_gen(); handlers[i].idx = idx;
        handlers[i].fn = JS_DupValue(js_ctx, fn);
        handlers[i].serial = ++handler_serial_ctr;
        return;
    }
}

/* o193: addEventListener for a typed event (kind 0, evtype given). */
static void handler_set_listener(int idx, JSValue fn, u8 evtype) {
    char idb[48] = "";
    browser_el_info(idx, 0, 0, idb, 48, 0, 0, 0, 0);
    for (int i = 0; i < MAXHANDLERS; i++) {
        if (handlers[i].used) continue;
        handlers[i].used = true; handlers[i].kind = 0; handlers[i].evtype = evtype;
        s_copy(handlers[i].id, idb, 48);
        handlers[i].gen = browser_layout_gen(); handlers[i].idx = idx;
        handlers[i].fn = JS_DupValue(js_ctx, fn);
        handlers[i].serial = ++handler_serial_ctr;
        return;
    }
}
static void handler_remove_kind(int idx, u8 kind) {
    for (int i = 0; i < MAXHANDLERS; i++) {
        if (handlers[i].used && handlers[i].kind == kind && handler_resolve(&handlers[i]) == idx) {
            JS_FreeValue(js_ctx, handlers[i].fn);
            handlers[i].used = false;
        }
    }
}
bool jsdom_el_has_handler(int idx) {
    for (int i = 0; i < MAXHANDLERS; i++)
        if (handlers[i].used && handler_resolve(&handlers[i]) == idx) return true;
    return false;
}

bool jsdom_on_click(int idx); /* defined below (click dispatch) */
/* element property accessors */
static elref_t *el_this(JSValueConst this_val) { return (elref_t *)JS_GetOpaque(this_val, el_class_id); }

/* o175: window.getComputedStyle(el) -- the global binding was missing
   entirely until now (the style getters themselves already resolve
   computed values). Returns the element's style object, the same read
   vehicle as el.style; writes through it behave like el.style writes
   (no read-only enforcement anywhere in this engine). */
static JSValue js_get_computed_style(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_NULL;
    int idx = el_resolve(el_this(argv[0]));
    if (idx < 0) return JS_NULL;
    return js_style_obj(idx);
}
static JSValue el_get_text(JSContext *ctx, JSValueConst this_val) {
    int idx = el_resolve(el_this(this_val));
    if (idx < 0) return JS_NewString(ctx, "");
    return JS_NewString(ctx, browser_el_text(idx));
}
static JSValue el_set_text(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    int idx = el_resolve(el_this(this_val));
    if (idx >= 0) {
        const char *s = JS_ToCString(ctx, v);
        if (s) { browser_el_set_text(idx, s, false); JS_FreeCString(ctx, s); }
    }
    return JS_UNDEFINED;
}
static JSValue el_set_html(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    int idx = el_resolve(el_this(this_val));
    if (idx >= 0) {
        const char *s = JS_ToCString(ctx, v);
        if (s) { browser_el_set_text(idx, s, true); JS_FreeCString(ctx, s); }
    }
    return JS_UNDEFINED;
}
static JSValue el_get_id(JSContext *ctx, JSValueConst this_val) {
    int idx = el_resolve(el_this(this_val));
    char idb[48] = "";
    if (idx >= 0) browser_el_info(idx, 0, 0, idb, 48, 0, 0, 0, 0);
    return JS_NewString(ctx, idb);
}
static JSValue el_set_id(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    elref_t *r = el_this(this_val);
    int idx = el_resolve(r);
    const char *s = JS_ToCString(ctx, v);
    if (idx >= 0 && s) { browser_el_set_attr(idx, "id", s); s_copy(r->id, s, 48); }
    if (s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}
static JSValue el_get_cls(JSContext *ctx, JSValueConst this_val) {
    int idx = el_resolve(el_this(this_val));
    char cb[96] = "";
    if (idx >= 0) browser_el_info(idx, 0, 0, 0, 0, cb, 96, 0, 0);
    return JS_NewString(ctx, cb);
}
static JSValue el_set_cls(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    int idx = el_resolve(el_this(this_val));
    const char *s = JS_ToCString(ctx, v);
    if (idx >= 0 && s) browser_el_set_attr(idx, "class", s);
    if (s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}
static JSValue el_get_tag(JSContext *ctx, JSValueConst this_val) {
    int idx = el_resolve(el_this(this_val));
    char tb[14] = "";
    if (idx >= 0) browser_el_info(idx, tb, 14, 0, 0, 0, 0, 0, 0);
    for (int i = 0; tb[i]; i++) if (tb[i] >= 'a' && tb[i] <= 'z') tb[i] -= 32;
    return JS_NewString(ctx, tb);
}
static JSValue el_noop_set(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    (void)ctx; (void)this_val; (void)v;
    return JS_UNDEFINED;
}
static JSValue el_get_style(JSContext *ctx, JSValueConst this_val) {
    int idx = el_resolve(el_this(this_val));
    if (idx < 0) return JS_NULL;
    return js_style_obj(idx);
}
static JSValue el_get_onclick(JSContext *ctx, JSValueConst this_val) {
    int idx = el_resolve(el_this(this_val));
    if (idx < 0) return JS_NULL;
    for (int i = 0; i < MAXHANDLERS; i++)
        if (handlers[i].used && handlers[i].kind == 1 && handler_resolve(&handlers[i]) == idx)
            return JS_DupValue(ctx, handlers[i].fn);
    return JS_NULL;
}
static JSValue el_set_onclick(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    int idx = el_resolve(el_this(this_val));
    if (idx < 0) return JS_UNDEFINED;
    if (JS_IsFunction(ctx, v)) handler_set(idx, v, 1);
    else handler_remove_kind(idx, 1);
    return JS_UNDEFINED;
}
static JSValue el_get_attr(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    int idx = el_resolve(el_this(this_val));
    if (idx < 0 || argc < 1) return JS_UNDEFINED;
    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name) return JS_UNDEFINED;
    char buf[192] = ""; bool found = true;
    if (name[0] == 'i' && name[1] == 'd' && !name[2]) browser_el_info(idx, 0, 0, buf, 192, 0, 0, 0, 0);
    else if (name[0] == 'c' && name[1] == 'l') browser_el_info(idx, 0, 0, 0, 0, buf, 192, 0, 0);
    else if (name[0] == 'o' && name[1] == 'n') browser_el_info(idx, 0, 0, 0, 0, 0, 0, buf, 192);
    else found = false;
    JS_FreeCString(ctx, name);
    return found ? JS_NewString(ctx, buf) : JS_NULL;
}
static JSValue el_set_attr(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    int idx = el_resolve(el_this(this_val));
    if (idx < 0 || argc < 2) return JS_UNDEFINED;
    const char *name = JS_ToCString(ctx, argv[0]);
    const char *val = JS_ToCString(ctx, argv[1]);
    if (name && val) browser_el_set_attr(idx, name, val);
    if (name) JS_FreeCString(ctx, name);
    if (val) JS_FreeCString(ctx, val);
    return JS_UNDEFINED;
}
static JSValue el_add_listener(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    int idx = el_resolve(el_this(this_val));
    if (idx < 0 || argc < 2) return JS_UNDEFINED;
    const char *type = JS_ToCString(ctx, argv[0]);
    if (type && JS_IsFunction(ctx, argv[1])) {
        if (type[0] == 'c' && type[1] == 'l' && type[2] == 'i') handler_set_listener(idx, argv[1], 0);
        else if (type[0] == 'p' && type[1] == 'l' && type[2] == 'a') handler_set_listener(idx, argv[1], 1);
        else if (type[0] == 'p' && type[1] == 'a' && type[2] == 'u') handler_set_listener(idx, argv[1], 2);
        else if (type[0] == 'e' && type[1] == 'n' && type[2] == 'd') handler_set_listener(idx, argv[1], 3);
        else if (type[0] == 'e' && type[1] == 'r' && type[2] == 'r') handler_set_listener(idx, argv[1], 4);
    }
    if (type) JS_FreeCString(ctx, type);
    return JS_UNDEFINED;
}
static JSValue el_remove_listener(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    int idx = el_resolve(el_this(this_val));
    if (idx < 0 || argc < 2) return JS_UNDEFINED;
    const char *type = JS_ToCString(ctx, argv[0]);
    int ev = -1;
    if (type) {
        if (type[0] == 'c' && type[1] == 'l' && type[2] == 'i') ev = 0;
        else if (type[0] == 'p' && type[1] == 'l' && type[2] == 'a') ev = 1;
        else if (type[0] == 'p' && type[1] == 'a' && type[2] == 'u') ev = 2;
        else if (type[0] == 'e' && type[1] == 'n' && type[2] == 'd') ev = 3;
        else if (type[0] == 'e' && type[1] == 'r' && type[2] == 'r') ev = 4;
    }
    if (type) JS_FreeCString(ctx, type);
    if (ev < 0) return JS_UNDEFINED;
    for (int i = 0; i < MAXHANDLERS; i++) {
        if (handlers[i].used && handlers[i].kind == 0 && handlers[i].evtype == ev
            && handler_resolve(&handlers[i]) == idx
            && JS_IsObject(argv[1]) && JS_VALUE_GET_OBJ(handlers[i].fn) == JS_VALUE_GET_OBJ(argv[1])) {
            JS_FreeValue(ctx, handlers[i].fn);
            handlers[i].used = false;
        }
    }
    return JS_UNDEFINED;
}

/* style object accessors (magic = property index) */
static const char *STYLE_PROPS[8] = {"color", "backgroundColor", "display", "fontSize", "fontWeight", "textAlign", "fontFamily", "fontStyle"};   /* o178: fontStyle added */
static JSValue style_get(JSContext *ctx, JSValueConst this_val, int magic) {
    elref_t *r = (elref_t *)JS_GetOpaque(this_val, style_class_id);
    int idx = el_resolve(r);
    char out[64] = "";
    if (idx >= 0) browser_el_get_style_prop(idx, STYLE_PROPS[magic], out, 64);
    return JS_NewString(ctx, out);
}
static JSValue style_set(JSContext *ctx, JSValueConst this_val, JSValueConst v, int magic) {
    elref_t *r = (elref_t *)JS_GetOpaque(this_val, style_class_id);
    int idx = el_resolve(r);
    const char *s = JS_ToCString(ctx, v);
    if (idx >= 0 && s) browser_el_set_style_prop(idx, STYLE_PROPS[magic], s);
    if (s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

/* ---------------- o193: media element API ----------------
 * Properties live on the generic el object, gated on tag == "video".
 * currentTime/duration are nominal seconds (decoded frames x 1.0 s);
 * duration is NaN until the finite stream ends. o215: currentTime = 0
 * restarts the stream; any other value seeks (video: the stream
 * re-opens with Range at the nominal-clock offset and resumes from
 * the next whole frame; audio: exact PCM offset in the buffered WAV).
 * A seek that cannot run (not started, finished, out of range) throws
 * RangeError. play()/pause() on a non-video throw TypeError. */
/* o194: resolves <video> or <audio>; is_audio_out reports the kind. */
static bool el_med_resolve2(JSValueConst this_val, int *idx_out, bool *is_audio_out) {
    int idx = el_resolve(el_this(this_val));
    if (idx < 0) return false;
    char tb[14] = "";
    browser_el_info(idx, tb, 14, 0, 0, 0, 0, 0, 0);
    bool is_a = (tb[0] == 'a' && tb[1] == 'u' && tb[2] == 'd' && tb[3] == 'i' && tb[4] == 'o' && !tb[5]);
    bool is_v = (tb[0] == 'v' && tb[1] == 'i' && tb[2] == 'd' && tb[3] == 'e' && tb[4] == 'o' && !tb[5]);
    if (!is_a && !is_v) return false;
    if (idx_out) *idx_out = idx;
    if (is_audio_out) *is_audio_out = is_a;
    return true;
}
static bool el_med_resolve(JSValueConst this_val, int *idx_out) {
    bool is_a = false;
    if (!el_med_resolve2(this_val, idx_out, &is_a)) return false;
    return !is_a;
}
static JSValue el_med_nan(JSContext *ctx) {
    (void)ctx;
    /* Build the NaN JSValue by hand. Every routed form broke in the
       -O2 QuickJS-group build: 0.0/0.0 folds at compile time, and
       JS_NewFloat64's (int32_t)d cast is UB for NaN -- together they
       degenerated every NaN return here into an INT-tagged stale
       payload, so duration read as the frame count instead of NaN
       (o193 A1). A bit-pattern store has no arithmetic and no cast,
       so there is nothing for the optimizer to fold away. */
    JSValue v;
    union { u64 u; double d; } nv;
    nv.u = 0x7FF8000000000000ULL;
    v.u.float64 = nv.d;
    v.tag = JS_TAG_FLOAT64;
    return v;
}
static JSValue el_med_get_paused(JSContext *ctx, JSValueConst this_val) {
    int idx; bool is_a = false; bool paused = true;
    if (el_med_resolve2(this_val, &idx, &is_a)) {
        if (is_a) browser_aud_get(idx, &paused, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        else browser_vid_get(idx, 0, &paused, 0, 0, 0, 0, 0, 0, 0);
    }
    return JS_NewBool(ctx, paused);
}
static JSValue el_med_get_ended(JSContext *ctx, JSValueConst this_val) {
    int idx; bool is_a = false; bool ended = false;
    if (el_med_resolve2(this_val, &idx, &is_a)) {
        if (is_a) browser_aud_get(idx, 0, &ended, 0, 0, 0, 0, 0, 0, 0, 0);
        else browser_vid_get(idx, 0, 0, &ended, 0, 0, 0, 0, 0, 0);
    }
    return JS_NewBool(ctx, ended);
}
static JSValue el_med_get_ct(JSContext *ctx, JSValueConst this_val) {
    int idx; bool is_a = false;
    if (el_med_resolve2(this_val, &idx, &is_a)) {
        /* G5: an MSE element reports the presentation clock. */
        if (browser_med_is_mse(idx, is_a, 0))
            return JS_NewFloat64(ctx, mse_clock_for_el(idx));
        if (is_a) {
            u32 pf = 0, rate = 0;
            browser_aud_get(idx, 0, 0, 0, &pf, 0, &rate, 0, 0, 0, 0);
            return JS_NewFloat64(ctx, rate ? (double)pf / (double)rate : 0.0);
        }
        /* o215: seek-aware nominal clock (seek base + frames since). */
        u32 sec = 0;
        if (browser_vid_ctime(idx, &sec)) return JS_NewFloat64(ctx, (double)sec);
        u32 seq = 0;
        browser_vid_get(idx, 0, 0, 0, 0, &seq, 0, 0, 0, 0);
        return JS_NewFloat64(ctx, (double)seq);
    }
    return JS_NewFloat64(ctx, 0.0);
}
static JSValue el_med_set_ct(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    int idx; bool is_a = false;
    if (!el_med_resolve2(this_val, &idx, &is_a)) return JS_ThrowTypeError(ctx, "currentTime is only available on <video> and <audio>");
    double d = 0;
    JS_ToFloat64(ctx, &d, v);
    if (d == 0.0) {
        if (is_a) browser_aud_replay(idx); else browser_vid_replay(idx);
        return JS_UNDEFINED;
    }
    if (d < 0.0) return JS_ThrowRangeError(ctx, "currentTime cannot be negative");
    /* o215: seek. Whole seconds: the nominal clock is 1 frame = 1 s. */
    bool ok = is_a ? browser_aud_seek(idx, (u32)d) : browser_vid_seek(idx, (u32)d);
    if (!ok) return JS_ThrowRangeError(ctx, "seek is not available for this media (not started, finished, or out of range)");
    return JS_UNDEFINED;
}
static JSValue el_med_get_dur(JSContext *ctx, JSValueConst this_val) {
    int idx; bool is_a = false;
    if (!el_med_resolve2(this_val, &idx, &is_a)) return el_med_nan(ctx);
    if (is_a) {
        double md = -1.0;
        if (browser_med_is_mse(idx, true, &md)) {
            if (md < 0) return el_med_nan(ctx);
            return JS_NewFloat64(ctx, md);
        }
        u32 tf = 0, rate = 0; bool err = false;
        browser_aud_get(idx, 0, 0, &err, 0, &tf, &rate, 0, 0, 0, 0);
        if (err || !tf || !rate) return el_med_nan(ctx);
        return JS_NewFloat64(ctx, (double)tf / (double)rate);
    }
    { double md = -1.0;
      if (browser_med_is_mse(idx, false, &md)) {
          if (md < 0) return el_med_nan(ctx);
          return JS_NewFloat64(ctx, md);
      } }
    bool ended = false; u32 seq = 0;
    browser_vid_get(idx, 0, 0, &ended, 0, &seq, 0, 0, 0, 0);
    if (!ended) return el_med_nan(ctx);
    return JS_NewFloat64(ctx, (double)seq);
}
static JSValue el_med_get_rs(JSContext *ctx, JSValueConst this_val) {
    int idx; bool is_a = false;
    if (!el_med_resolve2(this_val, &idx, &is_a)) return JS_NewInt32(ctx, 0);
    if (is_a) {
        if (browser_med_is_mse(idx, true, 0)) return JS_NewInt32(ctx, 1);
        u32 tf = 0; bool ended = false, started = false, err = false;
        browser_aud_get(idx, 0, &ended, &err, 0, &tf, 0, &started, 0, 0, 0);
        if (err || !tf) return JS_NewInt32(ctx, 0);
        if (ended || started) return JS_NewInt32(ctx, 4);
        return JS_NewInt32(ctx, 1);
    }
    if (browser_med_is_mse(idx, false, 0)) return JS_NewInt32(ctx, 1);
    int tag = -1; bool ended = false; bool hf = false; u32 seq = 0;
    browser_vid_get(idx, &tag, 0, &ended, 0, &seq, &hf, 0, 0, 0);
    if (ended || seq >= 2) return JS_NewInt32(ctx, 4);
    /* LX path: the renderer never decodes locally, so hf stays false;
       its current frame lives host-side and seq counts the frames the
       host has decoded and presented -- seq>=1 IS HAVE_CURRENT_DATA.
       On the kernel path seq>=1 <=> hf (the pump sets them together),
       so this leaves the kernel trajectory unchanged. */
    if (hf || seq >= 1) return JS_NewInt32(ctx, 2);
    if (tag >= 0) return JS_NewInt32(ctx, 1);
    return JS_NewInt32(ctx, 0);
}
static JSValue el_med_get_vw(JSContext *ctx, JSValueConst this_val) {
    int idx; bool is_a = false; int vw = 0;
    if (el_med_resolve2(this_val, &idx, &is_a) && !is_a) browser_vid_get(idx, 0, 0, 0, 0, 0, 0, &vw, 0, 0);
    return JS_NewInt32(ctx, vw);
}
static JSValue el_med_get_vh(JSContext *ctx, JSValueConst this_val) {
    int idx; bool is_a = false; int vh = 0;
    if (el_med_resolve2(this_val, &idx, &is_a) && !is_a) browser_vid_get(idx, 0, 0, 0, 0, 0, 0, 0, &vh, 0);
    return JS_NewInt32(ctx, vh);
}
static JSValue el_med_get_src(JSContext *ctx, JSValueConst this_val) {
    int idx; bool is_a = false; char url[512] = "";
    if (!el_med_resolve2(this_val, &idx, &is_a)) return JS_NewString(ctx, "");
    if (is_a) browser_aud_url(idx, url, 512); else browser_vid_url(idx, url, 512);
    return JS_NewString(ctx, url);
}
static JSValue el_med_set_src(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    int idx; bool is_a = false;
    if (!el_med_resolve2(this_val, &idx, &is_a)) return JS_ThrowTypeError(ctx, "src is only available on <video> and <audio>");
    const char *s = JS_ToCString(ctx, v);
    if (!s) return JS_EXCEPTION;
    /* G4: a blob: URL of a MediaSource attaches instead of loading. */
    if (mse_try_attach_src(ctx, s, idx, is_a)) { JS_FreeCString(ctx, s); return JS_UNDEFINED; }
    mse_detach_el(idx);
    int rc = is_a ? browser_aud_set_src(idx, s) : browser_vid_set_src(idx, s);
    JS_FreeCString(ctx, s);
    /* o194-fix4: a failed load is NOT a JS exception -- the media
       element reports it via its error event only (aud_load pushes
       AUD_EV_ERROR). Throwing here wedged page scripts that assign
       src in a retry loop. */
    (void)rc;
    return JS_UNDEFINED;
}
static JSValue el_med_get_controls(JSContext *ctx, JSValueConst this_val) {
    int idx; bool is_a = false; bool ctl = false;
    if (el_med_resolve2(this_val, &idx, &is_a)) {
        if (is_a) browser_aud_get(idx, 0, 0, 0, 0, 0, 0, 0, 0, 0, &ctl);
        else browser_vid_get(idx, 0, 0, 0, 0, 0, 0, 0, 0, &ctl);
    }
    return JS_NewBool(ctx, ctl);
}
/* o194: volume/muted are audio-only (video returns the defaults, its
   setter is a no-op). Without a DAC they are state only; with a
   backend they drive the shared master volume (see browser.c). */
static JSValue el_med_get_volume(JSContext *ctx, JSValueConst this_val) {
    int idx; bool is_a = false; int vol = 100;
    if (el_med_resolve2(this_val, &idx, &is_a) && is_a)
        browser_aud_get(idx, 0, 0, 0, 0, 0, 0, 0, &vol, 0, 0);
    return JS_NewFloat64(ctx, (double)vol / 100.0);
}
static JSValue el_med_set_volume(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    int idx; bool is_a = false;
    if (!el_med_resolve2(this_val, &idx, &is_a)) return JS_UNDEFINED;
    if (!is_a) return JS_UNDEFINED;
    double d = 1.0;
    JS_ToFloat64(ctx, &d, v);
    int pct = (int)(d * 100.0);
    if (pct < 0) pct = 0; if (pct > 100) pct = 100;
    browser_aud_set_volume(idx, pct);
    return JS_UNDEFINED;
}
static JSValue el_med_get_muted(JSContext *ctx, JSValueConst this_val) {
    int idx; bool is_a = false; bool m = false;
    if (el_med_resolve2(this_val, &idx, &is_a) && is_a)
        browser_aud_get(idx, 0, 0, 0, 0, 0, 0, 0, 0, &m, 0);
    return JS_NewBool(ctx, m);
}
static JSValue el_med_set_muted(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    int idx; bool is_a = false;
    if (!el_med_resolve2(this_val, &idx, &is_a)) return JS_UNDEFINED;
    if (!is_a) return JS_UNDEFINED;
    browser_aud_set_muted(idx, JS_ToBool(ctx, v));
    return JS_UNDEFINED;
}
static JSValue el_get_med_handler(JSContext *ctx, JSValueConst this_val, int magic) {
    int idx = el_resolve(el_this(this_val));
    if (idx < 0) return JS_NULL;
    int kind = magic + 2;   /* magic 0..3 -> kinds 2..5 */
    for (int i = 0; i < MAXHANDLERS; i++)
        if (handlers[i].used && handlers[i].kind == kind && handler_resolve(&handlers[i]) == idx)
            return JS_DupValue(ctx, handlers[i].fn);
    return JS_NULL;
}
static JSValue el_set_med_handler(JSContext *ctx, JSValueConst this_val, JSValueConst v, int magic) {
    int idx = el_resolve(el_this(this_val));
    if (idx < 0) return JS_UNDEFINED;
    if (JS_IsFunction(ctx, v)) handler_set(idx, v, (u8)(magic + 2));
    else handler_remove_kind(idx, (u8)(magic + 2));
    return JS_UNDEFINED;
}
static JSValue el_med_play(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    int idx; bool is_a = false;
    if (!el_med_resolve2(this_val, &idx, &is_a)) return JS_ThrowTypeError(ctx, "play() is only available on <video> and <audio>");
    if (is_a) browser_aud_play(idx); else browser_vid_play(idx);
    return JS_UNDEFINED;
}
static JSValue el_med_pause(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    int idx; bool is_a = false;
    if (!el_med_resolve2(this_val, &idx, &is_a)) return JS_ThrowTypeError(ctx, "pause() is only available on <video> and <audio>");
    if (is_a) browser_aud_pause(idx); else browser_vid_pause(idx);
    return JS_UNDEFINED;
}

static JSValue el_click(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)ctx; (void)argc; (void)argv;
    int idx = el_resolve(el_this(this_val));
    if (idx >= 0) {
        int vi; bool is_a = false;   /* o193: el.click() on a video toggles like a native click */
        if (el_med_resolve2(this_val, &vi, &is_a)) {
            if (is_a) browser_aud_toggle(idx); else browser_vid_toggle(idx);
        }
        jsdom_on_click(idx); /* same dispatch as a native click; js_lock is recursive */
    }
    return JS_UNDEFINED;
}
static const JSCFunctionListEntry el_proto_funcs[] = {
    JS_CGETSET_DEF("textContent", el_get_text, el_set_text),
    JS_CGETSET_DEF("innerHTML", el_get_text, el_set_html),
    JS_CGETSET_DEF("id", el_get_id, el_set_id),
    JS_CGETSET_DEF("className", el_get_cls, el_set_cls),
    JS_CGETSET_DEF("tagName", el_get_tag, el_noop_set),
    JS_CGETSET_DEF("style", el_get_style, el_noop_set),
    JS_CGETSET_DEF("onclick", el_get_onclick, el_set_onclick),
    JS_CFUNC_DEF("getAttribute", 1, el_get_attr),
    JS_CFUNC_DEF("setAttribute", 2, el_set_attr),
    JS_CFUNC_DEF("click", 0, el_click),
    JS_CGETSET_DEF("paused", el_med_get_paused, el_noop_set),
    JS_CGETSET_DEF("ended", el_med_get_ended, el_noop_set),
    JS_CGETSET_DEF("currentTime", el_med_get_ct, el_med_set_ct),
    JS_CGETSET_DEF("duration", el_med_get_dur, el_noop_set),
    JS_CGETSET_DEF("readyState", el_med_get_rs, el_noop_set),
    JS_CGETSET_DEF("videoWidth", el_med_get_vw, el_noop_set),
    JS_CGETSET_DEF("videoHeight", el_med_get_vh, el_noop_set),
    JS_CGETSET_DEF("src", el_med_get_src, el_med_set_src),
    JS_CGETSET_DEF("controls", el_med_get_controls, el_noop_set),
    JS_CGETSET_DEF("volume", el_med_get_volume, el_med_set_volume),
    JS_CGETSET_DEF("muted", el_med_get_muted, el_med_set_muted),
    JS_CGETSET_MAGIC_DEF("onplay", el_get_med_handler, el_set_med_handler, 0),
    JS_CGETSET_MAGIC_DEF("onpause", el_get_med_handler, el_set_med_handler, 1),
    JS_CGETSET_MAGIC_DEF("onended", el_get_med_handler, el_set_med_handler, 2),
    JS_CGETSET_MAGIC_DEF("onerror", el_get_med_handler, el_set_med_handler, 3),
    JS_CFUNC_DEF("play", 0, el_med_play),
    JS_CFUNC_DEF("pause", 0, el_med_pause),
    JS_CFUNC_DEF("addEventListener", 2, el_add_listener),
    JS_CFUNC_DEF("removeEventListener", 2, el_remove_listener),
};
static const JSCFunctionListEntry style_proto_funcs[] = {
    JS_CGETSET_MAGIC_DEF("color", style_get, style_set, 0),
    JS_CGETSET_MAGIC_DEF("backgroundColor", style_get, style_set, 1),
    JS_CGETSET_MAGIC_DEF("display", style_get, style_set, 2),
    JS_CGETSET_MAGIC_DEF("fontSize", style_get, style_set, 3),
    JS_CGETSET_MAGIC_DEF("fontWeight", style_get, style_set, 4),
    JS_CGETSET_MAGIC_DEF("textAlign", style_get, style_set, 5),
    JS_CGETSET_MAGIC_DEF("fontFamily", style_get, style_set, 6),
    JS_CGETSET_MAGIC_DEF("fontStyle", style_get, style_set, 7),   /* o178 */
};

/* ---------------- document / location / console ---------------- */
static JSValue doc_get_by_id(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_NULL;
    const char *id = JS_ToCString(ctx, argv[0]);
    if (!id) return JS_NULL;
    int idx = browser_el_by_id(id);
    JS_FreeCString(ctx, id);
    return idx >= 0 ? js_el_obj(idx) : JS_NULL;
}
static JSValue doc_qs(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_NULL;
    const char *sel = JS_ToCString(ctx, argv[0]);
    if (!sel) return JS_NULL;
    int idx = browser_el_by_selector(sel, 0);
    JS_FreeCString(ctx, sel);
    return idx >= 0 ? js_el_obj(idx) : JS_NULL;
}
static JSValue doc_qsa(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    JSValue arr = JS_NewArray(ctx);
    if (argc < 1) return arr;
    const char *sel = JS_ToCString(ctx, argv[0]);
    if (!sel) return arr;
    u32 n = 0;
    for (int nth = 0; nth < 200; nth++) {
        int idx = browser_el_by_selector(sel, nth);
        if (idx < 0) break;
        JS_SetPropertyUint32(ctx, arr, n++, js_el_obj(idx));
    }
    JS_FreeCString(ctx, sel);
    return arr;
}
static JSValue doc_get_title(JSContext *ctx, JSValueConst this_val) {
    (void)this_val;
    return JS_NewString(ctx, browser_page_title());
}
static JSValue doc_set_title(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    (void)this_val;
    const char *s = JS_ToCString(ctx, v);
    if (s) { browser_set_title(s); JS_FreeCString(ctx, s); }
    return JS_UNDEFINED;
}
static JSValue doc_get_body(JSContext *ctx, JSValueConst this_val) {
    (void)this_val;
    int idx = browser_el_by_selector("body", 0);
    return idx >= 0 ? js_el_obj(idx) : JS_NULL;
}
static JSValue doc_get_docel(JSContext *ctx, JSValueConst this_val) {
    (void)this_val;
    int idx = browser_el_by_selector("html", 0);
    return idx >= 0 ? js_el_obj(idx) : JS_NULL;
}
static JSValue doc_get_cookie(JSContext *ctx, JSValueConst this_val);
static JSValue doc_set_cookie(JSContext *ctx, JSValueConst this_val, JSValueConst v);
static const JSCFunctionListEntry doc_funcs[] = {
    JS_CFUNC_DEF("getElementById", 1, doc_get_by_id),
    JS_CFUNC_DEF("querySelector", 1, doc_qs),
    JS_CFUNC_DEF("querySelectorAll", 1, doc_qsa),
    JS_CGETSET_DEF("title", doc_get_title, doc_set_title),
    JS_CGETSET_DEF("body", doc_get_body, el_noop_set),
    JS_CGETSET_DEF("documentElement", doc_get_docel, el_noop_set),
    JS_CGETSET_DEF("cookie", doc_get_cookie, doc_set_cookie),
};

static void url_part(const char *url, int part, char *out, int cap) {
    /* part: 0 protocol, 1 host, 2 pathname, 3 search */
    out[0] = 0;
    const char *p = url;
    if (part == 0) {
        int i = 0; while (p[i] && p[i] != ':' && i < cap - 2) { out[i] = p[i]; i++; }
        out[i] = ':'; out[i + 1] = 0;
        return;
    }
    while (*p && *p != ':') p++;
    if (*p == ':') p++;
    if (p[0] == '/' && p[1] == '/') p += 2;
    const char *host_end = p;
    while (*host_end && *host_end != '/' && *host_end != '?' && *host_end != '#') host_end++;
    if (part == 1) {
        int i = 0; while (p + i < host_end && i < cap - 1) { out[i] = p[i]; i++; }
        out[i] = 0;
        return;
    }
    p = host_end;
    if (part == 2) {
        if (*p != '/') { s_copy(out, "/", cap); return; }
        int i = 0; while (p[i] && p[i] != '?' && p[i] != '#' && i < cap - 1) { out[i] = p[i]; i++; }
        out[i] = 0;
        return;
    }
    while (*p && *p != '?') p++;
    if (*p == '?') {
        int i = 0; while (p[i] && p[i] != '#' && i < cap - 1) { out[i] = p[i]; i++; }
        out[i] = 0;
    }
}
/* o216: document.cookie. Page host/path/scheme from browser_cur_url();
   the port is stripped (cookies key on bare host). Getter hides HttpOnly
   (net_cookie_document); setter ignores HttpOnly and rejects Secure on a
   plain-http page (net_cookie_set_js). */
static void doc_cookie_ctx(char *host, int hcap, char *path, int pcap, bool *is_secure) {
    char proto[16];
    url_part(browser_cur_url(), 0, proto, 16);
    url_part(browser_cur_url(), 1, host, hcap);
    url_part(browser_cur_url(), 2, path, pcap);
    for (int i = 0; host[i]; i++) if (host[i] == ':') { host[i] = 0; break; }
    *is_secure = (proto[0] == 'h' && proto[1] == 't' && proto[2] == 't' && proto[3] == 'p' && proto[4] == 's' && proto[5] == ':');
}
static JSValue doc_get_cookie(JSContext *ctx, JSValueConst this_val) {
    (void)this_val;
    char host[96], path[512]; bool sec = false;
    doc_cookie_ctx(host, 96, path, 512, &sec);
    static char ckbuf[1024];
    net_cookie_document(host, path, sec, ckbuf, sizeof(ckbuf));
    return JS_NewString(ctx, ckbuf);
}
static JSValue doc_set_cookie(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    (void)this_val;
    const char *s = JS_ToCString(ctx, v);
    if (s) {
        char host[96], path[512]; bool sec = false;
        doc_cookie_ctx(host, 96, path, 512, &sec);
        net_cookie_set_js(host, path, sec, s);
        JS_FreeCString(ctx, s);
    }
    return JS_UNDEFINED;
}
static JSValue loc_get_href(JSContext *ctx, JSValueConst this_val) {
    (void)this_val;
    return JS_NewString(ctx, browser_cur_url());
}
static JSValue loc_set_href(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    (void)this_val;
    const char *s = JS_ToCString(ctx, v);
    if (s) { nav_request(s); JS_FreeCString(ctx, s); }
    return JS_UNDEFINED;
}
static JSValue loc_get_part(JSContext *ctx, JSValueConst this_val, int magic) {
    (void)this_val;
    char buf[256];
    url_part(browser_cur_url(), magic, buf, 256);
    return JS_NewString(ctx, buf);
}
static JSValue loc_noop_set(JSContext *ctx, JSValueConst this_val, JSValueConst v, int magic) {
    (void)ctx; (void)this_val; (void)v; (void)magic;
    return JS_UNDEFINED;
}
static JSValue loc_reload(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    nav_request(browser_cur_url());
    return JS_UNDEFINED;
}
static JSValue loc_assign(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc >= 1) {
        const char *s = JS_ToCString(ctx, argv[0]);
        if (s) { nav_request(s); JS_FreeCString(ctx, s); }
    }
    return JS_UNDEFINED;
}
static const JSCFunctionListEntry loc_funcs[] = {
    JS_CGETSET_DEF("href", loc_get_href, loc_set_href),
    JS_CGETSET_MAGIC_DEF("protocol", loc_get_part, loc_noop_set, 0),
    JS_CGETSET_MAGIC_DEF("host", loc_get_part, loc_noop_set, 1),
    JS_CGETSET_MAGIC_DEF("pathname", loc_get_part, loc_noop_set, 2),
    JS_CGETSET_MAGIC_DEF("search", loc_get_part, loc_noop_set, 3),
    JS_CFUNC_DEF("reload", 0, loc_reload),
    JS_CFUNC_DEF("assign", 1, loc_assign),
};

/* ---------------- click dispatch ---------------- */
static bool ev_prevented;
static JSValue js_ev_prevent(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    ev_prevented = true;
    return JS_UNDEFINED;
}
/* Handler dispatch snapshot. Calling handlers[i].fn borrowed let a
   handler free its own function object mid-call: the table holds the
   ONLY reference to an inline handler, so removeEventListener /
   onclick=null / onclick=reassign inside the handler dropped the
   refcount to zero under the running frame (handler UAF hunt --
   kernel [FAULT] at one identical QuickJS rip for the onclick,
   removeEventListener and XHR repro pages). Collect first (Dup per
   handler, registration serial recorded), then call only entries
   whose registration is still live. That is also the DOM dispatch
   semantics: a listener removed or replaced during dispatch is
   skipped, and one added during dispatch is not called this round
   (the old live-table walk called same-round additions). */
typedef struct { int slot; u32 serial; JSValue fn; } hsnap_t;
static int hsnap_collect(int idx, int evtype, hsnap_t *out) {
    int n = 0;
    for (int i = 0; i < MAXHANDLERS; i++) {
        if (!handlers[i].used) continue;
        if (handler_resolve(&handlers[i]) != idx) continue;
        if (!((handlers[i].kind == 0 && handlers[i].evtype == evtype) ||
              (handlers[i].kind == 1 + evtype))) continue;
        out[n].slot = i;
        out[n].serial = handlers[i].serial;
        out[n].fn = JS_DupValue(js_ctx, handlers[i].fn);
        n++;
    }
    return n;
}
static bool hsnap_alive(hsnap_t *s, int idx) {
    handler_t *hd = &handlers[s->slot];
    return hd->used && hd->serial == s->serial
        && JS_VALUE_GET_PTR(hd->fn) == JS_VALUE_GET_PTR(s->fn)
        && handler_resolve(hd) == idx;
}

bool jsdom_on_click(int idx) {
    if (!js_ctx || idx < 0) return false;
    js_lock();   /* o151: was the last unlocked JS entry - a native click
                    ran onclick handlers on the shell thread while the
                    beat thread pumped timers on the same context */
    ev_prevented = false;
    JSValue el = js_el_obj(idx);
    JSValue ev = JS_NewObject(js_ctx);
    JS_SetPropertyStr(js_ctx, ev, "type", JS_NewString(js_ctx, "click"));
    JS_SetPropertyStr(js_ctx, ev, "target", JS_DupValue(js_ctx, el));
    JS_SetPropertyStr(js_ctx, ev, "preventDefault", JS_NewCFunction(js_ctx, js_ev_prevent, "preventDefault", 0));
    /* inline onclick attribute, called with this = the element */
    char oc[192] = "";
    browser_el_info(idx, 0, 0, 0, 0, 0, 0, oc, 192);
    if (oc[0]) {
        static char wrap[512];
        int o = 0;
        const char *pre = "(function(event){";
        for (int i = 0; pre[i]; i++) wrap[o++] = pre[i];
        for (int i = 0; oc[i] && o < 490; i++) wrap[o++] = oc[i];
        const char *post = "\n})";
        for (int i = 0; post[i]; i++) wrap[o++] = post[i];
        wrap[o] = 0;
        js_wd_arm();
        JSValue fn = JS_Eval(js_ctx, wrap, o, "onclick", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsFunction(js_ctx, fn)) {
            JSValue r = JS_Call(js_ctx, fn, el, 1, &ev);
            if (JS_IsException(r)) js_report_exception(js_ctx);
            JS_FreeValue(js_ctx, r);
        } else if (JS_IsException(fn)) js_report_exception(js_ctx);
        JS_FreeValue(js_ctx, fn);
    }
    /* registered handlers (click listeners + onclick property only;
       o193: media handlers have their own dispatch below). */
    {
        hsnap_t snap[MAXHANDLERS];
        int nsnap = hsnap_collect(idx, 0, snap);
        for (int s = 0; s < nsnap; s++) {
            if (hsnap_alive(&snap[s], idx)) {
                js_wd_arm();
                JSValue r = JS_Call(js_ctx, snap[s].fn, el, 1, &ev);
                if (JS_IsException(r)) js_report_exception(js_ctx);
                JS_FreeValue(js_ctx, r);
            }
            JS_FreeValue(js_ctx, snap[s].fn);
        }
    }
    if (js_crash_tripped()) { jsdom_crash_page(); js_unlock(); return ev_prevented; }
    JS_FreeValue(js_ctx, ev);
    JS_FreeValue(js_ctx, el);
    pump_jobs();
    bool prevented = ev_prevented;
    js_unlock();
    return prevented;
}

/* o193: fire one media event on an element (on* property + listeners
   of that type). Called from vid_pump_settle, under js_lock. */
static void jsdom_fire_media(int idx, int evtype) {
    if (!js_ctx || idx < 0) return;
    js_wd_arm();
    static const char *names[5] = { "click", "play", "pause", "ended", "error" };
    JSValue el = js_el_obj(idx);
    JSValue ev = JS_NewObject(js_ctx);
    JS_SetPropertyStr(js_ctx, ev, "type", JS_NewString(js_ctx, names[evtype]));
    JS_SetPropertyStr(js_ctx, ev, "target", JS_DupValue(js_ctx, el));
    {
        hsnap_t snap[MAXHANDLERS];
        int nsnap = hsnap_collect(idx, evtype, snap);
        for (int s = 0; s < nsnap; s++) {
            if (hsnap_alive(&snap[s], idx)) {
                JSValue r = JS_Call(js_ctx, snap[s].fn, el, 1, &ev);
                if (JS_IsException(r)) js_report_exception(js_ctx);
                JS_FreeValue(js_ctx, r);
            }
            JS_FreeValue(js_ctx, snap[s].fn);
        }
    }
    JS_FreeValue(js_ctx, ev);
    JS_FreeValue(js_ctx, el);
    pump_jobs();
}

/* o193: drain media engine events into JS handlers. Called from
   jsdom_pump (js_lock held), after ws_pump_settle. ENDED/ERROR latch
   the browser-side state first, so a handler reading video.ended
   sees the new value. */
static void vid_pump_settle(void) {
    if (!js_ctx) return;
    js_wd_arm();
    int tag, type;
    u32 gen0 = (u32)browser_layout_gen();
    for (;;) {
        if (!net_media_take_event(&tag, &type)) break;
        int elidx = browser_vid_elidx_by_tag(tag);
        int ev = -1;
        if (type == MED_EV_PLAY) ev = 1;
        else if (type == MED_EV_PAUSE) ev = 2;
        else if (type == MED_EV_ENDED) { browser_vid_note_ended(tag); ev = 3; }
        else if (type == MED_EV_ERROR) { browser_vid_note_error(tag); ev = 4; }
        else continue;
        if (elidx < 0) continue;
        jsdom_fire_media(elidx, ev);
        if ((u32)browser_layout_gen() != gen0) break;
    }
    /* o194: drain audio events the same way (ENDED/ERROR latch the
       browser-side state first, like video). */
    for (;;) {
        if (!browser_aud_take_event(&tag, &type)) break;
        int elidx = browser_aud_elidx_by_idx(tag);
        int ev = -1;
        if (type == AUD_EV_PLAY) ev = 1;
        else if (type == AUD_EV_PAUSE) ev = 2;
        else if (type == AUD_EV_ENDED) { browser_aud_note_ended(tag); ev = 3; }
        else if (type == AUD_EV_ERROR) { browser_aud_note_error(tag); ev = 4; }
        else continue;
        if (elidx < 0) continue;
        jsdom_fire_media(elidx, ev);
        if ((u32)browser_layout_gen() != gen0) break;
    }
}

/* ---------------- runtime lifecycle ---------------- */
JSContext *jsdom_context(void) {
    if (js_ctx) return js_ctx;
    js_rt = JS_NewRuntime();
    if (!js_rt) { serial_text("[JS] runtime alloc failed\r\n"); return 0; }
    JS_SetMemoryLimit(js_rt, JS_HEAP_LIMIT);
    JS_SetMaxStackSize(js_rt, JS_STACK_BUDGET); /* o151/JS-stack step: coherent with the physical host stack (1 MiB). The original 256 KiB budget never fired on a 32 KiB stack: the interpreter ran off the bottom and corrupted the adjacent PMM frame. */
    JS_SetInterruptHandler(js_rt, js_wd_interrupt, NULL);   /* B-1 watchdog */
    js_ctx = JS_NewContext(js_rt);
    if (!js_ctx) { serial_text("[JS] context alloc failed\r\n"); JS_FreeRuntime(js_rt); js_rt = 0; return 0; }
    JSValue g = JS_GetGlobalObject(js_ctx);
    JS_SetPropertyStr(js_ctx, g, "print", JS_NewCFunction(js_ctx, js_print, "print", 1));
    JS_FreeValue(js_ctx, g);
    return js_ctx;
}

void jsdom_reset(void) {
    if (js_ctx) {
        mse_pre_reset();   /* G4: drop blob: registry + MSE live list */
        for (int i = 0; i < MAXTIMERS; i++) {
            if (timers[i].active) { JS_FreeValue(js_ctx, timers[i].cb); timers[i].active = false; }
        }
        for (int i = 0; i < MAXHANDLERS; i++) {
            if (handlers[i].used) { JS_FreeValue(js_ctx, handlers[i].fn); handlers[i].used = false; }
        }
        for (int i = 0; i < MAXELC; i++) {
            if (el_cache_filled[i]) { JS_FreeValue(js_ctx, el_cache[i]); el_cache_filled[i] = false; }
            if (style_cache_filled[i]) { JS_FreeValue(js_ctx, style_cache[i]); style_cache_filled[i] = false; }
        }
        JS_FreeContext(js_ctx); js_ctx = 0;
    }
    if (js_rt) { JS_FreeRuntime(js_rt); js_rt = 0; }
    nav_req_set = false;
}

/* ---------------- localStorage (o155) ---------------- */
/* In-memory, origin-scoped (scheme://host[:port]) store. Survives page
   loads within the browser session (plain static C array, untouched by
   jsdom_reset). Disk persistence is a separate follow-up. */
#define MAXLS 128
typedef struct { char origin[96]; char key[64]; char value[256]; } ls_entry_t;
static ls_entry_t g_ls[MAXLS];
static int g_nls;
static int ls_streq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static void ls_copy(char *dst, const char *src, u32 cap) {
    u32 i = 0; while (src[i] && i + 1 < cap) { dst[i] = src[i]; i++; } dst[i] = 0;
}
static void ls_origin(char *out, int cap) {
    char proto[16]; char host[96];
    url_part(browser_cur_url(), 0, proto, 16);
    url_part(browser_cur_url(), 1, host, 96);
    out[0] = 0;
    ls_copy(out, proto, (u32)cap);
    u32 o = 0; while (out[o]) o++;
    if (o + 2 < (u32)cap) { out[o++] = '/'; out[o++] = '/'; out[o] = 0; }
    u32 i = 0; while (host[i] && o + 1 < (u32)cap) { out[o++] = host[i]; i++; }
    out[o] = 0;
}
static int ls_find(const char *origin, const char *key) {
    for (int i = 0; i < g_nls; i++)
        if (ls_streq(g_ls[i].origin, origin) && ls_streq(g_ls[i].key, key)) return i;
    return -1;
}
static int ls_count(const char *origin) {
    int n = 0;
    for (int i = 0; i < g_nls; i++) if (ls_streq(g_ls[i].origin, origin)) n++;
    return n;
}
/* o181: localStorage disk persistence (/WEBDATA/LS.DB via webdata_save/load
 * in net.c). Load is lazy (first LS op of the boot) and sets g_nls
 * deterministically; save is immediate after every mutation.
 * JS ops run on the browser/beat thread, never under net_rx_lock, so
 * the sleeping fs_lock inside webdata_save/load is safe here. */
#define LSPERSIST_MAGIC 0x4C535052u   /* "LSPR" */
static u32 g_lspersist_magic;   /* checked, never trusted (.bss may be dirty) */
static int g_ls_loaded;
static u8 ls_scratch[12 + MAXLS * (u32)sizeof(ls_entry_t) + 32];
static void ls_persist_ensure(void){
    if (g_lspersist_magic != LSPERSIST_MAGIC) { g_lspersist_magic = LSPERSIST_MAGIC; g_ls_loaded = 0; }
}
static void ls_load_once(void){
    ls_persist_ensure();
    if (g_ls_loaded) return;
    g_ls_loaded = 1;
    u32 n = 0;
    int r = webdata_load("/WEBDATA/LS.DB", "LSDB1", (u32)sizeof(ls_entry_t), MAXLS, g_ls, &n, ls_scratch, sizeof(ls_scratch));
    if (r == 1) { g_nls = (int)n; serial_text("[WEBDATA] ls load ok n="); serial_hex32(n); serial_text("\r\n"); }
    else { g_nls = 0; if (r < 0) serial_text("[WEBDATA] ls load corrupt, empty\r\n"); else serial_text("[WEBDATA] ls load no file, empty\r\n"); }
}
static void ls_save(void){
    ls_persist_ensure();
    if (!g_ls_loaded) return;
    if (!webdata_save("/WEBDATA/LS.DB", "LSDB1", (u32)g_nls, (u32)sizeof(ls_entry_t), g_ls, ls_scratch, sizeof(ls_scratch)))
        serial_text("[WEBDATA] ls save FAILED\r\n");
}
static JSValue js_ls_setitem(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 2) return JS_UNDEFINED;
    ls_load_once();
    const char *k = JS_ToCString(ctx, argv[0]);
    const char *v = JS_ToCString(ctx, argv[1]);
    if (!k || !v) { if (k) JS_FreeCString(ctx, k); if (v) JS_FreeCString(ctx, v); return JS_UNDEFINED; }
    char origin[96]; ls_origin(origin, 96);
    int idx = ls_find(origin, k);
    if (idx < 0) {
        if (g_nls >= MAXLS) { /* full: evict oldest entry of this origin, else oldest overall */
            int ev = -1;
            for (int i = 0; i < g_nls; i++) if (ls_streq(g_ls[i].origin, origin)) { ev = i; break; }
            if (ev < 0) ev = 0;
            for (int j = ev + 1; j < g_nls; j++) g_ls[j - 1] = g_ls[j];
            g_nls--;
        }
        idx = g_nls++;
        ls_copy(g_ls[idx].origin, origin, 96);
        ls_copy(g_ls[idx].key, k, 64);
    }
    ls_copy(g_ls[idx].value, v, 256);
    ls_save();   /* o181: immediate write-back */
    JS_FreeCString(ctx, k); JS_FreeCString(ctx, v);
    return JS_UNDEFINED;
}
static JSValue js_ls_getitem(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_NULL;
    const char *k = JS_ToCString(ctx, argv[0]);
    if (!k) return JS_NULL;
    ls_load_once();
    char origin[96]; ls_origin(origin, 96);
    int idx = ls_find(origin, k);
    JS_FreeCString(ctx, k);
    if (idx < 0) return JS_NULL;
    return JS_NewString(ctx, g_ls[idx].value);
}
static JSValue js_ls_removeitem(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_UNDEFINED;
    const char *k = JS_ToCString(ctx, argv[0]);
    if (!k) return JS_UNDEFINED;
    ls_load_once();
    char origin[96]; ls_origin(origin, 96);
    int idx = ls_find(origin, k);
    JS_FreeCString(ctx, k);
    if (idx >= 0) { for (int j = idx + 1; j < g_nls; j++) g_ls[j - 1] = g_ls[j]; g_nls--; ls_save(); }   /* o181: immediate write-back */
    return JS_UNDEFINED;
}
static JSValue js_ls_clear(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    ls_load_once();
    char origin[96]; ls_origin(origin, 96);
    int w = 0;
    for (int i = 0; i < g_nls; i++) if (!ls_streq(g_ls[i].origin, origin)) g_ls[w++] = g_ls[i];
    g_nls = w;
    ls_save();   /* o181: immediate write-back */
    return JS_UNDEFINED;
}
static JSValue js_ls_key(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_NULL;
    int idx = 0; JS_ToInt32(ctx, &idx, argv[0]);
    if (idx < 0) return JS_NULL;
    ls_load_once();
    char origin[96]; ls_origin(origin, 96);
    int n = 0;
    for (int i = 0; i < g_nls; i++) {
        if (!ls_streq(g_ls[i].origin, origin)) continue;
        if (n == idx) return JS_NewString(ctx, g_ls[i].key);
        n++;
    }
    return JS_NULL;
}
static JSValue js_ls_get_length(JSContext *ctx, JSValueConst this_val) {
    (void)this_val;
    ls_load_once();
    char origin[96]; ls_origin(origin, 96);
    return JS_NewInt32(ctx, ls_count(origin));
}
static const JSCFunctionListEntry ls_funcs[] = {
    JS_CFUNC_DEF("setItem", 2, js_ls_setitem),
    JS_CFUNC_DEF("getItem", 1, js_ls_getitem),
    JS_CFUNC_DEF("removeItem", 1, js_ls_removeitem),
    JS_CFUNC_DEF("clear", 0, js_ls_clear),
    JS_CFUNC_DEF("key", 1, js_ls_key),
    JS_CGETSET_DEF("length", js_ls_get_length, el_noop_set),
};


/* ---------------- sessionStorage (o189) ---------------- */
/* Same origin-scoped shape as localStorage (o155/o181), but memory
   only: no /WEBDATA/ file, no load/save. Survives page loads within
   the boot; a reboot starts empty. One tab, so one table. */
#define SS_MAGIC 0x53535052u   /* "SSPR" */
static ls_entry_t g_ss[MAXLS];
static int g_nss;
static u32 g_ss_magic;
static void ss_ensure(void) {
    if (g_ss_magic != SS_MAGIC) { g_ss_magic = SS_MAGIC; g_nss = 0; }
}
static int ss_find(const char *origin, const char *key) {
    for (int i = 0; i < g_nss; i++)
        if (ls_streq(g_ss[i].origin, origin) && ls_streq(g_ss[i].key, key)) return i;
    return -1;
}
static int ss_count(const char *origin) {
    int n = 0;
    for (int i = 0; i < g_nss; i++) if (ls_streq(g_ss[i].origin, origin)) n++;
    return n;
}
static JSValue js_ss_setitem(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 2) return JS_UNDEFINED;
    ss_ensure();
    const char *k = JS_ToCString(ctx, argv[0]);
    const char *v = JS_ToCString(ctx, argv[1]);
    if (!k || !v) { if (k) JS_FreeCString(ctx, k); if (v) JS_FreeCString(ctx, v); return JS_UNDEFINED; }
    char origin[96]; ls_origin(origin, 96);
    int idx = ss_find(origin, k);
    if (idx < 0) {
        if (g_nss >= MAXLS) { /* full: evict oldest entry of this origin, else oldest overall */
            int ev = -1;
            for (int i = 0; i < g_nss; i++) if (ls_streq(g_ss[i].origin, origin)) { ev = i; break; }
            if (ev < 0) ev = 0;
            for (int j = ev + 1; j < g_nss; j++) g_ss[j - 1] = g_ss[j];
            g_nss--;
        }
        idx = g_nss++;
        ls_copy(g_ss[idx].origin, origin, 96);
        ls_copy(g_ss[idx].key, k, 64);
    }
    ls_copy(g_ss[idx].value, v, 256);
    JS_FreeCString(ctx, k); JS_FreeCString(ctx, v);
    return JS_UNDEFINED;
}
static JSValue js_ss_getitem(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_NULL;
    const char *k = JS_ToCString(ctx, argv[0]);
    if (!k) return JS_NULL;
    ss_ensure();
    char origin[96]; ls_origin(origin, 96);
    int idx = ss_find(origin, k);
    JS_FreeCString(ctx, k);
    if (idx < 0) return JS_NULL;
    return JS_NewString(ctx, g_ss[idx].value);
}
static JSValue js_ss_removeitem(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_UNDEFINED;
    const char *k = JS_ToCString(ctx, argv[0]);
    if (!k) return JS_UNDEFINED;
    ss_ensure();
    char origin[96]; ls_origin(origin, 96);
    int idx = ss_find(origin, k);
    JS_FreeCString(ctx, k);
    if (idx >= 0) { for (int j = idx + 1; j < g_nss; j++) g_ss[j - 1] = g_ss[j]; g_nss--; }
    return JS_UNDEFINED;
}
static JSValue js_ss_clear(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    ss_ensure();
    char origin[96]; ls_origin(origin, 96);
    int w = 0;
    for (int i = 0; i < g_nss; i++) if (!ls_streq(g_ss[i].origin, origin)) g_ss[w++] = g_ss[i];
    g_nss = w;
    return JS_UNDEFINED;
}
static JSValue js_ss_key(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_NULL;
    int idx = 0; JS_ToInt32(ctx, &idx, argv[0]);
    if (idx < 0) return JS_NULL;
    ss_ensure();
    char origin[96]; ls_origin(origin, 96);
    int n = 0;
    for (int i = 0; i < g_nss; i++) {
        if (!ls_streq(g_ss[i].origin, origin)) continue;
        if (n == idx) return JS_NewString(ctx, g_ss[i].key);
        n++;
    }
    return JS_NULL;
}
static JSValue js_ss_get_length(JSContext *ctx, JSValueConst this_val) {
    (void)this_val;
    ss_ensure();
    char origin[96]; ls_origin(origin, 96);
    return JS_NewInt32(ctx, ss_count(origin));
}
static const JSCFunctionListEntry ss_funcs[] = {
    JS_CFUNC_DEF("setItem", 2, js_ss_setitem),
    JS_CFUNC_DEF("getItem", 1, js_ss_getitem),
    JS_CFUNC_DEF("removeItem", 1, js_ss_removeitem),
    JS_CFUNC_DEF("clear", 0, js_ss_clear),
    JS_CFUNC_DEF("key", 1, js_ss_key),
    JS_CGETSET_DEF("length", js_ss_get_length, el_noop_set),
};

/* ------------------------------------------------------------------ */
/* o185: IndexedDB (basic)                                            */
/* Promise-shaped API, synchronously settled (resp_text pattern):
   the disk work happens inside the JS call, on the browser/beat
   thread, never under net_rx_lock (same as localStorage). No pump
   settle path is needed: there are no outstanding requests across
   a page reset, because every op completes before it returns.
   C state lives in a static table (survives jsdom_reset, like
   g_ls); JS wrappers only hold a slot index. Disk format, per DB:
   /IDB/<sha256(origin NUL dbname)[0:32 hex]>.IDB
     [magic "IDB1"][u32 fmtver=1][u32 dbver][u32 count]
     [u32 klen][key bytes][u32 vlen][value JSON bytes] * count
     [SHA-256 32B over everything before it]
   Load verifies magic / fmtver / count / exact total length / SHA;
   any failure discards the whole file to an empty store and prints
   "[IDB] load corrupt, empty" (o181 discipline). Save assembles
   the file in a malloc'd buffer, writes <path>.TMP, then fs_rename
   atomically replaces the live file (ext2_rename replaces an
   existing target). Single object store per database in this step;
   transactions / indexes / cursors / multi-store / version upgrade
   events / event-style IDBRequest are NOT done (booked for later).
   Values are JSON-serializable only (JS_JSONStringify); Blob /
   ArrayBuffer values are rejected (booked with the o186 Blob step).
   Keys are strings or numbers, canonicalised to C strings
   (numbers via JS_ToCString, e.g. 42 -> "42"); key required.
   Quotas: 8 MiB per origin, 32 MiB global; bytes per record =
   klen + vlen + 16. Errors reject with an Error whose message
   starts with the spec error name (QuotaExceededError etc.);
   a DOMException class is a later step.                           */
/* ------------------------------------------------------------------ */
#define IDB_MAX_DBS 8
#define IDB_MAX_RECS 256
#define IDB_MAX_KEY 64
#define IDB_MAX_VAL (256u * 1024u)
#define IDB_QUOTA_ORIGIN (8u * 1024u * 1024u)
#define IDB_QUOTA_GLOBAL (32u * 1024u * 1024u)
#define IDB_STATIC_MAGIC 0x49444231u   /* "IDB1" */
typedef struct { char key[IDB_MAX_KEY]; char *val; u32 vlen; } idb_rec_t;
typedef struct {
    bool used;
    bool loaded;
    bool closed;
    char origin[96];
    char db[64];
    char store[64];
    u32 dbver;
    idb_rec_t recs[IDB_MAX_RECS];
    int nrecs;
    u32 bytes;   /* sum of klen+vlen+16 over records */
} idb_db_t;
static idb_db_t g_idb[IDB_MAX_DBS];
static u32 g_idb_magic;
static JSClassID idb_db_class_id, idb_store_class_id;
typedef struct { int db; } idb_ref_t;
typedef struct { int db; char store[64]; bool readonly; } idb_store_ref_t;

static void idb_init_once(void) {
    if (g_idb_magic == IDB_STATIC_MAGIC) return;
    memset(g_idb, 0, sizeof(g_idb));
    g_idb_magic = IDB_STATIC_MAGIC;
}
static void idb_put32(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }
static u32 idb_get32(const u8 *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static void idb_free_recs(idb_db_t *d) {
    for (int i = 0; i < d->nrecs; i++) { if (d->recs[i].val) { free(d->recs[i].val); d->recs[i].val = 0; } }
    d->nrecs = 0; d->bytes = 0;
}
static void idb_hex32(const char *origin, const char *dbname, char out[33]) {
    sha256_ctx cx; sha256_init(&cx);
    sha256_update(&cx, origin, (u64)s_len(origin));
    u8 z = 0; sha256_update(&cx, &z, 1);
    sha256_update(&cx, dbname, (u64)s_len(dbname));
    u8 dg[32]; sha256_final(&cx, dg);
    static const char *hx = "0123456789abcdef";
    for (int i = 0; i < 16; i++) { out[i * 2] = hx[dg[i] >> 4]; out[i * 2 + 1] = hx[dg[i] & 15]; }
    out[32] = 0;
}
static void idb_path(const char *origin, const char *dbname, char *out, int cap, bool tmp) {
    char h[33]; idb_hex32(origin, dbname, h);
    ls_copy(out, "/IDB/", (u32)cap);
    u32 o = 0; while (out[o]) o++;
    u32 i = 0; while (h[i] && o + 1 < (u32)cap) out[o++] = h[i++];
    const char *suf = tmp ? ".TMP" : ".IDB";
    i = 0; while (suf[i] && o + 1 < (u32)cap) out[o++] = suf[i++];
    out[o] = 0;
}
static int idb_find(idb_db_t *d, const char *key) {
    for (int i = 0; i < d->nrecs; i++) if (ls_streq(d->recs[i].key, key)) return i;
    return -1;
}
static u32 idb_origin_bytes(const char *origin) {
    u32 t = 0;
    for (int i = 0; i < IDB_MAX_DBS; i++) if (g_idb[i].used && ls_streq(g_idb[i].origin, origin)) t += g_idb[i].bytes;
    return t;
}
static u32 idb_global_bytes(void) {
    u32 t = 0;
    for (int i = 0; i < IDB_MAX_DBS; i++) if (g_idb[i].used) t += g_idb[i].bytes;
    return t;
}
static void idb_load_once(idb_db_t *d) {
    if (d->loaded) return;
    d->loaded = true;
    char path[128]; idb_path(d->origin, d->db, path, sizeof(path), false);
    bool isdir = false; u64 size = 0;
    if (!fs_path_info64(path, &isdir, &size)) { serial_text("[IDB] load no file, empty\r\n"); return; }
    if (isdir || size < 48 || size > (u64)IDB_QUOTA_ORIGIN + 4096) goto corrupt;
    u8 *buf = (u8 *)malloc((size_t)size);
    if (!buf) goto corrupt;
    u64 got = 0;
    if (!fs_read_file(path, buf, size, &got) || got != size) { free(buf); goto corrupt; }
    if (buf[0] != 'I' || buf[1] != 'D' || buf[2] != 'B' || buf[3] != '1') { free(buf); goto corrupt; }
    if (idb_get32(buf + 4) != 1) { free(buf); goto corrupt; }
    {
        u32 dbver = idb_get32(buf + 8);
        u32 count = idb_get32(buf + 12);
        if (count > IDB_MAX_RECS) { free(buf); goto corrupt; }
        sha256_ctx cx; sha256_init(&cx); sha256_update(&cx, buf, size - 32);
        u8 dg[32]; sha256_final(&cx, dg);
        for (int i = 0; i < 32; i++) if (dg[i] != buf[size - 32 + i]) { free(buf); goto corrupt; }
        u64 off = 16;
        int n = 0; u32 bytes = 0;
        bool bad = false;
        while (n < (int)count) {
            if (off + 8 > size - 32) { bad = true; break; }
            u32 klen = idb_get32(buf + off); off += 4;
            if (klen > IDB_MAX_KEY - 1) { bad = true; break; }
            if (off + klen + 4 > size - 32) { bad = true; break; }
            u32 vlen = idb_get32(buf + off + klen);
            if (vlen > IDB_MAX_VAL) { bad = true; break; }
            if (off + klen + 4 + vlen > size - 32) { bad = true; break; }
            ls_copy(d->recs[n].key, "", 64);
            for (u32 k = 0; k < klen; k++) d->recs[n].key[k] = (char)buf[off + k];
            d->recs[n].key[klen] = 0;
            off += klen + 4;
            char *v = (char *)malloc(vlen + 1);
            if (!v) { bad = true; break; }
            if (vlen) memcpy(v, buf + off, vlen);
            v[vlen] = 0;
            d->recs[n].val = v; d->recs[n].vlen = vlen;
            off += vlen;
            bytes += klen + vlen + 16;
            n++;
        }
        if (bad || off != size - 32) {
            for (int i = 0; i < n; i++) { if (d->recs[i].val) free(d->recs[i].val); d->recs[i].val = 0; }
            d->nrecs = 0; d->bytes = 0;
            free(buf);
            goto corrupt;
        }
        d->dbver = dbver;
        d->nrecs = n; d->bytes = bytes;
        free(buf);
        serial_text("[IDB] load ok n="); serial_hex32((u32)n); serial_text("\r\n");
        return;
    }
corrupt:
    d->nrecs = 0; d->bytes = 0;
    serial_text("[IDB] load corrupt, empty\r\n");
}
static bool idb_save(idb_db_t *d) {
    u64 total = 16ull + 32;
    for (int i = 0; i < d->nrecs; i++) total += 8ull + (u64)s_len(d->recs[i].key) + d->recs[i].vlen;
    u8 *buf = (u8 *)malloc((size_t)total);
    if (!buf) { serial_text("[IDB] save FAILED\r\n"); return false; }
    buf[0] = 'I'; buf[1] = 'D'; buf[2] = 'B'; buf[3] = '1';
    idb_put32(buf + 4, 1); idb_put32(buf + 8, d->dbver); idb_put32(buf + 12, (u32)d->nrecs);
    u64 off = 16;
    for (int i = 0; i < d->nrecs; i++) {
        u32 kl = (u32)s_len(d->recs[i].key);
        idb_put32(buf + off, kl); off += 4;
        if (kl) memcpy(buf + off, d->recs[i].key, kl); off += kl;
        idb_put32(buf + off, d->recs[i].vlen); off += 4;
        if (d->recs[i].vlen) memcpy(buf + off, d->recs[i].val, d->recs[i].vlen); off += d->recs[i].vlen;
    }
    sha256_ctx cx; sha256_init(&cx); sha256_update(&cx, buf, off);
    u8 dg[32]; sha256_final(&cx, dg);
    memcpy(buf + off, dg, 32); off += 32;
    (void)fs_mkdir("/IDB");
    char tmp[128]; idb_path(d->origin, d->db, tmp, sizeof(tmp), true);
    bool ok = fs_write_file(tmp, buf, total);
    if (ok) {
        char fin[128]; idb_path(d->origin, d->db, fin, sizeof(fin), false);
        ok = fs_rename(tmp, fin);
        if (!ok) fs_unlink(tmp);
    }
    free(buf);
    if (!ok) { serial_text("[IDB] save FAILED\r\n"); return false; }
    serial_text("[IDB] save ok n="); serial_hex32((u32)d->nrecs);
    serial_text(" bytes="); serial_hex32((u32)total); serial_text("\r\n");
    return true;
}
/* err: 0 ok, 1 version (requested < stored), 2 no free slot.
   has_ver=false means "open with the current version" (spec default). */
static idb_db_t *idb_open_db(const char *origin, const char *dbname, u32 reqver, bool has_ver, int *err) {
    idb_init_once();
    for (int i = 0; i < IDB_MAX_DBS; i++) {
        if (g_idb[i].used && ls_streq(g_idb[i].origin, origin) && ls_streq(g_idb[i].db, dbname)) {
            idb_db_t *d = &g_idb[i];
            idb_load_once(d);
            d->closed = false;
            if (has_ver && reqver < d->dbver) { *err = 1; return 0; }
            if (has_ver && reqver > d->dbver) { d->dbver = reqver; idb_save(d); }
            *err = 0; return d;
        }
    }
    for (int i = 0; i < IDB_MAX_DBS; i++) {
        if (!g_idb[i].used) {
            idb_db_t *d = &g_idb[i];
            memset(d, 0, sizeof(*d));
            d->used = true; d->loaded = false; d->closed = false;
            ls_copy(d->origin, origin, 96);
            ls_copy(d->db, dbname, 64);
            d->dbver = has_ver ? reqver : 1;
            idb_load_once(d);
            if (has_ver && reqver < d->dbver) { *err = 1; return 0; }
            if (has_ver && reqver > d->dbver) { d->dbver = reqver; idb_save(d); }
            *err = 0; return d;
        }
    }
    *err = 2; return 0;
}
static idb_db_t *idb_slot(int idx) {
    if (idx < 0 || idx >= IDB_MAX_DBS) return 0;
    if (!g_idb[idx].used) return 0;
    return &g_idb[idx];
}
static bool idb_key_string(JSContext *ctx, JSValueConst v, char *out, int cap) {
    if (JS_IsString(v)) {
        size_t len = 0;
        const char *s = JS_ToCStringLen(ctx, &len, v);
        if (!s) return false;
        if (len > (size_t)(cap - 1)) { JS_FreeCString(ctx, s); return false; }
        ls_copy(out, s, (u32)cap);
        JS_FreeCString(ctx, s);
        return true;
    }
    if (JS_IsNumber(v)) {
        const char *s = JS_ToCString(ctx, v);
        if (!s) return false;
        ls_copy(out, s, (u32)cap);
        JS_FreeCString(ctx, s);
        return true;
    }
    return false;
}
static JSValue idb_reject(JSContext *ctx, JSValue *resolving, const char *msg) {
    JSValue err = JS_NewError(ctx);
    JS_SetPropertyStr(ctx, err, "message", JS_NewString(ctx, msg));
    JSValue ret = JS_Call(ctx, resolving[1], JS_UNDEFINED, 1, &err);
    JS_FreeValue(ctx, ret);
    JS_FreeValue(ctx, err);
    return JS_UNDEFINED;
}
static JSValue idb_resolve(JSContext *ctx, JSValue *resolving, JSValue v) {
    JSValue ret = JS_Call(ctx, resolving[0], JS_UNDEFINED, 1, &v);
    JS_FreeValue(ctx, ret);
    return JS_UNDEFINED;
}
static JSValue idb_new_promise(JSContext *ctx, JSValue *resolving) {
    return JS_NewPromiseCapability(ctx, resolving);
}
static void idb_finish_promise(JSContext *ctx, JSValue *resolving) {
    JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]);
}

/* ---------------- indexedDB global ---------------- */
static void idb_db_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    idb_ref_t *r = (idb_ref_t *)JS_GetOpaque(val, idb_db_class_id);
    if (r) free(r);
}
static void idb_store_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    idb_store_ref_t *r = (idb_store_ref_t *)JS_GetOpaque(val, idb_store_class_id);
    if (r) free(r);
}
static JSValue js_idb_open(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    JSValue resolving[2];
    JSValue promise = idb_new_promise(ctx, resolving);
    if (JS_IsException(promise)) return promise;
    if (argc < 1 || !JS_IsString(argv[0])) {
        idb_reject(ctx, resolving, "TypeError: indexedDB.open(name) requires a string name");
        idb_finish_promise(ctx, resolving); return promise;
    }
    const char *nm = JS_ToCString(ctx, argv[0]);
    if (!nm || !nm[0]) {
        if (nm) JS_FreeCString(ctx, nm);
        idb_reject(ctx, resolving, "TypeError: indexedDB.open(name) requires a non-empty name");
        idb_finish_promise(ctx, resolving); return promise;
    }
    u32 reqver = 1; bool has_ver = false;
    if (argc >= 2 && JS_IsNumber(argv[1])) {
        int32_t v = 0;
        if (JS_ToInt32(ctx, &v, argv[1]) == 0 && v > 0) { reqver = (u32)v; has_ver = true; }
    }
    char dbname[64]; ls_copy(dbname, nm, 64);
    JS_FreeCString(ctx, nm);
    char origin[96]; ls_origin(origin, 96);
    int err = 0;
    idb_db_t *d = idb_open_db(origin, dbname, reqver, has_ver, &err);
    if (!d) {
        idb_reject(ctx, resolving, err == 1 ? "VersionError: requested version is lower than the existing version" : "UnknownError: too many open databases");
        idb_finish_promise(ctx, resolving); return promise;
    }
    JSValue o = JS_NewObjectClass(ctx, idb_db_class_id);
    if (JS_IsException(o)) {
        idb_reject(ctx, resolving, "UnknownError: cannot create database object");
        idb_finish_promise(ctx, resolving); return promise;
    }
    idb_ref_t *r = (idb_ref_t *)malloc(sizeof(*r));
    if (!r) {
        JS_FreeValue(ctx, o);
        idb_reject(ctx, resolving, "UnknownError: out of memory");
        idb_finish_promise(ctx, resolving); return promise;
    }
    r->db = (int)(d - g_idb);
    JS_SetOpaque(o, r);
    idb_resolve(ctx, resolving, o);
    JS_FreeValue(ctx, o);
    idb_finish_promise(ctx, resolving);
    return promise;
}
static JSValue js_idb_delete_db(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    JSValue resolving[2];
    JSValue promise = idb_new_promise(ctx, resolving);
    if (JS_IsException(promise)) return promise;
    if (argc < 1 || !JS_IsString(argv[0])) {
        idb_reject(ctx, resolving, "TypeError: indexedDB.deleteDatabase(name) requires a string name");
        idb_finish_promise(ctx, resolving); return promise;
    }
    const char *nm = JS_ToCString(ctx, argv[0]);
    if (!nm) {
        idb_reject(ctx, resolving, "TypeError: indexedDB.deleteDatabase(name) requires a string name");
        idb_finish_promise(ctx, resolving); return promise;
    }
    char dbname[64]; ls_copy(dbname, nm, 64);
    JS_FreeCString(ctx, nm);
    char origin[96]; ls_origin(origin, 96);
    idb_init_once();
    for (int i = 0; i < IDB_MAX_DBS; i++) {
        if (g_idb[i].used && ls_streq(g_idb[i].origin, origin) && ls_streq(g_idb[i].db, dbname)) {
            idb_free_recs(&g_idb[i]);
            memset(&g_idb[i], 0, sizeof(g_idb[i]));
            break;
        }
    }
    char path[128]; idb_path(origin, dbname, path, sizeof(path), false);
    (void)fs_unlink(path);
    serial_text("[IDB] deleteDatabase "); serial_text(dbname); serial_text("\r\n");
    idb_resolve(ctx, resolving, JS_UNDEFINED);
    idb_finish_promise(ctx, resolving);
    return promise;
}
static const JSCFunctionListEntry idb_funcs[] = {
    JS_CFUNC_DEF("open", 2, js_idb_open),
    JS_CFUNC_DEF("deleteDatabase", 1, js_idb_delete_db),
};

/* ---------------- IDBDatabase ---------------- */
static JSValue idb_db_transaction(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    idb_ref_t *r = (idb_ref_t *)JS_GetOpaque(this_val, idb_db_class_id);
    if (!r) return JS_ThrowTypeError(ctx, "IndexedDB: bad database object");
    idb_db_t *d = idb_slot(r->db);
    if (!d || d->closed) return JS_ThrowTypeError(ctx, "InvalidStateError: database is closed");
    if (argc < 1 || !JS_IsString(argv[0])) return JS_ThrowTypeError(ctx, "TypeError: transaction(store) requires a store name");
    const char *sn = JS_ToCString(ctx, argv[0]);
    if (!sn || !sn[0]) {
        if (sn) JS_FreeCString(ctx, sn);
        return JS_ThrowTypeError(ctx, "TypeError: transaction(store) requires a non-empty store name");
    }
    size_t sl = 0; while (sn[sl]) sl++;
    if (sl > 63) { JS_FreeCString(ctx, sn); return JS_ThrowTypeError(ctx, "TypeError: store name too long"); }
    if (d->store[0] && !ls_streq(d->store, sn)) {
        JS_FreeCString(ctx, sn);
        return JS_ThrowTypeError(ctx, "NotSupportedError: this build has a single object store per database");
    }
    if (!d->store[0]) ls_copy(d->store, sn, 64);
    bool ro = true; /* default mode is readonly */
    if (argc >= 2 && JS_IsString(argv[1])) {
        const char *m = JS_ToCString(ctx, argv[1]);
        if (m) {
            if (ls_streq(m, "readwrite")) ro = false;
            else if (!ls_streq(m, "readonly")) {
                JS_FreeCString(ctx, m); JS_FreeCString(ctx, sn);
                return JS_ThrowTypeError(ctx, "TypeError: unknown transaction mode");
            }
            JS_FreeCString(ctx, m);
        }
    }
    JSValue o = JS_NewObjectClass(ctx, idb_store_class_id);
    if (JS_IsException(o)) { JS_FreeCString(ctx, sn); return o; }
    idb_store_ref_t *sr = (idb_store_ref_t *)malloc(sizeof(*sr));
    if (!sr) { JS_FreeCString(ctx, sn); JS_FreeValue(ctx, o); return JS_ThrowTypeError(ctx, "IndexedDB: out of memory"); }
    sr->db = r->db; ls_copy(sr->store, d->store, 64); sr->readonly = ro;
    JS_FreeCString(ctx, sn);
    JS_SetOpaque(o, sr);
    return o;
}
static JSValue idb_db_close(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    idb_ref_t *r = (idb_ref_t *)JS_GetOpaque(this_val, idb_db_class_id);
    if (!r) return JS_UNDEFINED;
    idb_db_t *d = idb_slot(r->db);
    if (d) d->closed = true;
    return JS_UNDEFINED;
}
static JSValue idb_db_get_name(JSContext *ctx, JSValueConst this_val) {
    idb_ref_t *r = (idb_ref_t *)JS_GetOpaque(this_val, idb_db_class_id);
    if (!r) return JS_NewString(ctx, "");
    idb_db_t *d = idb_slot(r->db);
    if (!d) return JS_NewString(ctx, "");
    return JS_NewString(ctx, d->db);
}
static JSValue idb_db_get_version(JSContext *ctx, JSValueConst this_val) {
    idb_ref_t *r = (idb_ref_t *)JS_GetOpaque(this_val, idb_db_class_id);
    if (!r) return JS_NewInt32(ctx, 0);
    idb_db_t *d = idb_slot(r->db);
    if (!d) return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, (int32_t)d->dbver);
}
static const JSCFunctionListEntry idb_db_proto_funcs[] = {
    JS_CFUNC_DEF("transaction", 2, idb_db_transaction),
    JS_CFUNC_DEF("close", 0, idb_db_close),
    JS_CGETSET_DEF("name", idb_db_get_name, el_noop_set),
    JS_CGETSET_DEF("version", idb_db_get_version, el_noop_set),
};

/* ---------------- IDBObjectStore ---------------- */
static idb_db_t *idb_store_db(JSContext *ctx, JSValueConst this_val, idb_store_ref_t **out) {
    (void)ctx;
    idb_store_ref_t *sr = (idb_store_ref_t *)JS_GetOpaque(this_val, idb_store_class_id);
    if (!sr) return 0;
    idb_db_t *d = idb_slot(sr->db);
    if (!d || d->closed) return 0;
    if (!ls_streq(d->store, sr->store)) return 0;
    char origin[96]; ls_origin(origin, 96);
    if (!ls_streq(d->origin, origin)) return 0;
    if (out) *out = sr;
    return d;
}
static JSValue idb_store_put_impl(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv, bool is_add) {
    idb_store_ref_t *sr = 0;
    idb_db_t *d = idb_store_db(ctx, this_val, &sr);
    JSValue resolving[2];
    JSValue promise = idb_new_promise(ctx, resolving);
    if (JS_IsException(promise)) return promise;
    if (!d) {
        idb_reject(ctx, resolving, "InvalidStateError: object store is not usable");
        idb_finish_promise(ctx, resolving); return promise;
    }
    if (sr->readonly) {
        idb_reject(ctx, resolving, "ReadOnlyError: transaction is readonly");
        idb_finish_promise(ctx, resolving); return promise;
    }
    if (argc < 1) {
        idb_reject(ctx, resolving, "TypeError: put(value) requires a value");
        idb_finish_promise(ctx, resolving); return promise;
    }
    char key[64];
    if (argc < 2 || !idb_key_string(ctx, argv[1], key, 64)) {
        idb_reject(ctx, resolving, "TypeError: put(value, key) requires a string or number key");
        idb_finish_promise(ctx, resolving); return promise;
    }
    JSValue js = JS_JSONStringify(ctx, argv[0], JS_UNDEFINED, JS_UNDEFINED);
    if (JS_IsException(js)) {
        JSValue exc = JS_GetException(ctx);
        JSValue ret = JS_Call(ctx, resolving[1], JS_UNDEFINED, 1, &exc);
        JS_FreeValue(ctx, ret); JS_FreeValue(ctx, exc);
        idb_finish_promise(ctx, resolving); return promise;
    }
    if (!JS_IsString(js)) {
        JS_FreeValue(ctx, js);
        idb_reject(ctx, resolving, "TypeError: value is not JSON-serializable");
        idb_finish_promise(ctx, resolving); return promise;
    }
    size_t vl = 0;
    const char *vs = JS_ToCStringLen(ctx, &vl, js);
    if (!vs) {
        JS_FreeValue(ctx, js);
        idb_reject(ctx, resolving, "UnknownError: cannot read value");
        idb_finish_promise(ctx, resolving); return promise;
    }
    if (vl > IDB_MAX_VAL) {
        JS_FreeCString(ctx, vs); JS_FreeValue(ctx, js);
        idb_reject(ctx, resolving, "QuotaExceededError: value exceeds 256 KiB");
        idb_finish_promise(ctx, resolving); return promise;
    }
    int idx = idb_find(d, key);
    if (is_add && idx >= 0) {
        JS_FreeCString(ctx, vs); JS_FreeValue(ctx, js);
        idb_reject(ctx, resolving, "ConstraintError: key already exists");
        idb_finish_promise(ctx, resolving); return promise;
    }
    if (idx < 0 && d->nrecs >= IDB_MAX_RECS) {
        JS_FreeCString(ctx, vs); JS_FreeValue(ctx, js);
        idb_reject(ctx, resolving, "QuotaExceededError: object store is full (256 records)");
        idb_finish_promise(ctx, resolving); return promise;
    }
    u32 old_bytes = idx >= 0 ? (u32)(s_len(d->recs[idx].key) + d->recs[idx].vlen + 16) : 0;
    u32 new_bytes = (u32)(s_len(key) + vl + 16);
    if (idb_origin_bytes(d->origin) - old_bytes + new_bytes > IDB_QUOTA_ORIGIN ||
        idb_global_bytes() - old_bytes + new_bytes > IDB_QUOTA_GLOBAL) {
        JS_FreeCString(ctx, vs); JS_FreeValue(ctx, js);
        idb_reject(ctx, resolving, "QuotaExceededError: quota exceeded");
        idb_finish_promise(ctx, resolving); return promise;
    }
    char *copy = (char *)malloc(vl + 1);
    if (!copy) {
        JS_FreeCString(ctx, vs); JS_FreeValue(ctx, js);
        idb_reject(ctx, resolving, "UnknownError: out of memory");
        idb_finish_promise(ctx, resolving); return promise;
    }
    if (vl) memcpy(copy, vs, vl);
    copy[vl] = 0;
    JS_FreeCString(ctx, vs); JS_FreeValue(ctx, js);
    if (idx < 0) { idx = d->nrecs++; ls_copy(d->recs[idx].key, key, 64); d->recs[idx].val = 0; d->recs[idx].vlen = 0; }
    else if (d->recs[idx].val) { free(d->recs[idx].val); d->recs[idx].val = 0; }
    d->recs[idx].val = copy; d->recs[idx].vlen = (u32)vl;
    d->bytes = d->bytes - old_bytes + new_bytes;
    (void)idb_save(d);
    JSValue kv = JS_NewString(ctx, key);
    idb_resolve(ctx, resolving, kv);
    JS_FreeValue(ctx, kv);
    idb_finish_promise(ctx, resolving);
    return promise;
}
static JSValue idb_store_put(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    return idb_store_put_impl(ctx, this_val, argc, argv, false);
}
static JSValue idb_store_add(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    return idb_store_put_impl(ctx, this_val, argc, argv, true);
}
static JSValue idb_store_get(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    idb_store_ref_t *sr = 0;
    idb_db_t *d = idb_store_db(ctx, this_val, &sr);
    JSValue resolving[2];
    JSValue promise = idb_new_promise(ctx, resolving);
    if (JS_IsException(promise)) return promise;
    if (!d) {
        idb_reject(ctx, resolving, "InvalidStateError: object store is not usable");
        idb_finish_promise(ctx, resolving); return promise;
    }
    char key[64];
    if (argc < 1 || !idb_key_string(ctx, argv[0], key, 64)) {
        idb_reject(ctx, resolving, "TypeError: get(key) requires a string or number key");
        idb_finish_promise(ctx, resolving); return promise;
    }
    int idx = idb_find(d, key);
    if (idx < 0) {
        idb_resolve(ctx, resolving, JS_UNDEFINED);
        idb_finish_promise(ctx, resolving); return promise;
    }
    JSValue v = JS_ParseJSON(ctx, d->recs[idx].val, d->recs[idx].vlen, "<idb>");
    if (JS_IsException(v)) {
        JSValue exc = JS_GetException(ctx);
        JSValue ret = JS_Call(ctx, resolving[1], JS_UNDEFINED, 1, &exc);
        JS_FreeValue(ctx, ret); JS_FreeValue(ctx, exc);
        idb_finish_promise(ctx, resolving); return promise;
    }
    idb_resolve(ctx, resolving, v);
    JS_FreeValue(ctx, v);
    idb_finish_promise(ctx, resolving);
    return promise;
}
static JSValue idb_store_delete(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    idb_store_ref_t *sr = 0;
    idb_db_t *d = idb_store_db(ctx, this_val, &sr);
    JSValue resolving[2];
    JSValue promise = idb_new_promise(ctx, resolving);
    if (JS_IsException(promise)) return promise;
    if (!d) {
        idb_reject(ctx, resolving, "InvalidStateError: object store is not usable");
        idb_finish_promise(ctx, resolving); return promise;
    }
    if (sr->readonly) {
        idb_reject(ctx, resolving, "ReadOnlyError: transaction is readonly");
        idb_finish_promise(ctx, resolving); return promise;
    }
    char key[64];
    if (argc < 1 || !idb_key_string(ctx, argv[0], key, 64)) {
        idb_reject(ctx, resolving, "TypeError: delete(key) requires a string or number key");
        idb_finish_promise(ctx, resolving); return promise;
    }
    int idx = idb_find(d, key);
    if (idx >= 0) {
        d->bytes -= (u32)(s_len(d->recs[idx].key) + d->recs[idx].vlen + 16);
        if (d->recs[idx].val) free(d->recs[idx].val);
        for (int j = idx + 1; j < d->nrecs; j++) d->recs[j - 1] = d->recs[j];
        d->nrecs--;
        (void)idb_save(d);
    }
    idb_resolve(ctx, resolving, JS_UNDEFINED);
    idb_finish_promise(ctx, resolving);
    return promise;
}
static JSValue idb_store_getall(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    idb_store_ref_t *sr = 0;
    idb_db_t *d = idb_store_db(ctx, this_val, &sr);
    JSValue resolving[2];
    JSValue promise = idb_new_promise(ctx, resolving);
    if (JS_IsException(promise)) return promise;
    if (!d) {
        idb_reject(ctx, resolving, "InvalidStateError: object store is not usable");
        idb_finish_promise(ctx, resolving); return promise;
    }
    JSValue arr = JS_NewArray(ctx);
    if (JS_IsException(arr)) {
        idb_reject(ctx, resolving, "UnknownError: cannot create array");
        idb_finish_promise(ctx, resolving); return promise;
    }
    for (int i = 0; i < d->nrecs; i++) {
        JSValue v = JS_ParseJSON(ctx, d->recs[i].val, d->recs[i].vlen, "<idb>");
        if (JS_IsException(v)) { JS_FreeValue(ctx, v); continue; }
        /* JS_SetPropertyUint32 CONSUMES v (takes ownership); do NOT free it
           afterwards -- freeing here double-frees the parsed value (run2
           #PF: heap header poisoned, malloc_usable_size(-4)). */
        JS_SetPropertyUint32(ctx, arr, (u32)i, v);
    }
    idb_resolve(ctx, resolving, arr);
    JS_FreeValue(ctx, arr);
    idb_finish_promise(ctx, resolving);
    return promise;
}
static JSValue idb_store_clear(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    idb_store_ref_t *sr = 0;
    idb_db_t *d = idb_store_db(ctx, this_val, &sr);
    JSValue resolving[2];
    JSValue promise = idb_new_promise(ctx, resolving);
    if (JS_IsException(promise)) return promise;
    if (!d) {
        idb_reject(ctx, resolving, "InvalidStateError: object store is not usable");
        idb_finish_promise(ctx, resolving); return promise;
    }
    if (sr->readonly) {
        idb_reject(ctx, resolving, "ReadOnlyError: transaction is readonly");
        idb_finish_promise(ctx, resolving); return promise;
    }
    idb_free_recs(d);
    (void)idb_save(d);
    idb_resolve(ctx, resolving, JS_UNDEFINED);
    idb_finish_promise(ctx, resolving);
    return promise;
}
static JSValue idb_store_count(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    idb_store_ref_t *sr = 0;
    idb_db_t *d = idb_store_db(ctx, this_val, &sr);
    JSValue resolving[2];
    JSValue promise = idb_new_promise(ctx, resolving);
    if (JS_IsException(promise)) return promise;
    if (!d) {
        idb_reject(ctx, resolving, "InvalidStateError: object store is not usable");
        idb_finish_promise(ctx, resolving); return promise;
    }
    JSValue n = JS_NewInt32(ctx, d->nrecs);
    idb_resolve(ctx, resolving, n);
    JS_FreeValue(ctx, n);
    idb_finish_promise(ctx, resolving);
    return promise;
}
static const JSCFunctionListEntry idb_store_proto_funcs[] = {
    JS_CFUNC_DEF("put", 2, idb_store_put),
    JS_CFUNC_DEF("add", 2, idb_store_add),
    JS_CFUNC_DEF("get", 1, idb_store_get),
    JS_CFUNC_DEF("delete", 1, idb_store_delete),
    JS_CFUNC_DEF("getAll", 0, idb_store_getall),
    JS_CFUNC_DEF("clear", 0, idb_store_clear),
    JS_CFUNC_DEF("count", 0, idb_store_count),
};

/* ---------------- fetch / Response (o156) ---------------- */
/* fetch() returns a Promise<Response>. The transfer itself is synchronous
   (net_http_get_cb/post_cb block on the browser thread, like the browser's
   own fetch_once); the Promise API is real - .then callbacks run via
   pump_jobs() after the eval, as with any QuickJS promise. Redirects are
   followed (<=5 hops, POST turns into GET like the browser's own loader).
   XHR is a separate follow-up. */
/* o216: lazy stream slots. stream_idx is -1 until Response.body (or a
   body drain) first needs it; ajob_tag/live identify the filling job;
   body_obj caches the built stream JS object. */
typedef struct { char *body; u32 len; int status; char headers[1024]; int stream_idx; int ajob_tag; bool live; JSValue body_obj; } resp_t;
/* o215: defined after the stream block (resp_* call it before then). */
static JSValue resp_maybe_drain(JSContext *ctx, resp_t *r, int kind);
/* o214: defined later (Blob section / XHR section). */
static JSValue blob_from_bytes(JSContext *ctx, const u8 *data, u32 len, const char *type);
static JSValue headers_new(JSContext *ctx, const char *raw);
static JSClassID resp_class_id;
static void resp_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    resp_t *r = (resp_t *)JS_GetOpaque(val, resp_class_id);
    if (r) { if (!JS_IsUndefined(r->body_obj)) JS_FreeValue(js_ctx, r->body_obj); if (r->body) free(r->body); free(r); }
}
static JSValue resp_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    resp_t *r = (resp_t *)JS_GetOpaque(this_val, resp_class_id);
    { JSValue d = resp_maybe_drain(ctx, r, 0); if (!JS_IsUndefined(d)) return d; }
    JSValue resolving[2];
    JSValue promise = JS_NewPromiseCapability(ctx, resolving);
    if (JS_IsException(promise)) return promise;
    JSValue v = (r && r->body) ? JS_NewStringLen(ctx, r->body, r->len) : JS_NewString(ctx, "");
    JSValue ret = JS_Call(ctx, resolving[0], JS_UNDEFINED, 1, &v);
    JS_FreeValue(ctx, ret);
    JS_FreeValue(ctx, v);
    JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]);
    return promise;
}
static JSValue resp_json(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    resp_t *r = (resp_t *)JS_GetOpaque(this_val, resp_class_id);
    { JSValue d = resp_maybe_drain(ctx, r, 1); if (!JS_IsUndefined(d)) return d; }
    JSValue resolving[2];
    JSValue promise = JS_NewPromiseCapability(ctx, resolving);
    if (JS_IsException(promise)) return promise;
    JSValue v = (r && r->body && r->len) ? JS_ParseJSON(ctx, r->body, r->len, "<fetch>") : JS_NULL;
    if (JS_IsException(v)) {
        JSValue exc = JS_GetException(ctx);
        JSValue ret = JS_Call(ctx, resolving[1], JS_UNDEFINED, 1, &exc);
        JS_FreeValue(ctx, ret);
        JS_FreeValue(ctx, exc);
    } else {
        JSValue ret = JS_Call(ctx, resolving[0], JS_UNDEFINED, 1, &v);
        JS_FreeValue(ctx, ret);
        JS_FreeValue(ctx, v);
    }
    JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]);
    return promise;
}
/* o214: Response.arrayBuffer() / blob() — same promise shape as text(). */
static JSValue resp_arraybuffer(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    resp_t *r = (resp_t *)JS_GetOpaque(this_val, resp_class_id);
    { JSValue d = resp_maybe_drain(ctx, r, 2); if (!JS_IsUndefined(d)) return d; }
    JSValue resolving[2];
    JSValue promise = JS_NewPromiseCapability(ctx, resolving);
    if (JS_IsException(promise)) return promise;
    JSValue v = JS_NewArrayBufferCopy(ctx, (const u8 *)(r && r->body ? r->body : ""), r ? r->len : 0);
    JSValue ret = JS_Call(ctx, resolving[0], JS_UNDEFINED, 1, &v);
    JS_FreeValue(ctx, ret);
    JS_FreeValue(ctx, v);
    JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]);
    return promise;
}
static JSValue resp_blob(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    resp_t *r = (resp_t *)JS_GetOpaque(this_val, resp_class_id);
    { JSValue d = resp_maybe_drain(ctx, r, 3); if (!JS_IsUndefined(d)) return d; }
    JSValue resolving[2];
    JSValue promise = JS_NewPromiseCapability(ctx, resolving);
    if (JS_IsException(promise)) return promise;
    JSValue v = blob_from_bytes(ctx, (const u8 *)(r && r->body ? r->body : 0), r ? r->len : 0, 0);
    JSValue ret = JS_Call(ctx, resolving[0], JS_UNDEFINED, 1, &v);
    JS_FreeValue(ctx, ret);
    JS_FreeValue(ctx, v);
    JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]);
    return promise;
}
static JSValue resp_get_body(JSContext *ctx, JSValueConst this_val);
static bool resp_ensure_stream(resp_t *r);
static const JSCFunctionListEntry resp_proto_funcs[] = {
    JS_CGETSET_DEF("body", resp_get_body, NULL),
    JS_CFUNC_DEF("text", 0, resp_text),
    JS_CFUNC_DEF("json", 0, resp_json),
    JS_CFUNC_DEF("arrayBuffer", 0, resp_arraybuffer),
    JS_CFUNC_DEF("blob", 0, resp_blob),
};

/* ---------------- o215: ReadableStream (minimal subset) ----------------
   fetch() Response.body is a stream over the ajob's live buffer
   (a->ab.buf). The buffer is owned by resp_t (freed by resp_finalizer);
   the stream entry only borrows the pointer and tracks the live length
   via &a->ab.len while the job fills it, then via final_len once done.
   Lifetime chain: ajob --DupValue--> stream JS object --DupValue-->
   Response JS object, so a Response cannot be collected while its job
   is still filling the buffer (no use-after-free on the live buffer).
   The stream pool slot is freed by the stream finalizer; the buffer is
   NEVER freed here. read() delivers at most 64 KiB per call as an
   ArrayBuffer (minimal subset: value is an ArrayBuffer, not a
   Uint8Array; wrap with new Uint8Array(value) to index bytes).
   text()/json()/arrayBuffer()/blob() on a live stream register a
   pending drain resolved by stream_pump when the transfer finishes;
   on failure the drain rejects (a partial body is never returned).
   Known boundary: dropping a Response while a body drain is pending
   strands that promise (keep the Response alive until it settles). */
#define MAXSTREAM 32
#define STREAM_CHUNK (64u * 1024u)
#define STREAM_DRAIN_MAX 4
typedef struct {
    bool used;
    char *buf;              /* borrowed: ajob ab.buf, then resp_t body */
    u32 *live_len;          /* &ajob ab.len while filling, else NULL */
    u32 final_len;          /* length once done (or partial length on fail) */
    u32 cap;                /* == FETCH_CAP */
    bool done; bool failed;
    u32 read_off;           /* bytes consumed by read() */
    int readers;            /* live reader objects (locked) */
    JSValue read_res[2]; bool read_pending;
    JSValue drain_res[STREAM_DRAIN_MAX][2];
    u8 drain_kind[STREAM_DRAIN_MAX];   /* 0=text 1=json 2=arraybuffer 3=blob */
    bool drain_used[STREAM_DRAIN_MAX];
    bool exposed;           /* a Response body property was built from it */
    JSValue resp_obj;       /* DupValue of the Response (lifetime anchor) */
} stream_t;
static stream_t streams[MAXSTREAM];
static JSClassID stream_class_id;
static JSClassID reader_class_id;

static stream_t *stream_get(int idx) {
    if (idx < 0 || idx >= MAXSTREAM || !streams[idx].used) return 0;
    return &streams[idx];
}
/* o216: forward (defined before ajob_settle_one; used by the lazy body getter). */
static void stream_abandon(int idx);
/* o215: allocate a pool slot over a live fetch buffer. Returns idx or -1. */
static int stream_alloc(char *buf, u32 *live_len, u32 cap) {
    for (int i = 0; i < MAXSTREAM; i++) if (!streams[i].used) {
        stream_t *st = &streams[i];
        memset(st, 0, sizeof(*st));
        st->used = true;
        st->buf = buf; st->live_len = live_len; st->cap = cap;
        st->resp_obj = JS_UNDEFINED;
        return i;
    }
    return -1;
}
/* o215: sink for a streaming fetch. Compacts bytes already consumed by
   read() so a slow reader does not stall the transfer at FETCH_CAP. */
static bool stream_sink(void *c, const u8 *data, u32 n) {
    stream_t *st = (stream_t *)c;
    if (!st || !st->used || st->done || st->failed) return false;
    u32 len = st->live_len ? *st->live_len : st->final_len;
    if (st->read_off > 0) {
        if (st->read_off >= len) { st->read_off = 0; len = 0; }
        else {
            /* forward copy: dst (buf) is below src (buf+read_off) */
            u32 n = len - st->read_off;
            for (u32 k = 0; k < n; k++) st->buf[k] = st->buf[st->read_off + k];
            len -= st->read_off; st->read_off = 0;
        }
        if (st->live_len) *st->live_len = len;
    }
    if (len + n > st->cap) return false;
    memcpy(st->buf + len, data, n);
    if (st->live_len) *st->live_len = len + n;
    else st->final_len = len + n;
    return true;
}
static void stream_reset(int idx) {
    stream_t *st = stream_get(idx);
    if (!st) return;
    if (st->live_len) *st->live_len = 0;
    st->final_len = 0; st->read_off = 0; st->done = false; st->failed = false;
}
static void stream_mark_done(int idx, u32 final_len) {
    stream_t *st = stream_get(idx);
    if (!st) return;
    st->final_len = final_len; st->done = true; st->live_len = 0;
}
static void stream_mark_failed(int idx) {
    stream_t *st = stream_get(idx);
    if (!st) return;
    if (st->live_len) st->final_len = *st->live_len;
    st->failed = true; st->live_len = 0;
}
static void stream_resolve(JSContext *ctx, JSValue *resolving, JSValue v) {
    JSValue ret = JS_Call(ctx, resolving[0], JS_UNDEFINED, 1, &v);
    JS_FreeValue(ctx, ret);
    JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]);
}
static void stream_reject(JSContext *ctx, JSValue *resolving, const char *msg) {
    JS_ThrowTypeError(ctx, "%s", msg);
    JSValue e = JS_GetException(ctx);
    JSValue ret = JS_Call(ctx, resolving[1], JS_UNDEFINED, 1, &e);
    JS_FreeValue(ctx, ret);
    JS_FreeValue(ctx, e);
    JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]);
}
/* o215: build a body value from the stream's (final) buffer, mirroring
   the resp_* constructors. Only called once done. */
static JSValue stream_build_value(JSContext *ctx, stream_t *st, int kind) {
    const u8 *buf = (const u8 *)(st->buf ? st->buf : "");
    u32 len = st->final_len;
    if (kind == 0) return JS_NewStringLen(ctx, (const char *)buf, len);
    if (kind == 1) return len ? JS_ParseJSON(ctx, (const char *)buf, len, "<fetch>") : JS_NULL;
    if (kind == 2) return JS_NewArrayBufferCopy(ctx, buf, len);
    return blob_from_bytes(ctx, buf, len, 0);
}
/* o215: register a pending body drain (text/json/arrayBuffer/blob while
   the stream is still live). Returns the promise, or an exception. */
static JSValue stream_drain_register(JSContext *ctx, stream_t *st, int kind) {
    JSValue resolving[2];
    JSValue promise = JS_NewPromiseCapability(ctx, resolving);
    if (JS_IsException(promise)) return promise;
    for (int d = 0; d < STREAM_DRAIN_MAX; d++) if (!st->drain_used[d]) {
        st->drain_used[d] = true; st->drain_kind[d] = (u8)kind;
        st->drain_res[d][0] = JS_DupValue(ctx, resolving[0]);
        st->drain_res[d][1] = JS_DupValue(ctx, resolving[1]);
        JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]);
        return promise;
    }
    JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]);
    return JS_ThrowTypeError(ctx, "too many pending body reads");
}
/* o215: pump pending reads/drains. Called from ajob_pump_settle (which
   runs under js_lock inside jsdom_pump). */
static void stream_pump(void) {
    JSContext *ctx = js_ctx;
    for (int i = 0; i < MAXSTREAM; i++) {
        stream_t *st = &streams[i];
        if (!st->used) continue;
        u32 len = st->live_len ? *st->live_len : st->final_len;
        if (st->read_pending) {
            u32 avail = (len > st->read_off) ? (len - st->read_off) : 0;
            if (avail > 0) {
                u32 n = avail > STREAM_CHUNK ? STREAM_CHUNK : avail;
                JSValue v = JS_NewArrayBufferCopy(ctx, (const u8 *)st->buf + st->read_off, n);
                if (JS_IsException(v)) {
                    JSValue e = JS_GetException(ctx);
                    JSValue ret = JS_Call(ctx, st->read_res[1], JS_UNDEFINED, 1, &e);
                    JS_FreeValue(ctx, ret); JS_FreeValue(ctx, e);
                    JS_FreeValue(ctx, st->read_res[0]); JS_FreeValue(ctx, st->read_res[1]);
                    st->read_pending = false;
                } else {
                    JSValue res = JS_NewObject(ctx);
                    if (JS_IsException(res)) {
                        JSValue e = JS_GetException(ctx);
                        JSValue ret = JS_Call(ctx, st->read_res[1], JS_UNDEFINED, 1, &e);
                        JS_FreeValue(ctx, ret); JS_FreeValue(ctx, e);
                        JS_FreeValue(ctx, st->read_res[0]); JS_FreeValue(ctx, st->read_res[1]);
                        JS_FreeValue(ctx, v);
                        st->read_pending = false;
                    } else {
                        st->read_off += n;
                        JS_SetPropertyStr(ctx, res, "done", JS_NewBool(ctx, false));
                        /* o215 F1: the setter consumes v (o185 rule) -- never free it again */
                        JS_SetPropertyStr(ctx, res, "value", v);
                        stream_resolve(ctx, st->read_res, res);
                        JS_FreeValue(ctx, res);
                        st->read_pending = false;
                    }
                }
            } else if (st->done) {
                JSValue res = JS_NewObject(ctx);
                if (JS_IsException(res)) {
                    JSValue e = JS_GetException(ctx);
                    JSValue ret = JS_Call(ctx, st->read_res[1], JS_UNDEFINED, 1, &e);
                    JS_FreeValue(ctx, ret); JS_FreeValue(ctx, e);
                    JS_FreeValue(ctx, st->read_res[0]); JS_FreeValue(ctx, st->read_res[1]);
                    st->read_pending = false;
                } else {
                    JS_SetPropertyStr(ctx, res, "done", JS_NewBool(ctx, true));
                    JS_SetPropertyStr(ctx, res, "value", JS_UNDEFINED);
                    stream_resolve(ctx, st->read_res, res);
                    JS_FreeValue(ctx, res);
                    st->read_pending = false;
                }
            } else if (st->failed) {
                stream_reject(ctx, st->read_res, "stream failed");
                st->read_pending = false;
            }
        }
        for (int d = 0; d < STREAM_DRAIN_MAX; d++) {
            if (!st->drain_used[d]) continue;
            if (st->done) {
                JSValue v = stream_build_value(ctx, st, st->drain_kind[d]);
                if (JS_IsException(v)) {
                    JSValue e = JS_GetException(ctx);
                    JSValue ret = JS_Call(ctx, st->drain_res[d][1], JS_UNDEFINED, 1, &e);
                    JS_FreeValue(ctx, ret); JS_FreeValue(ctx, e);
                    JS_FreeValue(ctx, st->drain_res[d][0]); JS_FreeValue(ctx, st->drain_res[d][1]);
                } else {
                    stream_resolve(ctx, st->drain_res[d], v);
                    JS_FreeValue(ctx, v);
                }
                st->drain_used[d] = false;
            } else if (st->failed) {
                stream_reject(ctx, st->drain_res[d], "stream failed");
                st->drain_used[d] = false;
            }
        }
    }
}
typedef struct { int idx; JSValue stream_obj; bool released; } reader_t;
static void stream_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    int idx = (int)(intptr_t)JS_GetOpaque(val, stream_class_id);
    stream_t *st = stream_get(idx);
    if (!st) return;
    /* The buffer belongs to resp_t (or the ajob); never freed here. The
       pending promises are abandoned (their owner dropped the stream). */
    if (st->read_pending) {
        JS_FreeValue(js_ctx, st->read_res[0]); JS_FreeValue(js_ctx, st->read_res[1]);
        st->read_pending = false;
    }
    for (int d = 0; d < STREAM_DRAIN_MAX; d++) if (st->drain_used[d]) {
        JS_FreeValue(js_ctx, st->drain_res[d][0]); JS_FreeValue(js_ctx, st->drain_res[d][1]);
        st->drain_used[d] = false;
    }
    if (!JS_IsUndefined(st->resp_obj)) JS_FreeValue(js_ctx, st->resp_obj);
    memset(st, 0, sizeof(*st));
}
static void reader_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    reader_t *rd = (reader_t *)JS_GetOpaque(val, reader_class_id);
    if (!rd) return;
    stream_t *st = stream_get(rd->idx);
    if (st && st->readers > 0) st->readers--;
    JS_FreeValue(js_ctx, rd->stream_obj);
    free(rd);
}
static JSValue stream_get_reader(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    int idx = (int)(intptr_t)JS_GetOpaque(this_val, stream_class_id);
    stream_t *st = stream_get(idx);
    if (!st) return JS_ThrowTypeError(ctx, "stream closed");
    if (st->readers > 0) return JS_ThrowTypeError(ctx, "stream locked");
    reader_t *rd = (reader_t *)malloc(sizeof(reader_t));
    if (!rd) return JS_ThrowTypeError(ctx, "out of memory");
    rd->idx = idx; rd->stream_obj = JS_DupValue(ctx, this_val); rd->released = false;
    st->readers++;
    JSValue obj = JS_NewObjectClass(ctx, reader_class_id);
    JS_SetOpaque(obj, rd);
    return obj;
}
static JSValue stream_get_locked(JSContext *ctx, JSValueConst this_val) {
    int idx = (int)(intptr_t)JS_GetOpaque(this_val, stream_class_id);
    stream_t *st = stream_get(idx);
    return JS_NewBool(ctx, st ? st->readers > 0 : false);
}
static const JSCFunctionListEntry stream_proto_funcs[] = {
    JS_CFUNC_DEF("getReader", 0, stream_get_reader),
    JS_CGETSET_DEF("locked", stream_get_locked, NULL),
};
static JSValue reader_read(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    reader_t *rd = (reader_t *)JS_GetOpaque(this_val, reader_class_id);
    JSValue resolving[2];
    JSValue promise = JS_NewPromiseCapability(ctx, resolving);
    if (JS_IsException(promise)) return promise;
    stream_t *st = rd ? stream_get(rd->idx) : 0;
    if (!rd || rd->released || !st) {
        stream_reject(ctx, resolving, "reader released");
        return promise;
    }
    if (st->read_pending) {
        stream_reject(ctx, resolving, "read already pending");
        return promise;
    }
    st->read_res[0] = JS_DupValue(ctx, resolving[0]);
    st->read_res[1] = JS_DupValue(ctx, resolving[1]);
    st->read_pending = true;
    JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]);
    return promise;
}
static JSValue reader_release(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    reader_t *rd = (reader_t *)JS_GetOpaque(this_val, reader_class_id);
    if (rd) rd->released = true;
    return JS_UNDEFINED;
}
static const JSCFunctionListEntry reader_proto_funcs[] = {
    JS_CFUNC_DEF("read", 0, reader_read),
    JS_CFUNC_DEF("releaseLock", 0, reader_release),
};
/* o215: create the JS stream object for pool slot idx. */
static JSValue stream_new_object(JSContext *ctx, int idx) {
    JSValue obj = JS_NewObjectClass(ctx, stream_class_id);
    if (JS_IsException(obj)) return obj;
    JS_SetOpaque(obj, (void *)(intptr_t)idx);
    return obj;
}
/* o215: if the Response's stream is still live, text()/json()/
   arrayBuffer()/blob() register a pending drain (resolved by
   stream_pump at completion) instead of reading a partial body.
   Returns JS_UNDEFINED when no drain applies (done / no stream). */
static JSValue resp_maybe_drain(JSContext *ctx, resp_t *r, int kind) {
    if (!r) return JS_UNDEFINED;
    if (r->stream_idx < 0) {
        if (!r->live) return JS_UNDEFINED;   /* settled: read r->body directly */
        if (!resp_ensure_stream(r)) {
            JSValue resolving[2];
            JSValue promise = JS_NewPromiseCapability(ctx, resolving);
            if (JS_IsException(promise)) return promise;
            stream_reject(ctx, resolving, "too many streams");
            return promise;
        }
    }
    stream_t *st = stream_get(r->stream_idx);
    if (!st || st->done) return JS_UNDEFINED;
    if (st->failed) {
        JSValue resolving[2];
        JSValue promise = JS_NewPromiseCapability(ctx, resolving);
        if (JS_IsException(promise)) return promise;
        stream_reject(ctx, resolving, "stream failed");
        return promise;
    }
    return stream_drain_register(ctx, st, kind);
}
#define FETCH_CAP (512u * 1024u)
/* big-response: response bodies grow geometrically from FETCH_CAP
   to BODY_CAP_MAX -- the source ceiling: a body must materialize
   as one JS string/ArrayBuffer in renderer memory, and the host
   fetch proxy (sbx_lx_host.c) is aligned to the same ceiling.
   Beyond it the sink refuses and the transfer fails honestly;
   a response is never silently truncated. */
#define BODY_CAP_MAX (32u * 1024u * 1024u)
typedef struct { char *buf; u32 len; u32 cap; } fetch_body_t;
static bool body_grow(char **buf, u32 len, u32 *cap, u32 need) {
    u32 nc;
    char *nb;
    if (need <= *cap) return true;
    if (need > BODY_CAP_MAX) return false;
    nc = *cap ? *cap : FETCH_CAP;
    while (nc < need) { nc *= 2; if (nc > BODY_CAP_MAX) { nc = BODY_CAP_MAX; break; } }
    nb = (char *)malloc(nc + 1);
    if (!nb) return false;
    if (*buf) { memcpy(nb, *buf, len); free(*buf); }
    nb[len] = 0;
    *buf = nb; *cap = nc;
    return true;
}
static bool fetch_sink(void *c, const u8 *data, u32 n) {
    fetch_body_t *f = (fetch_body_t *)c;
    if (f->len + n > f->cap && !body_grow(&f->buf, f->len, &f->cap, f->len + n)) return false;
    memcpy(f->buf + f->len, data, n);
    f->len += n;
    return true;
}
/* o216: Response.body getter — the stream slot is allocated on first
   access only. Live: ensure the job's stream (resp_ensure_stream) and
   cache it. Settled: build a done stream over the Response's own
   buffer (no job involved). */
static JSValue resp_get_body(JSContext *ctx, JSValueConst this_val) {
    resp_t *r = (resp_t *)JS_GetOpaque(this_val, resp_class_id);
    if (!r) return JS_UNDEFINED;
    if (!JS_IsUndefined(r->body_obj)) return JS_DupValue(ctx, r->body_obj);
    if (r->live) {
        if (!resp_ensure_stream(r)) return JS_ThrowTypeError(ctx, "too many streams");
        return JS_DupValue(ctx, r->body_obj);
    }
    int idx = stream_alloc(r->body, 0, FETCH_CAP);
    if (idx < 0) { JS_RunGC(js_rt); idx = stream_alloc(r->body, 0, FETCH_CAP); }
    if (idx < 0) return JS_ThrowTypeError(ctx, "too many streams");
    stream_t *st = stream_get(idx);
    if (st) { st->final_len = r->len; st->done = true; }
    JSValue obj = stream_new_object(ctx, idx);
    if (JS_IsException(obj)) { JSValue e = JS_GetException(ctx); JS_FreeValue(ctx, e); stream_abandon(idx); return JS_ThrowTypeError(ctx, "too many streams"); }
    if (st) { st->exposed = true; st->resp_obj = JS_DupValue(ctx, this_val); }
    r->stream_idx = idx;
    r->body_obj = JS_DupValue(ctx, obj);
    return obj;
}
static bool fetch_is_redirect(int st) { return st == 301 || st == 302 || st == 303 || st == 307 || st == 308; }
/* o182: fetch_reject never frees resolving -- the caller owns those
   values (js_fetch frees the originals directly; the settle path
   frees the table's copies via ajob_free_slot). Freeing here used to
   double-free in both paths (run2 guest freeze, 5th A2 fetch). */
/* o214: reject with an explicit error name (AbortError, TimeoutError,
   TypeError for CORS). fetch_reject below keeps the old shape. */
static JSValue fetch_reject_named(JSContext *ctx, JSValue *resolving, const char *name, const char *msg) {
    JSValue err = JS_NewError(ctx);
    JS_SetPropertyStr(ctx, err, "name", JS_NewString(ctx, name));
    JS_SetPropertyStr(ctx, err, "message", JS_NewString(ctx, msg));
    JSValue ret = JS_Call(ctx, resolving[1], JS_UNDEFINED, 1, &err);
    JS_FreeValue(ctx, ret);
    JS_FreeValue(ctx, err);
    return JS_UNDEFINED;
}
static JSValue fetch_reject(JSContext *ctx, JSValue *resolving, const char *msg) {
    JSValue err = JS_NewError(ctx);
    JS_SetPropertyStr(ctx, err, "message", JS_NewString(ctx, msg));
    JSValue ret = JS_Call(ctx, resolving[1], JS_UNDEFINED, 1, &err);
    JS_FreeValue(ctx, ret);
    JS_FreeValue(ctx, err);
    return JS_UNDEFINED; /* caller returns the promise, not this */
}
/* ---------------- o214: CORS / site helpers ---------------- */
/* Forward: defined in the XHR section (o189). */
static const char *xhr_find_header(const char *hdrs, const char *name);
/* Page origin as scheme://host[:port] (port only when non-default).
   Empty when the page has no http(s) URL (about: pages): such pages
   are treated as cross-origin to everything. */
static void page_origin(char *out, u32 cap) {
    out[0] = 0;
    url_parts_t p;
    if (!url_parse(browser_cur_url(), &p)) return;
    u32 i = 0; const char *s = p.scheme;
    while (*s && i + 1 < cap) out[i++] = *s++;
    const char *sep = "://";
    while (*sep && i + 1 < cap) out[i++] = *sep++;
    s = p.host;
    while (*s && i + 1 < cap) out[i++] = *s++;
    if (p.port != url_default_port(p.scheme)) {
        char rb[8]; int ri = 0; u32 v = p.port;
        if (!v) rb[ri++] = '0';
        while (v) { rb[ri++] = (char)('0' + v % 10); v /= 10; }
        if (i + 1 < cap) out[i++] = ':';
        while (ri && i + 1 < cap) out[i++] = rb[--ri];
    }
    out[i] = 0;
}
static bool streq_l(const char *a, const char *b) {
    if (!a || !b) return false;
    u32 i = 0; while (a[i] && b[i]) { if (a[i] != b[i]) return false; i++; }
    return a[i] == 0 && b[i] == 0;
}
/* o214: CORS simple-request test over a "Name: value\r\n" header block.
   Fills nonsimple with the comma-separated lowercased names of every
   non-simple header (for the preflight Access-Control-Request-Headers).
   Simple method: GET/HEAD/POST. Simple headers: Accept, Accept-Language,
   Content-Language, Content-Type with one of the three values. */
static bool cors_is_simple(const char *method, const char *hdrs, char *nonsimple, u32 cap) {
    if (nonsimple && cap) nonsimple[0] = 0;
    bool m_simple = false;
    if (method) {
        if ((method[0]=='G'||method[0]=='g')&&(method[1]=='E'||method[1]=='e')&&(method[2]=='T'||method[2]=='t')&&!method[3]) m_simple = true;
        else if ((method[0]=='H'||method[0]=='h')&&(method[1]=='E'||method[1]=='e')&&(method[2]=='A'||method[2]=='a')&&(method[3]=='D'||method[3]=='d')&&!method[4]) m_simple = true;
        else if ((method[0]=='P'||method[0]=='p')&&(method[1]=='O'||method[1]=='o')&&(method[2]=='S'||method[2]=='s')&&(method[3]=='T'||method[3]=='t')&&!method[4]) m_simple = true;
    }
    if (!m_simple) return false;
    bool all_simple = true;
    if (hdrs && hdrs[0]) {
        const char *p = hdrs;
        while (*p) {
            const char *e = p; while (*e && *e != '\n') e++;
            const char *colon = p; while (colon < e && *colon != ':') colon++;
            if (colon < e) {
                char name[64]; u32 ni = 0;
                for (const char *k = p; k < colon && ni < 63; k++) { char c = *k; if (c >= 'A' && c <= 'Z') c += 32; name[ni++] = c; }
                name[ni] = 0;
                bool ok = false;
                if (streq_l(name, "accept") || streq_l(name, "accept-language") || streq_l(name, "content-language")) ok = true;
                else if (streq_l(name, "content-type")) {
                    const char *v = colon + 1; while (*v == ' ' || *v == '\t') v++;
                    char val[64]; u32 vi = 0;
                    while (v < e && *v != ';' && *v != '\r' && vi < 63) { char c = *v; if (c >= 'A' && c <= 'Z') c += 32; val[vi++] = c; v++; }
                    while (vi && (val[vi-1] == ' ' || val[vi-1] == '\t')) vi--;
                    val[vi] = 0;
                    if (streq_l(val, "application/x-www-form-urlencoded") || streq_l(val, "multipart/form-data") || streq_l(val, "text/plain")) ok = true;
                }
                if (!ok) {
                    all_simple = false;
                    if (nonsimple && cap) {
                        u32 o = 0; while (nonsimple[o]) o++;
                        if (o && o + 1 < cap) nonsimple[o++] = ',';
                        for (u32 k = 0; k < ni && o + 1 < cap; k++) nonsimple[o++] = name[k];
                        nonsimple[o] = 0;
                    }
                }
            }
            p = *e ? e + 1 : e;
        }
    }
    return all_simple;
}
/* o214: preflight response validation. allow_origin must equal the page
   origin, or be "*" when no credentials are sent; allow_methods must
   list the method (or "*"); allow_headers must list every non-simple
   header name (or "*"). */
static bool cors_list_has(const char *list, const char *name) {
    if (!list || !name) return false;
    if (list[0] == '*' && (list[1] == 0 || list[1] == '\r' || list[1] == '\n')) return true;
    u32 nl = 0; while (name[nl]) nl++;
    const char *p = list;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (!*p || *p == '\r' || *p == '\n') break;
        const char *e = p; while (*e && *e != ',' && *e != '\r' && *e != '\n') e++;
        const char *t = e; while (t > p && (t[-1] == ' ' || t[-1] == '\t')) t--;
        if ((u32)(t - p) == nl) {
            bool same = true;
            for (u32 k = 0; k < nl; k++) { char a = p[k], b = name[k]; if (a >= 'A' && a <= 'Z') a += 32; if (b >= 'A' && b <= 'Z') b += 32; if (a != b) { same = false; break; } }
            if (same) return true;
        }
        p = e;
    }
    return false;
}
static bool cors_preflight_ok(const char *hdrs, const char *origin, const char *method, const char *pf_hdrs, bool cred_omit) {
    if (!hdrs || !origin || !origin[0]) return false;
    const char *ao = xhr_find_header(hdrs, "Access-Control-Allow-Origin");
    if (!ao) return false;
    u32 vl = 0; while (ao[vl] && ao[vl] != '\r' && ao[vl] != '\n') vl++;
    while (vl && (ao[vl-1] == ' ' || ao[vl-1] == '\t')) vl--;
    bool origin_ok = false;
    if (vl == 1 && ao[0] == '*') origin_ok = cred_omit;
    else {
        u32 ol = 0; while (origin[ol]) ol++;
        if (vl == ol) { u32 k = 0; bool same = true; while (k < vl) { if (ao[k] != origin[k]) { same = false; break; } k++; } origin_ok = same; }
    }
    if (!origin_ok) return false;
    const char *am = xhr_find_header(hdrs, "Access-Control-Allow-Methods");
    if (!am || !cors_list_has(am, method)) return false;
    if (pf_hdrs && pf_hdrs[0]) {
        const char *ah = xhr_find_header(hdrs, "Access-Control-Allow-Headers");
        if (!ah) return false;
        const char *p = pf_hdrs;
        while (*p) {
            const char *e = p; while (*e && *e != ',') e++;
            char nm[64]; u32 ni = 0;
            while (p < e && ni < 63) nm[ni++] = *p++;
            nm[ni] = 0;
            if (!cors_list_has(ah, nm)) return false;
            if (*p == ',') p++;
        }
    }
    return true;
}
/* o214: main-response Allow-Origin check for cors-mode cross-origin
   requests. Same rule as the preflight origin check. */
static bool cors_response_ok(const char *hdrs, const char *origin, bool cred_omit) {
    if (!hdrs || !origin || !origin[0]) return false;
    const char *ao = xhr_find_header(hdrs, "Access-Control-Allow-Origin");
    if (!ao) return false;
    u32 vl = 0; while (ao[vl] && ao[vl] != '\r' && ao[vl] != '\n') vl++;
    while (vl && (ao[vl-1] == ' ' || ao[vl-1] == '\t')) vl--;
    if (vl == 1 && ao[0] == '*') return cred_omit;
    u32 ol = 0; while (origin[ol]) ol++;
    if (vl != ol) return false;
    for (u32 k = 0; k < vl; k++) if (ao[k] != origin[k]) return false;
    return true;
}
/* ---------------- o214: AbortSignal / AbortController ---------------- */
/* A signal's C state lives in sig_t (opaque of the Signal object).
   Outstanding fetches/XHRs that bound the signal register here so
   abort() can kill their engine transfer by tag. The registry holds
   no JSValue (the ajob holds the DupValue'd signal); entries are
   dropped when the ajob settles/frees. Timeout is enforced at the
   fetch/XHR level (ajob deadline, checked in ajob_pump_settle) —
   there is no standalone signal timer in this engine. */
typedef struct { bool aborted; bool timeout_set; u32 timeout_ms; } sig_t;
static JSClassID sig_class_id, ctl_class_id;
static sig_t *sig_this(JSValueConst v) { return (sig_t *)JS_GetOpaque(v, sig_class_id); }
typedef struct { sig_t *sig; int tag; } sig_reg_t;
static sig_reg_t sig_reg[8];
static u32 sig_reg_magic = 0;
#define SIG_REG_MAGIC 0xA214A214u
static void sig_reg_ensure(void) {
    if (sig_reg_magic == SIG_REG_MAGIC) return;
    memset(sig_reg, 0, sizeof(sig_reg));
    sig_reg_magic = SIG_REG_MAGIC;
}
static void sig_reg_add(sig_t *sig, int tag) {
    sig_reg_ensure();
    for (int i = 0; i < 8; i++) if (!sig_reg[i].sig) { sig_reg[i].sig = sig; sig_reg[i].tag = tag; return; }
}
static void sig_reg_drop_tag(int tag) {
    sig_reg_ensure();
    for (int i = 0; i < 8; i++) if (sig_reg[i].sig && sig_reg[i].tag == tag) { sig_reg[i].sig = 0; sig_reg[i].tag = 0; }
}
static void sig_reg_clear_all(void) {
    sig_reg_ensure();
    memset(sig_reg, 0, sizeof(sig_reg));
}
/* Defined after the ajob section (needs ajob_t): abort every
   outstanding job bound to this signal, marking it so the settle
   path rejects with the given name. */
static void sig_abort_jobs(JSContext *ctx, sig_t *sig, const char *name);
static void sig_fire_onabort(JSContext *ctx, JSValue sig_obj);
/* o214: append one "Name: value" header line (CRLF/LF stripped from the
   value: no header injection through a JS string). */
static void hdrs_app(char *out, u32 cap, const char *name, const char *value) {
    u32 o = 0; while (out[o]) o++;
    u32 i = 0;
    while (name[i] && o + 2 < cap) out[o++] = name[i++];
    if (o + 2 < cap) { out[o++] = ':'; out[o++] = ' '; }
    i = 0;
    while (value[i] && o + 2 < cap) { if (value[i] != '\r' && value[i] != '\n') out[o++] = value[i]; i++; }
    if (o + 2 < cap) { out[o++] = '\r'; out[o++] = '\n'; }
    out[o] = 0;
}
/* o214: fetch headers option — a plain object {name: value} or an array
   of [name, value] pairs. Forbidden headers the engine owns (Host,
   Content-Length, Connection, Origin) are dropped. */
static void fetch_headers_append(char *out, u32 cap, const char *name, const char *value) {
    char ln[64]; u32 ni = 0;
    for (u32 k = 0; name[k] && ni < 63; k++) { char c = name[k]; if (c >= 'A' && c <= 'Z') c += 32; ln[ni++] = c; }
    ln[ni] = 0;
    if (streq_l(ln, "host") || streq_l(ln, "content-length") || streq_l(ln, "connection") || streq_l(ln, "origin")) return;
    hdrs_app(out, cap, name, value);
}
static void fetch_read_headers(JSContext *ctx, JSValueConst h, char *out, u32 cap) {
    out[0] = 0;
    if (JS_IsArray(ctx, h)) {
        u32 len = 0;
        JSValue lv = JS_GetPropertyStr(ctx, h, "length");
        if (JS_IsNumber(lv)) { int32_t v = 0; if (JS_ToInt32(ctx, &v, lv) == 0 && v > 0) len = (u32)v; }
        JS_FreeValue(ctx, lv);
        for (u32 i = 0; i < len; i++) {
            JSValue pair = JS_GetPropertyUint32(ctx, h, i);
            if (!JS_IsObject(pair)) { JS_FreeValue(ctx, pair); continue; }
            JSValue n0 = JS_GetPropertyUint32(ctx, pair, 0);
            JSValue n1 = JS_GetPropertyUint32(ctx, pair, 1);
            const char *ns = JS_IsString(n0) ? JS_ToCString(ctx, n0) : 0;
            const char *vs = JS_IsString(n1) ? JS_ToCString(ctx, n1) : 0;
            if (ns && vs) fetch_headers_append(out, cap, ns, vs);
            if (ns) JS_FreeCString(ctx, ns);
            if (vs) JS_FreeCString(ctx, vs);
            JS_FreeValue(ctx, n0); JS_FreeValue(ctx, n1); JS_FreeValue(ctx, pair);
        }
        return;
    }
    JSPropertyEnum *tab = 0; uint32_t tlen = 0;
    if (JS_GetOwnPropertyNames(ctx, &tab, &tlen, h, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) != 0) return;
    for (uint32_t i = 0; i < tlen; i++) {
        JSValue v = JS_GetProperty(ctx, h, tab[i].atom);
        if (JS_IsString(v)) {
            const char *ns = JS_AtomToCString(ctx, tab[i].atom);
            const char *vs = JS_ToCString(ctx, v);
            if (ns && vs) fetch_headers_append(out, cap, ns, vs);
            if (ns) JS_FreeCString(ctx, ns);
            if (vs) JS_FreeCString(ctx, vs);
        }
        JS_FreeValue(ctx, v);
        JS_FreeAtom(ctx, tab[i].atom);
    }
    js_free(ctx, tab);
}
static void str_lower_inplace(char *s) { for (u32 i = 0; s[i]; i++) if (s[i] >= 'A' && s[i] <= 'Z') s[i] += 32; }
static JSValue js_fetch(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    JSValue resolving[2];
    JSValue promise = JS_NewPromiseCapability(ctx, resolving);
    if (JS_IsException(promise)) return promise;
    if (argc < 1) { fetch_reject(ctx, resolving, "fetch: missing URL"); JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]); return promise; }
    const char *u = JS_ToCString(ctx, argv[0]);
    if (!u) { fetch_reject(ctx, resolving, "fetch: bad URL"); JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]); return promise; }
    char abs_url[2048]; browser_resolve(u, abs_url, 2048);
    JS_FreeCString(ctx, u);
    /* o214: HSTS upgrade before anything else (anet itself never upgrades). */
    { char up[2048]; if (hsts_upgrade_url(abs_url, up, sizeof(up))) ls_copy(abs_url, up, 2048); }
    /* o214: options {method, body, headers, mode, credentials, signal}. */
    char method[16]; ls_copy(method, "GET", 16);
    char body_buf[2048]; body_buf[0] = 0; u32 body_len = 0;
    void *mp = 0;   /* o186: FormData body, built by fd_to_mp */
    char headers_buf[512]; headers_buf[0] = 0;
    char mode_s[16]; ls_copy(mode_s, "cors", 16);
    char cred_s[16]; ls_copy(cred_s, "same-origin", 16);
    JSValue signal_obj = JS_UNDEFINED;
    if (argc >= 2 && JS_IsObject(argv[1])) {
        JSValue m = JS_GetPropertyStr(ctx, argv[1], "method");
        if (JS_IsString(m)) {
            const char *ms = JS_ToCString(ctx, m);
            if (ms) { ls_copy(method, ms, 16); JS_FreeCString(ctx, ms); }
        }
        JS_FreeValue(ctx, m);
        JSValue b = JS_GetPropertyStr(ctx, argv[1], "body");
        if (JS_IsString(b)) {
            const char *bs = JS_ToCString(ctx, b);
            if (bs) { ls_copy(body_buf, bs, 2048); body_len = 0; while (body_buf[body_len]) body_len++; JS_FreeCString(ctx, bs); }
        } else if (fd_this(b)) {
            mp = fd_to_mp(ctx, b);
            if (!mp) { JS_FreeValue(ctx, b); fetch_reject(ctx, resolving, "fetch: FormData could not be built"); JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]); return promise; }
        } else if (blob_is_blob(b)) {
            const u8 *bd = 0; u32 bl = 0;
            if (blob_data_of(b, &bd, &bl, 0) && bl <= 2048) { memcpy(body_buf, bd, bl); body_len = bl; }
            else { JS_FreeValue(ctx, b); fetch_reject(ctx, resolving, "fetch: Blob body too large"); JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]); return promise; }
        }
        JS_FreeValue(ctx, b);
        JSValue hh = JS_GetPropertyStr(ctx, argv[1], "headers");
        if (JS_IsObject(hh)) fetch_read_headers(ctx, hh, headers_buf, sizeof(headers_buf));
        JS_FreeValue(ctx, hh);
        JSValue mo = JS_GetPropertyStr(ctx, argv[1], "mode");
        if (JS_IsString(mo)) {
            const char *ms = JS_ToCString(ctx, mo);
            if (ms) { ls_copy(mode_s, ms, 16); str_lower_inplace(mode_s); JS_FreeCString(ctx, ms); }
        }
        JS_FreeValue(ctx, mo);
        JSValue cr = JS_GetPropertyStr(ctx, argv[1], "credentials");
        if (JS_IsString(cr)) {
            const char *cs = JS_ToCString(ctx, cr);
            if (cs) { ls_copy(cred_s, cs, 16); str_lower_inplace(cred_s); JS_FreeCString(ctx, cs); }
        }
        JS_FreeValue(ctx, cr);
        JSValue sg = JS_GetPropertyStr(ctx, argv[1], "signal");
        if (JS_IsObject(sg) && sig_this(sg)) signal_obj = JS_DupValue(ctx, sg);
        JS_FreeValue(ctx, sg);
    }
    u8 cors_mode = 1; /* cors */
    if (streq_l(mode_s, "same-origin")) cors_mode = 0;
    else if (streq_l(mode_s, "no-cors")) cors_mode = 2;
    u8 cred_mode = 1; /* same-origin */
    if (streq_l(cred_s, "omit")) cred_mode = 0;
    else if (streq_l(cred_s, "include")) cred_mode = 2;
    sig_t *sg = JS_IsUndefined(signal_obj) ? 0 : sig_this(signal_obj);
    if (sg && sg->aborted) {
        JS_FreeValue(ctx, signal_obj);
        fetch_reject_named(ctx, resolving, "AbortError", "fetch: signal already aborted");
        JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]);
        return promise;
    }
    u32 timeout_ms = (sg && sg->timeout_set) ? sg->timeout_ms : 0;
    /* o182: true async — enqueue and return at once; the promise
       settles from jsdom_pump (redirects re-submit from the settle
       path, same <=5 hop cap as the old synchronous loop). Submit
       returns the ajob tag (>=0) or a negative error. */
    int arc = mp ? ajob_submit_fetch_mp(ctx, resolving, abs_url, method, mp, headers_buf, cred_mode, cors_mode, signal_obj, timeout_ms)
                 : ajob_submit_fetch(ctx, resolving, abs_url, method, body_buf, body_len, headers_buf, cred_mode, cors_mode, signal_obj, timeout_ms);
    if (!JS_IsUndefined(signal_obj)) JS_FreeValue(ctx, signal_obj); /* the table holds its own DupValue */
    if (arc < 0) {
        if (arc == -3) fetch_reject_named(ctx, resolving, "TypeError", "fetch: same-origin mode blocks cross-origin request");
        else fetch_reject(ctx, resolving, (arc == -1 || arc == -2) ? "fetch: too many requests" : "fetch: network error");
        JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]);
        return promise;
    }
    /* the table holds DupValue'd copies; the caller's originals are freed here */
    JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]);
    return promise;
}

/* ------------------------------------------------------------------ */
/* o186: Blob / File / FormData.                                          */
/* Blob bytes live in a heap buffer owned by the opaque (immutable
   after construction). Parts accept string | Blob | File |
   ArrayBuffer; other values are coerced with ToString (spec: USVString).
   Total Blob size is capped at 1 MiB; a single FormData Blob part is
   capped at 256 KiB (the mp part cap in net.c) and append() throws
   past it. FormData stores text values (heap copy, <=4 KiB) or a
   DupValue'd Blob/File object; fd_to_mp() builds the net.c multipart
   handle at submit time (bytes are copied into the handle, so the JS
   objects need not outlive the call). File.lastModified defaults to
   0: no wall clock is plumbed into this layer (booked). FormData(form)
   is rejected: JS elements expose no field values to read (booked).
   Ownership (o185 rule): JS_SetPropertyUint32 eats the value, never
   free it afterwards; JS_Call does not eat arguments.              */
/* ------------------------------------------------------------------ */
#define BLOB_MAX_TOTAL (1024u * 1024u)
#define FD_MAX_ENTRIES 16
#define FD_MAX_TEXT (4u * 1024u)
typedef struct { u8 *data; u32 len; char type[64]; } blob_t;
typedef struct { blob_t base; char name[128]; u64 lastModified; } file_t;
static JSClassID blob_class_id, file_class_id, fd_class_id;
static void blob_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    blob_t *b = (blob_t *)JS_GetOpaque(val, blob_class_id);
    if (b) { if (b->data) free(b->data); free(b); }
}
static void file_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    file_t *f = (file_t *)JS_GetOpaque(val, file_class_id);
    if (f) { if (f->base.data) free(f->base.data); free(f); }
}
static blob_t *blob_this(JSValueConst v) { return (blob_t *)JS_GetOpaque(v, blob_class_id); }
static file_t *file_this(JSValueConst v) { return (file_t *)JS_GetOpaque(v, file_class_id); }
static bool blob_is_blob(JSValueConst v) { return blob_this(v) != 0 || file_this(v) != 0; }
/* Byte view of a Blob or File value; valid while the JS object lives. */
static bool blob_data_of(JSValueConst v, const u8 **data, u32 *len, const char **type) {
    blob_t *b = blob_this(v);
    if (b) { *data = b->data; *len = b->len; if (type) *type = b->type; return true; }
    file_t *f = file_this(v);
    if (f) { *data = f->base.data; *len = f->base.len; if (type) *type = f->base.type; return true; }
    return false;
}
static bool blob_name_of(JSValueConst v, const char **name) {
    file_t *f = file_this(v);
    if (!f) return false;
    *name = f->name; return true;
}
/* Try ArrayBuffer / TypedArray view bytes; false if neither. Both
   probes throw TypeError on a wrong class, so any probe failure is
   cleared here before the caller continues. */
static bool blob_view_bytes(JSContext *ctx, JSValueConst el, const u8 **d, u32 *dl) {
    size_t toff = 0, tlen = 0, tbpe = 0;
    JSValue tab = JS_GetTypedArrayBuffer(ctx, el, &toff, &tlen, &tbpe);
    if (!JS_IsException(tab)) {
        size_t ablen = 0; u8 *abb = JS_GetArrayBuffer(ctx, &ablen, tab);
        bool ok = abb != 0 && toff + tlen * tbpe <= ablen;
        if (ok) { *d = abb + toff; *dl = (u32)(tlen * tbpe); }
        JS_FreeValue(ctx, tab);
        return ok;
    }
    { JSValue exc = JS_GetException(ctx); JS_FreeValue(ctx, exc); }
    size_t abl = 0; u8 *ab = JS_GetArrayBuffer(ctx, &abl, el);
    if (ab) { *d = ab; *dl = (u32)abl; return true; }
    { JSValue exc = JS_GetException(ctx); JS_FreeValue(ctx, exc); }
    return false;
}
/* Collect constructor parts into one heap buffer. */
static bool blob_collect_parts(JSContext *ctx, JSValueConst parts, u8 **out_data, u32 *out_len) {
    if (!JS_IsArray(ctx, parts)) return false;
    JSValue lv = JS_GetPropertyStr(ctx, parts, "length");
    int n = 0;
    if (JS_IsNumber(lv)) { int32_t nv = 0; if (JS_ToInt32(ctx, &nv, lv) == 0) n = nv; }
    JS_FreeValue(ctx, lv);
    if (n < 0 || n > 1024) return false;
    u8 *buf = (u8 *)malloc(BLOB_MAX_TOTAL);
    if (!buf) return false;
    u32 total = 0;
    for (int i = 0; i < n; i++) {
        JSValue el = JS_GetPropertyUint32(ctx, parts, (u32)i);
        const u8 *d = 0; u32 dl = 0;
        const char *cs = 0; size_t cl = 0;
        if (JS_IsString(el)) {
            cs = JS_ToCStringLen(ctx, &cl, el);
            d = (const u8 *)cs; dl = (u32)cl;
        } else if (blob_is_blob(el)) {
            blob_data_of(el, &d, &dl, 0);
        } else if (blob_view_bytes(ctx, el, &d, &dl)) {
            /* d/dl set by the probe */
        } else {
            JSValue sv = JS_ToString(ctx, el);
            if (!JS_IsException(sv)) { cs = JS_ToCStringLen(ctx, &cl, sv); d = (const u8 *)cs; dl = (u32)cl; }
            JS_FreeValue(ctx, sv);
        }
        bool ok = d != 0 && total + dl <= BLOB_MAX_TOTAL;
        if (ok && dl) memcpy(buf + total, d, dl);
        if (cs) JS_FreeCString(ctx, cs);
        JS_FreeValue(ctx, el);
        if (!ok) { free(buf); return false; }
        total += dl;
    }
    *out_data = buf; *out_len = total;
    return true;
}
static void blob_get_type_opt(JSContext *ctx, JSValueConst opts, char *type, u32 cap) {
    type[0] = 0;
    if (!JS_IsObject(opts)) return;
    JSValue t = JS_GetPropertyStr(ctx, opts, "type");
    if (JS_IsString(t)) {
        const char *ts = JS_ToCString(ctx, t);
        if (ts) { ls_copy(type, ts, cap); JS_FreeCString(ctx, ts); }
    }
    JS_FreeValue(ctx, t);
}
static JSValue js_blob_ctor(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst *argv) {
    (void)new_target;
    u8 *data = 0; u32 len = 0;
    if (argc >= 1 && !JS_IsUndefined(argv[0])) {
        if (!blob_collect_parts(ctx, argv[0], &data, &len)) return JS_ThrowTypeError(ctx, "Blob: bad parts");
    } else {
        data = (u8 *)malloc(1);
        if (!data) return JS_EXCEPTION;
    }
    char type[64];
    if (argc >= 2) blob_get_type_opt(ctx, argv[1], type, sizeof(type));
    else type[0] = 0;
    blob_t *b = (blob_t *)malloc(sizeof(blob_t));
    if (!b) { free(data); return JS_EXCEPTION; }
    memset(b, 0, sizeof(*b));
    b->data = data; b->len = len; ls_copy(b->type, type, 64);
    JSValue o = JS_NewObjectClass(ctx, blob_class_id);
    if (JS_IsException(o)) { free(data); free(b); return o; }
    JS_SetOpaque(o, b);
    return o;
}
static JSValue js_file_ctor(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst *argv) {
    (void)new_target;
    if (argc < 2 || !JS_IsString(argv[1])) return JS_ThrowTypeError(ctx, "File: name required");
    u8 *data = 0; u32 len = 0;
    if (!JS_IsUndefined(argv[0])) {
        if (!blob_collect_parts(ctx, argv[0], &data, &len)) return JS_ThrowTypeError(ctx, "File: bad parts");
    } else {
        data = (u8 *)malloc(1);
        if (!data) return JS_EXCEPTION;
    }
    char type[64]; type[0] = 0;
    u64 lastmod = 0;
    if (argc >= 3 && JS_IsObject(argv[2])) {
        blob_get_type_opt(ctx, argv[2], type, sizeof(type));
        JSValue lm = JS_GetPropertyStr(ctx, argv[2], "lastModified");
        if (JS_IsNumber(lm)) { int64_t v = 0; if (JS_ToInt64(ctx, &v, lm) == 0 && v > 0) lastmod = (u64)v; }
        JS_FreeValue(ctx, lm);
    }
    const char *nm = JS_ToCString(ctx, argv[1]);
    if (!nm) { free(data); return JS_EXCEPTION; }
    file_t *f = (file_t *)malloc(sizeof(file_t));
    if (!f) { JS_FreeCString(ctx, nm); free(data); return JS_EXCEPTION; }
    memset(f, 0, sizeof(*f));
    f->base.data = data; f->base.len = len; ls_copy(f->base.type, type, 64);
    ls_copy(f->name, nm, 128);
    JS_FreeCString(ctx, nm);
    f->lastModified = lastmod;
    JSValue o = JS_NewObjectClass(ctx, file_class_id);
    if (JS_IsException(o)) { free(data); free(f); return o; }
    JS_SetOpaque(o, f);
    return o;
}
/* Immediately-resolved promise carrying v (caller frees v after). */
static JSValue blob_resolve_value(JSContext *ctx, JSValue v) {
    JSValue resolving[2];
    JSValue promise = JS_NewPromiseCapability(ctx, resolving);
    if (JS_IsException(promise)) return promise;
    JSValue ret = JS_Call(ctx, resolving[0], JS_UNDEFINED, 1, &v);
    JS_FreeValue(ctx, ret);
    JS_FreeValue(ctx, resolving[0]); JS_FreeValue(ctx, resolving[1]);
    return promise;
}
static JSValue blob_get_size(JSContext *ctx, JSValueConst this_val) {
    const u8 *d = 0; u32 len = 0;
    if (!blob_data_of(this_val, &d, &len, 0)) return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, (int)len);
}
static JSValue blob_get_type(JSContext *ctx, JSValueConst this_val) {
    const u8 *d = 0; u32 len = 0; const char *t = 0;
    if (!blob_data_of(this_val, &d, &len, &t) || !t) return JS_NewString(ctx, "");
    return JS_NewString(ctx, t);
}
static JSValue blob_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    const u8 *d = 0; u32 len = 0;
    if (!blob_data_of(this_val, &d, &len, 0)) return JS_ThrowTypeError(ctx, "Blob.text: not a Blob");
    JSValue v = JS_NewStringLen(ctx, (const char *)d, len);
    JSValue p = blob_resolve_value(ctx, v);
    JS_FreeValue(ctx, v);
    return p;
}
static JSValue blob_arraybuffer(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    const u8 *d = 0; u32 len = 0;
    if (!blob_data_of(this_val, &d, &len, 0)) return JS_ThrowTypeError(ctx, "Blob.arrayBuffer: not a Blob");
    JSValue v = JS_NewArrayBufferCopy(ctx, d, len);
    JSValue p = blob_resolve_value(ctx, v);
    JS_FreeValue(ctx, v);
    return p;
}
/* o214: build a Blob JSValue from C bytes (Response.blob() / XHR blob). */
static JSValue blob_from_bytes(JSContext *ctx, const u8 *data, u32 len, const char *type) {
    u8 *copy = (u8 *)malloc(len ? len : 1);
    if (!copy) return JS_EXCEPTION;
    if (data && len) memcpy(copy, data, len);
    blob_t *b = (blob_t *)malloc(sizeof(blob_t));
    if (!b) { free(copy); return JS_EXCEPTION; }
    memset(b, 0, sizeof(*b));
    b->data = copy; b->len = len; ls_copy(b->type, type ? type : "", 64);
    JSValue o = JS_NewObjectClass(ctx, blob_class_id);
    if (JS_IsException(o)) { free(copy); free(b); return o; }
    JS_SetOpaque(o, b);
    return o;
}
static JSValue blob_slice(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    const u8 *d = 0; u32 len = 0; const char *t = 0;
    if (!blob_data_of(this_val, &d, &len, &t)) return JS_ThrowTypeError(ctx, "Blob.slice: not a Blob");
    int start = 0, end = (int)len;
    if (argc >= 1 && JS_IsNumber(argv[0])) { int32_t sv = 0; if (JS_ToInt32(ctx, &sv, argv[0]) == 0) start = sv; }
    if (argc >= 2 && JS_IsNumber(argv[1])) { int32_t ev = 0; if (JS_ToInt32(ctx, &ev, argv[1]) == 0) end = ev; }
    if (start < 0) start += (int)len;
    if (end < 0) end += (int)len;
    if (start < 0) start = 0; if (start > (int)len) start = (int)len;
    if (end < 0) end = 0; if (end > (int)len) end = (int)len;
    if (end < start) end = start;
    char type[64];
    if (argc >= 3 && JS_IsString(argv[2])) { const char *ts = JS_ToCString(ctx, argv[2]); if (ts) { ls_copy(type, ts, 64); JS_FreeCString(ctx, ts); } else type[0] = 0; }
    else if (t) ls_copy(type, t, 64);
    else type[0] = 0;
    u32 sl = (u32)(end - start);
    u8 *data = (u8 *)malloc(sl ? sl : 1);
    if (!data) return JS_EXCEPTION;
    if (sl) memcpy(data, d + start, sl);
    blob_t *b = (blob_t *)malloc(sizeof(blob_t));
    if (!b) { free(data); return JS_EXCEPTION; }
    memset(b, 0, sizeof(*b));
    b->data = data; b->len = sl; ls_copy(b->type, type, 64);
    JSValue o = JS_NewObjectClass(ctx, blob_class_id);
    if (JS_IsException(o)) { free(data); free(b); return o; }
    JS_SetOpaque(o, b);
    return o;
}
static JSValue file_get_name(JSContext *ctx, JSValueConst this_val) {
    file_t *f = file_this(this_val);
    if (!f) return JS_NewString(ctx, "");
    return JS_NewString(ctx, f->name);
}
static JSValue file_get_lastmod(JSContext *ctx, JSValueConst this_val) {
    file_t *f = file_this(this_val);
    if (!f) return JS_NewInt64(ctx, 0);
    return JS_NewInt64(ctx, (int64_t)f->lastModified);
}
static const JSCFunctionListEntry blob_proto_funcs[] = {
    JS_CFUNC_DEF("text", 0, blob_text),
    JS_CFUNC_DEF("arrayBuffer", 0, blob_arraybuffer),
    JS_CFUNC_DEF("slice", 3, blob_slice),
    JS_CGETSET_DEF("size", blob_get_size, el_noop_set),
    JS_CGETSET_DEF("type", blob_get_type, el_noop_set),
};
static const JSCFunctionListEntry file_proto_funcs[] = {
    JS_CFUNC_DEF("text", 0, blob_text),
    JS_CFUNC_DEF("arrayBuffer", 0, blob_arraybuffer),
    JS_CFUNC_DEF("slice", 3, blob_slice),
    JS_CGETSET_DEF("size", blob_get_size, el_noop_set),
    JS_CGETSET_DEF("type", blob_get_type, el_noop_set),
    JS_CGETSET_DEF("name", file_get_name, el_noop_set),
    JS_CGETSET_DEF("lastModified", file_get_lastmod, el_noop_set),
};

/* ---------------- FormData (o186) ---------------- */
typedef struct { char name[64]; bool is_blob; char *text; JSValue blob_obj; char filename[128]; } fd_entry_t;
typedef struct { fd_entry_t entries[FD_MAX_ENTRIES]; int n; } fd_t;
static void fd_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    fd_t *f = (fd_t *)JS_GetOpaque(val, fd_class_id);
    if (!f) return;
    for (int i = 0; i < f->n; i++) {
        if (f->entries[i].text) free(f->entries[i].text);
        if (f->entries[i].is_blob) JS_FreeValueRT(rt, f->entries[i].blob_obj);
    }
    free(f);
}
static void *fd_this(JSValueConst v) { return JS_GetOpaque(v, fd_class_id); }
static bool fd_entry_add(JSContext *ctx, fd_t *f, const char *name, JSValueConst value, const char *filename) {
    if (f->n >= FD_MAX_ENTRIES) return false;
    fd_entry_t *e = &f->entries[f->n];
    memset(e, 0, sizeof(*e));
    ls_copy(e->name, name, 64);
    if (blob_is_blob(value)) {
        const u8 *d = 0; u32 dl = 0;
        if (!blob_data_of(value, &d, &dl, 0)) return false;
        if (dl > MP_MAX_BLOB) return false;   /* one upload part per Blob */
        e->is_blob = true;
        e->blob_obj = JS_DupValue(ctx, value);
        const char *fn = filename;
        if (!fn || !fn[0]) {
            const char *bn = 0;
            if (!blob_name_of(value, &bn) || !bn) bn = "blob";
            fn = bn;
        }
        ls_copy(e->filename, fn, 128);
    } else {
        const char *cs = JS_ToCString(ctx, value);
        if (!cs) return false;
        size_t cl = 0; while (cs[cl]) cl++;
        if (cl > FD_MAX_TEXT) { JS_FreeCString(ctx, cs); return false; }
        e->text = (char *)malloc(cl + 1);
        if (!e->text) { JS_FreeCString(ctx, cs); return false; }
        memcpy(e->text, cs, cl + 1);
        JS_FreeCString(ctx, cs);
    }
    f->n++;
    return true;
}
static void fd_entry_remove(fd_t *f, int idx) {
    if (f->entries[idx].text) free(f->entries[idx].text);
    if (f->entries[idx].is_blob) JS_FreeValue(js_ctx, f->entries[idx].blob_obj);
    for (int i = idx + 1; i < f->n; i++) f->entries[i - 1] = f->entries[i];
    f->n--;
}
static JSValue fd_entry_value(JSContext *ctx, fd_entry_t *e) {
    if (e->is_blob) return JS_DupValue(ctx, e->blob_obj);
    return JS_NewString(ctx, e->text ? e->text : "");
}
static JSValue js_fd_ctor(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst *argv) {
    (void)new_target;
    if (argc >= 1 && !JS_IsUndefined(argv[0])) return JS_ThrowTypeError(ctx, "FormData(form) not supported");
    fd_t *f = (fd_t *)malloc(sizeof(fd_t));
    if (!f) return JS_EXCEPTION;
    memset(f, 0, sizeof(*f));
    JSValue o = JS_NewObjectClass(ctx, fd_class_id);
    if (JS_IsException(o)) { free(f); return o; }
    JS_SetOpaque(o, f);
    return o;
}
static JSValue fd_append(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    fd_t *f = fd_this(this_val);
    if (!f || argc < 2) return JS_ThrowTypeError(ctx, "FormData.append(name, value) required");
    const char *nm = JS_ToCString(ctx, argv[0]);
    if (!nm) return JS_EXCEPTION;
    const char *fn = 0;
    if (argc >= 3 && JS_IsString(argv[2])) fn = JS_ToCString(ctx, argv[2]);
    bool ok = fd_entry_add(ctx, f, nm, argv[1], fn);
    JS_FreeCString(ctx, nm);
    if (fn) JS_FreeCString(ctx, fn);
    if (!ok) return JS_ThrowTypeError(ctx, "FormData.append: full or value too large");
    return JS_UNDEFINED;
}
static JSValue fd_set(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    fd_t *f = fd_this(this_val);
    if (!f || argc < 2) return JS_ThrowTypeError(ctx, "FormData.set(name, value) required");
    const char *nm = JS_ToCString(ctx, argv[0]);
    if (!nm) return JS_EXCEPTION;
    for (int i = f->n - 1; i >= 0; i--) if (ls_streq(f->entries[i].name, nm)) fd_entry_remove(f, i);
    const char *fn = 0;
    if (argc >= 3 && JS_IsString(argv[2])) fn = JS_ToCString(ctx, argv[2]);
    bool ok = fd_entry_add(ctx, f, nm, argv[1], fn);
    JS_FreeCString(ctx, nm);
    if (fn) JS_FreeCString(ctx, fn);
    if (!ok) return JS_ThrowTypeError(ctx, "FormData.set: value too large");
    return JS_UNDEFINED;
}
static JSValue fd_get(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    fd_t *f = fd_this(this_val);
    if (!f || argc < 1) return JS_UNDEFINED;
    const char *nm = JS_ToCString(ctx, argv[0]);
    if (!nm) return JS_UNDEFINED;
    JSValue r = JS_UNDEFINED;
    for (int i = 0; i < f->n; i++) if (ls_streq(f->entries[i].name, nm)) { r = fd_entry_value(ctx, &f->entries[i]); break; }
    JS_FreeCString(ctx, nm);
    return r;
}
static JSValue fd_getall(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    fd_t *f = fd_this(this_val);
    JSValue arr = JS_NewArray(ctx);
    if (!f || argc < 1) return arr;
    const char *nm = JS_ToCString(ctx, argv[0]);
    if (!nm) return arr;
    u32 o = 0;
    for (int i = 0; i < f->n; i++) if (ls_streq(f->entries[i].name, nm)) {
        JSValue v = fd_entry_value(ctx, &f->entries[i]);
        JS_SetPropertyUint32(ctx, arr, o++, v);   /* eats v (o185 rule) */
    }
    JS_FreeCString(ctx, nm);
    return arr;
}
static JSValue fd_has(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    fd_t *f = fd_this(this_val);
    if (!f || argc < 1) return JS_NewBool(ctx, false);
    const char *nm = JS_ToCString(ctx, argv[0]);
    if (!nm) return JS_NewBool(ctx, false);
    bool h = false;
    for (int i = 0; i < f->n; i++) if (ls_streq(f->entries[i].name, nm)) { h = true; break; }
    JS_FreeCString(ctx, nm);
    return JS_NewBool(ctx, h);
}
static JSValue fd_delete(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    fd_t *f = fd_this(this_val);
    if (!f || argc < 1) return JS_UNDEFINED;
    const char *nm = JS_ToCString(ctx, argv[0]);
    if (!nm) return JS_UNDEFINED;
    for (int i = f->n - 1; i >= 0; i--) if (ls_streq(f->entries[i].name, nm)) fd_entry_remove(f, i);
    JS_FreeCString(ctx, nm);
    return JS_UNDEFINED;
}
static JSValue fd_entries(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    fd_t *f = fd_this(this_val);
    JSValue arr = JS_NewArray(ctx);
    if (!f) return arr;
    for (int i = 0; i < f->n; i++) {
        JSValue pair = JS_NewArray(ctx);
        JSValue kn = JS_NewString(ctx, f->entries[i].name);
        JS_SetPropertyUint32(ctx, pair, 0, kn);   /* eats kn */
        JSValue vv = fd_entry_value(ctx, &f->entries[i]);
        JS_SetPropertyUint32(ctx, pair, 1, vv);   /* eats vv */
        JS_SetPropertyUint32(ctx, arr, (u32)i, pair);   /* eats pair */
    }
    return arr;
}
static const JSCFunctionListEntry fd_proto_funcs[] = {
    JS_CFUNC_DEF("append", 2, fd_append),
    JS_CFUNC_DEF("set", 2, fd_set),
    JS_CFUNC_DEF("get", 1, fd_get),
    JS_CFUNC_DEF("getAll", 1, fd_getall),
    JS_CFUNC_DEF("has", 1, fd_has),
    JS_CFUNC_DEF("delete", 1, fd_delete),
    JS_CFUNC_DEF("entries", 0, fd_entries),
};
/* Build the multipart handle for a FormData object. Bytes are copied
   into the handle; NULL means the handle could not be built. */
static void *fd_to_mp(JSContext *ctx, JSValueConst fd_obj) {
    (void)ctx;
    fd_t *f = fd_this(fd_obj);
    if (!f) return 0;
    void *mp = net_mp_new();
    if (!mp) return 0;
    for (int i = 0; i < f->n; i++) {
        fd_entry_t *e = &f->entries[i];
        bool ok;
        if (e->is_blob) {
            const u8 *d = 0; u32 dl = 0; const char *ty = 0;
            if (!blob_data_of(e->blob_obj, &d, &dl, &ty)) ok = false;
            else ok = net_mp_add_blob(mp, e->name, d, dl, e->filename, ty);
        } else {
            ok = net_mp_add_text(mp, e->name, e->text ? e->text : "");
        }
        if (!ok) { net_mp_free(mp); return 0; }
    }
    return mp;
}

/* ---------------- MSE (streaming G4): MediaSource / SourceBuffer ---- */
/* Minimal MSE subset: the JS binding surface plus the data path
   appendBuffer -> src/fmp4.c parse -> decoder submit queue. The
   decoder itself is NOT in this step (G2 dav1d / G3 AAC): the submit
   hook below accounts and drops samples; a real decoder must either
   consume synchronously inside the hook or copy the bytes out (the
   sample pointers aim into the SourceBuffer's pending buffer, which
   is released when the update cycle ends). Playback rendering,
   the media-element 'sourceended' event, SourceBufferList events,
   mode/appendWindow/remove() and buffered-range eviction are booked
   for the decoder steps. Errors are thrown as TypeError whose
   message starts with the spec error name (IDB o181 convention; a
   DOMException class is a later step).
   Event model (WS o184 pattern): on* property slots + a small
   addEventListener table per object; events fire from
   mse_pump_settle() inside jsdom_pump (js_lock held), never from
   inside appendBuffer itself. appendBuffer copies the bytes into an
   owned pending buffer and sets updating; the pump then runs
   updatestart -> parse/submit -> update -> updateend (error replaces
   update on parse failure). Buffer retention follows the G1
   contract: the init segment bytes are kept for the stream's life
   (track config records point into them) and each media chunk is
   kept until its samples have been submitted. buffered ranges are
   the union of sample [pts, pts+duration) over all tracks of the
   buffer, timestampOffset applied, in seconds. Quota: a
   SourceBuffer accepts at most MSE_QUOTA_BYTES of sample payload in
   total (no eviction in this step); appendBuffer throws
   QuotaExceededError past it.                                  */
#define MSE_MAX_SB        4
#define MSE_LIVE_MAX      8
#define MSE_MAX_RANGES    32
#define MSE_MAX_LISTENERS 4
#define MSE_PEND_MAX      (8u * 1024u * 1024u)
#define MSE_QUOTA_BYTES   (32u * 1024u * 1024u)
#define MSE_URL_MAX       16
enum { MSE_MS_OPEN = 0, MSE_MS_ENDED = 1, MSE_MS_CLOSED = 2 }; /* +open-pending flag */
enum { MSE_EV_MS_SOURCEOPEN = 0, MSE_EV_MS_SOURCEENDED = 1, MSE_EV_MS_SOURCECLOSE = 2, MSE_MS_NEV = 3 };
enum { MSE_EV_SB_UPDATESTART = 0, MSE_EV_SB_UPDATE = 1, MSE_EV_SB_UPDATEEND = 2,
       MSE_EV_SB_ERROR = 3, MSE_EV_SB_ABORT = 4, MSE_SB_NEV = 5 };
static const char *mse_ms_ev_names[MSE_MS_NEV] = { "sourceopen", "sourceended", "sourceclose" };
static const char *mse_sb_ev_names[MSE_SB_NEV] = { "updatestart", "update", "updateend", "error", "abort" };

typedef struct {
    JSValue on[5];
    JSValue lis[5][MSE_MAX_LISTENERS];
    u8 lis_n[5];
} mse_ev_t;
static void mse_ev_init(mse_ev_t *e) {
    for (int t = 0; t < 5; t++) {
        e->on[t] = JS_UNDEFINED;
        e->lis_n[t] = 0;
        for (int i = 0; i < MSE_MAX_LISTENERS; i++) e->lis[t][i] = JS_UNDEFINED;
    }
}
static void mse_ev_free(JSRuntime *rt, mse_ev_t *e) {
    for (int t = 0; t < 5; t++) {
        JS_FreeValueRT(rt, e->on[t]);
        for (int i = 0; i < MSE_MAX_LISTENERS; i++) JS_FreeValueRT(rt, e->lis[t][i]);
    }
}
/* Fire one event at target. Handlers are snapshotted (Dup'd) before
   any call: a handler may drop references that finalize the object
   mid-dispatch (timer-pump discipline). */
static void mse_ev_fire(JSContext *ctx, mse_ev_t *e, JSValueConst target, int type, const char *name) {
    JSValue snap[1 + MSE_MAX_LISTENERS];
    int n = 0;
    if (JS_IsFunction(ctx, e->on[type])) snap[n++] = JS_DupValue(ctx, e->on[type]);
    for (int i = 0; i < e->lis_n[type]; i++)
        if (JS_IsFunction(ctx, e->lis[type][i])) snap[n++] = JS_DupValue(ctx, e->lis[type][i]);
    if (!n) return;
    js_wd_arm();
    JSValue ev = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, ev, "type", JS_NewString(ctx, name));
    JS_SetPropertyStr(ctx, ev, "target", JS_DupValue(ctx, target));
    for (int i = 0; i < n; i++) {
        JSValue r = JS_Call(ctx, snap[i], target, 1, &ev);
        if (JS_IsException(r)) js_report_exception(ctx);
        JS_FreeValue(ctx, r);
        JS_FreeValue(ctx, snap[i]);
    }
    JS_FreeValue(ctx, ev);
    pump_jobs();
}
static bool mse_same_fn(JSValueConst a, JSValueConst b) {
    return a.tag == b.tag && a.u.ptr == b.u.ptr;   /* object identity */
}
static JSValue mse_ev_add(JSContext *ctx, mse_ev_t *e, const char **names, int ntypes,
                          JSValueConst this_val, int argc, JSValueConst *argv, bool remove_it) {
    (void)this_val;
    if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsFunction(ctx, argv[1])) return JS_UNDEFINED;
    const char *tn = JS_ToCString(ctx, argv[0]);
    if (!tn) return JS_EXCEPTION;
    int type = -1;
    for (int t = 0; t < ntypes; t++) if (ls_streq(tn, names[t])) { type = t; break; }
    JS_FreeCString(ctx, tn);
    if (type < 0) return JS_UNDEFINED;   /* unknown type: registered nowhere, never fires */
    if (remove_it) {
        for (int i = 0; i < e->lis_n[type]; i++) {
            if (mse_same_fn(e->lis[type][i], argv[1])) {
                JS_FreeValue(ctx, e->lis[type][i]);
                for (int j = i + 1; j < e->lis_n[type]; j++) e->lis[type][j - 1] = e->lis[type][j];
                e->lis_n[type]--;
                e->lis[type][e->lis_n[type]] = JS_UNDEFINED;
                break;
            }
        }
    } else {
        for (int i = 0; i < e->lis_n[type]; i++)
            if (mse_same_fn(e->lis[type][i], argv[1])) return JS_UNDEFINED;  /* dup add: no-op */
        if (e->lis_n[type] < MSE_MAX_LISTENERS)
            e->lis[type][e->lis_n[type]++] = JS_DupValue(ctx, argv[1]);
    }
    return JS_UNDEFINED;
}

/* ---------------- G5: presentation (checkpoint §11) ----------------
 * One queued compressed video sample awaiting presentation-paced
 * decode. Audio stays eager (G3 accounting is append-time), its PCM
 * lands in the presentation buffer below. */
typedef struct mse_vq {
    struct mse_vq *next;
    u8 *data;
    u32 len;
    double pts, dur;           /* seconds on the media timeline */
    u64 pts_units;             /* raw pts in track timescale units */
} mse_vq_t;

#define MSE_PRES_FRAMES 4      /* decoded-frame store depth */
typedef struct {
    img_t im;                  /* px kmalloc'd (img lifecycle) */
    double pts;
    bool used;
} mse_pframe_t;

typedef struct mse_pres {
    bool active;               /* engine engaged (element attached) */
    bool started;
    bool ended, error;
    bool eos;                  /* endOfStream seen */
    double clock;              /* media timeline position, seconds */
    u64 last_tick;
    bool last_paused;
    u32 stall_beats;
    /* video */
    mse_pframe_t fr[MSE_PRES_FRAMES];
    u32 v_presented, v_skipped;
    double last_pres_pts;      /* pts of the frame on screen */
    bool pts_missing;          /* dav1d handed back no timestamps */
    bool v_unsupported;        /* bpc/layout/matrix out of scope */
    /* audio: canonical interleaved s16 PCM as decoded */
    u8 *abuf;
    u32 abuf_len, abuf_cap;
    u32 a_sr, a_ch;            /* stream format (0 = none yet) */
    double a_start_pts;        /* pts of the first buffered sample */
    double a_end_pts;          /* end pts of the last buffered sample */
    u32 a_consumed;            /* frames per channel consumed */
    bool a_dac_begun, a_dac_ok, a_dac_dead;
    u32 dac_next, dac_end, dac_base, dac_hw, dac_last_raw;  /* bytes */
    u32 last_report_sec;       /* per-second tick report latch */
} mse_pres_t;

typedef struct mse_sb mse_sb_t;
typedef struct {
    JSValue self;              /* Dup of the MediaSource object */
    mse_ev_t ev;
    int state;                 /* MSE_MS_* */
    bool open_pending;         /* attached; sourceopen not yet fired */
    bool attached;
    int elidx;
    bool el_is_audio;
    mse_sb_t *sbs[MSE_MAX_SB];
    int n_sbs;
    double duration;           /* explicit duration; NaN = unset */
    bool has_duration;
    mse_pres_t *pres;          /* G5: presentation engine state */
} mse_ms_t;
struct mse_sb {
    JSValue self;              /* Dup of the SourceBuffer object (event target) */
    JSValue ms_obj;            /* Dup of the MediaSource object (keeps ms_t alive) */
    mse_ms_t *ms;
    bool abort_pending;        /* pump fires the abort cycle (abort + updateend) */
    mse_ev_t ev;
    char mime[160];
    bool updating;
    u8 *pend; u32 pend_len;    /* owned copy of one appendBuffer payload */
    bool have_init;
    fmp4_init_t init;          /* config pointers aim into init_buf */
    u8 *init_buf; u32 init_len;
    u64 base;                  /* absolute stream offset of the next chunk */
    double ts_offset;
    double r_start[MSE_MAX_RANGES], r_end[MSE_MAX_RANGES];
    int n_ranges;
    u64 quota_used;            /* sample bytes submitted, monotonic */
    u64 stat_samples, stat_bytes;
    void *av1;                 /* G2: av1dec_t for the AV1 video track */
    bool av1_dead;             /* G2: open/feed failed; stop trying */
    void *aac;                 /* G3: aacdec_glue_t for the AAC audio track */
    bool aac_dead;             /* G3: open/feed failed; stop trying */
    /* G5: video presentation queue (samples held compressed until
       the presentation clock calls for them) */
    mse_vq_t *vq_head, *vq_tail;
    u64 vq_bytes;
    u32 v_ts;                  /* video track timescale */
    double v_frame_dur;        /* nominal frame duration, seconds */
    double v_last_end;         /* end pts of the last queued sample */
    bool v_flushed;            /* av1dec_flush done at queue drain */
    bool v_final_done;         /* deferred [AV1] final printed */
    double a_last_end;         /* end pts of the last audio sample */
};
static void mse_av1_report(mse_sb_t *sb, const char *tag);  /* G2, below */
static void mse_aac_report(mse_sb_t *sb, const char *tag);  /* G3, below */
static void *mse_zalloc(u32 n) {
    u8 *p = (u8 *)malloc(n);
    if (p) for (u32 i = 0; i < n; i++) p[i] = 0;
    return p;
}
static JSClassID mse_ms_class_id, mse_sb_class_id, mse_tr_class_id;
static mse_ms_t *mse_live[MSE_LIVE_MAX];
static int mse_live_n;
static fmp4_seg_t mse_seg;     /* ~100 KB: static, pump-serialized under js_lock */

static mse_ms_t *mse_ms_this(JSValueConst v) { return (mse_ms_t *)JS_GetOpaque(v, mse_ms_class_id); }
static mse_sb_t *mse_sb_this(JSValueConst v) { return (mse_sb_t *)JS_GetOpaque(v, mse_sb_class_id); }
static void mse_live_add(mse_ms_t *m) {
    if (mse_live_n < MSE_LIVE_MAX) mse_live[mse_live_n++] = m;
}
static void mse_live_remove(mse_ms_t *m) {
    for (int i = 0; i < mse_live_n; i++)
        if (mse_live[i] == m) { mse_live[i] = mse_live[--mse_live_n]; return; }
}
static void mse_pres_free(mse_pres_t *p) {
    if (!p) return;
    for (int i = 0; i < MSE_PRES_FRAMES; i++)
        if (p->fr[i].used && p->fr[i].im.px) kfree(p->fr[i].im.px);
    if (p->abuf) free(p->abuf);
    free(p);
}
static void mse_ms_finalizer(JSRuntime *rt, JSValue val) {
    mse_ms_t *m = (mse_ms_t *)JS_GetOpaque(val, mse_ms_class_id);
    if (!m) return;
    mse_live_remove(m);
    mse_ev_free(rt, &m->ev);
    JS_FreeValueRT(rt, m->self);
    mse_pres_free(m->pres);
    free(m);
}
static void mse_sb_finalizer(JSRuntime *rt, JSValue val) {
    mse_sb_t *sb = (mse_sb_t *)JS_GetOpaque(val, mse_sb_class_id);
    if (!sb) return;
    mse_ev_free(rt, &sb->ev);
    JS_FreeValueRT(rt, sb->self);
    JS_FreeValueRT(rt, sb->ms_obj);
    if (sb->av1) av1dec_close((av1dec_t *)sb->av1);
    if (sb->aac) aacdec_glue_close((aacdec_glue_t *)sb->aac);
    while (sb->vq_head) {
        mse_vq_t *q = sb->vq_head;
        sb->vq_head = q->next;
        free(q->data);
        free(q);
    }
    if (sb->pend) free(sb->pend);
    if (sb->init_buf) free(sb->init_buf);
    free(sb);
}

/* --- MIME / codec support: the honest pipeline surface (recon E5/EY6).
   mp4 container with AV1 (dav1d, G2) / AVC (OpenH264, G2) / AAC-LC
   (self-written, G3). HEVC is filtered at the manifest layer, WebM /
   VP9 / Opus have no demuxer or decoder, HE-AAC is out of the AAC-LC
   scope: all answer false. --- */
static bool mse_codec_ok(const char *tok) {
    if (ls_streq(tok, "mp4a.40.2")) return true;
    if (tok[0] == 'a' && tok[1] == 'v' && tok[2] == '0' && tok[3] == '1') return true;  /* av01.* */
    if (tok[0] == 'a' && tok[1] == 'v' && tok[2] == 'c' && (tok[3] == '1' || tok[3] == '3')) return true;
    return false;
}
static bool mse_mime_supported(const char *mime) {
    char buf[192];
    u32 i = 0;
    while (mime[i] && i + 1 < sizeof(buf)) {
        char c = mime[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        buf[i] = c; i++;
    }
    buf[i] = 0;
    /* container token: up to ';' or end */
    char cont[32]; u32 ci = 0;
    while (buf[ci] && buf[ci] != ';' && ci + 1 < sizeof(cont)) { cont[ci] = buf[ci]; ci++; }
    cont[ci] = 0;
    while (ci && cont[ci - 1] == ' ') cont[--ci] = 0;
    if (!ls_streq(cont, "video/mp4") && !ls_streq(cont, "audio/mp4")) return false;
    const char *cp = buf;
    while (*cp && !(cp[0] == 'c' && cp[1] == 'o' && cp[2] == 'd' && cp[3] == 'e' &&
                    cp[4] == 'c' && cp[5] == 's')) cp++;
    if (!*cp) return true;                       /* container-only query */
    cp += 6;
    while (*cp == ' ' || *cp == '=') cp++;
    if (*cp == '"') cp++;
    bool any = false;
    while (*cp && *cp != '"') {
        char tok[40]; u32 ti = 0;
        while (*cp && *cp != ',' && *cp != '"' && ti + 1 < sizeof(tok)) tok[ti++] = *cp++;
        while (ti && tok[ti - 1] == ' ') tok[--ti] = 0;
        tok[ti] = 0;
        if (ti) { any = true; if (!mse_codec_ok(tok)) return false; }
        if (*cp == ',') { cp++; while (*cp == ' ') cp++; }
    }
    return any;
}

/* ---------------- MediaSource ---------------- */
static JSValue js_ms_ctor(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst *argv) {
    (void)new_target; (void)argc; (void)argv;
    JSValue o = JS_NewObjectClass(ctx, mse_ms_class_id);
    if (JS_IsException(o)) return o;
    mse_ms_t *m = (mse_ms_t *)mse_zalloc(sizeof(mse_ms_t));
    if (!m) { JS_FreeValue(ctx, o); return JS_EXCEPTION; }
    mse_ev_init(&m->ev);
    m->state = MSE_MS_CLOSED;
    m->elidx = -1;
    m->duration = 0; m->has_duration = false;
    m->self = JS_DupValue(ctx, o);
    JS_SetOpaque(o, m);
    JSValue sbs = JS_NewArray(ctx);
    JS_SetPropertyStr(ctx, o, "sourceBuffers", sbs);   /* SetProperty eats the value */
    mse_live_add(m);
    serial_text("[MSE] new MediaSource\r\n");
    return o;
}
static JSValue ms_get_ready_state(JSContext *ctx, JSValueConst this_val) {
    mse_ms_t *m = mse_ms_this(this_val);
    if (!m) return JS_NewString(ctx, "closed");
    return JS_NewString(ctx, m->state == MSE_MS_OPEN ? "open" :
                             m->state == MSE_MS_ENDED ? "ended" : "closed");
}
static JSValue ms_get_duration(JSContext *ctx, JSValueConst this_val) {
    mse_ms_t *m = mse_ms_this(this_val);
    if (!m || !m->has_duration) return el_med_nan(ctx);
    return JS_NewFloat64(ctx, m->duration);
}
static JSValue ms_set_duration(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    mse_ms_t *m = mse_ms_this(this_val);
    if (!m) return JS_ThrowTypeError(ctx, "duration is only available on a MediaSource");
    double d;
    if (JS_ToFloat64(ctx, &d, v)) return JS_EXCEPTION;
    if (d < 0) return JS_ThrowTypeError(ctx, "TypeError: duration must be non-negative");
    m->duration = d; m->has_duration = true;
    if (m->attached) browser_med_mse_set_dur(m->elidx, m->el_is_audio, d);
    return JS_UNDEFINED;
}
static JSValue ms_is_type_supported(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !JS_IsString(argv[0])) return JS_NewBool(ctx, 0);
    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s) return JS_EXCEPTION;
    bool ok = mse_mime_supported(s);
    JS_FreeCString(ctx, s);
    return JS_NewBool(ctx, ok);
}
static JSValue ms_add_source_buffer(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    mse_ms_t *m = mse_ms_this(this_val);
    if (!m) return JS_ThrowTypeError(ctx, "addSourceBuffer is only available on a MediaSource");
    if (m->state != MSE_MS_OPEN)
        return JS_ThrowTypeError(ctx, "InvalidStateError: MediaSource is not open");
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(ctx, "addSourceBuffer: MIME type required");
    const char *mime = JS_ToCString(ctx, argv[0]);
    if (!mime) return JS_EXCEPTION;
    if (!mse_mime_supported(mime)) {
        JS_FreeCString(ctx, mime);
        return JS_ThrowTypeError(ctx, "NotSupportedError: unsupported MIME type");
    }
    if (m->n_sbs >= MSE_MAX_SB) {
        JS_FreeCString(ctx, mime);
        return JS_ThrowTypeError(ctx, "QuotaExceededError: too many SourceBuffers");
    }
    JSValue o = JS_NewObjectClass(ctx, mse_sb_class_id);
    if (JS_IsException(o)) { JS_FreeCString(ctx, mime); return o; }
    mse_sb_t *sb = (mse_sb_t *)mse_zalloc(sizeof(mse_sb_t));
    if (!sb) { JS_FreeValue(ctx, o); JS_FreeCString(ctx, mime); return JS_EXCEPTION; }
    mse_ev_init(&sb->ev);
    sb->ms = m;
    sb->self = JS_DupValue(ctx, o);
    sb->ms_obj = JS_DupValue(ctx, this_val);
    ls_copy(sb->mime, mime, sizeof(sb->mime));
    JS_FreeCString(ctx, mime);
    JS_SetOpaque(o, sb);
    m->sbs[m->n_sbs++] = sb;
    JSValue arr = JS_GetPropertyStr(ctx, this_val, "sourceBuffers");
    if (JS_IsArray(ctx, arr)) {
        JSValue lv = JS_GetPropertyStr(ctx, arr, "length");
        int32_t ln = 0; JS_ToInt32(ctx, &ln, lv); JS_FreeValue(ctx, lv);
        JS_SetPropertyUint32(ctx, arr, (u32)ln, JS_DupValue(ctx, o));  /* eats the Dup */
    }
    JS_FreeValue(ctx, arr);
    serial_text("[MSE] addSourceBuffer ok\r\n");
    return o;
}
static JSValue ms_end_of_stream(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    mse_ms_t *m = mse_ms_this(this_val);
    if (!m) return JS_ThrowTypeError(ctx, "endOfStream is only available on a MediaSource");
    if (m->state != MSE_MS_OPEN)
        return JS_ThrowTypeError(ctx, "InvalidStateError: MediaSource is not open");
    for (int i = 0; i < m->n_sbs; i++)
        if (m->sbs[i]->updating)
            return JS_ThrowTypeError(ctx, "InvalidStateError: a SourceBuffer is updating");
    m->state = MSE_MS_ENDED;
    if (!m->has_duration) {
        double mx = 0;
        for (int i = 0; i < m->n_sbs; i++) {
            mse_sb_t *sb = m->sbs[i];
            for (int r = 0; r < sb->n_ranges; r++)
                if (sb->r_end[r] > mx) mx = sb->r_end[r];
        }
        m->duration = mx; m->has_duration = true;
    }
    if (m->attached) browser_med_mse_set_dur(m->elidx, m->el_is_audio, m->duration);
    if (m->pres) m->pres->eos = true;
    for (int i = 0; i < m->n_sbs; i++) {
        mse_sb_t *sb = m->sbs[i];
        if (sb->av1) {
            /* G5: with presentation running, the tail frames are
               still compressed in the queue; the engine flushes
               and prints [AV1] final when the presentation drains
               (checkpoint §11.4 — same line, later moment). */
            bool defer = m->pres && m->pres->active && !m->el_is_audio &&
                         sb->v_ts && !sb->v_final_done;
            if (!defer) {
                if (av1dec_flush((av1dec_t *)sb->av1) < 0)
                    serial_text("[AV1] flush error\r\n");
                mse_av1_report(sb, "final");
            }
        }
        if (sb->aac) mse_aac_report(sb, "final");
    }
    serial_text("[MSE] endOfStream\r\n");
    return JS_UNDEFINED;
}
static JSValue ms_get_on(JSContext *ctx, JSValueConst this_val, int magic) {
    mse_ms_t *m = mse_ms_this(this_val);
    if (!m) return JS_UNDEFINED;
    return JS_DupValue(ctx, m->ev.on[magic]);
}
static JSValue ms_set_on(JSContext *ctx, JSValueConst this_val, JSValueConst v, int magic) {
    mse_ms_t *m = mse_ms_this(this_val);
    if (!m) return JS_UNDEFINED;
    JS_FreeValue(ctx, m->ev.on[magic]);
    m->ev.on[magic] = JS_IsFunction(ctx, v) ? JS_DupValue(ctx, v) : JS_UNDEFINED;
    return JS_UNDEFINED;
}
static JSValue ms_add_event_listener(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    mse_ms_t *m = mse_ms_this(this_val);
    if (!m) return JS_ThrowTypeError(ctx, "addEventListener is only available on a MediaSource");
    return mse_ev_add(ctx, &m->ev, mse_ms_ev_names, MSE_MS_NEV, this_val, argc, argv, false);
}
static JSValue ms_remove_event_listener(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    mse_ms_t *m = mse_ms_this(this_val);
    if (!m) return JS_ThrowTypeError(ctx, "removeEventListener is only available on a MediaSource");
    return mse_ev_add(ctx, &m->ev, mse_ms_ev_names, MSE_MS_NEV, this_val, argc, argv, true);
}
static const JSCFunctionListEntry ms_proto_funcs[] = {
    JS_CFUNC_DEF("addSourceBuffer", 1, ms_add_source_buffer),
    JS_CFUNC_DEF("endOfStream", 0, ms_end_of_stream),
    JS_CFUNC_DEF("addEventListener", 2, ms_add_event_listener),
    JS_CFUNC_DEF("removeEventListener", 2, ms_remove_event_listener),
    JS_CGETSET_DEF("readyState", ms_get_ready_state, el_noop_set),
    JS_CGETSET_DEF("duration", ms_get_duration, ms_set_duration),
    JS_CGETSET_MAGIC_DEF("onsourceopen", ms_get_on, ms_set_on, MSE_EV_MS_SOURCEOPEN),
    JS_CGETSET_MAGIC_DEF("onsourceended", ms_get_on, ms_set_on, MSE_EV_MS_SOURCEENDED),
    JS_CGETSET_MAGIC_DEF("onsourceclose", ms_get_on, ms_set_on, MSE_EV_MS_SOURCECLOSE),
};

/* ---------------- TimeRanges (snapshot) ---------------- */
typedef struct { int n; double s[MSE_MAX_RANGES], e[MSE_MAX_RANGES]; } mse_tr_t;
static mse_tr_t *mse_tr_this(JSValueConst v) { return (mse_tr_t *)JS_GetOpaque(v, mse_tr_class_id); }
static void mse_tr_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    mse_tr_t *t = (mse_tr_t *)JS_GetOpaque(val, mse_tr_class_id);
    if (t) free(t);
}
static JSValue mse_tr_new(JSContext *ctx, const double *s, const double *e, int n) {
    JSValue o = JS_NewObjectClass(ctx, mse_tr_class_id);
    if (JS_IsException(o)) return o;
    mse_tr_t *t = (mse_tr_t *)mse_zalloc(sizeof(mse_tr_t));
    if (!t) { JS_FreeValue(ctx, o); return JS_EXCEPTION; }
    t->n = n;
    for (int i = 0; i < n; i++) { t->s[i] = s[i]; t->e[i] = e[i]; }
    JS_SetOpaque(o, t);
    return o;
}
static JSValue tr_get_length(JSContext *ctx, JSValueConst this_val) {
    mse_tr_t *t = mse_tr_this(this_val);
    return JS_NewInt32(ctx, t ? t->n : 0);
}
static JSValue tr_start(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    mse_tr_t *t = mse_tr_this(this_val);
    int32_t i = -1;
    if (argc >= 1) JS_ToInt32(ctx, &i, argv[0]);
    if (!t || i < 0 || i >= t->n) return JS_ThrowTypeError(ctx, "IndexSizeError: TimeRanges index out of range");
    return JS_NewFloat64(ctx, t->s[i]);
}
static JSValue tr_end(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    mse_tr_t *t = mse_tr_this(this_val);
    int32_t i = -1;
    if (argc >= 1) JS_ToInt32(ctx, &i, argv[0]);
    if (!t || i < 0 || i >= t->n) return JS_ThrowTypeError(ctx, "IndexSizeError: TimeRanges index out of range");
    return JS_NewFloat64(ctx, t->e[i]);
}
static const JSCFunctionListEntry tr_proto_funcs[] = {
    JS_CFUNC_DEF("start", 1, tr_start),
    JS_CFUNC_DEF("end", 1, tr_end),
    JS_CGETSET_DEF("length", tr_get_length, el_noop_set),
};

/* ---------------- SourceBuffer ---------------- */
/* ---------------- G5: presentation plumbing ----------------
 * The presentation engine state (mse_pres_t) hangs off the
 * MediaSource; the settle runs at the tail of mse_pump_settle.
 * Design: streaming-fmp4/checkpoint.md §11.2. */
static u32 mse_fnv1a32(const u8 *p, u32 n) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}
static u32 mse_ms_of(double sec) {
    if (sec < 0) sec = 0;
    return (u32)(sec * 1000.0 + 0.5);
}
static mse_pres_t *mse_pres_ensure(mse_ms_t *m) {
    if (!m->pres) {
        m->pres = (mse_pres_t *)mse_zalloc(sizeof(mse_pres_t));
        if (m->pres) m->pres->last_pres_pts = -1.0;
    }
    return m->pres;
}
static double mse_clock_for_el(int elidx) {
    for (int i = 0; i < mse_live_n; i++) {
        mse_ms_t *m = mse_live[i];
        if (m->attached && m->elidx == elidx && m->pres)
            return m->pres->clock;
    }
    return 0.0;
}
/* AAC PCM callback: append the decoded frame to the presentation
   buffer of the owning MediaSource. Runs inside the G3 eager
   decode at append time; the buffer is the clock's audio
   coverage. The stream format is latched from the first frame; a
   mid-stream switch drops audio (loudly impossible for fMP4). */
static void mse_aac_pcm_cb(void *ctx, const short *pcm, u32 samples_per_ch,
                           u32 ch, u32 sr) {
    mse_sb_t *sb = (mse_sb_t *)ctx;
    mse_ms_t *m = sb->ms;
    if (!m || !m->pres) return;
    mse_pres_t *p = m->pres;
    if (!p->a_sr) { p->a_sr = sr; p->a_ch = ch; }
    if (sr != p->a_sr || ch != p->a_ch) return;
    u32 bytes = samples_per_ch * ch * 2;
    if (p->abuf_len + bytes > p->abuf_cap) {
        u32 ncap = (p->abuf_len + bytes) * 2 + 65536;
        u8 *nb = (u8 *)malloc(ncap);
        if (!nb) return;
        for (u32 i = 0; i < p->abuf_len; i++) nb[i] = p->abuf[i];
        free(p->abuf);
        p->abuf = nb; p->abuf_cap = ncap;
    }
    const u8 *src = (const u8 *)pcm;
    for (u32 i = 0; i < bytes; i++) p->abuf[p->abuf_len + i] = src[i];
    p->abuf_len += bytes;
}
/* dav1d frame callback: convert the picture to RGB and hold it in
   the frame store for the presentation clock. Runs inside the
   av1dec drain. Pictures without a container timestamp, with
   >8-bit depth, or with an out-of-scope layout/matrix are refused
   loudly (once) — decode accounting in the glue is unaffected. */
static void mse_av1_frame_cb(void *ctx, const av1dec_frame_t *f) {
    mse_sb_t *sb = (mse_sb_t *)ctx;
    mse_ms_t *m = sb->ms;
    if (!m || !m->pres) return;
    mse_pres_t *p = m->pres;
    if (f->pts == (-9223372036854775807LL - 1)) {   /* INT64_MIN */
        if (!p->pts_missing) {
            p->pts_missing = true;
            serial_text("[MSEP] pts-missing\r\n");
        }
        return;
    }
    int layout;
    switch (f->layout) {
        case 0: layout = YUV2RGB_LAYOUT_400; break;
        case 1: layout = YUV2RGB_LAYOUT_420; break;
        case 2: layout = YUV2RGB_LAYOUT_422; break;
        case 3: layout = YUV2RGB_LAYOUT_444; break;
        default: layout = -1; break;
    }
    int matrix;
    if (f->matrix == 1) matrix = YUV2RGB_MATRIX_709;        /* DAV1D_MC_BT709 */
    else if (f->matrix == 6) matrix = YUV2RGB_MATRIX_601;   /* DAV1D_MC_BT601 */
    else if (f->matrix == 2)                                /* unknown */
        matrix = f->h >= 576 ? YUV2RGB_MATRIX_709 : YUV2RGB_MATRIX_601;
    else matrix = -1;
    if (f->bpc != 8 || layout < 0 || matrix < 0 || f->stride[0] < 0 ||
        (layout != YUV2RGB_LAYOUT_400 &&
         (f->stride[1] < 0 || f->stride[2] < 0))) {
        if (!p->v_unsupported) {
            p->v_unsupported = true;
            serial_text("[MSEP] frame-unsupported bpc="); serial_hex32((u32)f->bpc);
            serial_text(" layout="); serial_hex32((u32)f->layout);
            serial_text(" matrix="); serial_hex32((u32)f->matrix);
            serial_text("\r\n");
        }
        return;
    }
    if (!sb->v_ts) return;
    double pts = (double)f->pts / (double)sb->v_ts + sb->ts_offset;
    int slot = -1;
    for (int i = 0; i < MSE_PRES_FRAMES; i++)
        if (!p->fr[i].used) { slot = i; break; }
    if (slot < 0) {   /* full: drop the oldest unpresented frame */
        slot = 0;
        for (int i = 1; i < MSE_PRES_FRAMES; i++)
            if (p->fr[i].pts < p->fr[slot].pts) slot = i;
        kfree(p->fr[slot].im.px);
        p->fr[slot].used = false;
        p->v_skipped++;
    }
    u32 *px = (u32 *)kmalloc((u64)f->w * f->h * 4);
    if (!px) return;
    yuv2rgb_convert(f->plane[0], (u32)f->stride[0],
                    f->plane[1], (u32)f->stride[1],
                    f->plane[2], (u32)f->stride[2],
                    f->w, f->h, layout, matrix, f->full_range, px);
    p->fr[slot].im.w = (int)f->w;
    p->fr[slot].im.h = (int)f->h;
    p->fr[slot].im.px = px;
    p->fr[slot].pts = pts;
    p->fr[slot].used = true;
}
static bool mse_vq_push(mse_sb_t *sb, const u8 *data, u32 len,
                        double pts, double dur, u64 pts_units) {
    mse_vq_t *q = (mse_vq_t *)malloc(sizeof(mse_vq_t));
    if (!q) return false;
    q->data = (u8 *)malloc(len ? len : 1);
    if (!q->data) { free(q); return false; }
    for (u32 i = 0; i < len; i++) q->data[i] = data[i];
    q->len = len; q->pts = pts; q->dur = dur; q->pts_units = pts_units;
    q->next = 0;
    if (sb->vq_tail) sb->vq_tail->next = q; else sb->vq_head = q;
    sb->vq_tail = q;
    sb->vq_bytes += len;
    return true;
}
static bool mse_av1_ensure_open(mse_sb_t *sb, const fmp4_track_t *tr) {
    if (sb->av1) return true;
    if (sb->av1_dead) return false;
    sb->av1 = av1dec_open(tr->config, tr->config_len);
    if (!sb->av1) {
        sb->av1_dead = true;
        serial_text("[AV1] open failed\r\n");
        return false;
    }
    av1dec_set_frame_cb((av1dec_t *)sb->av1, mse_av1_frame_cb, sb);
    serial_text("[AV1] open ok\r\n");
    return true;
}

/* G2/G3 decoder hook: samples arrive in decode order. The data
   pointer aims into the pending chunk being processed and is valid
   only for the duration of the call. AV1 video samples go to the
   vendored dav1d via av1dec, AAC audio samples to the self-developed
   aacdec via aacdec_glue; G5 presentation hangs off both (frame/PCM
   callbacks + the video queue — see the plumbing above). Other
   codecs are accounted and dropped until their decoders land
   (AVC/OpenH264). */
static void mse_av1_report(mse_sb_t *sb, const char *tag) {
    u32 frames, w, h;
    u64 digest;
    av1dec_stats((av1dec_t *)sb->av1, &frames, &digest, &w, &h);
    serial_text("[AV1] "); serial_text(tag);
    serial_text(" frames="); serial_hex32(frames);
    serial_text(" digest="); serial_hex64(digest);
    serial_text(" "); serial_hex32(w); serial_text("x"); serial_hex32(h);
    serial_text("\r\n");
}
static void mse_aac_report(mse_sb_t *sb, const char *tag) {
    u32 frames, sr, ch, errors;
    u64 samples, digest;
    aacdec_glue_stats((aacdec_glue_t *)sb->aac, &frames, &samples,
                      &digest, &sr, &ch, &errors);
    serial_text("[AAC] "); serial_text(tag);
    serial_text(" frames="); serial_hex32(frames);
    serial_text(" samples="); serial_hex64(samples);
    serial_text(" digest="); serial_hex64(digest);
    serial_text(" "); serial_hex32(sr); serial_text("Hz ch=");
    serial_hex32(ch);
    serial_text(" err="); serial_hex32(errors);
    serial_text("\r\n");
}
static void mse_decoder_submit(mse_sb_t *sb, const fmp4_sample_t *smp,
                               const u8 *data, double ps, double pe) {
    sb->stat_samples++;
    sb->stat_bytes += smp->size;
    sb->quota_used += smp->size;
    if (smp->track_idx >= sb->init.n_tracks) return;
    const fmp4_track_t *tr = &sb->init.tracks[smp->track_idx];
    if (tr->kind == FMP4_KIND_AUDIO && tr->codec == FMP4_CODEC_MP4A) {
        if (!sb->aac && !sb->aac_dead) {
            sb->aac = aacdec_glue_open_esds(tr->config, tr->config_len);
            if (!sb->aac) {
                sb->aac_dead = true;
                serial_text("[AAC] open failed\r\n");
                return;
            }
            aacdec_glue_set_pcm_cb((aacdec_glue_t *)sb->aac,
                                   mse_aac_pcm_cb, sb);
            serial_text("[AAC] open ok\r\n");
        }
        /* G5: latch the audio timeline extent for the clock's
           coverage math (PCM itself lands via the callback). */
        if (sb->ms && sb->ms->pres) {
            mse_pres_t *p = sb->ms->pres;
            if (!p->a_sr && p->a_end_pts == 0.0) p->a_start_pts = ps;
            if (pe > sb->a_last_end) sb->a_last_end = pe;
            p->a_end_pts = sb->a_last_end;
        }
        if (sb->aac) {
            int rc = aacdec_glue_feed((aacdec_glue_t *)sb->aac, data, smp->size);
            if (rc < 0) {
                serial_text("[AAC] decode error rc="); serial_hex32((u32)rc);
                serial_text("\r\n");
                aacdec_glue_close((aacdec_glue_t *)sb->aac);
                sb->aac = NULL;
                sb->aac_dead = true;
            }
        }
        return;
    }
    if (tr->kind != FMP4_KIND_VIDEO || tr->codec != FMP4_CODEC_AV1) return;
    if (!mse_av1_ensure_open(sb, tr)) return;
    sb->v_ts = tr->timescale;
    if (!sb->v_frame_dur)
        sb->v_frame_dur = (double)smp->duration / (double)tr->timescale;
    if (pe > sb->v_last_end) sb->v_last_end = pe;
    /* G5: with a presentation attached to a <video> element, the
       sample waits compressed in the queue and the clock paces its
       decode; without one it decodes now (G2 accounting only). */
    if (sb->ms && sb->ms->attached && sb->ms->pres && !sb->ms->el_is_audio) {
        if (!mse_vq_push(sb, data, smp->size, ps, pe - ps, smp->pts))
            serial_text("[MSEP] queue oom\r\n");
        return;
    }
    if (sb->av1) {
        int rc = av1dec_feed((av1dec_t *)sb->av1, data, smp->size);
        if (rc < 0) {
            serial_text("[AV1] feed error rc="); serial_hex32((u32)rc);
            serial_text("\r\n");
            av1dec_close((av1dec_t *)sb->av1);
            sb->av1 = NULL;
            sb->av1_dead = true;
        }
    }
}
static void mse_range_add(mse_sb_t *sb, double s, double e) {
    if (e <= s) return;
    /* insert-merge over the small sorted array */
    int i = 0;
    while (i < sb->n_ranges && sb->r_end[i] < s) i++;
    int j = i;
    while (j < sb->n_ranges && sb->r_start[j] <= e) {
        if (sb->r_start[j] < s) s = sb->r_start[j];
        if (sb->r_end[j] > e) e = sb->r_end[j];
        j++;
    }
    if (i < j) {   /* swallowed [i, j): collapse into slot i */
        sb->r_start[i] = s; sb->r_end[i] = e;
        int tail = sb->n_ranges - j;
        for (int k = 0; k < tail; k++) {
            sb->r_start[i + 1 + k] = sb->r_start[j + k];
            sb->r_end[i + 1 + k] = sb->r_end[j + k];
        }
        sb->n_ranges -= (j - i - 1);
        return;
    }
    if (sb->n_ranges >= MSE_MAX_RANGES) {
        /* cap reached: widen the nearest range (coverage stays a superset) */
        int best = 0; double bd = 1e30;
        for (int k = 0; k < sb->n_ranges; k++) {
            double d = s > sb->r_end[k] ? s - sb->r_end[k] : sb->r_start[k] - e;
            if (d < bd) { bd = d; best = k; }
        }
        if (s < sb->r_start[best]) sb->r_start[best] = s;
        if (e > sb->r_end[best]) sb->r_end[best] = e;
        return;
    }
    for (int k = sb->n_ranges; k > i; k--) {
        sb->r_start[k] = sb->r_start[k - 1];
        sb->r_end[k] = sb->r_end[k - 1];
    }
    sb->r_start[i] = s; sb->r_end[i] = e;
    sb->n_ranges++;
}
/* Parse sb->pend. Returns 0 ok, else an fmp4 error code (<0) or -100
   for quota overflow mid-stream. */
static int mse_sb_parse(mse_sb_t *sb) {
    const u8 *buf = sb->pend;
    u32 len = sb->pend_len, off = 0;
    if (!sb->have_init) {
        fmp4_init_t ini;
        int rc = fmp4_parse_init(buf, len, &ini);
        if (rc < 0) return rc;
        u8 *keep = (u8 *)malloc(ini.init_len ? (u32)ini.init_len : 1);
        if (!keep) return -2;
        for (u32 k = 0; k < ini.init_len; k++) keep[k] = buf[k];
        /* re-parse from the retained copy so config pointers aim into it */
        rc = fmp4_parse_init(keep, (u32)ini.init_len, &sb->init);
        if (rc < 0) { free(keep); return rc; }
        sb->init_buf = keep;
        sb->init_len = (u32)ini.init_len;
        sb->have_init = true;
        sb->base = ini.init_len;
        off = (u32)ini.init_len;
        serial_text("[MSE] init tracks="); serial_hex32(sb->init.n_tracks);
        serial_text(" len="); serial_hex32(sb->init_len); serial_text("\r\n");
    }
    while (off < len) {
        u64 chunk_base = sb->base;
        int rc = fmp4_parse_segment(&sb->init, buf + off, len - off, chunk_base, &mse_seg);
        if (rc == 0) { sb->base += (len - off); off = len; break; }  /* mfra tail */
        if (rc < 0) return rc;
        for (u32 si = 0; si < mse_seg.n_samples; si++) {
            fmp4_sample_t *smp = &mse_seg.samples[si];
            if (smp->track_idx >= sb->init.n_tracks) continue;
            const fmp4_track_t *tr = &sb->init.tracks[smp->track_idx];
            if (!tr->timescale) continue;
            const u8 *data = buf + off + (smp->offset - chunk_base);
            double ps = (double)smp->pts / (double)tr->timescale + sb->ts_offset;
            double pe = (double)(smp->pts + smp->duration) / (double)tr->timescale + sb->ts_offset;
            mse_decoder_submit(sb, smp, data, ps, pe);
            mse_range_add(sb, ps, pe);
            if (sb->quota_used > MSE_QUOTA_BYTES) return -100;
        }
        serial_text("[MSE] seg samples="); serial_hex32(mse_seg.n_samples);
        serial_text(" bytes="); serial_hex32((u32)mse_seg.mdat_len); serial_text("\r\n");
        if (sb->av1) mse_av1_report(sb, "seg");
        if (sb->aac) mse_aac_report(sb, "seg");
        off += (u32)rc;
        sb->base += (u64)rc;
    }
    return 0;
}
/* ---------------- G5: presentation engine ----------------
 * One shared nominal clock per MediaSource (guest ticks, the o194
 * convention), advanced only as far as both tracks' coverage
 * reaches: video coverage is the newest stored frame's end (or the
 * track end once the queue is drained and flushed), audio coverage
 * is the buffered PCM end. A stall is buffering, never a skip.
 * Audio consumption is derived from the clock; the DAC (when a
 * backend accepted 48 kHz stereo) is fed chunk-wise with the
 * device position as a clamp, exactly like browser_audio_pump. */
static bool mse_pres_fr_any(mse_pres_t *p);
static bool mse_pres_dac_submit(mse_pres_t *p, u32 off) {
    u32 clen = p->abuf_len - off;
    if (clen > AUD_STREAM_CHUNK) clen = AUD_STREAM_CHUNK;
    if (audio_stream_write(p->abuf + off, clen) != 0) {
        p->a_dac_dead = true; p->dac_end = 0;
        serial_text("[MSEP] dac write-fail\r\n");
        return false;
    }
    p->dac_base = off; p->dac_hw = off; p->dac_last_raw = off;
    p->dac_end = off + clen; p->dac_next = p->dac_end;
    serial_text("[MSEP] dac submit off="); serial_hex32(off);
    serial_text(" len="); serial_hex32(clen);
    serial_text(" lpib="); serial_hex32(audio_stream_played());
    serial_text("\r\n");
    return true;
}
static void mse_pres_decode_ahead(mse_ms_t *m, mse_sb_t *vsb, mse_pres_t *p) {
    double horizon = p->clock + 0.35;
    if (!p->v_presented && vsb->vq_head) {
        /* bootstrap: always decode the head sample, wherever the
           stream's first pts sits */
        bool any = false;
        for (int i = 0; i < MSE_PRES_FRAMES; i++) if (p->fr[i].used) any = true;
        if (!any && vsb->vq_head->pts > horizon) horizon = vsb->vq_head->pts;
    }
    while (vsb->vq_head && vsb->vq_head->pts <= horizon) {
        int used = 0;
        for (int i = 0; i < MSE_PRES_FRAMES; i++) if (p->fr[i].used) used++;
        if (used >= MSE_PRES_FRAMES) break;
        mse_vq_t *q = vsb->vq_head;
        vsb->vq_head = q->next;
        if (!vsb->vq_head) vsb->vq_tail = 0;
        vsb->vq_bytes -= q->len;
        int rc = av1dec_feed_pts((av1dec_t *)vsb->av1, q->data, q->len,
                                 (long long)q->pts_units);
        free(q->data); free(q);
        if (rc < 0) {
            serial_text("[AV1] feed error rc="); serial_hex32((u32)rc);
            serial_text("\r\n");
            av1dec_close((av1dec_t *)vsb->av1);
            vsb->av1 = NULL; vsb->av1_dead = true;
            p->error = true;
            browser_med_mse_set_error(m->elidx, m->el_is_audio);
            jsdom_fire_media(m->elidx, 4);
            return;
        }
    }
    if (!vsb->vq_head && p->eos && !vsb->v_flushed && vsb->av1) {
        if (av1dec_flush((av1dec_t *)vsb->av1) < 0)
            serial_text("[AV1] flush error\r\n");
        vsb->v_flushed = true;
    }
    if (!vsb->vq_head && vsb->v_flushed && !vsb->v_final_done) {
        vsb->v_final_done = true;
        if (vsb->av1) mse_av1_report(vsb, "final");
    }
}
static void mse_pres_present(mse_ms_t *m, mse_pres_t *p) {
    int best = -1;
    for (int i = 0; i < MSE_PRES_FRAMES; i++) {
        if (!p->fr[i].used) continue;
        if (p->fr[i].pts <= p->clock + 1e-9 &&
            (best < 0 || p->fr[i].pts > p->fr[best].pts)) best = i;
    }
    if (best < 0) return;
    double bpts = p->fr[best].pts;
    for (int i = 0; i < MSE_PRES_FRAMES; i++) {
        if (p->fr[i].used && p->fr[i].pts < bpts - 1e-9) {
            kfree(p->fr[i].im.px);
            p->fr[i].used = false;
            p->v_skipped++;
        }
    }
    img_t im = p->fr[best].im;
    p->fr[best].used = false;
    p->last_pres_pts = bpts;
    u32 sha = mse_fnv1a32((const u8 *)im.px, (u32)im.w * (u32)im.h * 4);
    browser_vid_mse_frame(m->elidx, &im);
    p->v_presented++;
    serial_text("[MSEP] present pts="); serial_hex32(mse_ms_of(bpts));
    serial_text(" sha="); serial_hex32(sha);
    serial_text(" n="); serial_hex32(p->v_presented);
    serial_text("\r\n");
}
static void mse_pres_audio(mse_pres_t *p) {
    if (!p->a_sr || !p->a_ch) return;
    u32 frame_bytes = p->a_ch * 2;
    u32 total_frames = p->abuf_len / frame_bytes;
    double want = (p->clock - p->a_start_pts) * (double)p->a_sr;
    u32 want_f = want <= 0.0 ? 0 : (u32)(want + 0.5);
    if (want_f > total_frames) want_f = total_frames;
    if (!p->a_dac_begun) {
        p->a_dac_begun = true;
        if (p->a_sr == 48000 && p->a_ch == 2) {
            int rc = audio_stream_begin(48000, 2, 16);
            if (rc == 0) {
                p->a_dac_ok = true;
                serial_text("[MSEP] dac ok ");
                serial_text(audio_name());
                serial_text("\r\n");
            } else if (rc == -2) {
                serial_text("[MSEP] dac none (silent)\r\n");
            } else {
                p->a_dac_dead = true;
                serial_text("[MSEP] dac fmt-unsupported\r\n");
            }
        } else {
            serial_text("[MSEP] dac skip sr="); serial_hex32(p->a_sr);
            serial_text(" ch="); serial_hex32(p->a_ch);
            serial_text(" (silent nominal)\r\n");
        }
    }
    if (p->a_dac_ok && !p->a_dac_dead) {
        /* The DAC is a sink, never the clock: a_consumed (below) is
           purely clock-derived. The device position only gates
           feeding — one chunk in flight; the next chunk starts
           when the device drained the current one AND the
           presentation clock has reached that chunk's start. An
           LPIB wrap means the device looped back over the chunk
           (QEMU HDA cycles its BDL while RUN is set): stop it
           instead of letting it repeat content or — as a first
           version of this code did — crediting the whole chunk as
           consumed per wrap, which ran the audio position seconds
           ahead of the clock under TCG time dilation. */
        u32 want_b = want_f * 4;
        if (p->dac_end != 0) {
            u32 raw = p->dac_base + audio_stream_played();
            if (raw + 4096 < p->dac_last_raw) {
                audio_stream_stop();
                p->dac_next = p->dac_end;
                p->dac_hw = p->dac_end;
                p->dac_end = 0;
            } else {
                if (raw > p->dac_hw) p->dac_hw = raw;
                p->dac_last_raw = raw;
                if (p->dac_hw >= p->dac_end) {
                    p->dac_next = p->dac_end;
                    p->dac_end = 0;
                }
            }
        }
        if (p->dac_end == 0 && p->dac_next < p->abuf_len &&
            want_b > p->dac_next) {
            mse_pres_dac_submit(p, p->dac_next);
        }
    }
    if (want_f > p->a_consumed) p->a_consumed = want_f;
}
static void mse_pres_finish(mse_ms_t *m, mse_pres_t *p,
                            mse_sb_t *vsb, mse_sb_t *asb) {
    p->ended = true;
    if (p->a_dac_ok) { audio_stream_stop(); p->dac_end = 0; }
    browser_med_mse_set_ended(m->elidx, m->el_is_audio);
    double aud_pos = (asb && p->a_sr)
        ? p->a_start_pts + (double)p->a_consumed / (double)p->a_sr
        : p->clock;
    double vid_end = vsb ? p->last_pres_pts +
        (vsb->v_frame_dur ? vsb->v_frame_dur : 0.0) : p->clock;
    double off = aud_pos - vid_end;
    if (off < 0) off = -off;
    u32 dec = 0;
    if (vsb && vsb->av1) {
        u64 dg; u32 w, h;
        av1dec_stats((av1dec_t *)vsb->av1, &dec, &dg, &w, &h);
    }
    serial_text("[MSEP] final presented="); serial_hex32(p->v_presented);
    serial_text(" skipped="); serial_hex32(p->v_skipped);
    serial_text(" decoded="); serial_hex32(dec);
    serial_text(" audsamples="); serial_hex32(p->a_consumed);
    serial_text(" clock="); serial_hex32(mse_ms_of(p->clock));
    serial_text(" offset="); serial_hex32(mse_ms_of(off));
    serial_text(" stalls="); serial_hex32(p->stall_beats);
    serial_text("\r\n");
    jsdom_fire_media(m->elidx, 3);
}
static void mse_pres_settle(mse_ms_t *m) {
    mse_pres_t *p = m->pres;
    if (!p || !p->active || p->ended || p->error) return;
    if (!m->attached || m->elidx < 0) {
        p->last_tick = sched_ticks_count();
        return;
    }
    bool paused = true;
    if (m->el_is_audio)
        browser_aud_get(m->elidx, &paused, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    else
        browser_vid_get(m->elidx, 0, &paused, 0, 0, 0, 0, 0, 0, 0);
    u64 now = sched_ticks_count();
    if (!p->started) {
        p->started = true;
        p->last_tick = now;
        p->last_paused = paused;
        serial_text("[MSEP] start el="); serial_hex32((u32)m->elidx);
        serial_text("\r\n");
        if (!paused) jsdom_fire_media(m->elidx, 1);
    }
    if (paused != p->last_paused) {
        p->last_paused = paused;
        jsdom_fire_media(m->elidx, paused ? 2 : 1);
    }
    if (paused) { p->last_tick = now; return; }
    double dt = (double)(now - p->last_tick) / 100.0;
    p->last_tick = now;
    if (dt <= 0.0) return;
    if (dt > 2.0) dt = 2.0;
    mse_sb_t *vsb = 0, *asb = 0;
    for (int i = 0; i < m->n_sbs; i++) {
        if (m->sbs[i]->v_ts && !vsb) vsb = m->sbs[i];
        if (m->sbs[i]->aac && !asb) asb = m->sbs[i];
    }
    if (vsb && !m->el_is_audio) mse_pres_decode_ahead(m, vsb, p);
    if (p->error) return;
    /* Coverage-limited advance: an incomplete track clamps the
       clock to what it has already supplied; a track that is done
       (EOS + drained) stops clamping, so the longer track's tail
       still plays out; once both are done the clock settles at the
       later track end. */
    double target = p->clock + dt;
    double abuf_end = (asb && p->a_sr)
        ? p->a_start_pts + (double)(p->abuf_len / (p->a_ch * 2)) / (double)p->a_sr
        : 0.0;
    bool v_done_eos = !vsb || m->el_is_audio ||
        (p->eos && !vsb->vq_head && vsb->v_flushed);
    bool a_done_eos = !asb ||
        (p->eos && p->a_sr &&
         p->a_consumed >= p->abuf_len / (p->a_ch * 2));
    if (vsb && !m->el_is_audio && !v_done_eos) {
        double cov = p->clock, mx = -1.0;
        for (int i = 0; i < MSE_PRES_FRAMES; i++)
            if (p->fr[i].used && p->fr[i].pts > mx) mx = p->fr[i].pts;
        if (mx >= 0.0) cov = mx + vsb->v_frame_dur;
        if (target > cov) target = cov;
    }
    if (asb && p->a_sr && !a_done_eos && target > abuf_end)
        target = abuf_end;
    if (v_done_eos && a_done_eos) {
        double end = p->clock;
        if (vsb && vsb->v_last_end > end) end = vsb->v_last_end;
        if (asb && p->a_sr && abuf_end > end) end = abuf_end;
        if (target > end) target = end;
    }
    if (target <= p->clock) p->stall_beats++;
    else p->clock = target;
    if (vsb && !m->el_is_audio) mse_pres_present(m, p);
    if (asb) mse_pres_audio(p);
    u32 csec = (u32)p->clock;
    if (csec != p->last_report_sec) {
        p->last_report_sec = csec;
        double aud_pos = p->a_sr
            ? p->a_start_pts + (double)p->a_consumed / (double)p->a_sr
            : p->clock;
        double vpos = p->last_pres_pts >= 0.0 ? p->last_pres_pts : 0.0;
        double off = aud_pos - vpos;
        if (off < 0) off = -off;
        serial_text("[MSEP] tick clock="); serial_hex32(mse_ms_of(p->clock));
        serial_text(" vid="); serial_hex32(mse_ms_of(vpos));
        serial_text(" aud="); serial_hex32(mse_ms_of(aud_pos));
        serial_text(" offset="); serial_hex32(mse_ms_of(off));
        serial_text("\r\n");
    }
    if (p->eos) {
        bool vdone = !vsb || m->el_is_audio ||
            ((!vsb->vq_head && vsb->v_flushed) && !mse_pres_fr_any(p));
        bool adone = !asb ||
            (p->a_sr && p->a_consumed >= p->abuf_len / (p->a_ch * 2));
        if (vdone && adone) mse_pres_finish(m, p, vsb, asb);
    }
}
static bool mse_pres_fr_any(mse_pres_t *p) {
    for (int i = 0; i < MSE_PRES_FRAMES; i++) if (p->fr[i].used) return true;
    return false;
}

static JSValue sb_append_buffer(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    mse_sb_t *sb = mse_sb_this(this_val);
    if (!sb) return JS_ThrowTypeError(ctx, "appendBuffer is only available on a SourceBuffer");
    if (argc < 1) return JS_ThrowTypeError(ctx, "appendBuffer: data required");
    if (!sb->ms || sb->ms->state != MSE_MS_OPEN)
        return JS_ThrowTypeError(ctx, "InvalidStateError: MediaSource is not open");
    if (sb->updating)
        return JS_ThrowTypeError(ctx, "InvalidStateError: SourceBuffer is updating");
    const u8 *d = 0; u32 dl = 0;
    if (!blob_view_bytes(ctx, argv[0], &d, &dl))
        return JS_ThrowTypeError(ctx, "appendBuffer: data must be an ArrayBuffer or a typed array");
    if (dl > MSE_PEND_MAX)
        return JS_ThrowTypeError(ctx, "QuotaExceededError: append exceeds the pending-append cap");
    if (sb->quota_used + dl > MSE_QUOTA_BYTES)
        return JS_ThrowTypeError(ctx, "QuotaExceededError: SourceBuffer quota exceeded");
    u8 *copy = (u8 *)malloc(dl ? dl : 1);
    if (!copy) return JS_EXCEPTION;
    for (u32 k = 0; k < dl; k++) copy[k] = d[k];
    sb->pend = copy; sb->pend_len = dl;
    sb->updating = true;
    return JS_UNDEFINED;
}
static JSValue sb_abort(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    mse_sb_t *sb = mse_sb_this(this_val);
    if (!sb) return JS_ThrowTypeError(ctx, "abort is only available on a SourceBuffer");
    if (sb->pend) { free(sb->pend); sb->pend = 0; sb->pend_len = 0; }
    if (sb->init_buf) { free(sb->init_buf); sb->init_buf = 0; sb->init_len = 0; }
    sb->have_init = false; sb->base = 0;
    sb->n_ranges = 0;
    if (sb->updating) { sb->abort_pending = true; }  /* pump fires abort + updateend */
    return JS_UNDEFINED;
}
static JSValue sb_get_updating(JSContext *ctx, JSValueConst this_val) {
    mse_sb_t *sb = mse_sb_this(this_val);
    return JS_NewBool(ctx, sb ? sb->updating : 0);
}
static JSValue sb_get_buffered(JSContext *ctx, JSValueConst this_val) {
    mse_sb_t *sb = mse_sb_this(this_val);
    if (!sb) return mse_tr_new(ctx, 0, 0, 0);
    return mse_tr_new(ctx, sb->r_start, sb->r_end, sb->n_ranges);
}
static JSValue sb_get_ts_offset(JSContext *ctx, JSValueConst this_val) {
    mse_sb_t *sb = mse_sb_this(this_val);
    return JS_NewFloat64(ctx, sb ? sb->ts_offset : 0.0);
}
static JSValue sb_set_ts_offset(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    mse_sb_t *sb = mse_sb_this(this_val);
    if (!sb) return JS_ThrowTypeError(ctx, "timestampOffset is only available on a SourceBuffer");
    if (sb->updating)
        return JS_ThrowTypeError(ctx, "InvalidStateError: SourceBuffer is updating");
    double d;
    if (JS_ToFloat64(ctx, &d, v)) return JS_EXCEPTION;
    sb->ts_offset = d;
    return JS_UNDEFINED;
}
static JSValue sb_get_on(JSContext *ctx, JSValueConst this_val, int magic) {
    mse_sb_t *sb = mse_sb_this(this_val);
    if (!sb) return JS_UNDEFINED;
    return JS_DupValue(ctx, sb->ev.on[magic]);
}
static JSValue sb_set_on(JSContext *ctx, JSValueConst this_val, JSValueConst v, int magic) {
    mse_sb_t *sb = mse_sb_this(this_val);
    if (!sb) return JS_UNDEFINED;
    JS_FreeValue(ctx, sb->ev.on[magic]);
    sb->ev.on[magic] = JS_IsFunction(ctx, v) ? JS_DupValue(ctx, v) : JS_UNDEFINED;
    return JS_UNDEFINED;
}
static JSValue sb_add_event_listener(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    mse_sb_t *sb = mse_sb_this(this_val);
    if (!sb) return JS_ThrowTypeError(ctx, "addEventListener is only available on a SourceBuffer");
    return mse_ev_add(ctx, &sb->ev, mse_sb_ev_names, MSE_SB_NEV, this_val, argc, argv, false);
}
static JSValue sb_remove_event_listener(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    mse_sb_t *sb = mse_sb_this(this_val);
    if (!sb) return JS_ThrowTypeError(ctx, "removeEventListener is only available on a SourceBuffer");
    return mse_ev_add(ctx, &sb->ev, mse_sb_ev_names, MSE_SB_NEV, this_val, argc, argv, true);
}
static const JSCFunctionListEntry sb_proto_funcs[] = {
    JS_CFUNC_DEF("appendBuffer", 1, sb_append_buffer),
    JS_CFUNC_DEF("abort", 0, sb_abort),
    JS_CFUNC_DEF("addEventListener", 2, sb_add_event_listener),
    JS_CFUNC_DEF("removeEventListener", 2, sb_remove_event_listener),
    JS_CGETSET_DEF("updating", sb_get_updating, el_noop_set),
    JS_CGETSET_DEF("buffered", sb_get_buffered, el_noop_set),
    JS_CGETSET_DEF("timestampOffset", sb_get_ts_offset, sb_set_ts_offset),
    JS_CGETSET_MAGIC_DEF("onupdatestart", sb_get_on, sb_set_on, MSE_EV_SB_UPDATESTART),
    JS_CGETSET_MAGIC_DEF("onupdate", sb_get_on, sb_set_on, MSE_EV_SB_UPDATE),
    JS_CGETSET_MAGIC_DEF("onupdateend", sb_get_on, sb_set_on, MSE_EV_SB_UPDATEEND),
    JS_CGETSET_MAGIC_DEF("onerror", sb_get_on, sb_set_on, MSE_EV_SB_ERROR),
    JS_CGETSET_MAGIC_DEF("onabort", sb_get_on, sb_set_on, MSE_EV_SB_ABORT),
};

/* ---------------- blob: URL registry (URL.createObjectURL) -------- */
/* New API surface (no createObjectURL existed in the tree): the
   registry maps "blob:alex/<n>" to a Dup'd object. Media elements
   resolve MediaSource entries at src-assignment time (attach);
   Blob entries resolve to nothing loadable in this step and fall
   through to the normal (failing) load path. */
typedef struct { bool used; char url[96]; JSValue obj; bool is_ms; } mse_url_t;
static mse_url_t mse_urls[MSE_URL_MAX];
static u32 mse_url_seq;
static JSValue mse_url_create(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1) return JS_ThrowTypeError(ctx, "URL.createObjectURL: object required");
    bool is_ms = mse_ms_this(argv[0]) != 0;
    if (!is_ms && !blob_is_blob(argv[0]))
        return JS_ThrowTypeError(ctx, "URL.createObjectURL: not a Blob or MediaSource");
    int slot = -1;
    for (int i = 0; i < MSE_URL_MAX; i++) if (!mse_urls[i].used) { slot = i; break; }
    if (slot < 0) return JS_ThrowTypeError(ctx, "URL.createObjectURL: registry full");
    mse_url_seq++;
    char url[96];
    const char *pre = "blob:alex/";
    u32 o = 0;
    while (pre[o]) { url[o] = pre[o]; o++; }
    u32 v = mse_url_seq; char tmp[12]; int tn = 0;
    if (!v) tmp[tn++] = '0';
    while (v) { tmp[tn++] = (char)('0' + (v % 10)); v /= 10; }
    while (tn) url[o++] = tmp[--tn];
    url[o] = 0;
    mse_urls[slot].used = true;
    mse_urls[slot].is_ms = is_ms;
    ls_copy(mse_urls[slot].url, url, sizeof(mse_urls[slot].url));
    mse_urls[slot].obj = JS_DupValue(ctx, argv[0]);
    return JS_NewString(ctx, url);
}
static JSValue mse_url_revoke(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 1 || !JS_IsString(argv[0])) return JS_UNDEFINED;
    const char *s = JS_ToCString(ctx, argv[0]);
    if (!s) return JS_EXCEPTION;
    for (int i = 0; i < MSE_URL_MAX; i++)
        if (mse_urls[i].used && ls_streq(mse_urls[i].url, s)) {
            JS_FreeValue(ctx, mse_urls[i].obj);
            mse_urls[i].used = false;
        }
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}
static mse_url_t *mse_url_find(const char *url) {
    for (int i = 0; i < MSE_URL_MAX; i++)
        if (mse_urls[i].used && ls_streq(mse_urls[i].url, url)) return &mse_urls[i];
    return 0;
}

/* ---------------- attach / detach / pump ---------------- */
static void mse_detach_el(int elidx) {
    for (int i = 0; i < mse_live_n; i++) {
        mse_ms_t *m = mse_live[i];
        if (m->attached && m->elidx == elidx) {
            m->attached = false; m->elidx = -1; m->open_pending = false;
            if (m->state == MSE_MS_OPEN) m->state = MSE_MS_CLOSED;
            /* G5: park the presentation engine with the element */
            if (m->pres) {
                if (m->pres->a_dac_ok) {
                    audio_stream_stop();
                    m->pres->dac_end = 0;
                }
                m->pres->active = false;
            }
        }
    }
}
/* Called from el_med_set_src: if src is a registered blob: URL of a
   MediaSource, attach it to the element and return true (the caller
   then skips the network load). Any other src returns false; the
   caller detaches and loads normally. */
static bool mse_try_attach_src(JSContext *ctx, const char *src, int elidx, bool is_audio) {
    if (!src || src[0] != 'b' || src[1] != 'l' || src[2] != 'o' || src[3] != 'b' || src[4] != ':')
        return false;
    mse_url_t *u = mse_url_find(src);
    if (!u || !u->is_ms) return false;
    mse_ms_t *m = mse_ms_this(u->obj);
    if (!m) return false;
    mse_detach_el(elidx);
    if (m->attached && m->elidx >= 0) mse_detach_el(m->elidx);
    int rc = is_audio ? browser_aud_mse_attach(elidx, src) : browser_vid_mse_attach(elidx, src);
    if (rc != 0) return false;
    m->attached = true; m->elidx = elidx; m->el_is_audio = is_audio;
    m->open_pending = true;
    /* G5: engage the presentation engine for this element */
    {
        mse_pres_t *p = mse_pres_ensure(m);
        if (p) {
            p->active = true;
            p->last_tick = sched_ticks_count();
        }
    }
    serial_text("[MSE] attach el="); serial_hex32((u32)elidx); serial_text("\r\n");
    (void)ctx;
    return true;
}
/* Drain MSE work: sourceopen for freshly attached MediaSources, then
   one update cycle per SourceBuffer with pending input. Called from
   jsdom_pump (js_lock held), after vid_pump_settle. */
static void mse_pump_settle(void) {
    if (!js_ctx) return;
    /* Snapshot the live list: handlers run JS and may create or drop
       MediaSources (a finalizer swap-removes from mse_live). Each
       entry is re-checked for membership and held by a Dup while it
       is processed, so nothing is touched after free. */
    mse_ms_t *snap[MSE_LIVE_MAX];
    int n = mse_live_n;
    for (int i = 0; i < n; i++) snap[i] = mse_live[i];
    for (int i = 0; i < n; i++) {
        mse_ms_t *m = snap[i];
        bool alive = false;
        for (int j = 0; j < mse_live_n; j++) if (mse_live[j] == m) { alive = true; break; }
        if (!alive) continue;
        JSValue hold = JS_DupValue(js_ctx, m->self);
        if (m->open_pending && m->attached) {
            m->open_pending = false;
            m->state = MSE_MS_OPEN;   /* open before handlers run: addSourceBuffer is legal inside */
            mse_ev_fire(js_ctx, &m->ev, m->self, MSE_EV_MS_SOURCEOPEN, "sourceopen");
        }
        for (int s2 = 0; s2 < m->n_sbs; s2++) {
            mse_sb_t *sb = m->sbs[s2];
            if (sb->abort_pending) {
                sb->abort_pending = false;
                sb->updating = false;
                mse_ev_fire(js_ctx, &sb->ev, sb->self, MSE_EV_SB_ABORT, "abort");
                mse_ev_fire(js_ctx, &sb->ev, sb->self, MSE_EV_SB_UPDATEEND, "updateend");
            } else if (sb->pend) {
                mse_ev_fire(js_ctx, &sb->ev, sb->self, MSE_EV_SB_UPDATESTART, "updatestart");
                int rc = mse_sb_parse(sb);
                if (rc == 0) {
                    mse_ev_fire(js_ctx, &sb->ev, sb->self, MSE_EV_SB_UPDATE, "update");
                } else {
                    serial_text("[MSE] parse error rc="); serial_hex32((u32)rc); serial_text("\r\n");
                    mse_ev_fire(js_ctx, &sb->ev, sb->self, MSE_EV_SB_ERROR, "error");
                }
                free(sb->pend); sb->pend = 0; sb->pend_len = 0;
                sb->updating = false;
                mse_ev_fire(js_ctx, &sb->ev, sb->self, MSE_EV_SB_UPDATEEND, "updateend");
            }
        }
        mse_pres_settle(m);   /* G5: presentation engine beat */
        JS_FreeValue(js_ctx, hold);
    }
}
/* jsdom_reset hook (context still alive): drop registry references
   and the live list. Class opaques are freed by their finalizers
   when the context goes away; the live list must not keep stale
   pointers into the next page. */
static void mse_pre_reset(void) {
    for (int i = 0; i < MSE_URL_MAX; i++)
        if (mse_urls[i].used) {
            JS_FreeValue(js_ctx, mse_urls[i].obj);
            mse_urls[i].used = false;
        }
    mse_live_n = 0;
}

/* ---------------- XMLHttpRequest (o157) ---------------- */
/* Classic XHR: open/send/setRequestHeader + readyState/status/responseText/
   response + onreadystatechange. The transfer is synchronous (like fetch):
   send() fires readyState 1 (open) -> 2 (headers) -> 3 (loading) -> 4
   (done) in sequence, calling onreadystatechange at each step. Custom
   headers set via setRequestHeader are really sent (net_http_xhr_cb). */
#define MAXXHRHDR 512
#define XHR_CAP (512u * 1024u)
typedef struct {
    char method[16]; char url[2048]; bool async;
    int readyState; int status;
    char *resp; u32 resp_len;
    char resp_headers[1024];   /* o189: raw response header block */
    char headers[MAXXHRHDR];
    JSValue onreadystatechange; bool has_cb;
    int atag;   /* o182: async job table index, -1 when idle */
    /* o214 */
    int response_type;      /* 0 ""/text, 1 arraybuffer, 2 blob */
    u32 timeout_ms;         /* 0 = no timeout (async path only) */
    bool with_credentials;
    JSValue ontimeout; bool has_timeout_cb;
} xhr_t;
static JSClassID xhr_class_id;
static void xhr_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    xhr_t *x = (xhr_t *)JS_GetOpaque(val, xhr_class_id);
    if (x) {
        if (x->atag >= 0) net_async_abort_tag(x->atag);   /* o182: cannot normally happen (the job table holds a DupValue), defensive only */
        if (x->resp) free(x->resp);
        if (x->has_cb) JS_FreeValueRT(rt, x->onreadystatechange);
        if (x->has_timeout_cb) JS_FreeValueRT(rt, x->ontimeout);
        free(x);
    }
}
static xhr_t *xhr_this(JSValueConst this_val) { return (xhr_t *)JS_GetOpaque(this_val, xhr_class_id); }
static void xhr_fire(JSContext *ctx, xhr_t *x) {
    if (!x->has_cb) return;
    /* Dup before the call: the handler may set onreadystatechange to
       null/another function while it runs and xhr_set_cb frees the
       old value; the struct can hold the only reference to an inline
       handler (handler UAF hunt -- same fault rip as onclick). */
    JSValue cb = JS_DupValue(ctx, x->onreadystatechange);
    JSValue r = JS_Call(ctx, cb, JS_UNDEFINED, 0, 0);
    if (JS_IsException(r)) js_report_exception(ctx);
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, cb);
    pump_jobs();
}
static JSValue xhr_open(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    xhr_t *x = xhr_this(this_val);
    if (!x || argc < 2) return JS_UNDEFINED;
    const char *m = JS_ToCString(ctx, argv[0]);
    const char *u = JS_ToCString(ctx, argv[1]);
    if (m) { ls_copy(x->method, m, 16); JS_FreeCString(ctx, m); }
    if (u) { char abs_url[2048]; browser_resolve(u, abs_url, 2048); ls_copy(x->url, abs_url, 2048); JS_FreeCString(ctx, u); }
    x->async = true;
    if (argc >= 3 && JS_IsBool(argv[2])) x->async = JS_ToBool(ctx, argv[2]);
    x->readyState = 1;
    xhr_fire(ctx, x);
    return JS_UNDEFINED;
}
static JSValue xhr_set_header(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    xhr_t *x = xhr_this(this_val);
    if (!x || argc < 2) return JS_UNDEFINED;
    const char *n = JS_ToCString(ctx, argv[0]);
    const char *v = JS_ToCString(ctx, argv[1]);
    if (n && v) {
        u32 o = 0; while (x->headers[o]) o++;
        u32 i = 0;
        while (n[i] && o + 2 < MAXXHRHDR) x->headers[o++] = n[i++];
        if (o + 2 < MAXXHRHDR) { x->headers[o++] = ':'; x->headers[o++] = ' '; }
        i = 0;
        while (v[i] && o + 2 < MAXXHRHDR) x->headers[o++] = v[i++];
        if (o + 2 < MAXXHRHDR) { x->headers[o++] = '\r'; x->headers[o++] = '\n'; }
        x->headers[o] = 0;
    }
    if (n) JS_FreeCString(ctx, n);
    if (v) JS_FreeCString(ctx, v);
    return JS_UNDEFINED;
}
typedef struct { char *buf; u32 len; u32 cap; } xhr_body_t;
static bool xhr_sink(void *c, const u8 *data, u32 n) {
    xhr_body_t *f = (xhr_body_t *)c;
    if (f->len + n > f->cap && !body_grow(&f->buf, f->len, &f->cap, f->len + n)) return false;
    memcpy(f->buf + f->len, data, n);
    f->len += n;
    return true;
}
/* o186: copy headers, dropping any Content-Type line: the multipart
   engine emits its own Content-Type (boundary). Lines are
   "Name: value\r\n"; comparison is case-insensitive on the name. */
static void xhr_headers_no_ct(const char *src, char *dst, u32 cap) {
    dst[0] = 0;
    if (!src || !src[0]) return;
    u32 o = 0;
    const char *p = src;
    while (*p) {
        const char *e = p;
        while (*e && *e != '\n') e++;
        u32 ll = (u32)(e - p);
        bool is_ct = ll >= 13 &&
            (p[0] == 'C' || p[0] == 'c') && (p[1] == 'o' || p[1] == 'O') &&
            (p[2] == 'n' || p[2] == 'N') && (p[3] == 't' || p[3] == 'T') &&
            (p[4] == 'e' || p[4] == 'E') && (p[5] == 'n' || p[5] == 'N') &&
            (p[6] == 't' || p[6] == 'T') && p[7] == '-' &&
            (p[8] == 't' || p[8] == 'T') && (p[9] == 'y' || p[9] == 'Y') &&
            (p[10] == 'p' || p[10] == 'P') && (p[11] == 'e' || p[11] == 'E') && p[12] == ':';
        if (!is_ct && o + ll + 1 < cap) {
            memcpy(dst + o, p, ll); o += ll;
            if (*e == '\n') dst[o++] = '\n';
        }
        p = *e ? e + 1 : e;
    }
    dst[o] = 0;
}
static JSValue xhr_send(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    xhr_t *x = xhr_this(this_val);
    if (!x) return JS_UNDEFINED;
    char body_buf[2048]; body_buf[0] = 0; u32 body_len = 0;
    void *mp = 0;
    if (argc >= 1 && JS_IsString(argv[0])) {
        const char *bs = JS_ToCString(ctx, argv[0]);
        if (bs) { ls_copy(body_buf, bs, 2048); body_len = 0; while (body_buf[body_len]) body_len++; JS_FreeCString(ctx, bs); }
    } else if (argc >= 1 && fd_this(argv[0])) {
        mp = fd_to_mp(ctx, argv[0]);
        if (!mp) { x->status = 0; x->readyState = 4; xhr_fire(ctx, x); return JS_UNDEFINED; }
    } else if (argc >= 1 && blob_is_blob(argv[0])) {
        const u8 *bd = 0; u32 bl = 0;
        if (blob_data_of(argv[0], &bd, &bl, 0) && bl <= 2048) { memcpy(body_buf, bd, bl); body_len = bl; }
        else { x->status = 0; x->readyState = 4; xhr_fire(ctx, x); return JS_UNDEFINED; }
    }
    /* o182: async is the default (open's 3rd arg); the synchronous
       transfer below runs only when the page explicitly asked for it
       (async=false). The async path settles from jsdom_pump. */
    if (x->async) {
        /* o214: HSTS upgrade before submit (the sync path cannot do
           https, so the sync loop below deliberately skips this). */
        { char up[2048]; if (hsts_upgrade_url(x->url, up, sizeof(up))) ls_copy(x->url, up, 2048); }
        u8 cred_mode = x->with_credentials ? 2 : 1;
        int arc = mp ? ajob_submit_xhr_mp(ctx, this_val, mp, cred_mode, x->timeout_ms)
                     : ajob_submit_xhr(ctx, this_val, body_buf, body_len, cred_mode, x->timeout_ms);
        if (arc < 0) { x->status = 0; x->readyState = 4; xhr_fire(ctx, x); }
        return JS_UNDEFINED;
    }
    xhr_body_t fb; fb.buf = (char *)malloc(XHR_CAP + 1); fb.len = 0; fb.cap = XHR_CAP;
    if (!fb.buf) { x->status = 0; x->readyState = 4; xhr_fire(ctx, x); return JS_UNDEFINED; }
    char cur[2048]; ls_copy(cur, x->url, 2048);
    int status = 0; long got = -1;
    char hdrs_noc[MAXXHRHDR]; hdrs_noc[0] = 0;
    const char *hdrs = x->headers[0] ? x->headers : 0;
    if (mp && hdrs) { xhr_headers_no_ct(hdrs, hdrs_noc, MAXXHRHDR); hdrs = hdrs_noc; }
    for (int hop = 0; hop < 5; hop++) {
        fb.len = 0;
        if (mp) got = net_http_mp_cb(cur, x->method, mp, hdrs, xhr_sink, &fb);
        else got = net_http_xhr_cb(cur, x->method, body_buf, body_len, hdrs, xhr_sink, &fb);
        status = net_http_last_status();
        if ((got < 0 && status == 0) || !fetch_is_redirect(status)) break;
        if (!net_http_last_location()[0]) break;
        char nxt[512]; browser_resolve(net_http_last_location(), nxt, 512);
        ls_copy(cur, nxt, 2048);
        /* o214: 307/308 keep method + body; a multipart stream cannot
           be replayed (no rewind), so it fails honestly. */
        bool preserve = (status == 307 || status == 308);
        if (preserve && mp) { got = -1; status = 0; break; }
        if (!preserve) {
            body_len = 0;
            if (mp) { net_mp_free(mp); mp = 0; hdrs = x->headers[0] ? x->headers : 0; }
            ls_copy(x->method, "GET", 16);
        }
    }
    if (mp) net_mp_free(mp);
    { const char *h = net_http_last_headers(); ls_copy(x->resp_headers, h ? h : "", sizeof(x->resp_headers)); }
    x->status = (got < 0 || status == 0) ? 0 : status;
    x->readyState = 2; xhr_fire(ctx, x);
    x->readyState = 3; xhr_fire(ctx, x);
    if (x->resp) { free(x->resp); x->resp = 0; x->resp_len = 0; }
    if (got >= 0 && status != 0) {
        fb.buf[fb.len] = 0;
        x->resp = fb.buf; x->resp_len = fb.len;
    } else {
        free(fb.buf);
    }
    x->readyState = 4; xhr_fire(ctx, x);
    return JS_UNDEFINED;
}
static JSValue xhr_get_readyState(JSContext *ctx, JSValueConst this_val) {
    xhr_t *x = xhr_this(this_val);
    return JS_NewInt32(ctx, x ? x->readyState : 0);
}
static JSValue xhr_get_status(JSContext *ctx, JSValueConst this_val) {
    xhr_t *x = xhr_this(this_val);
    return JS_NewInt32(ctx, x ? x->status : 0);
}
static JSValue xhr_get_resptext(JSContext *ctx, JSValueConst this_val) {
    xhr_t *x = xhr_this(this_val);
    if (!x || !x->resp) return JS_NewString(ctx, "");
    /* o214: responseText is empty for non-text responseTypes. */
    if (x->response_type == 1 || x->response_type == 2) return JS_NewString(ctx, "");
    return JS_NewStringLen(ctx, x->resp, x->resp_len);
}
/* o214: response branches on responseType. */
static JSValue xhr_get_response(JSContext *ctx, JSValueConst this_val) {
    xhr_t *x = xhr_this(this_val);
    if (!x || !x->resp) {
        if (x && x->response_type == 1) return JS_NewArrayBufferCopy(ctx, (const u8 *)"", 0);
        if (x && x->response_type == 2) return blob_from_bytes(ctx, 0, 0, 0);
        return JS_NewString(ctx, "");
    }
    if (x->response_type == 1) return JS_NewArrayBufferCopy(ctx, (const u8 *)x->resp, x->resp_len);
    if (x->response_type == 2) return blob_from_bytes(ctx, (const u8 *)x->resp, x->resp_len, 0);
    return JS_NewStringLen(ctx, x->resp, x->resp_len);
}
static JSValue xhr_get_responsetype(JSContext *ctx, JSValueConst this_val) {
    xhr_t *x = xhr_this(this_val);
    if (!x) return JS_NewString(ctx, "");
    return JS_NewString(ctx, x->response_type == 1 ? "arraybuffer" : x->response_type == 2 ? "blob" : "");
}
static JSValue xhr_set_responsetype(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    xhr_t *x = xhr_this(this_val);
    if (!x || !JS_IsString(v)) return JS_UNDEFINED;
    const char *s = JS_ToCString(ctx, v);
    if (s) {
        if (streq_l(s, "arraybuffer")) x->response_type = 1;
        else if (streq_l(s, "blob")) x->response_type = 2;
        else if (streq_l(s, "") || streq_l(s, "text")) x->response_type = 0;
        /* any other value is ignored per spec */
        JS_FreeCString(ctx, s);
    }
    return JS_UNDEFINED;
}
static JSValue xhr_get_timeout(JSContext *ctx, JSValueConst this_val) {
    xhr_t *x = xhr_this(this_val);
    return JS_NewInt32(ctx, x ? (int)x->timeout_ms : 0);
}
static JSValue xhr_set_timeout(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    xhr_t *x = xhr_this(this_val);
    if (!x || !JS_IsNumber(v)) return JS_UNDEFINED;
    int32_t ms = 0;
    if (JS_ToInt32(ctx, &ms, v) == 0 && ms > 0) x->timeout_ms = (u32)ms;
    else x->timeout_ms = 0;
    return JS_UNDEFINED;
}
static JSValue xhr_get_withcred(JSContext *ctx, JSValueConst this_val) {
    xhr_t *x = xhr_this(this_val);
    return JS_NewBool(ctx, x ? x->with_credentials : false);
}
static JSValue xhr_set_withcred(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    xhr_t *x = xhr_this(this_val);
    if (!x || !JS_IsBool(v)) return JS_UNDEFINED;
    x->with_credentials = JS_ToBool(ctx, v);
    return JS_UNDEFINED;
}
static JSValue xhr_get_timeout_cb(JSContext *ctx, JSValueConst this_val) {
    xhr_t *x = xhr_this(this_val);
    if (!x || !x->has_timeout_cb) return JS_UNDEFINED;
    return JS_DupValue(ctx, x->ontimeout);
}
static JSValue xhr_set_timeout_cb(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    xhr_t *x = xhr_this(this_val);
    if (!x) return JS_UNDEFINED;
    if (x->has_timeout_cb) { JS_FreeValue(ctx, x->ontimeout); x->has_timeout_cb = false; }
    if (JS_IsFunction(ctx, v)) { x->ontimeout = JS_DupValue(ctx, v); x->has_timeout_cb = true; }
    return JS_UNDEFINED;
}
static JSValue xhr_get_cb(JSContext *ctx, JSValueConst this_val) {
    xhr_t *x = xhr_this(this_val);
    if (!x || !x->has_cb) return JS_UNDEFINED;
    return JS_DupValue(ctx, x->onreadystatechange);
}
/* o189: getResponseHeader / getAllResponseHeaders over the raw header
   block captured by the net layer (status line first, then
   "Name: value" lines). Lookup is case-insensitive per RFC 9110;
   absent header returns null. */
static const char *xhr_find_header(const char *hdrs, const char *name) {
    if (!hdrs || !name || !*name) return 0;
    u32 nl = 0; while (name[nl]) nl++;
    const char *p = hdrs;
    for (;;) {
        const char *eol = p;
        while (*eol && *eol != '\r' && *eol != '\n') eol++;
        const char *colon = p;
        while (colon < eol && *colon != ':') colon++;
        if (colon < eol) {
            u32 hl = (u32)(colon - p);
            if (hl == nl) {
                u32 k = 0; bool same = true;
                while (k < nl) { char a = p[k], b = name[k]; if (a >= 'A' && a <= 'Z') a += 32; if (b >= 'A' && b <= 'Z') b += 32; if (a != b) { same = false; break; } k++; }
                if (same) { const char *v = colon + 1; while (*v == ' ' || *v == '\t') v++; return v; }
            }
        }
        if (!*eol) return 0;
        p = eol; while (*p == '\r' || *p == '\n') p++;
        if (!*p) return 0;
    }
}
/* ---------------- o214: Headers ---------------- */
/* Minimal read-only view over a raw response header block (status
   line first). Only get()/has() — the fetch surface needs nothing
   else in this step. */
typedef struct { char raw[1024]; } headers_t;
static JSClassID headers_class_id;
static headers_t *headers_this(JSValueConst v) { return (headers_t *)JS_GetOpaque(v, headers_class_id); }
static void headers_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    headers_t *h = (headers_t *)JS_GetOpaque(val, headers_class_id);
    if (h) free(h);
}
static JSValue headers_get(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    headers_t *h = headers_this(this_val);
    if (!h || argc < 1 || !JS_IsString(argv[0])) return JS_NULL;
    const char *n = JS_ToCString(ctx, argv[0]);
    if (!n) return JS_EXCEPTION;
    const char *v = xhr_find_header(h->raw, n);
    JSValue ret;
    if (!v) ret = JS_NULL;
    else {
        u32 vl = 0; while (v[vl] && v[vl] != '\r' && v[vl] != '\n') vl++;
        while (vl && (v[vl - 1] == ' ' || v[vl - 1] == '\t')) vl--;
        ret = JS_NewStringLen(ctx, v, vl);
    }
    JS_FreeCString(ctx, n);
    return ret;
}
static JSValue headers_has(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    headers_t *h = headers_this(this_val);
    if (!h || argc < 1 || !JS_IsString(argv[0])) return JS_NewBool(ctx, false);
    const char *n = JS_ToCString(ctx, argv[0]);
    if (!n) return JS_EXCEPTION;
    bool has = xhr_find_header(h->raw, n) != 0;
    JS_FreeCString(ctx, n);
    return JS_NewBool(ctx, has);
}
static const JSCFunctionListEntry headers_proto_funcs[] = {
    JS_CFUNC_DEF("get", 1, headers_get),
    JS_CFUNC_DEF("has", 1, headers_has),
};
static JSValue headers_new(JSContext *ctx, const char *raw) {
    headers_t *h = (headers_t *)malloc(sizeof(headers_t));
    if (!h) return JS_EXCEPTION;
    memset(h, 0, sizeof(*h));
    if (raw) ls_copy(h->raw, raw, sizeof(h->raw));
    JSValue o = JS_NewObjectClass(ctx, headers_class_id);
    if (JS_IsException(o)) { free(h); return o; }
    JS_SetOpaque(o, h);
    return o;
}
static JSValue xhr_getResponseHeader(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    xhr_t *x = xhr_this(this_val);
    if (!x || argc < 1 || !JS_IsString(argv[0])) return JS_NULL;
    const char *n = JS_ToCString(ctx, argv[0]);
    if (!n) return JS_EXCEPTION;
    const char *v = xhr_find_header(x->resp_headers, n);
    JSValue ret;
    if (!v) ret = JS_NULL;
    else {
        u32 vl = 0; while (v[vl] && v[vl] != '\r' && v[vl] != '\n') vl++;
        while (vl && (v[vl - 1] == ' ' || v[vl - 1] == '\t')) vl--;
        ret = JS_NewStringLen(ctx, v, vl);
    }
    JS_FreeCString(ctx, n);
    return ret;
}
static JSValue xhr_getAllResponseHeaders(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    xhr_t *x = xhr_this(this_val);
    if (!x || !x->resp_headers[0]) return JS_NewString(ctx, "");
    /* skip the status line; return "Name: value\r\n" lines only */
    const char *p = x->resp_headers;
    while (*p && *p != '\r' && *p != '\n') p++;
    while (*p == '\r' || *p == '\n') p++;
    return JS_NewString(ctx, p);
}
static JSValue xhr_set_cb(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    xhr_t *x = xhr_this(this_val);
    if (!x) return JS_UNDEFINED;
    if (x->has_cb) { JS_FreeValue(ctx, x->onreadystatechange); x->has_cb = false; }
    if (JS_IsFunction(ctx, v)) { x->onreadystatechange = JS_DupValue(ctx, v); x->has_cb = true; }
    return JS_UNDEFINED;
}
/* o182: abort() marks the async transfer aborted; the pump tears it
   down and the settle path fires readyState 4 with status 0. The tag
   is cleared here so a later send() on the same object cannot have
   its events clobbered by the aborted transfer's settle. */
static JSValue xhr_abort(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)ctx; (void)argc; (void)argv;
    xhr_t *x = xhr_this(this_val);
    if (!x) return JS_UNDEFINED;
    if (x->atag >= 0) net_async_abort_tag(x->atag);   /* settle clears atag */
    return JS_UNDEFINED;
}
static const JSCFunctionListEntry xhr_proto_funcs[] = {
    JS_CFUNC_DEF("open", 3, xhr_open),
    JS_CFUNC_DEF("send", 1, xhr_send),
    JS_CFUNC_DEF("abort", 0, xhr_abort),
    JS_CFUNC_DEF("setRequestHeader", 2, xhr_set_header),
    JS_CFUNC_DEF("getResponseHeader", 1, xhr_getResponseHeader),
    JS_CFUNC_DEF("getAllResponseHeaders", 0, xhr_getAllResponseHeaders),
    JS_CGETSET_DEF("readyState", xhr_get_readyState, el_noop_set),
    JS_CGETSET_DEF("status", xhr_get_status, el_noop_set),
    JS_CGETSET_DEF("responseText", xhr_get_resptext, el_noop_set),
    JS_CGETSET_DEF("response", xhr_get_response, el_noop_set),
    JS_CGETSET_DEF("responseType", xhr_get_responsetype, xhr_set_responsetype),
    JS_CGETSET_DEF("timeout", xhr_get_timeout, xhr_set_timeout),
    JS_CGETSET_DEF("withCredentials", xhr_get_withcred, xhr_set_withcred),
    JS_CGETSET_DEF("ontimeout", xhr_get_timeout_cb, xhr_set_timeout_cb),
    JS_CGETSET_DEF("onreadystatechange", xhr_get_cb, xhr_set_cb),
};
static JSValue js_xhr_ctor(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst *argv) {
    (void)new_target; (void)argc; (void)argv;
    xhr_t *x = (xhr_t *)malloc(sizeof(xhr_t));
    if (!x) return JS_EXCEPTION;
    memset(x, 0, sizeof(*x));
    ls_copy(x->method, "GET", 16);
    x->atag = -1;
    x->onreadystatechange = JS_UNDEFINED;
    x->ontimeout = JS_UNDEFINED;
    JSValue o = JS_NewObjectClass(ctx, xhr_class_id);
    if (JS_IsException(o)) { free(x); return o; }
    JS_SetOpaque(o, x);
    return o;
}

/* ------------------------------------------------------------------ */
/* o189: URL / URLSearchParams (WHATWG-ish subset).                     */
/* URL holds the parsed components; searchParams is a live view:      */
/* mutating it rebuilds the URL's search + href. The params object    */
/* keeps a DupValue of its URL (and the URL keeps a DupValue of its   */
/* params), so the pair is a JS-level cycle freed with the page       */
/* runtime (jsdom_reset calls JS_FreeRuntime); href is read-only in   */
/* this build. Percent-encoding: unreserved passthrough, space as    */
/* '+', everything else %XX.                                          */
typedef struct {
    char href[2048];
    char protocol[16];
    char host[128];
    char hostname[128];
    char port[8];
    char pathname[2048];
    char search[1024];
    char hash[256];
    JSValue params;
} url_t;
typedef struct {
    char query[1024];
    JSValue url_obj;
} usp_t;
static JSClassID url_class_id;
static JSClassID usp_class_id;
static url_t *url_this(JSValueConst this_val) { return (url_t *)JS_GetOpaque(this_val, url_class_id); }
static usp_t *usp_this(JSValueConst this_val) { return (usp_t *)JS_GetOpaque(this_val, usp_class_id); }
static void url_copy_n(char *dst, const char *src, int n, int cap) {
    int k = 0;
    while (k < n && k + 1 < cap) { dst[k] = src[k]; k++; }
    dst[k] = 0;
}
static void url_rebuild_href(url_t *u) {
    char *d = u->href; int o = 0; int cap = (int)sizeof(u->href);
    const char *parts[6];
    parts[0] = u->protocol; parts[1] = "//"; parts[2] = u->host;
    parts[3] = u->pathname; parts[4] = u->search; parts[5] = u->hash;
    for (int p = 0; p < 6; p++) { const char *s = parts[p]; while (*s && o + 1 < cap) d[o++] = *s++; }
    d[o] = 0;
}
static bool jsurl_parse(const char *abs, url_t *u) {
    int i = 0;
    if (!((abs[0] >= 'A' && abs[0] <= 'Z') || (abs[0] >= 'a' && abs[0] <= 'z'))) return false;
    while (abs[i] && abs[i] != ':' && abs[i] != '/' && abs[i] != '?' && abs[i] != '#') i++;
    if (abs[i] != ':' || abs[i + 1] != '/' || abs[i + 2] != '/') return false;
    url_copy_n(u->protocol, abs, i + 1, (int)sizeof(u->protocol));
    int h = i + 3;
    int he = h;
    while (abs[he] && abs[he] != '/' && abs[he] != '?' && abs[he] != '#') he++;
    if (he == h) return false;
    url_copy_n(u->host, abs + h, he - h, (int)sizeof(u->host));
    int c = he - 1;
    while (c > h && abs[c] != ':') c--;
    if (abs[c] == ':') {
        bool digits = true; int d = c + 1;
        while (d < he) { if (abs[d] < '0' || abs[d] > '9') digits = false; d++; }
        if (digits && c + 1 < he) {
            url_copy_n(u->port, abs + c + 1, he - c - 1, (int)sizeof(u->port));
            url_copy_n(u->hostname, abs + h, c - h, (int)sizeof(u->hostname));
        } else url_copy_n(u->hostname, abs + h, he - h, (int)sizeof(u->hostname));
    } else url_copy_n(u->hostname, abs + h, he - h, (int)sizeof(u->hostname));
    int pe = he;
    while (abs[pe] && abs[pe] != '?' && abs[pe] != '#') pe++;
    if (pe == he) ls_copy(u->pathname, "/", sizeof(u->pathname));
    else url_copy_n(u->pathname, abs + he, pe - he, (int)sizeof(u->pathname));
    int qe = pe;
    if (abs[pe] == '?') {
        qe = pe + 1;
        while (abs[qe] && abs[qe] != '#') qe++;
        u->search[0] = '?'; url_copy_n(u->search + 1, abs + pe + 1, qe - pe - 1, (int)sizeof(u->search) - 1);
    } else u->search[0] = 0;
    if (abs[qe] == '#') { u->hash[0] = '#'; url_copy_n(u->hash + 1, abs + qe + 1, 255, (int)sizeof(u->hash) - 1); }
    else u->hash[0] = 0;
    url_rebuild_href(u);
    return true;
}
static int usp_hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static void usp_dec_n(char *dst, int cap, const char *src, int n) {
    int o = 0;
    for (int i = 0; i < n && o + 1 < cap; i++) {
        if (src[i] == '%' && i + 2 < n && usp_hexv(src[i + 1]) >= 0 && usp_hexv(src[i + 2]) >= 0) {
            dst[o++] = (char)(usp_hexv(src[i + 1]) * 16 + usp_hexv(src[i + 2]));
            i += 2;
        } else if (src[i] == '+') dst[o++] = ' ';
        else dst[o++] = src[i];
    }
    dst[o] = 0;
}
static void usp_enc(char *dst, int cap, const char *src) {
    static const char *hex = "0123456789ABCDEF";
    int o = 0;
    for (int i = 0; src[i] && o + 1 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        bool unres = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                     (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~';
        if (unres) dst[o++] = (char)c;
        else if (c == ' ') dst[o++] = '+';
        else if (o + 3 < cap) { dst[o++] = '%'; dst[o++] = hex[c >> 4]; dst[o++] = hex[c & 15]; }
    }
    dst[o] = 0;
}
static void usp_sync_url(usp_t *p) {
    if (!p || JS_IsUndefined(p->url_obj)) return;
    url_t *u = url_this(p->url_obj);
    if (!u) return;
    if (p->query[0]) { u->search[0] = '?'; ls_copy(u->search + 1, p->query, sizeof(u->search) - 1); }
    else u->search[0] = 0;
    url_rebuild_href(u);
}
static void usp_append_pair(usp_t *p, const char *key, const char *val) {
    char ek[256], ev[1024];
    usp_enc(ek, sizeof(ek), key);
    usp_enc(ev, sizeof(ev), val ? val : "");
    int o = 0; while (p->query[o]) o++;
    if (o) { if (o + 1 < (int)sizeof(p->query)) p->query[o++] = '&'; }
    for (int i = 0; ek[i] && o + 1 < (int)sizeof(p->query); i++) p->query[o++] = ek[i];
    if (o + 1 < (int)sizeof(p->query)) p->query[o++] = '=';
    for (int i = 0; ev[i] && o + 1 < (int)sizeof(p->query); i++) p->query[o++] = ev[i];
    p->query[o] = 0;
    usp_sync_url(p);
}
static void usp_rebuild(usp_t *p, const char *key, const char *val, bool drop_only) {
    char out[1024]; int o = 0;
    const char *q = p->query;
    while (*q) {
        const char *amp = q; while (*amp && *amp != '&') amp++;
        const char *eq = q; while (eq < amp && *eq != '=') eq++;
        char dk[128]; usp_dec_n(dk, sizeof(dk), q, (int)(eq - q));
        if (!ls_streq(dk, key)) {
            if (o) { if (o + 1 < (int)sizeof(out)) out[o++] = '&'; }
            int span = (int)(amp - q);
            for (int i = 0; i < span && o + 1 < (int)sizeof(out); i++) out[o++] = q[i];
        }
        if (!*amp) break;
        q = amp + 1;
    }
    out[o] = 0;
    ls_copy(p->query, out, sizeof(p->query));
    if (!drop_only) usp_append_pair(p, key, val);
    else usp_sync_url(p);
}
static JSValue usp_get(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    usp_t *p = usp_this(this_val);
    if (!p || argc < 1 || !JS_IsString(argv[0])) return JS_NULL;
    const char *k = JS_ToCString(ctx, argv[0]);
    if (!k) return JS_EXCEPTION;
    const char *q = p->query;
    JSValue ret = JS_NULL;
    while (*q) {
        const char *amp = q; while (*amp && *amp != '&') amp++;
        const char *eq = q; while (eq < amp && *eq != '=') eq++;
        char dk[128]; usp_dec_n(dk, sizeof(dk), q, (int)(eq - q));
        if (ls_streq(dk, k)) {
            const char *vs = (eq < amp) ? eq + 1 : eq;
            char dv[1024]; usp_dec_n(dv, sizeof(dv), vs, (int)(amp - vs));
            ret = JS_NewString(ctx, dv);
            break;
        }
        if (!*amp) break;
        q = amp + 1;
    }
    JS_FreeCString(ctx, k);
    return ret;
}
static JSValue usp_has(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    usp_t *p = usp_this(this_val);
    if (!p || argc < 1 || !JS_IsString(argv[0])) return JS_NewBool(ctx, false);
    const char *k = JS_ToCString(ctx, argv[0]);
    if (!k) return JS_EXCEPTION;
    const char *q = p->query;
    bool found = false;
    while (*q) {
        const char *amp = q; while (*amp && *amp != '&') amp++;
        const char *eq = q; while (eq < amp && *eq != '=') eq++;
        char dk[128]; usp_dec_n(dk, sizeof(dk), q, (int)(eq - q));
        if (ls_streq(dk, k)) { found = true; break; }
        if (!*amp) break;
        q = amp + 1;
    }
    JS_FreeCString(ctx, k);
    return JS_NewBool(ctx, found);
}
static JSValue usp_set(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    usp_t *p = usp_this(this_val);
    if (!p || argc < 2 || !JS_IsString(argv[0]) || !JS_IsString(argv[1])) return JS_UNDEFINED;
    const char *k = JS_ToCString(ctx, argv[0]);
    const char *v = JS_ToCString(ctx, argv[1]);
    if (!k || !v) { if (k) JS_FreeCString(ctx, k); if (v) JS_FreeCString(ctx, v); return JS_EXCEPTION; }
    usp_rebuild(p, k, v, false);
    JS_FreeCString(ctx, k);
    JS_FreeCString(ctx, v);
    return JS_UNDEFINED;
}
static JSValue usp_append(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    usp_t *p = usp_this(this_val);
    if (!p || argc < 2 || !JS_IsString(argv[0]) || !JS_IsString(argv[1])) return JS_UNDEFINED;
    const char *k = JS_ToCString(ctx, argv[0]);
    const char *v = JS_ToCString(ctx, argv[1]);
    if (!k || !v) { if (k) JS_FreeCString(ctx, k); if (v) JS_FreeCString(ctx, v); return JS_EXCEPTION; }
    usp_append_pair(p, k, v);
    JS_FreeCString(ctx, k);
    JS_FreeCString(ctx, v);
    return JS_UNDEFINED;
}
static JSValue usp_delete(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    usp_t *p = usp_this(this_val);
    if (!p || argc < 1 || !JS_IsString(argv[0])) return JS_UNDEFINED;
    const char *k = JS_ToCString(ctx, argv[0]);
    if (!k) return JS_EXCEPTION;
    usp_rebuild(p, k, 0, true);
    JS_FreeCString(ctx, k);
    return JS_UNDEFINED;
}
static JSValue usp_toString(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    usp_t *p = usp_this(this_val);
    if (!p) return JS_NewString(ctx, "");
    return JS_NewString(ctx, p->query);
}
static JSValue js_usp_ctor(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst *argv) {
    (void)new_target;
    usp_t *p = (usp_t *)malloc(sizeof(usp_t));
    if (!p) return JS_EXCEPTION;
    memset(p, 0, sizeof(*p));
    p->url_obj = JS_UNDEFINED;
    if (argc >= 1 && JS_IsString(argv[0])) {
        const char *s = JS_ToCString(ctx, argv[0]);
        if (!s) { free(p); return JS_EXCEPTION; }
        const char *q = (*s == '?') ? s + 1 : s;
        ls_copy(p->query, q, sizeof(p->query));
        JS_FreeCString(ctx, s);
    }
    JSValue o = JS_NewObjectClass(ctx, usp_class_id);
    if (JS_IsException(o)) { free(p); return o; }
    JS_SetOpaque(o, p);
    return o;
}
static void usp_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    usp_t *p = (usp_t *)JS_GetOpaque(val, usp_class_id);
    if (p) {
        if (!JS_IsUndefined(p->url_obj)) JS_FreeValueRT(rt, p->url_obj);
        free(p);
    }
}
static const JSCFunctionListEntry usp_proto_funcs[] = {
    JS_CFUNC_DEF("get", 1, usp_get),
    JS_CFUNC_DEF("set", 2, usp_set),
    JS_CFUNC_DEF("append", 2, usp_append),
    JS_CFUNC_DEF("delete", 1, usp_delete),
    JS_CFUNC_DEF("has", 1, usp_has),
    JS_CFUNC_DEF("toString", 0, usp_toString),
};
static JSValue url_get_href(JSContext *ctx, JSValueConst this_val) {
    url_t *u = url_this(this_val);
    return u ? JS_NewString(ctx, u->href) : JS_UNDEFINED;
}
static JSValue url_get_protocol(JSContext *ctx, JSValueConst this_val) {
    url_t *u = url_this(this_val);
    return u ? JS_NewString(ctx, u->protocol) : JS_UNDEFINED;
}
static JSValue url_get_host(JSContext *ctx, JSValueConst this_val) {
    url_t *u = url_this(this_val);
    return u ? JS_NewString(ctx, u->host) : JS_UNDEFINED;
}
static JSValue url_get_hostname(JSContext *ctx, JSValueConst this_val) {
    url_t *u = url_this(this_val);
    return u ? JS_NewString(ctx, u->hostname) : JS_UNDEFINED;
}
static JSValue url_get_port(JSContext *ctx, JSValueConst this_val) {
    url_t *u = url_this(this_val);
    return u ? JS_NewString(ctx, u->port) : JS_UNDEFINED;
}
static JSValue url_get_pathname(JSContext *ctx, JSValueConst this_val) {
    url_t *u = url_this(this_val);
    return u ? JS_NewString(ctx, u->pathname) : JS_UNDEFINED;
}
static JSValue url_get_search(JSContext *ctx, JSValueConst this_val) {
    url_t *u = url_this(this_val);
    return u ? JS_NewString(ctx, u->search) : JS_UNDEFINED;
}
static JSValue url_get_hash(JSContext *ctx, JSValueConst this_val) {
    url_t *u = url_this(this_val);
    return u ? JS_NewString(ctx, u->hash) : JS_UNDEFINED;
}
static JSValue url_get_origin(JSContext *ctx, JSValueConst this_val) {
    url_t *u = url_this(this_val);
    if (!u) return JS_UNDEFINED;
    if (!ls_streq(u->protocol, "http:") && !ls_streq(u->protocol, "https:") &&
        !ls_streq(u->protocol, "ws:") && !ls_streq(u->protocol, "wss:"))
        return JS_NewString(ctx, "null");
    char ob[256]; ob[0] = 0;
    ls_copy(ob, u->protocol, sizeof(ob));
    int o = 0; while (ob[o]) o++;
    if (o + 2 < (int)sizeof(ob)) { ob[o++] = '/'; ob[o++] = '/'; ob[o] = 0; }
    ls_copy(ob + o, u->host, sizeof(ob) - (u32)o);
    return JS_NewString(ctx, ob);
}
static JSValue url_get_params(JSContext *ctx, JSValueConst this_val) {
    url_t *u = url_this(this_val);
    if (!u) return JS_UNDEFINED;
    if (!JS_IsUndefined(u->params)) return JS_DupValue(ctx, u->params);
    usp_t *p = (usp_t *)malloc(sizeof(usp_t));
    if (!p) return JS_EXCEPTION;
    memset(p, 0, sizeof(*p));
    const char *q = u->search[0] == '?' ? u->search + 1 : u->search;
    ls_copy(p->query, q, sizeof(p->query));
    p->url_obj = JS_DupValue(ctx, this_val);
    JSValue o = JS_NewObjectClass(ctx, usp_class_id);
    if (JS_IsException(o)) { JS_FreeValue(ctx, p->url_obj); free(p); return o; }
    JS_SetOpaque(o, p);
    u->params = JS_DupValue(ctx, o);
    return o;
}
static JSValue url_toString(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    return url_get_href(ctx, this_val);
}
/* o189-fix: re-attach the input's #fragment after browser_resolve, which
   drops fragments (right for navigation, wrong for new URL()). */
static void url_restore_fragment(const char *input, char *abs, int cap) {
    const char *h = 0;
    for (const char *p = input; *p; p++) if (*p == '#') { h = p; break; }
    if (!h) return;
    for (const char *p = abs; *p; p++) if (*p == '#') return;
    int al = s_len(abs), fl = s_len(h);
    if (al + fl + 1 <= cap) memcpy(abs + al, h, (u64)fl + 1);
}

static JSValue js_url_ctor(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst *argv) {
    (void)new_target;
    if (argc < 1 || !JS_IsString(argv[0])) return JS_ThrowTypeError(ctx, "URL: url required");
    const char *u = JS_ToCString(ctx, argv[0]);
    if (!u) return JS_EXCEPTION;
    char abs[2048];
    if (argc >= 2 && JS_IsString(argv[1])) {
        const char *b = JS_ToCString(ctx, argv[1]);
        if (!b) { JS_FreeCString(ctx, u); return JS_EXCEPTION; }
        browser_resolve_base(b, u, abs, sizeof(abs));
        JS_FreeCString(ctx, b);
    } else {
        browser_resolve(u, abs, sizeof(abs));
    }
    /* o189-fix: keep the input fragment for new URL() (u1). */
    url_restore_fragment(u, abs, sizeof(abs));
    JS_FreeCString(ctx, u);
    url_t *t = (url_t *)malloc(sizeof(url_t));
    if (!t) return JS_EXCEPTION;
    memset(t, 0, sizeof(*t));
    if (!jsurl_parse(abs, t)) { free(t); return JS_ThrowTypeError(ctx, "URL: invalid URL"); }
    t->params = JS_UNDEFINED;
    JSValue o = JS_NewObjectClass(ctx, url_class_id);
    if (JS_IsException(o)) { free(t); return o; }
    JS_SetOpaque(o, t);
    return o;
}
static void url_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    url_t *u = (url_t *)JS_GetOpaque(val, url_class_id);
    if (u) {
        if (!JS_IsUndefined(u->params)) JS_FreeValueRT(rt, u->params);
        free(u);
    }
}
static const JSCFunctionListEntry url_proto_funcs[] = {
    JS_CFUNC_DEF("toString", 0, url_toString),
    JS_CGETSET_DEF("href", url_get_href, el_noop_set),
    JS_CGETSET_DEF("protocol", url_get_protocol, el_noop_set),
    JS_CGETSET_DEF("host", url_get_host, el_noop_set),
    JS_CGETSET_DEF("hostname", url_get_hostname, el_noop_set),
    JS_CGETSET_DEF("port", url_get_port, el_noop_set),
    JS_CGETSET_DEF("pathname", url_get_pathname, el_noop_set),
    JS_CGETSET_DEF("search", url_get_search, el_noop_set),
    JS_CGETSET_DEF("hash", url_get_hash, el_noop_set),
    JS_CGETSET_DEF("origin", url_get_origin, el_noop_set),
    JS_CGETSET_DEF("searchParams", url_get_params, el_noop_set),
};

/* ------------------------------------------------------------------ */
/* o184: WebSocket (ws://).                                            */
/* The engine (net.c) owns the TCP slot and the frame stream; this
   side owns the JS object, its handlers, and the settle path.
   Events are queued by the engine and drained here from jsdom_pump
   (under js_lock, after ajob_pump_settle, before the final
   pump_jobs). o217: binary messages are delivered per binaryType --
   ArrayBuffer (JS_NewArrayBufferCopy) or Blob (blob_from_bytes) -- so
   payload bytes above 0x7F survive intact; text frames still arrive
   as JS strings. wss:// is o188's range.
   HEAP RULE: message payloads handed over by net_ws_take_event were
   kmalloc'd in net.c -- free them with kfree, NEVER with free()
   (the malloc shim expects its own 16-byte header and would read
   garbage + kfree the wrong address).                           */
/* ------------------------------------------------------------------ */
#define WS_L_OPEN 0
#define WS_L_MSG 1
#define WS_L_ERR 2
#define WS_L_CLOSE 3
typedef struct {
    int tag;            /* engine table index, -1 when detached */
    int readyState;     /* 0 CONNECTING, 1 OPEN, 2 CLOSING, 3 CLOSED */
    char url[512];
    int binary_type;    /* o217: 0 = Blob (default), 1 = ArrayBuffer */
    char protocol[64];  /* o217: server-selected subprotocol ("" = none) */
    JSValue onopen, onmessage, onerror, onclose;
    struct { int type; u32 serial; JSValue fn; } listeners[8];
} ws_t;
static JSValue ws_obj_tab[WS_MAX];
static u32 ws_gen;      /* bumped by ws_close_all; settle breaks if it moves */
static u32 ws_serial_ctr;  /* listener registration serials (dispatch snapshots) */
static u32 ws_js_magic;
#define WS_JS_MAGIC 0x57314F34u  /* "W1O4" */
static JSClassID ws_class_id;

/* .bss is not guaranteed zeroed on this boot chain: the table must
   be explicitly initialized before any JS_IsUndefined read. */
static void ws_js_ensure(void) {
    if (ws_js_magic == WS_JS_MAGIC) return;
    for (int i = 0; i < WS_MAX; i++) ws_obj_tab[i] = JS_UNDEFINED;
    ws_gen = 0;
    ws_serial_ctr = 0;
    ws_js_magic = WS_JS_MAGIC;
}

static ws_t *ws_this(JSValueConst this_val) { return (ws_t *)JS_GetOpaque(this_val, ws_class_id); }

static void ws_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    ws_t *w = (ws_t *)JS_GetOpaque(val, ws_class_id);
    if (w) {
        if (w->tag >= 0) net_ws_abort_tag(w->tag);
        JS_FreeValueRT(rt, w->onopen); JS_FreeValueRT(rt, w->onmessage);
        JS_FreeValueRT(rt, w->onerror); JS_FreeValueRT(rt, w->onclose);
        for (int i = 0; i < 8; i++) JS_FreeValueRT(rt, w->listeners[i].fn);
        free(w);
    }
}

/* o217: RFC 6455 token check (no CTLs, no separators). */
static bool ws_proto_token_ok(const char *s, char *out, u32 cap) {
    u32 n = 0;
    while (s[n]) {
        unsigned char c = (unsigned char)s[n];
        if (c <= 0x20 || c >= 0x7F) return false;
        if (c == '(' || c == ')' || c == '<' || c == '>' || c == '@' ||
            c == ',' || c == ';' || c == ':' || c == '\\' || c == '"' ||
            c == '/' || c == '[' || c == ']' || c == '?' || c == '=' ||
            c == '{' || c == '}') return false;
        n++;
    }
    if (n == 0 || n >= cap) return false;
    for (u32 i = 0; i < n; i++) out[i] = s[i];
    out[n] = 0;
    return true;
}

/* o217: parse the protocols argument (string | string[]) into a
   comma-joined offer string. Empty/undefined/null = no offer.
   Duplicates, non-strings and bad tokens are rejected. */
static bool ws_parse_protocols(JSContext *ctx, JSValueConst v, char *out, u32 cap) {
    out[0] = 0;
    if (JS_IsUndefined(v) || JS_IsNull(v)) return true;
    char toks[8][64]; int nt = 0;
    if (JS_IsString(v)) {
        const char *s = JS_ToCString(ctx, v);
        if (!s) return false;
        bool ok = ws_proto_token_ok(s, toks[0], 64);
        JS_FreeCString(ctx, s);
        if (!ok) return false;
        nt = 1;
    } else if (JS_IsArray(ctx, v)) {
        JSValue lv = JS_GetPropertyStr(ctx, v, "length");
        int32_t n = 0;
        if (JS_IsNumber(lv)) JS_ToInt32(ctx, &n, lv);
        JS_FreeValue(ctx, lv);
        if (n < 0 || n > 8) return false;
        for (int i = 0; i < n; i++) {
            JSValue el = JS_GetPropertyUint32(ctx, v, (u32)i);
            if (!JS_IsString(el)) { JS_FreeValue(ctx, el); return false; }
            const char *s = JS_ToCString(ctx, el);
            if (!s) { JS_FreeValue(ctx, el); return false; }
            bool ok = ws_proto_token_ok(s, toks[nt], 64);
            JS_FreeCString(ctx, s);
            JS_FreeValue(ctx, el);
            if (!ok) return false;
            nt++;
        }
    } else return false;
    for (int i = 0; i < nt; i++)
        for (int j = i + 1; j < nt; j++) {
            bool same = true;
            for (int k = 0; toks[i][k] || toks[j][k]; k++)
                if (toks[i][k] != toks[j][k]) { same = false; break; }
            if (same) return false;
        }
    u32 o = 0;
    for (int i = 0; i < nt; i++) {
        if (i) { if (o + 2 >= cap) return false; out[o++] = ','; out[o++] = ' '; }
        u32 tl = 0; while (toks[i][tl]) tl++;
        if (o + tl >= cap) return false;
        for (u32 k = 0; k < tl; k++) out[o++] = toks[i][k];
    }
    out[o] = 0;
    return true;
}

static JSValue js_ws_ctor(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst *argv) {
    (void)new_target;
    ws_js_ensure();
    if (argc < 1 || !JS_IsString(argv[0])) return JS_ThrowTypeError(ctx, "WebSocket: url required");
    const char *u = JS_ToCString(ctx, argv[0]);
    if (!u) return JS_EXCEPTION;
    char abs_url[512];
    /* o184-fix: resolve_url only passes http(s):// through, so an
       absolute ws:// URL would be mangled into an http:// base path
       and fail the ws:// prefix check below. Handle the ws/wss
       schemes on the raw URL first; relative URLs still resolve.
       o188: absolute wss:// URLs are copied verbatim too (the TLS
       handshake runs in the WS pump, not in resolve_url). */
    if ((u[0] == 'w' && u[1] == 's' && u[2] == 's' && u[3] == ':' && u[4] == '/' && u[5] == '/') ||
        (u[0] == 'w' && u[1] == 's' && u[2] == ':' && u[3] == '/' && u[4] == '/')) ls_copy(abs_url, u, 512);
    /* o189: relative URLs ("/echo", "echo", "../echo") resolve against
       the page URL, flipping http->ws / https->wss. */
    else browser_resolve_ws(u, abs_url, 512);
    JS_FreeCString(ctx, u);
    bool ws_ok = (abs_url[0] == 'w' && abs_url[1] == 's' && abs_url[2] == ':' && abs_url[3] == '/' && abs_url[4] == '/');
    bool wss_ok = (abs_url[0] == 'w' && abs_url[1] == 's' && abs_url[2] == 's' && abs_url[3] == ':' && abs_url[4] == '/' && abs_url[5] == '/');
    if (!ws_ok && !wss_ok)
        return JS_ThrowTypeError(ctx, "WebSocket: url must be ws:// or wss://");
    /* o217: 2nd argument = subprotocols (string | string[]).
       o217-fix: zero-init -- with no 2nd arg the array used to hold
       stack garbage, sent as a garbage Sec-WebSocket-Protocol offer. */
    char protos[128] = {0};
    if (argc >= 2 && !ws_parse_protocols(ctx, argv[1], protos, sizeof(protos)))
        return JS_ThrowTypeError(ctx, "WebSocket: bad protocol");
    int tag = -1;
    for (int i = 0; i < WS_MAX; i++) {
        if (!JS_IsUndefined(ws_obj_tab[i])) continue;
        if (net_ws_submit(abs_url, i, protos) == 0) { tag = i; break; }
    }
    if (tag < 0) return JS_ThrowTypeError(ctx, "WebSocket: connect failed");
    ws_t *w = (ws_t *)malloc(sizeof(ws_t));
    if (!w) return JS_EXCEPTION;
    memset(w, 0, sizeof(*w));
    w->tag = tag;
    w->readyState = 0;
    ls_copy(w->url, abs_url, 512);
    w->onopen = JS_UNDEFINED; w->onmessage = JS_UNDEFINED; w->onerror = JS_UNDEFINED; w->onclose = JS_UNDEFINED;
    for (int i = 0; i < 8; i++) { w->listeners[i].type = -1; w->listeners[i].fn = JS_UNDEFINED; }
    JSValue o = JS_NewObjectClass(ctx, ws_class_id);
    if (JS_IsException(o)) { free(w); return o; }
    JS_SetOpaque(o, w);
    ws_obj_tab[tag] = JS_DupValue(ctx, o);
    return o;
}

static JSValue ws_ev_simple(JSContext *ctx, const char *type) {
    JSValue ev = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, ev, "type", JS_NewString(ctx, type));
    return ev;
}

static void ws_fire(JSContext *ctx, JSValue obj, ws_t *w, int type, JSValue ev) {
    /* DOM dispatch semantics (the fix9 treatment the element handler
       table got): snapshot the matching listeners BEFORE any callback
       runs. A listener added during this dispatch -- by the on*
       handler or by another listener -- is not called this round;
       one removed, or removed and re-added, before its turn is
       skipped (the registration serial tells a re-add apart from
       the snapshotted registration even when the function object
       and the slot are the same). */
    struct { int slot; u32 serial; JSValue fn; } snap[8];
    int nsnap = 0;
    for (int i = 0; i < 8; i++) {
        if (w->listeners[i].type == type && JS_IsFunction(ctx, w->listeners[i].fn)) {
            snap[nsnap].slot = i;
            snap[nsnap].serial = w->listeners[i].serial;
            snap[nsnap].fn = JS_DupValue(ctx, w->listeners[i].fn);
            nsnap++;
        }
    }
    JSValue cb = JS_UNDEFINED;
    switch (type) {
        case WS_L_OPEN: cb = w->onopen; break;
        case WS_L_MSG: cb = w->onmessage; break;
        case WS_L_ERR: cb = w->onerror; break;
        case WS_L_CLOSE: cb = w->onclose; break;
    }
    if (JS_IsFunction(ctx, cb)) {
        /* Dup before the call: the handler may clear/replace its own
           on* slot while it runs (ws_set_cb frees the old value) and
           the slot can hold the only reference to an inline handler
           (handler UAF hunt, same class as the element table). */
        JSValue f = JS_DupValue(ctx, cb);
        JSValue r = JS_Call(ctx, f, obj, 1, &ev);
        if (JS_IsException(r)) js_report_exception(ctx);
        JS_FreeValue(ctx, r);
        JS_FreeValue(ctx, f);
    }
    for (int s = 0; s < nsnap; s++) {
        int i = snap[s].slot;
        if (w->listeners[i].type == type && w->listeners[i].serial == snap[s].serial
            && JS_VALUE_GET_PTR(w->listeners[i].fn) == JS_VALUE_GET_PTR(snap[s].fn)) {
            JSValue r = JS_Call(ctx, snap[s].fn, obj, 1, &ev);
            if (JS_IsException(r)) js_report_exception(ctx);
            JS_FreeValue(ctx, r);
        }
        JS_FreeValue(ctx, snap[s].fn);
    }
    JS_FreeValue(ctx, ev);
    pump_jobs();
}

static JSValue ws_send_impl(JSContext *ctx, ws_t *w, const char *s, size_t len, int opcode) {
    if (!w) return JS_UNDEFINED;
    if (w->readyState != 1) return JS_ThrowTypeError(ctx, "WebSocket: not open");
    if (len > WS_MSG_CAP) return JS_ThrowTypeError(ctx, "WebSocket: message too large");
    int rc = net_ws_send(w->tag, (const u8 *)s, (u32)len, opcode);
    if (rc != 0) return JS_ThrowTypeError(ctx, "WebSocket: send failed");
    return JS_UNDEFINED;
}

static JSValue ws_send(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    ws_t *w = ws_this(this_val);
    if (!w || argc < 1) return JS_UNDEFINED;
    if (JS_IsString(argv[0])) {
        size_t len = 0;
        const char *s = JS_ToCStringLen(ctx, &len, argv[0]);
        if (!s) return JS_EXCEPTION;
        JSValue r = ws_send_impl(ctx, w, s, len, WS_OP_TEXT);
        JS_FreeCString(ctx, s);
        return r;
    }
    /* o217: binary send -- ArrayBuffer / TypedArray view / Blob / File. */
    const u8 *d = 0; u32 dl = 0;
    if (blob_data_of(argv[0], &d, &dl, 0) || blob_view_bytes(ctx, argv[0], &d, &dl)) {
        if (!d) d = (const u8 *)"";
        return ws_send_impl(ctx, w, (const char *)d, dl, WS_OP_BIN);
    }
    return JS_ThrowTypeError(ctx, "WebSocket: send() takes a string, ArrayBuffer or Blob");
}

/* Legacy binary send (string payload, binary opcode). o217: send()
   now takes ArrayBuffer/Blob directly; sendBinary stays for compat. */
static JSValue ws_send_binary(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    ws_t *w = ws_this(this_val);
    if (!w || argc < 1) return JS_UNDEFINED;
    if (!JS_IsString(argv[0])) return JS_ThrowTypeError(ctx, "WebSocket: sendBinary() takes a string in this build");
    size_t len = 0;
    const char *s = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!s) return JS_EXCEPTION;
    JSValue r = ws_send_impl(ctx, w, s, len, WS_OP_BIN);
    JS_FreeCString(ctx, s);
    return r;
}

static JSValue ws_close(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    ws_t *w = ws_this(this_val);
    if (!w) return JS_UNDEFINED;
    if (w->readyState == 3 || w->readyState == 2) return JS_UNDEFINED;
    u16 code = 1000;
    char reason[124]; reason[0] = 0;
    if (argc >= 1 && JS_IsNumber(argv[0])) { int32_t c32 = 0; if (JS_ToInt32(ctx, &c32, argv[0]) == 0) code = (u16)c32; }
    if (argc >= 2 && JS_IsString(argv[1])) {
        size_t rl = 0;
        const char *rs = JS_ToCStringLen(ctx, &rl, argv[1]);
        if (rs) { ls_copy(reason, rs, sizeof(reason)); JS_FreeCString(ctx, rs); }
    }
    w->readyState = 2;
    if (w->tag >= 0) net_ws_close(w->tag, code, reason[0] ? reason : 0);
    return JS_UNDEFINED;
}

static int ws_listen_type(const char *t) {
    if (!t) return -1;
    if (t[0] == 'o' && t[1] == 'p' && t[2] == 'e' && t[3] == 'n' && !t[4]) return WS_L_OPEN;
    if (t[0] == 'm' && t[1] == 'e' && t[2] == 's' && t[3] == 's' && t[4] == 'a' && t[5] == 'g' && t[6] == 'e' && !t[7]) return WS_L_MSG;
    if (t[0] == 'e' && t[1] == 'r' && t[2] == 'r' && t[3] == 'o' && t[4] == 'r' && !t[5]) return WS_L_ERR;
    if (t[0] == 'c' && t[1] == 'l' && t[2] == 'o' && t[3] == 's' && t[4] == 'e' && !t[5]) return WS_L_CLOSE;
    return -1;
}

static JSValue ws_add_listener(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    ws_t *w = ws_this(this_val);
    if (!w || argc < 2 || !JS_IsString(argv[0]) || !JS_IsFunction(ctx, argv[1])) return JS_UNDEFINED;
    const char *t = JS_ToCString(ctx, argv[0]);
    if (!t) return JS_UNDEFINED;
    int ty = ws_listen_type(t);
    JS_FreeCString(ctx, t);
    if (ty < 0) return JS_UNDEFINED;
    for (int i = 0; i < 8; i++) {
        if (w->listeners[i].type < 0) {
            w->listeners[i].type = ty;
            w->listeners[i].serial = ++ws_serial_ctr;
            w->listeners[i].fn = JS_DupValue(ctx, argv[1]);
            return JS_UNDEFINED;
        }
    }
    return JS_UNDEFINED;
}

static JSValue ws_remove_listener(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    ws_t *w = ws_this(this_val);
    if (!w || argc < 2 || !JS_IsString(argv[0]) || !JS_IsFunction(ctx, argv[1])) return JS_UNDEFINED;
    const char *t = JS_ToCString(ctx, argv[0]);
    if (!t) return JS_UNDEFINED;
    int ty = ws_listen_type(t);
    JS_FreeCString(ctx, t);
    if (ty < 0) return JS_UNDEFINED;
    for (int i = 0; i < 8; i++) {
        if (w->listeners[i].type == ty && JS_VALUE_GET_PTR(w->listeners[i].fn) == JS_VALUE_GET_PTR(argv[1])) {
            JS_FreeValue(ctx, w->listeners[i].fn);
            w->listeners[i].type = -1; w->listeners[i].fn = JS_UNDEFINED;
            return JS_UNDEFINED;
        }
    }
    return JS_UNDEFINED;
}

static JSValue ws_get_readyState(JSContext *ctx, JSValueConst this_val) {
    ws_t *w = ws_this(this_val);
    return JS_NewInt32(ctx, w ? w->readyState : 3);
}

static JSValue ws_get_buffered(JSContext *ctx, JSValueConst this_val) {
    ws_t *w = ws_this(this_val);
    if (!w || w->tag < 0) return JS_NewInt32(ctx, 0);
    return JS_NewInt32(ctx, (int)net_ws_buffered(w->tag));
}

static JSValue ws_get_url(JSContext *ctx, JSValueConst this_val) {
    ws_t *w = ws_this(this_val);
    if (!w) return JS_NewString(ctx, "");
    return JS_NewString(ctx, w->url);
}

/* o217: binaryType ("blob" default / "arraybuffer"); any other value
   assigned is ignored per spec. protocol is the server-selected
   subprotocol ("" = none), filled in when the open event settles. */
static bool ws_streq(const char *a, const char *b) {
    for (int i = 0; ; i++) {
        if (a[i] != b[i]) return false;
        if (!a[i]) return true;
    }
}
static JSValue ws_get_binary_type(JSContext *ctx, JSValueConst this_val) {
    ws_t *w = ws_this(this_val);
    return JS_NewString(ctx, (w && w->binary_type == 1) ? "arraybuffer" : "blob");
}
static JSValue ws_set_binary_type(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    ws_t *w = ws_this(this_val);
    if (!w || !JS_IsString(v)) return JS_UNDEFINED;
    const char *s = JS_ToCString(ctx, v);
    if (!s) return JS_EXCEPTION;
    if (ws_streq(s, "arraybuffer")) w->binary_type = 1;
    else if (ws_streq(s, "blob")) w->binary_type = 0;
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}
static JSValue ws_get_protocol(JSContext *ctx, JSValueConst this_val) {
    ws_t *w = ws_this(this_val);
    return JS_NewString(ctx, w ? w->protocol : "");
}

static JSValue ws_get_cb(JSContext *ctx, JSValueConst this_val, int magic) {
    ws_t *w = ws_this(this_val);
    if (!w) return JS_UNDEFINED;
    JSValue cb = JS_UNDEFINED;
    switch (magic) {
        case 0: cb = w->onopen; break;
        case 1: cb = w->onmessage; break;
        case 2: cb = w->onerror; break;
        case 3: cb = w->onclose; break;
    }
    if (JS_IsUndefined(cb)) return JS_UNDEFINED;
    return JS_DupValue(ctx, cb);
}

static JSValue ws_set_cb(JSContext *ctx, JSValueConst this_val, JSValueConst v, int magic) {
    ws_t *w = ws_this(this_val);
    if (!w) return JS_UNDEFINED;
    JSValue *slot = 0;
    switch (magic) {
        case 0: slot = &w->onopen; break;
        case 1: slot = &w->onmessage; break;
        case 2: slot = &w->onerror; break;
        case 3: slot = &w->onclose; break;
    }
    if (!slot) return JS_UNDEFINED;
    JS_FreeValue(ctx, *slot);
    *slot = JS_IsFunction(ctx, v) ? JS_DupValue(ctx, v) : JS_UNDEFINED;
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry ws_proto_funcs[] = {
    JS_CFUNC_DEF("send", 1, ws_send),
    JS_CFUNC_DEF("sendBinary", 1, ws_send_binary),
    JS_CFUNC_DEF("close", 2, ws_close),
    JS_CFUNC_DEF("addEventListener", 2, ws_add_listener),
    JS_CFUNC_DEF("removeEventListener", 2, ws_remove_listener),
    JS_CGETSET_DEF("readyState", ws_get_readyState, el_noop_set),
    JS_CGETSET_DEF("bufferedAmount", ws_get_buffered, el_noop_set),
    JS_CGETSET_DEF("url", ws_get_url, el_noop_set),
    JS_CGETSET_DEF("binaryType", ws_get_binary_type, ws_set_binary_type),
    JS_CGETSET_DEF("protocol", ws_get_protocol, el_noop_set),
    JS_CGETSET_MAGIC_DEF("onopen", ws_get_cb, ws_set_cb, 0),
    JS_CGETSET_MAGIC_DEF("onmessage", ws_get_cb, ws_set_cb, 1),
    JS_CGETSET_MAGIC_DEF("onerror", ws_get_cb, ws_set_cb, 2),
    JS_CGETSET_MAGIC_DEF("onclose", ws_get_cb, ws_set_cb, 3),
};

/* Drain engine events into JS callbacks. Called from jsdom_pump
   (js_lock held). A fire that navigates (or otherwise resets the
   table) ends the loop via the ws_gen guard. */
static void ws_pump_settle(void) {
    if (!js_ctx) return;
    js_wd_arm();
    ws_js_ensure();
    int tag, type, opcode, code; u8 *data = 0; u32 len = 0; char reason[64];
    for (;;) {
        if (!net_ws_take_event(&tag, &type, &opcode, &data, &len, &code, reason, sizeof(reason))) break;
        if (tag < 0 || tag >= WS_MAX) { if (data) kfree(data); continue; }
        JSValue obj = ws_obj_tab[tag];
        ws_t *w = JS_IsUndefined(obj) ? 0 : ws_this(obj);
        if (!w) { if (data) kfree(data); continue; }
        u32 gen0 = ws_gen;
        if (type == WS_EV_OPEN) {
            w->readyState = 1;
            /* o217: capture the server-selected subprotocol now. */
            if (w->tag >= 0) net_ws_get_protocol(w->tag, w->protocol, sizeof(w->protocol));
            JSValue ev = ws_ev_simple(js_ctx, "open");
            ws_fire(js_ctx, obj, w, WS_L_OPEN, ev);
        } else if (type == WS_EV_MSG) {
            JSValue ev = JS_NewObject(js_ctx);
            JS_SetPropertyStr(js_ctx, ev, "type", JS_NewString(js_ctx, "message"));
            if (opcode == 2) {
                /* o217: binary delivery per binaryType (default Blob).
                   Both constructors copy the bytes; the engine buffer
                   is kfree'd below. */
                JSValue dv;
                if (w->binary_type == 1) dv = JS_NewArrayBufferCopy(js_ctx, data, len);
                else dv = blob_from_bytes(js_ctx, data, len, "");
                JS_SetPropertyStr(js_ctx, ev, "data", dv);
            } else {
                JS_SetPropertyStr(js_ctx, ev, "data", JS_NewStringLen(js_ctx, (const char *)data, len));
            }
            if (data) kfree(data);
            ws_fire(js_ctx, obj, w, WS_L_MSG, ev);
        } else if (type == WS_EV_ERR) {
            JSValue ev = JS_NewObject(js_ctx);
            JS_SetPropertyStr(js_ctx, ev, "type", JS_NewString(js_ctx, "error"));
            JS_SetPropertyStr(js_ctx, ev, "message", JS_NewString(js_ctx, reason));
            ws_fire(js_ctx, obj, w, WS_L_ERR, ev);
        } else if (type == WS_EV_CLOSE) {
            w->readyState = 3;
            JSValue ev = JS_NewObject(js_ctx);
            JS_SetPropertyStr(js_ctx, ev, "type", JS_NewString(js_ctx, "close"));
            JS_SetPropertyStr(js_ctx, ev, "code", JS_NewInt32(js_ctx, code));
            JS_SetPropertyStr(js_ctx, ev, "wasClean", JS_NewBool(js_ctx, code == 1000));
            ws_fire(js_ctx, obj, w, WS_L_CLOSE, ev);
            /* o217: the socket is closed -- drop the engine table
               reference so the slot is reusable for a later socket
               on this page (sequential open/close used to exhaust
               all 4 slots and the 5th ctor threw "connect failed").
               The object itself survives while the page holds a
               reference; the finalizer frees ws_t. Guarded by the
               generation check: a page teardown during the handler
               already cleared the table. */
            if (ws_gen == gen0 && !JS_IsUndefined(ws_obj_tab[tag])) {
                JS_FreeValue(js_ctx, obj);
                ws_obj_tab[tag] = JS_UNDEFINED;
            }
        } else {
            if (data) kfree(data);
        }
        if (ws_gen != gen0) break;
    }
}

/* Detach every socket before jsdom_reset destroys the runtime: abort
   the engine records, free the JS handler values, and clear the
   table. The ws_t structs themselves die with the runtime (the
   finalizer frees them; tag is -1 here so it skips the abort). */
static void ws_close_all(void) {
    if (!js_ctx) return;
    ws_js_ensure();
    /* js_lock is recursive: begin_page may or may not hold it (see
       ajob_cancel_all). Take it so the JSValue frees below cannot
       race a concurrent JS execution. */
    js_lock();
    ws_gen++;
    net_ws_close_all();
    for (int i = 0; i < WS_MAX; i++) {
        JSValue obj = ws_obj_tab[i];
        if (JS_IsUndefined(obj)) continue;
        ws_t *w = ws_this(obj);
        if (w) {
            JS_FreeValue(js_ctx, w->onopen); JS_FreeValue(js_ctx, w->onmessage);
            JS_FreeValue(js_ctx, w->onerror); JS_FreeValue(js_ctx, w->onclose);
            for (int j = 0; j < 8; j++) JS_FreeValue(js_ctx, w->listeners[j].fn);
            w->onopen = JS_UNDEFINED; w->onmessage = JS_UNDEFINED;
            w->onerror = JS_UNDEFINED; w->onclose = JS_UNDEFINED;
            for (int j = 0; j < 8; j++) { w->listeners[j].type = -1; w->listeners[j].fn = JS_UNDEFINED; }
            w->tag = -1; w->readyState = 3;
        }
        JS_FreeValue(js_ctx, obj);
        ws_obj_tab[i] = JS_UNDEFINED;
    }
    js_unlock();
}


/* ------------------------------------------------------------------ */
/* o182: async fetch/XHR job table.                                   */
/* An entry owns one outstanding engine transfer (tag == table index)
   plus the JS values that settle it. The engine runs on the beat
   thread (pump) and writes the body through fetch_sink/xhr_sink into
   ab.buf; fetch_body_t and xhr_body_t are layout-identical
   ({buf,len,cap}), so one accumulator serves both sinks. Only the
   settle path (under js_lock, from jsdom_pump) touches JS. A
   redirect re-submits on the same tag (sync parity: <=5 hops, POST
   becomes GET); the settle path never sleeps and never waits.       */
/* ------------------------------------------------------------------ */
#define MAXAJOB 8
#define AJOB_MAGIC 0xA182A182u
typedef struct {
    bool used;
    bool is_xhr;            /* false = fetch, true = XHR */
    int hop;                /* redirect hops so far */
    bool is_post;           /* fetch only; cleared on redirect */
    char method[16];        /* fetch + XHR (o214: fetch used to drop it) */
    char url[2048];
    char headers[MAXXHRHDR];/* XHR extra headers (copy) */
    char body[2048];        /* request body copy (js_fetch/xhr_send cap) */
    u32 body_len;
    void *mp;               /* o186: multipart handle, engine-owned once submitted */
    fetch_body_t ab;        /* body accumulator (sink target) */
    JSValue resolving[2];   /* fetch only (DupValue'd at submit) */
    JSValue xhr_obj;        /* XHR only (DupValue'd at submit) */
    bool fired2;            /* XHR readyState 2 fired */
    bool fired3;            /* XHR readyState 3 fired */
    /* o214: CORS / credentials / abort / timeout */
    bool cred_omit;         /* resolved cookie policy for (re-)submits */
    u8 cred_mode;           /* 0 omit, 1 same-origin, 2 include */
    u8 cors_mode;           /* 0 same-origin, 1 cors, 2 no-cors */
    bool cross;             /* request URL cross-origin vs page */
    bool preflight;         /* current engine transfer is the preflight */
    char pf_method[16];
    char pf_hdrs[512];      /* non-simple header names, comma-separated */
    bool had_mp;            /* job started with a multipart body */
    JSValue signal_obj;     /* AbortSignal (DupValue) or UNDEFINED */
    bool has_signal;
    u64 deadline_ms;        /* 0 = none; js_now_ms() deadline */
    bool timed_out;         /* deadline fired */
    bool sig_aborted;       /* aborted via AbortSignal */
    char abort_name[16];    /* AbortError / TimeoutError */
    char fail_msg[64];      /* specific settle failure message (fetch) */
    /* o215: streaming body. stream_idx >= 0 for fetch (the Response
       body is a stream over ab.buf); stream_obj is the DupValue'd
       stream JS object held until settle (lifetime chain). */
    int stream_idx;
    JSValue stream_obj;
    JSValue early_resp_obj; /* o216: Dup of the early-resolved Response (for r->len updates) */
    bool early_resolved;    /* promise resolved at headers (body streaming) */
} ajob_t;
static ajob_t ajobs[MAXAJOB];
static u32 ajob_magic = 0;  /* .bss is not guaranteed zeroed: explicit init */

static void ajob_init_once(void) {
    if (ajob_magic == AJOB_MAGIC) return;
    memset(ajobs, 0, sizeof(ajobs));
    ajob_magic = AJOB_MAGIC;
}
static int ajob_alloc(void) {
    ajob_init_once();
    for (int i = 0; i < MAXAJOB; i++) if (!ajobs[i].used) { ajobs[i].used = true; ajobs[i].stream_idx = -1; ajobs[i].stream_obj = JS_UNDEFINED; ajobs[i].early_resp_obj = JS_UNDEFINED; return i; }
    return -1;
}
static void ajob_free_slot(int i) {
    if (i < 0 || i >= MAXAJOB) return;
    ajob_t *a = &ajobs[i];
    if (!a->used) return;
    /* o215: detach the stream from this slot before the buffer is
       freed (the pool entry itself is freed by the stream finalizer
       at GC). A stream that never finished is marked failed so a
       pending read/drain cannot wait on a dead transfer. */
    if (a->stream_idx >= 0) {
        stream_t *st = stream_get(a->stream_idx);
        if (st && !st->done && !st->failed) stream_mark_failed(a->stream_idx);
        JS_FreeValue(js_ctx, a->stream_obj);
        a->stream_idx = -1;
    }
    if (!JS_IsUndefined(a->early_resp_obj)) { JS_FreeValue(js_ctx, a->early_resp_obj); a->early_resp_obj = JS_UNDEFINED; }
    if (a->ab.buf) { free(a->ab.buf); a->ab.buf = 0; }
    if (a->mp) { net_mp_free(a->mp); a->mp = 0; }
    if (a->is_xhr) JS_FreeValue(js_ctx, a->xhr_obj);
    else { JS_FreeValue(js_ctx, a->resolving[0]); JS_FreeValue(js_ctx, a->resolving[1]); }
    if (a->has_signal) { JS_FreeValue(js_ctx, a->signal_obj); a->has_signal = false; }
    sig_reg_drop_tag(i);
    memset(a, 0, sizeof(*a));
}

/* o214: CORS preflight helpers. The preflight decision runs on the
   AUTHOR headers only (Origin is added afterwards by the engine
   side and must not count as a non-simple header). */
static bool ajob_needs_preflight(ajob_t *a) {
    if (!a->cross || a->cors_mode != 1) return false;
    char pf[512]; pf[0] = 0;
    if (cors_is_simple(a->method, a->headers[0] ? a->headers : 0, pf, sizeof(pf))) return false;
    ls_copy(a->pf_method, a->method, 16);
    ls_copy(a->pf_hdrs, pf, 512);
    a->preflight = true;
    return true;
}
/* Prepend Origin to the request headers (cross-origin cors-mode
   only). Idempotent: a redirect that re-runs this must not stack
   a second Origin line. */
static void ajob_origin_headers(ajob_t *a) {
    if (!a->cross || a->cors_mode != 1) return;
    /* already present? */
    const char *p = a->headers;
    while (*p) {
        const char *e = p; while (*e && *e != '\n') e++;
        if ((p[0]=='O'||p[0]=='o')&&(p[1]=='R'||p[1]=='r')&&(p[2]=='I'||p[2]=='i')&&(p[3]=='G'||p[3]=='g')&&(p[4]=='I'||p[4]=='i')&&(p[5]=='N'||p[5]=='n')&&p[6]==':') return;
        p = *e ? e + 1 : e;
    }
    char org[300]; page_origin(org, sizeof(org));
    if (!org[0]) return;
    char nb[MAXXHRHDR]; nb[0] = 0;
    hdrs_app(nb, sizeof(nb), "Origin", org);
    u32 o = 0; while (nb[o]) o++;
    u32 k = 0; while (a->headers[k] && o + 1 < sizeof(nb)) nb[o++] = a->headers[k++];
    nb[o] = 0;
    ls_copy(a->headers, nb, MAXXHRHDR);
}
static int ajob_submit_preflight(ajob_t *a, int tag, http_sink_fn sink) {
    char oh[1024]; oh[0] = 0;
    char org[300]; page_origin(org, sizeof(org));
    hdrs_app(oh, sizeof(oh), "Origin", org);
    hdrs_app(oh, sizeof(oh), "Access-Control-Request-Method", a->pf_method);
    if (a->pf_hdrs[0]) hdrs_app(oh, sizeof(oh), "Access-Control-Request-Headers", a->pf_hdrs);
    a->ab.len = 0;
    return net_async_submit_ex(a->url, "OPTIONS", 0, 0, oh, sink, &a->ab, tag, a->cred_omit, false);
}
/* o216: lazy stream slots. The engine sink is a trampoline over the
   ajob: while no stream is allocated the body accumulates through
   fetch_sink (&a->ab); once Response.body is accessed, the stream is
   allocated over the same buffer and the sink forwards to stream_sink
   (which compacts bytes already consumed by read()). */
static bool fetch_live_sink(void *c, const u8 *data, u32 n) {
    ajob_t *a = (ajob_t *)c;
    if (!a) return false;
    if (a->stream_idx >= 0) {
        stream_t *st = stream_get(a->stream_idx);
        if (!st) return false;
        /* big-response: a streamed body shares the ajob buffer; grow
           it (and the stream's view) on demand so streaming fetches
           are not capped at the initial FETCH_CAP either. Growing to
           ab.len + n is a superset of the room stream_sink needs
           (it compacts consumed bytes first). */
        if (st->live_len && a->ab.len + n > a->ab.cap) {
            char *old = a->ab.buf;
            if (!body_grow(&a->ab.buf, a->ab.len, &a->ab.cap, a->ab.len + n)) return false;
            if (st->buf == old) { st->buf = a->ab.buf; st->cap = a->ab.cap; }
        }
        return stream_sink(st, data, n);
    }
    return fetch_sink(&a->ab, data, n);
}
/* o216: allocate the stream slot for a live job (GC retry once, as the
   o215 submit path did). Binds live_len to &a->ab.len, so bytes that
   already arrived through fetch_sink are visible to the stream. */
static bool ajob_ensure_stream(ajob_t *a) {
    if (a->stream_idx >= 0) return true;
    int idx = stream_alloc(a->ab.buf, &a->ab.len, a->ab.cap);
    if (idx < 0) { JS_RunGC(js_rt); idx = stream_alloc(a->ab.buf, &a->ab.len, a->ab.cap); }
    if (idx < 0) return false;
    a->stream_idx = idx;
    a->stream_obj = stream_new_object(js_ctx, idx);
    if (JS_IsException(a->stream_obj)) {
        JSValue e = JS_GetException(js_ctx); JS_FreeValue(js_ctx, e);
        stream_abandon(idx); a->stream_idx = -1; a->stream_obj = JS_UNDEFINED;
        return false;
    }
    return true;
}
/* o216: ensure the stream for a live Response (called from the body
   getter / body drains). Links the stream back to the Response via
   the job's early_resp_obj Dup (the lifetime anchor). */
static bool resp_ensure_stream(resp_t *r) {
    if (r->stream_idx >= 0) return true;
    if (r->ajob_tag < 0 || r->ajob_tag >= MAXAJOB) return false;
    ajob_t *a = &ajobs[r->ajob_tag];
    if (!a->used) return false;
    if (!ajob_ensure_stream(a)) return false;
    r->stream_idx = a->stream_idx;
    r->body_obj = JS_DupValue(js_ctx, a->stream_obj);
    stream_t *st = stream_get(a->stream_idx);
    if (st && !JS_IsUndefined(a->early_resp_obj)) {
        st->exposed = true;
        st->resp_obj = JS_DupValue(js_ctx, a->early_resp_obj);
    }
    return true;
}
/* o215: defined just before ajob_settle_one. */
static int ajob_submit_fetch(JSContext *ctx, JSValue *resolving, const char *abs_url, const char *method, const char *body_buf, u32 body_len, const char *extra_headers, u8 cred_mode, u8 cors_mode, JSValueConst signal_obj, u32 timeout_ms) {
    int i = ajob_alloc();
    if (i < 0) return -1;
    ajob_t *a = &ajobs[i];
    a->is_xhr = false;
    a->hop = 0;
    ls_copy(a->method, method, 16);
    a->is_post = (method[0] == 'P' || method[0] == 'p') && (method[1] == 'O' || method[1] == 'o') && (method[2] == 'S' || method[2] == 's') && (method[3] == 'T' || method[3] == 't') && method[4] == 0;
    ls_copy(a->url, abs_url, 2048);
    if (body_len > 2048) body_len = 2048;
    if (body_buf && body_len) { memcpy(a->body, body_buf, body_len); a->body_len = body_len; }
    if (extra_headers) ls_copy(a->headers, extra_headers, MAXXHRHDR);
    a->cred_mode = cred_mode; a->cors_mode = cors_mode;
    a->cross = !url_same_origin(browser_cur_url(), abs_url);
    a->cred_omit = (cred_mode == 0) || (a->cross && cred_mode == 1);
    /* o214-fix (run1 B10): same-origin mode must reject a cross-origin
       fetch before anything is sent (the redirect path already did). */
    if (cors_mode == 0 && a->cross) { ajob_free_slot(i); return -3; }
    if (timeout_ms) a->deadline_ms = js_now_ms() + timeout_ms;
    if (!JS_IsUndefined(signal_obj) && sig_this(signal_obj)) {
        a->signal_obj = JS_DupValue(ctx, signal_obj);
        a->has_signal = true;
        sig_reg_add(sig_this(signal_obj), i);
    }
    a->ab.buf = (char *)malloc(FETCH_CAP + 1);
    a->ab.len = 0; a->ab.cap = FETCH_CAP;
    if (!a->ab.buf) { ajob_free_slot(i); return -1; }
    a->resolving[0] = JS_DupValue(ctx, resolving[0]);
    a->resolving[1] = JS_DupValue(ctx, resolving[1]);
    /* o216: no stream slot at submit (lazy: Response.body allocates
       it on first access). The engine writes through fetch_live_sink,
       which accumulates into ab.buf until a stream exists. */
    bool pf = ajob_needs_preflight(a);
    ajob_origin_headers(a);
    int rc = pf ? ajob_submit_preflight(a, i, fetch_sink)
                : net_async_submit_ex(a->url, a->method,
                                      a->body_len ? a->body : 0, a->body_len,
                                      a->headers[0] ? a->headers : 0, fetch_live_sink, a, i, a->cred_omit, false);
    if (rc != 0) { ajob_free_slot(i); return rc; }
    return i;
}

/* o186: multipart fetch submit. Consumes mp on every path. */
static int ajob_submit_fetch_mp(JSContext *ctx, JSValue *resolving, const char *abs_url, const char *method, void *mp, const char *extra_headers, u8 cred_mode, u8 cors_mode, JSValueConst signal_obj, u32 timeout_ms) {
    int i = ajob_alloc();
    if (i < 0) { net_mp_free(mp); return -1; }
    ajob_t *a = &ajobs[i];
    a->is_xhr = false;
    a->hop = 0;
    ls_copy(a->method, method, 16);
    a->is_post = (method[0] == 'P' || method[0] == 'p') && (method[1] == 'O' || method[1] == 'o') && (method[2] == 'S' || method[2] == 's') && (method[3] == 'T' || method[3] == 't') && method[4] == 0;
    ls_copy(a->url, abs_url, 2048);
    if (extra_headers) ls_copy(a->headers, extra_headers, MAXXHRHDR);
    a->cred_mode = cred_mode; a->cors_mode = cors_mode;
    a->cross = !url_same_origin(browser_cur_url(), abs_url);
    a->cred_omit = (cred_mode == 0) || (a->cross && cred_mode == 1);
    /* o214-fix (run1 B10): same-origin mode, same reject as fetch. */
    if (cors_mode == 0 && a->cross) { net_mp_free(mp); ajob_free_slot(i); return -3; }
    if (timeout_ms) a->deadline_ms = js_now_ms() + timeout_ms;
    if (!JS_IsUndefined(signal_obj) && sig_this(signal_obj)) {
        a->signal_obj = JS_DupValue(ctx, signal_obj);
        a->has_signal = true;
        sig_reg_add(sig_this(signal_obj), i);
    }
    a->ab.buf = (char *)malloc(FETCH_CAP + 1);
    a->ab.len = 0; a->ab.cap = FETCH_CAP;
    if (!a->ab.buf) { net_mp_free(mp); ajob_free_slot(i); return -1; }
    a->resolving[0] = JS_DupValue(ctx, resolving[0]);
    a->resolving[1] = JS_DupValue(ctx, resolving[1]);
    /* o216: no stream slot at submit (lazy; see ajob_submit_fetch). */
    a->mp = mp; a->had_mp = true;
    bool pf = ajob_needs_preflight(a);
    ajob_origin_headers(a);
    int rc = pf ? ajob_submit_preflight(a, i, fetch_sink)
                : net_async_submit_mp_ex(a->url, a->method, a->mp,
                                         a->headers[0] ? a->headers : 0, fetch_live_sink, a, i, a->cred_omit);
    if (rc != 0) { ajob_free_slot(i); return rc; }
    a->mp = 0;   /* engine owns it now */
    return i;
}

/* o214: XHR is always cors-mode; cred_mode comes from withCredentials
   (2 = include, 1 = same-origin). Returns the tag or a negative error. */
static int ajob_submit_xhr(JSContext *ctx, JSValueConst xhr_obj, const char *body_buf, u32 body_len, u8 cred_mode, u32 timeout_ms) {
    xhr_t *x = xhr_this(xhr_obj);
    if (!x) return -1;
    int i = ajob_alloc();
    if (i < 0) return -1;
    ajob_t *a = &ajobs[i];
    a->is_xhr = true;
    a->hop = 0;
    ls_copy(a->method, x->method, 16);
    ls_copy(a->url, x->url, 2048);
    ls_copy(a->headers, x->headers, MAXXHRHDR);
    if (body_len > 2048) body_len = 2048;
    if (body_buf && body_len) { memcpy(a->body, body_buf, body_len); a->body_len = body_len; }
    a->cred_mode = cred_mode; a->cors_mode = 1;
    a->cross = !url_same_origin(browser_cur_url(), a->url);
    a->cred_omit = (cred_mode == 0) || (a->cross && cred_mode == 1);
    if (timeout_ms) a->deadline_ms = js_now_ms() + timeout_ms;
    a->ab.buf = (char *)malloc(XHR_CAP + 1);
    a->ab.len = 0; a->ab.cap = XHR_CAP;
    if (!a->ab.buf) { ajob_free_slot(i); return -1; }
    a->xhr_obj = JS_DupValue(ctx, xhr_obj);
    bool pf = ajob_needs_preflight(a);
    ajob_origin_headers(a);
    int rc = pf ? ajob_submit_preflight(a, i, xhr_sink)
                : net_async_submit_ex(a->url, a->method,
                                      a->body_len ? a->body : 0, a->body_len,
                                      a->headers[0] ? a->headers : 0,
                                      xhr_sink, &a->ab, i, a->cred_omit, false);
    if (rc != 0) { ajob_free_slot(i); return rc; }
    x->atag = i;
    return i;
}

/* o186: multipart XHR submit. Consumes mp on every path. User-set
   Content-Type headers are dropped here (see xhr_headers_no_ct): the
   engine emits its own multipart Content-Type with the boundary. */
static int ajob_submit_xhr_mp(JSContext *ctx, JSValueConst xhr_obj, void *mp, u8 cred_mode, u32 timeout_ms) {
    xhr_t *x = xhr_this(xhr_obj);
    if (!x) { net_mp_free(mp); return -1; }
    int i = ajob_alloc();
    if (i < 0) { net_mp_free(mp); return -1; }
    ajob_t *a = &ajobs[i];
    a->is_xhr = true;
    a->hop = 0;
    ls_copy(a->method, x->method, 16);
    ls_copy(a->url, x->url, 2048);
    xhr_headers_no_ct(x->headers, a->headers, MAXXHRHDR);
    a->cred_mode = cred_mode; a->cors_mode = 1;
    a->cross = !url_same_origin(browser_cur_url(), a->url);
    a->cred_omit = (cred_mode == 0) || (a->cross && cred_mode == 1);
    if (timeout_ms) a->deadline_ms = js_now_ms() + timeout_ms;
    a->ab.buf = (char *)malloc(XHR_CAP + 1);
    a->ab.len = 0; a->ab.cap = XHR_CAP;
    if (!a->ab.buf) { net_mp_free(mp); ajob_free_slot(i); return -1; }
    a->xhr_obj = JS_DupValue(ctx, xhr_obj);
    a->mp = mp; a->had_mp = true;
    bool pf = ajob_needs_preflight(a);
    ajob_origin_headers(a);
    int rc = pf ? ajob_submit_preflight(a, i, xhr_sink)
                : net_async_submit_mp_ex(a->url, a->method, a->mp,
                                         a->headers[0] ? a->headers : 0,
                                         xhr_sink, &a->ab, i, a->cred_omit);
    if (rc != 0) { ajob_free_slot(i); return rc; }
    a->mp = 0;   /* engine owns it now */
    x->atag = i;
    return i;
}

/* Settle one completed engine record. allow_redirect=false is the
   navigation-cancel path: redirects settle as the (successful) 3xx
   response instead of re-submitting, so the drain always terminates. */
/* o215: abandon a stream slot whose JS object was never created
   (stream_new_object failure at submit). No JS object exists, so no
   finalizer will ever free it. */
static void stream_abandon(int idx) {
    stream_t *st = stream_get(idx);
    if (!st) return;
    memset(st, 0, sizeof(*st));
}
/* o216: build the fetch Response. The body is a LAZY stream over the
   ajob's live buffer (borrowed; resp_t owns the buffer from here):
   no stream slot is allocated here -- the body getter (or a body drain)
   allocates it on first access. early=true: headers just arrived, the
   job is still filling the buffer; the ajob holds the Response alive
   via early_resp_obj until settle updates r->len. early=false: the
   transfer is complete. opaque=true: no-cors cross-origin -- status 0,
   empty body/headers (the wire bytes stay hidden). The caller moves
   a->ab.buf ownership (sets it to 0) after this returns, except on
   the early path where the ajob keeps filling it until settle. */
static JSValue fetch_build_response(JSContext *ctx, ajob_t *a, int status, const char *headers, bool early, bool opaque) {
    resp_t *r = (resp_t *)malloc(sizeof(resp_t));
    if (!r) return JS_EXCEPTION;
    r->stream_idx = -1;
    r->ajob_tag = (int)(a - ajobs);
    r->live = early && !opaque;
    r->body_obj = JS_UNDEFINED;
    if (opaque) {
        r->body = a->ab.buf; r->len = 0; r->status = 0; r->headers[0] = 0;
    } else {
        r->body = a->ab.buf; r->len = a->ab.len; r->status = status;
        if (headers) ls_copy(r->headers, headers, sizeof(r->headers));
        else r->headers[0] = 0;
    }
    JSValue obj = JS_NewObjectClass(ctx, resp_class_id);
    if (JS_IsException(obj)) { free(r); return obj; }
    JS_SetOpaque(obj, r);
    JS_SetPropertyStr(ctx, obj, "status", JS_NewInt32(ctx, r->status));
    JS_SetPropertyStr(ctx, obj, "ok", JS_NewBool(ctx, r->status >= 200 && r->status < 300));
    JS_SetPropertyStr(ctx, obj, "headers", headers_new(ctx, r->headers));
    /* o216: "body" is a prototype getter now (resp_get_body); no data
       property is set here. The early path anchors the Response in
       the ajob so it cannot be GC'd while the job fills the buffer. */
    if (early && !opaque) a->early_resp_obj = JS_DupValue(ctx, obj);
    return obj;
}
static void ajob_settle_one(int tag, int status, long delivered, int fail, const char *location, bool allow_redirect, const char *headers) {
    (void)delivered;   /* body length comes from the sink accumulator */
    if (tag < 0 || tag >= MAXAJOB) return;
    ajob_t *a = &ajobs[tag];
    if (!a->used) return;
    JSContext *ctx = js_ctx;
    /* o215: an early-resolved job already has its Response (it borrows
       the live buffer). Never build a second one or re-reject the
       promise; just finish the stream and hand the buffer over. */
    if (!a->is_xhr && a->early_resolved) {
        if (a->ab.buf) a->ab.buf[a->ab.len] = 0;
        if (!JS_IsUndefined(a->early_resp_obj)) {
            resp_t *r = (resp_t *)JS_GetOpaque(a->early_resp_obj, resp_class_id);
            if (r) r->len = (a->cross && a->cors_mode == 2) ? 0 : a->ab.len;
            /* o216 F1: the Response is settled now. A lazily-created
               stream can never be satisfied after this point (the job
               is freed below, stream_mark_done(-1) is a no-op, and
               resp_ensure_stream refuses a freed job), so a .text()
               called after settle used to reject "too many streams"
               instead of reading the settled buffer (run2 k1/k1s:
               first fetch completed, chain stalled silently). Mark
               it settled so drains take the r->body path. */
            if (r) r->live = false;
        }
        if (fail || status == 0) stream_mark_failed(a->stream_idx);
        else stream_mark_done(a->stream_idx, (a->cross && a->cors_mode == 2) ? 0 : a->ab.len);
        a->ab.buf = 0;   /* ownership moves to the existing resp_t */
        ajob_free_slot(tag);
        return;
    }
    /* o214: preflight completion — validate, then submit the main request
       on the same tag. The preflight response body (if any) is discarded. */
    if (a->preflight) {
        a->preflight = false;
        char org[300]; page_origin(org, sizeof(org));
        if (fail || status == 0 || !cors_preflight_ok(headers, org, a->pf_method, a->pf_hdrs, a->cred_omit)) {
            ls_copy(a->fail_msg, "CORS preflight failed", 64);
            fail = 1;
        } else {
            a->ab.len = 0;
            /* o215: the main request streams for fetch (the preflight
               body was discarded above, so the stream starts empty). */
            /* o218-drain: use the lazy trampoline, not stream_sink on
               &streams[a->stream_idx] -- no stream exists yet (lazy,
               o216), so that was &streams[-1] and the sink refused
               every byte (o214 B2: bad=1, delivered=0). Matches the
               redirect path and the initial submit. */
            http_sink_fn sink2 = a->is_xhr ? xhr_sink : fetch_live_sink;
            void *sctx2 = a->is_xhr ? (void *)&a->ab : (void *)a;
            int rc = net_async_submit_ex(a->url, a->method,
                                         a->body_len ? a->body : 0, a->body_len,
                                         a->headers[0] ? a->headers : 0,
                                         sink2, sctx2, tag, a->cred_omit, false);
            if (rc == 0) return;   /* main request outstanding on the same tag */
            fail = 1;
        }
    }
    if (allow_redirect && !fail && fetch_is_redirect(status) && location && location[0] && a->hop < 5) {
        char nxt[512];
        browser_resolve(location, nxt, 512);
        /* o214: HSTS upgrade on the redirect target too. */
        { char up[512]; if (hsts_upgrade_url(nxt, up, sizeof(up))) ls_copy(nxt, up, 512); }
        /* o214: 307/308 keep method + body; 301/302/303 become GET. */
        bool preserve = (status == 307 || status == 308);
        if (!preserve) {
            a->body_len = 0;
            /* o214-fix4: the re-submit below sends a->method, so the
               method string itself must change; clearing is_post alone
               left POST in place (o182 gate A5: POST /static.html 404). */
            ls_copy(a->method, "GET", 16);
            if (!a->is_xhr) a->is_post = false;
        } else if (a->had_mp) {
            /* multipart streams cannot be replayed (no rewind) */
            ls_copy(a->fail_msg, "redirect cannot replay multipart body", 64);
            fail = 1;
        }
        if (!fail) {
            ls_copy(a->url, nxt, 2048);
            a->hop++;
            a->ab.len = 0;
            /* re-evaluate CORS for the new URL */
            a->cross = !url_same_origin(browser_cur_url(), a->url);
            a->cred_omit = (a->cred_mode == 0) || (a->cross && a->cred_mode == 1);
            if (a->cors_mode == 0 && a->cross) {
                ls_copy(a->fail_msg, "cross-origin redirect blocked by same-origin mode", 64);
                fail = 1;
            } else {
                ajob_origin_headers(a);
                int rc;
                if (ajob_needs_preflight(a)) rc = ajob_submit_preflight(a, tag, a->is_xhr ? xhr_sink : fetch_sink);
                else {
                    /* o216: the redirected request streams for fetch (lazy trampoline). */
                    http_sink_fn sink3 = a->is_xhr ? xhr_sink : fetch_live_sink;
                    void *sctx3 = a->is_xhr ? (void *)&a->ab : (void *)a;
                    rc = net_async_submit_ex(a->url, a->method,
                                             a->body_len ? a->body : 0, a->body_len,
                                             a->headers[0] ? a->headers : 0,
                                             sink3, sctx3, tag, a->cred_omit, false);
                }
                if (rc == 0) return;   /* still outstanding on the same tag */
                fail = 1;   /* re-submit failed (queue full): settle as failure */
            }
        }
    }
    if (!a->is_xhr) {
        if (fail || status == 0) {
            /* o214: an aborted transfer (fail==2) rejects with its name;
               other failures keep the generic / specific message. */
            if (fail == 2 && (a->sig_aborted || a->timed_out))
                fetch_reject_named(ctx, a->resolving, a->abort_name[0] ? a->abort_name : "AbortError", a->timed_out ? "fetch: timed out" : "fetch: aborted");
            else if (a->fail_msg[0]) fetch_reject_named(ctx, a->resolving, "TypeError", a->fail_msg);
            else fetch_reject(ctx, a->resolving, "fetch: network error");
            ajob_free_slot(tag);
            return;
        }
        /* o214: cors-mode cross-origin responses must carry Allow-Origin. */
        if (a->cross && a->cors_mode == 1) {
            char org[300]; page_origin(org, sizeof(org));
            if (!cors_response_ok(headers, org, a->cred_omit)) {
                fetch_reject_named(ctx, a->resolving, "TypeError", "fetch: CORS response blocked");
                ajob_free_slot(tag);
                return;
            }
        }
        a->ab.buf[a->ab.len] = 0;
        /* o215: build the Response (body = stream over the live buffer). */
        bool opaque = (a->cross && a->cors_mode == 2);
        JSValue obj = fetch_build_response(ctx, a, opaque ? 0 : status, opaque ? "" : headers, false, opaque);
        if (JS_IsException(obj)) { fetch_reject(ctx, a->resolving, "fetch: out of memory"); ajob_free_slot(tag); return; }
        a->ab.buf = 0;   /* ownership moves to resp_t */
        JSValue ret = JS_Call(ctx, a->resolving[0], JS_UNDEFINED, 1, &obj);
        JS_FreeValue(ctx, ret);
        JS_FreeValue(ctx, obj);
        ajob_free_slot(tag);
        return;
    }
    /* XHR */
    xhr_t *x = xhr_this(a->xhr_obj);
    if (!x) { ajob_free_slot(tag); return; }
    /* If the object was aborted and re-sent, this settle belongs to a
       stale tag: drop it without firing (the new send owns the events). */
    if (x->atag != tag) { ajob_free_slot(tag); return; }
    if (!a->fired2) { x->readyState = 2; x->status = fail ? 0 : status; xhr_fire(ctx, x); a->fired2 = true; }
    if (!a->fired3) { x->readyState = 3; xhr_fire(ctx, x); a->fired3 = true; }
    if (x->resp) { free(x->resp); x->resp = 0; x->resp_len = 0; }
    if (!fail && status != 0) {
        /* o214: cors-mode cross-origin XHR responses need Allow-Origin too. */
        bool cors_block = false;
        if (a->cross) {
            char org[300]; page_origin(org, sizeof(org));
            if (!cors_response_ok(headers, org, a->cred_omit)) cors_block = true;
        }
        if (cors_block) {
            x->status = 0;
        } else {
            a->ab.buf[a->ab.len] = 0;
            x->resp = a->ab.buf; x->resp_len = a->ab.len;
            a->ab.buf = 0;   /* ownership moves to the XHR object */
            x->status = status;
        }
    } else {
        x->status = 0;
    }
    /* o189: response headers ride along with the settle (empty on
       failure / cache-hit-without-drain). */
    if (headers) ls_copy(x->resp_headers, headers, sizeof(x->resp_headers));
    else x->resp_headers[0] = 0;
    x->readyState = 4;
    if (x->atag == tag) x->atag = -1;   /* a re-send inside xhr_fire owns the tag now */
    /* o214: a timed-out transfer fires ontimeout before the final
       onreadystatechange (only when the settle really aborted). */
    if (fail == 2 && a->timed_out && x->has_timeout_cb) {
        JSValue tcb = JS_DupValue(ctx, x->ontimeout);   /* see xhr_fire */
        JSValue rr = JS_Call(ctx, tcb, JS_UNDEFINED, 0, 0);
        if (JS_IsException(rr)) js_report_exception(ctx);
        JS_FreeValue(ctx, rr);
        JS_FreeValue(ctx, tcb);
        pump_jobs();
    }
    xhr_fire(ctx, x);
    ajob_free_slot(tag);
}

static void ajob_pump_settle(void) {
    if (ajob_magic != AJOB_MAGIC) return;
    js_wd_arm();
    /* o214: deadlines — XHR timeout / AbortSignal.timeout(). Only jobs
       whose engine record is still outstanding get marked; a record
       that already finished settles normally (is_done gate). */
    {
        u64 now_ms = js_now_ms();
        for (int i = 0; i < MAXAJOB; i++) {
            ajob_t *a = &ajobs[i];
            if (!a->used || !a->deadline_ms || now_ms < a->deadline_ms) continue;
            if (net_async_is_done(i)) { a->deadline_ms = 0; continue; }
            a->deadline_ms = 0;
            a->timed_out = true;
            ls_copy(a->abort_name, "TimeoutError", 16);
            if (a->has_signal) { sig_t *sg = sig_this(a->signal_obj); if (sg) sg->aborted = true; }
            net_async_abort_tag(i);
        }
    }
    /* XHR progress first (headers/body may have arrived without completion). */
    for (int i = 0; i < MAXAJOB; i++) {
        ajob_t *a = &ajobs[i];
        if (!a->used || !a->is_xhr) continue;
        bool hdrs = false; int st = 0; u64 dlv = 0;
        if (!net_async_query(i, &hdrs, &st, &dlv)) continue;
        xhr_t *x = xhr_this(a->xhr_obj);
        if (!x || x->atag != i) continue;
        if (hdrs && !a->fired2) { x->readyState = 2; x->status = st; xhr_fire(js_ctx, x); a->fired2 = true; }
        if (dlv > 0 && !a->fired3) { x->readyState = 3; xhr_fire(js_ctx, x); a->fired3 = true; }
    }
    /* o215: early-resolve same-origin non-redirect fetch promises
       once headers arrive, so Response.body can stream before the body
       is complete. Only same-origin, non-preflight, non-no-cors jobs:
       CORS validation needs the full header block, and opaque
       responses must not expose a status. */
    for (int i = 0; i < MAXAJOB; i++) {
        ajob_t *a = &ajobs[i];
        if (!a->used || a->is_xhr || a->early_resolved || a->preflight) continue;
        if (a->cross || a->cors_mode == 2) continue;   /* o216: no stream needed to early-resolve */
        bool hdrs_done = false; int st = 0; u64 dlv = 0;
        if (!net_async_query(i, &hdrs_done, &st, &dlv)) continue;
        if (!hdrs_done || st == 0 || fetch_is_redirect(st)) continue;
        char hdrs[1024]; hdrs[0] = 0;
        if (!net_async_query_headers(i, hdrs, 1024)) continue;
        JSValue obj = fetch_build_response(js_ctx, a, st, hdrs, true, false);
        if (JS_IsException(obj)) continue;
        a->early_resolved = true;
        JSValue ret = JS_Call(js_ctx, a->resolving[0], JS_UNDEFINED, 1, &obj);
        JS_FreeValue(js_ctx, ret);
        JS_FreeValue(js_ctx, obj);
    }
    /* Completions. take_done hands them out one at a time; a settle
       may re-submit a redirect on the same tag (stays outstanding). */
    for (;;) {
        int tag = -1, status = 0, fail = 0; long dlv = 0;
        char loc[256]; loc[0] = 0; char hdrs[1024]; hdrs[0] = 0;
        if (!net_async_take_done(&tag, &status, &dlv, &fail, loc, 256, hdrs, 1024)) break;
        if (tag >= ES_TAG_BASE) { es_settle_one(tag, fail); continue; } /* o214 */
        ajob_settle_one(tag, status, dlv, fail, loc, true, hdrs);
    }
    stream_pump();   /* o215: resolve pending stream reads/drains */
}

static void ajob_cancel_all(void) {
    if (ajob_magic != AJOB_MAGIC) return;
    /* The caller may or may not hold js_lock (begin_page runs from
       browser_load under the lock and from the beat tick without it);
       js_lock is recursive, so taking it here is safe either way,
       and it also bars new JS submits while the drain runs. */
    js_lock();
    net_async_cancel_all();
    /* Settle everything the engine just marked done, synchronously,
       so no resolving value outlives the runtime jsdom_reset kills.
       Redirects settle as the 3xx response (no re-submit), so the
       drain always terminates. */
    for (;;) {
        int tag = -1, status = 0, fail = 0; long dlv = 0;
        char loc[256]; loc[0] = 0; char hdrs[1024]; hdrs[0] = 0;
        if (!net_async_take_done(&tag, &status, &dlv, &fail, loc, 256, hdrs, 1024)) break;
        ajob_settle_one(tag, status, dlv, fail, loc, false, hdrs);
    }
    /* Defensive net: an entry still used here has no engine record
       (submit raced the cancel); abort its tag first so the pump
       cannot write into the buffer after it is freed. */
    for (int i = 0; i < MAXAJOB; i++) {
        if (ajobs[i].used) { net_async_abort_tag(i); ajob_free_slot(i); }
    }
    js_unlock();
}

/* ---------------- o214: AbortSignal / AbortController (impl) ---------------- */
static void sig_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    sig_t *s = (sig_t *)JS_GetOpaque(val, sig_class_id);
    if (s) free(s);
}
static void sig_fire_onabort(JSContext *ctx, JSValue sig_obj) {
    JSValue h = JS_GetPropertyStr(ctx, sig_obj, "onabort");
    if (JS_IsFunction(ctx, h)) {
        JSValue r = JS_Call(ctx, h, sig_obj, 0, 0);
        if (JS_IsException(r)) js_report_exception(ctx);
        JS_FreeValue(ctx, r);
    }
    JS_FreeValue(ctx, h);
    pump_jobs();
}
static void sig_abort_jobs(JSContext *ctx, sig_t *sig, const char *name) {
    (void)ctx;
    sig_reg_ensure();
    for (int i = 0; i < 8; i++) {
        if (!sig_reg[i].sig || sig_reg[i].sig != sig) continue;
        int tag = sig_reg[i].tag;
        if (tag >= 0 && tag < MAXAJOB && ajobs[tag].used) {
            ajobs[tag].sig_aborted = true;
            ls_copy(ajobs[tag].abort_name, name, 16);
            net_async_abort_tag(tag);
        }
        sig_reg[i].sig = 0; sig_reg[i].tag = 0;
    }
}
static JSValue sig_get_aborted(JSContext *ctx, JSValueConst this_val) {
    sig_t *s = sig_this(this_val);
    return JS_NewBool(ctx, s ? s->aborted : false);
}
static JSValue sig_throw_if_aborted(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    sig_t *s = sig_this(this_val);
    if (s && s->aborted) {
        JSValue err = JS_NewError(ctx);
        JS_SetPropertyStr(ctx, err, "name", JS_NewString(ctx, "AbortError"));
        JS_SetPropertyStr(ctx, err, "message", JS_NewString(ctx, "AbortError"));
        return JS_Throw(ctx, err);
    }
    return JS_UNDEFINED;
}
/* Signal is not directly constructible: signals come from a controller. */
static JSValue js_sig_ctor(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst *argv) {
    (void)new_target; (void)argc; (void)argv;
    return JS_ThrowTypeError(ctx, "AbortSignal cannot be constructed directly");
}
static JSValue sig_new_object(JSContext *ctx, u32 timeout_ms, bool timeout_set) {
    sig_t *s = (sig_t *)malloc(sizeof(sig_t));
    if (!s) return JS_EXCEPTION;
    memset(s, 0, sizeof(*s));
    s->timeout_ms = timeout_ms; s->timeout_set = timeout_set;
    JSValue o = JS_NewObjectClass(ctx, sig_class_id);
    if (JS_IsException(o)) { free(s); return o; }
    JS_SetOpaque(o, s);
    return o;
}
static JSValue sig_timeout(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    u32 ms = 0;
    if (argc >= 1 && JS_IsNumber(argv[0])) { int32_t v = 0; if (JS_ToInt32(ctx, &v, argv[0]) == 0 && v > 0) ms = (u32)v; }
    return sig_new_object(ctx, ms, true);
}
typedef struct { JSValue signal; } ctl_t;
static ctl_t *ctl_this(JSValueConst v) { return (ctl_t *)JS_GetOpaque(v, ctl_class_id); }
static void ctl_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    ctl_t *c = (ctl_t *)JS_GetOpaque(val, ctl_class_id);
    if (c) { JS_FreeValueRT(rt, c->signal); free(c); }
}
static JSValue js_ctl_ctor(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst *argv) {
    (void)new_target; (void)argc; (void)argv;
    ctl_t *c = (ctl_t *)malloc(sizeof(ctl_t));
    if (!c) return JS_EXCEPTION;
    memset(c, 0, sizeof(*c));
    JSValue so = sig_new_object(ctx, 0, false);
    if (JS_IsException(so)) { free(c); return so; }
    c->signal = so;
    JSValue o = JS_NewObjectClass(ctx, ctl_class_id);
    if (JS_IsException(o)) { JS_FreeValue(ctx, so); free(c); return o; }
    JS_SetOpaque(o, c);
    return o;
}
static JSValue ctl_get_signal(JSContext *ctx, JSValueConst this_val) {
    ctl_t *c = ctl_this(this_val);
    if (!c) return JS_UNDEFINED;
    return JS_DupValue(ctx, c->signal);
}
static JSValue ctl_abort(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    ctl_t *c = ctl_this(this_val);
    if (!c) return JS_UNDEFINED;
    sig_t *s = sig_this(c->signal);
    if (!s || s->aborted) return JS_UNDEFINED;
    s->aborted = true;
    sig_abort_jobs(ctx, s, "AbortError");
    sig_fire_onabort(ctx, c->signal);
    return JS_UNDEFINED;
}
static const JSCFunctionListEntry sig_proto_funcs[] = {
    JS_CFUNC_DEF("throwIfAborted", 0, sig_throw_if_aborted),
    JS_CGETSET_DEF("aborted", sig_get_aborted, el_noop_set),
};
static const JSCFunctionListEntry ctl_proto_funcs[] = {
    JS_CFUNC_DEF("abort", 0, ctl_abort),
    JS_CGETSET_DEF("signal", ctl_get_signal, el_noop_set),
};

/* ---------------- o214: EventSource ---------------- */
/* text/event-stream over the anet engine (stream=true: no stall/deadline
   caps). The sink runs under net_rx_lock (pump Part B): it only parses
   bytes into C buffers and queues events; jsdom_pump (es_pump, under
   js_lock) fires them. Reconnect uses Last-Event-ID + retry (default
   3000 ms). Known constraint: the engine runs one active transfer, so
   an open SSE stream queues other fetch/XHR behind it (o182 structure).
   Tags live above the ajob range (ES_TAG_BASE 8) and completions are
   dispatched from ajob_pump_settle's take_done loop. */
#define ES_MAX 2
#define ES_MAGIC 0xE214E214u
typedef struct { char type[64]; char data[1024]; char id[64]; } es_ev_t;
typedef struct {
    bool used;
    char url[2048];
    int tag;                /* engine tag (ES_TAG_BASE+idx) or -1 */
    int readyState;         /* 0 connecting, 1 open, 2 closed */
    JSValue es_obj;         /* DupValue */
    char last_id[64];
    u32 retry_ms;           /* default 3000 */
    u64 reconnect_tick;     /* 0 = none */
    bool closed_by_js;
    bool bom_done;
    char line[1024]; u32 line_len;
    char data[4096]; u32 data_len;
    char evtype[64]; bool evtype_set;
    es_ev_t evq[8]; u32 evq_len;
} es_t;
static es_t es_tab[ES_MAX];
static u32 es_magic = 0;
static JSClassID es_class_id;
static void es_ensure(void) {
    if (es_magic == ES_MAGIC) return;
    memset(es_tab, 0, sizeof(es_tab));
    for (int i = 0; i < ES_MAX; i++) { es_tab[i].tag = -1; es_tab[i].es_obj = JS_UNDEFINED; }
    es_magic = ES_MAGIC;
}
typedef struct { int idx; } es_ref_t;
static void es_enqueue(es_t *e) {
    /* dispatch on an empty line only when the data buffer is non-empty */
    if (e->data_len == 0) { e->evtype[0] = 0; e->evtype_set = false; return; }
    if (e->evq_len >= 8) {
        for (u32 k = 1; k < e->evq_len; k++) e->evq[k - 1] = e->evq[k];
        e->evq_len--;
    }
    es_ev_t *ev = &e->evq[e->evq_len++];
    ls_copy(ev->type, e->evtype_set ? e->evtype : "message", 64);
    u32 dl = e->data_len;
    if (dl && e->data[dl - 1] == '\n') dl--;
    if (dl > 1023) dl = 1023;
    memcpy(ev->data, e->data, dl); ev->data[dl] = 0;
    ls_copy(ev->id, e->last_id, 64);
    e->data_len = 0; e->evtype[0] = 0; e->evtype_set = false;
}
static void es_feed_line(es_t *e, const char *line, u32 len) {
    if (len && line[len - 1] == '\r') len--;
    if (len == 0) { es_enqueue(e); return; }
    if (line[0] == ':') return; /* comment */
    u32 i = 0; while (i < len && line[i] != ':') i++;
    char field[16]; u32 fl = i < 15 ? i : 15;
    memcpy(field, line, fl); field[fl] = 0;
    const char *v = (i < len) ? line + i + 1 : line + len;
    u32 vl = (i < len) ? (len - i - 1) : 0;
    if (vl && *v == ' ') { v++; vl--; }
    if (streq_l(field, "data")) {
        if (e->data_len + vl + 1 < sizeof(e->data)) {
            memcpy(e->data + e->data_len, v, vl); e->data_len += vl;
            e->data[e->data_len++] = '\n';
        }
    } else if (streq_l(field, "event")) {
        u32 n = vl < 63 ? vl : 63;
        memcpy(e->evtype, v, n); e->evtype[n] = 0; e->evtype_set = true;
    } else if (streq_l(field, "id")) {
        if (vl) { u32 n = vl < 63 ? vl : 63; memcpy(e->last_id, v, n); e->last_id[n] = 0; }
    } else if (streq_l(field, "retry")) {
        u32 ms = 0; for (u32 k = 0; k < vl && v[k] >= '0' && v[k] <= '9'; k++) ms = ms * 10 + (u32)(v[k] - '0');
        e->retry_ms = ms;
    }
}
static bool es_sink(void *c, const u8 *data, u32 n) {
    int idx = (int)(uptr)c;
    if (idx < 0 || idx >= ES_MAX) return false;
    es_t *e = &es_tab[idx];
    if (!e->used) return false;
    if (!e->bom_done) {
        e->bom_done = true;
        if (n >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) { data += 3; n -= 3; }
    }
    for (u32 k = 0; k < n; k++) {
        u8 ch = data[k];
        if (ch == '\n') {
            e->line[e->line_len] = 0;
            es_feed_line(e, e->line, e->line_len);
            e->line_len = 0;
        } else if (e->line_len + 1 < sizeof(e->line)) {
            e->line[e->line_len++] = (char)ch;
        }
    }
    return true;
}
static int es_submit(es_t *e, int idx) {
    char hdrs[512]; hdrs[0] = 0;
    hdrs_app(hdrs, sizeof(hdrs), "Accept", "text/event-stream");
    hdrs_app(hdrs, sizeof(hdrs), "Cache-Control", "no-cache");
    if (e->last_id[0]) hdrs_app(hdrs, sizeof(hdrs), "Last-Event-ID", e->last_id);
    int tag = ES_TAG_BASE + idx;
    int rc = net_async_submit_ex(e->url, "GET", 0, 0, hdrs, es_sink, (void *)(uptr)idx, tag, false, true);
    if (rc != 0) return rc;
    e->tag = tag;
    e->readyState = 0;
    return 0;
}
static void es_fire(es_t *e, const char *type, const char *data, const char *id) {
    JSContext *ctx = js_ctx;
    char prop[80];
    ls_copy(prop, "on", 80);
    u32 o = 2; u32 k = 0;
    while (type[k] && o + 1 < sizeof(prop)) prop[o++] = type[k++];
    prop[o] = 0;
    JSValue h = JS_GetPropertyStr(ctx, e->es_obj, prop);
    if (!JS_IsFunction(ctx, h)) { JS_FreeValue(ctx, h); return; }
    JSValue ev = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, ev, "type", JS_NewString(ctx, type));
    if (data) JS_SetPropertyStr(ctx, ev, "data", JS_NewString(ctx, data));
    if (id) JS_SetPropertyStr(ctx, ev, "lastEventId", JS_NewString(ctx, id));
    JSValue r = JS_Call(ctx, h, e->es_obj, 1, &ev);
    if (JS_IsException(r)) js_report_exception(ctx);
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, ev);
    JS_FreeValue(ctx, h);
    pump_jobs();
}
static void es_settle_one(int tag, int fail) {
    int idx = tag - ES_TAG_BASE;
    if (idx < 0 || idx >= ES_MAX) return;
    es_t *e = &es_tab[idx];
    if (!e->used || e->tag != tag) return;
    e->tag = -1;
    if (e->closed_by_js) { e->readyState = 2; return; }
    if (fail) es_fire(e, "error", 0, 0);
    e->readyState = 0;
    e->reconnect_tick = js_now_ms() + e->retry_ms;
}
static void es_pump(void) {
    if (es_magic != ES_MAGIC) return;
    js_wd_arm();
    u64 now = js_now_ms();
    for (int i = 0; i < ES_MAX; i++) {
        es_t *e = &es_tab[i];
        if (!e->used) continue;
        if (e->readyState == 0 && e->tag >= 0) {
            bool hdrs = false; int st = 0; u64 dlv = 0;
            if (net_async_query(e->tag, &hdrs, &st, &dlv) && hdrs) {
                e->readyState = 1;
                es_fire(e, "open", 0, 0);
            }
        }
        while (e->evq_len) {
            es_ev_t ev = e->evq[0];
            for (u32 k = 1; k < e->evq_len; k++) e->evq[k - 1] = e->evq[k];
            e->evq_len--;
            es_fire(e, ev.type[0] ? ev.type : "message", ev.data, ev.id);
        }
        if (e->reconnect_tick && now >= e->reconnect_tick && !e->closed_by_js) {
            e->reconnect_tick = 0;
            e->line_len = 0; e->data_len = 0; e->evtype[0] = 0; e->evtype_set = false;
            es_submit(e, i);
        }
    }
}
static void es_close_all(void) {
    if (es_magic != ES_MAGIC) return;
    for (int i = 0; i < ES_MAX; i++) {
        es_t *e = &es_tab[i];
        if (!e->used) continue;
        if (e->tag >= 0) net_async_abort_tag(e->tag);
        JS_FreeValue(js_ctx, e->es_obj);
    }
    memset(es_tab, 0, sizeof(es_tab));
    for (int i = 0; i < ES_MAX; i++) { es_tab[i].tag = -1; es_tab[i].es_obj = JS_UNDEFINED; }
}
static void es_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    es_ref_t *ref = (es_ref_t *)JS_GetOpaque(val, es_class_id);
    if (ref) free(ref); /* table entries are detached by es_close_all */
}
static JSValue js_es_ctor(JSContext *ctx, JSValueConst new_target, int argc, JSValueConst *argv) {
    (void)new_target;
    if (argc < 1 || !JS_IsString(argv[0])) return JS_ThrowTypeError(ctx, "EventSource: URL required");
    const char *u = JS_ToCString(ctx, argv[0]);
    if (!u) return JS_EXCEPTION;
    char abs_url[2048]; browser_resolve(u, abs_url, 2048);
    JS_FreeCString(ctx, u);
    url_parts_t p;
    if (!url_parse(abs_url, &p)) return JS_ThrowTypeError(ctx, "EventSource: bad URL");
    es_ensure();
    int idx = -1;
    for (int i = 0; i < ES_MAX; i++) if (!es_tab[i].used) { idx = i; break; }
    if (idx < 0) return JS_ThrowTypeError(ctx, "EventSource: too many streams");
    es_ref_t *ref = (es_ref_t *)malloc(sizeof(es_ref_t));
    if (!ref) return JS_EXCEPTION;
    ref->idx = idx;
    JSValue o = JS_NewObjectClass(ctx, es_class_id);
    if (JS_IsException(o)) { free(ref); return o; }
    JS_SetOpaque(o, ref);
    es_t *e = &es_tab[idx];
    memset(e, 0, sizeof(*e));
    e->used = true; e->tag = -1; e->readyState = 0;
    ls_copy(e->url, abs_url, 2048);
    e->retry_ms = 3000;
    e->es_obj = JS_DupValue(ctx, o);
    if (es_submit(e, idx) != 0) e->readyState = 2; /* queue full: never opens */
    return o;
}
static JSValue es_close(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    es_ref_t *ref = (es_ref_t *)JS_GetOpaque(this_val, es_class_id);
    if (!ref) return JS_UNDEFINED;
    if (ref->idx < 0 || ref->idx >= ES_MAX) return JS_UNDEFINED;
    es_t *e = &es_tab[ref->idx];
    if (!e->used) return JS_UNDEFINED;
    e->closed_by_js = true;
    e->reconnect_tick = 0;
    if (e->tag >= 0) net_async_abort_tag(e->tag);
    e->readyState = 2;
    return JS_UNDEFINED;
}
static JSValue es_get_readyState(JSContext *ctx, JSValueConst this_val) {
    es_ref_t *ref = (es_ref_t *)JS_GetOpaque(this_val, es_class_id);
    if (!ref || ref->idx < 0 || ref->idx >= ES_MAX || !es_tab[ref->idx].used) return JS_NewInt32(ctx, 2);
    return JS_NewInt32(ctx, es_tab[ref->idx].readyState);
}
static JSValue es_get_url(JSContext *ctx, JSValueConst this_val) {
    es_ref_t *ref = (es_ref_t *)JS_GetOpaque(this_val, es_class_id);
    if (!ref || ref->idx < 0 || ref->idx >= ES_MAX || !es_tab[ref->idx].used) return JS_NewString(ctx, "");
    return JS_NewString(ctx, es_tab[ref->idx].url);
}
static const JSCFunctionListEntry es_proto_funcs[] = {
    JS_CFUNC_DEF("close", 0, es_close),
    JS_CGETSET_DEF("readyState", es_get_readyState, el_noop_set),
    JS_CGETSET_DEF("url", es_get_url, el_noop_set),
};

/* Start a fresh page context with the DOM installed (called by
   browser.c after each page load, before running its scripts). */
void jsdom_begin_page(void) {
    serial_text("[L151] begin anchor="); serial_hex64((u64)(uptr)jsdom_begin_page);
    serial_text(" eval="); serial_hex64((u64)(uptr)JS_Eval);
    serial_text(" shimfree="); serial_hex64((u64)(uptr)free);
    serial_text("\r\n");
    /* o182: settle-or-abort pending async jobs while the old runtime
       is still alive; jsdom_reset() below destroys it, and a resolving
       JSValue must never outlive its runtime. */
    ajob_cancel_all();
    ws_close_all();   /* o184: detach WebSockets before jsdom_reset() */
    es_close_all();   /* o214: detach EventSources before jsdom_reset() */
    sig_reg_clear_all(); /* o214: signal registry is per-page */
    /* o151: isolation stress phases removed at close (they exonerated bare QuickJS; the fault was kernel stack overflow). */
    jsdom_reset();
    serial_text("[L151] reset-done\r\n");
    js_rt = JS_NewRuntime();
    if (!js_rt) { serial_text("[JS] runtime alloc failed\r\n"); return; }
    serial_text("[L151] rt="); serial_hex64((u64)(uptr)js_rt); serial_text("\r\n");
    serial_text("[STK] hwm tid1="); serial_hex64(sched_stack_hwm(1));
    serial_text(" tid2="); serial_hex64(sched_stack_hwm(2));
    serial_text(" tid3="); serial_hex64(sched_stack_hwm(3)); serial_text("\r\n");
    JS_SetMemoryLimit(js_rt, JS_HEAP_LIMIT);
    JS_SetMaxStackSize(js_rt, JS_STACK_BUDGET); /* o151/JS-stack step: coherent with the physical host stack (1 MiB). The original 256 KiB budget never fired on a 32 KiB stack: the interpreter ran off the bottom and corrupted the adjacent PMM frame. */
    JS_SetInterruptHandler(js_rt, js_wd_interrupt, NULL);   /* B-1 watchdog */
    js_ctx = JS_NewContext(js_rt);
    if (!js_ctx) { serial_text("[JS] context alloc failed\r\n"); JS_FreeRuntime(js_rt); js_rt = 0; return; }
    JSContext *ctx = js_ctx;
    /* classes */
    JS_NewClassID(&el_class_id);
    JSClassDef el_def; memset(&el_def, 0, sizeof(el_def));
    el_def.class_name = "AlexElement"; el_def.finalizer = el_finalizer;
    JS_NewClass(js_rt, el_class_id, &el_def);
    JSValue el_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, el_proto, el_proto_funcs, (int)(sizeof(el_proto_funcs) / sizeof(el_proto_funcs[0])));
    JS_SetClassProto(ctx, el_class_id, el_proto);
    JS_NewClassID(&xhr_class_id);
    JSClassDef xhr_def; memset(&xhr_def, 0, sizeof(xhr_def));
    xhr_def.class_name = "AlexXHR"; xhr_def.finalizer = xhr_finalizer;
    JS_NewClass(js_rt, xhr_class_id, &xhr_def);
    JSValue xhr_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, xhr_proto, xhr_proto_funcs, (int)(sizeof(xhr_proto_funcs) / sizeof(xhr_proto_funcs[0])));
    JS_SetClassProto(ctx, xhr_class_id, xhr_proto);
    JS_NewClassID(&resp_class_id);
    JSClassDef resp_def; memset(&resp_def, 0, sizeof(resp_def));
    resp_def.class_name = "AlexResponse"; resp_def.finalizer = resp_finalizer;
    JS_NewClass(js_rt, resp_class_id, &resp_def);
    JSValue resp_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, resp_proto, resp_proto_funcs, (int)(sizeof(resp_proto_funcs) / sizeof(resp_proto_funcs[0])));
    JS_SetClassProto(ctx, resp_class_id, resp_proto);
    JS_NewClassID(&stream_class_id);
    JSClassDef stream_def; memset(&stream_def, 0, sizeof(stream_def));
    stream_def.class_name = "AlexReadableStream"; stream_def.finalizer = stream_finalizer;
    JS_NewClass(js_rt, stream_class_id, &stream_def);
    JSValue stream_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, stream_proto, stream_proto_funcs, (int)(sizeof(stream_proto_funcs) / sizeof(stream_proto_funcs[0])));
    JS_SetClassProto(ctx, stream_class_id, stream_proto);
    JS_NewClassID(&reader_class_id);
    JSClassDef reader_def; memset(&reader_def, 0, sizeof(reader_def));
    reader_def.class_name = "AlexStreamReader"; reader_def.finalizer = reader_finalizer;
    JS_NewClass(js_rt, reader_class_id, &reader_def);
    JSValue reader_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, reader_proto, reader_proto_funcs, (int)(sizeof(reader_proto_funcs) / sizeof(reader_proto_funcs[0])));
    JS_SetClassProto(ctx, reader_class_id, reader_proto);
    JS_NewClassID(&ws_class_id);
    JSClassDef ws_def; memset(&ws_def, 0, sizeof(ws_def));
    ws_def.class_name = "AlexWebSocket"; ws_def.finalizer = ws_finalizer;
    JS_NewClass(js_rt, ws_class_id, &ws_def);
    JSValue ws_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, ws_proto, ws_proto_funcs, (int)(sizeof(ws_proto_funcs) / sizeof(ws_proto_funcs[0])));
    JS_SetClassProto(ctx, ws_class_id, ws_proto);
    JS_NewClassID(&url_class_id);
    JSClassDef url_def; memset(&url_def, 0, sizeof(url_def));
    url_def.class_name = "AlexURL"; url_def.finalizer = url_finalizer;
    JS_NewClass(js_rt, url_class_id, &url_def);
    JSValue url_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, url_proto, url_proto_funcs, (int)(sizeof(url_proto_funcs) / sizeof(url_proto_funcs[0])));
    JS_SetClassProto(ctx, url_class_id, url_proto);
    JS_NewClassID(&usp_class_id);
    JSClassDef usp_def; memset(&usp_def, 0, sizeof(usp_def));
    usp_def.class_name = "AlexURLSearchParams"; usp_def.finalizer = usp_finalizer;
    JS_NewClass(js_rt, usp_class_id, &usp_def);
    JSValue usp_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, usp_proto, usp_proto_funcs, (int)(sizeof(usp_proto_funcs) / sizeof(usp_proto_funcs[0])));
    JS_SetClassProto(ctx, usp_class_id, usp_proto);
    JS_NewClassID(&idb_db_class_id);
    JSClassDef idb_db_def; memset(&idb_db_def, 0, sizeof(idb_db_def));
    idb_db_def.class_name = "AlexIDBDatabase"; idb_db_def.finalizer = idb_db_finalizer;
    JS_NewClass(js_rt, idb_db_class_id, &idb_db_def);
    JSValue idb_db_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, idb_db_proto, idb_db_proto_funcs, (int)(sizeof(idb_db_proto_funcs) / sizeof(idb_db_proto_funcs[0])));
    JS_SetClassProto(ctx, idb_db_class_id, idb_db_proto);
    JS_NewClassID(&idb_store_class_id);
    JSClassDef idb_st_def; memset(&idb_st_def, 0, sizeof(idb_st_def));
    idb_st_def.class_name = "AlexIDBObjectStore"; idb_st_def.finalizer = idb_store_finalizer;
    JS_NewClass(js_rt, idb_store_class_id, &idb_st_def);
    JSValue idb_st_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, idb_st_proto, idb_store_proto_funcs, (int)(sizeof(idb_store_proto_funcs) / sizeof(idb_store_proto_funcs[0])));
    JS_SetClassProto(ctx, idb_store_class_id, idb_st_proto);
    JS_NewClassID(&blob_class_id);
    JSClassDef blob_def; memset(&blob_def, 0, sizeof(blob_def));
    blob_def.class_name = "AlexBlob"; blob_def.finalizer = blob_finalizer;
    JS_NewClass(js_rt, blob_class_id, &blob_def);
    JSValue blob_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, blob_proto, blob_proto_funcs, (int)(sizeof(blob_proto_funcs) / sizeof(blob_proto_funcs[0])));
    JS_SetClassProto(ctx, blob_class_id, blob_proto);
    JS_NewClassID(&file_class_id);
    JSClassDef file_def; memset(&file_def, 0, sizeof(file_def));
    file_def.class_name = "AlexFile"; file_def.finalizer = file_finalizer;
    JS_NewClass(js_rt, file_class_id, &file_def);
    JSValue file_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, file_proto, file_proto_funcs, (int)(sizeof(file_proto_funcs) / sizeof(file_proto_funcs[0])));
    JS_SetClassProto(ctx, file_class_id, file_proto);
    JS_NewClassID(&fd_class_id);
    JSClassDef fd_def; memset(&fd_def, 0, sizeof(fd_def));
    fd_def.class_name = "AlexFormData"; fd_def.finalizer = fd_finalizer;
    JS_NewClass(js_rt, fd_class_id, &fd_def);
    JSValue fd_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, fd_proto, fd_proto_funcs, (int)(sizeof(fd_proto_funcs) / sizeof(fd_proto_funcs[0])));
    JS_SetClassProto(ctx, fd_class_id, fd_proto);
    JS_NewClassID(&mse_ms_class_id);
    JSClassDef mse_ms_def; memset(&mse_ms_def, 0, sizeof(mse_ms_def));
    mse_ms_def.class_name = "AlexMediaSource"; mse_ms_def.finalizer = mse_ms_finalizer;
    JS_NewClass(js_rt, mse_ms_class_id, &mse_ms_def);
    JSValue mse_ms_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, mse_ms_proto, ms_proto_funcs, (int)(sizeof(ms_proto_funcs) / sizeof(ms_proto_funcs[0])));
    JS_SetClassProto(ctx, mse_ms_class_id, mse_ms_proto);
    JS_NewClassID(&mse_sb_class_id);
    JSClassDef mse_sb_def; memset(&mse_sb_def, 0, sizeof(mse_sb_def));
    mse_sb_def.class_name = "AlexSourceBuffer"; mse_sb_def.finalizer = mse_sb_finalizer;
    JS_NewClass(js_rt, mse_sb_class_id, &mse_sb_def);
    JSValue mse_sb_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, mse_sb_proto, sb_proto_funcs, (int)(sizeof(sb_proto_funcs) / sizeof(sb_proto_funcs[0])));
    JS_SetClassProto(ctx, mse_sb_class_id, mse_sb_proto);
    JS_NewClassID(&mse_tr_class_id);
    JSClassDef mse_tr_def; memset(&mse_tr_def, 0, sizeof(mse_tr_def));
    mse_tr_def.class_name = "AlexTimeRanges"; mse_tr_def.finalizer = mse_tr_finalizer;
    JS_NewClass(js_rt, mse_tr_class_id, &mse_tr_def);
    JSValue mse_tr_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, mse_tr_proto, tr_proto_funcs, (int)(sizeof(tr_proto_funcs) / sizeof(tr_proto_funcs[0])));
    JS_SetClassProto(ctx, mse_tr_class_id, mse_tr_proto);
    JS_NewClassID(&style_class_id);
    JSClassDef st_def; memset(&st_def, 0, sizeof(st_def));
    st_def.class_name = "AlexStyle"; st_def.finalizer = style_finalizer;
    JS_NewClass(js_rt, style_class_id, &st_def);
    JSValue st_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, st_proto, style_proto_funcs, (int)(sizeof(style_proto_funcs) / sizeof(style_proto_funcs[0])));
    JS_SetClassProto(ctx, style_class_id, st_proto);
    /* o214: AbortSignal / AbortController / EventSource / Headers */
    JS_NewClassID(&sig_class_id);
    JSClassDef sig_def; memset(&sig_def, 0, sizeof(sig_def));
    sig_def.class_name = "AlexAbortSignal"; sig_def.finalizer = sig_finalizer;
    JS_NewClass(js_rt, sig_class_id, &sig_def);
    JSValue sig_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, sig_proto, sig_proto_funcs, (int)(sizeof(sig_proto_funcs) / sizeof(sig_proto_funcs[0])));
    JS_SetClassProto(ctx, sig_class_id, sig_proto);
    JS_NewClassID(&ctl_class_id);
    JSClassDef ctl_def; memset(&ctl_def, 0, sizeof(ctl_def));
    ctl_def.class_name = "AlexAbortController"; ctl_def.finalizer = ctl_finalizer;
    JS_NewClass(js_rt, ctl_class_id, &ctl_def);
    JSValue ctl_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, ctl_proto, ctl_proto_funcs, (int)(sizeof(ctl_proto_funcs) / sizeof(ctl_proto_funcs[0])));
    JS_SetClassProto(ctx, ctl_class_id, ctl_proto);
    JS_NewClassID(&es_class_id);
    JSClassDef es_def; memset(&es_def, 0, sizeof(es_def));
    es_def.class_name = "AlexEventSource"; es_def.finalizer = es_finalizer;
    JS_NewClass(js_rt, es_class_id, &es_def);
    JSValue es_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, es_proto, es_proto_funcs, (int)(sizeof(es_proto_funcs) / sizeof(es_proto_funcs[0])));
    JS_SetClassProto(ctx, es_class_id, es_proto);
    JS_NewClassID(&headers_class_id);
    JSClassDef hdrs_def; memset(&hdrs_def, 0, sizeof(hdrs_def));
    hdrs_def.class_name = "AlexHeaders"; hdrs_def.finalizer = headers_finalizer;
    JS_NewClass(js_rt, headers_class_id, &hdrs_def);
    JSValue hdrs_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, hdrs_proto, headers_proto_funcs, (int)(sizeof(headers_proto_funcs) / sizeof(headers_proto_funcs[0])));
    JS_SetClassProto(ctx, headers_class_id, hdrs_proto);
    /* globals */
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "print", JS_NewCFunction(ctx, js_print, "print", 1));
    JSValue doc = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, doc, doc_funcs, (int)(sizeof(doc_funcs) / sizeof(doc_funcs[0])));
    JS_SetPropertyStr(ctx, g, "document", doc);
    JSValue loc = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, loc, loc_funcs, (int)(sizeof(loc_funcs) / sizeof(loc_funcs[0])));
    JS_SetPropertyStr(ctx, g, "location", loc);
    JSValue ls = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, ls, ls_funcs, (int)(sizeof(ls_funcs) / sizeof(ls_funcs[0])));
    JS_SetPropertyStr(ctx, g, "localStorage", ls);
    JSValue ss = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, ss, ss_funcs, (int)(sizeof(ss_funcs) / sizeof(ss_funcs[0])));
    JS_SetPropertyStr(ctx, g, "sessionStorage", ss);
    JS_SetPropertyStr(ctx, g, "fetch", JS_NewCFunction(ctx, js_fetch, "fetch", 2));
/* o217: instanceof needs Ctor.prototype to be an object. A C
       function constructor gets none from JS_SetClassProto (that only
       sets the prototype of instances made with JS_NewObjectClass),
       so `x instanceof Blob` used to throw "operand 'prototype'
       property is not an object". Wire it here. */
    { JSValue c = JS_NewCFunction2(ctx, js_xhr_ctor, "XMLHttpRequest", 0, JS_CFUNC_constructor, 0);
      JS_SetPropertyStr(ctx, c, "prototype", JS_GetClassProto(ctx, xhr_class_id));
      JS_SetPropertyStr(ctx, g, "XMLHttpRequest", c); }
    { JSValue c = JS_NewCFunction2(ctx, js_ws_ctor, "WebSocket", 1, JS_CFUNC_constructor, 0);
      JS_SetPropertyStr(ctx, c, "prototype", JS_GetClassProto(ctx, ws_class_id));
      JS_SetPropertyStr(ctx, g, "WebSocket", c); }
    { /* o214: AbortSignal with static timeout(ms) */
        JSValue sig_ctor = JS_NewCFunction2(ctx, js_sig_ctor, "AbortSignal", 0, JS_CFUNC_constructor, 0);
        JS_SetPropertyStr(ctx, sig_ctor, "prototype", JS_GetClassProto(ctx, sig_class_id));
        JS_SetPropertyStr(ctx, sig_ctor, "timeout", JS_NewCFunction(ctx, sig_timeout, "timeout", 1));
        JS_SetPropertyStr(ctx, g, "AbortSignal", sig_ctor);
    }
    { JSValue c = JS_NewCFunction2(ctx, js_ctl_ctor, "AbortController", 0, JS_CFUNC_constructor, 0);
      JS_SetPropertyStr(ctx, c, "prototype", JS_GetClassProto(ctx, ctl_class_id));
      JS_SetPropertyStr(ctx, g, "AbortController", c); }
    { JSValue c = JS_NewCFunction2(ctx, js_es_ctor, "EventSource", 1, JS_CFUNC_constructor, 0);
      JS_SetPropertyStr(ctx, c, "prototype", JS_GetClassProto(ctx, es_class_id));
      JS_SetPropertyStr(ctx, g, "EventSource", c); }
    { JSValue c = JS_NewCFunction2(ctx, js_url_ctor, "URL", 2, JS_CFUNC_constructor, 0);
      JS_SetPropertyStr(ctx, c, "prototype", JS_GetClassProto(ctx, url_class_id));
      JS_SetPropertyStr(ctx, c, "createObjectURL", JS_NewCFunction(ctx, mse_url_create, "createObjectURL", 1));
      JS_SetPropertyStr(ctx, c, "revokeObjectURL", JS_NewCFunction(ctx, mse_url_revoke, "revokeObjectURL", 1));
      JS_SetPropertyStr(ctx, g, "URL", c); }
    { JSValue c = JS_NewCFunction2(ctx, js_usp_ctor, "URLSearchParams", 1, JS_CFUNC_constructor, 0);
      JS_SetPropertyStr(ctx, c, "prototype", JS_GetClassProto(ctx, usp_class_id));
      JS_SetPropertyStr(ctx, g, "URLSearchParams", c); }
    JSValue idb = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, idb, idb_funcs, (int)(sizeof(idb_funcs) / sizeof(idb_funcs[0])));
    JS_SetPropertyStr(ctx, g, "indexedDB", idb);   /* o185 */
    { JSValue c = JS_NewCFunction2(ctx, js_blob_ctor, "Blob", 2, JS_CFUNC_constructor, 0);
      JS_SetPropertyStr(ctx, c, "prototype", JS_GetClassProto(ctx, blob_class_id));
      JS_SetPropertyStr(ctx, g, "Blob", c); }
    { JSValue c = JS_NewCFunction2(ctx, js_file_ctor, "File", 2, JS_CFUNC_constructor, 0);
      JS_SetPropertyStr(ctx, c, "prototype", JS_GetClassProto(ctx, file_class_id));
      JS_SetPropertyStr(ctx, g, "File", c); }
    { JSValue c = JS_NewCFunction2(ctx, js_fd_ctor, "FormData", 0, JS_CFUNC_constructor, 0);
      JS_SetPropertyStr(ctx, c, "prototype", JS_GetClassProto(ctx, fd_class_id));
      JS_SetPropertyStr(ctx, g, "FormData", c); }
    { JSValue c = JS_NewCFunction2(ctx, js_ms_ctor, "MediaSource", 0, JS_CFUNC_constructor, 0);
      JS_SetPropertyStr(ctx, c, "prototype", JS_GetClassProto(ctx, mse_ms_class_id));
      JS_SetPropertyStr(ctx, c, "isTypeSupported", JS_NewCFunction(ctx, ms_is_type_supported, "isTypeSupported", 1));
      JS_SetPropertyStr(ctx, g, "MediaSource", c); }
    JSValue cons = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, cons, "log", JS_NewCFunction(ctx, js_print, "log", 1));
    JS_SetPropertyStr(ctx, cons, "info", JS_NewCFunction(ctx, js_print, "info", 1));
    JS_SetPropertyStr(ctx, cons, "warn", JS_NewCFunction(ctx, js_print, "warn", 1));
    JS_SetPropertyStr(ctx, cons, "error", JS_NewCFunction(ctx, js_print, "error", 1));
    JS_SetPropertyStr(ctx, g, "console", cons);
    JSValue nav = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, nav, "userAgent", JS_NewString(ctx, "AlexOS/6.9 (QuickJS)"));
    JS_SetPropertyStr(ctx, g, "navigator", nav);
    JS_SetPropertyStr(ctx, g, "setTimeout", JS_NewCFunctionMagic(ctx, js_set_timer, "setTimeout", 2, JS_CFUNC_generic_magic, 0));
    JS_SetPropertyStr(ctx, g, "getComputedStyle", JS_NewCFunction(ctx, js_get_computed_style, "getComputedStyle", 1));   /* o175 */
    JS_SetPropertyStr(ctx, g, "setInterval", JS_NewCFunctionMagic(ctx, js_set_timer, "setInterval", 2, JS_CFUNC_generic_magic, 1));
    JS_SetPropertyStr(ctx, g, "clearTimeout", JS_NewCFunction(ctx, js_clear_timer, "clearTimeout", 1));
    JS_SetPropertyStr(ctx, g, "clearInterval", JS_NewCFunction(ctx, js_clear_timer, "clearInterval", 1));
    JS_SetPropertyStr(ctx, g, "window", JS_DupValue(ctx, g));
    JS_FreeValue(ctx, g);
    /* o151: stress phase 2 removed at close (see phase 1 note). */
}

/* B-1: crash the current page (watchdog / OOM / stack overflow).
   Tears down the page's async state (fetch/XHR/EventSource/WebSocket
   jobs are cancelled -- no zombie anet records), destroys the runtime
   (killing its timers/handlers), and renders the crash page. The
   address bar keeps the crashed URL; the next navigation builds a
   fresh runtime. Called with js_lock held (any thread); consumes
   js_crash_pending so the beat does not re-crash the next page. */
static void jsdom_crash_page(void) {
    int reason = js_crash_reason ? js_crash_reason : JS_CRASH_WATCHDOG;
    js_crash_pending = 0;
    js_crash_reason = 0;
    ajob_cancel_all();
    ws_close_all();
    es_close_all();
    sig_reg_clear_all();
    jsdom_reset();
    browser_show_crash_page(reason);
}

bool jsdom_crash_pending(void) { return js_crash_pending != 0; }

/* Run a script text; pump the promise job queue afterwards.
   Returns true on success (exceptions are reported to serial). */
bool jsdom_eval(const char *code, u32 len, const char *name) {
    JSContext *ctx = jsdom_context();
    if (!ctx) return false;
    /* QuickJS requires input[len] == '\0' (its lexer peeks the byte at
       the end); page slices point into the document, so copy those. */
    const char *src = code;
    char *copy = 0;
    if (code[len] != 0) {
        copy = (char *)malloc(len + 1);
        if (!copy) return false;
        memcpy(copy, code, len);
        copy[len] = 0;
        src = copy;
    }
    js_lock();
    js_wd_arm();
    JSValue v = JS_Eval(ctx, src, len, name, 0);
    serial_text("[L151] JS_Eval-done\r\n");
    if (copy) free(copy);
    bool ok = !JS_IsException(v);
    if (!ok) js_report_exception(ctx);
    JS_FreeValue(ctx, v);
    if (js_crash_tripped()) { jsdom_crash_page(); js_unlock(); return false; }
    pump_jobs();
    if (js_crash_tripped()) { jsdom_crash_page(); js_unlock(); return false; }
    js_unlock();
    return ok;
}

static const char *SMOKE_JS =
    "var a = 1 + 2 * 3;\n"
    "print(\"arith=\" + a);\n"
    "print(\"map=\" + [1,2,3].map(function(x){return x*x;}).join(\",\"));\n"
    "function fib(n){ return n < 2 ? n : fib(n-1) + fib(n-2); }\n"
    "print(\"fib=\" + fib(15));\n"
    "print(\"sin=\" + Math.sin(Math.PI/2));\n"
    "print(\"sqrt2=\" + Math.pow(2, 0.5).toFixed(6));\n"
    "print(\"re=\" + \"abc123def\".replace(/[0-9]+/, \"#\"));\n"
    "print(\"json=\" + JSON.stringify({a:1, b:[2,3]}));\n"
    "print(\"bigint=\" + (2n ** 64n).toString());\n"
    "print(\"date0=\" + new Date(0).toISOString().slice(0,10));\n"
    "var Cls = class { constructor(){ this.v = 41; } get(){ return this.v + 1; } };\n"
    "print(\"class=\" + new Cls().get());\n"
    "Promise.resolve(99).then(function(v){ print(\"promise=\" + v); });\n"
    "print(\"SMOKE-DONE\");\n";

void js_smoke(void) {
    serial_text("[JS] smoke start\r\n");
    u32 n = 0; while (SMOKE_JS[n]) n++;
    bool ok = jsdom_eval(SMOKE_JS, n, "smoke.js");
    serial_text(ok ? "[JS] smoke ok\r\n" : "[JS] smoke FAILED\r\n");
    jsdom_reset();
}
