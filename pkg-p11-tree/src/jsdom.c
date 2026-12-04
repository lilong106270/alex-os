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
extern int browser_vid_set_src(int elidx, const char *src);
extern int browser_vid_elidx_by_tag(int tag);
extern void browser_vid_note_ended(int tag);
extern void browser_vid_note_error(int tag);
extern void browser_vid_url(int elidx, char *out, int cap);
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
void js_lock(void){
 int me = sched_current_tid();
 for(;;){
  while(__sync_lock_test_and_set(&js_mtx_gate, 1)) { }
  if(js_mtx_owner == me){ js_mtx_depth++; __sync_lock_release(&js_mtx_gate); return; }
  if(js_mtx_owner == -1){ js_mtx_owner = me; js_mtx_depth = 1; __sync_lock_release(&js_mtx_gate); return; }
  if(js_mtx_owner != me && (sched_state_of(js_mtx_owner) == 0 || sched_state_of(js_mtx_owner) == 2)){ js_mtx_owner = me; js_mtx_depth = 1; __sync_lock_release(&js_mtx_gate); return; }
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

static JSRuntime *js_rt;
static JSContext *js_ctx;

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

static void js_report_exception(JSContext *ctx) {
    JSValue exc = JS_GetException(ctx);
    const char *s = JS_ToCString(ctx, exc);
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
static void ws_pump_settle(void);
static void vid_pump_settle(void);   /* o193: defined below (media settle) */
static void ws_close_all(void);
static int ajob_submit_fetch(JSContext *ctx, JSValue *resolving, const char *abs_url, bool is_post, const char *body_buf, u32 body_len);
static int ajob_submit_xhr(JSContext *ctx, JSValueConst xhr_obj, const char *body_buf, u32 body_len);
static int ajob_submit_fetch_mp(JSContext *ctx, JSValue *resolving, const char *abs_url, bool is_post, void *mp);
static int ajob_submit_xhr_mp(JSContext *ctx, JSValueConst xhr_obj, void *mp);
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
        JSValue cb = timers[i].cb;
        bool oneshot = timers[i].interval == 0;
        if (oneshot) { timers[i].active = false; timers[i].cb = JS_UNDEFINED; }
        else timers[i].due = now + timers[i].interval;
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
        if (oneshot) JS_FreeValue(js_ctx, cb);
        pump_jobs();
    }
    pump_jobs();
    ajob_pump_settle();   /* o182: resolve/reject async fetch promises, fire XHR progress */
    ws_pump_settle();   /* o184: fire WebSocket open/message/error/close */
    vid_pump_settle();  /* o193: fire media play/pause/ended/error */
    pump_jobs();   /* o182: run the .then/.catch jobs the settle just queued (run1/A2: without this they strand -- the beat guard sees nothing pending afterwards) */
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
typedef struct { char id[48]; int gen; int idx; JSValue fn; u8 kind; u8 evtype; bool used; } handler_t;
#define MAXHANDLERS 32
static handler_t handlers[MAXHANDLERS];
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
 * duration is NaN until the finite stream ends. Seek is not
 * supported: currentTime = 0 restarts the stream, any other value
 * throws RangeError. play()/pause() on a non-video throw TypeError. */
static bool el_med_resolve(JSValueConst this_val, int *idx_out) {
    int idx = el_resolve(el_this(this_val));
    if (idx < 0) return false;
    char tb[14] = "";
    browser_el_info(idx, tb, 14, 0, 0, 0, 0, 0, 0);
    if (!(tb[0] == 'v' && tb[1] == 'i' && tb[2] == 'd' && tb[3] == 'e' && tb[4] == 'o' && !tb[5])) return false;
    if (idx_out) *idx_out = idx;
    return true;
}
static JSValue el_med_nan(JSContext *ctx) {
    double z = 0.0; double n = z / z;   /* NaN without math.h */
    return JS_NewFloat64(ctx, n);
}
static JSValue el_med_get_paused(JSContext *ctx, JSValueConst this_val) {
    int idx; bool paused = true;
    if (el_med_resolve(this_val, &idx)) browser_vid_get(idx, 0, &paused, 0, 0, 0, 0, 0, 0, 0);
    return JS_NewBool(ctx, paused);
}
static JSValue el_med_get_ended(JSContext *ctx, JSValueConst this_val) {
    int idx; bool ended = false;
    if (el_med_resolve(this_val, &idx)) browser_vid_get(idx, 0, 0, &ended, 0, 0, 0, 0, 0, 0);
    return JS_NewBool(ctx, ended);
}
static JSValue el_med_get_ct(JSContext *ctx, JSValueConst this_val) {
    int idx; u32 seq = 0;
    if (el_med_resolve(this_val, &idx)) browser_vid_get(idx, 0, 0, 0, 0, &seq, 0, 0, 0, 0);
    return JS_NewFloat64(ctx, (double)seq);
}
static JSValue el_med_set_ct(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    int idx;
    if (!el_med_resolve(this_val, &idx)) return JS_ThrowTypeError(ctx, "currentTime is only available on <video>");
    double d = 0;
    JS_ToFloat64(ctx, &d, v);
    if (d == 0.0) { browser_vid_replay(idx); return JS_UNDEFINED; }
    return JS_ThrowRangeError(ctx, "seek is not supported in this build (only currentTime = 0 replays)");
}
static JSValue el_med_get_dur(JSContext *ctx, JSValueConst this_val) {
    int idx; bool ended = false; u32 seq = 0;
    if (!el_med_resolve(this_val, &idx)) return el_med_nan(ctx);
    browser_vid_get(idx, 0, 0, &ended, 0, &seq, 0, 0, 0, 0);
    if (!ended) return el_med_nan(ctx);
    return JS_NewFloat64(ctx, (double)seq);
}
static JSValue el_med_get_rs(JSContext *ctx, JSValueConst this_val) {
    int idx; int tag = -1; bool ended = false; bool hf = false; u32 seq = 0;
    if (!el_med_resolve(this_val, &idx)) return JS_NewInt32(ctx, 0);
    browser_vid_get(idx, &tag, 0, &ended, 0, &seq, &hf, 0, 0, 0);
    if (ended || seq >= 2) return JS_NewInt32(ctx, 4);
    if (hf) return JS_NewInt32(ctx, 2);
    if (tag >= 0) return JS_NewInt32(ctx, 1);
    return JS_NewInt32(ctx, 0);
}
static JSValue el_med_get_vw(JSContext *ctx, JSValueConst this_val) {
    int idx; int vw = 0;
    if (el_med_resolve(this_val, &idx)) browser_vid_get(idx, 0, 0, 0, 0, 0, 0, &vw, 0, 0);
    return JS_NewInt32(ctx, vw);
}
static JSValue el_med_get_vh(JSContext *ctx, JSValueConst this_val) {
    int idx; int vh = 0;
    if (el_med_resolve(this_val, &idx)) browser_vid_get(idx, 0, 0, 0, 0, 0, 0, 0, &vh, 0);
    return JS_NewInt32(ctx, vh);
}
static JSValue el_med_get_src(JSContext *ctx, JSValueConst this_val) {
    int idx; char url[512] = "";
    if (!el_med_resolve(this_val, &idx)) return JS_NewString(ctx, "");
    browser_vid_url(idx, url, 512);
    return JS_NewString(ctx, url);
}
static JSValue el_med_set_src(JSContext *ctx, JSValueConst this_val, JSValueConst v) {
    int idx;
    if (!el_med_resolve(this_val, &idx)) return JS_ThrowTypeError(ctx, "src is only available on <video>");
    const char *s = JS_ToCString(ctx, v);
    if (!s) return JS_EXCEPTION;
    int rc = browser_vid_set_src(idx, s);
    JS_FreeCString(ctx, s);
    if (rc < 0) return JS_ThrowTypeError(ctx, "video: src load failed");
    return JS_UNDEFINED;
}
static JSValue el_med_get_controls(JSContext *ctx, JSValueConst this_val) {
    int idx; bool ctl = false;
    if (el_med_resolve(this_val, &idx)) browser_vid_get(idx, 0, 0, 0, 0, 0, 0, 0, 0, &ctl);
    return JS_NewBool(ctx, ctl);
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
    int idx;
    if (!el_med_resolve(this_val, &idx)) return JS_ThrowTypeError(ctx, "play() is only available on <video>");
    browser_vid_play(idx);
    return JS_UNDEFINED;
}
static JSValue el_med_pause(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    int idx;
    if (!el_med_resolve(this_val, &idx)) return JS_ThrowTypeError(ctx, "pause() is only available on <video>");
    browser_vid_pause(idx);
    return JS_UNDEFINED;
}

static JSValue el_click(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)ctx; (void)argc; (void)argv;
    int idx = el_resolve(el_this(this_val));
    if (idx >= 0) {
        int vi;   /* o193: el.click() on a video toggles like a native click */
        if (el_med_resolve(this_val, &vi)) browser_vid_toggle(idx);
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
static const JSCFunctionListEntry doc_funcs[] = {
    JS_CFUNC_DEF("getElementById", 1, doc_get_by_id),
    JS_CFUNC_DEF("querySelector", 1, doc_qs),
    JS_CFUNC_DEF("querySelectorAll", 1, doc_qsa),
    JS_CGETSET_DEF("title", doc_get_title, doc_set_title),
    JS_CGETSET_DEF("body", doc_get_body, el_noop_set),
    JS_CGETSET_DEF("documentElement", doc_get_docel, el_noop_set),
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
    for (int i = 0; i < MAXHANDLERS; i++) {
        if (!handlers[i].used) continue;
        if (handler_resolve(&handlers[i]) != idx) continue;
        if (!((handlers[i].kind == 0 && handlers[i].evtype == 0) || handlers[i].kind == 1)) continue;
        JSValue r = JS_Call(js_ctx, handlers[i].fn, el, 1, &ev);
        if (JS_IsException(r)) js_report_exception(js_ctx);
        JS_FreeValue(js_ctx, r);
    }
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
    static const char *names[5] = { "click", "play", "pause", "ended", "error" };
    JSValue el = js_el_obj(idx);
    JSValue ev = JS_NewObject(js_ctx);
    JS_SetPropertyStr(js_ctx, ev, "type", JS_NewString(js_ctx, names[evtype]));
    JS_SetPropertyStr(js_ctx, ev, "target", JS_DupValue(js_ctx, el));
    for (int i = 0; i < MAXHANDLERS; i++) {
        if (!handlers[i].used) continue;
        if (handler_resolve(&handlers[i]) != idx) continue;
        if (!((handlers[i].kind == 0 && handlers[i].evtype == evtype) ||
              (handlers[i].kind == 1 + evtype))) continue;
        JSValue r = JS_Call(js_ctx, handlers[i].fn, el, 1, &ev);
        if (JS_IsException(r)) js_report_exception(js_ctx);
        JS_FreeValue(js_ctx, r);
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
}

/* ---------------- runtime lifecycle ---------------- */
JSContext *jsdom_context(void) {
    if (js_ctx) return js_ctx;
    js_rt = JS_NewRuntime();
    if (!js_rt) { serial_text("[JS] runtime alloc failed\r\n"); return 0; }
    JS_SetMemoryLimit(js_rt, 64u * 1024u * 1024u);
    JS_SetMaxStackSize(js_rt, 96u * 1024u); /* o151: coherent with the physical thread stack (192 KiB). The original 256 KiB budget never fired on a 32 KiB stack: the interpreter ran off the bottom and corrupted the adjacent PMM frame. */
    js_ctx = JS_NewContext(js_rt);
    if (!js_ctx) { serial_text("[JS] context alloc failed\r\n"); JS_FreeRuntime(js_rt); js_rt = 0; return 0; }
    JSValue g = JS_GetGlobalObject(js_ctx);
    JS_SetPropertyStr(js_ctx, g, "print", JS_NewCFunction(js_ctx, js_print, "print", 1));
    JS_FreeValue(js_ctx, g);
    return js_ctx;
}

void jsdom_reset(void) {
    if (js_ctx) {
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
typedef struct { char *body; u32 len; int status; } resp_t;
static JSClassID resp_class_id;
static void resp_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    resp_t *r = (resp_t *)JS_GetOpaque(val, resp_class_id);
    if (r) { if (r->body) free(r->body); free(r); }
}
static JSValue resp_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    resp_t *r = (resp_t *)JS_GetOpaque(this_val, resp_class_id);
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
static const JSCFunctionListEntry resp_proto_funcs[] = {
    JS_CFUNC_DEF("text", 0, resp_text),
    JS_CFUNC_DEF("json", 0, resp_json),
};
#define FETCH_CAP (512u * 1024u)
typedef struct { char *buf; u32 len; u32 cap; } fetch_body_t;
static bool fetch_sink(void *c, const u8 *data, u32 n) {
    fetch_body_t *f = (fetch_body_t *)c;
    if (f->len + n > f->cap) return false;
    memcpy(f->buf + f->len, data, n);
    f->len += n;
    return true;
}
static bool fetch_is_redirect(int st) { return st == 301 || st == 302 || st == 303 || st == 307 || st == 308; }
/* o182: fetch_reject never frees resolving -- the caller owns those
   values (js_fetch frees the originals directly; the settle path
   frees the table's copies via ajob_free_slot). Freeing here used to
   double-free in both paths (run2 guest freeze, 5th A2 fetch). */
static JSValue fetch_reject(JSContext *ctx, JSValue *resolving, const char *msg) {
    JSValue err = JS_NewError(ctx);
    JS_SetPropertyStr(ctx, err, "message", JS_NewString(ctx, msg));
    JSValue ret = JS_Call(ctx, resolving[1], JS_UNDEFINED, 1, &err);
    JS_FreeValue(ctx, ret);
    JS_FreeValue(ctx, err);
    return JS_UNDEFINED; /* caller returns the promise, not this */
}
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
    /* options: {method, body} */
    char method[16]; ls_copy(method, "GET", 16);
    char body_buf[2048]; body_buf[0] = 0; u32 body_len = 0;
    void *mp = 0;   /* o186: FormData body, built by fd_to_mp */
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
    }
    bool is_post = (method[0] == 'P' || method[0] == 'p') && (method[1] == 'O' || method[1] == 'o') && (method[2] == 'S' || method[2] == 's') && (method[3] == 'T' || method[3] == 't') && method[4] == 0;
    /* o182: true async — enqueue and return at once; the promise
       settles from jsdom_pump (redirects re-submit from the settle
       path, same <=5 hop cap as the old synchronous loop). */
    int arc = mp ? ajob_submit_fetch_mp(ctx, resolving, abs_url, is_post, mp)
                 : ajob_submit_fetch(ctx, resolving, abs_url, is_post, body_buf, body_len);
    if (arc != 0) {
        fetch_reject(ctx, resolving, (arc == -1 || arc == -2) ? "fetch: too many requests" : "fetch: network error");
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
} xhr_t;
static JSClassID xhr_class_id;
static void xhr_finalizer(JSRuntime *rt, JSValue val) {
    (void)rt;
    xhr_t *x = (xhr_t *)JS_GetOpaque(val, xhr_class_id);
    if (x) {
        if (x->atag >= 0) net_async_abort_tag(x->atag);   /* o182: cannot normally happen (the job table holds a DupValue), defensive only */
        if (x->resp) free(x->resp);
        if (x->has_cb) JS_FreeValueRT(rt, x->onreadystatechange);
        free(x);
    }
}
static xhr_t *xhr_this(JSValueConst this_val) { return (xhr_t *)JS_GetOpaque(this_val, xhr_class_id); }
static void xhr_fire(JSContext *ctx, xhr_t *x) {
    if (!x->has_cb) return;
    JSValue r = JS_Call(ctx, x->onreadystatechange, JS_UNDEFINED, 0, 0);
    if (JS_IsException(r)) js_report_exception(ctx);
    JS_FreeValue(ctx, r);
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
    if (f->len + n > f->cap) return false;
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
        int arc = mp ? ajob_submit_xhr_mp(ctx, this_val, mp)
                     : ajob_submit_xhr(ctx, this_val, body_buf, body_len);
        if (arc != 0) { x->status = 0; x->readyState = 4; xhr_fire(ctx, x); }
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
        body_len = 0;
        if (mp) { net_mp_free(mp); mp = 0; hdrs = x->headers[0] ? x->headers : 0; }
        ls_copy(x->method, "GET", 16);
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
    return JS_NewStringLen(ctx, x->resp, x->resp_len);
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
    JS_CGETSET_DEF("response", xhr_get_resptext, el_noop_set),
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
static bool url_parse(const char *abs, url_t *u) {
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
    if (!url_parse(abs, t)) { free(t); return JS_ThrowTypeError(ctx, "URL: invalid URL"); }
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
   pump_jobs). Binary messages arrive as JS strings (same口径 as XHR
   responseText); test payloads stay in 0x01..0x7F so QuickJS UTF-8
   normalization cannot change them. wss:// is o188's range: the
   constructor throws for anything but ws://.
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
    JSValue onopen, onmessage, onerror, onclose;
    struct { int type; JSValue fn; } listeners[8];
} ws_t;
static JSValue ws_obj_tab[WS_MAX];
static u32 ws_gen;      /* bumped by ws_close_all; settle breaks if it moves */
static u32 ws_js_magic;
#define WS_JS_MAGIC 0x57314F34u  /* "W1O4" */
static JSClassID ws_class_id;

/* .bss is not guaranteed zeroed on this boot chain: the table must
   be explicitly initialized before any JS_IsUndefined read. */
static void ws_js_ensure(void) {
    if (ws_js_magic == WS_JS_MAGIC) return;
    for (int i = 0; i < WS_MAX; i++) ws_obj_tab[i] = JS_UNDEFINED;
    ws_gen = 0;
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
    int tag = -1;
    for (int i = 0; i < WS_MAX; i++) {
        if (!JS_IsUndefined(ws_obj_tab[i])) continue;
        if (net_ws_submit(abs_url, i) == 0) { tag = i; break; }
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
    JSValue cb = JS_UNDEFINED;
    switch (type) {
        case WS_L_OPEN: cb = w->onopen; break;
        case WS_L_MSG: cb = w->onmessage; break;
        case WS_L_ERR: cb = w->onerror; break;
        case WS_L_CLOSE: cb = w->onclose; break;
    }
    if (JS_IsFunction(ctx, cb)) {
        JSValue r = JS_Call(ctx, cb, obj, 1, &ev);
        if (JS_IsException(r)) js_report_exception(ctx);
        JS_FreeValue(ctx, r);
    }
    for (int i = 0; i < 8; i++) {
        if (w->listeners[i].type == type && JS_IsFunction(ctx, w->listeners[i].fn)) {
            JSValue r = JS_Call(ctx, w->listeners[i].fn, obj, 1, &ev);
            if (JS_IsException(r)) js_report_exception(ctx);
            JS_FreeValue(ctx, r);
        }
    }
    JS_FreeValue(ctx, ev);
    pump_jobs();
}

static JSValue ws_send_impl(JSContext *ctx, ws_t *w, const char *s, size_t len, int opcode) {
    if (!w) return JS_UNDEFINED;
    if (w->readyState != 1) return JS_ThrowTypeError(ctx, "WebSocket: not open");
    if (len > 131072) return JS_ThrowTypeError(ctx, "WebSocket: message too large");
    int rc = net_ws_send(w->tag, (const u8 *)s, (u32)len, opcode);
    if (rc != 0) return JS_ThrowTypeError(ctx, "WebSocket: send failed");
    return JS_UNDEFINED;
}

static JSValue ws_send(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    ws_t *w = ws_this(this_val);
    if (!w || argc < 1) return JS_UNDEFINED;
    if (!JS_IsString(argv[0])) return JS_ThrowTypeError(ctx, "WebSocket: send() takes a string in this build");
    size_t len = 0;
    const char *s = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!s) return JS_EXCEPTION;
    JSValue r = ws_send_impl(ctx, w, s, len, WS_OP_TEXT);
    JS_FreeCString(ctx, s);
    return r;
}

/* Provisional binary send (string payload, binary opcode) until Blob /
   ArrayBuffer support lands (o189). The server echoes with the same
   opcode it received, so the round trip proves the binary path. */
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
            JSValue ev = ws_ev_simple(js_ctx, "open");
            ws_fire(js_ctx, obj, w, WS_L_OPEN, ev);
        } else if (type == WS_EV_MSG) {
            JSValue ev = JS_NewObject(js_ctx);
            JS_SetPropertyStr(js_ctx, ev, "type", JS_NewString(js_ctx, "message"));
            JS_SetPropertyStr(js_ctx, ev, "data", JS_NewStringLen(js_ctx, (const char *)data, len));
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
    char method[16];        /* XHR only */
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
    for (int i = 0; i < MAXAJOB; i++) if (!ajobs[i].used) { ajobs[i].used = true; return i; }
    return -1;
}
static void ajob_free_slot(int i) {
    if (i < 0 || i >= MAXAJOB) return;
    ajob_t *a = &ajobs[i];
    if (!a->used) return;
    if (a->ab.buf) { free(a->ab.buf); a->ab.buf = 0; }
    if (a->mp) { net_mp_free(a->mp); a->mp = 0; }
    if (a->is_xhr) JS_FreeValue(js_ctx, a->xhr_obj);
    else { JS_FreeValue(js_ctx, a->resolving[0]); JS_FreeValue(js_ctx, a->resolving[1]); }
    memset(a, 0, sizeof(*a));
}

static int ajob_submit_fetch(JSContext *ctx, JSValue *resolving, const char *abs_url, bool is_post, const char *body_buf, u32 body_len) {
    int i = ajob_alloc();
    if (i < 0) return -1;
    ajob_t *a = &ajobs[i];
    a->is_xhr = false;
    a->hop = 0;
    a->is_post = is_post;
    ls_copy(a->url, abs_url, 2048);
    if (body_len > 2048) body_len = 2048;
    if (body_buf && body_len) { memcpy(a->body, body_buf, body_len); a->body_len = body_len; }
    a->ab.buf = (char *)malloc(FETCH_CAP + 1);
    a->ab.len = 0; a->ab.cap = FETCH_CAP;
    if (!a->ab.buf) { ajob_free_slot(i); return -1; }
    a->resolving[0] = JS_DupValue(ctx, resolving[0]);
    a->resolving[1] = JS_DupValue(ctx, resolving[1]);
    int rc = net_async_submit(a->url, a->is_post ? "POST" : "GET",
                              a->body_len ? a->body : 0, a->body_len,
                              0, fetch_sink, &a->ab, i);
    if (rc != 0) { ajob_free_slot(i); return rc; }
    return 0;
}

/* o186: multipart fetch submit. Consumes mp on every path. */
static int ajob_submit_fetch_mp(JSContext *ctx, JSValue *resolving, const char *abs_url, bool is_post, void *mp) {
    int i = ajob_alloc();
    if (i < 0) { net_mp_free(mp); return -1; }
    ajob_t *a = &ajobs[i];
    a->is_xhr = false;
    a->hop = 0;
    a->is_post = is_post;
    ls_copy(a->url, abs_url, 2048);
    a->ab.buf = (char *)malloc(FETCH_CAP + 1);
    a->ab.len = 0; a->ab.cap = FETCH_CAP;
    if (!a->ab.buf) { net_mp_free(mp); ajob_free_slot(i); return -1; }
    a->resolving[0] = JS_DupValue(ctx, resolving[0]);
    a->resolving[1] = JS_DupValue(ctx, resolving[1]);
    a->mp = mp;
    int rc = net_async_submit_mp(a->url, a->is_post ? "POST" : "GET", a->mp,
                                 0, fetch_sink, &a->ab, i);
    if (rc != 0) { ajob_free_slot(i); return rc; }
    a->mp = 0;   /* engine owns it now */
    return 0;
}

static int ajob_submit_xhr(JSContext *ctx, JSValueConst xhr_obj, const char *body_buf, u32 body_len) {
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
    a->ab.buf = (char *)malloc(XHR_CAP + 1);
    a->ab.len = 0; a->ab.cap = XHR_CAP;
    if (!a->ab.buf) { ajob_free_slot(i); return -1; }
    a->xhr_obj = JS_DupValue(ctx, xhr_obj);
    int rc = net_async_submit(a->url, a->method,
                              a->body_len ? a->body : 0, a->body_len,
                              a->headers[0] ? a->headers : 0,
                              xhr_sink, &a->ab, i);
    if (rc != 0) { ajob_free_slot(i); return rc; }
    x->atag = i;
    return 0;
}

/* o186: multipart XHR submit. Consumes mp on every path. User-set
   Content-Type headers are dropped here (see xhr_headers_no_ct): the
   engine emits its own multipart Content-Type with the boundary. */
static int ajob_submit_xhr_mp(JSContext *ctx, JSValueConst xhr_obj, void *mp) {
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
    a->ab.buf = (char *)malloc(XHR_CAP + 1);
    a->ab.len = 0; a->ab.cap = XHR_CAP;
    if (!a->ab.buf) { net_mp_free(mp); ajob_free_slot(i); return -1; }
    a->xhr_obj = JS_DupValue(ctx, xhr_obj);
    a->mp = mp;
    int rc = net_async_submit_mp(a->url, a->method, a->mp,
                                 a->headers[0] ? a->headers : 0,
                                 xhr_sink, &a->ab, i);
    if (rc != 0) { ajob_free_slot(i); return rc; }
    a->mp = 0;   /* engine owns it now */
    x->atag = i;
    return 0;
}

/* Settle one completed engine record. allow_redirect=false is the
   navigation-cancel path: redirects settle as the (successful) 3xx
   response instead of re-submitting, so the drain always terminates. */
static void ajob_settle_one(int tag, int status, long delivered, int fail, const char *location, bool allow_redirect, const char *headers) {
    (void)delivered;   /* body length comes from the sink accumulator */
    if (tag < 0 || tag >= MAXAJOB) return;
    ajob_t *a = &ajobs[tag];
    if (!a->used) return;
    JSContext *ctx = js_ctx;
    if (allow_redirect && !fail && fetch_is_redirect(status) && location && location[0] && a->hop < 5) {
        char nxt[512];
        browser_resolve(location, nxt, 512);
        ls_copy(a->url, nxt, 2048);
        a->hop++;
        a->ab.len = 0;
        a->body_len = 0;
        if (a->is_xhr) ls_copy(a->method, "GET", 16);
        else a->is_post = false;
        int rc = net_async_submit(a->url, a->is_xhr ? a->method : (a->is_post ? "POST" : "GET"),
                                  0, 0,
                                  a->is_xhr && a->headers[0] ? a->headers : 0,
                                  a->is_xhr ? xhr_sink : fetch_sink, &a->ab, tag);
        if (rc == 0) return;   /* still outstanding on the same tag */
        fail = 1;   /* re-submit failed (queue full): settle as failure */
    }
    if (!a->is_xhr) {
        if (fail || status == 0) {
            fetch_reject(ctx, a->resolving, "fetch: network error");
            ajob_free_slot(tag);
            return;
        }
        a->ab.buf[a->ab.len] = 0;
        resp_t *r = (resp_t *)malloc(sizeof(resp_t));
        if (!r) { fetch_reject(ctx, a->resolving, "fetch: out of memory"); ajob_free_slot(tag); return; }
        r->body = a->ab.buf; r->len = a->ab.len; r->status = status;
        a->ab.buf = 0;   /* ownership moves to the Response */
        JSValue obj = JS_NewObjectClass(ctx, resp_class_id);
        JS_SetOpaque(obj, r);
        JS_SetPropertyStr(ctx, obj, "status", JS_NewInt32(ctx, status));
        JS_SetPropertyStr(ctx, obj, "ok", JS_NewBool(ctx, status >= 200 && status < 300));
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
        a->ab.buf[a->ab.len] = 0;
        x->resp = a->ab.buf; x->resp_len = a->ab.len;
        a->ab.buf = 0;   /* ownership moves to the XHR object */
        x->status = status;
    } else {
        x->status = 0;
    }
    /* o189: response headers ride along with the settle (empty on
       failure / cache-hit-without-drain). */
    if (headers) ls_copy(x->resp_headers, headers, sizeof(x->resp_headers));
    else x->resp_headers[0] = 0;
    x->readyState = 4;
    if (x->atag == tag) x->atag = -1;   /* a re-send inside xhr_fire owns the tag now */
    xhr_fire(ctx, x);
    ajob_free_slot(tag);
}

static void ajob_pump_settle(void) {
    if (ajob_magic != AJOB_MAGIC) return;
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
    /* Completions. take_done hands them out one at a time; a settle
       may re-submit a redirect on the same tag (stays outstanding). */
    for (;;) {
        int tag = -1, status = 0, fail = 0; long dlv = 0;
        char loc[256]; loc[0] = 0; char hdrs[1024]; hdrs[0] = 0;
        if (!net_async_take_done(&tag, &status, &dlv, &fail, loc, 256, hdrs, 1024)) break;
        ajob_settle_one(tag, status, dlv, fail, loc, true, hdrs);
    }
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
    /* o151: isolation stress phases removed at close (they exonerated bare QuickJS; the fault was kernel stack overflow). */
    jsdom_reset();
    serial_text("[L151] reset-done\r\n");
    js_rt = JS_NewRuntime();
    if (!js_rt) { serial_text("[JS] runtime alloc failed\r\n"); return; }
    serial_text("[L151] rt="); serial_hex64((u64)(uptr)js_rt); serial_text("\r\n");
    serial_text("[STK] hwm tid1="); serial_hex64(sched_stack_hwm(1));
    serial_text(" tid2="); serial_hex64(sched_stack_hwm(2));
    serial_text(" tid3="); serial_hex64(sched_stack_hwm(3)); serial_text("\r\n");
    JS_SetMemoryLimit(js_rt, 64u * 1024u * 1024u);
    JS_SetMaxStackSize(js_rt, 96u * 1024u); /* o151: coherent with the physical thread stack (192 KiB). The original 256 KiB budget never fired on a 32 KiB stack: the interpreter ran off the bottom and corrupted the adjacent PMM frame. */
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
    JS_NewClassID(&style_class_id);
    JSClassDef st_def; memset(&st_def, 0, sizeof(st_def));
    st_def.class_name = "AlexStyle"; st_def.finalizer = style_finalizer;
    JS_NewClass(js_rt, style_class_id, &st_def);
    JSValue st_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, st_proto, style_proto_funcs, (int)(sizeof(style_proto_funcs) / sizeof(style_proto_funcs[0])));
    JS_SetClassProto(ctx, style_class_id, st_proto);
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
    JS_SetPropertyStr(ctx, g, "XMLHttpRequest", JS_NewCFunction2(ctx, js_xhr_ctor, "XMLHttpRequest", 0, JS_CFUNC_constructor, 0));
    JS_SetPropertyStr(ctx, g, "WebSocket", JS_NewCFunction2(ctx, js_ws_ctor, "WebSocket", 1, JS_CFUNC_constructor, 0));
    JS_SetPropertyStr(ctx, g, "URL", JS_NewCFunction2(ctx, js_url_ctor, "URL", 2, JS_CFUNC_constructor, 0));
    JS_SetPropertyStr(ctx, g, "URLSearchParams", JS_NewCFunction2(ctx, js_usp_ctor, "URLSearchParams", 1, JS_CFUNC_constructor, 0));
    JSValue idb = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, idb, idb_funcs, (int)(sizeof(idb_funcs) / sizeof(idb_funcs[0])));
    JS_SetPropertyStr(ctx, g, "indexedDB", idb);   /* o185 */
    JS_SetPropertyStr(ctx, g, "Blob", JS_NewCFunction2(ctx, js_blob_ctor, "Blob", 2, JS_CFUNC_constructor, 0));
    JS_SetPropertyStr(ctx, g, "File", JS_NewCFunction2(ctx, js_file_ctor, "File", 2, JS_CFUNC_constructor, 0));
    JS_SetPropertyStr(ctx, g, "FormData", JS_NewCFunction2(ctx, js_fd_ctor, "FormData", 0, JS_CFUNC_constructor, 0));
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
    JSValue v = JS_Eval(ctx, src, len, name, 0);
    serial_text("[L151] JS_Eval-done\r\n");
    if (copy) free(copy);
    bool ok = !JS_IsException(v);
    if (!ok) js_report_exception(ctx);
    JS_FreeValue(ctx, v);
    pump_jobs();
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
