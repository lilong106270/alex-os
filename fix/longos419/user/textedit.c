/* textedit: Alex OS native multi-tab text editor (A-class fill-in).
   Freestanding GUI app on the native int 0x80 syscalls (paint pattern).
   Tabs: up to 8, each with its own mmap'd 512KB buffer, cursor, scroll,
   modified flag, find state and undo/redo op-log. Large files: open
   up to 512KB per tab (stat first, over-cap refused loudly); read/write
   loops; find (Ctrl+F / F3) with amber highlight; Ctrl+N/W/Tab switch.
   Layered drawing from the first line (logs round rule): all fill_rect
   into the canvas -> canvas_show -> all text2 after the composite;
   expose repaints TEXT ONLY, never canvas_show.
   Pinyin IME (D2, stage 92): keys feed the system IME service via
   native syscall 88 (ime_key); Ctrl+Space toggles, candidates show
   on the desktop overlay bar, commits insert as UTF-8. There is no
   drag-select yet (click places the
   cursor); no clipboard; tabs are single-window (no split view).
   Startup runs a self-test through the real code paths (tab ops,
   insert/delete/undo/redo, find, line math, cap boundary, plus guest
   only: real mmap alloc, 300KB fill, file save/reopen round-trip)
   and prints TEXTEDIT-SELFTEST on the serial port. */
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned char u8;
typedef long i64;

#ifdef HOST_TEST
/* Host cross-check: syscalls stubbed; serial writes captured; tab
   buffers come from a static host arena (the guest path uses mmap). */
static char host_out[16384];
static int host_out_n;
static i64 sc1(u64 n, u64 a) { (void)n; (void)a; return 0; }
static i64 sc2(u64 n, u64 a, u64 b) { (void)n; (void)a; (void)b; return 0; }
static i64 sc3(u64 n, u64 a, u64 b, u64 c) {
    if (n == 1) { const char *s = (const char *)b; while (*s && host_out_n < 16000) host_out[host_out_n++] = *s++; host_out[host_out_n] = 0; }
    (void)a; (void)c; return 0;
}
#else
static inline i64 sc1(u64 n, u64 a) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a) : "memory"); return r;
}
static inline i64 sc2(u64 n, u64 a, u64 b) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b) : "memory"); return r;
}
static inline i64 sc3(u64 n, u64 a, u64 b, u64 c) {
    i64 r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(n), "c"(a), "d"(b), "S"(c) : "memory"); return r;
}
#endif

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void puts1(const char *s) { sc3(1, 1, (u64)s, (u64)slen(s)); }
static void mem_set(void *d, int v, u32 n) { u8 *p = (u8 *)d; for (u32 i = 0; i < n; i++) p[i] = (u8)v; }
static void mem_cpy(void *d, const void *s, u32 n) { u8 *a = (u8 *)d; const u8 *b = (const u8 *)s; for (u32 i = 0; i < n; i++) a[i] = b[i]; }
static void mem_move(void *d, const void *s, u32 n) {
    u8 *a = (u8 *)d; const u8 *b = (const u8 *)s;
    if (a < b) { for (u32 i = 0; i < n; i++) a[i] = b[i]; }
    else if (a > b) { for (u32 i = n; i > 0; i--) a[i - 1] = b[i - 1]; }
}
static int mem_cmp(const void *a, const void *b, u32 n) {
    const u8 *x = (const u8 *)a, *y = (const u8 *)b;
    for (u32 i = 0; i < n; i++) if (x[i] != y[i]) return (int)x[i] - (int)y[i];
    return 0;
}
static void udec(char *d, int v) {
    char t[12]; int n = 0;
    if (v == 0) { d[0] = '0'; d[1] = 0; return; }
    if (v < 0) { d[0] = '-'; d[1] = 0; udec(d + 1, -v); return; }
    while (v > 0) { t[n++] = (char)('0' + v % 10); v /= 10; }
    int i = 0; while (n > 0) d[i++] = t[--n]; d[i] = 0;
}
static void cat_s(char *d, int *n, const char *s) { while (*s) d[(*n)++] = *s++; d[*n] = 0; }
static void cat_i(char *d, int *n, int v) { char t[12]; udec(t, v); cat_s(d, n, t); }
static void scopy(char *d, const char *s, int cap) { int i = 0; while (s[i] && i < cap - 1) { d[i] = s[i]; i++; } d[i] = 0; }

/* ---- geometry (content coords; window 640x480 at (320,70)) ----
   Close box lands at ~(943,82): clear of the desktop icon column
   (x>=968) - the WM hit-order pitfall (passkeys round). */
#define WW 640
#define WH 480
#define TAB_Y 2
#define TAB_H 20
#define TAB_W 78
#define PATH_Y 26
#define PATH_H 20
#define TEXT_Y 52
#define STATUS_Y (WH - 18)
#define FG     0xffffffu
#define TXTC   0x00d8e2eau
#define DIMC   0x009fb6c2u
#define PANEL  0x001f2d3du
#define ACCENT 0x0000c8c8u
#define CURBG  0x002a4a6eu
#define ERRC   0x00f08080u
#define HLBG   0x00c8a018u   /* find-match highlight (amber) */
#define TABBG  0x00263238u

/* ---- tabs ---- */
#define MAX_TABS 8
#define TAB_CAP (512 * 1024)
#define UNDO_OPS 32
#define UNDO_POOL (32 * 1024)
typedef struct {
    int type;       /* 1 = insert (undo: delete span), 2 = delete (undo: re-insert pool bytes) */
    int pos;
    int len;
    int pool_off;   /* offset of the op's bytes in the tab's undo/redo pool */
} uop_t;
typedef struct {
    char *buf;      /* mmap'd TAB_CAP (guest) or host-arena slice (host test) */
    int cap;
    int tlen;
    int cur;
    int top_row;
    int hoff;
    int modified;
    char path[128];
    int hl_pos, hl_len;    /* current find match span, -1 = none */
    char find_buf[64];
    char last_find[64];
    /* undo/redo op-log rings (per tab) */
    uop_t uops[UNDO_OPS];
    int uhead, ucount;
    u8 upool[UNDO_POOL];
    int upool_head;
    uop_t rops[UNDO_OPS];
    int rhead, rcount;
    u8 rpool[UNDO_POOL];
    int rpool_head;
    int undo_broken;        /* set when a too-large edit clears the undo ring */
} tab_t;

static tab_t tabs[MAX_TABS];
static int ntabs;
static int cur_tab;
static int tab_magic;       /* set by tabs_init, never trust .bss */

#ifdef HOST_TEST
static u8 host_arena[MAX_TABS * TAB_CAP];
static int host_arena_next;
static char *tab_alloc(void) {
    if (host_arena_next >= MAX_TABS) return 0;
    char *p = (char *)host_arena + (u32)host_arena_next * TAB_CAP;
    host_arena_next++;
    return p;
}
static void tab_free(char *p) { (void)p; }
#else
static char *tab_alloc(void) {
    i64 va = sc3(46, 0, (u64)TAB_CAP, 3);   /* mmap: len rdx, prot rsi (3 = RW) */
    if (va == -1) return 0;
    return (char *)(u64)va;
}
static void tab_free(char *p) { sc2(47, (u64)p, (u64)TAB_CAP); }  /* munmap */
#endif

static void tab_init(tab_t *t, char *buf, const char *path) {
    t->buf = buf; t->cap = TAB_CAP; t->tlen = 0; t->cur = 0;
    t->top_row = 0; t->hoff = 0; t->modified = 0;
    scopy(t->path, path, 128);
    t->hl_pos = -1; t->hl_len = 0;
    t->find_buf[0] = 0; t->last_find[0] = 0;
    t->uhead = 0; t->ucount = 0; t->upool_head = 0;
    t->rhead = 0; t->rcount = 0; t->rpool_head = 0;
    t->undo_broken = 0;
    if (buf) buf[0] = 0;
}

/* op-log push: stores the op's bytes in the ring's pool. Returns 0 ok,
   -1 if the op does not fit (caller clears the ring and flags it). */
static int oplog_push(uop_t *ops, int *head, int *count, u8 *pool, int *pool_head,
                      int type, int pos, const char *bytes, int len) {
    if (len < 0 || len > UNDO_POOL) return -1;
    while (*count >= UNDO_OPS || *pool_head + len > UNDO_POOL) {
        if (*count == 0) return -1;
        /* evict oldest op: drop its bytes by compacting the pool */
        int first = ops[0].pool_off;
        int second = *count > 1 ? ops[1].pool_off : *pool_head;
        int drop = second - first;
        if (drop > 0) {
            for (int i = 0; i < *pool_head - second; i++) pool[first + i] = pool[second + i];
            for (int i = 1; i < *count; i++) ops[i - 1] = ops[i];
            for (int i = 0; i < *count - 1; i++) ops[i].pool_off -= drop;
            *pool_head -= drop;
        } else {
            for (int i = 1; i < *count; i++) ops[i - 1] = ops[i];
        }
        (*count)--;
        *head = *count;
    }
    int s = (*head) % UNDO_OPS;
    ops[s].type = type; ops[s].pos = pos; ops[s].len = len; ops[s].pool_off = *pool_head;
    for (int i = 0; i < len; i++) pool[*pool_head + i] = (u8)bytes[i];
    *pool_head += len;
    (*head)++;
    if (*count < UNDO_OPS) (*count)++;
    return 0;
}
static void oplog_clear(uop_t *ops, int *head, int *count, int *pool_head) {
    (void)ops; *head = 0; *count = 0; *pool_head = 0;
}
static int oplog_pop(uop_t *ops, int *head, int *count, uop_t *out) {
    if (*count == 0) return -1;
    (*head)--;
    if (*head < 0) *head += UNDO_OPS;
    (*count)--;
    *out = ops[(*head) % UNDO_OPS];
    return 0;
}

/* ---- tab buffer ops (all state changes go through these) ---- */
static int tab_insert(tab_t *t, const char *ins, int n, int record) {
    if (n <= 0) return 0;
    if (t->tlen + n >= t->cap) return -1;   /* cap refused, loudly */
    if (record) {
        /* coalesce with the previous insert op when contiguous */
        int coalesced = 0;
        if (t->ucount > 0) {
            /* uhead==ucount invariant: newest op is at ucount-1, and
               its pool bytes end at upool_head */
            uop_t *last = &t->uops[t->ucount - 1];
            if (last->type == 1 && last->pos + last->len == t->cur &&
                last->pool_off + last->len == t->upool_head &&
                t->upool_head + n <= UNDO_POOL) {
                for (int i = 0; i < n; i++) t->upool[t->upool_head + i] = (u8)ins[i];
                t->upool_head += n;
                last->len += n;
                coalesced = 1;
            }
        }
        if (!coalesced) {
            if (oplog_push(t->uops, &t->uhead, &t->ucount, t->upool, &t->upool_head,
                           1, t->cur, ins, n) != 0) {
                oplog_clear(t->uops, &t->uhead, &t->ucount, &t->upool_head);
                t->undo_broken = 1;
            }
        }
        oplog_clear(t->rops, &t->rhead, &t->rcount, &t->rpool_head);
    }
    mem_move(t->buf + t->cur + n, t->buf + t->cur, (u32)(t->tlen - t->cur));
    mem_cpy(t->buf + t->cur, ins, (u32)n);
    t->tlen += n; t->cur += n; t->buf[t->tlen] = 0;
    t->modified = 1; t->hl_pos = -1; t->hl_len = 0;
    return 0;
}
static int tab_delete_span(tab_t *t, int pos, int n, int record) {
    if (pos < 0 || n <= 0 || pos + n > t->tlen) return -1;
    if (record) {
        if (oplog_push(t->uops, &t->uhead, &t->ucount, t->upool, &t->upool_head,
                       2, pos, t->buf + pos, n) != 0) {
            oplog_clear(t->uops, &t->uhead, &t->ucount, &t->upool_head);
            t->undo_broken = 1;
        }
        oplog_clear(t->rops, &t->rhead, &t->rcount, &t->rpool_head);
    }
    mem_move(t->buf + pos, t->buf + pos + n, (u32)(t->tlen - (pos + n)));
    t->tlen -= n; t->buf[t->tlen] = 0;
    if (t->cur > t->tlen) t->cur = t->tlen;
    t->modified = 1; t->hl_pos = -1; t->hl_len = 0;
    return 0;
}
/* undo: pop an op, apply its inverse WITHOUT recording, and push the
   inverse op onto the redo ring (bytes always carried in the pool). */
static int tab_undo(tab_t *t) {
    uop_t op;
    if (oplog_pop(t->uops, &t->uhead, &t->ucount, &op) != 0) return -1;
    if (op.type == 1) {
        /* undo an insert: delete the span */
        mem_move(t->buf + op.pos, t->buf + op.pos + op.len, (u32)(t->tlen - (op.pos + op.len)));
        t->tlen -= op.len; t->buf[t->tlen] = 0;
        t->cur = op.pos;
        oplog_push(t->rops, &t->rhead, &t->rcount, t->rpool, &t->rpool_head,
                   1, op.pos, (const char *)t->upool + op.pool_off, op.len);
    } else {
        /* undo a delete: re-insert the pool bytes */
        mem_move(t->buf + op.pos + op.len, t->buf + op.pos, (u32)(t->tlen - op.pos));
        mem_cpy(t->buf + op.pos, t->upool + op.pool_off, (u32)op.len);
        t->tlen += op.len; t->buf[t->tlen] = 0;
        t->cur = op.pos + op.len;
        oplog_push(t->rops, &t->rhead, &t->rcount, t->rpool, &t->rpool_head,
                   2, op.pos, (const char *)t->upool + op.pool_off, op.len);
    }
    t->modified = 1; t->hl_pos = -1; t->hl_len = 0;
    return 0;
}
static int tab_redo(tab_t *t) {
    uop_t op;
    if (oplog_pop(t->rops, &t->rhead, &t->rcount, &op) != 0) return -1;
    if (op.type == 1) {
        mem_move(t->buf + op.pos + op.len, t->buf + op.pos, (u32)(t->tlen - op.pos));
        mem_cpy(t->buf + op.pos, t->rpool + op.pool_off, (u32)op.len);
        t->tlen += op.len; t->buf[t->tlen] = 0;
        t->cur = op.pos + op.len;
        oplog_push(t->uops, &t->uhead, &t->ucount, t->upool, &t->upool_head,
                   1, op.pos, (const char *)t->rpool + op.pool_off, op.len);
    } else {
        mem_move(t->buf + op.pos, t->buf + op.pos + op.len, (u32)(t->tlen - (op.pos + op.len)));
        t->tlen -= op.len; t->buf[t->tlen] = 0;
        t->cur = op.pos;
        oplog_push(t->uops, &t->uhead, &t->ucount, t->upool, &t->upool_head,
                   2, op.pos, (const char *)t->rpool + op.pool_off, op.len);
    }
    t->modified = 1; t->hl_pos = -1; t->hl_len = 0;
    return 0;
}
static int tab_find_next(tab_t *t, const char *q) {
    int qn = slen(q);
    if (!qn) return -1;
    for (int pass = 0; pass < 2; pass++) {
        int from = pass == 0 ? t->cur + 1 : 0;
        int to = pass == 0 ? t->tlen - qn : t->cur;
        for (int i = from; i <= to; i++) {
            int k = 0; while (k < qn && t->buf[i + k] == q[k]) k++;
            if (k == qn) {
                t->cur = i; t->hl_pos = i; t->hl_len = qn;
                return i;
            }
        }
    }
    t->hl_pos = -1; t->hl_len = 0;
    return -1;
}
static int line_start(const char *buf, int tlen, int row) {
    int r = 0, i = 0;
    while (r < row && i < tlen) { if (buf[i] == '\n') r++; i++; }
    return i;
}
static int line_count(const char *buf, int tlen) {
    int n = 1;
    for (int i = 0; i < tlen; i++) if (buf[i] == '\n') n++;
    return n;
}
static void cur_row_col(const char *buf, int tlen, int cur, int *row, int *col) {
    int r = 0, c = 0;
    for (int i = 0; i < cur && i < tlen; i++) { if (buf[i] == '\n') { r++; c = 0; } else c++; }
    *row = r; *col = c;
}
static int utf8_len_at(const char *buf, int pos) {
    u8 b = (u8)buf[pos];
    if (b < 0x80) return 1;
    if ((b & 0xE0) == 0xC0) return 2;
    if ((b & 0xF0) == 0xE0) return 3;
    if ((b & 0xF8) == 0xF0) return 4;
    return 1;
}
static int utf8_prev_len(const char *buf, int pos) {
    int n = 0;
    while (pos - n > 0 && n < 3 && ((u8)buf[pos - n - 1] & 0xC0) == 0x80) n++;
    return n + 1;
}
static void tab_move_line(tab_t *t, int delta) {
    int row, col; cur_row_col(t->buf, t->tlen, t->cur, &row, &col);
    int target = row + delta;
    if (target < 0 || target >= line_count(t->buf, t->tlen)) return;
    int ls = line_start(t->buf, t->tlen, target);
    int le = ls; while (le < t->tlen && t->buf[le] != '\n') le++;
    int want = ls + col;
    t->cur = want < le ? want : le;
}
/* copy at most maxb bytes of src without splitting a UTF-8 sequence */
static int clip_copy(char *dst, const char *src, int maxb) {
    int n = 0;
    while (src[n] && n < maxb) {
        int l = utf8_len_at(src, n);
        if (n + l > maxb) break;
        for (int i = 0; i < l; i++) dst[n + i] = src[n + i];
        n += l;
    }
    dst[n] = 0;
    return n;
}
static void basename_of(const char *path, char *out, int cap) {
    int last = -1;
    for (int i = 0; path[i]; i++) if (path[i] == '/') last = i;
    scopy(out, path + last + 1, cap);
}

/* ---- file I/O (native syscalls; paths in rdx) ---- */
static int file_open_ro(const char *path) { return (int)sc3(4, 0, (u64)path, 0); }
static int file_open_w(const char *path) { return (int)sc3(4, 0, (u64)path, 0x241); } /* O_WRONLY|O_CREAT|O_TRUNC */
static int file_read(int fd, u8 *buf, int len) { return (int)sc3(5, (u64)fd, (u64)buf, (u64)len); }
static int file_write(int fd, const u8 *buf, int len) { return (int)sc3(1, (u64)fd, (u64)buf, (u64)len); }
static int file_close(int fd) { return (int)sc1(6, (u64)fd); }
static int file_stat(const char *path, u64 *out) { return (int)sc3(12, 0, (u64)path, (u64)out); } /* out{size,is_dir,mode} */

/* load path into tab (replacing its buffer). Returns bytes or negative. */
static int tab_load(tab_t *t, const char *path) {
    u64 st[3];
    if (file_stat(path, st) != 0) return -1;          /* does not exist */
    if (st[1]) return -2;                             /* is a directory */
    if (st[0] >= (u64)t->cap) return -3;              /* over cap: refuse loudly */
    int fd = file_open_ro(path);
    if (fd < 0) return -4;
    int got = 0;
    for (;;) {
        int want = t->cap - 1 - got;
        if (want <= 0) break;
        if (want > 8192) want = 8192;
        int n = file_read(fd, (u8 *)t->buf + got, want);
        if (n <= 0) break;
        got += n;
    }
    file_close(fd);
    t->tlen = got; t->buf[got] = 0;
    t->cur = 0; t->top_row = 0; t->hoff = 0; t->modified = 0;
    t->hl_pos = -1; t->hl_len = 0;
    scopy(t->path, path, 128);
    oplog_clear(t->uops, &t->uhead, &t->ucount, &t->upool_head);
    oplog_clear(t->rops, &t->rhead, &t->rcount, &t->rpool_head);
    t->undo_broken = 0;
    return got;
}
/* save tab buffer to its path. Returns bytes or negative. */
static int tab_save(tab_t *t) {
    int fd = file_open_w(t->path);
    if (fd < 0) return -1;
    int off = 0;
    while (off < t->tlen) {
        int want = t->tlen - off;
        if (want > 8192) want = 8192;
        int n = file_write(fd, (const u8 *)t->buf + off, want);
        if (n <= 0) { file_close(fd); return -2; }
        off += n;
    }
    file_close(fd);
    t->modified = 0;
    return t->tlen;
}
static u32 tab_checksum(tab_t *t) {
    u32 h = 2166136261u;
    for (int i = 0; i < t->tlen; i++) { h ^= (u8)t->buf[i]; h *= 16777619u; }
    return h;
}

/* ---- GUI (paint pattern) ---- */
static int gui_open(const char *title, int x, int y, int w, int h) {
    struct { char t[28]; int x, y, w, h; } rq;
    int i = 0; while (title[i] && i < 27) { rq.t[i] = title[i]; i++; } rq.t[i] = 0;
    rq.x = x; rq.y = y; rq.w = w; rq.h = h;
    return (int)sc3(40, 0, (u64)&rq, 0);
}
static int canvas_set(int win, int w, int h) { return (int)sc3(80, (u64)win, (u64)w, (u64)h); }
static int canvas_write(int win, int x, int y, int w, int h, const u32 *px) {
    int rq[4]; rq[0] = x; rq[1] = y; rq[2] = w; rq[3] = h;
    return (int)sc3(81, (u64)win, (u64)rq, (u64)px);
}
static int canvas_show(int win) { return (int)sc1(82, (u64)win); }
static int text2(int win, int x, int y, int size, u32 color, const char *s) {
    struct { int x, y, size; u32 color; char s[120]; } rq;
    rq.x = x; rq.y = y; rq.size = size; rq.color = color;
    int i = 0; while (s[i] && i < 119) { rq.s[i] = s[i]; i++; } rq.s[i] = 0;
    return (int)sc2(83, (u64)win, (u64)&rq);
}
static int evwait(int win, u32 *out, u64 timeout) { return (int)sc3(84, (u64)win, (u64)out, timeout); }
static int gui_close(int win) { return (int)sc1(44, (u64)win); }

static int gwin;
static int path_editing;
static char path_edit[128];
static int find_editing;
static char status[160] = "";
static int g_ime_on;   /* D2: system IME toggle state (syscall 89) */
static u32 band[WW * 16];

static void set_status(const char *s) { scopy(status, s, 160); }

static void fill_rect(int x, int y, int w, int h, u32 color) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > WW) w = WW - x;
    if (y + h > WH) h = WH - y;
    if (w <= 0 || h <= 0) return;
    for (int yy = 0; yy < h; yy += 16) {
        int bh = h - yy > 16 ? 16 : h - yy;
        for (int i = 0; i < w * bh; i++) band[i] = color;
        canvas_write(gwin, x, y + yy, w, bh, band);
    }
}

static int text_rows(void) { int r = (STATUS_Y - 4 - TEXT_Y) / 16; return r < 1 ? 1 : r; }
static int text_cols(void) { int c = (WW - 28) / 8; return c > 110 ? 110 : c; }

/* visible cursor row/col for the current tab (after scroll follow) */
static void cur_vis(tab_t *t, int *crow, int *ccol) {
    int rows = text_rows(), cols = text_cols();
    cur_row_col(t->buf, t->tlen, t->cur, crow, ccol);
    if (*crow < t->top_row) t->top_row = *crow;
    if (*crow >= t->top_row + rows) t->top_row = *crow - rows + 1;
    if (*ccol < t->hoff) t->hoff = *ccol;
    if (*ccol >= t->hoff + cols) t->hoff = *ccol - cols + 1;
}

static void draw_rects(void) {
    tab_t *t = &tabs[cur_tab];
    fill_rect(0, 0, WW, 24, TABBG);
    for (int i = 0; i < ntabs; i++) {
        int tx = 8 + i * TAB_W;
        fill_rect(tx, TAB_Y, TAB_W - 2, TAB_H, i == cur_tab ? 0x003d6b8eu : PANEL);
    }
    fill_rect(8 + ntabs * TAB_W, TAB_Y, 24, TAB_H, PANEL);   /* "+" button */
    fill_rect(8, PATH_Y, WW - 104, PATH_H, (path_editing || find_editing) ? 0x002a3c4cu : PANEL);
    fill_rect(WW - 88, PATH_Y, 80, PATH_H, t->modified ? ACCENT : PANEL);
    fill_rect(0, TEXT_Y, WW, STATUS_Y - 4 - TEXT_Y, 0x000d141bu);   /* text area bg */
    /* find highlight rect (canvas layer; text segments drawn after show) */
    int crow, ccol; cur_vis(t, &crow, &ccol);
    if (t->hl_pos >= 0) {
        int rr = 0, cc = 0;
        for (int i = 0; i < t->hl_pos && i < t->tlen; i++) { if (t->buf[i] == '\n') { rr++; cc = 0; } else cc++; }
        if (rr >= t->top_row && rr < t->top_row + text_rows()) {
            int c0 = cc < t->hoff ? t->hoff : cc;
            int c1 = cc + t->hl_len > t->hoff + text_cols() ? t->hoff + text_cols() : cc + t->hl_len;
            if (c1 > c0)
                fill_rect(14 + (c0 - t->hoff) * 8, TEXT_Y + (rr - t->top_row) * 16,
                          (c1 - c0) * 8, 16, HLBG);
        }
    }
    /* cursor block */
    if (!path_editing && crow >= t->top_row && crow < t->top_row + text_rows() &&
        ccol >= t->hoff && ccol < t->hoff + text_cols())
        fill_rect(14 + (ccol - t->hoff) * 8, TEXT_Y + (crow - t->top_row) * 16, 8, 16, CURBG);
    fill_rect(0, STATUS_Y - 2, WW, 18, PANEL);
}

static void draw_text(void) {
    tab_t *t = &tabs[cur_tab];
    char b[160];
    for (int i = 0; i < ntabs; i++) {
        char nm[16]; basename_of(tabs[i].path, nm, 16);
        int n = 0; b[n] = 0;
        for (int j = 0; nm[j] && n < 9; j++) b[n++] = nm[j];
        if (tabs[i].modified) { b[n++] = '*'; }
        b[n] = 0;
        text2(gwin, 8 + i * TAB_W + 6, TAB_Y + 3, 16, FG, b);
        text2(gwin, 8 + i * TAB_W + TAB_W - 14, TAB_Y + 3, 16, DIMC, "x");
    }
    text2(gwin, 8 + ntabs * TAB_W + 7, TAB_Y + 3, 16, FG, "+");
    /* path bar (doubles as the find-query line while finding) */
    int n = 0; b[n] = 0;
    const char *pre = find_editing ? "Find: " : "File: ";
    cat_s(b, &n, pre);
    const char *pp = find_editing ? t->find_buf : (path_editing ? path_edit : t->path);
    for (int i = 0; pp[i] && n < 100; i++) b[n++] = pp[i];
    if (path_editing || find_editing) b[n++] = '_';
    b[n] = 0;
    text2(gwin, 14, PATH_Y + 3, 16, FG, b);
    text2(gwin, WW - 62, PATH_Y + 3, 16, FG, "Save");
    /* text lines */
    int rows = text_rows(), cols = text_cols();
    int crow, ccol; cur_vis(t, &crow, &ccol);
    int hl_row = -1, hl_col = 0;
    if (t->hl_pos >= 0) {
        int rr = 0, cc = 0;
        for (int i = 0; i < t->hl_pos && i < t->tlen; i++) { if (t->buf[i] == '\n') { rr++; cc = 0; } else cc++; }
        hl_row = rr; hl_col = cc;
    }
    for (int r = 0; r < rows; r++) {
        int row = t->top_row + r;
        if (row >= line_count(t->buf, t->tlen)) break;
        int ls = line_start(t->buf, t->tlen, row);
        int le = ls; while (le < t->tlen && t->buf[le] != '\n') le++;
        char line[112];
        int bn = 0;
        /* clip to visible columns without splitting UTF-8 */
        int q = ls + t->hoff, end = le;
        while (q < end && bn < cols) {
            int l = utf8_len_at(t->buf, q);
            if (bn + l > cols) break;
            for (int i = 0; i < l; i++) line[bn + i] = t->buf[q + i];
            bn += l; q += l;
        }
        line[bn] = 0;
        int yy = TEXT_Y + r * 16;
        if (row == hl_row) {
            int c0 = hl_col < t->hoff ? t->hoff : hl_col;
            int c1 = hl_col + t->hl_len > t->hoff + cols ? t->hoff + cols : hl_col + t->hl_len;
            int s0 = c0 - t->hoff, s1 = c1 - t->hoff;
            if (s1 > s0 && s0 < bn) {
                char seg[112]; int sn;
                sn = 0; for (int j = 0; j < s0 && j < bn; j++) seg[sn++] = line[j]; seg[sn] = 0;
                if (sn) text2(gwin, 14, yy, 16, TXTC, seg);
                sn = 0; for (int j = s0; j < s1 && j < bn; j++) seg[sn++] = line[j]; seg[sn] = 0;
                if (sn) text2(gwin, 14 + s0 * 8, yy, 16, 0x00101820u, seg);
                sn = 0; for (int j = s1; j < bn; j++) seg[sn++] = line[j]; seg[sn] = 0;
                if (sn) text2(gwin, 14 + s1 * 8, yy, 16, TXTC, seg);
            } else {
                text2(gwin, 14, yy, 16, TXTC, line);
            }
        } else {
            text2(gwin, 14, yy, 16, TXTC, line);
        }
    }
    /* cursor char (drawn over the cursor block) */
    if (!path_editing && crow >= t->top_row && crow < t->top_row + rows &&
        ccol >= t->hoff && ccol < t->hoff + cols) {
        int ls = line_start(t->buf, t->tlen, crow);
        if (ls + ccol < t->tlen && t->buf[ls + ccol] != '\n') {
            char c2[8]; int l = utf8_len_at(t->buf, ls + ccol);
            for (int i = 0; i < l; i++) c2[i] = t->buf[ls + ccol + i];
            c2[l] = 0;
            text2(gwin, 14 + (ccol - t->hoff) * 8, TEXT_Y + (crow - t->top_row) * 16, 16, FG, c2);
        }
    }
    /* status */
    n = 0; b[n] = 0;
    cat_s(b, &n, "Ln "); cat_i(b, &n, crow + 1);
    cat_s(b, &n, " Col "); cat_i(b, &n, ccol + 1);
    cat_s(b, &n, "  "); cat_i(b, &n, t->tlen); cat_s(b, &n, "B");
    if (t->modified) cat_s(b, &n, " *");
    if (t->undo_broken) cat_s(b, &n, " undo-cleared");
    if (status[0]) { cat_s(b, &n, "  "); int sn = 0; while (status[sn] && sn < 40) b[n++] = status[sn++]; b[n] = 0; }
    cat_s(b, &n, g_ime_on ? "  F2 Save ^Z Undo ^F Find ^N Tab ^W Close IME\xe6\x8b\xbc\xe9\x9f\xb3" : "  F2 Save ^Z Undo ^F Find ^N Tab ^W Close ^Space IME");
    if (n > 118) b[118] = 0;   /* text2 takes 120 bytes max */
    text2(gwin, 8, STATUS_Y, 16, DIMC, b);
}
static void draw_all(void) {
    draw_rects();
    canvas_show(gwin);
    draw_text();
}

/* ---- tab management ---- */
static void tabs_init(void) {
    ntabs = 0; cur_tab = 0; path_editing = 0; find_editing = 0;
    status[0] = 0;
    char *buf = tab_alloc();
    if (!buf) { puts1("TEXTEDIT-NOMEM\n"); sc1(0, 1); for (;;) { } }
    tab_init(&tabs[0], buf, "/UNTITLED.TXT");
    ntabs = 1; cur_tab = 0;
    tab_magic = 1;
}
static int tab_new(void) {
    if (ntabs >= MAX_TABS) { set_status("max 8 tabs"); puts1("TEXTEDIT-TAB max\n"); return -1; }
    char *buf = tab_alloc();
    if (!buf) { set_status("out of memory"); puts1("TEXTEDIT-TAB nomem\n"); return -1; }
    tab_init(&tabs[ntabs], buf, "/UNTITLED.TXT");
    cur_tab = ntabs; ntabs++;
    char b[48]; int n = 0;
    cat_s(b, &n, "TEXTEDIT-TAB new "); cat_i(b, &n, cur_tab); cat_s(b, &n, "\n");
    puts1(b);
    return cur_tab;
}
static void tab_first_line(tab_t *t, char *out, int cap) {
    int n = 0;
    while (n < t->tlen && t->buf[n] != '\n' && n < cap - 1) { out[n] = t->buf[n]; n++; }
    out[n] = 0;
}
static int tab_switch(int idx) {
    if (idx < 0 || idx >= ntabs || idx == cur_tab) return -1;
    cur_tab = idx;
    tab_t *t = &tabs[cur_tab];
    char fl[32]; tab_first_line(t, fl, 32);
    char b[96]; int n = 0;
    cat_s(b, &n, "TEXTEDIT-TAB "); cat_i(b, &n, cur_tab);
    cat_s(b, &n, " first="); cat_s(b, &n, fl); cat_s(b, &n, "\n");
    puts1(b);
    return 0;
}
static int tab_close(int idx) {
    if (ntabs <= 1) { set_status("cannot close last tab"); puts1("TEXTEDIT-TAB-CLOSE last\n"); return -1; }
    if (tabs[idx].modified) { set_status("modified - save first (F2)"); puts1("TEXTEDIT-TAB-CLOSE refused modified\n"); return -1; }
    tab_free(tabs[idx].buf);
    for (int i = idx + 1; i < ntabs; i++) mem_move((char *)&tabs[i - 1], (const char *)&tabs[i], sizeof(tab_t));
    ntabs--;
    if (cur_tab >= ntabs) cur_tab = ntabs - 1;
    if (cur_tab > idx) cur_tab--;
    char b[48]; int n = 0;
    cat_s(b, &n, "TEXTEDIT-TAB-CLOSE ok "); cat_i(b, &n, idx); cat_s(b, &n, "\n");
    puts1(b);
    return 0;
}
static void do_save(void) {
    tab_t *t = &tabs[cur_tab];
    int r = tab_save(t);
    char b[80]; int n = 0;
    if (r >= 0) {
        cat_s(b, &n, "TEXTEDIT-SAVE ok "); cat_i(b, &n, r); cat_s(b, &n, " bytes\n");
        puts1(b); set_status("Saved");
    } else {
        cat_s(b, &n, "TEXTEDIT-SAVE err "); cat_i(b, &n, r); cat_s(b, &n, "\n");
        puts1(b); set_status("Error: save failed");
    }
}
static void do_open_path(const char *path) {
    /* Open in a fresh tab: never discard the current tab's unsaved work.
       Only when the tab bar is full (8) do we fall back to the current
       tab, and then only when it is unmodified (refusal is loud). */
    int idx = tab_new();
    tab_t *t;
    if (idx >= 0) {
        t = &tabs[idx];
    } else {
        t = &tabs[cur_tab];
        if (t->modified) { puts1("TEXTEDIT-OPEN refused modified\n"); set_status("modified - save first (F2)"); return; }
    }
    int r = tab_load(t, path);
    char b[96]; int n = 0;
    if (r >= 0) {
        cat_s(b, &n, "TEXTEDIT-OPEN ok "); cat_i(b, &n, r); cat_s(b, &n, " bytes\n");
        puts1(b); set_status("Opened");
    } else if (r == -3) {
        cat_s(b, &n, "TEXTEDIT-OPEN err too-large max=512KB\n");
        puts1(b); set_status("Too large (max 512KB)");
    } else {
        cat_s(b, &n, "TEXTEDIT-OPEN err "); cat_i(b, &n, r); cat_s(b, &n, "\n");
        puts1(b); set_status("Error: open failed");
    }
}
static void do_find_next(void) {
    tab_t *t = &tabs[cur_tab];
    if (!t->last_find[0]) { set_status("No previous search (Ctrl+F)"); return; }
    int p = tab_find_next(t, t->last_find);
    char b[80]; int n = 0;
    if (p >= 0) {
        cat_s(b, &n, "TEXTEDIT-FIND pos="); cat_i(b, &n, p); cat_s(b, &n, "\n");
        puts1(b);
        char sb[96]; n = 0; cat_s(sb, &n, "Found at "); cat_i(sb, &n, p);
        set_status(sb);
    } else {
        puts1("TEXTEDIT-FIND miss\n");
        set_status("Not found");
    }
}

/* keycode.h enum values (user code carries no kernel headers) */
#define KC_A 1
#define KC_C 3
#define KC_F 6
#define KC_N 14
#define KC_S 19
#define KC_W 23
#define KC_Y 25
#define KC_Z 26
#define KC_1 27
#define KC_0 36
#define KC_ENTER 37
#define KC_ESC 38
#define KC_BACKSPACE 39
#define KC_TAB 40
#define KC_SPACE 41
#define KC_MINUS 42
#define KC_EQUAL 43
#define KC_LBRACKET 44
#define KC_RBRACKET 45
#define KC_BACKSLASH 46
#define KC_SEMICOLON 47
#define KC_APOSTROPHE 48
#define KC_GRAVE 49
#define KC_COMMA 50
#define KC_DOT 51
#define KC_SLASH 52
#define KC_F2 55
#define KC_F3 56
#define KC_RIGHT 66
#define KC_LEFT 67
#define KC_DOWN 68
#define KC_UP 69
#define KC_DELETE 70
#define KC_HOME 71
#define KC_END 72
#define KC_PAGEUP 73
#define KC_PAGEDOWN 74

static char easc(u8 code, u8 mods) {
    int sh = (mods & 0x22) != 0;
    if (code >= KC_A && code <= KC_Z) { char c = (char)('a' + (code - KC_A)); return sh ? (char)(c - 32) : c; }
    if (code >= KC_1 && code <= KC_1 + 8) return sh ? "!@#$%^&*("[code - KC_1] : (char)('1' + (code - KC_1));
    if (code == KC_0) return sh ? ')' : '0';
    if (code == KC_SPACE) return ' ';
    if (code == KC_MINUS) return sh ? '_' : '-';
    if (code == KC_EQUAL) return sh ? '+' : '=';
    if (code == KC_LBRACKET) return sh ? '{' : '[';
    if (code == KC_RBRACKET) return sh ? '}' : ']';
    if (code == KC_BACKSLASH) return sh ? '|' : '\\';
    if (code == KC_SEMICOLON) return sh ? ':' : ';';
    if (code == KC_APOSTROPHE) return sh ? '"' : '\'';
    if (code == KC_GRAVE) return sh ? '~' : '`';
    if (code == KC_COMMA) return sh ? '<' : ',';
    if (code == KC_DOT) return sh ? '>' : '.';
    if (code == KC_SLASH) return sh ? '?' : '/';
    return 0;
}


/* D2: system IME via syscall 88. Returns 1 when the IME consumed the
   key; commit bytes (if any) are handed back in out[]. */
static int ime_feed(u32 code, u32 mods, char *out) {
#ifdef HOST_TEST
    (void)code; (void)mods; out[0] = 0; return 0;
#else
    i64 r = sc3(88, (u64)code, (u64)mods, (u64)out);
    if (r < 0) { out[0] = 0; return 0; }
    if (code == KC_SPACE && (mods & 0x11)) {
        char st[64];
        g_ime_on = (int)sc2(89, (u64)st, 0);
        set_status(g_ime_on ? "IME on - pinyin, digits pick" : "IME off");
    }
    return r > 0;
#endif
}
static void buf_append(char *buf, int cap, const char *ins) {
    int n = slen(buf);
    for (int i = 0; ins[i] && n < cap - 1; i++) buf[n++] = ins[i];
    buf[n] = 0;
}

static void on_key(u32 code, u32 mods) {
    tab_t *t = &tabs[cur_tab];
    int ctrl = (mods & 0x11) != 0;
    int sh = (mods & 0x22) != 0;
    if (find_editing) {
        { char io[64]; if (ime_feed(code, mods, io)) { buf_append(t->find_buf, 64, io); return; } }
        if (code == KC_ENTER) {
            find_editing = 0;
            scopy(t->last_find, t->find_buf, 64);
            do_find_next();
            return;
        }
        if (code == KC_ESC) { find_editing = 0; return; }
        if (code == KC_BACKSPACE) { int n = slen(t->find_buf); if (n) t->find_buf[n - 1] = 0; return; }
        if (!ctrl) {
            char c = easc((u8)code, (u8)mods);
            if (c) { int n = slen(t->find_buf); if (n < 62) { t->find_buf[n] = c; t->find_buf[n + 1] = 0; } }
        }
        return;
    }
    if (path_editing) {
        { char io[64]; if (ime_feed(code, mods, io)) { buf_append(path_edit, 128, io); return; } }
        if (code == KC_ENTER) {
            path_editing = 0;
            do_open_path(path_edit);
            return;
        }
        if (code == KC_ESC) { path_editing = 0; return; }
        if (code == KC_BACKSPACE) { int n = slen(path_edit); if (n) path_edit[n - 1] = 0; return; }
        if (!ctrl) {
            char c = easc((u8)code, (u8)mods);
            if (c) { int n = slen(path_edit); if (n < 126) { path_edit[n] = c; path_edit[n + 1] = 0; } }
        }
        return;
    }
    {   /* D2: system IME first; Ctrl combos pass through unconsumed */
        char io[64];
        if (ime_feed(code, mods, io)) {
            if (io[0]) tab_insert(t, io, slen(io), 1);
            return;
        }
    }
    if (ctrl && code == KC_N) { tab_new(); return; }
    if (ctrl && code == KC_W) { tab_close(cur_tab); return; }
    if (ctrl && code == KC_TAB) { tab_switch((cur_tab + 1) % ntabs); return; }
    if (ctrl && code == KC_PAGEDOWN) { tab_switch((cur_tab + 1) % ntabs); return; }
    if (ctrl && code == KC_PAGEUP) { tab_switch((cur_tab + ntabs - 1) % ntabs); return; }
    if (ctrl && code == KC_Z && sh) { if (tab_redo(t) == 0) set_status("Redone"); else set_status("Nothing to redo"); return; }
    if (ctrl && code == KC_Z) { if (tab_undo(t) == 0) set_status("Undone"); else set_status("Nothing to undo"); return; }
    if (ctrl && code == KC_Y) { if (tab_redo(t) == 0) set_status("Redone"); else set_status("Nothing to redo"); return; }
    if (ctrl && code == KC_F) { find_editing = 1; scopy(t->find_buf, t->last_find, 64); return; }
    if (ctrl && code == KC_S) { do_save(); return; }
    if (code == KC_F3) { do_find_next(); return; }
    if (code == KC_F2) { do_save(); return; }
    if (code == KC_ENTER) { tab_insert(t, "\n", 1, 1); return; }
    if (code == KC_BACKSPACE) { if (t->cur > 0) { int n = utf8_prev_len(t->buf, t->cur); t->cur -= n; tab_delete_span(t, t->cur, n, 1); } return; }
    if (code == KC_DELETE) { if (t->cur < t->tlen) tab_delete_span(t, t->cur, utf8_len_at(t->buf, t->cur), 1); return; }
    if (code == KC_LEFT) { if (t->cur > 0) t->cur -= utf8_prev_len(t->buf, t->cur); return; }
    if (code == KC_RIGHT) { if (t->cur < t->tlen) { t->cur += utf8_len_at(t->buf, t->cur); if (t->cur > t->tlen) t->cur = t->tlen; } return; }
    if (code == KC_UP) { tab_move_line(t, -1); return; }
    if (code == KC_DOWN) { tab_move_line(t, 1); return; }
    if (code == KC_PAGEUP) { for (int i = 0; i < 10; i++) tab_move_line(t, -1); return; }
    if (code == KC_PAGEDOWN) { for (int i = 0; i < 10; i++) tab_move_line(t, 1); return; }
    if (code == KC_HOME) { if (ctrl) { t->cur = 0; } else { int r, c; cur_row_col(t->buf, t->tlen, t->cur, &r, &c); t->cur = line_start(t->buf, t->tlen, r); } return; }
    if (code == KC_END) { if (ctrl) { t->cur = t->tlen; } else { int r, c; cur_row_col(t->buf, t->tlen, t->cur, &r, &c); int ls = line_start(t->buf, t->tlen, r); int le = ls; while (le < t->tlen && t->buf[le] != '\n') le++; t->cur = le; } return; }
    if (code == KC_TAB) { tab_insert(t, "  ", 2, 1); return; }
    if (ctrl) return;                    /* swallow other Ctrl combos */
    { char c = easc((u8)code, (u8)mods); if (c) tab_insert(t, &c, 1, 1); }
}

static void on_click(int x, int y) {
    tab_t *t = &tabs[cur_tab];
    if (y < 0) return;   /* title-bar click: outside the client area; must not cancel path/find editing */
    if (y >= TAB_Y && y < TAB_Y + TAB_H) {
        for (int i = 0; i < ntabs; i++) {
            int tx = 8 + i * TAB_W;
            if (x >= tx && x < tx + TAB_W - 2) {
                if (x >= tx + TAB_W - 14) tab_close(i);
                else tab_switch(i);
                return;
            }
        }
        if (x >= 8 + ntabs * TAB_W && x < 8 + ntabs * TAB_W + 24) tab_new();
        return;
    }
    if (y >= PATH_Y && y < PATH_Y + PATH_H) {
        if (x >= WW - 88) { do_save(); return; }
        path_editing = 1; find_editing = 0;
        path_edit[0] = 0;   /* start empty: type a fresh path to open */
        return;
    }
    path_editing = 0; find_editing = 0;
    if (y < TEXT_Y) return;
    int rows = text_rows();
    int row = t->top_row + (y - TEXT_Y) / 16;
    if (row < 0) row = 0;
    if (row >= line_count(t->buf, t->tlen)) row = line_count(t->buf, t->tlen) - 1;
    int col = t->hoff + (x - 14) / 8;
    if (col < 0) col = 0;
    int ls = line_start(t->buf, t->tlen, row);
    int le = ls; while (le < t->tlen && t->buf[le] != '\n') le++;
    int want = ls + col;
    t->cur = want < le ? want : le;
    (void)rows;
}

/* ---- self-test (real code paths; runs after tabs_init) ---- */
static int st_pass, st_total;
static void st(const char *name, int cond) {
    st_total++;
    if (cond) st_pass++;
    else { puts1("TEXTEDIT-SELFTEST FAIL "); puts1(name); puts1("\n"); }
}
static u8 st_scratch[64];
static u8 st_chunk[4096];
/* the 300KB fill repeats a 4096-byte chunk: byte at absolute position p
   is a function of p % 4096, NOT of p itself */
static char fill_byte_at(int p) {
    int i = p % 4096;
    return (i % 81 == 80) ? '\n' : (char)('a' + (i % 26));
}
static void selftest(void) {
    st_pass = 0; st_total = 0;
    tab_t s;
    tab_init(&s, (char *)st_scratch, "/S.TXT");
    /* note: tab_init sets cap=TAB_CAP; the scratch buffer is only 64B,
       so override cap for boundary tests (never used by live tabs) */
    s.cap = 64;
    tab_insert(&s, "hello", 5, 1);
    st("insert-ascii", s.tlen == 5 && mem_cmp(s.buf, "hello", 5) == 0);
    tab_insert(&s, "\nworld", 6, 1);
    st("insert-newline", s.tlen == 11 && line_count(s.buf, s.tlen) == 2);
    { char zh[4] = { (char)0xE4, (char)0xB8, (char)0xAD, 0 }; tab_insert(&s, zh, 3, 1); }
    st("insert-utf8", s.tlen == 14 && utf8_len_at(s.buf, 11) == 3);
    { int n = utf8_prev_len(s.buf, s.cur); s.cur -= n; tab_delete_span(&s, s.cur, n, 1); }
    st("backspace-utf8", s.tlen == 11);
    s.cur = 0; tab_delete_span(&s, 0, 1, 1);
    st("delete-fwd", s.tlen == 10 && s.buf[0] == 'e');
    { int before = s.tlen; tab_insert(&s, "XY", 2, 1); tab_undo(&s); st("undo-insert", s.tlen == before); }
    { int before = s.tlen; tab_redo(&s); st("redo-insert", s.tlen == before + 2); tab_undo(&s); }
    { int before = s.tlen; tab_delete_span(&s, 0, 2, 1); tab_undo(&s); st("undo-delete", s.tlen == before && s.buf[0] == 'e'); }
    { int before = s.tlen; tab_redo(&s); st("redo-delete", s.tlen == before - 2); tab_undo(&s); }
    { tab_undo(&s); int before = s.tlen; tab_insert(&s, "Q", 1, 1); st("redo-cleared", tab_redo(&s) == -1 && s.tlen == before + 1); }
    /* find tests on known content */
    tab_init(&s, (char *)st_scratch, "/S.TXT"); s.cap = 64;
    tab_insert(&s, "the quick brown fox jumps over the fox", 40, 0);
    s.cur = 0;
    st("find-first", tab_find_next(&s, "fox") == 16);
    st("find-next", tab_find_next(&s, "fox") == 35);
    st("find-wrap", tab_find_next(&s, "fox") == 16);
    st("find-miss", tab_find_next(&s, "wolf") == -1 && s.hl_pos == -1);
    st("find-empty", tab_find_next(&s, "") == -1);
    st("find-case", tab_find_next(&s, "FOX") == -1);
    /* line math */
    tab_init(&s, (char *)st_scratch, "/S.TXT"); s.cap = 64;
    tab_insert(&s, "a\nbb\nccc", 8, 0);
    st("line-start", line_start(s.buf, s.tlen, 0) == 0 && line_start(s.buf, s.tlen, 1) == 2 && line_start(s.buf, s.tlen, 2) == 5);
    st("line-count", line_count(s.buf, s.tlen) == 3);
    { int r, c; cur_row_col(s.buf, s.tlen, 5, &r, &c); st("cur-row-col", r == 2 && c == 0); }
    s.cur = 1; tab_move_line(&s, 1);
    st("move-line", s.cur == 3);
    tab_move_line(&s, 1);
    st("move-line2", s.cur == 6);
    { int r, c; cur_row_col(s.buf, s.tlen, s.cur, &r, &c); s.cur = line_start(s.buf, s.tlen, r); st("home", s.cur == 5); }
    { int ls = line_start(s.buf, s.tlen, 2); int le = ls; while (le < s.tlen && s.buf[le] != '\n') le++; s.cur = le; st("end", s.cur == 8); }
    s.cur = 0; for (int i = 0; i < 10; i++) tab_move_line(&s, 1);
    st("pgdn-clamp", s.cur == 5);
    /* cap boundary on the 64B scratch tab */
    tab_init(&s, (char *)st_scratch, "/S.TXT"); s.cap = 64;
    for (int i = 0; i < 62; i++) tab_insert(&s, "x", 1, 0);
    st("cap-boundary-ok", tab_insert(&s, "y", 1, 0) == 0 && s.tlen == 63);
    st("cap-refuse", tab_insert(&s, "y", 1, 0) == -1 && s.tlen == 63);
    st("delete-oob", tab_delete_span(&s, s.tlen, 1, 0) == -1 && tab_delete_span(&s, -1, 1, 0) == -1);
    /* undo ring wrap: 40 separate single-char ops (cursor moved between
       inserts so they do not coalesce); ring holds 32 */
    tab_init(&s, (char *)st_scratch, "/S.TXT"); s.cap = 64;
    for (int i = 0; i < 40; i++) { tab_insert(&s, "x", 1, 1); if (s.cur > 0) s.cur--; }
    { int ok = 1; for (int i = 0; i < 32; i++) if (tab_undo(&s) != 0) ok = 0; st("undo-ring-wrap", ok && s.tlen == 8 && tab_undo(&s) == -1); }
    /* basename / utf8 / clip helpers */
    { char nm[16]; basename_of("/A/B/C.TXT", nm, 16); st("basename", slen(nm) == 5 && nm[0] == 'C'); }
    { char nm[16]; basename_of("X", nm, 16); st("basename-plain", slen(nm) == 1 && nm[0] == 'X'); }
    { char u[8] = { 'a', (char)0xE4, (char)0xB8, (char)0xAD, 'b', 0 }; st("utf8-prev-len", utf8_prev_len(u, 4) == 3 && utf8_prev_len(u, 1) == 1); }
    { char dst[16]; int n = clip_copy(dst, "ab\xe4\xb8\xad""c", 4); st("clip-utf8-4", n == 2 && dst[0] == 'a' && dst[1] == 'b'); }
    { char dst[16]; int n = clip_copy(dst, "ab\xe4\xb8\xad""c", 5); st("clip-utf8-5", n == 5 && (u8)dst[2] == 0xE4); }
    /* live-tab tests (tabs[] was initialised by _start before selftest) */
    { tab_t *t0 = &tabs[0]; tab_init(t0, t0->buf, "/T0.TXT"); tab_insert(t0, "AAA", 3, 1); st("tab0-content", t0->tlen == 3); }
    { int made = 0; while (tab_new() >= 0) made++; st("tab-max", made == 7 && ntabs == 8); }
    { tab_t *t1 = &tabs[1]; tab_insert(t1, "BBB", 3, 1); st("tab1-content", t1->tlen == 3); }
    { int c0 = tabs[0].cur; tab_switch(1); tab_switch(0); st("tab-switch-preserve", tabs[0].cur == c0 && tabs[0].tlen == 3 && tabs[1].tlen == 3); }
    { tab_t *t1 = &tabs[1]; tab_insert(t1, "Z", 1, 1); st("tab-dirty-close-refuse", tab_close(1) == -1); t1->modified = 0; st("tab-close-ok", tab_close(1) == 0 && ntabs == 7); }
    { tab_t *t0 = &tabs[0]; scopy(t0->last_find, "AAA", 64); tab_switch(1); st("find-per-tab", tabs[1].last_find[0] == 0); tab_switch(0); st("find-back", tabs[0].last_find[0] == 'A'); }
    { tab_t *t0 = &tabs[0]; tab_insert(t0, "Q", 1, 1); tab_undo(t0); st("undo-per-tab", tab_undo(&tabs[1]) == -1); tab_redo(t0); }
    { tab_t *t0 = &tabs[0]; t0->cur = 0; tab_insert(t0, "  ", 2, 1); st("insert-tab-char", t0->buf[0] == ' ' && t0->buf[1] == ' '); }
    /* scroll follow on a 40-line tab */
    { tab_t *t0 = &tabs[0]; tab_init(t0, t0->buf, "/T0.TXT"); for (int i = 0; i < 40; i++) { char ln[8]; int n = 0; cat_s(ln, &n, "L"); cat_i(ln, &n, i); cat_s(ln, &n, "\n"); tab_insert(t0, ln, n, 0); } t0->cur = t0->tlen; int r, c; cur_vis(t0, &r, &c); st("scroll-follow", r >= t0->top_row && r < t0->top_row + text_rows()); }
    { tab_t *t0 = &tabs[0]; tab_init(t0, t0->buf, "/T0.TXT"); for (int i = 0; i < 100; i++) tab_insert(t0, "x", 1, 0); t0->cur = 90; int r, c; cur_vis(t0, &r, &c); st("hoff-follow", t0->hoff == 90 - text_cols() + 1); }
    /* click-to-place uses the same math as the mouse handler */
    { tab_t *t0 = &tabs[0]; tab_init(t0, t0->buf, "/T0.TXT"); tab_insert(t0, "ab\ncdef", 7, 0); on_click(14 + 2 * 8, TEXT_Y + 1 * 16); st("click-place", t0->cur == 5); }
    { tab_t *t0 = &tabs[0]; on_key(KC_END, 0x11); st("ctrl-end", t0->cur == t0->tlen); on_key(KC_HOME, 0x11); st("ctrl-home", t0->cur == 0); on_key(KC_END, 0); st("end-line", t0->cur == 2); on_key(KC_HOME, 0); st("home-line", t0->cur == 0); }
    /* close the extra tabs the max test left behind */
    while (ntabs > 1) { tabs[ntabs - 1].modified = 0; tab_close(ntabs - 1); }
    st("tab-close-last", tab_close(0) == -1 && ntabs == 1);
#ifndef HOST_TEST
    /* guest only: real mmap alloc + 300KB fill + file round-trip */
    {
        char *b = tab_alloc();
        st("mmap-alloc", b != 0);
        if (b) { b[0] = 'M'; b[TAB_CAP - 1] = 'Z'; st("mmap-rw", b[0] == 'M' && b[TAB_CAP - 1] == 'Z'); tab_free(b); }
    }
    {
        tab_t *t0 = &tabs[0];
        tab_init(t0, t0->buf, "/BIG.TXT");
        for (int i = 0; i < 4096; i++) st_chunk[i] = (i % 81 == 80) ? '\n' : (char)('a' + (i % 26));
        for (int k = 0; k < 75; k++) tab_insert(t0, (const char *)st_chunk, 4096, 0);
        st("large-fill-len", t0->tlen == 307200);
        st("large-fill-spot", t0->buf[0] == fill_byte_at(0) && t0->buf[80] == fill_byte_at(80) && t0->buf[150000] == fill_byte_at(150000) && t0->buf[307199] == fill_byte_at(307199));
        int r = tab_save(t0);
        st("large-save", r == 307200);
        int nt = tab_new();
        st("large-reopen-tab", nt >= 0);
        if (nt >= 0) {
            int lr = tab_load(&tabs[nt], "/BIG.TXT");
            st("large-reopen", lr == 307200 && tab_checksum(&tabs[nt]) == tab_checksum(t0));
            tabs[nt].modified = 0; tab_close(nt);
        }
        tab_init(t0, t0->buf, "/UNTITLED.TXT");
    }
    {
        /* open-in-new-tab: dirty tab 0 must survive the open untouched */
        tab_t *t0 = &tabs[0];
        tab_insert(t0, "OPENME", 6, 0);
        scopy(t0->path, "/TEXTEDIT-OT.TXT", 128);
        int sr = tab_save(t0);
        tab_insert(t0, "X", 1, 0);   /* now dirty: "OPENMEX" */
        do_open_path("/TEXTEDIT-OT.TXT");
        st("open-new-tab", sr == 6 && ntabs == 2 && tabs[1].tlen == 6 && mem_cmp(tabs[1].buf, "OPENME", 6) == 0 && tabs[0].tlen == 7 && tabs[0].modified == 1);
        tabs[1].modified = 0; tab_close(1);
        /* tab bar full + dirty current tab: refuse loudly, lose nothing */
        while (tab_new() >= 0) { }
        do_open_path("/TEXTEDIT-OT.TXT");
        st("open-full-refuse", ntabs == 8 && tabs[0].tlen == 7 && tabs[0].modified == 1);
        while (ntabs > 1) { tabs[ntabs - 1].modified = 0; tab_close(ntabs - 1); }
        tab_init(t0, t0->buf, "/UNTITLED.TXT");
    }
    {
        /* D2 guest only: system IME through the real on_key path */
        tab_t *t0 = &tabs[0];
        tab_init(t0, t0->buf, "/UNTITLED.TXT"); ntabs = 1; cur_tab = 0;
        on_key(KC_SPACE, 0x11);
        st("ime-toggle-on", g_ime_on == 1);
        const char *py = "zhongguo";
        for (int i = 0; py[i]; i++) on_key((u32)(KC_A + (py[i] - 'a')), 0);
        st("ime-compose-no-insert", t0->tlen == 0);
        on_key(KC_SPACE, 0);
        st("ime-commit-zhongguo", t0->tlen == 6 &&
           (u8)t0->buf[0] == 0xE4 && (u8)t0->buf[3] == 0xE5);
        on_key(KC_ESC, 0);   /* drop association */
        on_key(KC_SPACE, 0x11);
        st("ime-toggle-off", g_ime_on == 0);
        tab_init(t0, t0->buf, "/UNTITLED.TXT");
    }
#endif
    /* restore a clean single tab for the interactive session */
    tab_init(&tabs[0], tabs[0].buf, "/UNTITLED.TXT");
    ntabs = 1; cur_tab = 0; path_editing = 0; find_editing = 0; status[0] = 0;
    char b[64]; int n = 0;
    if (st_pass == st_total) {
        cat_s(b, &n, "TEXTEDIT-SELFTEST PASS ");
        cat_i(b, &n, st_pass); cat_s(b, &n, "/");
        cat_i(b, &n, st_total); cat_s(b, &n, "\n");
    } else {
        cat_s(b, &n, "TEXTEDIT-SELFTEST FAIL ");
        cat_i(b, &n, st_pass); cat_s(b, &n, "/");
        cat_i(b, &n, st_total); cat_s(b, &n, "\n");
    }
    puts1(b);
}

#ifndef HOST_TEST
void _start(void) {
    puts1("TEXTEDIT start\n");
    puts1("TEXTEDIT note: pinyin IME via syscall 88 (Ctrl+Space)\n");
    tabs_init();
    selftest();
    /* explicit state init (never trust .bss on this boot chain) */
    path_editing = 0; find_editing = 0; status[0] = 0;
    int win = gui_open("TextEdit", 320, 70, WW, WH + 24);  /* client = h-24; +24 keeps the 480px canvas (and status bar) visible */
    if (win < 0) { puts1("TEXTEDIT nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("TEXTEDIT canvas fail\n");
    draw_all();
    puts1("TEXTEDIT-OK window open\n");
    u32 ev[4];
    int r = 0;
    for (;;) {
        r = evwait(win, ev, 10);   /* 100 ms tick */
        if (r < 0 || r == 5) break;
        {   /* s93: drain mouse-picked IME commit (syscall 90) */
            char io[64];
            i64 pn = sc2(90, (u64)io, 0);
            if (pn > 0) {
                io[pn < 63 ? pn : 63] = 0;
                tab_t *t = &tabs[cur_tab];
                if (find_editing) buf_append(t->find_buf, 64, io);
                else if (path_editing) buf_append(path_edit, 128, io);
                else tab_insert(t, io, slen(io), 1);
                draw_all();
            }
        }
        if (r == 4) {
            int ex = (int)ev[1], ey = (int)ev[2];
            int btns = (int)ev[3] & 1;
            if (btns) { on_click(ex, ey); draw_all(); }
        } else if (r == 3 && ev[1] == 1) {
            on_key(ev[3], ev[2]);
            draw_all();
        } else if (r == 1) {
            draw_text();
        }
    }
    gui_close(win);
    {
        char b[32]; int n = 0;
        const char *p = "TEXTEDIT break r=";
        while (*p) b[n++] = *p++;
        char t[12]; udec(t, r); for (int i = 0; t[i]; i++) b[n++] = t[i];
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
    }
    puts1("TEXTEDIT closed\n");
    sc1(0, 0);
    for (;;) { }
}
#else
int main(void) {
    tabs_init();
    selftest();
    __builtin_printf("%s", host_out);
    return 0;
}
#endif
