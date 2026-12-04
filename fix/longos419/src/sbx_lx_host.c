/* sbx_lx_host.c -- host-side sessions for the LX renderers (step 3,
 * step 4: one session per site + warm pool).
 * The browser host spawns /sbxrend (an LX process) with a socketpair
 * end on fd 3 and two pixel memfds on fd 4/5. The host drives each
 * session's socketpair end directly with sbx_upair_read/write (no
 * syscall), blits the pixel memfd the renderer names into the
 * content rect, and watches for renderer death (EOF on the pair, or
 * the tid leaving the alive states).
 *
 * Locking: sessions are only touched from the browser/beat thread
 * (same as the loopback rings: sbx_host_drain + sbx_host_send run
 * there). No lock of its own; the sbx send mutex serialises sends.
 */
#include "sbx_lx_host.h"
#include "sbx_ipc.h"
#include "process.h"
#include "sched.h"
#include "serial.h"

extern void console_blit_row(u64 x, u64 y, u64 w, const u32 *px);
extern u32 console_get_pixel(u64 x, u64 y);
extern void js_lock(void);
extern void js_unlock(void);

#define SBX_LX_MAX_VID 8u

/* Step 4: one session per site (+ warm pool). lx_active is the
   visible session; invariant: lx_active >= 0 iff a live LX session
   exists (stop re-picks the MRU live session, or -1). */
typedef struct {
    int used;
    int pool;              /* 1 = warm-pool session (origin unassigned) */
    char origin[128];      /* site key; "" while pool */
    char url[512];         /* last DOC url (pending or rendered) */
    char title[128];       /* last NAV_DONE title */
    int crashed;           /* host shadow for this session's page */
    int pi;                /* upair index, host holds pipe 0 */
    int mfd_a;             /* pixel memfd inst A (fd 4) */
    int mfd_b;             /* pixel memfd inst B (fd 5) */
    int tid;               /* renderer main tid */
    int ready;             /* HELLO received */
    int eof;               /* renderer end gone */
    u32 gen, which, pw, ph;
    u32 nvid;
    sbx_px_rect_t vids[SBX_LX_MAX_VID];
    int blit_logged;       /* first-blit pixel readback, once */
    u32 seq_hr;            /* H->R sequence for this channel */
    int pend_doc;          /* DOC held until HELLO */
    u64 last_used;         /* sched tick of last activation */
} sbx_lx_sess_t;
static sbx_lx_sess_t lx_sess[SBX_LX_SESS_MAX];
static int lx_active = -1;
static u32 lx_line[1024];   /* one blit row, max o110 width */

static sbx_lx_sess_t *lx_get(int sess) {
    if (sess < 0 || sess >= SBX_LX_SESS_MAX || !lx_sess[sess].used) return 0;
    return &lx_sess[sess];
}
static int lx_streq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static void lx_scopy(char *d, const char *s, u32 cap) {
    u32 i = 0;
    if (!d || cap == 0) return;
    if (s) while (s[i] && i + 1 < cap) { d[i] = s[i]; i++; }
    d[i] = 0;
}

void sbx_lx_sessions_init(void) {
    int i;
    for (i = 0; i < SBX_LX_SESS_MAX; i++) {
        lx_sess[i].used = 0; lx_sess[i].pool = 0;
        lx_sess[i].origin[0] = 0; lx_sess[i].url[0] = 0; lx_sess[i].title[0] = 0;
        lx_sess[i].crashed = 0;
        lx_sess[i].pi = -1; lx_sess[i].mfd_a = -1; lx_sess[i].mfd_b = -1; lx_sess[i].tid = -1;
        lx_sess[i].ready = 0; lx_sess[i].eof = 0;
        lx_sess[i].gen = 0; lx_sess[i].which = 0;
        lx_sess[i].pw = SBX_LX_PX_W; lx_sess[i].ph = SBX_LX_PX_H; lx_sess[i].nvid = 0;
        lx_sess[i].blit_logged = 0; lx_sess[i].seq_hr = 0;
        lx_sess[i].pend_doc = 0; lx_sess[i].last_used = 0;
    }
    lx_active = -1;
}

int sbx_lx_active_sess(void) { return lx_active; }
int sbx_lx_sess_count(void) {
    int i, n = 0;
    for (i = 0; i < SBX_LX_SESS_MAX; i++) if (lx_sess[i].used) n++;
    return n;
}
int sbx_lx_mode(void) { return lx_active >= 0 && lx_sess[lx_active].used; }
int sbx_lx_ready(void) {
    if (!sbx_lx_mode()) return 1; /* loopback mode: always ready */
    return lx_sess[lx_active].ready;
}
int sbx_lx_sess_used(int sess) { return lx_get(sess) != 0; }
int sbx_lx_sess_is_pool(int sess) {
    sbx_lx_sess_t *s = lx_get(sess);
    return s ? s->pool : 0;
}
int sbx_lx_sess_ready(int sess) {
    sbx_lx_sess_t *s = lx_get(sess);
    return s ? s->ready : 0;
}
int sbx_lx_sess_presented(int sess) {
    sbx_lx_sess_t *s = lx_get(sess);
    return s ? (s->gen > 0) : 0;
}
int sbx_lx_sess_eof(int sess) {
    sbx_lx_sess_t *s = lx_get(sess);
    return s ? s->eof : 1;
}
int sbx_lx_sess_alive(int sess) {
    sbx_lx_sess_t *s = lx_get(sess);
    u32 st;
    if (!s || s->tid < 0) return 0;
    st = sched_state_of(s->tid);
    return st != 0 && st != 2;
}
int sbx_lx_sess_origin_eq(int sess, const char *origin) {
    sbx_lx_sess_t *s = lx_get(sess);
    return s && !s->pool && origin && lx_streq(s->origin, origin);
}
int sbx_lx_sess_url_eq(int sess, const char *url) {
    sbx_lx_sess_t *s = lx_get(sess);
    return s && url && lx_streq(s->url, url);
}
void sbx_lx_sess_set_url(int sess, const char *url) {
    sbx_lx_sess_t *s = lx_get(sess);
    if (s && url) lx_scopy(s->url, url, sizeof(s->url));
}
const char *sbx_lx_sess_title(int sess) {
    sbx_lx_sess_t *s = lx_get(sess);
    return s ? s->title : "";
}
void sbx_lx_sess_set_title(int sess, const char *title) {
    sbx_lx_sess_t *s = lx_get(sess);
    if (s && title) lx_scopy(s->title, title, sizeof(s->title));
}
int sbx_lx_sess_crashed(int sess) {
    sbx_lx_sess_t *s = lx_get(sess);
    return s ? s->crashed : 0;
}
void sbx_lx_sess_set_crashed(int sess, int v) {
    sbx_lx_sess_t *s = lx_get(sess);
    if (s) s->crashed = v ? 1 : 0;
}
int sbx_lx_sess_pend_doc(int sess) {
    sbx_lx_sess_t *s = lx_get(sess);
    return s ? s->pend_doc : 0;
}
void sbx_lx_sess_set_pend_doc(int sess, int v) {
    sbx_lx_sess_t *s = lx_get(sess);
    if (s) s->pend_doc = v ? 1 : 0;
}
void sbx_lx_sess_touch(int sess) {
    sbx_lx_sess_t *s = lx_get(sess);
    if (s) s->last_used = sched_ticks_count();
}
u64 sbx_lx_sess_last_used(int sess) {
    sbx_lx_sess_t *s = lx_get(sess);
    return s ? s->last_used : 0;
}
u32 sbx_lx_seq_next(int sess) {
    sbx_lx_sess_t *s = lx_get(sess);
    return s ? s->seq_hr++ : 0;
}

/* Spawn gate: the pool spawner thread and the beat thread (site
   spawn on a nav) must not allocate the same slot or interleave
   a spawn; the gate covers alloc + spawn. Slow path sleeps so a
   waiter never burns its timeslice spinning (a spawn holds the
   gate for seconds under TCG). */
static volatile int lx_spawn_gate;
static void lx_spawn_lock(void) {
    for (;;) {
        if (!__sync_lock_test_and_set(&lx_spawn_gate, 1)) return;
        thread_sleep_ticks(1);
    }
}
static void lx_spawn_unlock(void) { __sync_lock_release(&lx_spawn_gate); }

/* Allocate a free slot and spawn /sbxrend into it. Returns the slot,
   or -1. The caller assigns origin/pool. */
static int lx_spawn_into(int slot, int is_pool) {
    sbx_lx_sess_t *s = &lx_sess[slot];
    int pi, ma, mb, tid;
    pi = sbx_upair_alloc();
    if (pi < 0) { serial_text("[SBX] LX-NOPAIR\r\n"); return -1; }
    ma = sbx_mfd_create(SBX_LX_PX_BYTES);
    if (ma < 0) {
        sbx_upair_destroy(pi);
        serial_text("[SBX] LX-NOMFD\r\n");
        return -1;
    }
    mb = sbx_mfd_create(SBX_LX_PX_BYTES);
    if (mb < 0) {
        sbx_mfd_release(ma);
        sbx_upair_destroy(pi);
        serial_text("[SBX] LX-NOMFD\r\n");
        return -1;
    }
    /* Renderer brk cap: lx_brk + 256MB (a cap, not a reservation;
       musl's heap + the 64MB JS heap grow into it). */
    sbx_spawn_prepare(pi, ma, mb, 0x10000000ULL, 256);   /* JS-stack step: renderer main stack 256 pages (1 MiB) so the 768 KiB JS budget fits with headroom; other LX procs keep the 64-page default */
    tid = process_spawn_linux_path_owned("/sbxrend", "/sbxrend");
    if (tid < 0) {
        sbx_mfd_release(ma);
        sbx_mfd_release(mb);
        sbx_upair_destroy(pi);
        serial_text("[SBX] LX-SPAWN-FAIL tid=");
        serial_hex32((u32)(tid < 0 ? -tid : tid));
        serial_text("\r\n");
        return -1;
    }
    s->pool = is_pool;
    s->origin[0] = 0; s->url[0] = 0; s->title[0] = 0; s->crashed = 0;
    s->pi = pi; s->mfd_a = ma; s->mfd_b = mb; s->tid = tid;
    s->ready = 0; s->eof = 0; s->gen = 0; s->which = 0;
    s->pw = SBX_LX_PX_W; s->ph = SBX_LX_PX_H; s->nvid = 0;
    s->blit_logged = 0; s->seq_hr = 0; s->pend_doc = 0;
    s->last_used = sched_ticks_count();
    s->used = 1; /* publish last: readers see a fully-initialised slot */
    serial_text("[SBX] LX-START tid=");
    serial_hex32((u32)tid);
    serial_text(" pi=");
    serial_hex32((u32)pi);
    serial_text(" sess=");
    serial_hex32((u32)slot);
    serial_text("\r\n");
    return slot;
}

/* Find a free slot; when full, evict the least-recently-used
   inactive site session (never the active one, never the pool).
   Returns the slot or -1. */
static int lx_alloc_slot(void) {
    int i, ev = -1;
    u64 oldest = (u64)-1;
    for (i = 0; i < SBX_LX_SESS_MAX; i++) if (!lx_sess[i].used) return i;
    for (i = 0; i < SBX_LX_SESS_MAX; i++) {
        if (lx_sess[i].pool || i == lx_active) continue;
        if (lx_sess[i].last_used < oldest) { oldest = lx_sess[i].last_used; ev = i; }
    }
    if (ev < 0) return -1;
    serial_text("[SBX] LX-EVICT sess=");
    serial_hex32((u32)ev);
    serial_text("\r\n");
    sbx_lx_stop_sess(ev);
    return ev;
}

int sbx_lx_start_sess(const char *origin) {
    int slot;
    lx_spawn_lock();
    slot = lx_alloc_slot();
    if (slot < 0) { lx_spawn_unlock(); return -1; }
    slot = lx_spawn_into(slot, 0);
    if (slot < 0) { lx_spawn_unlock(); return -1; }
    lx_scopy(lx_sess[slot].origin, origin, sizeof(lx_sess[slot].origin));
    lx_spawn_unlock();
    return slot;
}

int sbx_lx_start_pool(void) {
    int i, slot = -1;
    lx_spawn_lock();
    for (i = 0; i < SBX_LX_SESS_MAX; i++) if (!lx_sess[i].used) { slot = i; break; }
    if (slot < 0) { lx_spawn_unlock(); return -1; } /* full: no pool this time */
    slot = lx_spawn_into(slot, 1);
    lx_spawn_unlock();
    return slot;
}

int sbx_lx_find_origin(const char *origin) {
    int i;
    if (!origin) return -1;
    for (i = 0; i < SBX_LX_SESS_MAX; i++)
        if (lx_sess[i].used && !lx_sess[i].pool && lx_streq(lx_sess[i].origin, origin)) return i;
    return -1;
}

int sbx_lx_find_pool(void) {
    int i;
    for (i = 0; i < SBX_LX_SESS_MAX; i++)
        if (lx_sess[i].used && lx_sess[i].pool) return i;
    return -1;
}

void sbx_lx_assign_origin(int sess, const char *origin) {
    sbx_lx_sess_t *s = lx_get(sess);
    if (!s || !s->pool) return;
    s->pool = 0;
    lx_scopy(s->origin, origin, sizeof(s->origin));
    s->last_used = sched_ticks_count();
}

void sbx_lx_activate(int sess) {
    sbx_lx_sess_t *s = lx_get(sess);
    if (!s) return;
    lx_active = sess;
    s->last_used = sched_ticks_count();
}

/* Stage 5 test hook: kill the renderer process (about:lxkill).
 * Returns 1 when a renderer was running and got the signal. */
int sbx_lx_kill(void) {
    sbx_lx_sess_t *s;
    if (lx_active < 0) return 0;
    s = &lx_sess[lx_active];
    if (!s->used || s->tid < 0) return 0;
    return process_kill_linux(s->tid, 9) ? 1 : 0;
}
static void lx_sessions_clear_sess(int sess); /* defined with the fetch/WS sessions */
void sbx_lx_stop_sess(int sess) {
    sbx_lx_sess_t *s = lx_get(sess);
    int i, pick = -1;
    u64 best = 0;
    if (!s) return;
    lx_sessions_clear_sess(sess);
    if (s->pi >= 0) { sbx_upair_release(s->pi); s->pi = -1; }
    if (s->mfd_a >= 0) { sbx_mfd_release(s->mfd_a); s->mfd_a = -1; }
    if (s->mfd_b >= 0) { sbx_mfd_release(s->mfd_b); s->mfd_b = -1; }
    s->tid = -1; s->ready = 0; s->eof = 0; s->nvid = 0;
    s->blit_logged = 0; s->used = 0; s->pool = 0;
    s->origin[0] = 0; s->url[0] = 0; s->title[0] = 0; s->crashed = 0;
    if (sess == lx_active) {
        /* Re-pick the MRU live site session (pool only as a last
           resort) so the active invariant holds at all times. */
        for (i = 0; i < SBX_LX_SESS_MAX; i++) {
            if (!lx_sess[i].used || lx_sess[i].pool) continue;
            if (lx_sess[i].last_used >= best) { best = lx_sess[i].last_used; pick = i; }
        }
        if (pick < 0) {
            for (i = 0; i < SBX_LX_SESS_MAX; i++)
                if (lx_sess[i].used && lx_sess[i].pool) { pick = i; break; }
        }
        lx_active = pick;
    }
}

/* Blocking send (same contract as the loopback ring_send: sleep
 * 1 tick when the 4 KiB ring is full). On peer death (-32) the
 * remainder is dropped and EOF is latched; the drain's death path
 * handles the crash page + respawn. */
void sbx_lx_send_hr_sess(int sess, const u8 *data, u32 n) {
    sbx_lx_sess_t *s = lx_get(sess);
    u32 off = 0;
    if (!s || s->pi < 0 || s->eof) return;
    while (off < n) {
        long r = sbx_upair_write(s->pi, data + off, (u64)(n - off));
        if (r > 0) { off += (u32)r; continue; }
        if (r == -32) { s->eof = 1; return; } /* EOF latch, like before */
        thread_sleep_ticks(1);
    }
}
void sbx_lx_send_hr(const u8 *data, u32 n) {
    if (lx_active < 0) return;
    sbx_lx_send_hr_sess(lx_active, data, n);
}

u32 sbx_lx_recv_rh_sess(int sess, u8 *out, u32 max) {
    sbx_lx_sess_t *s = lx_get(sess);
    long r;
    if (!s || s->pi < 0 || s->eof) return 0;
    r = sbx_upair_read(s->pi, out, (u64)max);
    if (r == 0 || r == -32) { s->eof = 1; return 0; }
    if (r < 0) return 0;
    return (u32)r;
}
u32 sbx_lx_recv_rh(u8 *out, u32 max) {
    if (lx_active < 0) return 0;
    return sbx_lx_recv_rh_sess(lx_active, out, max);
}

int sbx_lx_on_hello_sess(int sess, const u8 *pl, u32 plen) {
    sbx_lx_sess_t *s = lx_get(sess);
    u32 ver, w, h, fmt;
    if (!s || plen < 16 || s->ready) return 0;
    ver = (u32)pl[0] | ((u32)pl[1] << 8) | ((u32)pl[2] << 16) | ((u32)pl[3] << 24);
    w = (u32)pl[4] | ((u32)pl[5] << 8) | ((u32)pl[6] << 16) | ((u32)pl[7] << 24);
    h = (u32)pl[8] | ((u32)pl[9] << 8) | ((u32)pl[10] << 16) | ((u32)pl[11] << 24);
    fmt = (u32)pl[12] | ((u32)pl[13] << 8) | ((u32)pl[14] << 16) | ((u32)pl[15] << 24);
    if (ver != 1 || fmt != 0 || w < 16 || w > 1024 || h < 16 || h > 768) {
        serial_text("[SBX] LX-HELLO-BAD\r\n");
        return 0;
    }
    s->pw = w; s->ph = h;
    s->ready = 1;
    serial_text("[SBX] LX-HELLO ");
    serial_hex32(w);
    serial_text("x");
    serial_hex32(h);
    serial_text(" sess=");
    serial_hex32((u32)sess);
    serial_text("\r\n");
    return 1;
}

int sbx_lx_on_present_sess(int sess, const u8 *pl, u32 plen, sbx_px_present_t *out) {
    sbx_lx_sess_t *s = lx_get(sess);
    u32 gen, which, w, h, sc, nm, fi, ft, nv, i;
    const u8 *rp;
    if (!s || plen < SBX_PRESENT_PX_HDR || !out) return 0;
    gen = (u32)pl[0] | ((u32)pl[1] << 8) | ((u32)pl[2] << 16) | ((u32)pl[3] << 24);
    which = (u32)pl[4] | ((u32)pl[5] << 8) | ((u32)pl[6] << 16) | ((u32)pl[7] << 24);
    w = (u32)pl[8] | ((u32)pl[9] << 8) | ((u32)pl[10] << 16) | ((u32)pl[11] << 24);
    h = (u32)pl[12] | ((u32)pl[13] << 8) | ((u32)pl[14] << 16) | ((u32)pl[15] << 24);
    sc = (u32)pl[16] | ((u32)pl[17] << 8) | ((u32)pl[18] << 16) | ((u32)pl[19] << 24);
    nm = (u32)pl[20] | ((u32)pl[21] << 8) | ((u32)pl[22] << 16) | ((u32)pl[23] << 24);
    fi = (u32)pl[24] | ((u32)pl[25] << 8) | ((u32)pl[26] << 16) | ((u32)pl[27] << 24);
    ft = (u32)pl[28] | ((u32)pl[29] << 8) | ((u32)pl[30] << 16) | ((u32)pl[31] << 24);
    nv = (u32)pl[32] | ((u32)pl[33] << 8) | ((u32)pl[34] << 16) | ((u32)pl[35] << 24);
    if (which > 1 || w < 16 || w > 1024 || h < 16 || h > 768 ||
        nv > SBX_LX_MAX_VID || SBX_PRESENT_PX_HDR + nv * SBX_PRESENT_PX_RECT > plen)
        return 0;
    s->gen = gen; s->which = which; s->pw = w; s->ph = h; s->nvid = nv;
    rp = pl + SBX_PRESENT_PX_HDR;
    for (i = 0; i < nv; i++) {
        s->vids[i].x = (u16)(rp[0] | (rp[1] << 8));
        s->vids[i].y = (u16)(rp[2] | (rp[3] << 8));
        s->vids[i].w = (u16)(rp[4] | (rp[5] << 8));
        s->vids[i].h = (u16)(rp[6] | (rp[7] << 8));
        s->vids[i].idx = (u16)(rp[8] | (rp[9] << 8));
        s->vids[i].res = (u16)(rp[10] | (rp[11] << 8));
        rp += SBX_PRESENT_PX_RECT;
    }
    out->gen = gen; out->which = which; out->w = w; out->h = h;
    out->scroll = (int)sc; out->fnm = (int)nm;
    out->fidx = (int)fi; out->ftot = (int)ft; out->nvid = nv;
    return 1;
}

void sbx_lx_blit_content_sess(int sess, int cx, int ctop, int cw, int ch) {
    sbx_lx_sess_t *s = lx_get(sess);
    int inst;
    u32 w, h, rows, cols, y;
    if (!s || !s->ready) return;
    inst = (s->which == 0) ? s->mfd_a : s->mfd_b;
    if (inst < 0) return;
    w = s->pw; h = s->ph;
    rows = h < (u32)ch ? h : (u32)ch;
    cols = w < (u32)cw ? w : (u32)cw;
    if (cols > 1024) cols = 1024;
    for (y = 0; y < rows; y++) {
        long n = sbx_mfd_read_at(inst, (u64)y * w * 4, (u8 *)lx_line, (u64)cols * 4);
        if (n <= 0) break;
        console_blit_row((u64)cx, (u64)(ctop + (int)y), (u64)(n / 4), lx_line);
    }
    /* First-blit pixel readback (once per session): proves the pixels
       the renderer wrote actually landed in the framebuffer. */
    if (!s->blit_logged && rows > 0) {
        u32 px = console_get_pixel((u64)cx, (u64)ctop);
        s->blit_logged = 1;
        serial_text("[SBX] BLIT-PIXEL ");
        serial_hex32(px);
        serial_text("\r\n");
    }
}
void sbx_lx_blit_content(int cx, int ctop, int cw, int ch) {
    if (lx_active < 0) return;
    sbx_lx_blit_content_sess(lx_active, cx, ctop, cw, ch);
}

u32 sbx_lx_vid_rects_sess(int sess, const sbx_px_rect_t **out) {
    sbx_lx_sess_t *s = lx_get(sess);
    if (!s) { if (out) *out = 0; return 0; }
    if (out) *out = s->vids;
    return s->nvid;
}

/* Local byte helpers (freestanding kernel: no libc memset/memcpy/
 * strlen; kmemcpy/kmemset are net.c-static). */
static void *lx_memset(void *d, int v, u64 n) { u8 *a = (u8 *)d; for (u64 i = 0; i < n; i++) a[i] = (u8)v; return d; }
static void *lx_memcpy(void *d, const void *src, u64 n) { u8 *a = (u8 *)d; const u8 *b = (const u8 *)src; for (u64 i = 0; i < n; i++) a[i] = b[i]; return d; }
static u32 lx_strlen(const char *s) { u32 n = 0; if (s) while (s[n]) n++; return n; }

/* ---- Stage 5: FETCH proxy (host side) ----
 * The renderer sends FETCH_REQ; the host runs the real fetch on its
 * net_async engine and streams FETCH_RESP frames back. The engine
 * sink only appends to the session's outbound buffer (never writes
 * the socketpair: the sink runs in net-pump context and must not
 * sleep on a full ring). sbx_lx_fetch_pump (beat context) sends
 * headers (kind=0), drains the buffer as chunks (kind=1), and
 * settles completions (kind=2) via net_async_take_done.
 * The host engine allows NET_ASYNC_MAX (4) concurrent jobs; excess
 * submits fail at once (fail=1 done frame). */
#include "net.h"
#include "img.h"
#include "memory.h"
#include "audio.h"

#define LX_FETCH_SESS_MAX 8
/* The engine FAILS a job when its sink refuses data (net_async has
 * no pause/resume). This buffer is the store-and-forward backlog
 * between the engine and the beat pump that drains it as FETCH_RESP
 * frames; it grows geometrically from LX_FETCH_OUT_INIT to
 * LX_FETCH_OUT_MAX (aligned with the renderer's BODY_CAP_MAX in
 * jsdom.c) so large JS fetch/XHR responses pass. Beyond the
 * ceiling the sink refuses and the job fails honestly. */
#define LX_FETCH_OUT_INIT (256u * 1024u)
#define LX_FETCH_OUT_MAX (32u * 1024u * 1024u)
#define LX_FETCH_CHUNK 4096
typedef struct {
    bool used;
    int sess;          /* owning LX session */
    u64 rtag;          /* renderer tag (ajob slot) */
    int htag;          /* host net_async tag */
    bool headers_sent;
    u8 *out;           /* outbound chunk buffer */
    u32 out_cap;       /* allocated size of out (grows to LX_FETCH_OUT_MAX) */
    u32 out_len;       /* bytes buffered */
    u32 out_off;       /* bytes already sent */
} lx_fetch_sess_t;
static lx_fetch_sess_t lx_fetch_sess[LX_FETCH_SESS_MAX];
static int lx_fetch_htag_seq = 10000;

static lx_fetch_sess_t *lx_fetch_find_htag(int htag) {
    int i;
    for (i = 0; i < LX_FETCH_SESS_MAX; i++)
        if (lx_fetch_sess[i].used && lx_fetch_sess[i].htag == htag) return &lx_fetch_sess[i];
    return 0;
}
static lx_fetch_sess_t *lx_fetch_alloc(int sess, u64 rtag) {
    int i;
    for (i = 0; i < LX_FETCH_SESS_MAX; i++) {
        if (lx_fetch_sess[i].used) continue;
        lx_memset(&lx_fetch_sess[i], 0, sizeof(lx_fetch_sess[i]));
        lx_fetch_sess[i].used = true;
        lx_fetch_sess[i].sess = sess;
        lx_fetch_sess[i].rtag = rtag;
        lx_fetch_sess[i].htag = lx_fetch_htag_seq++;
        lx_fetch_sess[i].out = (u8 *)kmalloc(LX_FETCH_OUT_INIT);
        if (!lx_fetch_sess[i].out) { lx_fetch_sess[i].used = false; return 0; }
        lx_fetch_sess[i].out_cap = LX_FETCH_OUT_INIT;
        return &lx_fetch_sess[i];
    }
    return 0;
}
static void lx_fetch_free(lx_fetch_sess_t *s) {
    if (s->out) kfree(s->out);
    lx_memset(s, 0, sizeof(*s));
}
/* Engine sink: append a chunk to the session buffer, growing it
 * geometrically (to LX_FETCH_OUT_MAX) when the backlog requires.
 * False = over the ceiling or out of memory (the engine FAILS the
 * job -- it cannot pause). Runs in net-pump context: no socketpair
 * writes, no sleeps. Growth copies [0, out_len); out_off stays
 * valid because the sent prefix is copied along. */
static bool lx_fetch_sink(void *ctx, const u8 *data, u32 n) {
    lx_fetch_sess_t *s = (lx_fetch_sess_t *)ctx;
    if (!s || !s->used || !data) return false;
    if (s->out_len + n > s->out_cap) {
        u32 need = s->out_len + n;
        u32 nc;
        u8 *nb;
        if (need > LX_FETCH_OUT_MAX) return false;
        nc = s->out_cap ? s->out_cap : LX_FETCH_OUT_INIT;
        while (nc < need) { nc *= 2; if (nc > LX_FETCH_OUT_MAX) { nc = LX_FETCH_OUT_MAX; break; } }
        nb = (u8 *)kmalloc(nc);
        if (!nb) return false;
        lx_memcpy(nb, s->out, s->out_len);
        kfree(s->out);
        s->out = nb; s->out_cap = nc;
    }
    lx_memcpy(s->out + s->out_len, data, n);
    s->out_len += n;
    return true;
}
/* Send one FETCH_RESP frame (via the locked host send path). */
static void lx_fetch_send_resp(int sess, const u8 *pl, u32 plen);
static void lx_fetch_send_headers(lx_fetch_sess_t *s, int status, const char *headers) {
    u8 pl[1100];
    sbx_w_t w;
    u32 hl = headers ? (u32)lx_strlen(headers) : 0;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u32(&w, (u32)s->rtag);
    sbx_w_u32(&w, (u32)(s->rtag >> 32));
    sbx_w_u8(&w, 0);
    sbx_w_u32(&w, (u32)status);
    sbx_w_u32(&w, hl);
    if (hl) sbx_w_bytes(&w, headers, hl);
    if (!w.err) lx_fetch_send_resp(s->sess, pl, w.len);
}
static void lx_fetch_send_done(lx_fetch_sess_t *s, int status, int fail, u64 delivered,
                               const char *location, const char *headers) {
    u8 pl[1400];
    sbx_w_t w;
    u32 ll = location ? (u32)lx_strlen(location) : 0;
    u32 hl = headers ? (u32)lx_strlen(headers) : 0;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u32(&w, (u32)s->rtag);
    sbx_w_u32(&w, (u32)(s->rtag >> 32));
    sbx_w_u8(&w, 2);
    sbx_w_u32(&w, (u32)status);
    sbx_w_u32(&w, (u32)fail);
    sbx_w_u32(&w, (u32)delivered);
    sbx_w_u32(&w, (u32)(delivered >> 32));
    sbx_w_u32(&w, ll);
    if (ll) sbx_w_bytes(&w, location, ll);
    sbx_w_u32(&w, hl);
    if (hl) sbx_w_bytes(&w, headers, hl);
    if (!w.err) lx_fetch_send_resp(s->sess, pl, w.len);
}
static void lx_fetch_send_resp(int sess, const u8 *pl, u32 plen) {
    /* pl already holds the full FETCH_RESP payload (tag+kind+body). */
    sbx_host_send_sess(sess, SBX_FETCH_RESP, pl, plen);
}
static void lx_ws_fetch_req(int sess, u64 rtag, u8 kind, const char *url, const char *method,
                            const char *headers, const u8 *body, u32 body_len);
/* FETCH_REQ handler (called from the host drain). */
void sbx_lx_fetch_req(int sess, const u8 *payload, u32 plen) {
    sbx_r_t r;
    u64 rtag;
    u8 kind;
    const u8 *url_b, *m_b, *h_b, *body_b;
    u32 url_n, m_n, h_n, body_n;
    char url[2048], method[32], headers[2048];
    lx_fetch_sess_t *s;
    int rc;
    sbx_r_init(&r, payload, plen);
    { u32 lo = sbx_r_u32(&r), hi = sbx_r_u32(&r); rtag = ((u64)hi << 32) | lo; }
    kind = sbx_r_u8(&r);
    url_n = sbx_r_u32(&r); url_b = sbx_r_bytes(&r, url_n);
    m_n = sbx_r_u32(&r); m_b = sbx_r_bytes(&r, m_n);
    h_n = sbx_r_u32(&r); h_b = sbx_r_bytes(&r, h_n);
    body_n = sbx_r_u32(&r); body_b = sbx_r_bytes(&r, body_n);
    if (r.err || !url_b || !m_b || !h_b) return;
    if (kind == 4) { /* abort: drop the host job */
        int i;
        for (i = 0; i < LX_FETCH_SESS_MAX; i++) {
            if (lx_fetch_sess[i].used && lx_fetch_sess[i].sess == sess &&
                lx_fetch_sess[i].rtag == rtag) {
                net_async_abort_tag(lx_fetch_sess[i].htag);
                lx_fetch_free(&lx_fetch_sess[i]);
                break;
            }
        }
        return;
    }
    if (kind == 2 || kind == 3) { /* WebSocket open/send */
        /* envelope fields are length-prefixed (not NUL-terminated);
           copy into locals first. */
        char wurl[2048], wmethod[32], wheaders[2048];
        if (url_n >= sizeof(wurl) || m_n >= sizeof(wmethod) || h_n >= sizeof(wheaders)) return;
        lx_memcpy(wurl, url_b, url_n); wurl[url_n] = 0;
        lx_memcpy(wmethod, m_b, m_n); wmethod[m_n] = 0;
        lx_memcpy(wheaders, h_b, h_n); wheaders[h_n] = 0;
        lx_ws_fetch_req(sess, rtag, kind, wurl, wmethod, wheaders, body_b, body_n);
        return;
    }
    if (kind > 1) return;
    if (url_n >= sizeof(url) || m_n >= sizeof(method) || h_n >= sizeof(headers)) return;
    lx_memcpy(url, url_b, url_n); url[url_n] = 0;
    lx_memcpy(method, m_b, m_n); method[m_n] = 0;
    lx_memcpy(headers, h_b, h_n); headers[h_n] = 0;
    s = lx_fetch_alloc(sess, rtag);
    if (!s) return; /* table full: drop (renderer times out the job) */
    rc = net_async_submit_ex(url, method, (const char *)body_b, body_n,
                             h_n ? headers : 0, lx_fetch_sink, s, s->htag, false, false);
    if (rc != 0) {
        /* submit failed at once: answer with a failed done frame. */
        lx_fetch_send_done(s, 0, 1, 0, "", "");
        lx_fetch_free(s);
    }
}
/* Beat pump: headers, buffered chunks, completions. */
void sbx_lx_fetch_pump(void) {
    int i;
    /* H1-FIX2: LX mode only. In loopback mode the in-kernel renderer
       owns net_async directly; this pump's take_done would steal its
       completions (they are not LX jobs and would be discarded). */
    if (!sbx_lx_mode()) return;
    /* All sessions pump: a background session's data arrives first,
       its promises settle when the session is re-activated. */
    for (i = 0; i < LX_FETCH_SESS_MAX; i++) {
        lx_fetch_sess_t *s = &lx_fetch_sess[i];
        bool hdrs = false;
        int st = 0;
        u64 dlv = 0;
        if (!s->used) continue;
        if (!s->headers_sent && net_async_query(s->htag, &hdrs, &st, &dlv) && hdrs) {
            char hdrs_buf[1024];
            if (net_async_query_headers(s->htag, hdrs_buf, sizeof(hdrs_buf)))
                lx_fetch_send_headers(s, st, hdrs_buf);
            else
                lx_fetch_send_headers(s, st, "");
            s->headers_sent = true;
        }
        /* drain the buffered chunks (4 KiB frames) */
        while (s->out_off < s->out_len) {
            u32 n = s->out_len - s->out_off;
            u8 pl[LX_FETCH_CHUNK + 32];
            sbx_w_t w;
            if (n > LX_FETCH_CHUNK) n = LX_FETCH_CHUNK;
            sbx_w_init(&w, pl, sizeof(pl));
            sbx_w_u32(&w, (u32)s->rtag);
            sbx_w_u32(&w, (u32)(s->rtag >> 32));
            sbx_w_u8(&w, 1);
            sbx_w_u32(&w, n);
            sbx_w_bytes(&w, s->out + s->out_off, n);
            if (w.err) break;
            lx_fetch_send_resp(s->sess, pl, w.len);
            s->out_off += n;
        }
        if (s->out_off >= s->out_len) { s->out_off = 0; s->out_len = 0; }
    }
    /* completions (take_done hands them out one at a time) */
    for (;;) {
        int tag = -1, status = 0, fail = 0;
        long dlv = 0;
        char loc[256], hdrs[1024];
        lx_fetch_sess_t *s;
        if (!net_async_take_done(&tag, &status, &dlv, &fail, loc, sizeof(loc), hdrs, sizeof(hdrs))) break;
        s = lx_fetch_find_htag(tag);
        if (!s) continue; /* not an LX fetch job */
        if (!s->headers_sent) {
            lx_fetch_send_headers(s, status, hdrs);
            s->headers_sent = true;
        }
        /* flush any still-buffered chunks before the done frame */
        while (s->out_off < s->out_len) {
            u32 n = s->out_len - s->out_off;
            u8 pl[LX_FETCH_CHUNK + 32];
            sbx_w_t w;
            if (n > LX_FETCH_CHUNK) n = LX_FETCH_CHUNK;
            sbx_w_init(&w, pl, sizeof(pl));
            sbx_w_u32(&w, (u32)s->rtag);
            sbx_w_u32(&w, (u32)(s->rtag >> 32));
            sbx_w_u8(&w, 1);
            sbx_w_u32(&w, n);
            sbx_w_bytes(&w, s->out + s->out_off, n);
            if (w.err) break;
            lx_fetch_send_resp(s->sess, pl, w.len);
            s->out_off += n;
        }
        lx_fetch_send_done(s, status, fail, (u64)dlv, loc, hdrs);
        lx_fetch_free(s);
    }
}

/* ---- Stage 5: COOKIE_SET (host side) ----
 * Payload: host_len+host, path_len+path, u8 is_secure, cookie_len+cookie.
 * Writes the host cookie jar (net_cookie_set_js). */
void sbx_lx_cookie_set(const u8 *payload, u32 plen) {
    sbx_r_t r;
    u32 hl, pln, cl;
    const u8 *hb, *pb, *cb;
    u8 sec;
    char host[256], path[1024], cookie[1024];
    sbx_r_init(&r, payload, plen);
    hl = sbx_r_u32(&r); hb = sbx_r_bytes(&r, hl);
    pln = sbx_r_u32(&r); pb = sbx_r_bytes(&r, pln);
    sec = sbx_r_u8(&r);
    cl = sbx_r_u32(&r); cb = sbx_r_bytes(&r, cl);
    if (r.err || !hb || !pb || !cb) return;
    if (hl >= sizeof(host) || pln >= sizeof(path) || cl >= sizeof(cookie)) return;
    lx_memcpy(host, hb, hl); host[hl] = 0;
    lx_memcpy(path, pb, pln); path[pln] = 0;
    lx_memcpy(cookie, cb, cl); cookie[cl] = 0;
    net_cookie_set_js(host, path, sec != 0, cookie);
}

/* ---- Stage 5: WebSocket proxy (host side) ----
 * open/send arrive as FETCH_REQ kind=2 (url+protocols in headers)
 * and kind=3 (body = [opcode][message]); close arrives as WS_CLOSE.
 * The host owns the real socket (net_ws_*); sbx_lx_ws_pump (beat
 * context) forwards engine events as WS_EVENT frames. For OPEN the
 * negotiated subprotocol rides in the reason field. */
#define LX_WS_SESS_MAX 4
typedef struct {
    bool used;
    int sess;          /* owning LX session */
    u64 rtag;
    int htag;
} lx_ws_sess_t;
static lx_ws_sess_t lx_ws_sess[LX_WS_SESS_MAX];
static int lx_ws_htag_seq = 20000;

static lx_ws_sess_t *lx_ws_find_htag(int htag) {
    int i;
    for (i = 0; i < LX_WS_SESS_MAX; i++)
        if (lx_ws_sess[i].used && lx_ws_sess[i].htag == htag) return &lx_ws_sess[i];
    return 0;
}
static lx_ws_sess_t *lx_ws_find_rtag(int sess, u64 rtag) {
    int i;
    for (i = 0; i < LX_WS_SESS_MAX; i++)
        if (lx_ws_sess[i].used && lx_ws_sess[i].sess == sess &&
            lx_ws_sess[i].rtag == rtag) return &lx_ws_sess[i];
    return 0;
}
static void lx_ws_send_event(lx_ws_sess_t *s, u8 type, u8 opcode, int code,
                             const char *reason, const u8 *data, u32 len) {
    u8 pl[512 + 262144];
    sbx_w_t w;
    u32 rl = reason ? lx_strlen(reason) : 0;
    u64 rtag = s->rtag;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u32(&w, (u32)rtag);
    sbx_w_u32(&w, (u32)(rtag >> 32));
    sbx_w_u8(&w, type);
    sbx_w_u8(&w, opcode);
    sbx_w_u32(&w, (u32)code);
    sbx_w_u32(&w, rl);
    if (rl) sbx_w_bytes(&w, reason, rl);
    sbx_w_u32(&w, len);
    if (len) sbx_w_bytes(&w, data, len);
    if (!w.err) sbx_host_send_sess(s->sess, SBX_WS_EVENT, pl, w.len);
}
/* WS open/send, arriving as FETCH_REQ kind 2/3. Called from
 * sbx_lx_fetch_req (which parses the common envelope). */
static void lx_ws_fetch_req(int sess, u64 rtag, u8 kind, const char *url, const char *method,
                            const char *headers, const u8 *body, u32 body_len) {
    int i;
    (void)method;
    if (kind == 2) { /* open: headers carry the subprotocols */
        lx_ws_sess_t *s = 0;
        int rc;
        int slot = -1;
        for (i = 0; i < LX_WS_SESS_MAX; i++) if (!lx_ws_sess[i].used) { s = &lx_ws_sess[i]; slot = i; break; }
        if (!s) return;
        lx_memset(s, 0, sizeof(*s));
        s->used = true;
        s->sess = sess;
        s->rtag = rtag;
        /* host tag MUST be < WS_MAX (net_ws_submit range-checks it);
           use the session slot index. */
        s->htag = slot;
        rc = net_ws_submit(url, s->htag, headers ? headers : "");
        if (rc != 0) {
            /* open failed at once: answer with an ERR event. */
            lx_ws_send_event(s, WS_EV_ERR, 0, 0, "submit failed", 0, 0);
            lx_memset(s, 0, sizeof(*s));
        }
        return;
    }
    if (kind == 3) { /* send: body = [opcode][message] */
        lx_ws_sess_t *s = lx_ws_find_rtag(sess, rtag);
        u8 opcode;
        if (!s || body_len < 1) return;
        opcode = body[0];
        net_ws_send(s->htag, body + 1, body_len - 1, opcode);
        return;
    }
}
/* WS_CLOSE handler (drain context). */
void sbx_lx_ws_close(int sess, const u8 *payload, u32 plen) {
    sbx_r_t r;
    u64 rtag;
    u16 code;
    u32 rl;
    const u8 *rb;
    char reason[128];
    lx_ws_sess_t *s;
    sbx_r_init(&r, payload, plen);
    { u32 lo = sbx_r_u32(&r), hi = sbx_r_u32(&r); rtag = ((u64)hi << 32) | lo; }
    code = sbx_r_u16(&r);
    rl = sbx_r_u32(&r); rb = sbx_r_bytes(&r, rl);
    if (r.err || !rb) return;
    if (rl >= sizeof(reason)) rl = sizeof(reason) - 1;
    lx_memcpy(reason, rb, rl); reason[rl] = 0;
    s = lx_ws_find_rtag(sess, rtag);
    if (!s) return;
    /* Do NOT drop the session here: the engine still owes the page
       its terminal event (the pump pushes WS_EV_CLOSE at peer close
       or at the close deadline, and ws_fail_locked pushes ERR+CLOSE),
       and sbx_lx_ws_pump forwards events by htag -- with the session
       gone they were silently discarded and the page's onclose never
       fired. The pump drops the session when it forwards the CLOSE.
       Drop at once only when the engine has no live record (rc != 0:
       no event will ever come). */
    if (net_ws_close(s->htag, code, reason) != 0)
        lx_memset(s, 0, sizeof(*s));
}
/* Beat pump: forward engine events as WS_EVENT frames. */
void sbx_lx_ws_pump(void) {
    int tag, type, opcode, code;
    /* H1-FIX2: LX mode only (same shared-queue reason as fetch). */
    if (!sbx_lx_mode()) return;
    u8 *data = 0;
    u32 len = 0;
    char reason[128];
    lx_ws_sess_t *s;
    for (;;) {
        if (!net_ws_take_event(&tag, &type, &opcode, &data, &len, &code, reason, sizeof(reason))) break;
        s = lx_ws_find_htag(tag);
        if (!s) { if (data) kfree(data); continue; }
        if (type == WS_EV_OPEN) {
            /* capture the negotiated subprotocol into the reason field */
            char proto[64];
            if (net_ws_get_protocol(tag, proto, sizeof(proto)) == 0)
                lx_ws_send_event(s, (u8)type, (u8)opcode, code, proto, 0, 0);
            else
                lx_ws_send_event(s, (u8)type, (u8)opcode, code, "", 0, 0);
        } else {
            lx_ws_send_event(s, (u8)type, (u8)opcode, code, reason, data, len);
        }
        if (data) kfree(data);
        data = 0; len = 0;
        if (type == WS_EV_CLOSE) {
            /* Session ends with the CLOSE event only. An ERR must NOT
               drop it: the engine's one ERR push site (ws_fail_locked)
               always queues CLOSE immediately behind it in the same
               lock hold, so dropping here ate the CLOSE and the page
               saw onerror without ever seeing onclose. */
            lx_memset(s, 0, sizeof(*s));
        }
    }
}

/* ---- Stage 5: MEDIA proxy (host side) ----
 * The renderer sends MEDIA_CMD; the host runs the real MJPEG engine
 * (net.c med_tab) and streams MEDIA_STATE back. The host also owns
 * frame decoding (sbx_lx_media_pump, beat context, mirrors
 * browser_video_pump) and composites decoded fronts over the last
 * PRESENT's video rects (sbx_lx_video_overlay, render context).
 * The front swap (pump) and the overlay both hold js_lock, mirroring
 * the kernel pump's discipline; the overlay reads the last PRESENT's
 * rects (lx_vids, written by the drain) without a lock, as blit does
 * for gen/which -- a torn rect list costs at most one garbled frame.
 */
#define LX_MED_SESS_MAX 4
typedef struct {
    int used;
    int sess;      /* owning LX session */
    u32 rtag;      /* renderer tag (MEDIA_CMD rtag) */
    int htag;      /* host engine tag (net_media_submit) */
    int paused, ended, error;
    u32 seq;       /* decoded frames handed to the front */
    u32 dropped;
    img_t front, back;
    int has_front;
    u64 last_bytes; u32 last_frames; u64 last_total;
} lx_med_sess_t;
static lx_med_sess_t lx_med_sess[LX_MED_SESS_MAX];
static int lx_med_overlay_logged[SBX_LX_SESS_MAX];

static u32 lx_med_fnv1a(const u8 *p, u32 n) {
    u32 h = 2166136261u, i;
    for (i = 0; i < n; i++) { h ^= p[i]; h *= 16777619u; }
    return h;
}

static lx_med_sess_t *lx_med_by_rtag(int sess, u32 rtag) {
    int i;
    for (i = 0; i < LX_MED_SESS_MAX; i++)
        if (lx_med_sess[i].used && lx_med_sess[i].sess == sess &&
            lx_med_sess[i].rtag == rtag) return &lx_med_sess[i];
    return 0;
}

static lx_med_sess_t *lx_med_by_htag(int htag) {
    int i;
    for (i = 0; i < LX_MED_SESS_MAX; i++)
        if (lx_med_sess[i].used && lx_med_sess[i].htag == htag) return &lx_med_sess[i];
    return 0;
}

static lx_med_sess_t *lx_med_alloc(int sess, u32 rtag, int htag) {
    int i;
    for (i = 0; i < LX_MED_SESS_MAX; i++) {
        if (!lx_med_sess[i].used) {
            lx_memset(&lx_med_sess[i], 0, sizeof(lx_med_sess[i]));
            lx_med_sess[i].used = 1;
            lx_med_sess[i].sess = sess;
            lx_med_sess[i].rtag = rtag;
            lx_med_sess[i].htag = htag;
            return &lx_med_sess[i];
        }
    }
    return 0;
}

static void lx_med_free(lx_med_sess_t *s) {
    img_release(&s->front);
    img_release(&s->back);
    lx_memset(s, 0, sizeof(*s));
}

static void lx_med_close_sess(int sess) {
    int i;
    for (i = 0; i < LX_MED_SESS_MAX; i++) {
        if (lx_med_sess[i].used && lx_med_sess[i].sess == sess) {
            net_media_close_tag(lx_med_sess[i].htag);
            lx_med_free(&lx_med_sess[i]);
        }
    }
    if (sess >= 0 && sess < SBX_LX_SESS_MAX) lx_med_overlay_logged[sess] = 0;
}

/* Send one MEDIA_STATE frame for a session (stats read fresh). */
static void lx_med_send_state(lx_med_sess_t *s, u8 ev) {
    u8 pl[64];
    sbx_w_t w;
    /* Start from the last known stats: the engine frees its record
       when it pushes ENDED/ERROR (med_end_from_c kmemsets it), so
       stats fail after the end. Report last-known, never a zeroed
       rewind -- the renderer's nominal clock (seq) must stay
       monotonic across the end of a finite stream. */
    u64 bytes = s->last_bytes; u32 frames = s->last_frames; u64 total = s->last_total;
    if (s->htag >= 0) net_media_stats(s->htag, &bytes, &frames, &total);
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u8(&w, 0); /* kind: video */
    sbx_w_u32(&w, s->rtag);
    sbx_w_u8(&w, ev);
    sbx_w_u32(&w, frames * 1000u); /* time_ms: nominal 1 frame = 1 s */
    sbx_w_u32(&w, 0); /* dur_ms: NaN until ended (renderer derives) */
    sbx_w_u8(&w, s->paused ? 1 : 0);
    sbx_w_u8(&w, s->ended ? 1 : 0);
    sbx_w_u8(&w, s->error ? 1 : 0);
    sbx_w_u32(&w, (u32)bytes);
    sbx_w_u32(&w, (u32)(bytes >> 32));
    sbx_w_u32(&w, frames);
    sbx_w_u32(&w, (u32)total);
    sbx_w_u32(&w, (u32)(total >> 32));
    /* video-dims: natural frame size for videoWidth/videoHeight. */
    sbx_w_u32(&w, s->has_front ? (u32)s->front.w : 0);
    sbx_w_u32(&w, s->has_front ? (u32)s->front.h : 0);
    if (!w.err) sbx_host_send_sess(s->sess, SBX_MEDIA_STATE, pl, w.len);
    s->last_bytes = bytes; s->last_frames = frames; s->last_total = total;
}

/* MEDIA_CMD handler (called from the host drain). kind=1 (audio) is
 * not proxied in Stage 5; the renderer never sends it. */
void sbx_lx_media_cmd(int sess, const u8 *payload, u32 plen) {
    sbx_r_t r;
    u8 kind, op;
    u32 rtag;
    lx_med_sess_t *s;
    sbx_r_init(&r, payload, plen);
    kind = sbx_r_u8(&r);
    op = sbx_r_u8(&r);
    rtag = sbx_r_u32(&r);
    if (r.err || kind != 0) return;
    switch (op) {
    case SBX_MEDIA_OP_SUBMIT: {
        u32 url_n = sbx_r_u32(&r);
        const u8 *url_b = sbx_r_bytes(&r, url_n);
        char url[2048];
        int htag;
        if (r.err || !url_b || url_n >= sizeof(url)) return;
        lx_memcpy(url, url_b, url_n);
        url[url_n] = 0;
        htag = net_media_submit(url);
        if (htag < 0) {
            /* Async submit: the renderer only learns of failure via
               the ERROR state (it already allocated its slot). */
            lx_med_sess_t tmp;
            lx_memset(&tmp, 0, sizeof(tmp));
            tmp.sess = sess;
            tmp.rtag = rtag; tmp.htag = -1; tmp.error = 1;
            lx_med_send_state(&tmp, MED_EV_ERROR);
            return;
        }
        s = lx_med_by_rtag(sess, rtag);
        if (s) { net_media_close_tag(s->htag); lx_med_free(s); }
        s = lx_med_alloc(sess, rtag, htag);
        if (!s) { net_media_close_tag(htag); return; }
        break;
    }
    case SBX_MEDIA_OP_PAUSE: {
        u8 p = sbx_r_u8(&r);
        if (r.err) return;
        s = lx_med_by_rtag(sess, rtag);
        if (!s) return;
        s->paused = p ? 1 : 0;
        net_media_pause(s->htag, p != 0);
        break;
    }
    case SBX_MEDIA_OP_SEEK: {
        u32 lo = sbx_r_u32(&r), hi = sbx_r_u32(&r);
        u64 off = ((u64)hi << 32) | lo;
        if (r.err) return;
        s = lx_med_by_rtag(sess, rtag);
        if (!s) return;
        net_media_seek(s->htag, off);
        break;
    }
    case SBX_MEDIA_OP_CLOSE_TAG:
        s = lx_med_by_rtag(sess, rtag);
        if (!s) return;
        net_media_close_tag(s->htag);
        lx_med_free(s);
        break;
    case SBX_MEDIA_OP_CLOSE_ALL:
        lx_med_close_sess(sess);
        break;
    default:
        break;
    }
}

/* Beat-context pump: (a) decode at most one pending frame per
 * session (mirrors browser_video_pump); (b) forward engine events;
 * (c) push state when stats moved (at most once per beat). */
void sbx_lx_media_pump(void) {
    int i;
    lx_med_sess_t *s;
    /* All sessions pump: decode/forward for every live renderer. */
    for (i = 0; i < LX_MED_SESS_MAX; i++) {
        const u8 *data = 0; u32 len = 0;
        img_t tmp; u64 t0; u32 ms, sha;
        s = &lx_med_sess[i];
        if (!s->used || s->htag < 0 || s->paused) continue;
        js_lock();
        if (!net_media_frame_peek(s->htag, &data, &len)) { js_unlock(); continue; }
        t0 = sched_ticks_count();
        tmp.px = 0; tmp.w = 0; tmp.h = 0;
        if (!img_decode(data, len, &tmp) || !tmp.px) {
            if (tmp.px) img_release(&tmp);
            s->dropped++;
            serial_text("[VID] decode-fail tag="); serial_hex32((u32)s->htag);
            serial_text(" len="); serial_hex32(len); serial_text("\r\n");
            net_media_frame_done(s->htag);
            js_unlock();
            continue;
        }
        ms = (u32)((sched_ticks_count() - t0) * 10);
        img_release(&s->back);
        s->back = tmp;
        { img_t sw = s->front; s->front = s->back; s->back = sw; }
        s->has_front = 1;
        s->seq++;
        sha = lx_med_fnv1a((const u8 *)s->front.px, (u32)(s->front.w * s->front.h * 4));
        serial_text("[VID] frame tag="); serial_hex32((u32)s->htag);
        serial_text(" seq="); serial_hex32(s->seq);
        serial_text(" len="); serial_hex32(len);
        serial_text(" sha="); serial_hex32(sha);
        serial_text(" ms="); serial_hex32(ms); serial_text("\r\n");
        net_media_frame_done(s->htag);
        js_unlock();
    }
    for (;;) {
        int htag = -1, type = 0;
        if (!net_media_take_event(&htag, &type)) break;
        s = lx_med_by_htag(htag);
        if (!s) continue;
        if (type == MED_EV_ENDED) s->ended = 1;
        if (type == MED_EV_ERROR) s->error = 1;
        lx_med_send_state(s, (u8)type);
    }
    for (i = 0; i < LX_MED_SESS_MAX; i++) {
        u64 bytes = 0; u32 frames = 0; u64 total = 0;
        s = &lx_med_sess[i];
        if (!s->used || s->htag < 0) continue;
        if (!net_media_stats(s->htag, &bytes, &frames, &total)) continue;
        if (bytes != s->last_bytes || frames != s->last_frames || total != s->last_total)
            lx_med_send_state(s, 0);
    }
}

/* ==== DRAFT: insert into src/sbx_lx_host.c Stage 5 section (after the
 * MEDIA proxy block), plus `#include "audio.h"` beside the net.h/img.h
 * includes at the Stage 5 section head. Decls go to sbx_lx_host.h
 * (see patches.md). Serial prefix [AUDP]. ==== */

/* ---- audio-pcm step: PCM proxy (host side). The renderer decodes
 * WAV locally and streams canonical PCM; the host owns the real DAC
 * (audio.c facade, one output stream). Per-session state mirrors the
 * media proxy; a single global owner arbitrates the DAC: the last
 * BEGIN wins (audio_stream_begin reprograms the stream on the kernel
 * path too), writes from a non-owner session are dropped so tabs can
 * never interleave into each other's audio. A data frame whose
 * offset is not the expected next offset means a lost/reordered
 * chunk: the stream is stopped and latched dead (honest silence, no
 * garbage audio); the renderer is told via STATE dead=1 and falls
 * back to its silent nominal clock, like the kernel dac_dead path. */
typedef struct {
    bool used;
    int sess;
    bool streaming;     /* BEGIN accepted (rc == 0) */
    bool begun;         /* a BEGIN was accepted (format programmed) */
    bool dead;          /* stream latched dead (gap / write failure) */
    u32 expect_off;     /* next AUD_DATA offset expected */
    u32 last_played;    /* last STATE played pushed */
    u32 foreign_drops;  /* non-owner DATA frames dropped */
} lx_aud_sess_t;

static lx_aud_sess_t lx_aud_sess[SBX_LX_SESS_MAX];
static int lx_aud_owner = -1;   /* sess owning the DAC, -1 = none */

static lx_aud_sess_t *lx_aud_by_sess(int sess) {
    int i;
    for (i = 0; i < SBX_LX_SESS_MAX; i++)
        if (lx_aud_sess[i].used && lx_aud_sess[i].sess == sess) return &lx_aud_sess[i];
    return 0;
}

static lx_aud_sess_t *lx_aud_get(int sess) {
    lx_aud_sess_t *s = lx_aud_by_sess(sess);
    int i;
    if (s) return s;
    for (i = 0; i < SBX_LX_SESS_MAX; i++) {
        if (!lx_aud_sess[i].used) {
            lx_memset(&lx_aud_sess[i], 0, sizeof(lx_aud_sess[i]));
            lx_aud_sess[i].used = true;
            lx_aud_sess[i].sess = sess;
            return &lx_aud_sess[i];
        }
    }
    return 0;
}

static void lx_aud_send_begin_rc(int sess, int rc) {
    u8 pl[32];
    sbx_w_t w;
    const char *nm = audio_name();
    int i;
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u8(&w, SBX_AUD_STATE_BEGIN_RC);
    sbx_w_u32(&w, (u32)rc);  /* int -> u32: two's complement bits preserved */
    for (i = 0; i < 24; i++) sbx_w_u8(&w, (u8)(nm && nm[i] ? nm[i] : 0));
    if (!w.err) sbx_host_send_sess(sess, SBX_AUD_STATE, pl, w.len);
}

static void lx_aud_send_state(lx_aud_sess_t *s) {
    u8 pl[16];
    sbx_w_t w;
    u32 played = audio_stream_played();
    sbx_w_init(&w, pl, sizeof(pl));
    sbx_w_u8(&w, SBX_AUD_STATE_STATE);
    sbx_w_u32(&w, played);
    sbx_w_u8(&w, (s->streaming && !s->dead) ? 1 : 0);
    sbx_w_u8(&w, s->dead ? 1 : 0);
    if (!w.err) sbx_host_send_sess(s->sess, SBX_AUD_STATE, pl, w.len);
    s->last_played = played;
}

/* Stop this session's stream if it owns the DAC; release ownership. */
static void lx_aud_release(lx_aud_sess_t *s) {
    if (lx_aud_owner == s->sess) {
        audio_stream_stop();
        lx_aud_owner = -1;
    }
    s->streaming = false;
}

/* AUD_CMD handler (drain context). */
void sbx_lx_aud_cmd(int sess, const u8 *payload, u32 plen) {
    sbx_r_t r;
    u8 op;
    lx_aud_sess_t *s;
    sbx_r_init(&r, payload, plen);
    op = sbx_r_u8(&r);
    if (r.err) return;
    switch (op) {
    case SBX_AUD_OP_BEGIN: {
        u32 rate = sbx_r_u32(&r), ch = sbx_r_u32(&r), bits = sbx_r_u32(&r);
        int rc;
        if (r.err) return;
        s = lx_aud_get(sess);
        if (!s) { lx_aud_send_begin_rc(sess, -2); return; }
        /* Last BEGIN wins the DAC (kernel begin reprograms the one
           backend stream the same way); stop the previous owner. */
        if (lx_aud_owner >= 0 && lx_aud_owner != sess) {
            lx_aud_sess_t *o = lx_aud_by_sess(lx_aud_owner);
            audio_stream_stop();
            lx_aud_owner = -1;
            if (o) { o->streaming = false; lx_aud_send_state(o); }
        }
        rc = audio_stream_begin(rate, ch, bits);
        s->dead = false;
        s->expect_off = 0;
        s->last_played = 0;
        s->streaming = (rc == 0);
        s->begun = (rc == 0);
        if (rc == 0) lx_aud_owner = sess;
        serial_text("[AUDP] begin sess="); serial_hex32((u32)sess);
        serial_text(" rate="); serial_hex32(rate);
        serial_text(" rc="); serial_hex32((u32)rc); serial_text("\r\n");
        lx_aud_send_begin_rc(sess, rc);
        break;
    }
    case SBX_AUD_OP_STOP:
        s = lx_aud_by_sess(sess);
        if (!s) return;
        lx_aud_release(s);
        serial_text("[AUDP] stop sess="); serial_hex32((u32)sess); serial_text("\r\n");
        break;
    case SBX_AUD_OP_VOLUME: {
        u32 pct = sbx_r_u32(&r);
        if (r.err) return;
        audio_set_volume((int)pct);
        break;
    }
    default:
        break;
    }
}

/* AUD_DATA handler (drain context): one PCM chunk for the owner's
 * stream. Verified against the session's expected offset before the
 * backend is touched; the frame decoder has already capped plen at
 * SBX_MAX_PAYLOAD, and len is re-checked against AUD_STREAM_CHUNK. */
void sbx_lx_aud_data(int sess, const u8 *payload, u32 plen) {
    sbx_r_t r;
    u32 off, len;
    const u8 *pcm;
    lx_aud_sess_t *s;
    sbx_r_init(&r, payload, plen);
    off = sbx_r_u32(&r);
    len = sbx_r_u32(&r);
    if (r.err || len == 0 || len > AUD_STREAM_CHUNK) return;
    pcm = sbx_r_bytes(&r, len);
    if (r.err || !pcm) return;
    s = lx_aud_by_sess(sess);
    if (!s || s->dead) return;
    if (lx_aud_owner >= 0 && lx_aud_owner != sess) {
        s->foreign_drops++;
        if (s->foreign_drops == 1) {
            serial_text("[AUDP] foreign-write sess="); serial_hex32((u32)sess);
            serial_text(" dropped\r\n");
        }
        return;
    }
    if (!s->streaming) {
        /* Stopped (pause, or the chunk-advance stop): the renderer
           is (re)submitting after a stop. The backend stream was
           stopped but the format is still programmed -- the kernel
           path reprograms the DMA with stop+write the same way, so
           a write restarts it; no new BEGIN is needed. Resume here:
           take ownership back and accept this frame's offset as the
           new position (the resume re-submits the chunk containing
           played, which is not expect_off). A session that never
           began successfully has nothing to resume. Without this,
           every post-STOP frame was silently dropped and the LX
           path never played past chunk 0 (o220 run6 boot2). */
        if (!s->begun) return;
        s->expect_off = off;
        s->streaming = true;
        lx_aud_owner = sess;
    }
    if (off != s->expect_off) {
        /* Lost/reordered chunk: stop rather than play garbage. */
        serial_text("[AUDP] gap sess="); serial_hex32((u32)sess);
        serial_text(" off="); serial_hex32(off);
        serial_text(" want="); serial_hex32(s->expect_off); serial_text("\r\n");
        lx_aud_release(s);
        s->dead = true;
        lx_aud_send_state(s);
        return;
    }
    if (audio_stream_write(pcm, len) != 0) {
        serial_text("[AUDP] write-fail sess="); serial_hex32((u32)sess); serial_text("\r\n");
        lx_aud_release(s);
        s->dead = true;
        lx_aud_send_state(s);
        return;
    }
    s->expect_off += len;
}

/* Beat-context pump: push played/active state for the owning
 * session while it streams (played is diagnostic; the renderer's
 * nominal clock is authoritative, as on the kernel path).
 * Named _host_pump: the renderer has its own static sbx_lx_aud_pump
 * (browser_rend.c) and the two must not collide. */
void sbx_lx_aud_host_pump(void) {
    lx_aud_sess_t *s;
    if (lx_aud_owner < 0) return;
    s = lx_aud_by_sess(lx_aud_owner);
    if (!s || !s->streaming) return;
    if (audio_stream_played() != s->last_played || s->dead)
        lx_aud_send_state(s);
}

/* Session teardown (alongside lx_med_close_sess): a dead renderer
 * leaves at most the already-submitted chunk (<= 0.68 s) in the
 * backend buffer; stop its stream and release the DAC. */
void sbx_lx_aud_close_sess(int sess) {
    lx_aud_sess_t *s = lx_aud_by_sess(sess);
    if (!s) return;
    lx_aud_release(s);
    lx_memset(s, 0, sizeof(*s));
}

/* Composite decoded fronts over the last PRESENT's video rects
 * (render context, after sbx_lx_blit_content). Nearest-neighbour
 * scale, same as the row loop; transparent pixels stay black (the
 * renderer's no-frame paint). */
void sbx_lx_video_overlay_sess(int sess, int cx, int ctop, int cw, int ch) {
    const sbx_px_rect_t *rects;
    sbx_lx_sess_t *rs = lx_get(sess);
    u32 n, i;
    if (!rs || !rs->ready) return;
    n = sbx_lx_vid_rects_sess(sess, &rects);
    if (!n) return;
    js_lock();
    for (i = 0; i < n; i++) {
        lx_med_sess_t *s = lx_med_by_rtag(sess, rects[i].idx);
        int rx = cx + rects[i].x, ry = ctop + rects[i].y;
        int rw = rects[i].w, rh = rects[i].h;
        int fw, fh, dy;
        if (!s || !s->has_front || !s->front.px) continue;
        fw = s->front.w; fh = s->front.h;
        if (fw <= 0 || fh <= 0) continue;
        if (rx < cx || ry < ctop) continue; /* rects are clipped in-bounds by construction */
        if (rx + rw > cx + cw) rw = cx + cw - rx;
        if (ry + rh > ctop + ch) rh = ctop + ch - ry;
        if (rw <= 0 || rh <= 0 || rw > 1024) continue;
        for (dy = 0; dy < rh; dy++) {
            int sy = dy * fh / rh, dx;
            for (dx = 0; dx < rw; dx++) {
                int sx = dx * fw / rw;
                u32 c = s->front.px[sy * fw + sx];
                lx_line[dx] = ((c >> 24) < 128) ? 0x00000000u : (c & 0x00FFFFFFu);
            }
            console_blit_row((u64)rx, (u64)(ry + dy), (u64)rw, lx_line);
        }
        if (!lx_med_overlay_logged[sess]) {
            u32 cpx;
            lx_med_overlay_logged[sess] = 1;
            cpx = console_get_pixel((u64)(rx + rw / 2), (u64)(ry + rh / 2));
            serial_text("[SBX] VID-OVERLAY rtag=");
            serial_hex32(s->rtag);
            serial_text(" rect="); serial_hex32(rects[i].x);
            serial_text(","); serial_hex32(rects[i].y);
            serial_text(" "); serial_hex32((u32)rw);
            serial_text("x"); serial_hex32((u32)rh);
            serial_text(" cpx="); serial_hex32(cpx);
            serial_text("\r\n");
        }
    }
    js_unlock();
}
void sbx_lx_video_overlay(int cx, int ctop, int cw, int ch) {
    if (lx_active < 0) return;
    sbx_lx_video_overlay_sess(lx_active, cx, ctop, cw, ch);
}

/* Clear all fetch/WS sessions (renderer death/respawn). Aborts the
 * host-side engine jobs so a fresh renderer reusing tags cannot
 * collide with stale completions. */
static void lx_sessions_clear_sess(int sess) {
    int i;
    for (i = 0; i < LX_FETCH_SESS_MAX; i++) {
        if (lx_fetch_sess[i].used && lx_fetch_sess[i].sess == sess) {
            net_async_abort_tag(lx_fetch_sess[i].htag);
            lx_fetch_free(&lx_fetch_sess[i]);
        }
    }
    for (i = 0; i < LX_WS_SESS_MAX; i++) {
        if (lx_ws_sess[i].used && lx_ws_sess[i].sess == sess) {
            net_ws_abort_tag(lx_ws_sess[i].htag);
            lx_memset(&lx_ws_sess[i], 0, sizeof(lx_ws_sess[i]));
        }
    }
    lx_med_close_sess(sess);
    sbx_lx_aud_close_sess(sess);
}
