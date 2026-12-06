/* imgview: Alex OS native image viewer (B-3). Freestanding GUI app on the
   native int 0x80 syscalls (calc/clock2 pattern). PNG / GIF / JPEG
   (baseline) via a userland port of the kernel browser decoder
   (src/img.c, see imgdec.inc); BMP is not decoded. Features: directory
   list, open by click or typed path, prev/next, zoom (fit + fixed
   levels), 90-degree rotation, all in pure integer math (nearest
   neighbour, fixed point; no SSE2, no double, no float return).
   File I/O uses native syscalls 4 open / 5 read / 6 close / 12 stat /
   23 getdents / 24 lseek. Startup runs a self-test through the real
   decode + scale + rotate paths and prints IMG-SELFTEST on serial. */
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned char u8;
typedef unsigned short u16;
typedef long i64;
typedef _Bool bool;
#define true 1
#define false 0

#ifdef HOST_TEST
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static char host_out[8192];
static int host_out_n;
static i64 sc1(u64 n, u64 a) { (void)n; (void)a; return 0; }
static i64 sc2(u64 n, u64 a, u64 b) { (void)n; (void)a; (void)b; return 0; }
static i64 sc3(u64 n, u64 a, u64 b, u64 c) {
    if (n == 1) { const char *s = (const char *)b; while (*s && host_out_n < 8000) host_out[host_out_n++] = *s++; host_out[host_out_n] = 0; }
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
static int str_eq(const char *a, const char *b) {
    for (int i = 0;; i++) { if (a[i] != b[i]) return 0; if (!a[i]) return 1; }
}
static int str_cmp(const char *a, const char *b) {
    for (int i = 0;; i++) {
        unsigned char x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (x != y) return (int)x - (int)y;
        if (!x) return 0;
    }
}
static void str_cpy(char *d, const char *s, int cap) {
    int i = 0; while (s[i] && i < cap - 1) { d[i] = s[i]; i++; } d[i] = 0;
}
static int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

/* ---- decode arena: one mmap'd block, bump allocator, reset per load ---- */
#define ARENA_LEN (24u * 1024u * 1024u)
#define MAX_PIXELS 2000000u
#define MAX_FILE (4u * 1024u * 1024u)
static u8 *arena;
static u32 arena_pos;
static void *arena_alloc(u32 n) {
    u32 a = (arena_pos + 7u) & ~7u;
    if (!arena || a + n > ARENA_LEN) return 0;
    arena_pos = a + n;
    return arena + a;
}
static void arena_reset(void) { arena_pos = 0; }
static int arena_init(void) {
#ifdef HOST_TEST
    arena = (u8 *)malloc(ARENA_LEN);
    if (!arena) return -1;
    arena_pos = 0;
    return 0;
#else
    i64 va = sc3(46, 0, (u64)ARENA_LEN, 3);
    if (va < 0) return -1;
    arena = (u8 *)va;
    arena_pos = 0;
    return 0;
#endif
}
#define IMALLOC arena_alloc
#define IFREE(x) ((void)(x))
#define IMEMSET mem_set
#define IMEMCPY mem_cpy

/* img_t + decoder declarations (definitions live in imgdec.inc) */
typedef struct { int w, h; u32 *px; } img_t;
bool img_decode(const u8 *data, u32 len, img_t *out);
void img_release(img_t *im);
#include "imgdec.inc"
#include "imgvec.inc"

/* ---- file I/O (native syscalls) ---- */
static int file_open(const char *path) { return (int)sc3(4, 0, (u64)path, 0); }
static int file_close(int fd) { return (int)sc1(6, (u64)fd); }
static int file_read(int fd, u8 *buf, int len) { return (int)sc3(5, (u64)fd, (u64)buf, (u64)len); }
static int file_stat_size(const char *path) {
    /* case 12 out is 3 x u64 (size, is_dir, mode); 0 on success */
    struct { u64 size; u64 is_dir; u64 mode; } st;
    mem_set(&st, 0, sizeof(st));
    if (sc3(12, 0, (u64)path, (u64)&st) != 0) return -1;
    return (int)st.size;
}
/* read whole file into arena; returns bytes or -1 */
static int load_file_bytes(const char *path, u8 **out) {
    int sz = file_stat_size(path);
    if (sz < 0 || sz > (int)MAX_FILE) return -1;
    int fd = file_open(path);
    if (fd < 0) return -1;
    u8 *buf = (u8 *)arena_alloc((u32)sz + 16u);
    if (!buf) { file_close(fd); return -1; }
    int got = 0;
    while (got < sz) {
        int r = file_read(fd, buf + got, sz - got);
        if (r <= 0) break;
        got += r;
    }
    file_close(fd);
    if (got != sz) return -1;
    *out = buf;
    return got;
}
static int is_image_name(const char *n) {
    int L = slen(n);
    if (L < 5) return 0;
    const char *e = n + L - 4;
    if (e[0] == '.') {
        char a = lower(e[1]), b = lower(e[2]), c = lower(e[3]);
        if (a == 'p' && b == 'n' && c == 'g') return 1;
        if (a == 'j' && b == 'p' && c == 'g') return 1;
        if (a == 'g' && b == 'i' && c == 'f') return 1;
    }
    if (L >= 6 && n[L - 5] == '.') {
        char a = lower(n[L - 4]), b = lower(n[L - 3]), c = lower(n[L - 2]), d = lower(n[L - 1]);
        if (a == 'j' && b == 'p' && c == 'e' && d == 'g') return 1;
    }
    return 0;
}

/* ---- GUI (clock2 pattern) ---- */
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

#define WW 640
#define WH 480
#define TOP_H 30
#define IA_Y 34
#define IA_H 404
#define BAR_Y 446
#define BAR_H 30
#define BG 0x1a222c
#define BTN 0x2b3644
#define BTN_ON 0x1f7a4d
#define TXT 0xffffff
#define DIM 0x9fb6c2
static u32 band[WW * 16];
static int gwin;
static void fill_rect(int x, int y, int w, int h, u32 color) {
    if (w <= 0 || h <= 0) return;
    for (int yy = 0; yy < h; yy += 16) {
        int bh = h - yy > 16 ? 16 : h - yy;
        for (int i = 0; i < w * bh; i++) band[i] = color;
        canvas_write(gwin, x, y + yy, w, bh, band);
    }
}
static int text_w(const char *s, int size) { return slen(s) * (size * 3 / 5 + 1); }
static void text_c(int x, int y, int w, int size, u32 color, const char *s) {
    int tw = text_w(s, size);
    text2(gwin, x + (w - tw) / 2, y, size, color, s);
}
/* ---- viewer state ---- */
#define MAX_LIST 64
#define DIR_PATH "/PICS"
static char dir_path[128] = DIR_PATH;
static char list_names[MAX_LIST][64];
static int list_n;
static int cur_idx = -1;          /* index into list_names, -1 = none */
static img_t cur_img;
static char cur_name[64];
static int mode_list = 1;         /* 1 = list view, 0 = image view */
static int img_ok;
static char err_msg[96];
static int rot;                   /* 0..3 quarter turns clockwise */
static int fit_mode = 1;          /* 1 = fit to area */
static int zoom_idx = 3;          /* into zoom_lv[] when !fit_mode */
/* per-mille, like everything cur_scale()/map_src() consume (fit path
   returns 1000 = 100%). Percent here made zoom draw at 1/10 scale:
   Zoom+ set scale 150, draw did dw = 320*150/1000 = 48 (smoke run 6). */
static const int zoom_lv[8] = { 250, 500, 750, 1000, 1500, 2000, 3000, 4000 };
static char path_buf[112];
static int path_n;
static int path_focus;            /* typing goes to the path field */

static void note(const char *s) { puts1(s); }

/* effective (rotated) dimensions */
static void eff_dims(int *ew, int *eh) {
    if (rot & 1) { *ew = cur_img.h; *eh = cur_img.w; }
    else { *ew = cur_img.w; *eh = cur_img.h; }
}
/* current scale in per-mille */
static int cur_scale(void) {
    if (!img_ok) return 1000;
    if (fit_mode) {
        int ew, eh; eff_dims(&ew, &eh);
        if (!ew || !eh) return 1000;
        int a = WW * 1000 / ew, b = IA_H * 1000 / eh;
        int s = a < b ? a : b;
        return s > 1000 ? 1000 : s;   /* fit never upscales beyond 100% */
    }
    return zoom_lv[zoom_idx];
}
/* map a destination pixel (dx,dy within the drawn rect of size dw x dh)
   back to source coords in the decoded image (rotation aware) */
static void map_src(int dx, int dy, int dw, int dh, int scale, int *sx, int *sy) {
    int ox = (dx * 1000) / scale, oy = (dy * 1000) / scale;   /* effective coords */
    int ew, eh; eff_dims(&ew, &eh);
    if (ox >= ew) ox = ew - 1;
    if (oy >= eh) oy = eh - 1;
    (void)dw; (void)dh;
    int w = cur_img.w, h = cur_img.h;
    switch (rot & 3) {
        case 0: *sx = ox; *sy = oy; break;
        case 1: *sx = oy; *sy = h - 1 - ox; break;   /* 90 CW */
        case 2: *sx = w - 1 - ox; *sy = h - 1 - oy; break;
        case 3: *sx = w - 1 - oy; *sy = ox; break;   /* 90 CCW */
    }
}

static int build_list(void) {
    list_n = 0;
    cur_idx = -1;
    for (int i = 0; i < 512; i++) {
        struct { char name[64]; u64 size; u64 is_dir; } out;
        mem_set(&out, 0, sizeof(out));
        if (sc3(23, (u64)i, (u64)dir_path, (u64)&out) != 0) break;
        if (out.is_dir) continue;
        if (!is_image_name(out.name)) continue;
        if (list_n >= MAX_LIST) break;
        str_cpy(list_names[list_n], out.name, 64);
        list_n++;
    }
    /* insertion sort by name */
    for (int i = 1; i < list_n; i++) {
        char t[64]; str_cpy(t, list_names[i], 64);
        int j = i - 1;
        while (j >= 0 && str_cmp(list_names[j], t) > 0) { str_cpy(list_names[j + 1], list_names[j], 64); j--; }
        str_cpy(list_names[j + 1], t, 64);
    }
    char b[64]; int n = 0;
    const char *p = "IMG-LIST "; while (*p) b[n++] = *p++;
    b[n++] = (char)('0' + (list_n / 10) % 10); b[n++] = (char)('0' + list_n % 10);
    b[n++] = ' '; const char *q = dir_path; while (*q) b[n++] = *q++;
    b[n++] = '\n'; b[n] = 0;
    note(b);
    return list_n;
}

static int open_image_path(const char *path) {
    arena_reset();
    u8 *data = 0;
    int len = load_file_bytes(path, &data);
    if (len < 0) {
        img_ok = 0;
        str_cpy(err_msg, "cannot read file", 96);
        char b[160]; int n = 0;
        const char *p = "IMG-ERR read "; while (*p) b[n++] = *p++;
        const char *q = path; while (*q && n < 140) b[n++] = *q++;
        b[n++] = '\n'; b[n] = 0; note(b);
        return -1;
    }
    img_t im; mem_set(&im, 0, sizeof(im));
    if (!img_decode(data, (u32)len, &im) || !im.px || im.w <= 0 || im.h <= 0 ||
        (u32)im.w * (u32)im.h > MAX_PIXELS) {
        img_ok = 0;
        str_cpy(err_msg, "decode failed (not PNG/GIF/JPEG?)", 96);
        note("IMG-ERR decode\n");
        return -1;
    }
    mem_cpy(&cur_img, &im, sizeof(im));
    const char *base = path;
    for (const char *c = path; *c; c++) if (*c == '/') base = c + 1;
    str_cpy(cur_name, base, 64);
    /* keep prev/next anchored when the file is a list entry */
    cur_idx = -1;
    for (int i = 0; i < list_n; i++)
        if (str_eq(list_names[i], base)) { cur_idx = i; break; }
    img_ok = 1; err_msg[0] = 0;
    rot = 0; fit_mode = 1; zoom_idx = 3;
    mode_list = 0;
    char b[160]; int n = 0;
    const char *p = "IMG-OPEN "; while (*p) b[n++] = *p++;
    const char *q = cur_name; while (*q && n < 100) b[n++] = *q++;
    b[n++] = ' ';
    /* append WxH */
    {
        char t[16]; int tn = 0; int v = cur_img.w;
        char r[8]; int rn = 0;
        if (!v) r[rn++] = '0';
        while (v) { r[rn++] = (char)('0' + v % 10); v /= 10; }
        while (rn) t[tn++] = r[--rn];
        t[tn++] = 'x'; v = cur_img.h; rn = 0;
        if (!v) r[rn++] = '0';
        while (v) { r[rn++] = (char)('0' + v % 10); v /= 10; }
        while (rn) t[tn++] = r[--rn];
        t[tn] = 0;
        for (int i = 0; t[i] && n < 140; i++) b[n++] = t[i];
    }
    b[n++] = '\n'; b[n] = 0; note(b);
    return 0;
}

static int open_index(int idx) {
    if (idx < 0 || idx >= list_n) return -1;
    char path[192];
    str_cpy(path, dir_path, 192);
    int n = slen(path);
    if (n && path[n - 1] != '/') { path[n++] = '/'; path[n] = 0; }
    str_cpy(path + n, list_names[idx], 192 - n);
    cur_idx = idx;
    return open_image_path(path);
}
static void step_image(int d) {
    if (list_n <= 0) return;
    int n = cur_idx < 0 ? 0 : (cur_idx + d + list_n) % list_n;
    open_index(n);
}
static void zoom_step(int d) {
    if (!img_ok) return;
    fit_mode = 0;
    int cur = cur_scale();
    if (d > 0) {
        int t = 7;
        for (int i = 0; i < 8; i++) if (zoom_lv[i] > cur) { t = i; break; }
        zoom_idx = t;
    } else {
        int t = 0;
        for (int i = 7; i >= 0; i--) if (zoom_lv[i] < cur) { t = i; break; }
        zoom_idx = t;
    }
}

/* ---- drawing ---- */
static void draw_topbar_rects(void) {
    fill_rect(0, 0, WW, TOP_H, 0x232c38);
}
static void draw_topbar_text(void) {
    char b[128]; int n = 0;
    if (mode_list) {
        const char *p = "Pictures  "; while (*p) b[n++] = *p++;
        const char *q = dir_path; while (*q) b[n++] = *q++;
    } else if (img_ok) {
        const char *q = cur_name; while (*q) b[n++] = *q++;
        b[n++] = ' ';
        /* WxH */
        {
            char t[16]; int tn = 0; int v = cur_img.w;
            char r[8]; int rn = 0;
            if (!v) r[rn++] = '0';
            while (v) { r[rn++] = (char)('0' + v % 10); v /= 10; }
            while (rn) t[tn++] = r[--rn];
            t[tn++] = 'x'; v = cur_img.h; rn = 0;
            if (!v) r[rn++] = '0';
            while (v) { r[rn++] = (char)('0' + v % 10); v /= 10; }
            while (rn) t[tn++] = r[--rn];
            t[tn] = 0;
            for (int i = 0; t[i]; i++) b[n++] = t[i];
        }
        b[n++] = ' ';
        if (fit_mode) { const char *p = "fit"; while (*p) b[n++] = *p++; }
        else {
            char t[8]; int tn = 0; int v = zoom_lv[zoom_idx] / 10; /* % */
            char r[8]; int rn = 0;
            if (!v) r[rn++] = '0';
            while (v) { r[rn++] = (char)('0' + v % 10); v /= 10; }
            while (rn) t[tn++] = r[--rn];
            t[tn++] = '%'; t[tn] = 0;
            for (int i = 0; t[i]; i++) b[n++] = t[i];
        }
        if (rot) { int dg = rot * 90; b[n++] = ' '; b[n++] = 'R'; b[n++] = (char)('0' + dg / 100); b[n++] = (char)('0' + (dg / 10) % 10); b[n++] = (char)('0' + dg % 10); }
    } else {
        const char *p = "Image Viewer"; while (*p) b[n++] = *p++;
    }
    b[n] = 0;
    text2(gwin, 10, 7, 16, TXT, b);
}

static void draw_list_rects(void) {
    fill_rect(0, IA_Y, WW, IA_H, BG);
    for (int i = 0; i < list_n && i < 15; i++) {
        int y = IA_Y + 8 + i * 26;
        if (i == cur_idx) fill_rect(8, y - 2, WW - 16, 24, BTN_ON);
    }
    /* path input line */
    fill_rect(0, BAR_Y, WW, BAR_H, 0x232c38);
}
static void draw_list_text(void) {
    if (!list_n) {
        text_c(0, IA_Y + 20, WW, 16, DIM, "no images in this folder");
        text_c(0, IA_Y + 48, WW, 16, DIM, "type a path below and press Enter");
    }
    for (int i = 0; i < list_n && i < 15; i++) {
        int y = IA_Y + 8 + i * 26;
        char row[80]; int n = 0;
        const char *q = list_names[i]; while (*q) row[n++] = *q++;
        row[n] = 0;
        text2(gwin, 16, y, 16, TXT, row);
    }
    /* path input line */
    char b[128]; int n = 0;
    const char *p = "Path: "; while (*p) b[n++] = *p++;
    for (int i = 0; i < path_n; i++) b[n++] = path_buf[i];
    if (path_focus) b[n++] = '_';
    b[n] = 0;
    text2(gwin, 10, BAR_Y + 7, 16, path_focus ? TXT : DIM, b);
}

static void draw_image_rects(void) {
    fill_rect(0, IA_Y, WW, IA_H, BG);
    if (!img_ok) return;
    int ew, eh; eff_dims(&ew, &eh);
    int scale = cur_scale();
    int dw = ew * scale / 1000, dh = eh * scale / 1000;
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    int ox = (WW - dw) / 2, oy = IA_Y + (IA_H - dh) / 2;
    if (oy < IA_Y) oy = IA_Y;
    /* visible dest-x range, clipped to the window (dw may exceed WW) */
    int dx0 = ox < 0 ? -ox : 0;
    int dx1 = dw; if (ox + dx1 > WW) dx1 = WW - ox;
    int vw = dx1 - dx0;
    if (vw <= 0) return;
    int oxv = ox + dx0;
    /* render in 16-row bands, one canvas_write per band (a per-row
       write costs a syscall each; 240-480 rows made a full redraw slow
       enough to tear and to starve the 16-entry event ring) */
    for (int by = 0; by < dh; by += 16) {
        int bh = dh - by > 16 ? 16 : dh - by;
        int dy0 = oy + by;
        if (dy0 >= IA_Y + IA_H) break;
        if (dy0 + bh > IA_Y + IA_H) bh = IA_Y + IA_H - dy0;
        if (dy0 < IA_Y) continue;
        for (int r = 0; r < bh; r++) {
            int dy = by + r;
            for (int i = 0; i < vw; i++) {
                int dx = dx0 + i;
                int sx, sy;
                map_src(dx, dy, dw, dh, scale, &sx, &sy);
                u32 p = cur_img.px[sy * cur_img.w + sx];
                u32 a = (p >> 24) & 0xff;
                u32 R = (p >> 16) & 0xff, G = (p >> 8) & 0xff, B = p & 0xff;
                if (a < 255) {
                    u32 br = (BG >> 16) & 0xff, bg = (BG >> 8) & 0xff, bb = BG & 0xff;
                    R = (R * a + br * (255 - a)) / 255;
                    G = (G * a + bg * (255 - a)) / 255;
                    B = (B * a + bb * (255 - a)) / 255;
                }
                band[r * vw + i] = 0xff000000u | (R << 16) | (G << 8) | B;
            }
        }
        canvas_write(gwin, oxv, dy0, vw, bh, band);
    }
}
static void draw_image_text(void) {
    if (!img_ok) {
        text_c(0, IA_Y + 20, WW, 16, 0xff6b6b, err_msg[0] ? err_msg : "no image");
        text_c(0, IA_Y + 48, WW, 16, DIM, "press L for the list, or type a path");
    }
}

static const char *bar_labels[7] = { "Prev", "Next", "Zoom-", "Zoom+", "Fit", "Rot", "List" };
static void draw_bar_rects(void) {
    fill_rect(0, BAR_Y, WW, BAR_H, 0x232c38);
    for (int i = 0; i < 7; i++) {
        int x = 8 + i * 90;
        fill_rect(x, BAR_Y + 2, 82, 26, BTN);
    }
}
static void draw_bar_text(void) {
    for (int i = 0; i < 7; i++) {
        int x = 8 + i * 90;
        text_c(x, BAR_Y + 8, 82, 16, TXT, bar_labels[i]);
    }
}

static void draw_rects(void) {
    draw_topbar_rects();
    if (mode_list) draw_list_rects();
    else { draw_image_rects(); draw_bar_rects(); }
}
static void draw_text(void) {
    draw_topbar_text();
    if (mode_list) draw_list_text();
    else { draw_image_text(); draw_bar_text(); }
}
static void draw_all(void) {
    draw_rects();
    canvas_show(gwin);
    draw_text();
}

/* ---- actions (shared by mouse + keyboard, like clock2 do_action) ---- */
enum {
    A_NONE = 0, A_OPEN_IDX, A_PREV, A_NEXT, A_ZOOM_IN, A_ZOOM_OUT,
    A_FIT, A_ROT, A_LIST, A_PATH_ENTER, A_PATH_BACKSPACE, A_PATH_CHAR
};
static void do_action(int kind, int param) {
    switch (kind) {
        case A_OPEN_IDX: open_index(param); break;
        case A_PREV: step_image(-1); break;
        case A_NEXT: step_image(1); break;
        case A_ZOOM_IN: zoom_step(1); break;
        case A_ZOOM_OUT: zoom_step(-1); break;
        case A_FIT: fit_mode = 1; break;
        case A_ROT: if (img_ok) rot = (rot + 1) & 3; break;
        case A_LIST:
            mode_list = 1;
            note("IMG-VIEW list\n");
            if (list_n == 0) build_list();
            break;
        case A_PATH_ENTER:
            if (path_n > 0) {
                path_buf[path_n] = 0;
                open_image_path(path_buf);
                /* single-shot field: clear so the next typed path
                   starts clean (run 6: a failed path lingered and the
                   next typing appended to it). */
                path_n = 0; path_buf[0] = 0;
            }
            break;
        case A_PATH_BACKSPACE:
            if (path_n > 0) { path_n--; path_buf[path_n] = 0; }
            break;
        case A_PATH_CHAR:
            if (path_n < 110) { path_buf[path_n++] = (char)param; path_buf[path_n] = 0; }
            break;
        default: break;
    }
}

static int hit(int mx, int my, int *kind, int *param) {
    if (mode_list) {
        if (my >= IA_Y + 8 && my < IA_Y + 8 + 15 * 26) {
            int i = (my - (IA_Y + 8)) / 26;
            if (i >= 0 && i < list_n) { *kind = A_OPEN_IDX; *param = i; return 1; }
        }
        if (my >= BAR_Y && my < BAR_Y + BAR_H) { path_focus = 1; return 0; }
        return 0;
    }
    if (my >= BAR_Y + 2 && my < BAR_Y + 28) {
        for (int i = 0; i < 7; i++) {
            int x = 8 + i * 90;
            if (mx >= x && mx < x + 82) {
                static const int kinds[7] = { A_PREV, A_NEXT, A_ZOOM_OUT, A_ZOOM_IN, A_FIT, A_ROT, A_LIST };
                *kind = kinds[i]; *param = 0; return 1;
            }
        }
    }
    return 0;
}

/* keycode.h enum values (user code carries no kernel headers) */
#define KC_A 1
#define KC_F 6
#define KC_L 12
#define KC_O 15
#define KC_R 18
#define KC_1 27
#define KC_0 36
#define KC_ENTER 37
#define KC_ESC 38
#define KC_BACKSPACE 39
#define KC_SPACE 41
#define KC_MINUS 42
#define KC_EQUAL 43
#define KC_DOT 51
#define KC_SLASH 52
#define KC_RIGHT 66
#define KC_LEFT 67
static void on_key(u32 code, u32 mods) {
    if (mode_list) {
        if (code == KC_ENTER) { do_action(A_PATH_ENTER, 0); return; }
        if (code == KC_BACKSPACE) { do_action(A_PATH_BACKSPACE, 0); return; }
        if (code == KC_ESC) return; /* window close box quits */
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
    /* image view */
    if (code == KC_LEFT) { do_action(A_PREV, 0); return; }
    if (code == KC_RIGHT) { do_action(A_NEXT, 0); return; }
    if (code == KC_EQUAL) { do_action(A_ZOOM_IN, 0); return; }
    if (code == KC_MINUS) { do_action(A_ZOOM_OUT, 0); return; }
    if (code == KC_F) { do_action(A_FIT, 0); return; }
    if (code == KC_R) { do_action(A_ROT, 0); return; }
    if (code == KC_L) { do_action(A_LIST, 0); return; }
    if (code == KC_ESC) { do_action(A_LIST, 0); return; }
}

/* ---- self-test: drives img_decode + map_src + do_action exactly like input ---- */
static int st_total, st_pass;
static void st_fail(const char *name) {
    char b[64]; int n = 0;
    const char *p = "IMG-SELFTEST FAIL "; while (*p) b[n++] = *p++;
    while (*name) b[n++] = *name++;
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}
static void st_ok(const char *name, int cond) {
    st_total++;
    if (cond) st_pass++;
    else st_fail(name);
}
static int px_eq(u32 p, u32 r, u32 g, u32 b) {
    return ((p >> 16) & 0xff) == r && ((p >> 8) & 0xff) == g && (p & 0xff) == b;
}
static int px_near(u32 p, u32 r, u32 g, u32 b, int tol) {
    int R = (int)((p >> 16) & 0xff) - (int)r;
    int G = (int)((p >> 8) & 0xff) - (int)g;
    int B = (int)(p & 0xff) - (int)b;
    if (R < 0) R = -R;
    if (G < 0) G = -G;
    if (B < 0) B = -B;
    return R <= tol && G <= tol && B <= tol;
}
static const u32 vec_exp[8][3] = {
    { 255, 0, 0 }, { 0, 255, 0 }, { 0, 0, 255 }, { 255, 255, 255 },
    { 0, 0, 0 }, { 255, 255, 0 }, { 255, 0, 255 }, { 0, 255, 255 }
};
/* PIL-decoded values for the 4x2 JPEG vector (chroma-smeared) */
static const u32 vec_jpg_exp[8][3] = {
    { 90, 93, 0 }, { 161, 164, 33 }, { 16, 15, 145 }, { 241, 240, 255 },
    { 13, 16, 0 }, { 239, 242, 111 }, { 89, 88, 218 }, { 165, 164, 255 }
};
static int check_vec(img_t *im, const u32 exp[8][3], int tol) {
    if (im->w != 4 || im->h != 2 || !im->px) return 0;
    for (int i = 0; i < 8; i++)
        if (!px_near(im->px[i], exp[i][0], exp[i][1], exp[i][2], tol)) return 0;
    return 1;
}
static void selftest(void) {
    st_total = 0; st_pass = 0;
    st_ok("arena", arena_init() == 0);
    /* decode the three embedded vectors */
    {
        img_t im; mem_set(&im, 0, sizeof(im));
        st_ok("png-decode", img_decode(vec_png, vec_png_len, &im) && check_vec(&im, vec_exp, 0));
        mem_set(&im, 0, sizeof(im));
        st_ok("gif-decode", img_decode(vec_gif, vec_gif_len, &im) && check_vec(&im, vec_exp, 0));
        mem_set(&im, 0, sizeof(im));
        st_ok("jpg-decode", img_decode(vec_jpg, vec_jpg_len, &im) && check_vec(&im, vec_jpg_exp, 4));
    }
    /* reject garbage */
    {
        img_t im; mem_set(&im, 0, sizeof(im));
        st_ok("dec-empty", !img_decode(0, 0, &im));
        st_ok("dec-short", !img_decode(vec_png, 4, &im));
        static const u8 bad[16] = { 'h', 'e', 'l', 'l', 'o', ',', ' ', 'n', 'o', 't', ' ', 'a', 'n', ' ', 'i', 'm' };
        st_ok("dec-bad", !img_decode(bad, 16, &im));
    }
    /* extension filter */
    st_ok("ext-png", is_image_name("a.png") == 1);
    st_ok("ext-JPG", is_image_name("A.JPG") == 1);
    st_ok("ext-jpeg", is_image_name("x.jpeg") == 1);
    st_ok("ext-gif", is_image_name("y.gif") == 1);
    st_ok("ext-txt", is_image_name("a.txt") == 0);
    st_ok("ext-bmp", is_image_name("a.bmp") == 0);
    st_ok("ext-short", is_image_name("png") == 0);
    /* scale + rotate mapping on the decoded PNG vector */
    {
        img_t im; mem_set(&im, 0, sizeof(im));
        img_decode(vec_png, vec_png_len, &im);
        mem_cpy(&cur_img, &im, sizeof(im));
        img_ok = 1; rot = 0; fit_mode = 0; zoom_idx = 3; /* 100% */
        int sx, sy;
        map_src(0, 0, 8, 4, 2000, &sx, &sy);
        st_ok("map-00", sx == 0 && sy == 0 && px_eq(cur_img.px[sy * 4 + sx], 255, 0, 0));
        map_src(2, 0, 8, 4, 2000, &sx, &sy);
        st_ok("map-2x", sx == 1 && sy == 0 && px_eq(cur_img.px[sy * 4 + sx], 0, 255, 0));
        map_src(0, 2, 8, 4, 2000, &sx, &sy);
        st_ok("map-2y", sx == 0 && sy == 1 && px_eq(cur_img.px[sy * 4 + sx], 0, 0, 0));
        rot = 1;
        { int ew, eh; eff_dims(&ew, &eh); st_ok("rot-dims", ew == 2 && eh == 4); }
        map_src(0, 0, 2, 4, 1000, &sx, &sy);
        st_ok("map-r90", sx == 0 && sy == 1 && px_eq(cur_img.px[sy * 4 + sx], 0, 0, 0));
        rot = 2;
        map_src(0, 0, 4, 2, 1000, &sx, &sy);
        st_ok("map-r180", sx == 3 && sy == 1 && px_eq(cur_img.px[sy * 4 + sx], 0, 255, 255));
        rot = 3;
        map_src(0, 0, 2, 4, 1000, &sx, &sy);
        st_ok("map-r270", sx == 3 && sy == 0 && px_eq(cur_img.px[sy * 4 + sx], 255, 255, 255));
        rot = 0;
    }
    /* zoom / fit through the real action path */
    do_action(A_FIT, 0);
    st_ok("fit-on", fit_mode == 1 && cur_scale() == 1000);
    zoom_step(1);
    st_ok("zoom-in", fit_mode == 0 && zoom_idx == 4); /* fit 100% -> 150% */
    zoom_step(-1);
    st_ok("zoom-out", zoom_idx == 3); /* 150% -> 100% */
    do_action(A_ROT, 0);
    st_ok("rot-1", rot == 1);
    do_action(A_ROT, 0); do_action(A_ROT, 0); do_action(A_ROT, 0);
    st_ok("rot-0", rot == 0);
    /* list action + path typing through the real key path */
    list_n = 1; str_cpy(list_names[0], "t1.png", 64);
    mode_list = 0;
    do_action(A_LIST, 0);
    st_ok("act-list", mode_list == 1);
    path_n = 0; path_buf[0] = 0;
    on_key(KC_SLASH, 0);
    on_key(KC_A + 15, 0); /* p */
    on_key(KC_A + 8, 0);  /* i */
    on_key(KC_A + 2, 0);  /* c */
    on_key(KC_A + 18, 0); /* s */
    on_key(KC_SLASH, 0);
    on_key(KC_A + 19, 0); /* t */
    on_key(KC_1, 0);
    on_key(KC_DOT, 0);
    on_key(KC_A + 15, 0); /* p */
    on_key(KC_A + 13, 0); /* n */
    on_key(KC_A + 6, 0);  /* g */
    st_ok("path-type", path_n == 12 && str_eq(path_buf, "/pics/t1.png"));
    on_key(KC_BACKSPACE, 0);
    st_ok("path-bs", path_n == 11 && str_eq(path_buf, "/pics/t1.pn"));
    /* Leave the app in its startup state: list view home, no image
       open, empty path field. The action-path tests above mutate the
       REAL state (zoom/rot/list/path); without this reset the first
       typed path would append to the selftest's "/pics/t1.pn"
       leftover (smoke run 6) and the viewer would start with a 4x2
       test vector as the "current" image. */
    img_ok = 0; mem_set(&cur_img, 0, sizeof(cur_img)); cur_name[0] = 0;
    rot = 0; fit_mode = 1; zoom_idx = 3; mode_list = 1;
    path_n = 0; path_buf[0] = 0;
    /* summary line, one write */
    char b[48]; int n = 0;
    const char *pre = "IMG-SELFTEST ";
    while (*pre) b[n++] = *pre++;
    const char *p2 = (st_pass == st_total) ? "PASS " : "FAIL ";
    while (*p2) b[n++] = *p2++;
    char t[8]; int tn = 0; int v = st_pass;
    if (!v) t[tn++] = '0';
    while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
    while (tn) b[n++] = t[--tn];
    b[n++] = '/';
    tn = 0; v = st_total;
    if (!v) t[tn++] = '0';
    while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
    while (tn) b[n++] = t[--tn];
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}

#ifndef HOST_TEST
void _start(void) {
    puts1("IMGVIEW start\n");
    selftest();
    build_list();
    /* gui_open's h is the TOTAL window height incl. the 24px title bar
       (desktop.c: click-space origin is win y + 24); the 480-tall
       canvas needs h = WH + 24, or the bottom 24 rows -- the toolbar
       and path line -- are clipped and clicks there land outside the
       window (smoke run 5 root cause: zoom/path clicks at screen
       y=565 hit the window shadow, typing then defocused the app). */
    int win = gui_open("Image Viewer", 320, 80, WW, WH + 24);
    if (win < 0) { puts1("IMGVIEW nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("IMGVIEW canvas fail\n");
    puts1("IMGVIEW-OK window open\n");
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
        /* Layered drawing (logs round): text2 draws straight to the
           framebuffer and is NOT part of the kernel canvas copy, so a
           canvas_show recomposite wipes every text pixel. Expose must
           therefore repaint the text layer -- but ONLY the text layer:
           canvas_show triggers render_all which re-arms ev_expose, so
           a full redraw on expose loops forever (smoke run 3). text2
           alone does not trigger render_all, so draw_text() on expose
           is safe and does not starve the event ring. */
        if (acted) draw_all();
        else if (r == 1) draw_text();
    }
    gui_close(win);
    puts1("IMGVIEW closed\n");
    sc1(0, 0);
    for (;;) { }
}
#else
int main(void) {
    selftest();
    __builtin_printf("%s", host_out);
    return 0;
}
#endif
