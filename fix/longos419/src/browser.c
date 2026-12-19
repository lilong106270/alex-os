/* browser.c - the Alex OS web browser: a WM built-in app.
   O41-1: real pages (512 KiB buffer, streaming HTTP, redirects),
   UTF-8 / GBK / Big5 decoding, full entities, width-aware wrap.
   O41-2: CSS subset (cascade over tag/.class/#id + inline style:
   color, background, font-weight, font-size->fspx (o175: continuous px via fontm), text-align,
   display:none, margins) and images (PNG/GIF/JPEG via img.c,
   fetched and decoded inline, drawn as pixel lines). */
#include "types.h"
#include "net.h"
#include "hsts.h"  /* o213: HSTS hop-top upgrade */
#include "fs.h"
#include "serial.h"
#include "keycode.h"
#include "gbk_table.h"
#include "big5_table.h"
#include "font.h"
#include "fontm.h"   /* o175: font metrics abstraction */
#include "memory.h"  /* o179: kmalloc for web-font face buffers */
#include "img.h"
#include "wav.h"   /* o194: WAV/PCM parse + expand */
#include "audio.h" /* o194: PCM stream interface */
#include "sched.h"
#include "sbx_ipc.h"   /* sandbox IPC protocol (step 2) */
#include "sbx_chan.h"  /* sandbox IPC loopback transport (step 2) */
#include "sbx_lx_host.h" /* step 3: LX renderer session */
#include "rtc.h"    /* o197: rtc_epoch_now for history timestamps */
#include "browser_rend.h"
#include "urlutil.h" /* Stage 5: DOC cookie origin parse */
#include "browser_util.h"
#include "ime_service.h"   /* D2: system IME in address/find/form fields */

extern void console_text(u64, u64, const char *, u32);
extern void console_fill_rect(u64, u64, u64, u64, u32);
extern void console_put_pixel(u64, u64, u32);
extern void console_blend_pixel(u64, u64, u32, int);   /* o176: AA glyph pixel */
extern u32 console_bg(void);
extern const unsigned char *console_cjk_glyph(unsigned int);
void wm_redraw(void);
void virtio_gpu_flush(void);   /* GPU accel (B): present-thread flush */
int desktop_browser_topmost(void);  /* GPU accel (B): browser is topmost */
void desktop_render_toasts(void);   /* GPU accel (B): redraw toasts over fresh content */


static char page[PAGE_CAP];
static u32 pagelen;
static char cur_url[2048] = "about:start";
/* B-1: set by browser_show_crash_page; cleared by browser_load_inner
   at the next navigation. Reason codes match jsdom.c (1 watchdog,
   2 OOM, 3 stack overflow). */
static char status[96] = "Ready";

/* ---- sandbox IPC renderer state (step 2) ----
 * The renderer thread owns layout()/DOM/sbx_page[]/jsdom state; the
 * host owns page[]/pagelen (build/fetch buffer) and never touches
 * these. sbx_*_sh shadows are host-written (PRESENT receipt). */
static int sbx_find_total_sh, sbx_find_idx_sh;

/* host-side shadows + plumbing (stage 3): updated only by the R->H
 * drain (beat thread); the host never reads renderer state directly.
 * sbx_title_sh = last NAV_DONE/CRASH title; sbx_host_crashed = crash
 * shadow; sbx_scroll_sh = last PRESENT scroll_lines. */
static char sbx_title_sh[128];
static int sbx_host_crashed;
/* Step 4: per-site LX sessions (sbx_lx_host.h). sbx_lx_enabled = the
   LX transport won at startup (warm pool spawned); loopback mode
   leaves it 0. Each LX session has its own R->H decoder (a partial
   frame from one session must not be corrupted by another session's
   bytes). PRESENT log counters (降频: first frame, every 30th, or the
   first frame after a DOC). All are init'd in browser_ensure (.bss is
   not zeroed on this boot chain). */
static int sbx_lx_enabled;
/* H1-FIX1: pool refill request flag (beat thread sets, pool thread
   clears). Volatile: polled across threads, no lock needed for a
   single flag (a lost set just retries on the next 50-tick window). */
static volatile int lx_pool_want;
static u32 sbx_present_log_n;
static volatile int sbx_crash_redraw_pending;  /* GPU accel (B): crash-page redraw deferred to the beat */
static volatile int sbx_chrome_redraw_pending; /* small-gaps: NAV_DONE title landed on the present thread; the beat repaints the chrome */
static int sbx_present_log_arm;
static int sbx_scroll_sh;
static int sbx_host_view_x, sbx_host_view_y, sbx_host_view_w, sbx_host_view_h;
static int sbx_host_view_seen;
static u32 sbx_seq_hr;
static u8 sbx_host_tx_buf[SBX_MAX_PAYLOAD + 1024];
static u8 sbx_host_rx_buf[8192];
static u8 sbx_host_dec_buf[SBX_CMD_BUF_CAP + 1024];
static sbx_dec_t sbx_host_dec;
static u8 sbx_host_dec_lx_buf[SBX_LX_SESS_MAX][SBX_CMD_BUF_CAP + 1024];
static sbx_dec_t sbx_host_dec_lx[SBX_LX_SESS_MAX];
static u8 sbx_present_buf[2][SBX_PRESENT_HDR + SBX_CMD_BUF_CAP];
static u32 sbx_present_len[2];
static volatile int sbx_present_active;
static int sbx_present_have;
/* host send mutex: serialises H->R messages so the shell and beat
 * threads never interleave chunks in the ring. Same shape as js_lock
 * (gate + owner + depth + sleep on contention) but WITHOUT
 * owner-steal: a sender holds it only for one bounded ring_send, and
 * the renderer drains without it, so a sleeping holder always makes
 * progress. The renderer never takes it (R->H has a single producer). */
static volatile int sbx_send_gate;
static volatile int sbx_send_owner = -1;
static volatile int sbx_send_depth;


/* o178: bold is the bold LEVEL (0 plain, 1 = weight 500..699,
   2 = weight >= 700); fam/ital are the seg's own family/italic.
   A seg with fam != its line family or ital != its line italic
   is "own-draw": the base pass skips its range (patch D2). */
/* o153: form model. A form is opened by <form action method>, fields are
   collected from named <input> elements inside it; a submit <input>
   registers a clickable link (link_t.form) that triggers submission. */

/* o197: persistent history. Records are self-contained (url+title+time)
   so o199 can reuse the same struct for per-tab stacks: a tab owns a
   hist_rec_t stack, no global-table dependency. Only real navigations
   are recorded (http/https/file); about: pages are never pushed, so
   viewing about:history adds no record and cannot truncate the forward
   branch. hpos==hcount means the current page is not in the stack
   (the unrecorded about:start shown after a fresh open / restart). */
static hist_rec_t hist[HIST_MAX];
static int hpos = -1, hcount;
static u8 hist_scratch[12 + HIST_MAX * (u32)sizeof(hist_rec_t) + 32];
static int hist_loaded;
static u32 g_hist_magic;
/* o198: bookmarks. Same record shape as history (url+title+time) and
   the same webdata_save/load persistence (magic BKM1, /WEBDATA/BKM.DB,
   corrupt file falls back to empty). 64 entries; full table drops the
   oldest (same ring discipline as the cookie jar). Star button state
   is derived from bkm_find(cur_url) at render time, so it always
   follows the current page. */
static hist_rec_t bkm[BKM_MAX];
static int nbkm;
static u8 bkm_scratch[12 + BKM_MAX * (u32)sizeof(hist_rec_t) + 32];
static int bkm_loaded;
static u32 g_bkm_magic;
static void show_bookmarks_page(void); /* o198: defined below browser_load_inner */
static void bkm_del_action(const char *url); /* o198: about:bookmarks-del-<idx> */
static void show_history_page(void); /* o197: defined below browser_load_inner */
static void hist_clear(void); /* o197: defined with the history helpers */
static void hist_fill_title(int idx, const char *url); /* o203-F1: settle-time re-fill, defined with the history helpers */
static void sbx_host_send_doc(const char *url);
static void sbx_host_send_tick(void);
static void sbx_host_send_viewport(int vx, int vy, int vw, int vh);
static void sbx_host_send_click(int x, int y);
static void sbx_host_send_key(u8 code, u8 mods);
static void sbx_host_send_scroll(int delta);
static void sbx_host_send_scroll_page(int dir);
static void sbx_host_send_scroll_to(u32 line);
static void sbx_host_send_zoom(int pct);
static void sbx_replay_present(int x, int y, int w, int h);  /* GPU accel (B): defined below, used by the present helper */
static void sbx_host_send_find(int op, const char *query);
static void sbx_host_send_file_commit(int form, int field, const char *path);
static void sbx_host_find_close(void); /* stage 3: defined before browser_tick */
static void browser_load_post(const char *url, const char *body, u32 body_len);
static void browser_load_post_mp(const char *url, void *mp);
static void browser_download(const char *url, const char *suggested);
static void browser_edit_file(int fi, int fld, const char *path);
static void hist_save(void); /* o203-F1: defined with the history helpers */
static char editbuf[256];
static bool editing, edit_fresh, started;
static int edit_file_form = -1, edit_file_field = -1; /* o186: file-path edit target; -1 = address bar */
static char titlebuf[144];
/* o199: multi-tab core. Each tab owns its URL, title, history stack
   (o197 hist_rec_t, reused verbatim) and scroll position; the page
   body itself is NOT snapshotted -- switching reloads the page
   (honest reload semantics: form input, media progress and JS runtime
   state do not survive a switch). The global hist[]/hpos/hcount are a
   MIRROR of the active tab's stack, so o197's hist_push/hist_save/
   hist_load/show_history_page keep working unchanged; hist_save() is
   called on every switch/new/close so /WEBDATA/HIST.DB always mirrors
   the active tab. Media (vids[]/auds[]) and async transfer slots stay
   global/shared: layout() already closes all media on every page
   rebuild, and a transfer finishing after a switch settles into the
   currently loaded page. Cookies/localStorage/bookmarks are global by
   design. Explicit magic-cookie init: .bss is NOT zeroed on this
   boot chain. */
static tab_t tabs[TAB_MAX];
static int ntab, cur_tab;
/* o203-F2: scroll restore deferred to the async settle -- tab_switch sets
   these, browser_dl_settle re-applies them after layout(). -1 = none. */
static int tab_scroll_pending = -1;
static char tab_scroll_pending_url[512] = "";
static u32 g_tab_magic;
static void tab_state_ensure(void);
static void tab_save_cur(void);
static void tab_restore_cur(void);
static void tab_switch(int idx);
static int sbx_tab_live_activate(const char *url); /* o219: defined with the session helpers */
static void tab_new(void);
static void tab_close(int idx);
static void tab_label(int idx, char *dst, int cap);


/* ---------------- fetch ---------------- */
static u32 sink_off;
static bool page_sink(void *v, const u8 *data, u32 n) {
    (void)v;
    if (sink_off >= PAGE_CAP) return true;
    if (sink_off + n > PAGE_CAP) n = PAGE_CAP - sink_off;
    for (u32 i = 0; i < n; i++) page[sink_off + i] = (char)data[i];
    sink_off += n;
    return true;
}
/* o189: RFC 3986 section 5.2.4 dot-segment removal, in place on the
   path string (query/fragment already split off by the caller). */

/* o189: normalize the path part of a full URL in place (dot segments
   removed; fragment dropped). Query is preserved. */


/* o189: resolve a WebSocket URL against the current page. Absolute
   ws(s):// passes through; relative forms resolve against the page
   URL's path, then the scheme flips http->ws / https->wss. */
static bool fetch_once(const char *url, int *status, dl_result_t *dl, const char *force_name) {
    sink_off = 0;
    if (is_https(url)) {
        int n = net_https_get(url, (u8 *)page, PAGE_CAP);
        if (n < 0) return false;
        sink_off = (u32)n;
        *status = net_http_last_status();
        return true;
    }
    /* o210: h2c:// -- HTTP/2 prior-knowledge over cleartext TCP.
       GOAWAY downgrades once to http:// (same host/path); other
       failures are honest. Downloads over h2c are not in o210 scope.
       o210-fix2: dl != NULL does NOT mean "this is a download" --
       every navigation passes a dl_result_t for the caller to read
       active from (run2: the old `if (dl) return false` rejected all
       h2c navs before any byte moved). Only a forced download
       (force_name set, the <a download> path) is rejected here. */
    if (ci_n_eq(url, "h2c://")) {
        long n;
        if (force_name && force_name[0]) return false;
        n = net_h2c_get(url, (u8 *)page, PAGE_CAP);
        if (n == -2) {
            char http_url[2048];
            long got;
            serial_text("[BROWSE] h2c goaway, downgrade http\r\n");
            scopy(http_url, "http://", sizeof(http_url));
            scat(http_url, url + 6, sizeof(http_url));
            got = net_http_get_cb(http_url, page_sink, 0);
            *status = net_http_last_status();
            if (got < 0) return false;
            if (!got && *status == 0) return false;
            return true;
        }
        if (n < 0) return false;
        sink_off = (u32)n;
        *status = net_http_last_status();
        return true;
    }
    if (!ci_n_eq(url, "http://")) return false;
    /* o187: HTTPS downloads are not in this step (no drain hook in the
       TLS path); dl stays inert there and the page load proceeds. */
    long got = dl ? net_http_get_dl(url, page_sink, 0, dl, force_name)
                  : net_http_get_cb(url, page_sink, 0);
    *status = net_http_last_status();
    if (got < 0) return false;   /* o178hunt: transport failed or headers never arrived */
    if (!got && *status == 0) return false;
    return true;
}
static bool fetch_url(const char *url, int *final_status, dl_result_t *dl, const char *force_name) {
    char cur[2048]; scopy(cur, url, 2048);
    for (int hop = 0; hop < 7; hop++) {
        /* O213: HSTS — an http:// hop to a listed host upgrades to
         * https:// before the fetch (also applies to redirect targets:
         * the loop re-enters here with the resolved URL). */
        {
            char up[2048];
            if (hsts_upgrade_url(cur, up, sizeof(up))) scopy(cur, up, 2048);
        }
        int st = 0;
        bool ok = false;
        for (int attempt = 0; attempt < 3 && !ok; attempt++) {
            ok = fetch_once(cur, &st, dl, force_name);
            if (!ok) { serial_text("[BROWSE] fetch retry "); serial_hex32((u32)attempt); serial_text("\r\n"); }
        }
        if (!ok) return false;
        if (is_redirect(st) && net_http_last_location()[0]) {
            char nxt[512];
            resolve_url(cur, net_http_last_location(), nxt, 512);
            serial_text("[BROWSE] redirect "); serial_hex32((u32)st); serial_text(" -> "); serial_text(nxt); serial_text("\r\n");
            scopy(cur, nxt, 512);
            continue;
        }
        pagelen = sink_off;
        if (pagelen >= PAGE_CAP) pagelen = PAGE_CAP - 1;
        page[pagelen] = 0;
        scopy(cur_url, cur, 512);
        if (final_status) *final_status = st;
        serial_text("[BROWSE] status "); serial_hex32((u32)st); serial_text(" bytes="); serial_hex32(pagelen); serial_text("\r\n");
        return true;
    }
    return false;
}

/* ---------------- charset conversion ---------------- */

/* ---------------- CSS subset ---------------- */
/* o172: selectors are parsed once into compounds joined by
   combinators. A compound is a list of simple selectors (tag / class
   / id / attribute / structural pseudo-class); a complex selector is
   up to SEL_MAXCOMP compounds, matched right-to-left against the
   element's parse-time context chain (ancestors + previous siblings).
   Specificity: id 100 + class/attribute/pseudo-class 10 + tag 1,
   summed over the whole complex selector (:not() contributes its
   argument's specificity); the cascade walks rules in one global
   (specificity, source-order) sequence (rule_order). */
/* structural pseudo codes (dynamic pseudos never reach storage) */
/* matchable element data: one element, or one previous sibling */

/* ---------------- O41-3b: DOM registry, patches, scripts ----------------
 * layout() registers every element (tag/id/class/onclick/line span/text).
 * JS writes go into a patch table keyed by element id (or by layout
 * generation + index for id-less elements); layout applies patches as
 * it re-parses, so a patch + re-layout acts like a live DOM mutation. */
extern void jsdom_begin_page(void);
extern bool jsdom_eval(const char *code, u32 len, const char *name);
extern bool jsdom_crash_pending(void);   /* B-1 */
extern bool jsdom_on_click(int elidx);
extern bool jsdom_el_has_handler(int elidx);
extern void jsdom_pump(void);
extern bool jsdom_timers_pending(void);
extern bool jsdom_nav_peek(void);
extern bool jsdom_nav_pending(char *out, int cap);


/* o172: selector / var() / @media / @import accounting, declared
   early because the CSS machine below parse_color uses them; the
   layout epilogue prints them as one [SEL] line */
/* o168: parse a px length: digits with an optional "px" suffix.
   Rejects %, em/rem/vw units (o169), negatives and unitless decimals. */
/* ---------------- o169: CSS length machinery ----------------
 * Specs pack (unit << 28) | value-in-tenths into an int; -1 = unset.
 * Resolution bases (documented o169 policy):
 *   %   width/min/max-width/margin/padding (all sides): containing
 *       block content WIDTH (CSS 2.1 rule, vertical sides included);
 *       height/min/max-height: containing block height when definite,
 *       else the value behaves as auto / 0 for min / none for max.
 *   em  the element's own computed font-size, except inside font-size
 *       itself where it (and %) means the PARENT's font-size.
 *   rem the root element's computed font-size.
 *   vw  1% of the page viewport width = root content width (cols_w*8).
 *   vh  1% of a fixed 600px reference viewport height (layout does not
 *       know the window height; the UA default window is ~740px tall).
 *   pt  4/3 px (CSS absolute-unit ratio at 96dpi).
 * The font model (o175): font-size is a continuous px value carried
 * in fspx; glyph metrics go through fontm (bitmap backend: Latin 8px,
 * CJK 16px at 16px, nearest-neighbour scaled to the true px size),
 * and each line stores its own fspx (linefs). The legacy 1/2 scale
 * (px >= 22 ? 2 : 1) survives only as a fallback where a px size was
 * never resolved. fspx stays exact so em chains stay honest. */
/* o202: page zoom (TEXT zoom, not full-page zoom): only font sizes
   scale, boxes keep their width (cols_w) and reflow re-wraps.
   g_zoom is session state: navigation and tab switches re-resolve
   styles through style_resolve, so the zoom persists. Never persisted
   to disk, never in history/bookmarks. */
/* parse a CSS length token; on success returns true and sets *spec.
   Bare "0" is a valid length; other unitless numbers are not (except
   line-height, handled by its own caller). Negatives rejected. */
/* resolve a spec to px. cbw = containing block content width,
   cbh = containing block content height or -1 when indefinite.
   Vertical properties pass vert=1 (only swaps the % base).
   Returns -1 for an unset spec. */

/* o169: margin/padding shorthand: 1-4 length values with CSS
   replication into spec fields [top,right,bottom,left]. 'auto' is
   recorded through the side auto flags (horizontal margins only use
   them; vertical auto computes to 0, as in CSS). A token that does
   not parse leaves its side unset. */
/* o170: parse a unitless flex factor (grow/shrink) as x100 fixed
   point; -1 when the token is not a plain number. */
/* o170: the flex shorthand: none | auto | <grow> [<shrink>] [<basis>]
   | <basis>. A lone number means grow n / shrink 1 / basis 0%; a lone
   length means 1 1 <length> (CSS flex shorthand rules). */
/* o168: declarations with !important go to a second delta so the
   cascade can apply them in the right layer. Geometry properties are
   real px now (was: margins quantized to blank lines, padding-left /
   margin-left collapsed into an indent in columns). */

/* ---------------- o172: var() + deferred declarations ----------------
 * Declarations whose value contains var() cannot be typed at
 * stylesheet parse time (their meaning depends on the element), so
 * parse_decls diverts them into pd_raw / pd_rawi text buffers while
 * css_parse_block runs (pd_raw_mode); the rule stores the text and
 * the cascade re-parses it per element with pd_expand set, which
 * substitutes var() against the element's custom-property
 * environment (g_vchain). Custom properties themselves are collected
 * into pd_cust as raw text and resolved at use time. */

/* find a custom property by name in one ctx store; returns index or -1 */
/* harvest "--name: value" pairs from a declaration text (inline
   styles) into a ctx store. Values keep any var() for use-time
   expansion. */
/* resolve one custom property for the element at chain depth-1:
   nearest definition wins (inline store before rule store per level) */
/* expand the var() starting at v[0..] (v points at the 'v'); writes
   the replacement into out, returns chars consumed from v or -1 */
/* ---------------- o173: grid track / placement parsing ------------
 * Track tokens: a length spec (px/%/em/...), auto (-1), Nfr (packed
 * with unit LU_FR=8, tenths = weight x10 -- only the grid machinery
 * reads these specs, len_resolve never sees them), repeat(N, list)
 * expanded in place, minmax(a, b) approximated by b when b is a
 * plain length or fr, else auto (counted). */
/* one side of a grid-column / grid-row value:
   auto -> -1, line N -> N, span N -> -N */


/* ---------------- o172: selector parsing + matching ---------------- */
/* an+b micro-grammar: odd | even | <int> | [+-]?[a]n [+- b]? */
/* parse one simple selector at s[i] into ss. Returns new i, or -1 on
   failure, or -2 when a dynamic pseudo-class is found (the whole
   rule is then counted and skipped: no interaction-state pipeline
   exists, so :hover & friends must never pretend to match). */
/* parse one complex selector into r (selector part only).
   Returns 1 ok, 0 unsupported/invalid, -1 dynamic (skip + count). */
/* attribute value of an element context (id/class served from their
   own fields); 0 when the attribute is absent */
/* right-to-left complex match. ch[0..depth-1] is the ancestor chain
   with the element itself last; previous siblings ride in the
   element's own ctx (psib). After a sibling jump the ancestor walk
   continues from the shared parent level, and further sibling
   combinators keep walking the same psib list. */
/* a rule that is exactly one compound with a single tag selector */

/* ---------------- o172: @media evaluation ----------------
 * Width basis is media_vw (root content px width of this page).
 * A query list matches when ANY query matches; a query is an
 * optional type (all/screen match; print and friends never do) plus
 * and-joined (feature: value) terms. Unknown features make the query
 * not match and are counted -- never silently enabled. */
/* skip a balanced { ... } block; i points just past the '{'.
   Returns the index just past the matching '}'. */
/* o179: one @font-face block. Declarations are split on ';' (no
   nested blocks inside @font-face). src is walked in order: the
   first item whose format is absent or "truetype" is fetched; a
   declared woff2/woff format is refused and counted, never parsed
   as TTF; any other declared format is refused and counted as bad.
   The fetched bytes are copied to a heap buffer owned by the face
   for its lifetime (same as the CJK face); the registry is
   process-lifetime, so a font loaded for one page stays usable
   under the same family name on later pages. */
static bool class_has_fwd_note_never_called__(void);
#if 0
static bool class_has(const char *cls, const char *name) {
    int nl = slen(name), i = 0, n = slen(cls);
    while (i < n) {
        while (i < n && (cls[i] == ' ' || cls[i] == '\t')) i++;
        int s = i;
        while (i < n && cls[i] != ' ' && cls[i] != '\t') i++;
        if (i - s == nl) {
            bool eq = true;
            for (int k = 0; k < nl; k++) if (cls[s + k] != name[k]) { eq = false; break; }
            if (eq) return true;
        }
    }
    return false;
}
#endif
/* o172: one cascade layer over the global (specificity, source)
   sequence. Matching is a full complex-selector match against the
   element's context chain. A rule's var()-carrying declarations
   (stored raw) are expanded and re-parsed at the rule's own cascade
   position, against the current element's environment. */
/* o172: build the target element's rule-defined custom properties:
   every rule matching the target (in cascade order) contributes its
   --name declarations, later ones winning. Ancestors' stores were
   built when they were styled; ad-hoc chains rebuild them here. */
/* o168 cascade, o172 signature: the element is ch[depth-1] of a
   context chain (ancestors + previous siblings). Order: UA defaults
   < author normal (specificity, then source order) < inline normal
   < author !important < inline !important. Inherited properties
   still unset afterwards are taken from the parent's computed style
   (parent = enclosing element, a cdelta chain separate from ctx). */
/* o169: post-cascade resolution. Computes the element's font-size
   (fs_l resolves against the PARENT's fs for em/% and against the
   root fs for rem; the glyph scale follows the o41 thresholds from
   the resolved px), mirrors the resolved fs into the legacy lh field
   when line-height is relative, and fills width/height px caches for
   definite specs whose bases do not need a containing block (pure px).
   Containing-block-dependent values are resolved later in box_begin /
   box_block_open / box_block_close and stored into the box + these
   caches. Margins/paddings stay specs until then. */
/* o179: resolve a named web font against the final weight/style.
   Called at the end of style_resolve and after JS patch merges
   (fixup_write), which land after style_resolve. */
/* o179: famx packs a generic family code (low byte) + a resolved
   web-font face id (bits 8..15) + exact-match bits (16 weight,
   17 style). fontm masks the exact bits off; draw_text_run
   consumes them to suppress synthetic bold/shear. */


/* ---------------- o211: h2 subresource preload ----------------
 * css_prescan already scans the raw page text for <link> tags; this
 * pass extends that scan to <img src> and <script src> and batch-
 * fetches all same-origin h2 subresources over one multiplexed
 * connection into the HTTP cache, before the per-element fetch_binary
 * calls run. The page itself (stream 1) was already fetched by
 * fetch_url; the batch is streams 2..N on the same connection.
 * Pages that are not https:// or h2c:// skip the pass entirely. */

/* Copy the scheme://host[:port] prefix of a URL. */




/* ---------------- entities ---------------- */

/* ---------------- layout ---------------- */
/* ---------------- o168: box tree ----------------
 * Every element that goes through the generic style path gets a box.
 * Block boxes are laid out in normal flow; their vertical geometry is
 * materialized through the existing line stream (margin/padding/border
 * become spacer lines), so box y/h always agree with what is rendered.
 * Inline boxes get their geometry in a post-pass from the element's
 * line span. Static pool, no recursion. */
/* o169: table shared-line globals (the table state proper lives with
   the box machinery below; the line stream up here needs these) */
/* o171: per-line render state, reset by every layout() */
/* o171: deferred out-of-flow subtrees (absolute/fixed). Pass 1 records
   them and skips their content; after the main stream is flushed, a
   second pass reparses each snapshot in a fake parent frame so the
   subtree's boxes/lines land consecutively and can be re-anchored as
   one unit by pos_finalize. */
/* ---------------- o173: grid + float state ------------------------
 * Declared here (before emit_text and the box machinery) because
 * the text stream consults the active float. The gd lifecycle
 * functions live with the flex machinery further down; the state
 * layout mirrors fxs_t: a container is planned at begin (prescan +
 * finalize), items are then placed from the plan onto shared lines
 * using the same in_cell / tbl_row_cx / tbl_shared_end globals the
 * table and flex code use. */
/* float state: at most one active float per page (a second float
   ends the first one's scope, counted). The float lays out on
   shared lines against its containing block; at seal time the
   stream rewinds onto the float's first line so following content
   shares those lines until it passes the float's bottom, the
   parent block closes, or a clear pushes it below. */
static char skip_tag[12];
static int skipping;
static char list_prefix[8];
static int textarea_mode;

/* o168: vertical space (block margin/padding/border) materialized as
   a spacer line of arbitrary px height inside the line stream. This
   replaces the old blank-line quantization (margins could only be
   whole 16px lines, and at most two). */
/* o173: the block element that owns the current line for
   ::first-line / ::first-letter purposes (nearest open block) */
/* o187: valueless-attribute probe (get_attr needs name=). The name
 * must end at '=', whitespace, '>' or '/' so "downloadx" never matches. */
/* ================= o192: MJPEG <video> =================
 * Row-level video surface: a <video> element owns one vids[] slot
 * with a front/back decoded-frame pair (its own buffers -- bimgs has
 * only 10 slots shared with static images and must not be crowded
 * out). do_video() registers the element, opens a line of height dh
 * and submits the stream (non-blocking); browser_video_pump() runs
 * from browser_tick, decodes at most one pending frame per beat
 * (img_decode is ~1.25 s under TCG) and swaps it to the front, then
 * asks for a redraw via the media dirty flag. Clicking the video
 * toggles pause/resume (no JS media API until o193). */
static bool vid_dirty;
extern void js_lock(void);
extern void js_unlock(void);

static u32 vid_fnv1a(const u8 *p, u32 n) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}


/* Decode at most one pending frame per beat (beat thread). Holds
   js_lock across peek+decode+done: fbuf is net.c-owned and layout()'s
   close_all (GUI thread) frees it under the same lock. */
static void browser_video_pump(void) {
    for (int i = 0; i < VID_MAX; i++) {
        vid_t *v = &vids[i];
        if (!v->used || v->tag < 0 || v->paused) continue;
        js_lock();
        const u8 *data = 0; u32 len = 0;
        if (!net_media_frame_peek(v->tag, &data, &len)) { js_unlock(); continue; }
        u64 t0 = sched_ticks_count();
        img_t tmp; tmp.px = 0; tmp.w = 0; tmp.h = 0;
        bool ok = img_decode(data, len, &tmp);
        u32 ms = (u32)((sched_ticks_count() - t0) * 10);
        if (!ok || !tmp.px) {
            if (tmp.px) img_release(&tmp);
            v->dropped++;
            serial_text("[VID] decode-fail tag="); serial_hex32((u32)v->tag);
            serial_text(" len="); serial_hex32(len); serial_text("\r\n");
            net_media_frame_done(v->tag);
            js_unlock();
            continue;
        }
        img_release(&v->back);
        v->back = tmp;
        img_t sw = v->front; v->front = v->back; v->back = sw;
        v->has_front = true;
        v->seq++;
        u32 sha = vid_fnv1a((const u8 *)v->front.px, v->front.w * v->front.h * 4);
        serial_text("[VID] frame tag="); serial_hex32((u32)v->tag);
        serial_text(" seq="); serial_hex32(v->seq);
        serial_text(" len="); serial_hex32(len);
        serial_text(" sha="); serial_hex32(sha);
        serial_text(" ms="); serial_hex32(ms); serial_text("\r\n");
        net_media_frame_done(v->tag);
        js_unlock();
        vid_dirty = true;
    }
    if (vid_dirty) { vid_dirty = false; wm_redraw(); }
}

/* ---------------- o193: JS media API bridge ----------------
 * State lives in vids[]; the engine record (med_tab) is only touched
 * through net_media_*. currentTime/duration are nominal seconds:
 * decoded frames x 1.0 s (TCG decode is ~1.25 s/frame, so this is an
 * estimate, not a clock). */


/* o215: seek a video by nominal seconds. Offset = T * (average frame
   size so far); the stream re-opens with Range and resumes from the
   next whole frame after the offset. Whole seconds only: the nominal
   clock is 1 frame = 1.0 s, so fractions carry no information.
   Returns false when no frames have arrived yet (no average), the
   stream is finished/dead, or the offset is out of range -- the
   caller throws RangeError then. */
/* o215: nominal currentTime for a video element: seek base + frames
   decoded since the last seek (1 frame = 1.0 s nominal). */












/* ================= o194: <audio> WAV PCM =================
 * Finite file: fetched synchronously with fetch_binary (like an
 * <img>), parsed by wav.c, expanded to canonical 16-bit stereo @
 * native rate and held in memory (WAV <= 1 MiB, PCM <= 1 MiB).
 * Playback advances on the nominal tick clock in
 * browser_audio_pump() (browser_tick); when a backend is present
 * and the rate is its native 48 kHz, PCM chunks are fed to
 * audio_stream_* as the clock reaches them. With no backend, or a
 * non-48k rate, playback is silent on the same nominal clock --
 * API state, events and ended still fire exactly. QEMU has no
 * sound card in the harness, so sound itself is API-level only
 * (o191 1.6); the DAC path is verified by serial markers
 * ([HDA]/[AC97] stream lines + LPIB/PICB reads).
 * The status line is the control row: one 16px line per element
 * showing name, rate, channels, duration and state (ready /
 * playing t.s / paused / ended / error). Clicking it toggles
 * play/pause; there is no separate control bar (no fake panel). */
static bool aud_dirty;

void browser_aud_replay(int elidx);

/* decimal helper (no NUL, returns chars written) */


/* audio event queue: pushed by the audio pump / pause path, drained
   by vid_pump_settle in jsdom.c alongside the video events. Types
   reuse the o193 media numbering (see AUD_EV_* in net.h). */


/* Fetch + parse + expand one WAV URL into the record (the record
   must already be initialised: used/elidx/line set, pcm freed).
   Returns 0 on success, -1 on failure (error flag set, ERROR event
   pushed, status line refreshed). */




/* o215: seek audio by nominal seconds. The WAV is fully buffered, so
   the seek is an exact local PCM offset (no re-fetch): played is
   canonical bytes, 4 B/frame at a->rate. Whole seconds only. Returns
   false when nothing is loaded or the offset is past the end. */




/* Submit the PCM chunk starting at off (<= AUD_STREAM_CHUNK bytes).
   Returns true on success. */
static bool aud_dac_submit(aud_t *a, u32 off) {
    u32 clen = a->pcm_len - off;
    if (clen > AUD_STREAM_CHUNK) clen = AUD_STREAM_CHUNK;
    if (audio_stream_write(a->pcm + off, clen) != 0) {
        a->dac_dead = true; a->dac_end = 0;
        serial_text("[AUD] dac write-fail idx="); serial_hex32((u32)(a - auds)); serial_text("\r\n");
        return false;
    }
    a->dac_base = off;
    a->dac_hw = off;
    a->dac_last_raw = off;
    a->dac_end = off + clen;
    a->dac_next = a->dac_end;
    serial_text("[AUD] dac submit idx="); serial_hex32((u32)(a - auds));
    serial_text(" off="); serial_hex32(off);
    serial_text(" len="); serial_hex32(clen);
    serial_text(" lpib="); serial_hex32(audio_stream_played());
    serial_text("\r\n");
    return true;
}

/* Nominal playback clock: advances played bytes by guest ticks while
   a record is started, unpaused and unfinished. The DAC (when the
   backend accepted the format) is fed chunk-by-chunk as the clock
   reaches each chunk; the DAC position itself never drives the
   clock (LPIB/PICB are diagnostics only). Runs on the beat thread
   from browser_tick, under js_lock (layout()'s close_all frees pcm
   under the same lock). */
static void browser_audio_pump(void) {
    js_lock();
    for (int i = 0; i < AUD_MAX; i++) {
        aud_t *a = &auds[i];
        if (!a->used || a->error || !a->started || a->paused || a->ended) {
            if (a->used) a->last_tick = sched_ticks_count();
            continue;
        }
        u64 now = sched_ticks_count();
        u64 dt = now - a->last_tick;
        a->last_tick = now;
        if (dt == 0) continue;
        if (!a->rate) continue;
        u64 adv = dt * (u64)a->rate * 4 / 100;   /* bytes: rate*4 B/s, 10 ms ticks */
        a->played += (u32)adv;
        /* audio-pcm: when a DAC chunk is in flight, the nominal clock
           must not run ahead of the device. Under TCG the beat thread
           sees ticks in bursts, so played would otherwise jump past
           chunk boundaries: the pump submits at most one chunk per
           beat and "ended" stops the stream after ~0.3 s of a 2.7 s
           file (o220 boot1: 1 submit, capture 0.275 s). The device
           position is authoritative: dac_base + bytes consumed
           inside the current chunk (LPIB/PICB; o28 proved LPIB
           flows). The 2048-byte snap covers LPIB plateauing just
           short of the chunk end. With no chunk in flight
           (dac_end==0) the nominal clock is untouched (o194). */
        if (a->dac_ok && !a->dac_dead) {
            if (a->dac_end != 0) {
                u32 raw = a->dac_base + audio_stream_played();
                if (raw + 4096 < a->dac_last_raw) {
                    /* QEMU HDA loops the BDL at exhaustion (LPIB
                       wraps, o220 run5 dbg: sawtooth 0..CBL); the
                       chunk is done. Snap to its end now -- the
                       narrow top-of-chunk snap window is missed most
                       beats (run4: 400 s stall on chunk 2). */
                    a->played = a->dac_end;
                    a->dac_hw = a->dac_end;
                }
                u32 dev = raw;
                if (dev >= a->dac_end - 2048) dev = a->dac_end;
                a->dac_last_raw = raw;
                if (dev > a->dac_hw) a->dac_hw = dev;
                /* monotonic: LPIB wraps inside a chunk, so played
                   must never be pulled backward to a wrapped dev. */
                if (a->played > a->dac_hw) a->played = a->dac_hw;
            } else {
                /* No chunk in flight (first beat after open): the
                   device sits at dac_base, the offset of the next
                   chunk to submit (o220 run3). */
                a->dac_hw = a->dac_base;
                a->dac_last_raw = a->dac_base;
                if (a->played > a->dac_base) a->played = a->dac_base;
            }
        }
        /* DAC: submit the chunk the clock has reached; when the
           previous chunk is fully consumed, stop the stream and
           submit the next chunk in the same beat (no silent gap). */
        if (a->dac_ok && !a->dac_dead) {
            if (a->dac_end == 0 && a->played < a->pcm_len) {
                u32 off = a->dac_next < a->pcm_len ? a->dac_next : 0;
                aud_dac_submit(a, off);
            } else if (a->dac_end != 0 && a->played >= a->dac_end && a->dac_end < a->pcm_len) {
                audio_stream_stop();
                aud_dac_submit(a, a->dac_end);
            }
        }
        /* status line: refresh once per whole second while playing. */
        u32 sec = a->played / (a->rate * 4);
        if (sec != a->shown_sec) { a->shown_sec = sec; aud_line_text(a); aud_dirty = true; }
        if (a->played >= a->pcm_len) {
            a->played = a->pcm_len;
            a->ended = true;
            if (a->dac_end) { audio_stream_stop(); a->dac_end = 0; }
            aud_ev_push(i, AUD_EV_ENDED);
            serial_text("[AUD] ended idx="); serial_hex32((u32)i);
            serial_text(" frames="); serial_hex32(a->total_frames);
            serial_text(" lpib="); serial_hex32(audio_stream_played());
            serial_text("\r\n");
            aud_line_text(a);
            aud_dirty = true;
        }
    }
    js_unlock();
    if (aud_dirty) { aud_dirty = false; wm_redraw(); }
}

/* Page rebuild: stop any DAC stream, free PCM, reset records and
   drop queued events (the elements are gone with the page). */


/* find the matching close for an element whose content starts at p;
   returns pointer just past the close tag's '>' (depth-aware). */

/* ---------------- o172: parse-time context (families) ----------------
 * ctxstk[] mirrors sstack[] 1:1 (same pushes/pops, via ctx_note_push /
 * ctx_note_pop below). famstk[i] tracks the element children of
 * sstack[i] as they stream past: counts, same-tag counts and the last
 * few children's sdat -- everything combinators and structural
 * pseudo-classes need that a streaming parser can know at open time.
 * Totals (nsib/ntib) become final only when the parent closes; the
 * last child's style is then recomputed with final counts and its
 * paint-level results patched (see ctx_fixup_last, called from
 * pop_elem BEFORE the truncation). */
/* presence marker for bare attributes (checked, hidden, ...) */
/* register a new element child in its parent's family; fills the
   child's sdat sibling fields and previous-sibling snapshots */
/* when stack frame `par` closes, its most recent child is final:
   recompute that child's style with the true sibling totals and
   patch paint-level results. Lines/boxes already emitted keep the
   provisional geometry (flow positions cannot be redone); the els[]
   computed style, the box border and matching line backgrounds --
   all read at render time -- do get the corrected values. */
/* write a fixup-recomputed style back: JS patch merge, els[] record,
   box border and line backgrounds (all render-time reads) */
/* last-of-type candidates: the most recent child of each tag is
   final when the parent closes, even if other tags follow it. The
   sdat is rebuilt from the els[] record (its :empty is approximated
   by "no text captured"; previous siblings are not replayed on this
   path, so sibling combinators do not re-match here). */

/* ---- o169: table layout state -----------------------------------
 * A table keeps a small state on a stack (nested tables inside cells
 * push their own). Column widths are computed by a prescan of the
 * first row (fixed layout: definite columns from <col>/first-row cell
 * width specs, percentage columns of the table's content width, the
 * rest split equally among auto columns -- see tbl_prescan).
 * Rows share line indices across cells: every cell of a row starts
 * writing at the row's first line; when a cell closes the stream
 * rewinds to that line and the next cell pads its text to its column
 * byte offset. Row height = max cell outer height; all cell boxes
 * are patched to it at row end. Cell vertical padding/border do not
 * enter the line stream (they only count into the row height), and
 * rendering is effectively vertical-align:top for cell text.
 * Border model is border-separate with zero spacing: adjacent cell
 * borders simply abut. rowspan is not honored (cells stay in their
 * row); colspan is. */
/* display dispatch outcomes recorded per box_begin call */
static bool pend_row_spill_mt; /* row's first line came from a non-cell child */
/* ---- o170: flex layout state -------------------------------------
 * A flex container is planned before its children are parsed: a
 * prescan of the container's inner HTML (same technique as the table
 * prescan) measures every direct child into a plan (base main size,
 * grow/shrink factors, resolved margins/padding), the plan is then
 * finalized per flex line (line breaking, free-space distribution,
 * justification) so each item's border-box x and content main size
 * are known BEFORE the item is laid out. Item layout itself reuses
 * the table shared-line machinery: a row flex line is written onto
 * shared line indices, each item padded to its byte column, exactly
 * like table cells in a row; the fx state saves/restores the shared
 * globals (in_cell, tbl_row_cx, tbl_shared_end, cur_cell_bcol) the
 * same way nested tables do. Column containers keep their items in
 * normal flow (main axis == the flow axis) and only need the plan
 * for widths, definite heights and justify spacers. */
/* o171: inset (top/right/bottom/left) length parsing. Inset values
   may be negative, which the shared length machinery rejects, so the
   sign is stashed in bit 27 of the packed spec (free: len_spec masks
   tenths to 28 bits; values >= 2^27 tenths = 13.4M px are rejected
   on parse). "auto" maps to -2, unset stays -1. */
/* resolve an inset spec against a base size (cbw for left/right,
   cbh for top/bottom; a -1 base makes % resolve to -1 = unset) */
/* resolve a margin/padding/width/height spec side for box layout.
   cbw/cbh are the containing block's content size (cbh -1 if auto). */
/* o169: create a box for an element. Geometry is dispatched on the
   computed display value: flex/grid fall through to block layout and
   are counted as degraded here (the o170/o173 dispatch point is this
   switch); table/table-row/table-cell set pend_tbl_hook for the
   parse_content hooks; everything else is normal flow. Horizontal
   geometry resolves the o169 length specs against the containing
   block (nearest block ancestor's box) including min/max clamping
   and auto-margin distribution; vertical definite height (def_h) is
   resolved too (percentages need the parent's def_h). */
/* block open: margin-top + border/padding-top enter the flow.
   Margin-top keeps the legacy drop semantics (it materializes only
   after content, so a block at the top of its parent gets no top
   margin — the behavior the old blank-line engine had, and the one
   the o153/o157 click geometry depends on). o169: the values are the
   resolved length specs (percentages against the containing block
   WIDTH per CSS, em against the element font-size). Inside a table
   cell nothing enters the shared line stream: it would corrupt the
   other cells' lines, so cell children keep their margins in the
   box only (x/cx already account for margin-left via box_begin). */
/* block close: content height from the flow cursor, or the definite
   height resolved in box_begin (o169: height/min-height/max-height);
   bottom border/padding enter the flow; margin-bottom keeps the
   legacy semantics (decided on the pre-padding line state, applied
   after). Inside a table cell the flow actions are skipped for the
   same reason as in box_block_open. */
/* ---- o169: table lifecycle --------------------------------------
 * Column widths (fixed layout first): a prescan of the raw document
 * reads <col> specs and the first row's cell width specs (style width
 * wins over the width attribute). Definite columns take their size
 * (% of the table's content width), the remaining width is split
 * equally among auto columns (8px floor). Content-based auto layout
 * is NOT attempted: no shrink-to-fit measuring pass exists yet, so a
 * fully-auto table simply splits evenly -- predictable, and stated. */
/* malformed-HTML recovery: a new cell/row or a row/table close first
   closes whatever cell (then row) is still open in this table */


/* ---- o170: flex machinery ---------------------------------------
 * Two-phase within the streaming parse: fx_container_begin prescans
 * and finalizes the plan (below), then each item is placed from the
 * plan as the parse reaches it. The measuring pass is the only
 * recursive piece and is depth-capped at 6 with small frames (the
 * box machinery itself stays iterative, per the o168 stack rule). */
/* max-content width of an element's content: inline runs sum, block
   children take the max; a child's own margins/padding/border add
   to its contribution. Approximation notes: text is measured
   unwrapped with collapsed-space accounting, and every descendant
   inherits the item's style for want of a real parent chain. */
/* prescan the container's direct children into the plan. Children
   are consumed atomically (skip_element), so any close tag met at
   this level is the container's own. Elements the engine gives no
   box (img/input) cannot be flexed and are counted partial. */
/* row: break items into flex lines, then per line distribute free
   space (grow wins over auto margins, which win over justify) or
   shrink on overflow, and assign final x positions. */
/* column: main sizes are only pre-computable when every item has a
   definite main size and the container has a definite height; then
   grow/justify distribute the free vertical space exactly like the
   row case. With any auto-height item the container stacks items
   naturally (justify/grow cannot be honored pre-layout and are
   counted partial when they were requested against a definite
   container height). Cross widths and x are always finalized here. */
/* close the current flex line: apply cross-axis alignment to the
   line's item boxes (and their subtrees). Returns the effective
   cross size of the line. Subtree ranges are the boxes between one
   item's box and the next item's box in this line; `limit` bounds
   the last item's range (the next line's first box may already
   exist when this runs from fx_item_begin). */
/* an anonymous text item in a row container: written onto the
   shared lines at its planned byte column, like an element item */


/* ---- o173: grid machinery ---------------------------------------
 * Same two-phase contract as flex: gd_container_begin prescans the
 * container's direct children into a plan and finalizes placement
 * (tracks, auto-placement, item x/width) before any item is laid
 * out; items then share line indices per grid row through the
 * table/flex shared-line globals. Track sizing policy:
 *   definite tracks (px/%/em/...) resolve against the container;
 *   auto tracks take the widest single-span item's outer
 *   max-content estimate (multi-span items do not size tracks);
 *   fr tracks split what remains (after definite + auto + gaps)
 *   by weight, remainders +1 in order -- the flex distribution.
 * Rows: template-rows definite heights win; fr rows split the
 * container's definite height the same way (without one they fall
 * back to content height, counted); implicit rows size by content
 * (the row's tallest item outer height). Placement: items with a
 * definite column and/or row are placed first, then auto items
 * flow row-major from a cursor (grid-auto-flow: row). Overlaps and
 * capacity overflows are counted, never silently honored. */
/* close the current grid row: apply align-items to the row's item
   boxes (and their subtrees). Returns the row's effective track
   height (the definite rowspec when one exists). */
/* an anonymous text item in a grid container: written onto the
   shared lines at its planned byte column, like an element item */

/* ---- o173: float machinery --------------------------------------
 * A float box is laid out on shared lines against its containing
 * block (the same globals as cells/items): left floats start at
 * byte column 0 of the band, right floats at their track column.
 * float_seal rewinds the stream onto the float's first line; from
 * then on following content in the parent block pads to the float's
 * far edge (left float) or wraps short of its near edge (right
 * float, in emit_text) until the stream passes the float's bottom
 * (byte column resets in emit_text), the parent block closes, or a
 * clear pushes the stream below the float (float_close_scope,
 * which materializes the remaining height as a spacer so box
 * geometry and the rendered flow stay in step). Scope is the
 * float's parent block; floats inside table/flex/grid shared-line
 * contexts stay in flow (counted at box_begin). */

/* o171: fx_in_row_item() removed -- dead since the o170 guard
   rollback (defined but never called; verified by full-tree grep) */


/* ---- o171: deferred positioning machinery ------------------------
 * Pass 1 (parse_content) diverts a generic element with
 * position:absolute/fixed (outside table/flex shared-line contexts)
 * into pos_defer: the element's subtree is snapshotted and skipped,
 * so the main flow is laid out as if the element were absent. After
 * the main stream is flushed, layout() runs pos_pass2: each snapshot
 * is reparsed inside a fake parent frame whose stack-top style and
 * box are the ones captured at defer time, so the subtree lays out
 * consecutively (boxes and lines) starting at the flow end. Block
 * boxes anchor at close (pos_place_block from box_block_close),
 * inline ones in the layout post-pass (pos_finalize): the whole
 * subtree range (boxes + their lines) is translated to the anchored
 * position and its lines are marked in linepos_arr so the renderer
 * draws them at their visual y instead of in flow order. Measuring
 * follows the flex discipline: no new recursion -- the subtree is
 * laid out once in placeholder flow (widths/heights resolve exactly
 * as in normal flow, including shrink-to-fit for auto inline-blocks),
 * then translated as one unit. */
/* anchor an out-of-flow box: absolute resolves against the PADDING
   box of its containing block (nearest positioned ancestor, else
   the root box = the page), fixed against the viewport (width =
   root content width, height = the 600px reference, same as vh).
   An axis with neither inset set falls back to the static position
   recorded at defer/begin time. */
/* block close for an out-of-flow box: finalize its height from the
   placeholder flow (definite height wins, min/max clamp as in the
   normal path), then anchor. The parent flow is NOT advanced. */
/* divert an out-of-flow element: snapshot "<tag>inner</tag>" and
   skip the subtree. Returns the position just past the element.
   The element registration made by parse_content is rolled back;
   the reparse registers it again (patches are found by id/gen). */



/* ---------------- loading ---------------- */
static const char *START_HTML =
    "<html><head><title>Alex OS Browser</title></head><body>"
    "<h1>Alex OS Browser</h1>"
    "<p>Welcome to the web, Alex OS style. Type a URL in the address bar "
    "and press Enter, click a link, or use the back and forward buttons.</p>"
    "<p>Try the local test server:</p>"
    "<p><a href=\"http://10.0.2.2:8123/index.html\">Local test server home</a></p>"
    "<p><a href=\"https://10.0.2.2:8443/index.html\">Local test server (HTTPS)</a></p>"
    "<p>Or read a page stored on this machine:</p>"
    "<p><a href=\"file:///README.HTM\">README.HTM on disk</a></p>"
    "<p><a href=\"about:downloads\">Downloads</a></p>"
    "</body></html>";
static void load_start(void) {
    scopy((char *)page, START_HTML, PAGE_CAP);
    pagelen = slen(page);
    sbx_host_send_doc(cur_url);
    scopy(status, "Start page", 96);
}
static void set_status_loaded(void) {
    scopy(status, "Loaded, bytes: ", 96);
    int v = (int)pagelen, i = 0, o = slen(status);
    char rev[16];
    while (v) { rev[i++] = (char)('0' + v % 10); v /= 10; }
    if (!i) rev[i++] = '0';
    while (i) status[o++] = rev[--i];
    status[o] = 0;
}
static int nav_chain;          /* consecutive script-triggered navigations */
static bool in_script_nav;
static void show_download_page(dl_result_t *dl, int st); /* o187: defined below browser_click helpers */
/* o197: about:history synthetic page. Newest first; each entry is a
   link that navigates to the page; "Clear history" links to
   about:history-clear (about: URLs are never pushed, so neither the
   page view nor the clear action records itself). Titles are
   HTML-escaped in text runs; hrefs carry the raw URL (the parser
   reads attributes verbatim, so a raw & in a query string survives). */
static void hist_html_esc(const char *s, char *dst, int cap, int *o) {
    for (int i = 0; s[i] && *o < cap - 1; i++) {
        const char *rep = 0;
        if (s[i] == '&') rep = "&amp;";
        else if (s[i] == '<') rep = "&lt;";
        else if (s[i] == '>') rep = "&gt;";
        if (rep) { while (*rep && *o < cap - 1) dst[(*o)++] = *rep++; }
        else dst[(*o)++] = s[i];
    }
}
static void hist_dec(char *dst, int cap, int *o, u32 v) {
    char rb[12]; int ri = 0;
    if (!v) { if (*o < cap - 1) dst[(*o)++] = '0'; return; }
    while (v) { rb[ri++] = (char)('0' + v % 10); v /= 10; }
    while (ri && *o < cap - 1) dst[(*o)++] = rb[--ri];
}
static void show_history_page(void) {
    char *dst = (char *)page;
    int cap = (int)PAGE_CAP - 1, o = 0;
    const char *h = "<html><head><title>History</title></head><body><h1>History</h1><p><a href=\"about:history-clear\">Clear history</a></p>";
    while (*h && o < cap - 1) dst[o++] = *h++;
    if (!hcount) {
        const char *t = "<p>No history yet.</p>";
        while (*t && o < cap - 1) dst[o++] = *t++;
    }
    for (int i = hcount - 1; i >= 0; i--) {
        const char *p1 = "<p><a href=\"";
        while (*p1 && o < cap - 1) dst[o++] = *p1++;
        const char *u = hist[i].url;
        for (int j = 0; u[j] && o < cap - 1; j++) dst[o++] = u[j];
        const char *p2 = "\">";
        while (*p2 && o < cap - 1) dst[o++] = *p2++;
        if (hist[i].title[0]) hist_html_esc(hist[i].title, dst, cap, &o);
        else hist_html_esc(hist[i].url, dst, cap, &o);
        const char *p3 = " ts="; /* o197-fix2: whole line is the link (see p4) */
        while (*p3 && o < cap - 1) dst[o++] = *p3++;
        hist_dec(dst, cap, &o, hist[i].ts);
        const char *p4 = "</a></p>"; /* o197-fix2: title+ts inside <a>; <a> is the <p>'s sole child, same shape as the Clear link */
        while (*p4 && o < cap - 1) dst[o++] = *p4++;
    }
    const char *f = "</body></html>";
    while (*f && o < cap - 1) dst[o++] = *f++;
    dst[o] = 0;
    pagelen = (u32)o;
    sbx_host_send_doc(cur_url);
    scopy(status, "History", 96);
    serial_text("[HIST] show n="); serial_hex32((u32)hcount); serial_text("\r\n");
}
/* o198: about:bookmarks synthetic page. Newest first; each entry is
   two <p>s: an open link (whole line, sole child -- o197-fix2 shape)
   and a Delete link to about:bookmarks-del-<array index>. Delete
   links carry the array index (stable), not the display position.
   about: URLs are never pushed to history, so viewing/deleting here
   records nothing. */
static void show_bookmarks_page(void) {
    char *dst = (char *)page;
    int cap = (int)PAGE_CAP - 1, o = 0;
    const char *h = "<html><head><title>Bookmarks</title></head><body><h1>Bookmarks</h1>";
    while (*h && o < cap - 1) dst[o++] = *h++;
    if (!nbkm) {
        const char *t = "<p>No bookmarks yet.</p>";
        while (*t && o < cap - 1) dst[o++] = *t++;
    }
    for (int i = nbkm - 1; i >= 0; i--) {
        const char *p1 = "<p><a href=\"";
        while (*p1 && o < cap - 1) dst[o++] = *p1++;
        const char *u = bkm[i].url;
        for (int j = 0; u[j] && o < cap - 1; j++) dst[o++] = u[j];
        const char *p2 = "\">";
        while (*p2 && o < cap - 1) dst[o++] = *p2++;
        if (bkm[i].title[0]) hist_html_esc(bkm[i].title, dst, cap, &o);
        else hist_html_esc(bkm[i].url, dst, cap, &o);
        const char *p3 = " ts=";
        while (*p3 && o < cap - 1) dst[o++] = *p3++;
        hist_dec(dst, cap, &o, bkm[i].ts);
        const char *p4 = "</a></p><p><a href=\"about:bookmarks-del-";
        while (*p4 && o < cap - 1) dst[o++] = *p4++;
        hist_dec(dst, cap, &o, (u32)i);
        const char *p5 = "\">Delete</a></p>";
        while (*p5 && o < cap - 1) dst[o++] = *p5++;
    }
    const char *f = "</body></html>";
    while (*f && o < cap - 1) dst[o++] = *f++;
    dst[o] = 0;
    pagelen = (u32)o;
    sbx_host_send_doc(cur_url);
    scopy(status, "Bookmarks", 96);
    serial_text("[BKM] show n="); serial_hex32((u32)nbkm); serial_text("\r\n");
}
/* o200: browser.c has no memset/memcpy helper (net.c's kmemset/kmemcpy
   are file-local there), so the download code uses these two. */
static void dl_bzero(void *d, u8 v, u64 n){ u8 *a = d; for (u64 i = 0; i < n; i++) a[i] = v; }
static void dl_bcopy(void *d, const void *s2, u64 n){ u8 *a = d; const u8 *b = s2; for (u64 i = 0; i < n; i++) a[i] = b[i]; }

/* ---------------- o200: download manager ----------------
 * A 32-record table of downloads, persisted to /WEBDATA/DL.DB
 * (magic DLD1, same webdata_save/load framing as the o181 cookie
 * jar and the o197/o198 history/bookmark tables: magic + version +
 * SHA-256, corrupt file falls back to an empty table).
 *
 * Records are created at submit time, before the response headers
 * arrive -- a navigation record does not yet know whether the URL is
 * a download. browser_dl_settle() (called from browser_tick after
 * jsdom_pump) resolves that: a download keeps its record, a page is
 * dropped from the table (its history entry already records the
 * visit). Progress bytes live only in memory (the pump's
 * dl_result_t) and are read live via net_dl_query when the page is
 * rendered; the file is written only on activation / settle / cancel.
 *
 * Restart semantics: a record IN_PROGRESS at load time is re-marked
 * FAILED if it was an activated download (its pump record is gone
 * with the reboot; the partial file stays on disk for a retry), and
 * dropped if it was a navigation that never activated (that was a
 * page load, not a download). */
static dl_rec_t dls[DL_MAX];
static int ndl;
static int dl_loaded;
static u32 g_dl_magic;
static const char *dl_status_str(int st){
    if (st == DL_ST_DONE) return "done";
    if (st == DL_ST_FAILED) return "failed";
    if (st == DL_ST_CANCELLED) return "cancelled";
    return "in progress";
}
/* o200: the whole 32-slot table is saved every time (sparse, so
   array indices stay stable across save/load -- the Cancel link in
   about:downloads addresses a record by its index). Scratch is sized
   for 12 + 32 records + 32-byte SHA, exactly like hist/bkm. */
static u8 dl_scratch[12 + DL_MAX * (u32)sizeof(dl_rec_t) + 32];
static void dl_save(void){
    if (!dl_loaded) return;
    if (!webdata_save("/WEBDATA/DL.DB", "DLD1", (u32)DL_MAX, (u32)sizeof(dl_rec_t), dls, dl_scratch, sizeof(dl_scratch))) {
        serial_text("[DL] save FAILED\r\n");
    }
}
static void dl_load(void){
    if (g_dl_magic == DLPERSIST_MAGIC) return;
    g_dl_magic = DLPERSIST_MAGIC;
    dl_loaded = 1;
    ndl = 0;
    dl_bzero(dls, 0, sizeof(dls));
    u32 n = 0;
    int r = webdata_load("/WEBDATA/DL.DB", "DLD1", (u32)sizeof(dl_rec_t), DL_MAX, dls, &n, dl_scratch, sizeof(dl_scratch));
    if (r != 1) {
        if (r < 0) serial_text("[DL] load corrupt, empty\r\n");
        else serial_text("[DL] load no file, empty\r\n");
        return;
    }
    /* o200: restart semantics. A pump tag is per-boot; every record
       that was still in flight is resolved now, in place (indices
       stay stable). */
    for (int i = 0; i < DL_MAX; i++) {
        if (!dls[i].used) continue;
        dls[i].tag = -1;
        if (dls[i].status == DL_ST_IN_PROGRESS) {
            if (dls[i].is_download) {
                dls[i].status = DL_ST_FAILED;
                serial_text("[DL] rec restart-failed url=");
                serial_text(dls[i].url); serial_text("\r\n");
            } else {
                serial_text("[DL] rec drop nav-temp url=");
                serial_text(dls[i].url); serial_text("\r\n");
                dl_bzero(&dls[i], 0, sizeof(dls[i]));
                continue;
            }
        }
        ndl++;
    }
    /* o200: one line per surviving record so the harness can verify
       the persisted table (url + status) from the serial alone. */
    for (int i = 0; i < DL_MAX; i++) {
        if (!dls[i].used) continue;
        serial_text("[DL] rec idx="); serial_hex32((u32)i);
        serial_text(" status="); serial_text(dl_status_str(dls[i].status));
        serial_text(" url="); serial_text(dls[i].url);
        if (dls[i].filename[0]) { serial_text(" file="); serial_text(dls[i].filename); }
        serial_text("\r\n");
    }
    serial_text("[DL] load ok n="); serial_hex32((u32)ndl); serial_text("\r\n");
    dl_save();
}
static int dl_find_free(void){
    for (int i = 0; i < DL_MAX; i++) if (!dls[i].used) return i;
    return -1;
}
static int dl_find_by_tag(int tag){
    if (tag < 0) return -1;
    for (int i = 0; i < DL_MAX; i++) if (dls[i].used && dls[i].tag == tag) return i;
    return -1;
}
static void dl_basename_of(const char *path, char *out, int cap){
    int n = slen(path), last = -1;
    for (int i = 0; i < n; i++) if (path[i] == '/') last = i;
    scopy(out, path + last + 1, cap);
}
/* o200: about:downloads synthetic page. Newest first; each entry shows
   its file name, URL, live progress (bytes/total, read from the pump
   while in flight), status, and -- for downloads -- a Cancel link
   (about:downloads-cancel-<index>) and an Open-location link to the
   /DOWNLOADS/ directory listing. A finished file also links to its
   own file:// URL. Progress is a snapshot per render (the page does
   not auto-refresh; re-enter to see it move). */
static void show_downloads_page(void) {
    char *dst = (char *)page;
    int cap = (int)PAGE_CAP - 1, o = 0;
    const char *h = "<html><head><title>Downloads</title></head><body><h1>Downloads</h1>";
    while (*h && o < cap - 1) dst[o++] = *h++;
    const char *p0 = "<p><a href=\"file:///DOWNLOADS/\">Open Downloads folder</a></p>";
    while (*p0 && o < cap - 1) dst[o++] = *p0++;
    if (!ndl) {
        const char *t = "<p>No downloads yet.</p>";
        while (*t && o < cap - 1) dst[o++] = *t++;
    }
    for (int i = ndl - 1; i >= 0; i--) {
        dl_rec_t *r = &dls[i];
        if (!r->used) continue;
        u64 bytes = r->bytes; u64 total = r->total; bool has_total = r->has_total;
        char live_path[176]; live_path[0] = 0;
        if (r->status == DL_ST_IN_PROGRESS && r->tag >= 0) {
            u64 qb = 0, qt = 0; bool qh = false;
            if (net_dl_query(r->tag, &qb, &qt, &qh, live_path, sizeof(live_path))) {
                bytes = qb;
                if (qh) { total = qt; has_total = true; }
                if (live_path[0]) scopy(r->path, live_path, 176);
            }
        }
        const char *p1 = "<p><b>";
        while (*p1 && o < cap - 1) dst[o++] = *p1++;
        if (r->filename[0]) hist_html_esc(r->filename, dst, cap, &o);
        else hist_html_esc(r->url, dst, cap, &o);
        const char *p2 = "</b> ";
        while (*p2 && o < cap - 1) dst[o++] = *p2++;
        hist_dec(dst, cap, &o, (u32)bytes);
        const char *p3 = " / ";
        while (*p3 && o < cap - 1) dst[o++] = *p3++;
        if (has_total) hist_dec(dst, cap, &o, (u32)total);
        else { const char *q = "?"; while (*q && o < cap - 1) dst[o++] = *q++; }
        const char *p4 = " bytes, ";
        while (*p4 && o < cap - 1) dst[o++] = *p4++;
        const char *st = dl_status_str(r->status);
        while (*st && o < cap - 1) dst[o++] = *st++;
        const char *p5 = "<br>";
        while (*p5 && o < cap - 1) dst[o++] = *p5++;
        hist_html_esc(r->url, dst, cap, &o);
        if (r->status == DL_ST_IN_PROGRESS && r->is_download) {
            const char *p6 = "<br><a href=\"about:downloads-cancel-";
            while (*p6 && o < cap - 1) dst[o++] = *p6++;
            hist_dec(dst, cap, &o, (u32)i);
            const char *p7 = "\">Cancel</a>";
            while (*p7 && o < cap - 1) dst[o++] = *p7++;
        }
        if (r->status == DL_ST_DONE && r->path[0]) {
            const char *p8 = "<br><a href=\"file://";
            while (*p8 && o < cap - 1) dst[o++] = *p8++;
            const char *pp = r->path;
            for (int j = 0; pp[j] && o < cap - 1; j++) dst[o++] = pp[j];
            const char *p9 = "\">Open file</a>";
            while (*p9 && o < cap - 1) dst[o++] = *p9++;
        }
        const char *p10 = "</p>";
        while (*p10 && o < cap - 1) dst[o++] = *p10++;
    }
    const char *f = "</body></html>";
    while (*f && o < cap - 1) dst[o++] = *f++;
    dst[o] = 0;
    pagelen = (u32)o;
    sbx_host_send_doc(cur_url);
    scopy(status, "Downloads", 96);
    serial_text("[DL] show n="); serial_hex32((u32)ndl); serial_text("\r\n");
}
static void dl_cancel_action(const char *url){
    /* about:downloads-cancel-<index>: cancel the pump record (the
       pump's Part C unlinks the partial file) and mark the table
       record cancelled. The index is the array slot, not a tag. */
    int idx = 0; const char *p = url + slen("about:downloads-cancel-");
    while (*p >= '0' && *p <= '9') { idx = idx * 10 + (*p - '0'); p++; }
    if (idx < 0 || idx >= DL_MAX || !dls[idx].used) return;
    if (dls[idx].status != DL_ST_IN_PROGRESS) return;
    if (dls[idx].tag >= 0) net_dl_cancel_tag(dls[idx].tag);
    dls[idx].status = DL_ST_CANCELLED;
    dls[idx].tag = -1;
    dl_save();
    serial_text("[DL] cancel idx="); serial_hex32((u32)idx); serial_text("\r\n");
}
/* ---------------- o200: async navigation plumbing ----------------
 * nav_sink is the page sink for an async GET navigation: it appends
 * body bytes into the page buffer ONLY while its generation matches
 * the current navigation (nav_sink_gen). A superseded navigation's
 * bytes are dropped, never rendered. The pump may call this sink
 * from browser_tick (net_dl_pump, Part B) while js_lock is NOT held
 * -- the sink writes only page/pagelen, which the tick owns; the
 * settle step that reads them runs later in the same tick under
 * js_lock. */
static int nav_sink_gen;
static int dl_nav_tag = -1;
static u32 nav_sink_off;
static bool nav_sink(void *v, const u8 *data, u32 n){
    int gen = (int)(uptr)v;
    if (gen != nav_sink_gen) return true;
    if (nav_sink_off + n > PAGE_CAP - 1) n = (u32)(PAGE_CAP - 1 - nav_sink_off);
    if (n == 0) return false;
    dl_bcopy((u8 *)page + nav_sink_off, data, n);
    nav_sink_off += n;
    return true;
}
static void browser_invalidate_nav(void){
    nav_sink_gen++;
    dl_nav_tag = -1;
}
/* o200: submit an explicit <a download> (or a forced download URL)
   through the async pump. Returns the pump tag, or -1 if the table or
   the pump is full (the caller falls back to the synchronous path). */
static int browser_dl_submit_file(const char *url, const char *force_name){
    int slot = dl_find_free();
    if (slot < 0) {
        serial_text("[DL] table full, download refused\r\n");
        return -1;
    }
    int tag = net_dl_submit(url, force_name, false, 0, 0);
    if (tag < 0) {
        serial_text("[DL] pump full, download refused\r\n");
        return -1;
    }
    dl_rec_t *r = &dls[slot];
    dl_bzero(r, 0, sizeof(*r));
    r->used = true;
    scopy(r->url, url, 256);
    if (force_name) scopy(r->force_name, force_name, 128);
    r->status = DL_ST_IN_PROGRESS;
    r->ts = (u32)(sched_ticks_count() / 100);
    r->tag = tag;
    r->is_download = true;
    r->is_nav = false;
    ndl = 0;
    for (int i = 0; i < DL_MAX; i++) if (dls[i].used) ndl++;
    dl_save();
    return tag;
}
/* o200: settle finished pump records. Runs from browser_tick after
   jsdom_pump, under js_lock. For each finished record (oldest first):
   - a redirect (3xx + Location, hops < 7): re-submit through the same
     table record (URL/tag/hops updated);
   - a failure with attempts left (< 3): re-submit the same URL;
   - a navigation that turned out to be a download: keep the table
     record (filled in from the pump result), save; if it is still the
     current navigation (tag == dl_nav_tag) show the o187 completion
     page, otherwise only update the table -- never steal the screen
     from a page the user has already moved to;
   - a navigation that is a page: drop the table record; if it is
     still the current navigation, render it (layout + the o187
     [BROWSE] loaded bytes= line, scripts fire from layout's tail);
   - an explicit download: fill the table record and save; never
     render anything.
   The pump tag is freed by net_dl_take_done as each record is taken. */
static void browser_dl_settle(void){
    bool chrome_changed = false;
    for (;;) {
        int tag = -1, done = 0, http_st = 0;
        dl_result_t dl;
        bool is_nav = false;
        char url[2048]; char loc[2048];
        if (!net_dl_take_done(&tag, &done, &dl, &is_nav, url, sizeof(url), &http_st, loc, sizeof(loc))) break;
        int idx = dl_find_by_tag(tag);
        bool redir = (http_st >= 300 && http_st < 400 && loc[0] && done == 1);
        if (idx >= 0 && redir && dls[idx].hops < 7) {
            char nu[2048];
            resolve_url(dls[idx].url, loc, nu, sizeof(nu));
            int ntag = net_dl_submit(nu, dls[idx].force_name[0] ? dls[idx].force_name : (const char *)0,
                                     dls[idx].is_nav,
                                     dls[idx].is_nav ? nav_sink : (http_sink_fn)0,
                                     dls[idx].is_nav ? (void *)(uptr)nav_sink_gen : (void *)0);
            if (ntag >= 0) {
                scopy(dls[idx].url, nu, 256);
                dls[idx].tag = ntag;
                dls[idx].hops++;
                if (dls[idx].is_nav) dl_nav_tag = ntag;
                dl_save();
                serial_text("[DL] redirect tag="); serial_hex32((u32)tag);
                serial_text(" -> "); serial_hex32((u32)ntag); serial_text("\r\n");
                continue;
            }
        }
        if (idx >= 0 && done == -1 && dls[idx].attempts < 3) {
            dls[idx].attempts++;
            int ntag = net_dl_submit(dls[idx].url, dls[idx].force_name[0] ? dls[idx].force_name : (const char *)0,
                                     dls[idx].is_nav,
                                     dls[idx].is_nav ? nav_sink : (http_sink_fn)0,
                                     dls[idx].is_nav ? (void *)(uptr)nav_sink_gen : (void *)0);
            if (ntag >= 0) {
                dls[idx].tag = ntag;
                if (dls[idx].is_nav) dl_nav_tag = ntag;
                dl_save();
                serial_text("[DL] retry tag="); serial_hex32((u32)tag);
                serial_text(" -> "); serial_hex32((u32)ntag); serial_text("\r\n");
                continue;
            }
        }
        bool still_current = (is_nav && tag == dl_nav_tag);
        if (is_nav && dl.active) {
            /* Navigation that turned out to be a download. */
            if (idx >= 0) {
                dl_rec_t *r = &dls[idx];
                r->status = (done == 1) ? DL_ST_DONE : (done == -2 ? DL_ST_CANCELLED : DL_ST_FAILED);
                r->is_download = true;
                r->bytes = dl.bytes;
                r->total = dl.total;
                r->has_total = dl.has_total;
                scopy(r->filename, dl.filename, 128);
                scopy(r->path, dl.path, 176);
                scopy(r->sha, dl.sha, 65);
                r->tag = -1;
                dl_save();
            }
            if (still_current) {
                chrome_changed = true;
                show_download_page(&dl, http_st);
                /* o203-F1/F2: the title re-fill and scroll handling
                   moved to the NAV_DONE handler (stage 3). */
                tab_scroll_pending = -1;
            }
        } else if (is_nav) {
            /* Navigation that is a page: drop the table record. */
            if (idx >= 0) {
                dl_bzero(&dls[idx], 0, sizeof(dls[idx]));
                ndl = 0;
                for (int i = 0; i < DL_MAX; i++) if (dls[i].used) ndl++;
                dl_save();
            }
            if (still_current) chrome_changed = true;
            if (still_current && done == 1) {
                pagelen = nav_sink_off;
                page[pagelen] = 0;
                sbx_host_send_doc(cur_url);
                /* the crash (if any) is reported async via CRASH; the
                   CRASH handler overwrites this status then */
                set_status_loaded();
                serial_text("[BROWSE] loaded bytes="); serial_hex32(pagelen); serial_text("\r\n");
            } else if (still_current) {
                scopy((char *)page, "<h1>Load failed</h1><p>Could not fetch this page. Check the URL and the network (try ping in the kernel shell).</p>", PAGE_CAP);
                pagelen = slen(page);
                sbx_host_send_doc(cur_url);
                scopy(status, "Error: fetch failed", 96);
            }
            /* o203-F1/F2 (stage 3): the title re-fill and the
               tab-switch scroll restore moved to the NAV_DONE handler,
               which carries the renderer's title and re-applies the
               restore (URL-guarded) via SBX_SCROLL_TO. */
        } else {
            /* Explicit download: fill the table record, never render. */
            if (idx >= 0) {
                dl_rec_t *r = &dls[idx];
                r->status = (done == 1) ? DL_ST_DONE : (done == -2 ? DL_ST_CANCELLED : DL_ST_FAILED);
                r->bytes = dl.bytes;
                r->total = dl.total;
                r->has_total = dl.has_total;
                if (dl.active) {
                    scopy(r->filename, dl.filename, 128);
                    scopy(r->path, dl.path, 176);
                    scopy(r->sha, dl.sha, 65);
                }
                r->tag = -1;
                dl_save();
            }
        }
    }
    /* small-gaps: the current navigation just settled on this beat --
       repaint the chrome (status line, toolbar history buttons) now
       instead of waiting for the next input event. */
    if (chrome_changed) wm_redraw();
    /* o200: refresh the live progress of in-flight records (bytes read
       from the pump) so a re-rendered about:downloads page shows
       movement without the user having to re-enter. Activation (the
       filename landing) is saved once here. */
    for (int i = 0; i < DL_MAX; i++) {
        dl_rec_t *r = &dls[i];
        if (!r->used || r->status != DL_ST_IN_PROGRESS || r->tag < 0) continue;
        u64 qb = 0, qt = 0; bool qh = false; char qp[176]; qp[0] = 0;
        if (!net_dl_query(r->tag, &qb, &qt, &qh, qp, sizeof(qp))) continue;
        r->bytes = qb;
        if (qh) { r->total = qt; r->has_total = true; }
        if (qp[0] && !r->path[0]) {
            scopy(r->path, qp, 176);
            dl_basename_of(qp, r->filename, 128);
            r->is_download = true;
            dl_save();
        }
    }
}
/* ---------------- o201: find in page ----------------
   Ctrl+F opens a find bar in the bottom status strip (no content-area
   height change, so o153/o157 click geometry is untouched). The query
   is matched case-insensitively along lines[]; matches are whole
   lines (the bar highlights the matching line via linebg[]).
   Find never navigates, never touches history, and the bar itself
   never enters the history stack. Any page load (browser_load_inner)
   drops the bar and restores the highlight. The highlight is
   re-asserted every render because layout() rewrites linebg[].
   The query buffer is deliberately NOT editbuf: sharing it would
   clobber the address-bar edit state (and vice versa). */
static bool find_open, find_edit;
static char findbuf[128];
static void find_itoa(char *dst, int cap, int v) {
    char tmp[12]; int n = 0;
    if (v == 0) tmp[n++] = '0';
    else while (v > 0 && n < 11) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
    int o = 0;
    while (n > 0 && o < cap - 1) dst[o++] = tmp[--n];
    dst[o] = 0;
}
static void find_open_bar(void) {
    /* Fresh query each time the bar opens (typing appends; the old
       query is not carried over). */
    if (!find_open) {
        find_open = true;
        serial_text("[FIND] open hcount="); serial_hex32((u32)hcount); serial_text("\r\n");
    }
    editing = false; edit_file_form = -1; edit_file_field = -1;
    find_edit = true;
    findbuf[0] = 0;
    sbx_find_idx_sh = -1; sbx_find_total_sh = 0;
    /* stage 3: the renderer clears the highlight + scans the (empty)
       query on FIND-SET; the next PRESENT refreshes the shadows */
    sbx_host_send_find(SBX_FIND_SET, "");
}
static void find_bar_count(char *dst, int cap) {
    /* "" / "Not found" / "N matches" / "cur/total" for the bar. */
    dst[0] = 0;
    if (!findbuf[0]) return;
    if (sbx_find_total_sh == 0) { scopy(dst, "Not found", cap); return; }
    char a[12], b[12];
    if (sbx_find_idx_sh < 0) {
        find_itoa(a, 12, sbx_find_total_sh);
        scopy(dst, a, cap); scat(dst, " matches", cap);
    } else {
        find_itoa(a, 12, sbx_find_idx_sh + 1); find_itoa(b, 12, sbx_find_total_sh);
        scopy(dst, a, cap); scat(dst, "/", cap); scat(dst, b, cap);
    }
}

/* B-1: crash page. Rendered in place of a page whose JS hit the
   watchdog (30 s), the 64 MiB memory quota, or the stack limit. The
   address bar keeps the crashed URL; reload / any navigation builds
   a fresh runtime. Wording is deliberately plain: B-1 is
   fault-domain isolation, NOT a security sandbox -- nothing here
   claims the page was contained. */

static void browser_load_inner(const char *url) {
    /* O213 Fix E: HSTS — the address-bar nav goes through the async DLP
     * (net_dl_submit), not fetch_url, so the hop-top upgrades in
     * fetch_url/fetch_binary never see it (round-2 B5b: table loaded
     * n=1, yet the http nav went out plain with no upgrade line).
     * Apply the upgrade here, at the nav choke point every navigation
     * funnels through. Rebinding the parameter keeps the rest of the
     * function (about:/file:// handling, DLP submit) unchanged. */
    char nav_url[2048];
    scopy(nav_url, url, sizeof(nav_url));
    {
        char up[2048];
        if (hsts_upgrade_url(nav_url, up, sizeof(up))) scopy(nav_url, up, sizeof(nav_url));
    }
    url = nav_url;
    find_open = false; find_edit = false; /* o201: any page load drops the find bar (host flags; the highlight is cleared by the renderer's DOC handler) */
    scopy(cur_url, url, 512);
    sbx_host_crashed = false;   /* B-1: fresh page, fresh runtime (host shadow; the renderer clears its own flag in the DOC handler) */
    serial_text("[BROWSE] open "); serial_text(cur_url); serial_text("\r\n");
    if (!in_script_nav) nav_chain = 0;
    in_script_nav = false;
    /* fresh-page setup (patches/js_dirty/scripts/diag) lives in the
       renderer's DOC handler now; the host must not touch it */
    if (id_eq(url, "about:lxkill")) {
        /* Stage 5 test hook: kill the LX renderer; the next beat
           detects LX-DEAD and respawns with the crash page. */
        if (sbx_lx_mode() && sbx_lx_kill())
            serial_text("[SBX] LX-KILL sent\r\n");
        else
            serial_text("[SBX] LX-KILL no-renderer\r\n");
        return;
    }
    if (id_eq(url, "about:lxscroll")) {
        /* Stage 5 test hook: synthetic INPUT_SCROLL (PS/2 has no wheel
           injection); scrolls the current page down 3 lines. */
        sbx_host_send_scroll(3);
        serial_text("[SBX] LX-SCROLL sent\r\n");
        return;
    }
    if (id_eq(url, "about:bookmarks")) { show_bookmarks_page(); return; }
    if (ci_n_eq(url, "about:bookmarks-del-")) { bkm_del_action(url); show_bookmarks_page(); return; }
    if (id_eq(url, "about:history")) { show_history_page(); return; }
    if (id_eq(url, "about:history-clear")) { hist_clear(); show_history_page(); return; }
    if (id_eq(url, "about:downloads")) { show_downloads_page(); return; }
    if (ci_n_eq(url, "about:downloads-cancel-")) { dl_cancel_action(url); show_downloads_page(); return; }
    if (ci_n_eq(url, "about:")) { load_start(); return; }
    if (ci_n_eq(url, "file://")) {
        /* o200: directory listing (the "Open Downloads folder" target
           for about:downloads). A directory is rendered as a real
           listing page -- files link to file://<path>, subdirectories
           to file://<path>/ -- never a placeholder. */
        {
            bool isdir = false; u32 fsz = 0;
            if (fs_path_info(url + 7, &isdir, &fsz) && isdir) {
                char *dst = (char *)page;
                int cap = (int)PAGE_CAP - 1, o = 0;
                const char *h = "<html><head><title>Directory</title></head><body><h1>";
                while (*h && o < cap - 1) dst[o++] = *h++;
                const char *dp = url + 7;
                for (int j = 0; dp[j] && o < cap - 1; j++) dst[o++] = dp[j];
                const char *h2 = "</h1>";
                while (*h2 && o < cap - 1) dst[o++] = *h2++;
                fat32_dirent_t de;
                for (u32 li = 0; li < 512; li++) {
                    if (!fs_list(url + 7, li, &de)) break;
                    const char *nm = de.name; u64 sz = de.size; bool idir = (de.attr & 0x10) != 0;
                    const char *p1 = "<p><a href=\"file://";
                    while (*p1 && o < cap - 1) dst[o++] = *p1++;
                    const char *bp = url + 7;
                    for (int j = 0; bp[j] && o < cap - 1; j++) dst[o++] = bp[j];
                    if (url[7] && url[slen(url) - 1] != '/') { if (o < cap - 1) dst[o++] = '/'; }
                    for (int j = 0; nm[j] && o < cap - 1; j++) dst[o++] = nm[j];
                    if (idir) { if (o < cap - 1) dst[o++] = '/'; }
                    const char *p2 = "\">";
                    while (*p2 && o < cap - 1) dst[o++] = *p2++;
                    for (int j = 0; nm[j] && o < cap - 1; j++) dst[o++] = nm[j];
                    if (idir) { const char *ds = "/"; while (*ds && o < cap - 1) dst[o++] = *ds++; }
                    else {
                        const char *p3 = " (";
                        while (*p3 && o < cap - 1) dst[o++] = *p3++;
                        hist_dec(dst, cap, &o, (u32)sz);
                        const char *p4 = " bytes)";
                        while (*p4 && o < cap - 1) dst[o++] = *p4++;
                    }
                    const char *p5 = "</a></p>";
                    while (*p5 && o < cap - 1) dst[o++] = *p5++;
                }
                const char *f = "</body></html>";
                while (*f && o < cap - 1) dst[o++] = *f++;
                dst[o] = 0;
                pagelen = (u32)o;
                sbx_host_send_doc(cur_url);
                scopy(status, "Directory listing", 96);
                serial_text("[BROWSE] loaded bytes="); serial_hex32(pagelen); serial_text("\r\n");
                return;
            }
        }
        u64 got = 0;
        if (fs_read_file(url + 7, page, PAGE_CAP - 1, &got)) {
            pagelen = (u32)got; page[pagelen] = 0;
            sbx_host_send_doc(cur_url);
            if (!sbx_host_crashed) scopy(status, "Loaded from disk", 96);
        } else {
            scopy((char *)page, "<h1>File not found</h1><p>The file in the file:// URL does not exist.</p>", PAGE_CAP);
            pagelen = slen(page);
            sbx_host_send_doc(cur_url);
            scopy(status, "file: not found", 96);
        }
        return;
    }
    char u[512];
    /* o210-fix1: h2c:// passes through -- the dlp pump is http-only
       (net_dl_submit rejects non-http://), so an h2c nav falls to the
       synchronous fetch_url path and fetch_once routes it to net_h2c_get. */
    if (!ci_n_eq(url, "http://") && !ci_n_eq(url, "https://") && !ci_n_eq(url, "h2c://")) {
        scopy(u, "http://", 512); scat(u, url, 512);
    } else scopy(u, url, 512);
    bool https = is_https(u);
    scopy(status, https ? "Loading (HTTPS)..." : "Loading...", 96);
    wm_redraw();
    /* o200: HTTP(S) GET navigations go through the async download
       pump (net_dl_pump, driven from browser_tick). The page body is
       drained into nav_sink under a generation guard; whether the
       response is a page or a download is decided at header time by
       http_drain, and browser_dl_settle() (same beat, after
       jsdom_pump) renders the page or shows the o187 completion page.
       The pump table is full (4 records) only under heavy parallel
       load; then fall back to the synchronous fetch_url path so the
       navigation still completes. */
    int slot = dl_find_free();
    int tag = -1;
    if (slot >= 0 && !https) {
        /* o200: compute the next generation first and commit it only
           on a successful submit -- a failed submit (pump full) must
           not invalidate the sink of a navigation still in flight. */
        int gen = nav_sink_gen + 1;
        tag = net_dl_submit(u, 0, true, nav_sink, (void *)(uptr)gen);
        if (tag >= 0) { nav_sink_gen = gen; nav_sink_off = 0; }
    }
    if (tag >= 0) {
        dl_rec_t *r = &dls[slot];
        dl_bzero(r, 0, sizeof(*r));
        r->used = true;
        scopy(r->url, u, 256);
        r->status = DL_ST_IN_PROGRESS;
        r->ts = (u32)(sched_ticks_count() / 100);
        r->tag = tag;
        r->is_nav = true;
        ndl = 0;
        for (int i = 0; i < DL_MAX; i++) if (dls[i].used) ndl++;
        dl_nav_tag = tag;
        dl_save();
        scopy(status, "Loading...", 96);
        return;
    }
    int st = 0;
    dl_result_t dl;
    dl.active = false; dl.failed = false; dl.filename[0] = 0; dl.path[0] = 0; dl.sha[0] = 0; dl.bytes = 0;
    if (fetch_url(u, &st, &dl, 0)) {
        if (dl.active) { show_download_page(&dl, st); return; }
        sbx_host_send_doc(cur_url);
        if (https) scopy(status, net_https_unpinned() ? "HTTPS loaded (unverified, TOFU)" : "HTTPS loaded (certificate verified)", 96);
        else if (st == 200 || st == 0) set_status_loaded();
        else {
            scopy(status, "HTTP ", 96);
            int v = st, i = 0, o = slen(status); char rev[8];
            while (v) { rev[i++] = (char)('0' + v % 10); v /= 10; }
            if (!i) rev[i++] = '0';
            while (i) status[o++] = rev[--i];
            status[o] = 0;
        }
        serial_text("[BROWSE] loaded bytes="); serial_hex32(pagelen); serial_text("\r\n");
#if FONT_VECTOR
        ttf_stats_print();   /* o176: glyph cache hits/miss/bytes */
#endif
    } else if (https) {
        const char *e = net_https_error();
        scopy((char *)page, "<h1>HTTPS load failed</h1><p>The TLS handshake or transfer failed.</p><p>Error: ", PAGE_CAP);
        int pl = slen(page);
        if (e) { int q = 0; while (e[q] && pl < PAGE_CAP - 64) page[pl++] = e[q++]; page[pl] = 0; }
        scat((char *)page, "</p>", PAGE_CAP);
        pagelen = slen(page);
        sbx_host_send_doc(cur_url);
        scopy(status, "Error: TLS failed", 96);
    } else {
        scopy((char *)page, "<h1>Load failed</h1><p>Could not fetch this page. Check the URL and the network (try ping in the kernel shell).</p>", PAGE_CAP);
        pagelen = slen(page);
        sbx_host_send_doc(cur_url);
        scopy(status, "Error: fetch failed", 96);
    }
}
extern void js_lock(void);
extern void js_unlock(void);
static void browser_load(const char *url) { browser_load_inner(url); }
/* ---------------- o197: persistent history helpers ---------------- */
static void hist_state_ensure(void) {
    if (g_hist_magic == HISTPERSIST_MAGIC) return;
    g_hist_magic = HISTPERSIST_MAGIC;
    hpos = -1; hcount = 0; hist_loaded = 0;
}
static bool hist_url_eq(const char *a, const char *b) {
    int i = 0; while (a[i] && a[i] == b[i]) i++; return a[i] == b[i];
}
static void hist_save(void) {
    hist_state_ensure();
    if (!hist_loaded) return; /* never clobber disk before first load */
    if (!webdata_save("/WEBDATA/HIST.DB", "HST1", (u32)hcount, (u32)sizeof(hist_rec_t), hist, hist_scratch, sizeof(hist_scratch)))
        serial_text("[HIST] save FAILED\r\n");
}
static void hist_load(void) {
    hist_state_ensure();
    if (hist_loaded) return;
    hist_loaded = 1;
    u32 n = 0;
    int r = webdata_load("/WEBDATA/HIST.DB", "HST1", (u32)sizeof(hist_rec_t), HIST_MAX, hist, &n, hist_scratch, sizeof(hist_scratch));
    if (r == 1) {
        hcount = (int)n; hpos = hcount; /* current page (about:start) is not in the stack */
        serial_text("[HIST] load ok n="); serial_hex32(n); serial_text("\r\n");
    } else {
        hcount = 0; hpos = 0;
        if (r < 0) serial_text("[HIST] load corrupt, empty\r\n");
        else serial_text("[HIST] load no file, empty\r\n");
    }
}
static int hist_push(const char *url) {
    /* returns the index pushed, or -1 when nothing was pushed */
    hist_state_ensure();
    if (ci_n_eq(url, "about:")) return -1;
    if (hpos < hcount - 1) hcount = hpos + 1;
    hist_rec_t *rec;
    if (hcount < HIST_MAX) { rec = &hist[hcount]; hpos = hcount++; }
    else {
        for (int i = 0; i < HIST_MAX - 1; i++) hist[i] = hist[i + 1];
        rec = &hist[HIST_MAX - 1]; hpos = HIST_MAX - 1;
    }
    scopy(rec->url, url, 256);
    rec->title[0] = 0;
    rec->ts = (u32)rtc_epoch_now();
    return hpos;
}
static void hist_fill_title(int idx, const char *url) {
    if (idx < 0 || idx >= hcount) return;
    if (!hist_url_eq(hist[idx].url, url)) return; /* a script nav pushed past it */
    scopy(hist[idx].title, sbx_title_sh[0] ? sbx_title_sh : url, 64);
}
static void hist_clear(void) {
    hist_state_ensure();
    hcount = 0; hpos = 0;
    hist_save();
    serial_text("[HIST] cleared\r\n");
}
/* ---------------- o198: bookmarks ---------------- */
static void bkm_state_ensure(void) {
    if (g_bkm_magic == BKMPERSIST_MAGIC) return;
    g_bkm_magic = BKMPERSIST_MAGIC;
    nbkm = 0; bkm_loaded = 0;
}
static bool bkm_url_eq(const char *a, const char *b) {
    /* stored URLs are truncated to 255 chars by scopy; compare up to
       the truncation point so a long cur_url never falsely matches */
    int i = 0; while (i < 255 && a[i] && a[i] == b[i]) i++;
    return a[i] == b[i];
}
static void bkm_save(void) {
    bkm_state_ensure();
    if (!bkm_loaded) return; /* never clobber disk before first load */
    if (!webdata_save("/WEBDATA/BKM.DB", "BKM1", (u32)nbkm, (u32)sizeof(hist_rec_t), bkm, bkm_scratch, sizeof(bkm_scratch)))
        serial_text("[BKM] save FAILED\r\n");
}
static void bkm_load(void) {
    bkm_state_ensure();
    if (bkm_loaded) return;
    bkm_loaded = 1;
    u32 n = 0;
    int r = webdata_load("/WEBDATA/BKM.DB", "BKM1", (u32)sizeof(hist_rec_t), BKM_MAX, bkm, &n, bkm_scratch, sizeof(bkm_scratch));
    if (r == 1) {
        nbkm = (int)n;
        serial_text("[BKM] load ok n="); serial_hex32(n); serial_text("\r\n");
    } else {
        nbkm = 0;
        if (r < 0) serial_text("[BKM] load corrupt, empty\r\n");
        else serial_text("[BKM] load no file, empty\r\n");
    }
}
static int bkm_find(const char *url) {
    bkm_state_ensure();
    for (int i = 0; i < nbkm; i++) if (bkm_url_eq(bkm[i].url, url)) return i;
    return -1;
}
static int bkm_add(const char *url) {
    /* returns the index added, or the existing index on duplicate */
    bkm_state_ensure();
    if (!ci_n_eq(url, "http://") && !ci_n_eq(url, "https://")) return -1;
    int ex = bkm_find(url);
    if (ex >= 0) {
        serial_text("[BKM] dup n="); serial_hex32((u32)nbkm); serial_text("\r\n");
        return ex;
    }
    hist_rec_t *rec;
    if (nbkm < BKM_MAX) { rec = &bkm[nbkm]; nbkm++; }
    else {
        for (int i = 0; i < BKM_MAX - 1; i++) bkm[i] = bkm[i + 1];
        rec = &bkm[BKM_MAX - 1];
    }
    scopy(rec->url, url, 256);
    scopy(rec->title, sbx_title_sh[0] ? sbx_title_sh : url, 64);
    rec->ts = (u32)rtc_epoch_now();
    bkm_save();
    serial_text("[BKM] add n="); serial_hex32((u32)nbkm); serial_text("\r\n");
    return nbkm - 1;
}
static void bkm_remove(int idx) {
    bkm_state_ensure();
    if (idx < 0 || idx >= nbkm) return;
    for (int i = idx; i < nbkm - 1; i++) bkm[i] = bkm[i + 1];
    nbkm--;
    bkm_save();
    serial_text("[BKM] del n="); serial_hex32((u32)nbkm); serial_text("\r\n");
}
static void bkm_toggle(void) {
    /* toolbar star: add the current page, or remove it when already
       bookmarked. Only http(s) pages are bookmarkable; about:/file:
       pages get a status note and no-op. Never navigates. */
    editing = false;
    if (!ci_n_eq(cur_url, "http://") && !ci_n_eq(cur_url, "https://")) {
        scopy(status, "Cannot bookmark this page", 96);
        serial_text("[BKM] toggle not bookmarkable\r\n");
        return;
    }
    int ex = bkm_find(cur_url);
    if (ex >= 0) { bkm_remove(ex); scopy(status, "Bookmark removed", 96); }
    else { bkm_add(cur_url); scopy(status, "Bookmarked", 96); }
}
static void bkm_del_action(const char *url) {
    /* url = "about:bookmarks-del-<idx>" (array index, stable across
       the newest-first display order) */
    const char *p = url + 20; /* strlen("about:bookmarks-del-") */
    int idx = 0, any = 0;
    while (*p >= '0' && *p <= '9') { idx = idx * 10 + (*p - '0'); p++; any = 1; }
    if (any) bkm_remove(idx);
}
static void browser_navigate(const char *url) {
    char resolved[512];
    /* o200 B10: file:// links (about:downloads folder / Open file)
       must pass through -- without this the folder link mangles to
       "http://file:///DOWNLOADS/" (run6 serial line 3333).
       o210-fix1: h2c:// likewise -- without this a typed h2c:// URL
       mangles to "http://h2c://..." and DNS-resolves host "h2c"
       (o210 run1 B1-B4/B6 serial lines 882-885). */
    if (!ci_n_eq(url, "http://") && !ci_n_eq(url, "https://") && !ci_n_eq(url, "about:") && !ci_n_eq(url, "file://") && !ci_n_eq(url, "h2c://")) {
        scopy(resolved, "http://", 512); scat(resolved, url, 512);
    } else scopy(resolved, url, 512);
    /* o203-F2: a fresh navigation is not a tab switch -- drop any
       pending scroll restore left over from an earlier switch. */
    tab_scroll_pending = -1;
    int idx = hist_push(resolved);
    browser_load(resolved);
    if (idx >= 0) { hist_fill_title(idx, resolved); hist_save(); }
}
static void browser_back(void) { if (hpos > 0) { hpos--; browser_load(hist[hpos].url); } }
static void browser_forward(void) { if (hpos < hcount - 1) { hpos++; browser_load(hist[hpos].url); } }

/* ---------------- o199: multi-tab core ---------------- */
static void tab_state_ensure(void) {
    if (g_tab_magic == TABPERSIST_MAGIC) return;
    g_tab_magic = TABPERSIST_MAGIC;
    ntab = 1; cur_tab = 0;
    tabs[0].used = true;
    scopy(tabs[0].url, "about:start", 2048);
    tabs[0].title[0] = 0;
    for (int i = 0; i < HIST_MAX; i++) tabs[0].hist[i] = hist[i];
    tabs[0].hpos = hpos; tabs[0].hcount = hcount;
    tabs[0].scroll = 0;
}
static void tab_save_cur(void) {
    tab_state_ensure();
    tab_t *t = &tabs[cur_tab];
    scopy(t->url, cur_url, 2048);
    scopy(t->title, sbx_title_sh, 128);
    for (int i = 0; i < HIST_MAX; i++) t->hist[i] = hist[i];
    t->hpos = hpos; t->hcount = hcount;
    t->scroll = sbx_scroll_sh;
}
static void tab_restore_cur(void) {
    tab_t *t = &tabs[cur_tab];
    for (int i = 0; i < HIST_MAX; i++) hist[i] = t->hist[i];
    hpos = t->hpos; hcount = t->hcount;
}
static void tab_label(int idx, char *dst, int cap) {
    /* active tab prefers the live page title; otherwise the saved
       title; otherwise the URL with the scheme stripped. */
    tab_t *t = &tabs[idx];
    const char *s;
    if (idx == cur_tab && sbx_title_sh[0]) s = sbx_title_sh;
    else if (t->title[0]) s = t->title;
    else {
        s = t->url;
        if (ci_n_eq(s, "http://")) s += 7;
        else if (ci_n_eq(s, "https://")) s += 8;
    }
    int i = 0;
    while (s[i] && i < cap - 1) { dst[i] = s[i]; i++; }
    dst[i] = 0;
}
static void tab_switch(int idx) {
    tab_state_ensure();
    if (idx < 0 || idx >= ntab || idx == cur_tab) return;
    tab_save_cur();
    editing = false;
    cur_tab = idx;
    tab_restore_cur();
    hist_save(); /* HIST.DB always mirrors the active tab */
    if (sbx_tab_live_activate(tabs[cur_tab].url)) {
        /* o219: page still live in its renderer session -- no reload,
           no scroll restore (the renderer kept its own scroll). */
        serial_text("[TAB] switch cur="); serial_hex32((u32)cur_tab);
        serial_text(" scroll="); serial_hex32((u32)tabs[cur_tab].scroll);
        serial_text(" url="); serial_text(cur_url); serial_text("\r\n");
        wm_redraw();
        return;
    }
    browser_load(tabs[cur_tab].url);
    /* o203-F2 (stage 3): the scroll restore is deferred to the
       NAV_DONE handler (URL-guarded, via SBX_SCROLL_TO); the host
       no longer writes scroll_lines directly. */
    tab_scroll_pending = tabs[cur_tab].scroll;
    if (tab_scroll_pending < 0) tab_scroll_pending = 0;
    scopy(tab_scroll_pending_url, cur_url, 512);
    serial_text("[TAB] switch cur="); serial_hex32((u32)cur_tab);
    serial_text(" scroll="); serial_hex32((u32)tabs[cur_tab].scroll);
    serial_text(" url="); serial_text(cur_url); serial_text("\r\n");
    wm_redraw();
}
static void tab_new(void) {
    tab_state_ensure();
    if (ntab >= TAB_MAX) {
        scopy(status, "Tab limit reached (8)", 96);
        serial_text("[TAB] limit n="); serial_hex32((u32)ntab); serial_text("\r\n");
        wm_redraw();
        return;
    }
    tab_save_cur();
    editing = false;
    tab_t *t = &tabs[ntab];
    t->used = true;
    scopy(t->url, "about:start", 2048);
    t->title[0] = 0;
    for (int i = 0; i < HIST_MAX; i++) { t->hist[i].url[0] = 0; t->hist[i].title[0] = 0; t->hist[i].ts = 0; }
    t->hpos = 0; t->hcount = 0; t->scroll = 0;
    cur_tab = ntab; ntab++;
    tab_restore_cur();
    hist_save();
    browser_load("about:start");
    serial_text("[TAB] new n="); serial_hex32((u32)ntab);
    serial_text(" cur="); serial_hex32((u32)cur_tab); serial_text("\r\n");
    wm_redraw();
}
static void tab_close(int idx) {
    tab_state_ensure();
    if (idx < 0 || idx >= ntab) return;
    editing = false;
    if (ntab == 1) {
        /* last tab: reset to about:start and keep the tab -- there is
           no window-close path for the browser (only the X button). */
        tab_t *t = &tabs[0];
        scopy(t->url, "about:start", 2048);
        t->title[0] = 0;
        for (int i = 0; i < HIST_MAX; i++) { t->hist[i].url[0] = 0; t->hist[i].title[0] = 0; t->hist[i].ts = 0; }
        t->hpos = 0; t->hcount = 0; t->scroll = 0;
        cur_tab = 0;
        tab_restore_cur();
        hist_save();
        browser_load("about:start");
        serial_text("[TAB] close last -> reset n=1\r\n");
        wm_redraw();
        return;
    }
    bool closing_active = (idx == cur_tab);
    int old_cur = cur_tab;
    for (int i = idx; i < ntab - 1; i++) tabs[i] = tabs[i + 1];
    ntab--;
    if (closing_active) {
        if (cur_tab >= ntab) cur_tab = ntab - 1;
        tab_restore_cur();
        hist_save();
        if (!sbx_tab_live_activate(tabs[cur_tab].url)) {
            browser_load(tabs[cur_tab].url);
            /* o203-F2 (stage 3): same deferred restore as tab_switch. */
            tab_scroll_pending = tabs[cur_tab].scroll;
            if (tab_scroll_pending < 0) tab_scroll_pending = 0;
            scopy(tab_scroll_pending_url, cur_url, 512);
        }
    } else if (old_cur > idx) {
        cur_tab = old_cur - 1;
    }
    serial_text("[TAB] close idx="); serial_hex32((u32)idx);
    serial_text(" n="); serial_hex32((u32)ntab);
    serial_text(" cur="); serial_hex32((u32)cur_tab); serial_text("\r\n");
    wm_redraw();
}

/* ---------------- O41-3b: script execution + DOM API for jsdom ---------------- */

/* stage 3: jsdom reads the page URL from the renderer thread; the
   renderer's copy (sbx_cur_url, set per DOC) is the current page,
   while the host's cur_url may already point at the next navigation. */

/* Periodic pump from the desktop beat thread: fires due JS timers and
   applies pending patches even when the browser window is idle (no
   renders are happening to drive jsdom_pump). */
/* ---- host-side IPC plumbing (stage 3) ----
 * The host (shell + beat) sends H->R messages and drains R->H frames.
 * All sends go through sbx_host_send / sbx_host_send_doc, serialised
 * by the sbx send mutex (sleeping, js_lock-shaped, no owner-steal:
 * a sender holds it only for one bounded ring_send, and the renderer
 * drains without it, so a sleeping holder always makes progress).
 * The drain runs on the present thread (sbx-present, GPU accel B);
 * the beat thread only performs a redraw the drain deferred. */
static void sbx_send_lock(void) {
    int me = sched_current_tid();
    for (;;) {
        while (__sync_lock_test_and_set(&sbx_send_gate, 1)) { }
        if (sbx_send_owner == me) { sbx_send_depth++; __sync_lock_release(&sbx_send_gate); return; }
        if (sbx_send_owner == -1) { sbx_send_owner = me; sbx_send_depth = 1; __sync_lock_release(&sbx_send_gate); return; }
        __sync_lock_release(&sbx_send_gate);
        thread_sleep_ticks(1);
    }
}
static void sbx_send_unlock(void) {
    while (__sync_lock_test_and_set(&sbx_send_gate, 1)) { }
    if (sbx_send_owner == sched_current_tid() && --sbx_send_depth <= 0) { sbx_send_depth = 0; sbx_send_owner = -1; }
    __sync_lock_release(&sbx_send_gate);
}
void sbx_host_send(u32 type, const u8 *payload, u32 plen) {
    sbx_host_send_sess(sbx_lx_active_sess(), type, payload, plen);
}
void sbx_host_send_sess(int sess, u32 type, const u8 *payload, u32 plen) {
    u32 n, seq;
    sbx_send_lock();
    /* Per-session H->R sequence (the renderer's tripwire is per
       channel); loopback mode keeps the old global sequence. */
    seq = (sess < 0) ? sbx_seq_hr++ : sbx_lx_seq_next(sess);
    n = sbx_frame_encode(sbx_host_tx_buf, sizeof(sbx_host_tx_buf), type, seq, payload, plen);
    if (!n) {
        sbx_send_unlock();
        serial_text("[SBX] HOST-SEND-FAIL type="); serial_hex32(type); serial_text("\r\n");
        return;
    }
    if (sess < 0) sbx_chan_send_hr(sbx_host_tx_buf, n);
    else sbx_lx_send_hr_sess(sess, sbx_host_tx_buf, n);
    sbx_send_unlock();
}
/* ---- step 4: per-site sessions ----
 * The DOC choke point routes each navigation to its site's renderer.
 * Origin = scheme://host[:port] (about:/file: collapse to the scheme).
 * A fresh page for a known session clears its crash shadow. */
static void sbx_sess_origin_of(const char *url, char *out, u32 cap) {
    url_parts_t up;
    u32 i = 0, j;
    out[0] = 0;
    if (!url || !url_parse(url, &up) || !up.ok) return;
    for (j = 0; up.scheme[j] && i + 1 < cap; j++) out[i++] = up.scheme[j];
    if (up.host[0]) {
        if (i + 3 < cap) { out[i++] = ':'; out[i++] = '/'; out[i++] = '/'; }
        for (j = 0; up.host[j] && i + 1 < cap; j++) out[i++] = up.host[j];
        if (up.port) {
            char digits[8];
            int nd = 0, v = up.port;
            if (i + 1 < cap) out[i++] = ':';
            if (v == 0) { if (i + 1 < cap) out[i++] = '0'; }
            else {
                while (v > 0 && nd < 7) { digits[nd++] = (char)('0' + (v % 10)); v /= 10; }
                while (nd > 0 && i + 1 < cap) out[i++] = digits[--nd];
            }
        }
    }
    out[i] = 0;
}
/* A freshly spawned session starts with a clean decoder (a previous
   occupant of the slot may have left a partial frame behind). */
static void sbx_sess_spawned(int sess) {
    if (sess < 0) return;
    sbx_host_dec_lx[sess].expect_seq = 0;
    sbx_dec_reset(&sbx_host_dec_lx[sess]);
}
/* Make sess the visible session: mirror its shadows to the host
   globals, repaint its pixels when it has presented before, and prod
   it for a fresh PRESENT (VIEWPORT + TICK). */
static void sbx_sess_activate(int sess) {
    if (sess < 0 || !sbx_lx_sess_used(sess)) return;
    if (sess == sbx_lx_active_sess()) { sbx_lx_sess_touch(sess); return; }
    sbx_lx_activate(sess);
    sbx_host_crashed = sbx_lx_sess_crashed(sess);
    scopy(sbx_title_sh, sbx_lx_sess_title(sess), 128);
    if (sbx_lx_sess_presented(sess)) {
        sbx_present_have = 1;
        wm_redraw();
    }
    if (sbx_lx_sess_ready(sess)) {
        sbx_host_send_viewport(sbx_host_view_x, sbx_host_view_y, sbx_host_view_w, sbx_host_view_h);
        sbx_host_send_tick();
    }
}
/* o219: live tab activation. If the session for url's origin still
   holds exactly this URL as a presented, live, uncrashed page, make
   it the visible session WITHOUT a DOC reload: the renderer's DOM,
   JS state, timers and scroll survive the tab switch. Returns 1 on
   live activation, 0 when the caller must take the reload path
   (loopback mode, no session, different URL loaded, crashed/dead, or
   never presented). */
static int sbx_tab_live_activate(const char *url) {
    char origin[160];
    int sess;
    if (!sbx_lx_enabled) return 0;
    sbx_sess_origin_of(url, origin, sizeof(origin));
    if (!origin[0]) return 0;
    sess = sbx_lx_find_origin(origin);
    if (sess < 0) return 0;
    if (!sbx_lx_sess_url_eq(sess, url)) return 0;
    if (!sbx_lx_sess_presented(sess)) return 0;
    if (sbx_lx_sess_crashed(sess)) return 0;
    if (sbx_lx_sess_eof(sess) || !sbx_lx_sess_alive(sess)) return 0;
    scopy(cur_url, url, 512);
    sbx_sess_activate(sess);
    serial_text("[TAB] live sess="); serial_hex32((u32)sess);
    serial_text(" url="); serial_text(url); serial_text("\r\n");
    return 1;
}
/* Route a DOC to its site's session: reuse, adopt the warm pool, or
   spawn (evicting the LRU inactive session when full). Returns 1 when
   a live session is active for the URL, 0 when no renderer could be
   started (the caller keeps the current page). */
static int sbx_sess_ensure_for_url(const char *url) {
    char origin[160];
    int sess;
    if (!sbx_lx_enabled) return 1; /* loopback mode: no sessions */
    sbx_sess_origin_of(url, origin, sizeof(origin));
    sess = sbx_lx_find_origin(origin);
    if (sess >= 0) {
        if (!sbx_lx_sess_url_eq(sess, url)) {
            sbx_lx_sess_set_url(sess, url);
            sbx_lx_sess_set_crashed(sess, 0);
        }
        sbx_sess_activate(sess);
        return 1;
    }
    sess = sbx_lx_find_pool();
    if (sess >= 0) {
        sbx_lx_assign_origin(sess, origin);
        sbx_lx_sess_set_url(sess, url);
        sbx_lx_sess_set_crashed(sess, 0);
        sbx_sess_activate(sess);
        return 1;
    }
    sess = sbx_lx_start_sess(origin);
    if (sess < 0) {
        serial_text("[SBX] SESS-NO-RENDERER\r\n");
        return 0;
    }
    sbx_sess_spawned(sess);
    sbx_lx_sess_set_url(sess, url);
    sbx_sess_activate(sess);
    return 1;
}
static void sbx_host_send_doc(const char *url) {
    int sess;
    /* Step 4: route to the site's session first (reuse / adopt the
       warm pool / spawn). A spawn failure leaves the current page. */
    if (!sbx_sess_ensure_for_url(url)) return;
    sess = sbx_lx_active_sess();
    /* The LX renderer is not ready until its HELLO; hold the DOC and
       send it from the drain's HELLO case (cur_url/pagelen already
       hold the latest page, so a later nav just overwrites the
       pending one). Loopback mode is always ready. */
    if (sess >= 0 && !sbx_lx_sess_ready(sess)) { sbx_lx_sess_set_pend_doc(sess, 1); return; }
    u32 url_len = (u32)slen(url);
    u32 doc_len = pagelen;
    u32 plen;
    sbx_w_t w;
    /* Stage 5: attach the page origin's cookies (the renderer caches
       them; document.cookie reads the cache). Empty when none. */
    char ck_buf[1024];
    u32 ck_len = 0;
    {
        url_parts_t up;
        if (url_parse(url, &up) && up.ok) {
            bool sec = up.scheme[0] == 'h' && up.scheme[1] == 't' && up.scheme[2] == 't' &&
                       up.scheme[3] == 'p' && up.scheme[4] == 's';
            ck_len = net_cookie_document(up.host, up.path, sec, ck_buf, sizeof(ck_buf));
            if (ck_len >= sizeof(ck_buf)) ck_len = 0;
        }
    }
    if (url_len > 511) url_len = 511;
    if (doc_len >= PAGE_CAP) doc_len = PAGE_CAP - 1;
    plen = 2 + url_len + 4 + doc_len + 4 + ck_len;
    /* any page load drops the find bar (host flags only; the renderer
       clears its highlight in the DOC handler) */
    find_open = false; find_edit = false;
    sbx_send_lock();
    sbx_w_init(&w, sbx_host_tx_buf + SBX_HDR_LEN, sizeof(sbx_host_tx_buf) - SBX_HDR_LEN);
    sbx_w_u16(&w, (u16)url_len);
    sbx_w_bytes(&w, url, url_len);
    sbx_w_u32(&w, doc_len);
    sbx_w_bytes(&w, page, doc_len);
    sbx_w_u32(&w, ck_len);
    if (ck_len) sbx_w_bytes(&w, ck_buf, ck_len);
    if (w.err || w.len != plen) {
        sbx_send_unlock();
        serial_text("[SBX] DOC-ENCODE-FAIL\r\n");
        return;
    }
    sbx_w_init(&w, sbx_host_tx_buf, SBX_HDR_LEN);
    sbx_w_u32(&w, SBX_MAGIC);
    sbx_w_u32(&w, SBX_NAV_DOC);
    sbx_w_u32(&w, plen);
    sbx_w_u32(&w, (sess < 0) ? sbx_seq_hr++ : sbx_lx_seq_next(sess));
    if (sess < 0) sbx_chan_send_hr(sbx_host_tx_buf, SBX_HDR_LEN + plen);
    else sbx_lx_send_hr_sess(sess, sbx_host_tx_buf, SBX_HDR_LEN + plen);
    sbx_send_unlock();
    serial_text("[SBX] DOC url="); serial_text(url);
    if (sess >= 0) { serial_text(" sess="); serial_hex32((u32)sess); }
    serial_text(" bytes="); serial_hex32(doc_len); serial_text("\r\n");
    sbx_present_log_arm = 1; /* next PRESENT is a new page's first frame: log it */
}
static void sbx_host_send_tick(void) {
    u8 pl[4]; sbx_w_t w;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u32(&w, (u32)sched_ticks_count());
    if (!w.err) sbx_host_send(SBX_TICK, pl, w.len);
}
static void sbx_host_send_viewport(int vx, int vy, int vw, int vh) {
    u8 pl[8]; sbx_w_t w;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u16(&w, (u16)vx); sbx_w_u16(&w, (u16)vy); sbx_w_u16(&w, (u16)vw); sbx_w_u16(&w, (u16)vh);
    if (!w.err) sbx_host_send(SBX_VIEWPORT, pl, w.len);
}
static void sbx_host_send_click(int rx, int ry) {
    u8 pl[8]; sbx_w_t w;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u16(&w, (u16)rx); sbx_w_u16(&w, (u16)ry); sbx_w_u8(&w, 1);
    if (!w.err) sbx_host_send(SBX_INPUT_CLICK, pl, w.len);
}
static void sbx_host_send_key(u8 code, u8 mods) {
    u8 pl[2]; sbx_w_t w;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u8(&w, code); sbx_w_u8(&w, mods);
    if (!w.err) sbx_host_send(SBX_INPUT_KEY, pl, w.len);
}
static void sbx_host_send_scroll(int delta) {
    u8 pl[4]; sbx_w_t w;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u32(&w, (u32)delta);
    if (!w.err) sbx_host_send(SBX_INPUT_SCROLL, pl, w.len);
}
static void sbx_host_send_scroll_page(int dir) {
    u8 pl[4]; sbx_w_t w;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u32(&w, (u32)dir);
    if (!w.err) sbx_host_send(SBX_SCROLL_PAGE, pl, w.len);
}
static void sbx_host_send_scroll_to(u32 line) {
    u8 pl[4]; sbx_w_t w;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u32(&w, line);
    if (!w.err) sbx_host_send(SBX_SCROLL_TO, pl, w.len);
}
static void sbx_host_send_zoom(int pct) {
    u8 pl[2]; sbx_w_t w;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u16(&w, (u16)pct);
    if (!w.err) sbx_host_send(SBX_ZOOM, pl, w.len);
}
static void sbx_host_send_find(int op, const char *query) {
    u8 pl[1 + 128]; sbx_w_t w;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u8(&w, (u8)op);
    sbx_w_str(&w, query ? query : "", 128);
    if (!w.err) sbx_host_send(SBX_FIND, pl, w.len);
}
static void sbx_host_send_file_commit(int form, int field, const char *path) {
    u8 pl[8 + 256]; sbx_w_t w;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u32(&w, (u32)form);
    sbx_w_u32(&w, (u32)field);
    sbx_w_str(&w, path ? path : "", 256);
    if (!w.err) sbx_host_send(SBX_FILE_COMMIT, pl, w.len);
}
static void sbx_host_find_close(void) {
    find_open = false; find_edit = false;
    sbx_host_send_find(SBX_FIND_CLOSE, "");
}
/* Host network execution of a staged form submit (see
 * sbx_submit_resolve): GET navigates; POST pushes history then loads
 * via POST (urlencoded or multipart). Mirrors the network half of the
 * old browser_submit_form. */
static void sbx_submit_perform(int method, int mp_mode, const char *target, const char *query, int nfields, const field_t *fields) {
    int hidx;
    if (method == 0) { browser_navigate(target); return; }
    hidx = hist_push(target);
    if (!mp_mode) {
        browser_load_post(target, query, (u32)slen(query));
        if (hidx >= 0) { hist_fill_title(hidx, target); hist_save(); }
        return;
    }
    {
        void *mp = net_mp_new();
        int i;
        if (!mp) { scopy(status, "Error: upload failed", 96); return; }
        for (i = 0; i < nfields; i++) {
            if (fields[i].kind == 1) {
                if (!fields[i].path[0]) continue; /* empty file field: no part */
                if (!net_mp_add_file(mp, fields[i].name, fields[i].path)) {
                    serial_text("[BROWSE] upload: file not found "); serial_text(fields[i].path); serial_text("\r\n");
                    scopy(status, "Error: file not found", 96);
                    net_mp_free(mp);
                    return;
                }
            } else if (!net_mp_add_text(mp, fields[i].name, fields[i].value)) {
                scopy(status, "Error: upload failed", 96);
                net_mp_free(mp);
                return;
            }
        }
        browser_load_post_mp(target, mp); /* consumes mp */
        if (hidx >= 0) { hist_fill_title(hidx, target); hist_save(); }
    }
}
/* GPU accel (B): replay a fresh PRESENT straight to the framebuffer
   and flush it to the scanout, without waiting for the 500ms beat.
   Only when the browser is topmost (no other window can cover the
   content rect); otherwise only the shadow is updated and the next
   render_all (on activation) replays it. Toasts are re-drawn over the
   fresh content: they are a persistent overlay and would otherwise
   stay erased until the next event-driven repaint. The present thread
   never calls wm_redraw/render_all. */
static void sbx_present_replay_and_flush(void) {
    if (!sbx_host_view_seen) return;
    if (!desktop_browser_topmost()) return;
    sbx_replay_present(sbx_host_view_x, sbx_host_view_y, sbx_host_view_w, sbx_host_view_h);
    desktop_render_toasts();
    virtio_gpu_flush();
}

static void sbx_host_on_present(int sess, sbx_dec_t *dec) {
    const u8 *pl = dec->payload;
    u32 plen = dec->plen;
    int slot;
    sbx_r_t r;
    u32 gen, scroll, nlines_v, cheight, fnm, fidx, ftot, cmdlen;
    if (sess >= 0) {
        /* Step 4: pixel PRESENT -- validate the header into the
           session's shadows; only the ACTIVE session updates the
           host shadows, logs, or redraws (a background session's
           pixels wait in its memfd until re-activation). The blit
           itself happens in sbx_replay_present, which owns the
           content geometry. */
        sbx_px_present_t px;
        if (!sbx_lx_on_present_sess(sess, pl, plen, &px)) { serial_text("[SBX] PRESENT-PX-BAD\r\n"); return; }
        sbx_present_have = 1;
        if (sess != sbx_lx_active_sess()) return;
        sbx_scroll_sh = px.scroll; sbx_find_total_sh = px.ftot; sbx_find_idx_sh = px.fidx;
        sbx_present_log_n++;
        if (sbx_present_log_n == 1 || (sbx_present_log_n % 30) == 0 || sbx_present_log_arm) {
            sbx_present_log_arm = 0;
            serial_text("[SBX] PRESENT gen="); serial_hex32(px.gen);
            serial_text(" px="); serial_hex32(px.w); serial_text("x"); serial_hex32(px.h);
            serial_text("\r\n");
        }
        sbx_present_replay_and_flush();
        return;
    }
    if (plen < SBX_PRESENT_HDR) { serial_text("[SBX] PRESENT-SHORT\r\n"); return; }
    sbx_r_init(&r, pl, SBX_PRESENT_HDR);
    gen = sbx_r_u32(&r); scroll = sbx_r_u32(&r); nlines_v = sbx_r_u32(&r); cheight = sbx_r_u32(&r);
    fnm = sbx_r_u32(&r); fidx = sbx_r_u32(&r); ftot = sbx_r_u32(&r); cmdlen = sbx_r_u32(&r);
    (void)gen; (void)nlines_v; (void)cheight; (void)fnm;
    if (SBX_PRESENT_HDR + cmdlen > plen) { serial_text("[SBX] PRESENT-LEN\r\n"); return; }
    sbx_scroll_sh = (int)scroll;
    sbx_find_total_sh = (int)ftot;
    sbx_find_idx_sh = (int)fidx;
    slot = sbx_present_active ^ 1;
    {
        u32 i, n = SBX_PRESENT_HDR + cmdlen;
        for (i = 0; i < n; i++) sbx_present_buf[slot][i] = pl[i];
        sbx_present_len[slot] = n;
    }
    sbx_present_active = slot;
    sbx_present_have = 1;
    sbx_present_replay_and_flush();
}
static void sbx_host_on_crash(int sess, sbx_dec_t *dec) {
    sbx_r_t r; u32 reason; char url[512]; char title[128];
    sbx_r_init(&r, dec->payload, dec->plen);
    reason = sbx_r_u32(&r);
    sbx_r_str(&r, url, 512);
    sbx_r_str(&r, title, 128);
    if (r.err) { serial_text("[SBX] CRASH-BAD\r\n"); return; }
    (void)url;
    if (sess >= 0) {
        sbx_lx_sess_set_crashed(sess, 1);
        sbx_lx_sess_set_title(sess, title);
        if (sess != sbx_lx_active_sess()) {
            serial_text("[SBX] CRASH sess="); serial_hex32((u32)sess);
            serial_text(" reason="); serial_hex32(reason); serial_text("\r\n");
            return;
        }
    }
    sbx_host_crashed = 1;
    scopy(sbx_title_sh, title, 128);
    scopy(status, "Page crashed", 96);
    serial_text("[SBX] CRASH reason="); serial_hex32(reason); serial_text("\r\n");
    sbx_crash_redraw_pending = 1;  /* GPU accel (B): the beat repaints; the present thread never calls render_all */
}
static void sbx_host_on_nav_done(int sess, sbx_dec_t *dec) {
    sbx_r_t r; char url[512]; char title[128]; u32 bytes; int crashed;
    sbx_r_init(&r, dec->payload, dec->plen);
    sbx_r_str(&r, url, 512);
    sbx_r_str(&r, title, 128);
    bytes = sbx_r_u32(&r);
    crashed = sbx_r_u8(&r);
    if (r.err) { serial_text("[SBX] NAV_DONE-BAD\r\n"); return; }
    if (sess >= 0) {
        sbx_lx_sess_set_title(sess, title);
        /* Background session: no hist/scroll side effects (those
           belong to the visible tab's page only). */
        if (sess != sbx_lx_active_sess()) return;
    }
    scopy(sbx_title_sh, title, 128);
    sbx_chrome_redraw_pending = 1;  /* small-gaps: tab title changed; beat repaints chrome */
    if (crashed) sbx_host_crashed = 1;
    hist_fill_title(hpos, url);
    hist_save();
    if (tab_scroll_pending >= 0) {
        if (id_eq(url, tab_scroll_pending_url)) sbx_host_send_scroll_to((u32)tab_scroll_pending);
        tab_scroll_pending = -1;
    }
    serial_text("[SBX] NAV_DONE url="); serial_text(url);
    serial_text(" bytes="); serial_hex32(bytes); serial_text("\r\n");
}
static void sbx_host_on_nav_req(sbx_dec_t *dec) {
    sbx_r_t r; char url[512];
    sbx_r_init(&r, dec->payload, dec->plen);
    sbx_r_str(&r, url, 512);
    if (r.err || !url[0]) { serial_text("[SBX] NAV_REQ-BAD\r\n"); return; }
    if (nav_chain < 8) {
        in_script_nav = true;
        nav_chain++;
        browser_navigate(url);
    }
}
static void sbx_host_on_act(sbx_dec_t *dec) {
    sbx_r_t r; int kind;
    sbx_r_init(&r, dec->payload, dec->plen);
    kind = sbx_r_u8(&r);
    if (r.err) { serial_text("[SBX] ACT-BAD\r\n"); return; }
    if (kind == SBX_ACT_SUBMIT_FORM) {
        int method = sbx_r_u8(&r);
        int mp_mode = sbx_r_u8(&r);
        char target[512]; char query[512];
        int nfields, i;
        field_t fields[MAXFIELD];
        sbx_r_str(&r, target, 512);
        sbx_r_str(&r, query, 512);
        nfields = sbx_r_u16(&r);
        if (nfields > MAXFIELD) nfields = MAXFIELD;
        for (i = 0; i < nfields; i++) {
            fields[i].kind = (u8)sbx_r_u8(&r);
            sbx_r_str(&r, fields[i].name, 32);
            sbx_r_str(&r, fields[i].value, 64);
            sbx_r_str(&r, fields[i].path, 256);
        }
        if (r.err) { serial_text("[SBX] ACT-SUBMIT-BAD\r\n"); return; }
        sbx_submit_perform(method, mp_mode, target, query, nfields, fields);
    } else if (kind == SBX_ACT_DOWNLOAD) {
        char url[512]; char name[128];
        sbx_r_str(&r, url, 512);
        sbx_r_str(&r, name, 128);
        if (r.err) { serial_text("[SBX] ACT-DL-BAD\r\n"); return; }
        browser_download(url, name);
    } else if (kind == SBX_ACT_EDIT_FILE) {
        int form = (int)sbx_r_u32(&r);
        int field = (int)sbx_r_u32(&r);
        char path[256];
        sbx_r_str(&r, path, 256);
        if (r.err) { serial_text("[SBX] ACT-EDIT-BAD\r\n"); return; }
        browser_edit_file(form, field, path);
    } else {
        serial_text("[SBX] ACT-UNKNOWN kind="); serial_hex32((u32)kind); serial_text("\r\n");
    }
}
/* Drain one channel into its decoder (sess < 0 = loopback ring). */
static void sbx_host_drain_one(int sess, sbx_dec_t *dec) {
    for (;;) {
        u32 got = (sess < 0) ? sbx_chan_recv_rh(sbx_host_rx_buf, sizeof(sbx_host_rx_buf))
                             : sbx_lx_recv_rh_sess(sess, sbx_host_rx_buf, sizeof(sbx_host_rx_buf));
        u32 off = 0;
        if (!got) break;
        while (off < got) {
            u32 consumed = 0;
            int rc = sbx_dec_feed(dec, sbx_host_rx_buf + off, got - off, &consumed);
            off += consumed;
            if (rc == 1) {
                if (dec->seq_gap) {
                    serial_text("[SBX] SEQ-GAP type="); serial_hex32(dec->type); serial_text("\r\n");
                    dec->seq_gap = 0;
                }
                switch (dec->type) {
                case SBX_PRESENT: sbx_host_on_present(sess, dec); break;
                case SBX_HELLO:
                    if (sess >= 0 && sbx_lx_on_hello_sess(sess, dec->payload, dec->plen) &&
                        sbx_lx_sess_pend_doc(sess)) {
                        sbx_lx_sess_set_pend_doc(sess, 0);
                        sbx_host_send_doc(cur_url);
                    }
                    break;
                case SBX_CRASH: sbx_host_on_crash(sess, dec); break;
                case SBX_NAV_DONE: sbx_host_on_nav_done(sess, dec); break;
                case SBX_NAV_REQ: sbx_host_on_nav_req(dec); break;
                case SBX_HOST_ACT: sbx_host_on_act(dec); break;
                case SBX_FETCH_REQ: sbx_lx_fetch_req(sess, dec->payload, dec->plen); break;
                case SBX_COOKIE_SET: sbx_lx_cookie_set(dec->payload, dec->plen); break;
                case SBX_WS_CLOSE: sbx_lx_ws_close(sess, dec->payload, dec->plen); break;
                case SBX_MEDIA_CMD: sbx_lx_media_cmd(sess, dec->payload, dec->plen); break;
                case SBX_AUD_CMD: sbx_lx_aud_cmd(sess, dec->payload, dec->plen); break;
                case SBX_AUD_DATA: sbx_lx_aud_data(sess, dec->payload, dec->plen); break;
                default:
                    serial_text("[SBX] RX-UNKNOWN type="); serial_hex32(dec->type); serial_text("\r\n");
                    break;
                }
                sbx_dec_reset(dec);
            } else if (rc < 0) {
                serial_text("[SBX] BAD-FRAME err="); serial_hex32((u32)dec->err); serial_text("\r\n");
                sbx_dec_reset(dec);
                break;
            } else {
                break; /* need more bytes */
            }
        }
    }
}
static void sbx_host_drain(void) {
    int i;
    if (!sbx_lx_enabled) { sbx_host_drain_one(-1, &sbx_host_dec); return; }
    for (i = 0; i < SBX_LX_SESS_MAX; i++) {
        if (!sbx_lx_sess_used(i)) continue;
        sbx_host_drain_one(i, &sbx_host_dec_lx[i]);
    }
}

/* GPU accel (B): present thread. Polls the renderer channel every
   ~2 ticks (20ms nominal) instead of once per 500ms beat; the drain
   is non-blocking, so an idle loop costs one empty recv per session.
   All frame handling (incl. the PRESENT replay+flush) runs here; the
   beat thread keeps the pumps, the respawn check and the flush. */
static void sbx_present_thread_fn(void *arg) {
    (void)arg;
    for (;;) {
        if (started) sbx_host_drain();
        thread_sleep_ticks(2);
    }
}
static void sbx_replay_present(int x, int y, int w, int h) {
    int idx, ox, oy;
    const u8 *buf;
    u32 len;
    sbx_r_t r;
    sbx_cmd_t c;
    (void)w; (void)h;
    if (!sbx_present_have) return;
    if (sbx_lx_mode()) {
        /* Stage 4: the memfd holds the content area (content-relative
           rows); blit it to the content rect, not the window origin,
           or the page would land 82px high over the chrome. */
        int ctop = y + 24 + 58;
        int chh = h - 24 - 58 - 18;
        if (chh < 0) chh = 0;
        sbx_lx_blit_content(x, ctop, w, chh);
        sbx_lx_video_overlay(x, ctop, w, chh);
        return;
    }
    idx = sbx_present_active;
    buf = sbx_present_buf[idx];
    len = sbx_present_len[idx];
    if (len < SBX_PRESENT_HDR) return;
    /* the frame was encoded for the viewport the renderer last saw;
       shift it to the window's current position (a move is transient:
       the next VIEWPORT re-encodes within a beat) */
    ox = x - sbx_host_view_x;
    oy = y - sbx_host_view_y;
    sbx_r_init(&r, buf + SBX_PRESENT_HDR, len - SBX_PRESENT_HDR);
    while (sbx_cmd_next(&r, &c) == 1) {
        int cx = (int)c.x + ox;
        int cy = (int)c.y + oy;
        if (cx < 0 || cy < 0) continue; /* moved off the top/left edge */
        if (c.op == SBX_CMD_RECT) {
            rect(cx, cy, c.w, c.h, c.color);
        } else if (c.op == SBX_CMD_TEXT) {
            char tmp[4096];
            u32 n = c.text_len < 4095 ? c.text_len : 4095;
            u32 i;
            for (i = 0; i < n; i++) tmp[i] = (char)c.text[i];
            tmp[n] = 0;
            txt(cx, cy, tmp, c.color);
        } else if (c.op == SBX_CMD_TEXTRUN) {
            draw_text_run(cx, cy, (const char *)c.text, (int)c.text_len, c.color, c.bold, c.px, (int)c.fam, c.ital);
        }
    }
}

/* Stage 5: host-side crash page (renderer process died). Builds the
   same HTML as the renderer's browser_show_crash_page into page[] /
   pagelen, keeps cur_url (the address bar shows the crashed URL), and
   marks the host crashed shadow. The caller respawns the renderer and
   sends this as the DOC. reason 9 = renderer process died. */
static void sbx_host_build_crash_page(void) {
    const char *why = "The page's renderer process died (crash or killed)";
    const char *h = "<html><head><title>Page crashed</title></head><body><h1>This page has crashed</h1>";
    const char *p1 = "<p>Reason: ";
    const char *p2 = "</p><p>The browser and other pages are not affected.</p><p><a href=\"";
    const char *p3 = "\">Reload this page</a></p></body></html>";
    u32 o = 0;
    u32 cap = PAGE_CAP - 1;
    while (*h && o < cap) page[o++] = *h++;
    while (*p1 && o < cap) page[o++] = *p1++;
    while (*why && o < cap) page[o++] = *why++;
    while (*p2 && o < cap) page[o++] = *p2++;
    { const char *u = cur_url; while (*u && o < cap) page[o++] = *u++; }
    while (*p3 && o < cap) page[o++] = *p3++;
    page[o] = 0;
    pagelen = o;
    sbx_host_crashed = 1;
    scopy(status, "Page crashed", 96);
    serial_text("[SBX] LX-CRASH-PAGE url="); serial_text(cur_url); serial_text("\r\n");
}

void browser_tick(void) {
    if (!started) return;
    /* GPU accel (B): the present thread drains now; the beat only
       performs a redraw the present thread deferred (crash page). */
    if (sbx_crash_redraw_pending) { sbx_crash_redraw_pending = 0; wm_redraw(); }
    if (sbx_chrome_redraw_pending) { sbx_chrome_redraw_pending = 0; wm_redraw(); }
    /* stage 3: the early-return guard read renderer state
       (jsdom_timers_pending / js_dirty / jsdom_nav_peek) -- the host
       must never read it. TICK is sent unconditionally every beat
       (~2 Hz); the renderer coalesces and pumps only when needed, and
       the net pumps below are no-ops when idle. */
    net_async_pump();   /* o182: no js_lock held here (pump takes net_rx_lock only) */
    net_ws_pump();      /* o184: WebSocket pump (takes js_lock for Parts B+C) */
    net_media_pump();   /* o192: MJPEG stream pump (takes js_lock for Parts B+C) */
    net_dl_pump();      /* o200: async download pump (takes net_rx_lock only) */
    net_dns_prefetch_pump(); /* o208: one queued dns-prefetch host per beat */
    if (sbx_lx_mode()) sbx_lx_media_pump(); /* Stage 5: host decodes + forwards media state */
    if (sbx_lx_mode()) sbx_lx_aud_host_pump(); /* audio-pcm: push DAC played state */
    else browser_video_pump();   /* o192: decode at most one pending frame per beat */
    browser_audio_pump();   /* o194: nominal playback clock + DAC chunks */
    sbx_lx_fetch_pump();  /* Stage 5: forward LX fetch headers/chunks/done */
    sbx_lx_ws_pump();     /* Stage 5: forward LX WebSocket events */
    sbx_host_send_tick();   /* renderer pumps on TICK (coalesced) */
    if (sbx_lx_enabled) {
        /* o219: background sessions pump too -- a non-visible tab's
           timers fire and its fetch promises settle while it is in
           the background. Only the active session is presented and
           input-fed (blit/input paths key on lx_active), and each
           background renderer is bounded by its own B-1 watchdog, so
           this cannot stall the beat or disturb the visible page. */
        int bi;
        for (bi = 0; bi < SBX_LX_SESS_MAX; bi++) {
            u8 pl[4]; sbx_w_t w;
            if (bi == sbx_lx_active_sess()) continue;
            if (!sbx_lx_sess_used(bi) || !sbx_lx_sess_ready(bi)) continue;
            if (sbx_lx_sess_eof(bi)) continue;
            sbx_w_init(&w, pl, sizeof(pl));
            sbx_w_u32(&w, (u32)sched_ticks_count());
            if (!w.err) sbx_host_send_sess(bi, SBX_TICK, pl, w.len);
        }
    }
    browser_dl_settle();    /* o200: settle finished downloads/navigations; sends DOC */
    /* Step 4: per-session renderer death. The ACTIVE session keeps
       the Stage 5 flow (crash page + respawn in place, throttled to
       once per 100 ticks so a renderer that dies on startup cannot
       spin the beat into a respawn loop); an inactive session is
       stopped silently (its page reloads on next visit); a dead pool
       slot is stopped and refilled lazily below. */
    if (sbx_lx_enabled) {
        int i;
        static u64 last_respawn_tick;
        static u64 last_pool_try;
        u64 now = sched_ticks_count();
        for (i = 0; i < SBX_LX_SESS_MAX; i++) {
            if (!sbx_lx_sess_used(i)) continue;
            if (!sbx_lx_sess_eof(i) && sbx_lx_sess_alive(i)) continue;
            serial_text("[SBX] LX-DEAD sess=");
            serial_hex32((u32)i);
            serial_text("\r\n");
            if (i == sbx_lx_active_sess()) {
                char origin[160];
                int nsess;
                if (now - last_respawn_tick < 100) { sbx_lx_stop_sess(i); continue; }
                last_respawn_tick = now;
                sbx_sess_origin_of(cur_url, origin, sizeof(origin));
                sbx_lx_stop_sess(i);
                sbx_host_build_crash_page();
                nsess = sbx_lx_start_sess(origin);
                if (nsess < 0) continue; /* spawn failed: retry next beat */
                sbx_sess_spawned(nsess);
                sbx_lx_sess_set_url(nsess, cur_url);
                sbx_lx_sess_set_crashed(nsess, 1);
                sbx_sess_activate(nsess);
                if (sbx_host_view_seen) {
                    /* Stage 5: the window did not move, so no geometry
                       change will ever re-send the VIEWPORT -- without
                       it the fresh renderer never encodes/PRESENTs. */
                    sbx_host_send_viewport(sbx_host_view_x, sbx_host_view_y, sbx_host_view_w, sbx_host_view_h);
                }
                sbx_host_send_doc(cur_url);
            } else {
                sbx_lx_stop_sess(i);
            }
        }
        /* Pool refill: keep one warm renderer waiting (at most one
           request per 50 ticks so a failing spawn does not spam).
           H1-FIX1: the beat thread only RAISES the request -- the
           spawn itself (ELF load, seconds under TCG) runs on the
           pool thread, or the beat would stall TICKs/drain for the
           whole spawn and the t0 timer window would starve. */
        if (sbx_lx_find_pool() < 0 && now - last_pool_try >= 50) {
            last_pool_try = now;
            lx_pool_want = 1;
        }
    }
}
/* o172: querySelector shares the CSS engine's selector parser and
   matcher (o167 3.o172: one selector dialect, not two). The chain is
   rebuilt from the box tree; previous siblings are not reconstructed
   on this path, so sibling combinators do not match here (counted
   nowhere -- the [SEL] counters describe stylesheet parsing only). */
/* ---- sandbox IPC renderer thread (step 2: local loopback) ----
 * The renderer owns layout()/DOM/page[]/jsdom state (see checkpoint
 * section 1.1). The host talks to it only through sbx messages.
 * Stage 2a skeleton: the thread starts, drains H->R frames and logs
 * them; real dispatch lands in stage 2b. */

/* forward: content encode (defined after browser_render) and
 * content click dispatch (defined after browser_click). */

/* ---- send helpers ----
 * Called AFTER js_unlock only: never block in the ring while holding
 * js_lock (its owner-steal would hand the lock to another thread).
 * sbx_tx_buf is renderer-only; sbx_flush_tx must run before any
 * sbx_send in the same dispatch (both use sbx_tx_buf). */

/* Staged host action from a content click (filled by the renderer,
 * sent after js_unlock). kind: 0 none, 1 nav, 2 submit, 3 download,
 * 4 edit-file. Submit fields are the resolved form (see 1.2). */


/* Send a staged CRASH (if show_crash_page staged one). Reads pagetitle
 * after unlock: safe because the renderer thread is the only writer
 * of pagetitle and no dispatch runs between unlock and this call. */















/* H1-FIX1: pool spawner thread. Does the slow refill spawn off the
   beat thread; polls the request flag every 10 ticks (100 ms). */
static void sbx_pool_thread_fn(void *a) {
    (void)a;
    for (;;) {
        if (lx_pool_want) {
            int pool;
            lx_pool_want = 0;
            if (sbx_lx_find_pool() < 0) {
                pool = sbx_lx_start_pool();
                if (pool >= 0) sbx_sess_spawned(pool);
            }
        }
        thread_sleep_ticks(10);
    }
}
static void sbx_rend_start(void) {
    if (sbx_rend_started || sbx_rend_tid >= 0) return;
    sbx_chan_init(); /* host inits the rings before the thread exists */
    /* stage 3: .bss is NOT zeroed -- init renderer sbx state here,
       before the thread exists (it must never re-init: the thread
       owns these once running). */
    sbx_view_x = sbx_view_y = sbx_view_w = sbx_view_h = 0;
    sbx_view_seen = 0;
    sbx_last_cols = 0;
    sbx_present_gen = 0;
    sbx_present_max_bytes = 0; sbx_present_max_cmds = 0;
    sbx_capture = 0; sbx_cmd_overflow = 0;
    sbx_seq_rh = 0; sbx_tx_len = 0; sbx_tx_ready = 0;
    sbx_crash_reason = 0; sbx_find_open = 0;
    sbx_pagelen = 0; sbx_page[0] = 0; sbx_cur_url[0] = 0; sbx_findbuf[0] = 0;
    /* Step 4: try the LX renderer first: pre-spawn one warm-pool
       renderer at startup (the first navigation adopts it, so the
       first page never waits for a spawn). When /sbxrend is missing
       or the spawn fails, fall back to the in-kernel renderer thread. */
    sbx_lx_sessions_init();
    {
        int pool = sbx_lx_start_pool();
        if (pool >= 0) {
            sbx_lx_enabled = 1;
            sbx_sess_spawned(pool);
            /* H1-FIX1: refill spawns run on this thread, never the beat. */
            thread_create("sbx-pool", sbx_pool_thread_fn, 0);
            return;
        }
    }
    sbx_lx_enabled = 0;
    thread_create("sbx-rend", sbx_rend_thread, 0);
}

void browser_ensure(void) {
    if (started) return;
    started = true;
    hist_load();
    bkm_load();
    dl_load();
    tab_state_ensure();
    /* stage 3: .bss is NOT zeroed on this boot chain -- init all sbx
       host state deterministically before the renderer starts. */
    sbx_seq_hr = 0;
    sbx_lx_enabled = 0;
    sbx_present_log_n = 0; sbx_present_log_arm = 0;
    sbx_present_active = 0;
    sbx_present_have = 0;
    sbx_present_len[0] = 0; sbx_present_len[1] = 0;
    sbx_title_sh[0] = 0;
    sbx_host_crashed = 0;
    sbx_scroll_sh = 0;
    sbx_host_view_seen = 0;
    sbx_find_total_sh = 0; sbx_find_idx_sh = -1;
    sbx_send_owner = -1; sbx_send_depth = 0; sbx_send_gate = 0;
    sbx_dec_init(&sbx_host_dec, sbx_host_dec_buf, sizeof(sbx_host_dec_buf));
    sbx_host_dec.expect_seq = 0; /* R->H seq tripwire on */
    {
        int i;
        for (i = 0; i < SBX_LX_SESS_MAX; i++) {
            sbx_dec_init(&sbx_host_dec_lx[i], sbx_host_dec_lx_buf[i], sizeof(sbx_host_dec_lx_buf[i]));
            sbx_host_dec_lx[i].expect_seq = 0;
        }
    }
    sbx_rend_start();
    /* GPU accel (B): drain PRESENTs every ~2 ticks instead of once per
       500ms beat; the thread sleeps until the browser starts. */
    thread_create("sbx-present", sbx_present_thread_fn, 0);
    browser_load("about:start");
}
const char *browser_title(void) {
    if (sbx_title_sh[0]) {
        int n = 0; const char *p = "Browser - ";
        while (*p && n < 142) titlebuf[n++] = *p++;
        for (int i = 0; sbx_title_sh[i] && n < 142; i++) titlebuf[n++] = sbx_title_sh[i];
        titlebuf[n] = 0;
        return titlebuf;
    }
    return "Browser";
}

/* ---------------- rendering ---------------- */
/* Capture is on only while the renderer thread encodes content; the
 * host's chrome drawing (same helpers, shell/beat threads) always
 * draws direct. Content-path coordinates are window-relative and
 * non-negative; values are u16 (the screen is far below 65535). */
/* o175: glyphs are drawn at their true px size by fractional
   nearest-neighbour scaling of the bitmap faces: source pixel
   (xx,yy) lands on dest span [xx*w/gw,(xx+1)*w/gw) x
   [yy*px/16,(yy+1)*px/16). At px==16/32 this is pixel-identical
   to the old integer-scale renderer (spans are exactly 1/2 px). */
/* o178: bold is now the LEVEL (0 plain, 1 = weight 500..699,
   2 = weight >= 700); fam is the family code (fontm dispatch);
   ital = 1 shears the glyph 1/4 (≈14 deg) about the cell bottom.
   Advance is NOT changed by bold/italic (documented). */
/* o178: a seg whose family/italic deviates from its line is
   "own-draw" (the base pass skips its range, the seg loop draws
   it). Mixed-family lines measure each byte in the family that
   actually draws it; single-family lines measure exactly as
   line_text_px(..., linefam[li]). s MUST be lines[li]. */
/* o178: line_text_px_run over a suffix of the line (base = the byte
   column the suffix starts at); the seg lookup is offset by base.
   line_text_px_run is the base-0 wrapper (s must be lines[li]). */
/* o178: draw the base pass of a mixed-family line as gap runs,
   skipping own-draw seg ranges (their shape would otherwise smear
   over the line family's base strike). */
static char *ime_last_buf; static int ime_last_cap;   /* s93 click drain target */
void browser_render(int x, int y, int w, int h) {
    browser_ensure();
    { char pb2[16]; int pn = ime_svc_take_pending(IME_CTX_BROWSER, pb2);   /* s93 click */
      if (pn > 0 && ime_last_buf) {
          char *buf = ime_last_buf;
          if (buf == editbuf && edit_fresh) { editbuf[0] = 0; edit_fresh = false; }
          int n = slen(buf);
          for (int j = 0; j < pn && n < ime_last_cap - 1; j++) buf[n++] = pb2[j];
          buf[n] = 0;
          if (buf == findbuf) sbx_host_send_find(SBX_FIND_SET, findbuf);
      } }
    int by = y + 24;
    rect(x + 8, by + 4, 26, 22, PANEL_C); txt(x + 14, by + 7, "<", hpos > 0 ? FG : DIMC);
    rect(x + 38, by + 4, 26, 22, PANEL_C); txt(x + 44, by + 7, ">", hpos < hcount - 1 ? FG : DIMC);
    rect(x + 68, by + 4, 26, 22, PANEL_C); txt(x + 74, by + 7, "R", FG);
    { int starred = bkm_find(cur_url); rect(x + 98, by + 4, 26, 22, PANEL_C); txt(x + 104, by + 7, starred >= 0 ? "*" : "+", starred >= 0 ? FG : DIMC); }
    rect(x + 130, by + 4, w - 138, 22, editing ? 0x002a3c4c : PANEL_C);
    const char *shown = editing ? editbuf : cur_url;
    char clipped[104]; int ci = 0;
    int maxc = (w - 146) / 8;
    int start = slen(shown) > maxc ? slen(shown) - maxc : 0;
    while (shown[start + ci] && ci < maxc && ci < 103) { clipped[ci] = shown[start + ci]; ci++; }
    if (editing && ci < 103) clipped[ci++] = '_';
    clipped[ci] = 0;
    txt(x + 136, by + 7, clipped, FG);
    /* o199: tab bar (24px). Cell width shares the bar minus the "+"
       button; active tab highlighted; last 16px of each cell is the
       close "x" zone (see browser_click). */
    {
        tab_state_ensure();
        int cellw = (w - 40 - 26) / (ntab > 0 ? ntab : 1);
        if (cellw < 40) cellw = 40;
        for (int i = 0; i < ntab; i++) {
            int tx0 = x + 8 + i * cellw;
            rect(tx0, by + 34, cellw - 2, 22, i == cur_tab ? 0x002c4258u : PANEL_C);
            char tbuf[24];
            int maxc = (cellw - 20) / 8; if (maxc < 1) maxc = 1; if (maxc > 23) maxc = 23;
            tab_label(i, tbuf, maxc + 1);
            txt(tx0 + 4, by + 37, tbuf, i == cur_tab ? TITLEFG : FG);
            txt(tx0 + cellw - 14, by + 37, "x", DIMC);
        }
        rect(x + 8 + ntab * cellw, by + 34, 26, 22, PANEL_C);
        txt(x + 8 + ntab * cellw + 9, by + 37, "+", FG);
    }
    int ctop = by + 58;   /* o199: tab bar takes 24px from the content area */
    /* stage 3: a geometry change goes to the renderer as VIEWPORT
       (it re-layouts when cols change and re-encodes); the host
       never calls layout() or reads renderer state here */
    if (!sbx_host_view_seen || x != sbx_host_view_x || y != sbx_host_view_y || w != sbx_host_view_w || h != sbx_host_view_h) {
        sbx_host_view_x = x; sbx_host_view_y = y; sbx_host_view_w = w; sbx_host_view_h = h;
        sbx_host_view_seen = 1;
        sbx_host_send_viewport(x, y, w, h);
    }
    /* stage 3: pump / script-nav / re-layout / scroll clamp /
       highlight all live in the renderer now; the host only replays
       the cached PRESENT below */
    sbx_replay_present(x, y, w, h);
    rect(x + w - 28, ctop, 20, 20, PANEL_C); txt(x + w - 22, ctop + 2, "^", FG);
    rect(x + w - 28, by + h - 44, 20, 20, PANEL_C); txt(x + w - 22, by + h - 42, "v", FG);
    if (find_open) {
        /* o201: find bar replaces the status line; the content area
           keeps its height, so o153/o157 click geometry is untouched.
           Bar layout (window coords): label x+8, input x+56..356,
           count x+366, "<" x+440, ">" x+470, "x" x+500. */
        rect(x + 2, y + h - 18, w - 4, 16, PANEL_C);
        txt(x + 8, y + h - 17, "Find:", FG);
        rect(x + 56, y + h - 18, 300, 16, find_edit ? 0x002a3c4c : PANEL_C);
        {
            char fb[40]; int fmax = 36;
            int fstart = slen(findbuf) > fmax ? slen(findbuf) - fmax : 0;
            int fi = 0;
            while (findbuf[fstart + fi] && fi < fmax) { fb[fi] = findbuf[fstart + fi]; fi++; }
            if (find_edit && fi < 39) fb[fi++] = '_';
            fb[fi] = 0;
            txt(x + 60, y + h - 17, fb, FG);
        }
        { char cnt[32]; find_bar_count(cnt, 32); txt(x + 366, y + h - 17, cnt, FG); }
        rect(x + 440, y + h - 18, 26, 16, PANEL_C); txt(x + 446, y + h - 17, "<", FG);
        rect(x + 470, y + h - 18, 26, 16, PANEL_C); txt(x + 476, y + h - 17, ">", FG);
        rect(x + 500, y + h - 18, 26, 16, PANEL_C); txt(x + 506, y + h - 17, "x", FG);
    } else {
        rect(x + 2, y + h - 18, w - 4, 16, PANEL_C);
        txt(x + 8, y + h - 17, status, DIMC);
        /* o202: current zoom percent, right-aligned on the status
           line (hidden while the find bar replaces the status line). */
        { char zb[8]; find_itoa(zb, 6, g_zoom); int zl = slen(zb); zb[zl++] = '%'; zb[zl] = 0; txt(x + w - 56, y + h - 17, zb, FG); }
    }
}

/* Content encode (renderer thread): runs the browser_render content
 * pass with capture on, building a PRESENT frame into sbx_tx_buf.
 * This is a COPY of the content block in browser_render (stage 2b);
 * stage 3 deletes the browser_render copy and replays this instead.
 * Runs under js_lock (reads lines[]/vids[]); the frame is sent by
 * the caller after js_unlock (see sbx_flush_tx). */

/* ---------------- input ---------------- */
/* o153: form submission */
static bool fetch_url_post(const char *url, const char *body, u32 body_len, int *final_status) {
    char cur[2048]; scopy(cur, url, 2048);
    sink_off = 0;
    long got = net_http_post_cb(cur, body, body_len, page_sink, 0);
    int st = net_http_last_status();
    if (got < 0) return false;   /* o178hunt: same stale-status hole as fetch_once; no retry (POST) */
    if (!got && st == 0) return false;
    if (is_redirect(st) && net_http_last_location()[0]) {
        char nxt[512]; resolve_url(cur, net_http_last_location(), nxt, 512);
        serial_text("[BROWSE] redirect "); serial_hex32((u32)st); serial_text(" -> "); serial_text(nxt); serial_text("\r\n");
        return fetch_url(nxt, final_status, 0, 0); /* redirects after POST are GET */
    }
    pagelen = sink_off;
    if (pagelen >= PAGE_CAP) pagelen = PAGE_CAP - 1;
    page[pagelen] = 0;
    scopy(cur_url, cur, 512);
    if (final_status) *final_status = st;
    serial_text("[BROWSE] status "); serial_hex32((u32)st); serial_text(" bytes="); serial_hex32(pagelen); serial_text("\r\n");
    return true;
}
/* o186: multipart POST fetch. Consumes mp on every path (the sync
   engine never frees the handle). Redirects after POST are GET. */
static bool fetch_url_post_mp(const char *url, void *mp, int *final_status) {
    char cur[2048]; scopy(cur, url, 2048);
    sink_off = 0;
    long got = net_http_post_mp_cb(cur, mp, page_sink, 0);
    int st = net_http_last_status();
    if (got < 0) { net_mp_free(mp); return false; }
    if (!got && st == 0) { net_mp_free(mp); return false; }
    if (is_redirect(st) && net_http_last_location()[0]) {
        char nxt[512]; resolve_url(cur, net_http_last_location(), nxt, 512);
        serial_text("[BROWSE] redirect "); serial_hex32((u32)st); serial_text(" -> "); serial_text(nxt); serial_text("\r\n");
        net_mp_free(mp);
        return fetch_url(nxt, final_status, 0, 0);
    }
    pagelen = sink_off;
    if (pagelen >= PAGE_CAP) pagelen = PAGE_CAP - 1;
    page[pagelen] = 0;
    scopy(cur_url, cur, 512);
    if (final_status) *final_status = st;
    serial_text("[BROWSE] status "); serial_hex32((u32)st); serial_text(" bytes="); serial_hex32(pagelen); serial_text("\r\n");
    net_mp_free(mp);
    return true;
}
static void browser_load_post_inner(const char *url, const char *body, u32 body_len) {
    scopy(cur_url, url, 512);
    serial_text("[BROWSE] open "); serial_text(cur_url); serial_text(" (POST)\r\n");
    if (!in_script_nav) nav_chain = 0;
    in_script_nav = false;
    browser_invalidate_nav(); /* o200: a POST load supersedes any in-flight async navigation */
    /* fresh-page setup lives in the renderer's DOC handler now */
    char u[512];
    if (!ci_n_eq(url, "http://") && !ci_n_eq(url, "https://")) {
        scopy(u, "http://", 512); scat(u, url, 512);
    } else scopy(u, url, 512);
    scopy(status, "Loading...", 96);
    wm_redraw();
    int st = 0;
    if (fetch_url_post(u, body, body_len, &st)) {
        sbx_host_send_doc(cur_url);
        if (st == 200 || st == 0) set_status_loaded();
        else {
            scopy(status, "HTTP ", 96);
            int v = st, i = 0, o = slen(status); char rev[8];
            while (v) { rev[i++] = (char)('0' + v % 10); v /= 10; }
            if (!i) rev[i++] = '0';
            while (i) status[o++] = rev[--i];
            status[o] = 0;
        }
        serial_text("[BROWSE] loaded bytes="); serial_hex32(pagelen); serial_text("\r\n");
    } else {
        scopy((char *)page, "<h1>Load failed</h1><p>Could not fetch this page. Check the URL and the network (try ping in the kernel shell).</p>", PAGE_CAP);
        pagelen = slen(page);
        sbx_host_send_doc(cur_url);
        scopy(status, "Error: fetch failed", 96);
    }
}
static void browser_load_post(const char *url, const char *body, u32 body_len) { browser_load_post_inner(url, body, body_len); }
/* o186: basename for rendering a chosen file path. */
static void browser_load_post_mp_inner(const char *url, void *mp) {
    scopy(cur_url, url, 512);
    serial_text("[BROWSE] open "); serial_text(cur_url); serial_text(" (POST multipart)\r\n");
    if (!in_script_nav) nav_chain = 0;
    in_script_nav = false;
    browser_invalidate_nav(); /* o200: a POST load supersedes any in-flight async navigation */
    /* fresh-page setup lives in the renderer's DOC handler now */
    char u[512];
    if (!ci_n_eq(url, "http://") && !ci_n_eq(url, "https://")) {
        scopy(u, "http://", 512); scat(u, url, 512);
    } else scopy(u, url, 512);
    scopy(status, "Loading...", 96);
    wm_redraw();
    int st = 0;
    if (fetch_url_post_mp(u, mp, &st)) {
        sbx_host_send_doc(cur_url);
        if (st == 200 || st == 0) set_status_loaded();
        else {
            scopy(status, "HTTP ", 96);
            int v = st, i = 0, o = slen(status); char rev[8];
            while (v) { rev[i++] = (char)('0' + v % 10); v /= 10; }
            if (!i) rev[i++] = '0';
            while (i) status[o++] = rev[--i];
            status[o] = 0;
        }
        serial_text("[BROWSE] loaded bytes="); serial_hex32(pagelen); serial_text("\r\n");
    } else {
        scopy((char *)page, "<h1>Load failed</h1><p>Could not fetch this page. Check the URL and the network (try ping in the kernel shell).</p>", PAGE_CAP);
        pagelen = slen(page);
        sbx_host_send_doc(cur_url);
        scopy(status, "Error: fetch failed", 96);
    }
}
static void browser_load_post_mp(const char *url, void *mp) { browser_load_post_mp_inner(url, mp); }
/* o186: enter file-path edit mode for a file field link. */
static void browser_edit_file(int fi, int fld, const char *path) {
    /* indices were validated by the renderer before staging; the host
       must not re-read forms[] (renderer state) to check them. */
    if (fi < 0 || fi >= MAXFORM || fld < 0 || fld >= MAXFIELD) return;
    editing = true; edit_fresh = true;
    edit_file_form = fi; edit_file_field = fld;
    scopy(editbuf, path ? path : "", 256);
    serial_text("[BROWSE] edit file field form="); serial_hex32((u32)fi);
    serial_text(" field="); serial_hex32((u32)fld); serial_text("\r\n");
}
/* o187: file download UI (minimal placeholder; the download manager
 * list/pause/resume belongs to the shell segment). A download replaces
 * the current view with a small completion page; <a download> clicks
 * do not push history. Filenames are already sanitised to
 * [A-Za-z0-9._-] by the net layer, so they embed safely in HTML. */
static int dl_dec(char *out, u64 v) {
    char rb[24]; int ri = 0, li = 0;
    if (!v) { out[0] = '0'; out[1] = 0; return 1; }
    while (v) { rb[ri++] = (char)('0' + v % 10); v /= 10; }
    while (ri) out[li++] = rb[--ri];
    out[li] = 0; return li;
}
static void show_download_page(dl_result_t *dl, int st) {
    char html[512]; int o = 0;
    const char *h1 = "<html><body><h1>";
    while (*h1) html[o++] = *h1++;
    if (dl->active && !dl->failed) {
        const char *t = "Download complete</h1><p>Saved to ";
        while (*t) html[o++] = *t++;
        const char *p = dl->path;
        while (*p && o < 480) html[o++] = *p++;
        const char *t2 = "</p><p>";
        while (*t2) html[o++] = *t2++;
        o += dl_dec(html + o, dl->bytes);
        const char *t3 = " bytes</p></body></html>";
        while (*t3) html[o++] = *t3++;
        scopy(status, "Downloaded", 96);
    } else if (dl->active) {
        const char *t = "Download failed</h1><p>Could not save ";
        while (*t) html[o++] = *t++;
        const char *p = dl->filename;
        while (*p && o < 480) html[o++] = *p++;
        const char *t2 = "</p></body></html>";
        while (*t2) html[o++] = *t2++;
        scopy(status, "Error: download failed", 96);
    } else {
        const char *t = "Download failed</h1><p>The server did not return a file (HTTP ";
        while (*t) html[o++] = *t++;
        o += dl_dec(html + o, (u64)(st < 0 ? 0 : st));
        const char *t2 = ").</p></body></html>";
        while (*t2) html[o++] = *t2++;
        scopy(status, "Error: download failed", 96);
    }
    html[o] = 0;
    scopy((char *)page, html, PAGE_CAP);
    pagelen = slen(page);
    sbx_host_send_doc(cur_url);
    serial_text("[BROWSE] loaded bytes="); serial_hex32(pagelen); serial_text("\r\n");
}
static void browser_download(const char *url, const char *suggested) {
    char u[512];
    if (!ci_n_eq(url, "http://") && !ci_n_eq(url, "https://")) {
        scopy(u, "http://", 512); scat(u, url, 512);
    } else scopy(u, url, 512);
    /* o200: explicit downloads go through the async pump (http only --
       the pump speaks plain HTTP; https stays on the synchronous path
       below). On success show about:downloads so the progress is
       visible; the settle step fills the table record. On any failure
       (table/pump full) fall through to the o187 synchronous path. */
    if (!is_https(u)) {
        browser_invalidate_nav();
        int tag = browser_dl_submit_file(u, suggested ? suggested : "");
        if (tag >= 0) {
            scopy(cur_url, "about:downloads", 512);
            show_downloads_page();
            return;
        }
    }
    scopy(cur_url, u, 512);
    scopy(status, "Downloading...", 96);
    wm_redraw();
    dl_result_t dl;
    dl.active = false; dl.failed = false; dl.forced = true;
    dl.filename[0] = 0; dl.path[0] = 0; dl.sha[0] = 0; dl.bytes = 0;
    int st = 0;
    bool ok = fetch_url(u, &st, &dl, suggested ? suggested : "");
    (void)ok;
    show_download_page(&dl, st);
}

void browser_click(int rx, int ry, int w, int h) {
    browser_ensure();
    find_edit = false; /* o201: any click defocuses the find input */
    if (ry >= 4 && ry < 28) {
        if (rx < 34) { browser_back(); return; }
        if (rx < 64) { browser_forward(); return; }
        if (rx < 94) { browser_load(cur_url); return; }
        if (rx < 124) { bkm_toggle(); return; }
        if (rx >= 130) { editing = true; edit_fresh = true; edit_file_form = -1; edit_file_field = -1; scopy(editbuf, cur_url, 256); return; }
        return;
    }
    if (ry >= 34 && ry < 58) {
        /* o199: tab bar band (relative coords). Click a cell = switch;
           cell's right 16px = close; "+" = new tab. */
        tab_state_ensure();
        int cellw = (w - 40 - 26) / (ntab > 0 ? ntab : 1);
        if (cellw < 40) cellw = 40;
        if (rx >= 8 + ntab * cellw && rx < 8 + ntab * cellw + 26) { tab_new(); return; }
        int idx = (rx - 8) / cellw;
        if (idx < 0 || idx >= ntab) return;
        if (rx >= 8 + idx * cellw + cellw - 16) { tab_close(idx); return; }
        tab_switch(idx);
        return;
    }
    if (find_open && ry >= h - 42 && ry < h - 26 && rx < 530) {
        /* o201: find bar band (status strip, click coords). Input box
           focuses the query editor; "<" / ">" step matches; "x"
           closes. Other clicks on the bar are swallowed (never a
           content click). rx >= 530 falls through to the scrollbar. */
        if (rx >= 56 && rx < 356) { find_edit = true; return; }
        if (rx >= 440 && rx < 466) { sbx_host_send_find(SBX_FIND_PREV, ""); return; }
        if (rx >= 470 && rx < 496) { sbx_host_send_find(SBX_FIND_NEXT, ""); return; }
        if (rx >= 500 && rx < 526) { sbx_host_find_close(); return; }
        return;
    }
    int ctop = 58;   /* o199: tab bar takes 24px from the content area */
    if (rx >= w - 30 && ry >= ctop && ry < h - 24) {
        /* scrollbar ^/v buttons: the renderer does the lineh walk */
        if (ry < ctop + 24) sbx_host_send_scroll_page(-1);
        else if (ry > h - 24 - 24) sbx_host_send_scroll_page(1);
        return;
    }
    if (ry >= ctop) {
        /* content: the renderer does hit-test + handler dispatch;
           the host clears the edit state before forwarding */
        editing = false; edit_file_form = -1; edit_file_field = -1;
        sbx_host_send_click(rx, ry);
        return;
    }
}
/* ---- renderer-side click staging ----
 * The browser_click content block, moved here. Runs on the renderer
 * thread under js_lock (called from sbx_rend_click). Navigation /
 * submit / download / edit-file are STAGED into sbx_act and sent
 * after js_unlock; the host performs them. */

/* Resolve a form submission from forms[] into the staged host action.
 * Pure computation (no network); the host performs it in stage 3.
 * Mirrors the computation half of browser_submit_form. */


static char basc(u8 code, u8 mods) {
    bool sh = (mods & 0x22) != 0;
    if (code >= KEY_A && code <= KEY_Z) { char c = (char)('a' + (code - KEY_A)); return sh ? (char)(c - 32) : c; }
    if (code >= KEY_1 && code <= KEY_9) return sh ? "!@#$%^&*("[code - KEY_1] : (char)('1' + (code - KEY_1));
    if (code == KEY_0) return sh ? ')' : '0';
    if (code == KEY_SPACE) return ' ';
    if (code == KEY_MINUS) return sh ? '_' : '-';
    if (code == KEY_EQUAL) return sh ? '+' : '=';
    if (code == KEY_LBRACKET) return sh ? '{' : '[';
    if (code == KEY_RBRACKET) return sh ? '}' : ']';
    if (code == KEY_BACKSLASH) return sh ? '|' : '\\';
    if (code == KEY_SEMICOLON) return sh ? ':' : ';';
    if (code == KEY_APOSTROPHE) return sh ? '"' : '\'';
    if (code == KEY_GRAVE) return sh ? '~' : '`';
    if (code == KEY_COMMA) return sh ? '<' : ',';
    if (code == KEY_DOT) return sh ? '>' : '.';
    if (code == KEY_SLASH) return sh ? '?' : '/';
    return 0;
}
/* o202: apply a new zoom level. Synchronous layout() (same path as
   navigation from the key handler); scroll position is kept, clamped
   to the new line count. The find bar is closed first because line
   numbers change (same reason as the browser_load_inner hook). */
static void zoom_set(int pct) {
    /* stage 3: the renderer does the zoom (layout + encode); the host
       only closes the find bar first and sends ZOOM. The [ZOOM] log
       (lines/fs) comes from the renderer's ZOOM handler. */
    int clamped = pct < 50 ? 50 : (pct > 200 ? 200 : pct);
    int at_edge = (clamped != pct) ? 1 : 0;
    if (clamped == g_zoom && !at_edge) return;
    sbx_host_find_close();
    g_zoom = clamped;
    sbx_host_send_zoom(clamped);
}

/* D2: feed a key to the system IME for a browser text field. Returns
   true when the IME consumed it (commit bytes appended to buf). */
static bool browser_ime_feed(char *buf, int cap, u8 code, u8 mods) {
    ime_last_buf = buf; ime_last_cap = cap;
    ime_svc_key_t ik;
    if (!ime_svc_key(IME_CTX_BROWSER, code, mods, &ik)) return false;
    if (ik.nutf8 > 0) {
        if (buf == editbuf && edit_fresh) { editbuf[0] = 0; edit_fresh = false; }
        int n = slen(buf);
        for (int j = 0; j < ik.nutf8 && n < cap - 1; j++) buf[n++] = ik.utf8[j];
        buf[n] = 0;
        if (buf == findbuf) sbx_host_send_find(SBX_FIND_SET, findbuf);
    }
    return true;
}
static void buf_backspace_utf8(char *buf) {
    int n = slen(buf); if (!n) return;
    int k = 1;
    while (n - k > 0 && k < 3 && ((u8)buf[n - k] & 0xC0) == 0x80) k++;
    buf[n - k] = 0;
}

bool browser_key(u8 code, u8 mods) {
    /* o199: Ctrl+T new tab / Ctrl+W close current / Ctrl+Tab cycle.
       Handled BEFORE the editing branch, which would otherwise
       swallow the key as typed text. Ctrl = mods bit 0 (lctrl) or
       bit 4 (rctrl); see keyboard.c cur_mods(). */
    if ((mods & 0x11) != 0) {
        if (code == KEY_T) { browser_ensure(); tab_new(); return true; }
        if (code == KEY_W) { browser_ensure(); tab_close(cur_tab); return true; }
        if (code == KEY_TAB) { browser_ensure(); tab_switch((cur_tab + 1) % ntab); return true; }
        if (code == KEY_F) { browser_ensure(); find_open_bar(); return true; } /* o201 */
        if (code == KEY_EQUAL) { browser_ensure(); zoom_set(g_zoom + 10); return true; } /* o202: Ctrl++ (Shift+= is the same key) */
        if (code == KEY_MINUS) { browser_ensure(); zoom_set(g_zoom - 10); return true; } /* o202: Ctrl+- */
        if (code == KEY_0) { browser_ensure(); zoom_set(100); return true; } /* o202: Ctrl+0 reset */
    }
    if (find_edit) {
        if (browser_ime_feed(findbuf, (int)sizeof findbuf, code, mods)) return true;   /* D2 */
        /* o201: typing in the find input. Enter/F3 = next match,
           Shift+Enter/Shift+F3 = previous, Esc closes the bar and
           restores the highlight. The match list is re-scanned live
           on every keystroke so the bar count stays current. */
        if (code == KEY_F3) { sbx_host_send_find((mods & 0x22) ? SBX_FIND_PREV : SBX_FIND_NEXT, ""); return true; }
        if (code == KEY_ENTER) { sbx_host_send_find((mods & 0x22) ? SBX_FIND_PREV : SBX_FIND_NEXT, ""); return true; }
        if (code == KEY_ESC) { sbx_host_find_close(); return true; }
        if (code == KEY_BACKSPACE) {
            buf_backspace_utf8(findbuf);
            sbx_host_send_find(SBX_FIND_SET, findbuf);
            return true;
        }
        char c = basc(code, mods);
        if (c) {
            int n = slen(findbuf);
            if (n < 126) { findbuf[n] = c; findbuf[n + 1] = 0; sbx_host_send_find(SBX_FIND_SET, findbuf); }
        }
        return true;
    }
    if (editing) {
        if (browser_ime_feed(editbuf, (int)sizeof editbuf, code, mods)) return true;   /* D2 */
        if (edit_file_form >= 0) {
            if (code == KEY_ENTER) {
                sbx_host_send_file_commit(edit_file_form, edit_file_field, editbuf);
                editing = false; edit_file_form = -1; edit_file_field = -1;
                wm_redraw();
                return true;
            }
            if (code == KEY_ESC) { editing = false; edit_file_form = -1; edit_file_field = -1; return true; }
        }
        if (code == KEY_ENTER) { editing = false; browser_navigate(editbuf); return true; }
        if (code == KEY_ESC) { editing = false; return true; }
        if (code == KEY_BACKSPACE) {
            if (edit_fresh) { editbuf[0] = 0; edit_fresh = false; return true; }
            buf_backspace_utf8(editbuf);
            return true;
        }
        char c = basc(code, mods);
        if (c) {
            if (edit_fresh) { editbuf[0] = 0; edit_fresh = false; }
            int n = slen(editbuf); if (n < 254) { editbuf[n] = c; editbuf[n + 1] = 0; }
        }
        return true;
    }
    if (find_open) {
        /* o201: bar open but the input is not focused (e.g. after a
           content click). Enter/F3 step through matches, Esc closes. */
        if (code == KEY_F3) { sbx_host_send_find((mods & 0x22) ? SBX_FIND_PREV : SBX_FIND_NEXT, ""); return true; }
        if (code == KEY_ENTER) { sbx_host_send_find((mods & 0x22) ? SBX_FIND_PREV : SBX_FIND_NEXT, ""); return true; }
        if (code == KEY_ESC) { sbx_host_find_close(); return true; }
    }
    /* content keys are scroll-only (no JS keydown binding): the
       renderer does the scroll, the host only forwards the key */
    if (code == KEY_PAGEDOWN || code == KEY_PAGEUP || code == KEY_DOWN || code == KEY_UP) {
        sbx_host_send_key(code, mods);
        return true;
    }
    return false;
}
bool browser_is_editing(void) { return editing; }
void browser_wheel(int dz) {
    sbx_host_send_scroll(dz * 3);
}

/* host-side current-URL accessor (net.c WS Origin / SameSite);
   the renderer has its own browser_cur_url() returning sbx_cur_url. */
const char *browser_cur_url_host(void) { return cur_url; }
