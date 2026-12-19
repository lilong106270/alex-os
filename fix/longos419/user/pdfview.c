/* pdfview: Alex OS native PDF 文档查看器（P3：多页导航＋缩放＋查找）。
   Freestanding GUI app on the native int 0x80 syscalls (imgview/network
   pattern). Reuses the P1 parser (user/pdfparse.inc, same TU): simple
   fonts Type1/TrueType (Widths positioning + ToUnicode already applied
   inside the parser: TJ <= -250 -> space, Td/Tm -> space/newline),
   single-page display, page flip (PgUp/PgDn/Left/Right), zoom fit /
   100% / 150% (text2 size clamped 6..64), mouse + keyboard, typed path.
   P3 adds: page jump ('g', typed number + Enter, out-of-range refused
   loudly), full-document search ('/' + query + Enter, 'n'/'N' to walk
   hits, Esc clears), hit highlight (amber rect over the hit word) and
   TRUE per-glyph positioning: the parser (P3) exposes one run per
   emitted string (byte range in the extracted text + text-space pen
   x/y + fontsize at emission); a hit's PDF coordinates come from its
   run, with intra-run glyph offsets by the text2 estimate rule (Latin
   3/5 of fontsize, CJK 1x -- same rule as tools/pdf_ref.py, so golden
   and guest agree by construction; NOT a /Widths metric advance).
   The on-screen highlight rect is computed from the flow-laid-out
   display line (the viewer still draws flow layout, P2 behaviour
   unchanged); the PDF coordinates are reported on serial for golden
   verification (PDF-SEARCH-HIT x/y/size in milli-points).

   ARENA RULE (P2, per-page reset; R5: the parser arena only grows):
   the viewer arena is 24 MiB mmap: [file bytes][parser arena]. The file
   bytes stay resident at the arena base (pdf_open holds the data
   pointer). Right after pdf_open we take watermark = doc.arena_used
   (xref table + pages/page_res live below it and must survive). Before
   every pdf_page_text call we reset doc.arena_used = watermark AND
   invalidate the single-entry ObjStm cache (osc_stm/osc_data/osc_len/
   osc_n/osc_first/osc_pairs) -- the cache is the only cross-call arena
   reference besides xref/pages; font slots are per-call stack locals,
   content decodes / decoded strings / ToUnicode maps are per-page
   transient. Extracted text goes to a static 256 KiB .bss buffer (NOT
   the parser arena); a page longer than that reports honestly instead
   of truncating silently (PDF_ERR_NOMEM -> "本页文本过长").
   Big-page / multi-stream decode peak is capped at 16 MiB inside the
   parser (pdf_inflate_grow), so 24 MiB is enough for the samples
   (largest file 776 KiB).

   HONEST LIMITS (P2): the P1 parser extracts LINEAR text only (with
   embedded \n / spaces); it does not return per-glyph x/y, so P2 draws
   the extracted text line by line with text2 (flow layout) and does
   NOT claim true PDF glyph positioning. Embedded fonts are always
   replaced by the system font; the UI says so. Type3 fonts stay
   excluded; unmapped glyphs are shown as U+FFFD and counted.
   True glyph-position rendering needs the parser to expose glyph
   coordinates -- a P3+ item, not faked here.

   LAYERED DRAWING (logs round iron rule): all fill_rect into the
   canvas -> canvas_show -> all text2 after compositing. Expose (r==1)
   repaints ONLY the text layer, never canvas_show (render_all would
   re-arm expose and loop forever).

   Startup runs a self-test through the real open + extract + arena
   reset + wrap + zoom paths on a synthetic in-memory PDF and prints
   PDF-SELFTEST on serial. */
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned char u8;
typedef unsigned short u16;
typedef long i64;
typedef int i32;
typedef _Bool bool;
#define true 1
#define false 0

#ifdef HOST_TEST
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static char host_out[65536];
static int host_out_n;
static i64 sc1(u64 n, u64 a) { (void)n; (void)a; if (n == 56) return 1000; return 0; }
static i64 sc2(u64 n, u64 a, u64 b) { (void)n; (void)a; (void)b; if (n == 28) return (i64)((1ULL << 32) | 31u); return 0; }
static i64 sc3(u64 n, u64 a, u64 b, u64 c) {
    if (n == 1) { const char *s = (const char *)b; while (*s && host_out_n < 65000) host_out[host_out_n++] = *s++; host_out[host_out_n] = 0; }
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
static void puts1n(const u8 *s, u32 n) {
    u32 off = 0;
    while (off < n) { u32 ch = n - off; if (ch > 4096) ch = 4096; sc3(1, 1, (u64)(s + off), ch); off += ch; }
}
static void mem_set(void *d, int v, u32 n) { u8 *p = (u8 *)d; for (u32 i = 0; i < n; i++) p[i] = (u8)v; }
static void mem_cpy(void *d, const void *s, u32 n) { u8 *a = (u8 *)d; const u8 *b = (const u8 *)s; for (u32 i = 0; i < n; i++) a[i] = b[i]; }
static int mem_eq(const void *a, const void *b, u32 n) { const u8 *x = (const u8 *)a; const u8 *y = (const u8 *)b; for (u32 i = 0; i < n; i++) if (x[i] != y[i]) return 0; return 1; }
static void scat(char *b, u32 cap, const char *s) {
    u32 n = (u32)slen(b);
    u32 i = 0; while (s[i] && n + 1 < cap) { b[n++] = s[i++]; }
    b[n] = 0;
}
static void sdec(char *b, u32 v) {
    char t[12]; int n = 0;
    if (v == 0) t[n++] = '0';
    else while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    int i = 0; while (n > 0) b[i++] = t[--n];
    b[i] = 0;
}
static void sdec_s(char *b, int v) {
    if (v < 0) { b[0] = '-'; b[1] = 0; sdec(b + 1, (u32)(-v)); }
    else sdec(b, (u32)v);
}
static u32 count_fffd(const u8 *p, u32 n) {
    u32 c = 0;
    for (u32 i = 0; i + 2 < n; i++)
        if (p[i] == 0xEF && p[i + 1] == 0xBF && p[i + 2] == 0xBD) { c++; i += 2; }
    return c;
}
/* UTF-8 helpers: codepoint length / width estimate / safe chop. */
static u32 cp_len(const u8 *s) {
    u8 c = s[0];
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}
static u32 cp_width(u8 lead, int size) {
    return (lead < 0x80) ? (u32)(size * 3 / 5 + 1) : (u32)size;
}
static u32 est_width(const u8 *s, u32 n, int size) {
    u32 w = 0, i = 0;
    while (i < n) { u32 cl = cp_len(s + i); w += cp_width(s[i], size); i += cl; }
    return w;
}
static u32 cp_count(const u8 *s, u32 n) {
    u32 c = 0, i = 0;
    while (i < n) { i += cp_len(s + i); c++; }
    return c;
}
/* Largest prefix of s[0..n) no longer than max that ends on a codepoint
   boundary. */
static u32 utf8_chop(const u8 *s, u32 n, u32 max) {
    u32 k = n < max ? n : max;
    while (k > 0 && k < n && (s[k] & 0xC0) == 0x80) k--;
    return k;
}

#define PDF_MEMCPY mem_cpy
#define PDF_MEMSET mem_set
#include "pdfparse.inc"

/* ---- GUI (imgview/clock2 pattern) ---- */
#define WW 640
#define WH 552
#define TOP_H 30
#define TEXT_X 12
#define TEXT_Y 34
#define TEXT_W 616
#define TEXT_H 412
#define STATUS_Y 450
#define BTN_Y 470
#define BTN_H 26
#define PATH_X 8
#define PATH_Y 500
#define PATH_W 624
#define PATH_H 26
#define C_BG 0x1a222c
#define C_TOP 0x232e3a
#define C_TXT 0xE8EEF4
#define C_DIM 0x93A4B5
#define C_BTN 0x2b3644
#define C_ACC 0xF2C14E
#define C_PATH 0x11181f
#define C_ERR 0xE06C5B

static int gwin = -1;
static u32 band[WW * 16];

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

static void fill_rect(int x, int y, int w, int h, u32 color) {
    if (w <= 0 || h <= 0) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > WW) w = WW - x;
    if (y + h > WH) h = WH - y;
    if (w <= 0 || h <= 0) return;
    int yy = y;
    while (yy < y + h) {
        int bh = y + h - yy; if (bh > 16) bh = 16;
        for (int r = 0; r < bh; r++)
            for (int c = 0; c < w; c++) band[r * w + c] = color;
        canvas_write(gwin, x, yy, w, bh, band);
        yy += bh;
    }
}
/* Draw up to n bytes of UTF-8 at (x,y), chunked to the text2 120-byte
   cap on codepoint boundaries. */
static void draw_text_n(int x, int y, int size, u32 color, const u8 *s, u32 n) {
    u32 off = 0;
    while (off < n) {
        u32 rem = n - off;
        u32 ch = rem > 100 ? 100 : rem;
        while (ch > 0 && ch < rem && (s[off + ch] & 0xC0) == 0x80) ch--;
        if (ch == 0) ch = cp_len(s + off);
        char tmp[104];
        u32 i = 0; while (i < ch) { tmp[i] = (char)s[off + i]; i++; } tmp[i] = 0;
        text2(gwin, x, y, size, color, tmp);
        x += (int)est_width(s + off, ch, size);
        off += ch;
    }
}
static void draw_text_s(int x, int y, int size, u32 color, const char *s) {
    draw_text_n(x, y, size, color, (const u8 *)s, (u32)slen(s));
}

/* ---- runtime queries (network.c pattern) ---- */
static char g_uname[160];   /* 5 x 32: sysname, host, release, version, machine */
static u64 g_sysinfo[4];    /* total, free, uptime ticks, procs */
static u64 g_api;           /* (level << 32) | feature bits */
static int sys_uname(void) { return (int)sc2(20, 0, (u64)g_uname); }
static int sys_sysinfo(void) { return (int)sc2(22, (u64)0, (u64)g_sysinfo); }
static int sys_api(void) { g_api = (u64)sc2(28, 0, 0); return 0; }
static u64 sys_clock_ms(void) { return (u64)sc1(56, 0); }
static void print_runtime(void) {
    char b[256]; b[0] = 0; char nb[20];
    scat(b, sizeof(b), "PDF-RUNTIME ");
    scat(b, sizeof(b), g_uname);
    scat(b, sizeof(b), " ");
    scat(b, sizeof(b), g_uname + 64);
    scat(b, sizeof(b), " · API ");
    sdec(nb, (u32)(g_api >> 32)); scat(b, sizeof(b), nb);
    scat(b, sizeof(b), " · 已运行 ");
    sdec(nb, (u32)(g_sysinfo[2] / 100)); scat(b, sizeof(b), nb);
    scat(b, sizeof(b), "s · 内存 ");
    sdec(nb, (u32)(g_sysinfo[1] >> 20)); scat(b, sizeof(b), nb);
    scat(b, sizeof(b), "/");
    sdec(nb, (u32)(g_sysinfo[0] >> 20)); scat(b, sizeof(b), nb);
    scat(b, sizeof(b), " MB · 进程 ");
    sdec(nb, (u32)g_sysinfo[3]); scat(b, sizeof(b), nb);
    scat(b, sizeof(b), " · 特性位 0x");
    { const char *h = "0123456789ABCDEF"; char hx[3]; hx[0] = h[(g_api >> 4) & 15]; hx[1] = h[g_api & 15]; hx[2] = 0; scat(b, sizeof(b), hx); }
    scat(b, sizeof(b), "\n");
    puts1(b);
}

/* ---- file I/O (native syscalls; imgview stat case 12) ---- */
#define ARENA_LEN (24u * 1024u * 1024u)
#define MAX_FILE (4u * 1024u * 1024u)
#define TEXT_CAP (256u * 1024u)
static u8 *arena = 0;

static int file_open_ro(const char *path) { return (int)sc3(4, 0, (u64)path, 0); }
static int file_read(int fd, u8 *buf, int len) { return (int)sc3(5, (u64)fd, (u64)buf, (u64)len); }
static void file_close(int fd) { sc1(6, (u64)fd); }
static int file_stat_size(const char *path) {
    /* case 12 out is 3 x u64 (size, is_dir, mode); 0 on success */
    struct { u64 size; u64 is_dir; u64 mode; } st;
    mem_set(&st, 0, sizeof(st));
    if (sc3(12, 0, (u64)path, (u64)&st) != 0) return -1;
    return (int)st.size;
}
static int arena_init(void) {
#ifdef HOST_TEST
    arena = (u8 *)malloc(ARENA_LEN);
    return arena ? 0 : -1;
#else
    i64 va = sc3(46, 0, (u64)ARENA_LEN, 3);
    if (va < 0) return -1;
    arena = (u8 *)va;
    return 0;
#endif
}
/* Load a whole file into the viewer arena base. Returns 0 ok, -1 not
   found/unreadable, -2 too big (> MAX_FILE). Reads are chunked at
   64 KiB per call: a single huge read is not assumed to complete in
   one kernel call (short reads are retried either way). A failure
   prints its stage (stat/open/short + got/sz/last-r) so a bad open
   is diagnosable from the serial log instead of a bare rc. */
#define LOAD_CHUNK (64u * 1024u)
static int load_file_bytes(const char *path, u32 *len_out) {
    int sz = file_stat_size(path);
    if (sz < 0) {
        puts1("PDF-LOAD stat fail "); puts1(path); puts1("\n");
        return -1;
    }
    if (sz > (int)MAX_FILE) {
        char nb[20];
        puts1("PDF-LOAD too big "); puts1(path);
        puts1(" sz="); sdec(nb, (u32)sz); puts1(nb);
        puts1(" max="); sdec(nb, MAX_FILE); puts1(nb); puts1("\n");
        return -2;
    }
    int fd = file_open_ro(path);
    if (fd < 0) {
        puts1("PDF-LOAD open fail "); puts1(path); puts1("\n");
        return -1;
    }
    int got = 0;
    int last_r = 0;
    while (got < sz) {
        u32 want = (u32)(sz - got);
        if (want > LOAD_CHUNK) want = LOAD_CHUNK;
        int r = file_read(fd, arena + got, (int)want);
        if (r <= 0) { last_r = r; break; }
        got += r;
    }
    file_close(fd);
    if (got != sz) {
        char nb[20];
        puts1("PDF-LOAD short "); puts1(path);
        puts1(" got="); sdec(nb, (u32)got); puts1(nb);
        puts1(" sz="); sdec(nb, (u32)sz); puts1(nb);
        puts1(" r="); sdec_s(nb, last_r); puts1(nb); puts1("\n");
        return -1;
    }
    *len_out = (u32)sz;
    return 0;
}

/* ---- viewer state ---- */
static pdf_doc_t doc;
static int doc_ok = 0;
static u32 page_count = 0;
static u32 cur_page = 0;
static u32 watermark = 0;          /* doc.arena_used right after pdf_open */
static char g_path[128];           /* open path, NUL-terminated */
static int open_err_rc = 0;        /* last open failure rc, 0 = none/success */
static int open_repaired = 0;      /* P4: this doc's xref was rebuilt by scan */
static int open_prev_broken = 0;   /* P4: an older /Prev section failed to parse */

static u8 text_buf[TEXT_CAP];
static u32 text_len = 0;
static u32 text_fffd = 0;
static pdf_page_stats_t cur_stats;
static int page_err = 0;           /* 0 ok, else pdf_page_text rc */
static int page_rc = 0;

#define MAX_DLINE 512
static u32 d_off[MAX_DLINE];
static u16 d_len[MAX_DLINE];
static int d_n = 0;
static int d_trunc = 0;
/* P6: images on the current page (from pdf_page_text_runs). Display-line
   kinds: 0 = plain text, 1 = image row, 2 = image-marker caption line.
   d_imgidx is the image index for kinds 1 and 2. */
static pdf_img_t page_imgs[PDF_IMG_MAX];
static u32 page_nimgs = 0;
static u8 d_img[MAX_DLINE];
static u32 d_imgidx[MAX_DLINE];

static int zoom_mode = 0;          /* 0 fit, 1 100%, 2 150% */
static int text_size = 16;
static int line_h = 22;
static int scroll_top = 0;

static char path_buf[128];
static int path_len = 0;
static int path_focus = 0;

/* P3: page jump + full-document search + hit highlight. */
static int goto_mode = 0;            /* 1 = typing a page number */
static char goto_buf[8];
static int goto_len = 0;
static int search_mode = 0;          /* 0 off, 1 typing query, 2 results shown */
static char query_buf[64];
static int query_len = 0;
#define MAX_HITS 256
static u32 hit_page[MAX_HITS];
static u32 hit_off[MAX_HITS];
static i32 hit_x[MAX_HITS];          /* milli-points (PDF text space) */
static i32 hit_y[MAX_HITS];
static i32 hit_size[MAX_HITS];
static int hit_count = 0;            /* exact total, may exceed MAX_HITS */
static int hit_stored = 0;           /* hits kept for n/p navigation */
static int hit_idx = -1;
static int hit_show = 0;             /* draw the amber rect for the current hit */
static int hit_line = 0, hit_px = 0, hit_pw = 0; /* display rect (canvas coords) */
#define MAX_RUNS 2048
static pdf_run_t search_runs[MAX_RUNS];

/* Per-page arena reset (see header): rewind the parser arena to the
   post-open watermark and drop the ObjStm cache entry. */
static void pdf_page_reset(void) {
    doc.arena_used = watermark;
    doc.osc_stm = 0xFFFFFFFFu; doc.osc_data = 0; doc.osc_len = 0;
    doc.osc_n = 0; doc.osc_first = 0; doc.osc_pairs = 0;
}

static int rows_visible(void) { return TEXT_H / line_h; }
static void clamp_scroll(void) {
    int max_top = d_n > rows_visible() ? d_n - rows_visible() : 0;
    if (scroll_top > max_top) scroll_top = max_top;
    if (scroll_top < 0) scroll_top = 0;
}

/* Longest raw line in codepoints; used by fit sizing. */
static u32 longest_raw_line(void) {
    u32 best = 0, i = 0;
    while (i < text_len) {
        u32 s = i;
        while (i < text_len && text_buf[i] != '\n') i++;
        u32 c = cp_count(text_buf + s, i - s);
        if (c > best) best = c;
        if (i < text_len) i++;
    }
    return best;
}
static int fit_size_from_len(u32 L) {
    if (L == 0) return 16;
    if (L >= (u32)TEXT_W) return 6;
    int s = (int)(((TEXT_W - (int)L) * 5) / (3 * (int)L));
    if (s < 6) s = 6;
    if (s > 16) s = 16;
    return s;
}
static int fit_size(void) { return fit_size_from_len(longest_raw_line()); }
static void apply_zoom(void) {
    if (zoom_mode == 0) text_size = fit_size();
    else if (zoom_mode == 1) text_size = 16;
    else text_size = 24;
    if (text_size < 6) text_size = 6;
    if (text_size > 64) text_size = 64;
    line_h = text_size + 6;
}

static void add_dline(u32 off, u32 len) {
    if (d_n >= MAX_DLINE) { d_trunc = 1; return; }
    d_off[d_n] = off;
    d_len[d_n] = (u16)len;
    d_img[d_n] = 0; d_imgidx[d_n] = 0;
    d_n++;
}
/* P6: an image marker line is "[图片 N: WxH]" (UTF-8, 8-byte prefix). */
static bool is_img_marker(u32 s, u32 len) {
    static const u8 PRE[] = {'[', 0xE5, 0x9B, 0xBE, 0xE7, 0x89, 0x87, ' '};
    if (len < 8) return false;
    for (int k = 0; k < 8; k++)
        if (text_buf[s + (u32)k] != PRE[k]) return false;
    return true;
}
/* P6: display height of image mi (px), capped at 240; 0 when invalid. */
static u32 img_disp_h(u32 mi) {
    if (mi >= page_nimgs) return 0;
    pdf_img_t *im = &page_imgs[mi];
    if (im->wpx == 0 || im->hpx == 0) return 0;
    u32 dh = (u32)((u64)TEXT_W * im->hpx / im->wpx);
    if (dh > 240) dh = 240;
    return dh;
}
/* P6: display rows reserved for image mi (at least 1). */
static int img_rows_for(u32 mi) {
    u32 dh = img_disp_h(mi);
    if (dh == 0) return 0;
    int k = (int)((dh + (u32)line_h - 1u) / (u32)line_h);
    if (k < 1) k = 1;
    return k;
}
static void wrap_one_line(u32 start, u32 len) {
    u32 end = start + len;
    u32 seg_start = start, seg_w = 0;
    u32 last_space = 0xFFFFFFFFu;
    u32 p = start;
    while (p < end) {
        u32 cl = cp_len(text_buf + p);
        u32 cw = cp_width(text_buf[p], text_size);
        if (text_buf[p] == ' ') { last_space = p; }
        if (seg_w + cw > (u32)TEXT_W && p > seg_start) {
            u32 brk;
            if (last_space != 0xFFFFFFFFu && last_space > seg_start) brk = last_space;
            else brk = p;
            add_dline(seg_start, brk - seg_start);
            if (d_trunc) return;
            u32 ns = brk;
            while (ns < end && text_buf[ns] == ' ') ns++;
            seg_start = ns; p = ns; seg_w = 0; last_space = 0xFFFFFFFFu;
            continue;
        }
        seg_w += cw; p += cl;
    }
    add_dline(seg_start, end - seg_start);
}
static void wrap_lines(void) {
    d_n = 0; d_trunc = 0;
    u32 mi = 0;   /* P6: image index of the next marker line */
    u32 i = 0;
    while (i < text_len) {
        u32 s = i;
        while (i < text_len && text_buf[i] != '\n') i++;
        u32 rlen = i - s;
        bool marker = is_img_marker(s, rlen) && mi < page_nimgs;
        wrap_one_line(s, rlen);
        if (d_trunc) return;
        if (marker) {
            /* the caption is the last display line the marker produced */
            d_img[d_n - 1] = 2; d_imgidx[d_n - 1] = mi;
            int k = img_rows_for(mi);
            for (int r = 0; r < k; r++) {
                if (d_n >= MAX_DLINE) { d_trunc = 1; return; }
                d_off[d_n] = s; d_len[d_n] = 0; d_img[d_n] = 1; d_imgidx[d_n] = mi;
                d_n++;
            }
            mi++;
        }
        if (i < text_len) i++; /* skip '\n'; a trailing '\n' adds no line */
    }
}

/* Extract + lay out page p. Prints PDF-PAGE / PDF-PAGE-ERR and the full
   extracted text between PDF-TEXT-BEGIN / PDF-TEXT-END (harness
   compares it byte-for-byte against the golden file). */
static void render_page(u32 p) {
    if (!doc_ok || p >= page_count) return;
    hit_show = 0; /* a fresh page has no highlight until jump_to_hit */
    cur_page = p;
    pdf_page_reset();
    u32 olen = 0;
    pdf_page_stats_t st; st.decoded_len = 0; st.tj_ops = 0; st.skipped_ops = 0;
    int rc = pdf_page_text_runs(&doc, p, text_buf, TEXT_CAP, &olen, &st,
                                0, 0, 0, page_imgs, PDF_IMG_MAX, &page_nimgs);
    if (rc != PDF_OK) {
        page_err = 1; page_rc = rc; text_len = 0; d_n = 0; page_nimgs = 0;
        char nb[20];
        puts1("PDF-PAGE-ERR "); sdec(nb, p); puts1(nb);
        puts1(" rc="); sdec_s(nb, rc); puts1(nb); puts1("\n");
        return;
    }
    page_err = 0; page_rc = 0;
    text_len = olen; cur_stats = st;
    text_fffd = count_fffd(text_buf, olen);
    if (olen < TEXT_CAP) text_buf[olen] = 0;
    apply_zoom();
    wrap_lines();
    scroll_top = 0; clamp_scroll();
    {
        char nb[20];
        puts1("PDF-PAGE "); sdec(nb, p); puts1(nb);
        puts1(" len="); sdec(nb, olen); puts1(nb);
        puts1(" fffd="); sdec(nb, text_fffd); puts1(nb);
        puts1(" dec="); sdec(nb, st.decoded_len); puts1(nb);
        puts1(" tj="); sdec(nb, st.tj_ops); puts1(nb);
        puts1(" skip="); sdec(nb, st.skipped_ops); puts1(nb);
        puts1("\n");
        puts1("PDF-TEXT-BEGIN "); sdec(nb, p); puts1(nb); puts1("\n");
        puts1n(text_buf, olen);
        puts1("PDF-TEXT-END "); sdec(nb, p); puts1(nb);
        puts1(" len="); sdec(nb, olen); puts1(nb); puts1("\n");
        for (u32 i = 0; i < page_nimgs; i++) {
            puts1("PDF-IMG "); sdec(nb, i + 1); puts1(nb);
            puts1(" "); sdec(nb, page_imgs[i].wpx); puts1(nb);
            puts1("x"); sdec(nb, page_imgs[i].hpx); puts1(nb);
            puts1(" cs="); sdec(nb, page_imgs[i].cs); puts1(nb);
            puts1(" status="); sdec(nb, page_imgs[i].status); puts1(nb);
            puts1("\n");
        }
    }
}

static void set_zoom(int mode) {
    zoom_mode = mode;
    apply_zoom();
    wrap_lines();
    scroll_top = 0; clamp_scroll();
    char nb[20];
    puts1("PDF-ZOOM ");
    puts1(mode == 0 ? "fit" : mode == 1 ? "100" : "150");
    puts1(" size="); sdec(nb, (u32)text_size); puts1(nb); puts1("\n");
}

/* Open a PDF from disk (file bytes at arena base, parser arena after
   them). Returns 0 ok, else negative. */
static int open_doc(const char *path) {
    u32 flen = 0;
    int rc = load_file_bytes(path, &flen);
    if (rc != 0) {
        doc_ok = 0; open_err_rc = rc; open_repaired = 0; open_prev_broken = 0;
        char nb[20];
        puts1("PDF-ERR read "); puts1(path);
        puts1(" rc="); sdec_s(nb, rc); puts1(nb); puts1("\n");
        return rc;
    }
    u32 pb = (flen + 7u) & ~7u;
    rc = pdf_open(&doc, arena, flen, arena + pb, ARENA_LEN - pb);
    if (rc != PDF_OK) {
        doc_ok = 0; open_err_rc = rc; open_repaired = 0; open_prev_broken = 0;
        char nb[20];
        puts1("PDF-ERR open "); puts1(path);
        puts1(" rc="); sdec_s(nb, rc); puts1(nb); puts1("\n");
        return rc;
    }
    watermark = doc.arena_used;
    doc_ok = 1; page_count = pdf_page_count(&doc); open_err_rc = 0;
    open_repaired = doc.xref_repaired; open_prev_broken = doc.prev_broken;
    {
        int i = 0; while (path[i] && i < 127) { g_path[i] = path[i]; i++; } g_path[i] = 0;
        i = 0; while (path[i] && i < 127) { path_buf[i] = path[i]; i++; } path_buf[i] = 0;
        path_len = (int)slen(path_buf);
    }
    {
        char nb[20];
        puts1("PDF-OPEN "); puts1(path);
        puts1(" pages="); sdec(nb, page_count); puts1(nb); puts1("\n");
    }
    /* P4: repaired-xref / broken-/Prev markers for the harness */
    if (doc.xref_repaired) { puts1("PDF-OPEN-REPAIRED "); puts1(path); puts1("\n"); }
    if (doc.prev_broken) { puts1("PDF-OPEN-PREV-BROKEN "); puts1(path); puts1("\n"); }
    if (page_count > 0) render_page(0);
    else { text_len = 0; d_n = 0; }
    return 0;
}

/* ---- P3: page jump + search + hit highlight ---- */
static int find_in_buf(const u8 *text, u32 len, const char *q, u32 qlen,
                       u32 from, u32 *found) {
    if (qlen == 0 || len < qlen || from + qlen > len) return 0;
    for (u32 i = from; i + qlen <= len; i++)
        if (mem_eq(text + i, q, qlen)) { *found = i; return 1; }
    return 0;
}
static int run_for_off(pdf_run_t *runs, u32 nruns, u32 off) {
    for (u32 i = 0; i < nruns; i++)
        if (off >= runs[i].off && off < runs[i].off + runs[i].len) return (int)i;
    return -1;
}
/* Advance in milli-points from a run start to the codepoint at byte offset
   `into` inside the run text, by the text2 estimate rule (same rule as
   pdf_est_adv_milli / tools/pdf_ref.py). */
static i32 run_adv_milli(const u8 *s, u32 into, i32 fontsize) {
    i32 adv = 0;
    u32 i = 0;
    while (i < into) {
        u32 cl = cp_len(s + i);
        adv += pdf_est_adv_milli(s[i], fontsize);
        i += cl;
    }
    return adv;
}
static void jump_to_hit(int idx) {
    if (idx < 0 || idx >= hit_stored) return;
    hit_idx = idx;
    render_page(hit_page[idx]); /* clears hit_show; re-lays out the page */
    u32 off = hit_off[idx];
    int li = -1;
    for (int i = 0; i < d_n; i++) {
        if (off >= d_off[i] && off < d_off[i] + d_len[i]) { li = i; break; }
    }
    if (li < 0) {
        /* Hit starts on a separator byte (not inside any display line):
           pin the rect to the end of the previous line. */
        for (int i = 0; i < d_n; i++) if (d_off[i] > off) { li = i - 1; break; }
        if (li < 0) li = d_n - 1;
        if (li < 0) { hit_show = 0; return; }
        hit_px = TEXT_X + (int)est_width(text_buf + d_off[li], d_len[li], text_size);
        hit_pw = 4;
    } else {
        hit_px = TEXT_X + (int)est_width(text_buf + d_off[li], off - d_off[li], text_size);
        u32 rem = d_off[li] + d_len[li] - off;
        u32 hl = (u32)query_len < rem ? (u32)query_len : rem;
        hit_pw = (int)est_width(text_buf + off, hl, text_size);
        if (hit_pw < 4) hit_pw = 4;
    }
    hit_line = li;
    if (li < scroll_top) scroll_top = li;
    else if (li >= scroll_top + rows_visible()) scroll_top = li - rows_visible() + 1;
    clamp_scroll();
    hit_show = 1;
    char nb[24];
    puts1("PDF-HIT-POS page="); sdec(nb, hit_page[idx]); puts1(nb);
    puts1(" line="); sdec(nb, (u32)li); puts1(nb);
    puts1(" x="); sdec(nb, (u32)hit_px); puts1(nb);
    puts1(" y="); sdec(nb, (u32)(TEXT_Y + (li - scroll_top) * line_h)); puts1(nb);
    puts1(" w="); sdec(nb, (u32)hit_pw); puts1(nb);
    puts1("\n");
}
/* Full-document search: extract every page (arena reset per page, same
   as render_page), count all occurrences of the query (case-sensitive
   byte search, non-overlapping), keep the first MAX_HITS with their PDF
   coordinates from the page runs. Prints PDF-SEARCH + up to 8
   PDF-SEARCH-HIT lines, then jumps to the first hit. A bad page is
   skipped, it does not fail the search. */
static void run_search(void) {
    char nb[24];
    if (query_len == 0) { puts1("PDF-SEARCH-ERR empty\n"); return; }
    hit_count = 0; hit_stored = 0; hit_idx = -1; hit_show = 0;
    u32 qlen = (u32)query_len;
    for (u32 p = 0; p < page_count; p++) {
        pdf_page_reset();
        u32 olen = 0;
        pdf_page_stats_t st; st.decoded_len = 0; st.tj_ops = 0; st.skipped_ops = 0;
        u32 nruns = 0;
        int rc = pdf_page_text_runs(&doc, p, text_buf, TEXT_CAP, &olen, &st,
                                    search_runs, MAX_RUNS, &nruns, 0, 0, 0);
        if (rc != PDF_OK) continue;
        u32 from = 0, found = 0;
        while (find_in_buf(text_buf, olen, query_buf, qlen, from, &found)) {
            hit_count++;
            if (hit_stored < MAX_HITS) {
                int ri = run_for_off(search_runs, nruns, found);
                i32 hx = 0, hy = 0, hs = 0;
                if (ri >= 0) {
                    pdf_run_t *r = &search_runs[ri];
                    hx = r->x + run_adv_milli(text_buf + r->off, found - r->off, r->size);
                    hy = r->y; hs = r->size;
                }
                hit_page[hit_stored] = p; hit_off[hit_stored] = found;
                hit_x[hit_stored] = hx; hit_y[hit_stored] = hy; hit_size[hit_stored] = hs;
                hit_stored++;
            }
            from = found + qlen;
        }
    }
    puts1("PDF-SEARCH "); puts1(query_buf);
    puts1(" count="); sdec(nb, (u32)hit_count); puts1(nb);
    puts1(" stored="); sdec(nb, (u32)hit_stored); puts1(nb);
    puts1("\n");
    int show = hit_stored < 8 ? hit_stored : 8;
    for (int i = 0; i < show; i++) {
        puts1("PDF-SEARCH-HIT i="); sdec(nb, (u32)i); puts1(nb);
        puts1(" page="); sdec(nb, hit_page[i]); puts1(nb);
        puts1(" off="); sdec(nb, hit_off[i]); puts1(nb);
        puts1(" x="); sdec_s(nb, hit_x[i]); puts1(nb);
        puts1(" y="); sdec_s(nb, hit_y[i]); puts1(nb);
        puts1(" size="); sdec_s(nb, hit_size[i]); puts1(nb);
        puts1("\n");
    }
    if (hit_stored > 0) jump_to_hit(0);
    else render_page(cur_page); /* restore the displayed page text */
}
static int do_goto(u32 n) {
    char nb[20];
    if (!doc_ok || n < 1 || n > page_count) {
        puts1("PDF-GOTO-ERR "); sdec(nb, n); puts1(nb);
        puts1(" pages="); sdec(nb, page_count); puts1(nb); puts1("\n");
        return -1;
    }
    puts1("PDF-GOTO "); sdec(nb, n); puts1(nb); puts1("\n");
    render_page(n - 1);
    return 0;
}

/* ---- drawing (layered: rects -> show -> text2) ---- */
static void draw_text(void) {
    char b[256]; b[0] = 0; char nb[20];
    /* top bar: title + file + page + zoom + font-substitute note */
    scat(b, sizeof(b), "PDF Viewer");
    if (doc_ok) {
        const char *base = g_path;
        for (int i = 0; g_path[i]; i++) if (g_path[i] == '/') base = g_path + i + 1;
        scat(b, sizeof(b), " — ");
        scat(b, sizeof(b), base);
        scat(b, sizeof(b), "  第 ");
        sdec(nb, cur_page + 1); scat(b, sizeof(b), nb);
        scat(b, sizeof(b), "/");
        sdec(nb, page_count); scat(b, sizeof(b), nb);
        scat(b, sizeof(b), " 页 · ");
        scat(b, sizeof(b), zoom_mode == 0 ? "适合宽度" : zoom_mode == 1 ? "100%" : "150%");
        scat(b, sizeof(b), " · 系统字体替代");
        if (open_repaired) scat(b, sizeof(b), " · 索引已修复");
    } else {
        scat(b, sizeof(b), " — 未打开文件");
    }
    draw_text_s(12, 8, 14, C_TXT, b);
    /* page text rows */
    if (!doc_ok) {
        draw_text_s(TEXT_X, TEXT_Y, 14, C_DIM, "未打开文件：在下方输入路径后按 Enter（示例 /A.PDF）");
        draw_text_s(TEXT_X, TEXT_Y + 22, 14, C_DIM, "仅抽取简单字体文本；嵌入字体以系统字体替代显示。");
    } else if (page_err) {
        if (page_rc == PDF_ERR_NOMEM)
            draw_text_s(TEXT_X, TEXT_Y, 14, C_ERR, "本页文本过长（>256 KiB），无法显示。");
        else {
            /* P4: a bad page shows "此页无法显示", never a crash */
            char eb[80]; eb[0] = 0;
            scat(eb, sizeof(eb), "此页无法显示（rc=");
            sdec_s(nb, page_rc); scat(eb, sizeof(eb), nb);
            scat(eb, sizeof(eb), "）。");
            draw_text_s(TEXT_X, TEXT_Y, 14, C_ERR, eb);
        }
    } else {
        int rows = rows_visible();
        for (int i = 0; i < rows; i++) {
            int li = scroll_top + i;
            if (li >= d_n) break;
            int y = TEXT_Y + i * line_h;
            if (d_len[li] > 0)
                draw_text_n(TEXT_X, y, text_size, C_TXT, text_buf + d_off[li], d_len[li]);
            /* P6: an unsupported image gets a red note after its caption */
            if (d_img[li] == 2 && d_imgidx[li] < page_nimgs) {
                pdf_img_t *im = &page_imgs[d_imgidx[li]];
                if (im->status != PDF_IMG_OK) {
                    const char *note = 0;
                    if (im->status == PDF_IMG_ERR_CS) note = "（颜色空间未支持）";
                    else if (im->status == PDF_IMG_ERR_FILTER) note = "（图像格式未支持）";
                    else if (im->status == PDF_IMG_ERR_DECODE) note = "（解码失败）";
                    else if (im->status == PDF_IMG_ERR_BIG) note = "（图片过大）";
                    else if (im->status == PDF_IMG_ERR_PROG) note = "（渐进 JPEG 未支持）";
                    if (note) {
                        int sx = TEXT_X + (int)est_width(text_buf + d_off[li], d_len[li], text_size);
                        draw_text_s(sx, y, text_size, C_ERR, note);
                    }
                }
            }
        }
    }
    /* status line */
    b[0] = 0;
    if (doc_ok && !page_err) {
        scat(b, sizeof(b), "解码 ");
        sdec(nb, cur_stats.decoded_len); scat(b, sizeof(b), nb);
        scat(b, sizeof(b), " 字节 · TJ ");
        sdec(nb, cur_stats.tj_ops); scat(b, sizeof(b), nb);
        scat(b, sizeof(b), " · 跳过 ");
        sdec(nb, cur_stats.skipped_ops); scat(b, sizeof(b), nb);
        scat(b, sizeof(b), " · 未映射字形 ");
        sdec(nb, text_fffd); scat(b, sizeof(b), nb);
        scat(b, sizeof(b), " 个 · 行 ");
        sdec(nb, (u32)(scroll_top + 1)); scat(b, sizeof(b), nb);
        scat(b, sizeof(b), "–");
        sdec(nb, (u32)(scroll_top + rows_visible() < d_n ? scroll_top + rows_visible() : d_n)); scat(b, sizeof(b), nb);
        scat(b, sizeof(b), "/");
        sdec(nb, (u32)d_n); scat(b, sizeof(b), nb);
        if (d_trunc) scat(b, sizeof(b), "（仅显示前 512 行）");
    } else if (!doc_ok && open_err_rc != 0) {
        if (open_err_rc == -2)
            scat(b, sizeof(b), "文件过大（>4 MiB），无法打开。");
        else {
            scat(b, sizeof(b), "打开失败（rc=");
            sdec_s(nb, open_err_rc); scat(b, sizeof(b), nb);
            scat(b, sizeof(b), "）。");
        }
    } else if (!doc_ok) {
        scat(b, sizeof(b), "就绪。");
    }
    if (hit_count > 0) {
        scat(b, sizeof(b), " · 查找 '");
        { char qb[24]; int qi = 0; while (query_buf[qi] && qi < 20) { qb[qi] = query_buf[qi]; qi++; } qb[qi] = 0; scat(b, sizeof(b), qb); }
        scat(b, sizeof(b), "' ");
        sdec(nb, (u32)(hit_idx + 1)); scat(b, sizeof(b), nb);
        scat(b, sizeof(b), "/");
        sdec(nb, (u32)hit_count); scat(b, sizeof(b), nb);
    }
    draw_text_s(TEXT_X, STATUS_Y, 12, C_DIM, b);
    /* buttons */
    static const char *labels[5] = { "上一页", "下一页", "适合宽度", "100%", "150%" };
    static const int bx[5] = { 8, 96, 184, 272, 360 };
    for (int i = 0; i < 5; i++)
        draw_text_s(bx[i] + 10, BTN_Y + 6, 14, C_TXT, labels[i]);
    draw_text_s(470, BTN_Y + 7, 12, C_DIM, "字体：系统替代");
    /* input row: page jump / search query / file path (one shared row) */
    {
        const char *label = goto_mode ? "跳到页:" : search_mode == 1 ? "查找:" : "文件:";
        const char *src = goto_mode ? goto_buf : search_mode == 1 ? query_buf : path_buf;
        int focus = goto_mode || search_mode == 1 || path_focus;
        int vx = goto_mode ? PATH_X + 76 : PATH_X + 56;
        draw_text_s(PATH_X + 8, PATH_Y + 6, 14, C_TXT, label);
        char pb[128];
        int i = 0; while (src[i] && i < 120) { pb[i] = src[i]; i++; }
        if (focus && i < 120) pb[i++] = '_';
        pb[i] = 0;
        draw_text_s(vx, PATH_Y + 6, 14, C_TXT, pb);
    }
}
static void draw_all(void) {
    fill_rect(0, 0, WW, WH, C_BG);
    fill_rect(0, 0, WW, TOP_H, C_TOP);
    static const int bx[5] = { 8, 96, 184, 272, 360 };
    for (int i = 0; i < 5; i++) fill_rect(bx[i], BTN_Y, 80, BTN_H, C_BTN);
    fill_rect(PATH_X, PATH_Y, PATH_W, PATH_H, C_PATH);
    if (hit_show && doc_ok && hit_idx >= 0 && cur_page == hit_page[hit_idx]) {
        int hy = TEXT_Y + (hit_line - scroll_top) * line_h;
        if (hy >= TEXT_Y && hy < TEXT_Y + TEXT_H)
            fill_rect(hit_px, hy, hit_pw, line_h, C_ACC);
    }
    /* P6: image rows. Drawn once per image, anchored at its first row,
       clipped to the text area; unsupported images get a placeholder box. */
    if (doc_ok && !page_err) {
        int rows = rows_visible();
        for (int li = scroll_top; li < d_n && li < scroll_top + rows; li++) {
            if (d_img[li] != 1) continue;
            u32 mi = d_imgidx[li];
            int first = li;
            while (first > 0 && d_img[first - 1] == 1 && d_imgidx[first - 1] == mi) first--;
            if (li != first) continue; /* draw once, from the first row */
            pdf_img_t *im = &page_imgs[mi];
            int y0 = TEXT_Y + (first - scroll_top) * line_h;
            int dh = (int)img_disp_h(mi);
            if (dh <= 0) continue;
            int ys = y0 < TEXT_Y ? TEXT_Y : y0;
            int ye = y0 + dh > TEXT_Y + TEXT_H ? TEXT_Y + TEXT_H : y0 + dh;
            if (ye <= ys) continue;
            if (im->status == PDF_IMG_OK && im->rgb) {
                int y = ys;
                while (y < ye) {
                    int bh = ye - y; if (bh > 16) bh = 16;
                    for (int r = 0; r < bh; r++) {
                        u32 sy = (u32)((u64)(y + r - y0) * im->hpx / (u32)dh);
                        for (int c = 0; c < TEXT_W; c++) {
                            u32 sx = (u32)((u64)c * im->wpx / (u32)TEXT_W);
                            const u8 *px = im->rgb + (sy * im->wpx + sx) * 3u;
                            band[r * TEXT_W + c] = 0xFF000000u | ((u32)px[0] << 16) | ((u32)px[1] << 8) | px[2];
                        }
                    }
                    canvas_write(gwin, TEXT_X, y, TEXT_W, bh, band);
                    y += bh;
                }
            } else {
                fill_rect(TEXT_X, ys, TEXT_W, ye - ys, C_BTN);
                fill_rect(TEXT_X, ys, TEXT_W, 2, C_DIM);
                fill_rect(TEXT_X, ye - 2, TEXT_W, 2, C_DIM);
                fill_rect(TEXT_X, ys, 2, ye - ys, C_DIM);
                fill_rect(TEXT_X + TEXT_W - 2, ys, 2, ye - ys, C_DIM);
            }
        }
    }
    canvas_show(gwin);
    draw_text();
}

/* ---- input ---- */
#define A_PREV 1
#define A_NEXT 2
#define A_FIT 3
#define A_Z100 4
#define A_Z150 5
#define A_PATH_ENTER 6
#define A_PATH_BACKSPACE 7
#define A_PATH_CHAR 8
#define A_FOCUS_PATH 9
#define A_GOTO_RUN 10
#define A_SEARCH_RUN 11
#define A_SEARCH_NEXT 12
#define A_SEARCH_PREV 13
#define A_FOCUS_SEARCH 14
#define A_FOCUS_GOTO 15
#define KC_A 1
#define KC_0 36
#define KC_1 27
#define KC_2 28
#define KC_3 29
#define KC_ENTER 37
#define KC_ESC 38
#define KC_BACKSPACE 39
#define KC_SPACE 41
#define KC_MINUS 42
#define KC_DOT 51
#define KC_SLASH 52
#define KC_RIGHT 66
#define KC_LEFT 67
#define KC_DOWN 68
#define KC_UP 69
#define KC_PGUP 73
#define KC_PGDN 74
#define KC_F (KC_A + 5)
#define KC_B (KC_A + 1)
#define KC_P (KC_A + 15)
#define KC_D (KC_A + 3)
#define KC_G (KC_A + 6)
#define KC_H (KC_A + 7)
#define KC_E (KC_A + 4)
#define KC_L (KC_A + 11)
#define KC_N (KC_A + 13)
#define KC_O (KC_A + 14)
#define KC_Z (KC_A + 25)

static void do_action(int kind, int param) {
    switch (kind) {
    case A_PREV: if (doc_ok && cur_page > 0) render_page(cur_page - 1); break;
    case A_NEXT: if (doc_ok && cur_page + 1 < page_count) render_page(cur_page + 1); break;
    case A_FIT: set_zoom(0); break;
    case A_Z100: set_zoom(1); break;
    case A_Z150: set_zoom(2); break;
    case A_PATH_ENTER: {
        char p[128]; int i = 0; while (path_buf[i] && i < 127) { p[i] = path_buf[i]; i++; } p[i] = 0;
        path_focus = 0;
        open_doc(p);
        break;
    }
    case A_PATH_BACKSPACE: if (path_len > 0) { path_len--; path_buf[path_len] = 0; } break;
    case A_PATH_CHAR: if (path_len < 120) { path_buf[path_len++] = (char)param; path_buf[path_len] = 0; } break;
    case A_FOCUS_PATH: if (!path_focus) puts1("PDF-FOCUS path\n"); path_focus = 1; goto_mode = 0; if (search_mode == 1) search_mode = 0; hit_show = 0; break;
    case A_FOCUS_SEARCH: search_mode = 1; query_len = 0; query_buf[0] = 0; path_focus = 0; goto_mode = 0; hit_show = 0; puts1("PDF-FOCUS search\n"); break;
    case A_FOCUS_GOTO: goto_mode = 1; goto_len = 0; goto_buf[0] = 0; path_focus = 0; if (search_mode == 1) search_mode = 0; hit_show = 0; puts1("PDF-FOCUS goto\n"); break;
    case A_GOTO_RUN: {
        u32 n = 0;
        for (int i = 0; i < goto_len; i++) n = n * 10u + (u32)(goto_buf[i] - '0');
        goto_mode = 0;
        do_goto(n);
        break;
    }
    case A_SEARCH_RUN: search_mode = 2; run_search(); break;
    case A_SEARCH_NEXT: if (hit_count > 0 && hit_stored > 0) jump_to_hit((hit_idx + 1) % hit_stored); break;
    case A_SEARCH_PREV: if (hit_count > 0 && hit_stored > 0) jump_to_hit((hit_idx - 1 + hit_stored) % hit_stored); break;
    default: break;
    }
}
static int hit(int mx, int my, int *kind, int *param) {
    if (my >= BTN_Y && my < BTN_Y + BTN_H) {
        static const int bx[5] = { 8, 96, 184, 272, 360 };
        static const int kinds[5] = { A_PREV, A_NEXT, A_FIT, A_Z100, A_Z150 };
        for (int i = 0; i < 5; i++)
            if (mx >= bx[i] && mx < bx[i] + 80) { *kind = kinds[i]; *param = 0; return 1; }
    }
    if (my >= PATH_Y && my < PATH_Y + PATH_H && mx >= PATH_X && mx < PATH_X + PATH_W) {
        *kind = A_FOCUS_PATH; *param = 0; return 1;
    }
    return 0;
}
static void on_key(u32 code, u32 mods) {
    (void)mods;
    if (goto_mode) {
        if (code == KC_ENTER) { do_action(A_GOTO_RUN, 0); return; }
        if (code == KC_BACKSPACE) { if (goto_len > 0) { goto_len--; goto_buf[goto_len] = 0; } return; }
        if (code == KC_ESC) { goto_mode = 0; return; }
        if (code >= KC_1 && code <= KC_1 + 8) { if (goto_len < 7) { goto_buf[goto_len++] = (char)('1' + code - KC_1); goto_buf[goto_len] = 0; } return; }
        if (code == KC_0) { if (goto_len < 7) { goto_buf[goto_len++] = '0'; goto_buf[goto_len] = 0; } return; }
        return;
    }
    if (search_mode == 1) {
        if (code == KC_ENTER) { do_action(A_SEARCH_RUN, 0); return; }
        if (code == KC_BACKSPACE) { if (query_len > 0) { query_len--; query_buf[query_len] = 0; } return; }
        if (code == KC_ESC) { search_mode = 0; return; }
        if (code == KC_SLASH) { if (query_len < 63) { query_buf[query_len++] = '/'; query_buf[query_len] = 0; } return; }
        if (code == KC_DOT) { if (query_len < 63) { query_buf[query_len++] = '.'; query_buf[query_len] = 0; } return; }
        if (code == KC_MINUS) { if (query_len < 63) { query_buf[query_len++] = (mods & 2) ? '_' : '-'; query_buf[query_len] = 0; } return; }
        if (code == KC_SPACE) { if (query_len < 63) { query_buf[query_len++] = ' '; query_buf[query_len] = 0; } return; }
        if (code >= KC_A && code <= KC_A + 25) {
            if (query_len < 63) { query_buf[query_len++] = (char)((mods & 2) ? ('A' + code - KC_A) : ('a' + code - KC_A)); query_buf[query_len] = 0; }
            return;
        }
        if (code >= KC_1 && code <= KC_1 + 8) { if (query_len < 63) { query_buf[query_len++] = (char)('1' + code - KC_1); query_buf[query_len] = 0; } return; }
        if (code == KC_0) { if (query_len < 63) { query_buf[query_len++] = '0'; query_buf[query_len] = 0; } return; }
        return;
    }
    if (path_focus) {
        if (code == KC_ENTER) { do_action(A_PATH_ENTER, 0); return; }
        if (code == KC_BACKSPACE) { do_action(A_PATH_BACKSPACE, 0); return; }
        if (code == KC_ESC) { path_focus = 0; return; }
        if (code == KC_SLASH) { do_action(A_PATH_CHAR, '/'); return; }
        if (code == KC_DOT) { do_action(A_PATH_CHAR, '.'); return; }
        if (code == KC_MINUS) { do_action(A_PATH_CHAR, (mods & 2) ? '_' : '-'); return; }
        if (code >= KC_A && code <= KC_A + 25) {
            do_action(A_PATH_CHAR, (mods & 2) ? (int)('A' + code - KC_A) : (int)('a' + code - KC_A));
            return;
        }
        if (code >= KC_1 && code <= KC_1 + 8) { do_action(A_PATH_CHAR, (int)('1' + code - KC_1)); return; }
        if (code == KC_0) { do_action(A_PATH_CHAR, '0'); return; }
        return;
    }
    if (code == KC_ESC && search_mode == 2) { search_mode = 0; hit_show = 0; hit_count = 0; hit_stored = 0; hit_idx = -1; return; }
    if (code == KC_SLASH) { do_action(A_FOCUS_SEARCH, 0); return; }
    if (code == KC_G) { do_action(A_FOCUS_GOTO, 0); return; }
    if (code == KC_N) { if (mods & 2) do_action(A_SEARCH_PREV, 0); else do_action(A_SEARCH_NEXT, 0); return; }
    if (code == KC_P) { do_action(A_SEARCH_PREV, 0); return; }
    if (code == KC_PGDN || code == KC_RIGHT) { do_action(A_NEXT, 0); return; }
    if (code == KC_PGUP || code == KC_LEFT) { do_action(A_PREV, 0); return; }
    if (code == KC_DOWN) { scroll_top++; clamp_scroll(); return; }
    if (code == KC_UP) { if (scroll_top > 0) scroll_top--; return; }
    if (code == KC_1) { do_action(A_FIT, 0); return; }
    if (code == KC_2) { do_action(A_Z100, 0); return; }
    if (code == KC_3) { do_action(A_Z150, 0); return; }
    if (code == KC_F) { do_action(A_FIT, 0); return; }
}

/* ---- synthetic in-memory PDF (freestanding twin of
   tools/test_pdf_host.c build_min_pdf, mode 0..4) ---- */
static void pb_str(u8 *dst, u32 *w, const char *s) { while (*s) dst[(*w)++] = (u8)*s++; }
static void pb_mem(u8 *dst, u32 *w, const u8 *s, u32 n) { for (u32 i = 0; i < n; i++) dst[(*w)++] = s[i]; }
static void pb_dec(u8 *dst, u32 *w, u32 v) {
    char t[12]; int n = 0;
    if (v == 0) t[n++] = '0';
    else while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    for (int i = n - 1; i >= 0; i--) dst[(*w)++] = (u8)t[i];
}
static void pb_dec10(u8 *dst, u32 *w, u32 v) {
    char t[10];
    for (int i = 9; i >= 0; i--) { t[i] = (char)('0' + v % 10); v /= 10; }
    for (int i = 0; i < 10; i++) dst[(*w)++] = (u8)t[i];
}
static u32 build_min_pdf(u8 *buf, int mode) {
    /* mode 0 = good; 1 = bad startxref; 2 = bad xref offset (catalog);
       3 = FlateDecode stream with garbage data; 4 = truncated Flate stream;
       5 = Td-positioned two-char string (P3 run coordinates) */
    u32 w = 0;
    u32 offs[8];
    const char *objs[6];
    objs[1] = "<< /Type /Catalog /Pages 2 0 R >>";
    objs[2] = "<< /Type /Pages /Kids [3 0 R] /Count 1 >>";
    objs[3] = "<< /Type /Page /Parent 2 0 R /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>";
    objs[4] = "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>";
    static const u8 sd_good[] = "BT /F1 12 Tf 14 TL (Hello) Tj ET";
    static const u8 sd_garbage[] = "garbagegarbagegarbagegarbage";
    static const u8 sd_trunc[] = {0x01, 0x05, 0x00, 0xFA, 0xFF, 0x48, 0x65, 0x6C};
    static const u8 sd_td[] = "BT 100 200 Td /F1 12 Tf (AB) Tj ET";
    const u8 *sd = sd_good;
    u32 sl = 32;
    const char *sh = "<< /Length 32 >>";
    if (mode == 3) { sd = sd_garbage; sl = 28; sh = "<< /Length 28 /Filter /FlateDecode >>"; }
    if (mode == 4) { sd = sd_trunc; sl = 8; sh = "<< /Length 8 /Filter /FlateDecode >>"; }
    if (mode == 5) { sd = sd_td; sl = 34; sh = "<< /Length 34 >>"; }
    pb_str(buf, &w, "%PDF-1.4\n");
    for (int i = 1; i <= 4; i++) {
        offs[i] = w;
        pb_dec(buf, &w, (u32)i); pb_str(buf, &w, " 0 obj\n");
        pb_str(buf, &w, objs[i]); pb_str(buf, &w, "\nendobj\n");
    }
    offs[5] = w;
    pb_str(buf, &w, "5 0 obj\n"); pb_str(buf, &w, sh); pb_str(buf, &w, "\nstream\n");
    pb_mem(buf, &w, sd, sl);
    pb_str(buf, &w, "\nendstream\nendobj\n");
    u32 xref_off = w;
    if (mode == 2) offs[1] += 7; /* corrupt the catalog offset */
    pb_str(buf, &w, "xref\n0 6\n0000000000 65535 f \n");
    for (int i = 1; i <= 5; i++) {
        pb_dec10(buf, &w, offs[i]); pb_str(buf, &w, " 00000 n \n");
    }
    pb_str(buf, &w, "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n");
    pb_dec(buf, &w, mode == 1 ? xref_off + 100 : xref_off);
    pb_str(buf, &w, "\n%%EOF\n");
    return w;
}
/* P4: two-page synthetic PDF. Page 1 says "Hello", page 2 says "World".
   bad_page2 corrupts page 2's object header ("6 0 obX") so the page
   becomes a bad-page placeholder; bad_flate2 replaces page 2's content
   stream with garbage Flate data (page object fine, decode fails). */
static u32 build_2page_pdf(u8 *buf, int bad_page2, int bad_flate2) {
    u32 w = 0;
    u32 offs[8];
    const char *objs[8];
    objs[1] = "<< /Type /Catalog /Pages 2 0 R >>";
    objs[2] = "<< /Type /Pages /Kids [3 0 R 6 0 R] /Count 2 >>";
    objs[3] = "<< /Type /Page /Parent 2 0 R /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>";
    objs[4] = "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>";
    objs[6] = "<< /Type /Page /Parent 2 0 R /Resources << /Font << /F1 4 0 R >> >> /Contents 7 0 R >>";
    pb_str(buf, &w, "%PDF-1.4\n");
    for (int i = 1; i <= 4; i++) {
        offs[i] = w;
        pb_dec(buf, &w, (u32)i); pb_str(buf, &w, " 0 obj\n");
        pb_str(buf, &w, objs[i]); pb_str(buf, &w, "\nendobj\n");
    }
    static const u8 sd1[] = "BT /F1 12 Tf 14 TL (Hello) Tj ET";
    offs[5] = w;
    pb_str(buf, &w, "5 0 obj\n<< /Length 32 >>\nstream\n");
    pb_mem(buf, &w, sd1, 32);
    pb_str(buf, &w, "\nendstream\nendobj\n");
    offs[6] = w;
    if (bad_page2) pb_str(buf, &w, "6 0 obX\n");
    else pb_str(buf, &w, "6 0 obj\n");
    pb_str(buf, &w, objs[6]); pb_str(buf, &w, "\nendobj\n");
    static const u8 sd2[] = "BT /F1 12 Tf 14 TL (World) Tj ET";
    static const u8 sd2g[] = "garbagegarbagegarbagegarbage";
    offs[7] = w;
    pb_str(buf, &w, "7 0 obj\n");
    if (bad_flate2) pb_str(buf, &w, "<< /Length 28 /Filter /FlateDecode >>\nstream\n");
    else pb_str(buf, &w, "<< /Length 32 >>\nstream\n");
    pb_mem(buf, &w, bad_flate2 ? sd2g : sd2, bad_flate2 ? 28 : 32);
    pb_str(buf, &w, "\nendstream\nendobj\n");
    u32 xref_off = w;
    pb_str(buf, &w, "xref\n0 8\n0000000000 65535 f \n");
    for (int i = 1; i <= 7; i++) {
        pb_dec10(buf, &w, offs[i]); pb_str(buf, &w, " 00000 n \n");
    }
    pb_str(buf, &w, "trailer\n<< /Size 8 /Root 1 0 R >>\nstartxref\n");
    pb_dec(buf, &w, xref_off);
    pb_str(buf, &w, "\n%%EOF\n");
    return w;
}
/* P4: incremental update on top of build_min_pdf(mode 0): appends a new
   version of object 5 (content stream now says "Hello2") plus a new
   xref section and a trailer with /Prev -> the original xref offset.
   bad_prev points /Prev at a garbage offset instead. */
static u32 build_incr_pdf(u8 *buf, int bad_prev) {
    u32 w = build_min_pdf(buf, 0);
    u32 old_xref = 0;
    for (u32 i = 0; i + 9u <= w; i++) {
        if (mem_eq(buf + i, "startxref", 9)) {
            u32 p = i + 9 + pdf_skip_ws(buf + i + 9, w - i - 9);
            i32 v = 0;
            if (pdf_parse_int(buf + p, w - p, &v)) old_xref = (u32)v;
        }
    }
    static const u8 sd[] = "BT /F1 12 Tf 14 TL (Hello2) Tj ET";
    u32 off5 = w;
    pb_str(buf, &w, "5 0 obj\n<< /Length 33 >>\nstream\n");
    pb_mem(buf, &w, sd, 33);
    pb_str(buf, &w, "\nendstream\nendobj\n");
    u32 xref_off = w;
    pb_str(buf, &w, "xref\n5 1\n");
    pb_dec10(buf, &w, off5); pb_str(buf, &w, " 00000 n \n");
    pb_str(buf, &w, "trailer\n<< /Size 6 /Root 1 0 R /Prev ");
    pb_dec(buf, &w, bad_prev ? 7 : old_xref);
    pb_str(buf, &w, " >>\nstartxref\n");
    pb_dec(buf, &w, xref_off);
    pb_str(buf, &w, "\n%%EOF\n");
    return w;
}
/* P5: synthetic Type0/CID PDF (freestanding twin of
   tools/test_pdf_host.c build_type0_pdf). mode 0 = horizontal
   CIDFontType2 + /W; 1 = vertical (WMode 1, /W2); 2 = no ToUnicode
   (unmapped CIDs -> U+FFFD); 3 = CIDFontType0 descendant, no
   /CIDSystemInfo, indirect /W, stream /CIDToGIDMap. */
static const char P5_CMAP_MIN[] =
    "/CIDInit /ProcSet findresource begin\n"
    "12 dict begin\n"
    "begincmap\n"
    "1 begincodespacerange\n"
    "<0000> <FFFF>\n"
    "endcodespacerange\n"
    "4 beginbfchar\n"
    "<0000> <4E2D>\n"
    "<0001> <6587>\n"
    "<0002> <6D4B>\n"
    "<0003> <8BD5>\n"
    "endbfchar\n"
    "endcmap\n"
    "CMapName currentdict /CMap defineresource pop\n"
    "end\n"
    "end\n";
static u32 build_type0_pdf(u8 *buf, int mode) {
    u32 w = 0;
    u32 offs[12];
    const char *objs[8];
    objs[1] = "<< /Type /Catalog /Pages 2 0 R >>";
    objs[2] = "<< /Type /Pages /Kids [3 0 R] /Count 1 >>";
    objs[3] = "<< /Type /Page /Parent 2 0 R /Resources 11 0 R /Contents 5 0 R >>";
    const char *font0 = "<< /Type /Font /Subtype /Type0 /BaseFont /TestCJK "
        "/Encoding /Identity-H /DescendantFonts [6 0 R] /ToUnicode 7 0 R >>";
    const char *font1 = "<< /Type /Font /Subtype /Type0 /BaseFont /TestCJK "
        "/Encoding /Identity-V /WMode 1 /DescendantFonts [6 0 R] /ToUnicode 7 0 R >>";
    const char *font2 = "<< /Type /Font /Subtype /Type0 /BaseFont /TestCJK "
        "/Encoding /Identity-H /DescendantFonts [6 0 R] >>";
    const char *font3 = "<< /Type /Font /Subtype /Type0 /BaseFont /TestCJK0 "
        "/Encoding /Identity-H /DescendantFonts [6 0 R] /ToUnicode 7 0 R >>";
    const char *cid0 = "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /TestCJK "
        "/CIDSystemInfo << /Registry (Adobe) /Ordering (GB1) /Supplement 5 >> "
        "/DW 1000 /W [0 [1000 500] 2 [1000]] /CIDToGIDMap /Identity >>";
    const char *cid1 = "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /TestCJK "
        "/CIDSystemInfo << /Registry (Adobe) /Ordering (GB1) /Supplement 5 >> "
        "/DW 1000 /DW2 1000 /W [0 [1000 500] 2 [1000]] /W2 [0 3 1000 500 0] /CIDToGIDMap /Identity >>";
    const char *cid3 = "<< /Type /Font /Subtype /CIDFontType0 /BaseFont /TestCJK0 "
        "/DW 1000 /W 8 0 R /CIDToGIDMap 9 0 R >>";
    static const char sd_h[] = "BT /F1 24 Tf 1 0 0 1 100 700 Tm <0000000100020003> Tj ET";
    static const char sd_v[] = "BT /F1 24 Tf 0 -1 1 0 500 700 Tm <0000000100020003> Tj ET";
    const char *font = font0, *cid = cid0, *sd = sd_h;
    if (mode == 1) { font = font1; cid = cid1; sd = sd_v; }
    if (mode == 2) font = font2;
    if (mode == 3) { font = font3; cid = cid3; }
    pb_str(buf, &w, "%PDF-1.4\n");
    for (int i = 1; i <= 4; i++) {
        offs[i] = w;
        pb_dec(buf, &w, (u32)i); pb_str(buf, &w, " 0 obj\n");
        pb_str(buf, &w, i == 4 ? font : objs[i]); pb_str(buf, &w, "\nendobj\n");
    }
    offs[5] = w;
    pb_str(buf, &w, "5 0 obj\n<< /Length "); pb_dec(buf, &w, (u32)slen(sd));
    pb_str(buf, &w, " >>\nstream\n");
    pb_mem(buf, &w, (const u8 *)sd, (u32)slen(sd));
    pb_str(buf, &w, "\nendstream\nendobj\n");
    offs[6] = w;
    pb_str(buf, &w, "6 0 obj\n"); pb_str(buf, &w, cid); pb_str(buf, &w, "\nendobj\n");
    offs[7] = w;
    pb_str(buf, &w, "7 0 obj\n<< /Length "); pb_dec(buf, &w, (u32)slen(P5_CMAP_MIN));
    pb_str(buf, &w, " >>\nstream\n");
    pb_mem(buf, &w, (const u8 *)P5_CMAP_MIN, (u32)slen(P5_CMAP_MIN));
    pb_str(buf, &w, "\nendstream\nendobj\n");
    if (mode == 3) {
        offs[8] = w;
        pb_str(buf, &w, "8 0 obj\n[0 [1000 500] 2 [1000]]\nendobj\n");
        offs[9] = w;
        static const u8 gid[8] = {0, 1, 2, 3, 4, 5, 6, 7};
        pb_str(buf, &w, "9 0 obj\n<< /Length 8 >>\nstream\n");
        pb_mem(buf, &w, gid, 8);
        pb_str(buf, &w, "\nendstream\nendobj\n");
    }
    offs[11] = w;
    pb_str(buf, &w, "11 0 obj\n<< /Font << /F1 4 0 R >> >>\nendobj\n");
    u32 xref_off = w;
    pb_str(buf, &w, "xref\n0 12\n0000000000 65535 f \n");
    for (u32 i = 1; i <= 11; i++) {
        if (i == 10 || (mode != 3 && (i == 8 || i == 9)))
            pb_str(buf, &w, "0000000000 65535 f \n");
        else { pb_dec10(buf, &w, offs[i]); pb_str(buf, &w, " 00000 n \n"); }
    }
    pb_str(buf, &w, "trailer\n<< /Size 12 /Root 1 0 R >>\nstartxref\n");
    pb_dec(buf, &w, xref_off);
    pb_str(buf, &w, "\n%%EOF\n");
    return w;
}
/* s93: tiny real JPEGs (PIL, 24x16 quadrants red/green/blue/yellow):
   progressive SOF2 and Adobe CMYK, embedded for guest self-test. */
static const u8 S93_PROG_JPG[663] = {
    255, 216, 255, 224, 0, 16, 74, 70, 73, 70, 0, 1, 1, 0, 0, 1,
    0, 1, 0, 0, 255, 219, 0, 67, 0, 3, 2, 2, 2, 2, 2, 3,
    2, 2, 2, 3, 3, 3, 3, 4, 6, 4, 4, 4, 4, 4, 8, 6,
    6, 5, 6, 9, 8, 10, 10, 9, 8, 9, 9, 10, 12, 15, 12, 10,
    11, 14, 11, 9, 9, 13, 17, 13, 14, 15, 16, 16, 17, 16, 10, 12,
    18, 19, 18, 16, 19, 15, 16, 16, 16, 255, 219, 0, 67, 1, 3, 3,
    3, 4, 3, 4, 8, 4, 4, 8, 16, 11, 9, 11, 16, 16, 16, 16,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 255, 194,
    0, 17, 8, 0, 16, 0, 24, 3, 1, 34, 0, 2, 17, 1, 3, 17,
    1, 255, 196, 0, 22, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 7, 0, 5, 255, 196, 0, 23, 1, 0, 3,
    1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 6,
    7, 8, 255, 218, 0, 12, 3, 1, 0, 2, 16, 3, 16, 0, 0, 1,
    57, 220, 37, 117, 45, 182, 157, 108, 245, 49, 255, 196, 0, 23, 16, 0,
    3, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    5, 16, 7, 255, 218, 0, 8, 1, 1, 0, 1, 5, 2, 22, 220, 194,
    127, 255, 196, 0, 35, 17, 0, 0, 3, 6, 7, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 2, 17, 18, 0, 1, 5, 6, 19, 49, 3,
    22, 23, 34, 100, 162, 226, 255, 218, 0, 8, 1, 3, 1, 1, 63, 1,
    152, 103, 28, 231, 13, 196, 129, 209, 165, 84, 183, 41, 68, 145, 56, 118,
    72, 76, 210, 87, 109, 55, 228, 244, 244, 223, 255, 196, 0, 38, 17, 0,
    0, 2, 6, 11, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2,
    18, 0, 1, 5, 17, 19, 49, 3, 6, 7, 20, 21, 22, 34, 81, 99,
    161, 225, 255, 218, 0, 8, 1, 2, 1, 1, 63, 1, 175, 54, 117, 149,
    88, 52, 237, 123, 204, 72, 101, 210, 66, 188, 195, 8, 102, 101, 238, 249,
    38, 61, 199, 223, 137, 255, 196, 0, 26, 16, 0, 1, 5, 1, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 16, 0, 3, 5, 129, 131,
    194, 255, 218, 0, 8, 1, 1, 0, 6, 63, 2, 78, 81, 146, 199, 177,
    255, 196, 0, 23, 16, 0, 3, 1, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 32, 129, 240, 255, 218, 0, 8, 1, 1, 0,
    1, 63, 33, 53, 171, 159, 255, 218, 0, 12, 3, 1, 0, 2, 0, 3,
    0, 0, 0, 16, 155, 255, 0, 255, 196, 0, 25, 17, 1, 0, 2, 3,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 17, 0, 1, 33,
    97, 240, 255, 218, 0, 8, 1, 3, 1, 1, 63, 16, 226, 166, 162, 104,
    34, 228, 46, 47, 255, 196, 0, 25, 17, 1, 0, 2, 3, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 17, 0, 1, 33, 81, 240, 255,
    218, 0, 8, 1, 2, 1, 1, 63, 16, 231, 132, 7, 209, 184, 134, 22,
    161, 127, 255, 196, 0, 20, 16, 1, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 32, 255, 218, 0, 8, 1, 1, 0, 1,
    63, 16, 75, 255, 0, 255, 217,
};
static const u8 S93_CMYK_JPG[457] = {
    255, 216, 255, 238, 0, 14, 65, 100, 111, 98, 101, 0, 100, 0, 0, 0,
    0, 0, 255, 219, 0, 67, 0, 3, 2, 2, 2, 2, 2, 3, 2, 2,
    2, 3, 3, 3, 3, 4, 6, 4, 4, 4, 4, 4, 8, 6, 6, 5,
    6, 9, 8, 10, 10, 9, 8, 9, 9, 10, 12, 15, 12, 10, 11, 14,
    11, 9, 9, 13, 17, 13, 14, 15, 16, 16, 17, 16, 10, 12, 18, 19,
    18, 16, 19, 15, 16, 16, 16, 255, 192, 0, 20, 8, 0, 16, 0, 24,
    4, 67, 17, 0, 77, 17, 0, 89, 17, 0, 75, 17, 0, 255, 196, 0,
    31, 0, 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0,
    0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 255, 196,
    0, 181, 16, 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0,
    0, 1, 125, 1, 2, 3, 0, 4, 17, 5, 18, 33, 49, 65, 6, 19,
    81, 97, 7, 34, 113, 20, 50, 129, 145, 161, 8, 35, 66, 177, 193, 21,
    82, 209, 240, 36, 51, 98, 114, 130, 9, 10, 22, 23, 24, 25, 26, 37,
    38, 39, 40, 41, 42, 52, 53, 54, 55, 56, 57, 58, 67, 68, 69, 70,
    71, 72, 73, 74, 83, 84, 85, 86, 87, 88, 89, 90, 99, 100, 101, 102,
    103, 104, 105, 106, 115, 116, 117, 118, 119, 120, 121, 122, 131, 132, 133, 134,
    135, 136, 137, 138, 146, 147, 148, 149, 150, 151, 152, 153, 154, 162, 163, 164,
    165, 166, 167, 168, 169, 170, 178, 179, 180, 181, 182, 183, 184, 185, 186, 194,
    195, 196, 197, 198, 199, 200, 201, 202, 210, 211, 212, 213, 214, 215, 216, 217,
    218, 225, 226, 227, 228, 229, 230, 231, 232, 233, 234, 241, 242, 243, 244, 245,
    246, 247, 248, 249, 250, 255, 218, 0, 14, 4, 67, 0, 77, 0, 89, 0,
    75, 0, 0, 63, 0, 253, 83, 175, 202, 170, 252, 170, 175, 213, 58, 252,
    171, 255, 0, 130, 231, 127, 205, 19, 255, 0, 185, 147, 255, 0, 113, 181,
    250, 21, 255, 0, 4, 148, 255, 0, 154, 171, 255, 0, 112, 63, 253, 190,
    162, 138, 252, 171, 175, 208, 186, 40, 162, 191, 158, 170, 254, 170, 40, 175,
    213, 79, 248, 33, 143, 252, 214, 207, 251, 150, 255, 0, 247, 37, 95, 164,
    191, 240, 71, 15, 249, 171, 191, 247, 0, 255, 0, 220, 133, 126, 85, 255,
    0, 193, 115, 191, 230, 137, 255, 0, 220, 201, 255, 0, 184, 218, 43, 245,
    82, 191, 73, 107, 242, 174, 138, 255, 217,
};
/* P6: image twin (mirror of tools/test_pdf_host.c build_p6_twin_pdf).
   mode 0 = 2x2 DeviceGray raw image + "Hi"; 1 = 2x2 /DeviceCMYK raw
   (s93: decodes); 2 = content paints /Nope (unknown Do skipped);
   3 = progressive JPEG DeviceRGB; 4 = CMYK JPEG DeviceCMYK. */
static u32 build_p6_twin_pdf(u8 *buf, int mode) {
    u32 w = 0;
    u32 offs[8];
    const char *objs[8];
    objs[1] = "<< /Type /Catalog /Pages 2 0 R >>";
    objs[2] = "<< /Type /Pages /Kids [3 0 R] /Count 1 >>";
    objs[3] = "<< /Type /Page /Parent 2 0 R /Resources 7 0 R /Contents 5 0 R >>";
    objs[6] = "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>";
    objs[7] = "<< /Font << /F1 6 0 R >> /XObject << /ImG 4 0 R >> >>";
    pb_str(buf, &w, "%PDF-1.4\n");
    for (int i = 1; i <= 3; i++) {
        offs[i] = w;
        pb_dec(buf, &w, (u32)i); pb_str(buf, &w, " 0 obj\n");
        pb_str(buf, &w, objs[i]); pb_str(buf, &w, "\nendobj\n");
    }
    static const u8 gray[4] = {0, 85, 170, 255};
    static const u8 cmyk[16] = {0, 0, 0, 0, 255, 255, 0, 0, 0, 255, 255, 0, 0, 0, 255, 0};
    const u8 *px = mode == 1 ? cmyk : mode == 3 ? S93_PROG_JPG :
                   mode == 4 ? S93_CMYK_JPG : gray;
    u32 pxlen = mode == 1 ? 16u : mode == 3 ? (u32)sizeof(S93_PROG_JPG) :
                mode == 4 ? (u32)sizeof(S93_CMYK_JPG) : 4u;
    const char *cs = (mode == 1 || mode == 4) ? "/DeviceCMYK" :
                     mode == 3 ? "/DeviceRGB" : "/DeviceGray";
    offs[4] = w;
    pb_str(buf, &w, "4 0 obj\n<< /Type /XObject /Subtype /Image /Width ");
    pb_dec(buf, &w, mode >= 3 ? 24u : 2u);
    pb_str(buf, &w, " /Height ");
    pb_dec(buf, &w, mode >= 3 ? 16u : 2u);
    pb_str(buf, &w, " /ColorSpace ");
    pb_str(buf, &w, cs);
    if (mode >= 3) pb_str(buf, &w, " /Filter /DCTDecode");
    pb_str(buf, &w, " /BitsPerComponent 8 /Length ");
    pb_dec(buf, &w, pxlen);
    pb_str(buf, &w, " >>\nstream\n");
    pb_mem(buf, &w, px, pxlen);
    pb_str(buf, &w, "\nendstream\nendobj\n");
    const char *sd = mode == 2
        ? "BT /F1 24 Tf 1 0 0 1 100 700 Tm (Hi) Tj ET\n/Nope Do"
        : "BT /F1 24 Tf 1 0 0 1 100 700 Tm (Hi) Tj ET\nq 200 0 0 150 100 400 cm /ImG Do Q";
    offs[5] = w;
    pb_str(buf, &w, "5 0 obj\n<< /Length "); pb_dec(buf, &w, (u32)slen(sd));
    pb_str(buf, &w, " >>\nstream\n");
    pb_mem(buf, &w, (const u8 *)sd, (u32)slen(sd));
    pb_str(buf, &w, "\nendstream\nendobj\n");
    for (int i = 6; i <= 7; i++) {
        offs[i] = w;
        pb_dec(buf, &w, (u32)i); pb_str(buf, &w, " 0 obj\n");
        pb_str(buf, &w, objs[i]); pb_str(buf, &w, "\nendobj\n");
    }
    u32 xref_off = w;
    pb_str(buf, &w, "xref\n0 8\n0000000000 65535 f \n");
    for (int i = 1; i <= 7; i++) {
        pb_dec10(buf, &w, offs[i]); pb_str(buf, &w, " 00000 n \n");
    }
    pb_str(buf, &w, "trailer\n<< /Size 8 /Root 1 0 R >>\nstartxref\n");
    pb_dec(buf, &w, xref_off);
    pb_str(buf, &w, "\n%%EOF\n");
    return w;
}
/* Open an in-memory PDF through the real viewer-arena layout (file
   bytes at arena base, parser arena after them). Used by self-test. */
static int open_mem(const u8 *data, u32 len) {
    mem_cpy(arena, data, len);
    u32 pb = (len + 7u) & ~7u;
    int rc = pdf_open(&doc, arena, len, arena + pb, ARENA_LEN - pb);
    if (rc != PDF_OK) { doc_ok = 0; return rc; }
    watermark = doc.arena_used;
    doc_ok = 1; page_count = pdf_page_count(&doc);
    return PDF_OK;
}

/* ---- self-test (host + guest same count) ---- */
static int st_pass, st_total;
static void st_check(int ok, const char *name) {
    st_total++;
    if (ok) st_pass++;
    else { puts1("PDF-SELFTEST FAIL "); puts1(name); puts1("\n"); }
}
static void selftest(void) {
    static u8 minbuf[8192];
    char nb[20];
    st_pass = 0; st_total = 0;
    st_check(arena != 0, "arena init");
    /* good minimal PDF through the real path */
    u32 mlen = build_min_pdf(minbuf, 0);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "min pdf opens");
    st_check(page_count == 1, "min pdf 1 page");
    st_check(doc.xref_is_stream == 0, "min pdf table form");
    render_page(0);
    st_check(text_len == 6 && mem_eq(text_buf, "Hello\n", 6), "min pdf Tj extracts Hello");
    st_check(cur_stats.decoded_len == 32, "stats decoded_len 32");
    st_check(cur_stats.tj_ops == 0, "stats tj_ops 0 (Tj, not TJ)");
    st_check(cur_stats.skipped_ops == 0, "stats skipped_ops 0");
    pdf_page_reset();
    st_check(doc.arena_used == watermark, "arena reset restores watermark");
    render_page(0);
    st_check(text_len == 6 && mem_eq(text_buf, "Hello\n", 6), "re-extract after reset identical");
    /* P4: corrupt xref inputs are repaired by scanning "N G obj" */
    mlen = build_min_pdf(minbuf, 1);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P4 bad startxref repaired");
    st_check(doc.xref_repaired == 1, "P4 bad startxref xref_repaired");
    render_page(0);
    st_check(text_len == 6 && mem_eq(text_buf, "Hello\n", 6), "P4 bad startxref text Hello");
    mlen = build_min_pdf(minbuf, 2);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P4 bad xref offset repaired");
    st_check(doc.xref_repaired == 1, "P4 bad xref offset xref_repaired");
    render_page(0);
    st_check(text_len == 6 && mem_eq(text_buf, "Hello\n", 6), "P4 bad xref offset text Hello");
    mlen = build_min_pdf(minbuf, 3);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "garbage-flate opens (xref ok)");
    render_page(0);
    st_check(page_err == 1, "garbage FlateDecode fails at page_text");
    mlen = build_min_pdf(minbuf, 4);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "trunc-flate opens (xref ok)");
    render_page(0);
    st_check(page_err == 1, "truncated FlateDecode fails at page_text");
    /* P4: bad page placeholders (2-page doc) */
    mlen = build_2page_pdf(minbuf, 0, 0);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P4 2-page opens");
    st_check(page_count == 2, "P4 2-page count 2");
    render_page(0);
    st_check(text_len == 6 && mem_eq(text_buf, "Hello\n", 6), "P4 2-page p0 Hello");
    render_page(1);
    st_check(text_len == 6 && mem_eq(text_buf, "World\n", 6), "P4 2-page p1 World");
    mlen = build_2page_pdf(minbuf, 1, 0);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P4 bad page2 opens");
    st_check(page_count == 2, "P4 bad page2 count 2");
    render_page(0);
    st_check(text_len == 6 && mem_eq(text_buf, "Hello\n", 6), "P4 bad page2 p0 Hello");
    render_page(1);
    st_check(page_err == 1 && page_rc == PDF_ERR_PAGE, "P4 bad page2 p1 PDF_ERR_PAGE");
    mlen = build_2page_pdf(minbuf, 0, 1);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P4 bad flate p1 opens");
    render_page(0);
    st_check(text_len == 6 && mem_eq(text_buf, "Hello\n", 6), "P4 bad flate p1 p0 Hello");
    render_page(1);
    st_check(page_err == 1, "P4 bad flate p1 fails at page_text");
    /* P4: incremental update + broken /Prev */
    mlen = build_incr_pdf(minbuf, 0);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P4 incremental opens");
    st_check(doc.prev_broken == 0, "P4 incremental prev ok");
    render_page(0);
    st_check(text_len == 7 && mem_eq(text_buf, "Hello2\n", 7), "P4 incremental newest wins Hello2");
    mlen = build_incr_pdf(minbuf, 1);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P4 broken Prev opens");
    st_check(doc.prev_broken == 1, "P4 broken Prev prev_broken");
    st_check(doc.xref_repaired == 1, "P4 broken Prev xref_repaired");
    render_page(0);
    st_check(text_len == 7 && mem_eq(text_buf, "Hello2\n", 7), "P4 broken Prev newest wins Hello2");
    /* pure helpers */
    { static const u8 t[] = {'a', 0xEF, 0xBF, 0xBD, ' ', 'b', 0xEF, 0xBF, 0xBD};
      st_check(count_fffd(t, 9) == 2, "count_fffd 2"); }
    { static const u8 t[] = {'a', 'b', 0xC3, 0xA9, 'x'};
      st_check(utf8_chop(t, 5, 3) == 2, "utf8_chop backs off mid-sequence");
      st_check(utf8_chop(t, 5, 4) == 4, "utf8_chop keeps whole sequence"); }
    st_check(fit_size_from_len(80) == 11, "fit 80 chars -> 11");
    st_check(fit_size_from_len(40) == 16, "fit 40 chars -> 16");
    st_check(fit_size_from_len(200) == 6, "fit 200 chars -> 6");
    /* wrap + zoom + scroll on synthetic text */
    {
        u32 i = 0;
        for (int k = 0; k < 100; k++) text_buf[i++] = 'a';
        text_buf[i++] = '\n';
        const char *s2 = "short\n";
        while (*s2) text_buf[i++] = (u8)*s2++;
        text_len = i; text_buf[i] = 0;
        text_size = 16; line_h = 22;
        wrap_lines();
        st_check(d_n == 3, "wrap 100-char line -> 3 display lines");
        set_zoom(1);
        st_check(text_size == 16, "zoom 100% -> size 16");
        set_zoom(2);
        st_check(text_size == 24, "zoom 150% -> size 24");
        set_zoom(0);
        st_check(text_size == 8, "zoom fit -> size 8");
        scroll_top = 100; clamp_scroll();
        st_check(scroll_top == 0, "scroll clamps to 0 for short text");
    }
    /* page flip bounds on the 1-page doc */
    mlen = build_min_pdf(minbuf, 0);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "reopen min pdf for flip bounds");
    render_page(0);
    do_action(A_NEXT, 0);
    st_check(cur_page == 0, "next at last page stays");
    do_action(A_PREV, 0);
    st_check(cur_page == 0, "prev at page 0 stays");
    /* path typing through the real on_key path */
    path_focus = 1; path_len = 0; path_buf[0] = 0;
    on_key(KC_SLASH, 0); on_key(KC_A, 0); on_key(KC_DOT, 0);
    on_key(KC_P, 0); on_key(KC_D, 0); on_key(KC_F, 0);
    on_key(KC_BACKSPACE, 0);
    st_check(path_len == 5 && mem_eq(path_buf, "/a.pd", 5), "path typing /a.pd");
    /* shift produces uppercase (mods & 2, imgview pattern) */
    path_focus = 1; path_len = 0; path_buf[0] = 0;
    on_key(KC_B, 2); on_key(KC_1, 0);
    st_check(path_len == 2 && mem_eq(path_buf, "B1", 2), "shift typing B1");
    /* opening a missing file fails cleanly */
    st_check(open_doc("/NOPE.PDF") != 0 && doc_ok == 0, "missing file fails cleanly");
    /* P3: runs expose glyph positions (same twins as the host test) */
    mlen = build_min_pdf(minbuf, 0);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P3 reopen min pdf for runs");
    {
        pdf_run_t runs[8]; u32 nruns = 0;
        pdf_page_stats_t st2; u32 olen2 = 0;
        pdf_page_reset();
        int rrc = pdf_page_text_runs(&doc, 0, text_buf, TEXT_CAP, &olen2, &st2, runs, 8, &nruns, 0, 0, 0);
        st_check(rrc == PDF_OK, "P3 runs extract ok");
        st_check(nruns == 1, "P3 min pdf 1 run");
        st_check(nruns == 1 && runs[0].off == 0 && runs[0].len == 5, "P3 run off/len 0/5");
        st_check(nruns == 1 && runs[0].x == 0 && runs[0].y == 0 && runs[0].size == 12000, "P3 run x/y/size 0/0/12000");
    }
    mlen = build_min_pdf(minbuf, 5);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P3 Td pdf opens");
    {
        pdf_run_t runs[8]; u32 nruns = 0;
        pdf_page_stats_t st2; u32 olen2 = 0;
        pdf_page_reset();
        int rrc = pdf_page_text_runs(&doc, 0, text_buf, TEXT_CAP, &olen2, &st2, runs, 8, &nruns, 0, 0, 0);
        st_check(rrc == PDF_OK && olen2 == 3 && mem_eq(text_buf, "AB\n", 3), "P3 Td pdf extracts AB");
        st_check(nruns == 1, "P3 Td pdf 1 run");
        st_check(nruns == 1 && runs[0].x == 100000 && runs[0].y == 200000 && runs[0].size == 12000, "P3 Td run x/y/size 100000/200000/12000");
    }
    /* P5: Type0/CID + CJK (in-memory twins of the host test) */
    static const u8 CJK13[] = {0xE4, 0xB8, 0xAD, 0xE6, 0x96, 0x87, 0xE6, 0xB5, 0x8B, 0xE8, 0xAF, 0x95, '\n'};
    static const u8 CJKVERT[] = {0xE4, 0xB8, 0xAD, '\n', 0xE6, 0x96, 0x87, '\n', 0xE6, 0xB5, 0x8B, '\n', 0xE8, 0xAF, 0x95, '\n'};
    mlen = build_type0_pdf(minbuf, 0);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P5 Type0 pdf opens");
    st_check(page_count == 1, "P5 Type0 pdf 1 page");
    render_page(0);
    st_check(text_len == 13 && mem_eq(text_buf, CJK13, 13), "P5 Type0 extracts CJK");
    {
        pdf_run_t runs[8]; u32 nruns = 0;
        pdf_page_stats_t st2; u32 olen2 = 0;
        pdf_page_reset();
        int rrc = pdf_page_text_runs(&doc, 0, text_buf, TEXT_CAP, &olen2, &st2, runs, 8, &nruns, 0, 0, 0);
        st_check(rrc == PDF_OK && nruns == 4, "P5 Type0 4 per-glyph runs");
        st_check(nruns == 4 && runs[1].x == 124000 && runs[2].x == 136000 && runs[3].x == 160000,
                 "P5 Type0 /W run x 124000/136000/160000");
    }
    /* CJK search through the real run_search path (typed input is
       Latin-only, so the query is set programmatically here) */
    {
        static const u8 Q[] = {0xE4, 0xB8, 0xAD, 0xE6, 0x96, 0x87, 0};
        int i = 0; while (Q[i]) { query_buf[i] = (char)Q[i]; i++; }
        query_buf[i] = 0; query_len = i;
        run_search();
        st_check(hit_count == 1 && hit_stored == 1, "P5 CJK search count 1");
        st_check(hit_count == 1 && hit_page[0] == 0 && hit_off[0] == 0 && hit_x[0] == 100000
                 && hit_y[0] == 700000 && hit_size[0] == 24000, "P5 CJK search hit coords 100000/700000/24000");
        /* restore the search state run_search leaves behind */
        search_mode = 0; query_len = 0; query_buf[0] = 0;
        hit_count = 0; hit_stored = 0; hit_idx = -1; hit_show = 0;
    }
    mlen = build_type0_pdf(minbuf, 1);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P5 vertical pdf opens");
    render_page(0);
    st_check(text_len == 16 && mem_eq(text_buf, CJKVERT, 16), "P5 vertical one glyph per line");
    {
        pdf_run_t runs[8]; u32 nruns = 0;
        pdf_page_stats_t st2; u32 olen2 = 0;
        pdf_page_reset();
        int rrc = pdf_page_text_runs(&doc, 0, text_buf, TEXT_CAP, &olen2, &st2, runs, 8, &nruns, 0, 0, 0);
        st_check(rrc == PDF_OK && nruns == 4, "P5 vertical 4 per-glyph runs");
        st_check(nruns == 4 && runs[0].y == 700000 && runs[1].y == 676000 && runs[3].y == 628000,
                 "P5 vertical run y 700000/676000/628000");
    }
    mlen = build_type0_pdf(minbuf, 2);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P5 no-ToUnicode pdf opens");
    render_page(0);
    st_check(text_len == 13 && count_fffd(text_buf, text_len) == 4, "P5 no-ToUnicode 4 U+FFFD");
    mlen = build_type0_pdf(minbuf, 3);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P5 CIDFontType0 pdf opens");
    render_page(0);
    st_check(text_len == 13 && mem_eq(text_buf, CJK13, 13), "P5 CIDFontType0 extracts CJK");
    {
        pdf_run_t runs[8]; u32 nruns = 0;
        pdf_page_stats_t st2; u32 olen2 = 0;
        pdf_page_reset();
        int rrc = pdf_page_text_runs(&doc, 0, text_buf, TEXT_CAP, &olen2, &st2, runs, 8, &nruns, 0, 0, 0);
        st_check(rrc == PDF_OK && nruns == 4, "P5 CIDFontType0 4 per-glyph runs");
        st_check(nruns == 4 && runs[1].x == 124000 && runs[2].x == 136000 && runs[3].x == 160000,
                 "P5 CIDFontType0 indirect /W run x 124000/136000/160000");
    }
    /* P6: image XObjects (in-memory twins of the host test) */
    static const u8 P6EXP[] = {'H', 'i', '\n', '[', 0xE5, 0x9B, 0xBE, 0xE7, 0x89, 0x87,
                               ' ', '1', ':', ' ', '2', 'x', '2', ']', '\n'};
    mlen = build_p6_twin_pdf(minbuf, 0);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P6 twin pdf opens");
    st_check(page_count == 1, "P6 twin pdf 1 page");
    render_page(0);
    st_check(text_len == 19 && mem_eq(text_buf, P6EXP, 19), "P6 twin extracts Hi + marker");
    st_check(page_nimgs == 1, "P6 twin nimgs 1");
    st_check(page_nimgs == 1 && page_imgs[0].off == 3 && page_imgs[0].len == 15
             && page_imgs[0].x == 100000 && page_imgs[0].y == 400000
             && page_imgs[0].w == 200000 && page_imgs[0].h == 150000
             && page_imgs[0].wpx == 2 && page_imgs[0].hpx == 2
             && page_imgs[0].cs == PDF_IMG_CS_GRAY && page_imgs[0].status == PDF_IMG_OK
             && page_imgs[0].rgb != 0, "P6 twin record off/len/rect/2x2/gray/ok");
    st_check(page_nimgs == 1 && page_imgs[0].rgb
             && page_imgs[0].rgb[0] == 0 && page_imgs[0].rgb[3] == 85
             && page_imgs[0].rgb[6] == 170 && page_imgs[0].rgb[9] == 255,
             "P6 twin gray pixels 0/85/170/255");
    st_check(d_n == 13, "P6 twin layout 2 text + 11 image rows");
    {
        int imgrows = 0, bad = 0;
        for (int i = 0; i < d_n; i++) {
            if (d_img[i] == 1) { imgrows++; if (d_imgidx[i] != 0) bad++; }
        }
        st_check(imgrows == 11 && bad == 0, "P6 twin image rows 11, all idx 0");
        st_check(d_img[1] == 2 && d_imgidx[1] == 0, "P6 twin caption line kind 2 idx 0");
    }
    mlen = build_p6_twin_pdf(minbuf, 1);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P6 CMYK pdf opens");
    render_page(0);
    st_check(text_len == 19 && mem_eq(text_buf, P6EXP, 19), "P6 CMYK marker still inserted");
    st_check(page_nimgs == 1, "P6 CMYK nimgs 1");
    st_check(page_nimgs == 1 && page_imgs[0].cs == PDF_IMG_CS_CMYK
             && page_imgs[0].status == PDF_IMG_OK && page_imgs[0].rgb != 0,
             "s93 CMYK raw decodes, pixels present");
    st_check(page_nimgs == 1 && page_imgs[0].rgb
             && page_imgs[0].rgb[0] == 255 && page_imgs[0].rgb[1] == 255
             && page_imgs[0].rgb[2] == 255 && page_imgs[0].rgb[3] == 0
             && page_imgs[0].rgb[4] == 0 && page_imgs[0].rgb[5] == 255
             && page_imgs[0].rgb[6] == 255 && page_imgs[0].rgb[7] == 0
             && page_imgs[0].rgb[8] == 0 && page_imgs[0].rgb[9] == 255
             && page_imgs[0].rgb[10] == 255 && page_imgs[0].rgb[11] == 0,
             "s93 CMYK raw pixels white/blue/red/yellow");
    st_check(d_n == 13, "P6 CMYK layout 2 text + 11 placeholder rows");
    {
        static const u8 JPG_PROG[] = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10,
            'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0,
            0xFF, 0xC2, 0x00, 0x11, 8, 0, 60, 0, 80, 3, 1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1};
        static const u8 JPG_BASE[] = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10,
            'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0,
            0xFF, 0xC0, 0x00, 0x11, 8, 0, 60, 0, 80, 3, 1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1};
        st_check(pdf_jpeg_dct_status(JPG_PROG, sizeof(JPG_PROG)) == PDF_IMG_OK,
                 "s93 dct status SOF2 -> progressive ok (0)");
        st_check(pdf_jpeg_dct_status(JPG_BASE, sizeof(JPG_BASE)) == PDF_IMG_OK,
                 "P6 dct status SOF0 -> baseline ok (0)");
    }
    for (int jm = 3; jm <= 4; jm++) {
        mlen = build_p6_twin_pdf(minbuf, jm);
        st_check(open_mem(minbuf, mlen) == PDF_OK,
                 jm == 3 ? "s93 progressive pdf opens" : "s93 CMYK jpeg pdf opens");
        render_page(0);
        st_check(page_nimgs == 1 && page_imgs[0].status == PDF_IMG_OK
                 && page_imgs[0].rgb != 0 && page_imgs[0].wpx == 24
                 && page_imgs[0].hpx == 16,
                 jm == 3 ? "s93 progressive JPEG decodes 24x16"
                         : "s93 CMYK JPEG decodes 24x16");
        /* quadrant centers: (6,4) red, (18,4) green, (6,12) blue, (18,12) yellow */
        const u8 *im = page_nimgs == 1 ? page_imgs[0].rgb : 0;
        st_check(im && im[(4 * 24 + 6) * 3] > 200 && im[(4 * 24 + 6) * 3 + 1] < 80
                 && im[(4 * 24 + 18) * 3 + 1] > 140 && im[(4 * 24 + 18) * 3] < 80
                 && im[(12 * 24 + 6) * 3 + 2] > 200 && im[(12 * 24 + 6) * 3] < 80
                 && im[(12 * 24 + 18) * 3] > 200 && im[(12 * 24 + 18) * 3 + 1] > 160,
                 jm == 3 ? "s93 progressive quadrant pixels"
                         : "s93 CMYK jpeg quadrant pixels");
    }
    mlen = build_p6_twin_pdf(minbuf, 2);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P6 unknown Do pdf opens");
    render_page(0);
    st_check(text_len == 3 && mem_eq(text_buf, "Hi\n", 3), "P6 unknown Do no marker, text Hi only");
    st_check(page_nimgs == 0, "P6 unknown Do nimgs 0");
    st_check(cur_stats.skipped_ops >= 1, "P6 unknown Do counted skipped");
    /* search over a buffer */
    {
        static const u8 t[] = "foo bar foo\nfoo";
        u32 f = 0;
        st_check(find_in_buf(t, 15, "foo", 3, 0, &f) && f == 0, "P3 find foo @0");
        st_check(find_in_buf(t, 15, "foo", 3, 1, &f) && f == 8, "P3 find foo @8");
        st_check(find_in_buf(t, 15, "foo", 3, 9, &f) && f == 12, "P3 find foo @12");
        st_check(!find_in_buf(t, 15, "foo", 3, 13, &f), "P3 find foo past end none");
        st_check(!find_in_buf(t, 15, "zzz", 3, 0, &f), "P3 find missing none");
    }
    /* hit -> display line mapping */
    {
        const char *s3 = "aaa bbb ccc";
        u32 i = 0; while (s3[i]) { text_buf[i] = (u8)s3[i]; i++; }
        text_len = i; text_buf[i] = 0;
        text_size = 16; line_h = 22;
        wrap_lines();
        st_check(d_n == 1, "P3 wrap single line for hit map");
        st_check(est_width(text_buf, 4, 16) == 40, "P3 est width aaa+space 40");
        st_check(est_width(text_buf + 4, 3, 16) == 30, "P3 est width bbb 30");
    }
    /* goto bounds on the 1-page min doc */
    mlen = build_min_pdf(minbuf, 0);
    st_check(open_mem(minbuf, mlen) == PDF_OK, "P3 reopen for goto bounds");
    render_page(0);
    st_check(do_goto(0) != 0 && cur_page == 0, "P3 goto 0 rejected");
    st_check(do_goto(2) != 0 && cur_page == 0, "P3 goto 2 rejected");
    st_check(do_goto(1) == 0 && cur_page == 0, "P3 goto 1 ok");
    /* goto typing through the real on_key path (path_focus must be off:
       the earlier path-typing test leaves it set) */
    path_focus = 0;
    on_key(KC_G, 0);
    st_check(goto_mode == 1, "P3 g opens goto");
    on_key(KC_1, 0); on_key(KC_ENTER, 0);
    st_check(goto_mode == 0 && cur_page == 0, "P3 goto typing 1 lands page 0");
    on_key(KC_G, 0); on_key(KC_2, 0); on_key(KC_ENTER, 0);
    st_check(goto_mode == 0 && cur_page == 0, "P3 goto typing 2 rejected, stays");
    /* search typing + run on the min doc ("Hello\n") */
    on_key(KC_SLASH, 0);
    st_check(search_mode == 1, "P3 slash opens search");
    on_key(KC_H, 2); on_key(KC_E, 0); on_key(KC_L, 0); on_key(KC_L, 0); on_key(KC_O, 0);
    on_key(KC_ENTER, 0);
    st_check(hit_count == 1 && hit_stored == 1, "P3 search Hello count 1");
    st_check(hit_count == 1 && hit_page[0] == 0 && hit_off[0] == 0 && hit_x[0] == 0 && hit_y[0] == 0 && hit_size[0] == 12000, "P3 search Hello hit coords 0/0/12000");
    st_check(hit_show == 1 && hit_line == 0 && hit_px == 12 && hit_pw == 50, "P3 hit rect line 0 x 12 w 50");
    on_key(KC_SLASH, 0);
    on_key(KC_Z, 0); on_key(KC_Z, 0); on_key(KC_Z, 0);
    on_key(KC_ENTER, 0);
    st_check(hit_count == 0 && hit_idx == -1, "P3 search zzz count 0");
    on_key(KC_ESC, 0);
    st_check(search_mode == 0 && hit_count == 0, "P3 esc clears search");
    /* restore startup state (self-test must not leak into the UI) */
    doc_ok = 0; page_count = 0; cur_page = 0;
    text_len = 0; d_n = 0; page_err = 0; page_rc = 0; page_nimgs = 0;
    zoom_mode = 0; text_size = 16; line_h = 22; scroll_top = 0;
    goto_mode = 0; goto_len = 0; search_mode = 0; query_len = 0;
    hit_count = 0; hit_stored = 0; hit_idx = -1; hit_show = 0;
    open_err_rc = 0; open_repaired = 0; open_prev_broken = 0; g_path[0] = 0;
    { int i = 0; const char *d = "/A.PDF"; while (d[i]) { path_buf[i] = d[i]; i++; } path_buf[i] = 0; path_len = i; }
    path_focus = 0;
    if (st_pass == st_total) puts1("PDF-SELFTEST PASS ");
    else puts1("PDF-SELFTEST FAIL ");
    sdec(nb, (u32)st_pass); puts1(nb); puts1("/");
    sdec(nb, (u32)st_total); puts1(nb); puts1("\n");
}

#ifndef HOST_TEST
void _start(void) {
    puts1("PDFVIEW start\n");
    if (arena_init() != 0) { puts1("PDFVIEW noarena\n"); sc1(0, 1); for (;;) { } }
    selftest();
    sys_uname(); sys_sysinfo(); sys_api();
    print_runtime();
    /* gui_open's h is the TOTAL window height incl. the 24px title bar
       (desktop.c: click-space origin is win y + 24); the 552-tall
       canvas needs h = WH + 24, or the bottom rows -- buttons and path
       line -- are clipped and clicks there land outside the window. */
    int win = gui_open("PDF Viewer", 200, 80, WW, WH + 24);
    if (win < 0) { puts1("PDFVIEW nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("PDFVIEW canvas fail\n");
    puts1("PDFVIEW-OK window open\n");
    /* auto-open the sample if present; empty state otherwise */
    open_doc("/A.PDF");
    draw_all();
    u32 ev[4];
    for (;;) {
        int r = evwait(win, ev, 10);
        if (r < 0 || r == 5) break;
        int acted = 0;
        if (r == 4 && (ev[3] & 1)) {
            int kind, param;
            if (hit((int)ev[1], (int)ev[2], &kind, &param)) { do_action(kind, param); acted = 1; }
        } else if (r == 3 && ev[1] == 1) {
            on_key(ev[3], ev[2]);
            acted = 1;
        }
        /* Layered drawing: expose repaints ONLY the text layer, never
           canvas_show (render_all would re-arm expose and loop). */
        if (acted) draw_all();
        else if (r == 1) draw_text();
    }
    gui_close(win);
    puts1("PDFVIEW closed\n");
    sc1(0, 0);
    for (;;) { }
}
#endif

#ifdef HOST_TEST
int main(void) {
    if (arena_init() != 0) { __builtin_printf("no arena\n"); return 1; }
    selftest();
    __builtin_printf("%s", host_out);
    return st_pass == st_total ? 0 : 1;
}
#endif
