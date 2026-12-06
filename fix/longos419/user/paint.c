/* paint: Alex OS native paint board (second batch, item 6).
   Freestanding GUI app on the native int 0x80 syscalls (clock2 /
   authenticator pattern). Tools: pen / line / rect / circle / eraser,
   8 colours, brush sizes 1/3/5/9, undo stack (bbox regions), clear,
   save + open as 24-bit uncompressed BMP (/PAINT.BMP).
   Drawing: the app owns a pixel buffer; shapes preview from a
   pre-stroke snapshot so the buffer is only committed on release.
   Layered drawing from the first line (logs round rule): all
   fill_rect into the canvas -> canvas_show -> all text2 after the
   composite; expose repaints TEXT ONLY, never canvas_show.
   Honest boundary: there is NO PNG encoder in-tree, so save/open is
   BMP only (the inventory line says PNG; PNG export is a queued
   follow-up, not faked here). There is no clipboard; no copy button.
   Startup runs a self-test through the real code paths (line/rect/
   circle/brush/clip/BMP round-trip/undo) and prints PAINT-SELFTEST
   on the serial port. */
typedef unsigned int u32;
typedef unsigned long u64;
typedef unsigned char u8;
typedef long i64;

#ifdef HOST_TEST
/* Host cross-check: syscalls stubbed; serial writes captured. */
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
static void udec(char *d, int v) {
    char t[12]; int n = 0;
    if (v == 0) { d[0] = '0'; d[1] = 0; return; }
    if (v < 0) { d[0] = '-'; d[1] = 0; udec(d + 1, -v); return; }
    while (v > 0) { t[n++] = (char)('0' + v % 10); v /= 10; }
    int i = 0; while (n > 0) d[i++] = t[--n]; d[i] = 0;
}
static void cat_s(char *d, int *n, const char *s) { while (*s) d[(*n)++] = *s++; d[*n] = 0; }
static void cat_i(char *d, int *n, int v) { char t[12]; udec(t, v); cat_s(d, n, t); }

/* ---- geometry (content coords; window 528x424 at (330,80)) ---- */
#define WW 528
#define WH 424
#define CV_X 8
#define CV_Y 52
#define CV_W 448
#define CV_H 288
#define STATUS_Y 348
#define COL_WHITE 0xFFFFFFu
#define COL_BLACK 0x111111u
#define COL_TOOLBAR 0x232C38u
#define COL_BTN 0x2E3947u
#define COL_BTN_ON 0x3D6B8Eu
#define COL_TEXT 0xF2F5F7u
#define COL_DIM 0x9FB6C2u
#define COL_CANVAS_BG 0xFFFFFFu
#define COL_BORDER 0x5B7A99u

/* tools */
#define T_PEN 0
#define T_LINE 1
#define T_RECT 2
#define T_CIRCLE 3
#define T_ERASER 4
static const char *tool_names[5] = { "pen", "line", "rect", "circle", "eraser" };

static const u32 palette[8] = {
    0x111111u, 0xD23B2Eu, 0x2E9E4Fu, 0x2B6FD6u,
    0xE8B93Cu, 0x8E5BD6u, 0xE07B2Eu, 0xFFFFFFu
};
static const char *palette_names[8] = {
    "black", "red", "green", "blue", "yellow", "purple", "orange", "white"
};
static const int brush_sizes[4] = { 1, 3, 5, 9 };

/* ---- pixel buffer + pre-stroke snapshot ---- */
static u32 cv[CV_W * CV_H];
static u32 cv_base[CV_W * CV_H];
static int cv_ready = 0; /* magic: set by init_canvas, never trust .bss */

static int in_canvas(int x, int y) { return x >= 0 && x < CV_W && y >= 0 && y < CV_H; }
static void buf_set(u32 *b, int stride, int x, int y, u32 c) {
    if (x < 0 || y < 0 || x >= stride) return;
    b[y * stride + x] = c;
}
static u32 buf_get(const u32 *b, int stride, int x, int y) {
    if (x < 0 || y < 0 || x >= stride) return 0;
    return b[y * stride + x];
}
static void buf_fill(u32 *b, int w, int h, u32 c) {
    for (int i = 0; i < w * h; i++) b[i] = c;
}
static int buf_count(const u32 *b, int w, int h, u32 c) {
    int n = 0; for (int i = 0; i < w * h; i++) if (b[i] == c) n++; return n;
}
/* filled square brush of side `size`, centred on (cx,cy), clipped */
static void buf_stamp(u32 *b, int stride, int h, int cx, int cy, int size, u32 c) {
    int r = size / 2;
    for (int y = cy - r; y <= cy + r; y++) {
        if (y < 0 || y >= h) continue;
        for (int x = cx - r; x <= cx + r; x++) {
            if (x < 0 || x >= stride) continue;
            b[y * stride + x] = c;
        }
    }
}
static void buf_line(u32 *b, int stride, int h, int x0, int y0, int x1, int y1, int size, u32 c) {
    int dx = x1 - x0, dy = y1 - y0;
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    int sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1;
    int err = ax - ay, x = x0, y = y0;
    for (;;) {
        buf_stamp(b, stride, h, x, y, size, c);
        if (x == x1 && y == y1) break;
        int e2 = 2 * err;
        if (e2 > -ay) { err -= ay; x += sx; }
        if (e2 < ax) { err += ax; y += sy; }
    }
}
static void buf_rect(u32 *b, int stride, int h, int x0, int y0, int x1, int y1, int size, u32 c) {
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    buf_line(b, stride, h, x0, y0, x1, y0, size, c);
    buf_line(b, stride, h, x0, y1, x1, y1, size, c);
    buf_line(b, stride, h, x0, y0, x0, y1, size, c);
    buf_line(b, stride, h, x1, y0, x1, y1, size, c);
}
static void buf_circle(u32 *b, int stride, int h, int cx, int cy, int r, int size, u32 c) {
    if (r < 0) r = -r;
    int x = 0, y = r, d = 1 - r;
    while (x <= y) {
        buf_stamp(b, stride, h, cx + x, cy + y, size, c);
        buf_stamp(b, stride, h, cx - x, cy + y, size, c);
        buf_stamp(b, stride, h, cx + x, cy - y, size, c);
        buf_stamp(b, stride, h, cx - x, cy - y, size, c);
        buf_stamp(b, stride, h, cx + y, cy + x, size, c);
        buf_stamp(b, stride, h, cx - y, cy + x, size, c);
        buf_stamp(b, stride, h, cx + y, cy - x, size, c);
        buf_stamp(b, stride, h, cx - y, cy - x, size, c);
        if (d < 0) d += 2 * x + 3;
        else { d += 2 * (x - y) + 5; y--; }
        x++;
    }
}

/* ---- BMP 24-bit uncompressed, in memory (no PNG encoder in-tree) ---- */
static void w16(u8 *p, unsigned v) { p[0] = (u8)(v & 0xFF); p[1] = (u8)((v >> 8) & 0xFF); }
static void w32(u8 *p, unsigned long v) {
    p[0] = (u8)(v & 0xFF); p[1] = (u8)((v >> 8) & 0xFF);
    p[2] = (u8)((v >> 16) & 0xFF); p[3] = (u8)((v >> 24) & 0xFF);
}
static unsigned r16(const u8 *p) { return p[0] | (p[1] << 8); }
static unsigned long r32(const u8 *p) {
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8) |
           ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}
/* encode px[w*h] (0xRRGGBB, top-down) into out; returns byte count or -1 */
static long bmp_encode(u8 *out, unsigned long cap, const u32 *px, int w, int h) {
    unsigned long row = (unsigned long)((w * 3 + 3) & ~3);
    unsigned long total = 54 + row * (unsigned long)h;
    if (cap < total) return -1;
    mem_set(out, 0, 54);
    out[0] = 'B'; out[1] = 'M';
    w32(out + 2, total);
    w32(out + 10, 54);
    w32(out + 14, 40);
    w32(out + 18, (unsigned long)w);
    w32(out + 22, (unsigned long)h); /* positive height = bottom-up rows */
    w16(out + 26, 1);
    w16(out + 28, 24);
    w32(out + 34, row * (unsigned long)h);
    for (int y = 0; y < h; y++) {
        u8 *rp = out + 54 + (unsigned long)(h - 1 - y) * row;
        for (int x = 0; x < w; x++) {
            u32 c = px[y * w + x];
            rp[x * 3 + 0] = (u8)(c & 0xFF);        /* B */
            rp[x * 3 + 1] = (u8)((c >> 8) & 0xFF);  /* G */
            rp[x * 3 + 2] = (u8)((c >> 16) & 0xFF); /* R */
        }
    }
    return (long)total;
}
/* decode BMP into px (0xRRGGBB, top-down, capacity cw*ch); returns
   0 ok, -1 bad magic, -2 not 24-bit/uncompressed, -3 too big, -4 short */
static int bmp_decode(const u8 *in, unsigned long len, u32 *px, int cw, int ch, int *ow, int *oh) {
    if (len < 54 || in[0] != 'B' || in[1] != 'M') return -1;
    unsigned long off = r32(in + 10);
    if (r32(in + 14) != 40) return -2;
    int w = (int)r32(in + 18);
    int h = (int)r32(in + 22);
    if (r16(in + 26) != 1 || r16(in + 28) != 24) return -2;
    if (r32(in + 30) != 0) return -2;
    if (w <= 0 || h <= 0 || w > cw || h > ch) return -3;
    unsigned long row = (unsigned long)((w * 3 + 3) & ~3);
    if (off + row * (unsigned long)h > len) return -4;
    for (int y = 0; y < h; y++) {
        const u8 *rp = in + off + (unsigned long)(h - 1 - y) * row;
        for (int x = 0; x < w; x++) {
            u32 b = rp[x * 3 + 0], g = rp[x * 3 + 1], r = rp[x * 3 + 2];
            px[y * cw + x] = (r << 16) | (g << 8) | b;
        }
    }
    *ow = w; *oh = h;
    return 0;
}

/* ---- file save/load (guest only; host test uses the memory pair) ---- */
static int file_open_ro(const char *path) { return (int)sc3(4, 0, (u64)path, 0); }
static int file_open_w(const char *path) { return (int)sc3(4, 0, (u64)path, 0x241); } /* O_WRONLY|O_CREAT|O_TRUNC */
static int file_read(int fd, u8 *buf, int len) { return (int)sc3(5, (u64)fd, (u64)buf, (u64)len); }
static int file_write(int fd, const u8 *buf, int len) { return (int)sc3(1, (u64)fd, (u64)buf, (u64)len); }
static int file_close(int fd) { return (int)sc1(6, (u64)fd); }

static u8 bmp_row[CV_W * 3 + 4];
/* save cv as BMP to path; returns bytes written or negative errno-ish */
static long save_bmp(const char *path) {
    int fd = file_open_w(path);
    if (fd < 0) return -1;
    u8 hdr[54];
    mem_set(hdr, 0, 54);
    unsigned long row = (unsigned long)((CV_W * 3 + 3) & ~3);
    unsigned long size = 54 + row * (unsigned long)CV_H;
    hdr[0] = 'B'; hdr[1] = 'M';
    w32(hdr + 2, size);
    w32(hdr + 10, 54);
    w32(hdr + 14, 40);
    w32(hdr + 18, (unsigned long)CV_W);
    w32(hdr + 22, (unsigned long)CV_H);
    w16(hdr + 26, 1);
    w16(hdr + 28, 24);
    w32(hdr + 34, row * (unsigned long)CV_H);
    long written = 0;
    if (file_write(fd, hdr, 54) != 54) { file_close(fd); return -2; }
    written = 54;
    for (int y = CV_H - 1; y >= 0; y--) {
        for (int x = 0; x < CV_W; x++) {
            u32 c = cv[y * CV_W + x];
            bmp_row[x * 3 + 0] = (u8)(c & 0xFF);
            bmp_row[x * 3 + 1] = (u8)((c >> 8) & 0xFF);
            bmp_row[x * 3 + 2] = (u8)((c >> 16) & 0xFF);
        }
        int n = file_write(fd, bmp_row, (int)row);
        if (n != (int)row) { file_close(fd); return -3; }
        written += n;
    }
    file_close(fd);
    return written;
}
/* load BMP from path into cv; returns 0 ok or negative code */
static int load_bmp(const char *path, int *ow, int *oh) {
    int fd = file_open_ro(path);
    if (fd < 0) return -1;
    u8 hdr[54];
    int n = file_read(fd, hdr, 54);
    if (n != 54) { file_close(fd); return -2; }
    /* reuse the memory decoder by streaming rows into a scratch copy:
       validate the header first with the same checks */
    if (hdr[0] != 'B' || hdr[1] != 'M') { file_close(fd); return -3; }
    if (r32(hdr + 14) != 40 || r16(hdr + 26) != 1 || r16(hdr + 28) != 24 ||
        r32(hdr + 30) != 0) { file_close(fd); return -4; }
    int w = (int)r32(hdr + 18);
    int h = (int)r32(hdr + 22);
    if (w <= 0 || h <= 0 || w > CV_W || h > CV_H) { file_close(fd); return -5; }
    unsigned long row = (unsigned long)((w * 3 + 3) & ~3);
    unsigned long off = r32(hdr + 10);
    /* skip any gap between header and pixel data */
    unsigned long skip = off > 54 ? off - 54 : 0;
    while (skip > 0) {
        int want = skip > (unsigned long)sizeof(bmp_row) ? (int)sizeof(bmp_row) : (int)skip;
        int got = file_read(fd, bmp_row, want);
        if (got <= 0) { file_close(fd); return -6; }
        skip -= (unsigned long)got;
    }
    buf_fill(cv, CV_W, CV_H, COL_WHITE);
    for (int y = h - 1; y >= 0; y--) {
        int got = file_read(fd, bmp_row, (int)row);
        if (got != (int)row) { file_close(fd); return -7; }
        for (int x = 0; x < w; x++) {
            u32 b = bmp_row[x * 3 + 0], g = bmp_row[x * 3 + 1], r = bmp_row[x * 3 + 2];
            cv[y * CV_W + x] = (r << 16) | (g << 8) | b;
        }
    }
    file_close(fd);
    *ow = w; *oh = h;
    return 0;
}

/* ---- undo stack: bbox regions in a static arena ---- */
#define UNDO_ARENA (640 * 1024)
#define UNDO_MAX 16
static u8 undo_arena[UNDO_ARENA];
static u32 undo_off[UNDO_MAX];
static int undo_n = 0;
static u32 undo_head = 0;
static void undo_reset(void) { undo_n = 0; undo_head = 0; }
static void undo_evict_oldest(void) {
    if (undo_n == 0) return;
    u32 first = undo_off[0];
    u32 second = undo_n > 1 ? undo_off[1] : undo_head;
    u32 drop = second - first;
    if (drop > 0 && second > first) {
        for (u32 i = 0; i < undo_head - second; i++) undo_arena[first + i] = undo_arena[second + i];
        for (int i = 1; i < undo_n; i++) undo_off[i - 1] = undo_off[i] - drop;
        undo_head -= drop;
    }
    undo_n--;
}
/* push region (x,y,w,h) of buf into the stack; 0 ok, -1 too big */
static int undo_push(const u32 *buf, int stride, int x, int y, int w, int h) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > stride) w = stride - x;
    if (y + h > CV_H) h = CV_H - y;
    if (w <= 0 || h <= 0) return 0;
    unsigned long need = 20 + (unsigned long)w * (unsigned long)h * 4;
    if (need > UNDO_ARENA) return -1;
    while (undo_n >= UNDO_MAX || undo_head + need > UNDO_ARENA) {
        if (undo_n == 0) return -1;
        undo_evict_oldest();
    }
    u8 *e = undo_arena + undo_head;
    w32(e + 0, (unsigned long)x);
    w32(e + 4, (unsigned long)y);
    w32(e + 8, (unsigned long)w);
    w32(e + 12, (unsigned long)h);
    w32(e + 16, (unsigned long)(w * h * 4));
    u32 *dst = (u32 *)(e + 20);
    for (int yy = 0; yy < h; yy++)
        for (int xx = 0; xx < w; xx++)
            dst[yy * w + xx] = buf[(y + yy) * stride + (x + xx)];
    undo_off[undo_n++] = undo_head;
    undo_head += (u32)need;
    return 0;
}
/* pop the newest entry back into buf; 0 ok, -1 empty */
static int undo_pop(u32 *buf, int stride, int *rx, int *ry, int *rw, int *rh) {
    if (undo_n == 0) return -1;
    undo_n--;
    u32 off = undo_off[undo_n];
    const u8 *e = undo_arena + off;
    int x = (int)r32(e + 0), y = (int)r32(e + 4);
    int w = (int)r32(e + 8), h = (int)r32(e + 12);
    const u32 *src = (const u32 *)(e + 20);
    for (int yy = 0; yy < h; yy++)
        for (int xx = 0; xx < w; xx++)
            buf[(y + yy) * stride + (x + xx)] = src[yy * w + xx];
    undo_head = off;
    *rx = x; *ry = y; *rw = w; *rh = h;
    return 0;
}

/* ---- GUI (clock2/authenticator pattern) ---- */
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

/* ---- app state (explicitly initialised in _start; never trust .bss) ---- */
static int gwin;
static int tool = T_PEN;
static int color_idx = 0;
static int size_idx = 1; /* brush 3 */
static int dragging = 0;
static int drag_tool = T_PEN;
static int drag_x0, drag_y0, drag_x1, drag_y1;
static int last_x, last_y;
static int cur_x = -1, cur_y = -1; /* last pointer position in canvas */
static char save_msg[64];
static int has_save_msg = 0;
static u32 band[WW * 16];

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
/* NOTE (stride trap, 2026-12-06): syscall 81 / wm_gui_canvas_write copies
   source rows with stride == the rect width w, so the source buffer must be
   PACKED at stride w. cv rows are CV_W apart, so passing a cv pointer
   directly smears each 16-row band: only the band's first row lands
   correctly and rows 1..15 read packed slices of that row (on screen the
   pen stroke showed up as 11x2 dashes, one per band). Pack each band into
   `band` first, exactly like fill_rect does. */
static void push_canvas_rect(int x, int y, int w, int h) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > CV_W) w = CV_W - x;
    if (y + h > CV_H) h = CV_H - y;
    if (w <= 0 || h <= 0) return;
    for (int yy = 0; yy < h; yy += 16) {
        int bh = h - yy > 16 ? 16 : h - yy;
        for (int r = 0; r < bh; r++)
            for (int c = 0; c < w; c++)
                band[r * w + c] = cv[(y + yy + r) * CV_W + x + c];
        canvas_write(gwin, CV_X + x, CV_Y + y + yy, w, bh, band);
    }
}
static void push_canvas_all(void) { push_canvas_rect(0, 0, CV_W, CV_H); }

/* draw the current shape preview over the pre-stroke snapshot region:
   pixels come from cv_base, with the shape overlaid; the app buffer
   cv is untouched until release commits. Rendered in horizontal bands
   through the same buf_* primitives the self-test covers. */
static u32 prev_band[CV_W * 64];
static void preview_shape(void) {
    int x0 = drag_x0, y0 = drag_y0, x1 = drag_x1, y1 = drag_y1;
    int bx0 = x0 < x1 ? x0 : x1, by0 = y0 < y1 ? y0 : y1;
    int bx1 = x0 > x1 ? x0 : x1, by1 = y0 > y1 ? y0 : y1;
    int pad = brush_sizes[size_idx] + 2;
    bx0 -= pad; by0 -= pad; bx1 += pad; by1 += pad;
    if (bx0 < 0) bx0 = 0;
    if (by0 < 0) by0 = 0;
    if (bx1 >= CV_W) bx1 = CV_W - 1;
    if (by1 >= CV_H) by1 = CV_H - 1;
    int bw = bx1 - bx0 + 1, bh = by1 - by0 + 1;
    if (bw <= 0 || bh <= 0) return;
    u32 col = palette[color_idx];
    int sz = brush_sizes[size_idx];
    int ox = x0 - bx0, oy = y0 - by0; /* shape coords in region space */
    int ex = x1 - bx0, ey = y1 - by0;
    for (int band_y = 0; band_y < bh; band_y += 64) {
        int bh2 = bh - band_y > 64 ? 64 : bh - band_y;
        for (int yy = 0; yy < bh2; yy++)
            for (int xx = 0; xx < bw; xx++)
                prev_band[yy * bw + xx] = cv_base[(by0 + band_y + yy) * CV_W + (bx0 + xx)];
        /* shape overlay, clipped to this band by the buf_* primitives
           (they clip against stride=bw and height=bh2 in band space) */
        int ly0 = by0 + band_y;
        if (drag_tool == T_LINE)
            buf_line(prev_band, bw, bh2, ox, oy - ly0 + by0, ex, ey - ly0 + by0, sz, col);
        else if (drag_tool == T_RECT)
            buf_rect(prev_band, bw, bh2, ox, oy - ly0 + by0, ex, ey - ly0 + by0, sz, col);
        else if (drag_tool == T_CIRCLE) {
            int dx = x1 - x0, dy = y1 - y0;
            int r = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
            buf_circle(prev_band, bw, bh2, ox, oy - ly0 + by0, r / 2, sz, col);
        }
        canvas_write(gwin, CV_X + bx0, CV_Y + by0 + band_y, bw, bh2, prev_band);
    }
}

static void commit_shape(void) {
    u32 col = palette[color_idx];
    int sz = brush_sizes[size_idx];
    if (drag_tool == T_LINE)
        buf_line(cv, CV_W, CV_H, drag_x0, drag_y0, drag_x1, drag_y1, sz, col);
    else if (drag_tool == T_RECT)
        buf_rect(cv, CV_W, CV_H, drag_x0, drag_y0, drag_x1, drag_y1, sz, col);
    else if (drag_tool == T_CIRCLE) {
        int dx = drag_x1 - drag_x0, dy = drag_y1 - drag_y0;
        int r = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
        buf_circle(cv, CV_W, CV_H, drag_x0, drag_y0, r / 2, sz, col);
    }
    int bx0 = drag_x0 < drag_x1 ? drag_x0 : drag_x1;
    int by0 = drag_y0 < drag_y1 ? drag_y0 : drag_y1;
    int bx1 = drag_x0 > drag_x1 ? drag_x0 : drag_x1;
    int by1 = drag_y0 > drag_y1 ? drag_y0 : drag_y1;
    int pad = sz + 2;
    push_canvas_rect(bx0 - pad, by0 - pad, (bx1 - bx0 + 1) + 2 * pad, (by1 - by0 + 1) + 2 * pad);
}

/* ---- layered drawing: rects -> canvas_show -> text ---- */
static const char *tool_labels[5] = { "Pen", "Line", "Rect", "Circ", "Erase" };
static const int tool_btn_x[5] = { 8, 64, 120, 176, 232 };
static const int tool_btn_w[5] = { 52, 52, 52, 52, 56 };
static const char *size_labels[4] = { "1", "3", "5", "9" };

static void draw_rects(void) {
    fill_rect(0, 0, WW, 48, COL_TOOLBAR);
    for (int i = 0; i < 5; i++)
        fill_rect(tool_btn_x[i], 4, tool_btn_w[i], 20, i == tool ? COL_BTN_ON : COL_BTN);
    fill_rect(296, 4, 48, 20, COL_BTN); /* Undo */
    fill_rect(348, 4, 48, 20, COL_BTN); /* Clear */
    fill_rect(400, 4, 48, 20, COL_BTN); /* Save */
    fill_rect(452, 4, 48, 20, COL_BTN); /* Open */
    for (int i = 0; i < 8; i++) {
        fill_rect(8 + i * 24, 28, 16, 16, palette[i]);
        if (i == color_idx) {
            /* selection ring: two thin bars around the swatch */
            fill_rect(8 + i * 24 - 2, 28 - 2, 20, 2, COL_TEXT);
            fill_rect(8 + i * 24 - 2, 44, 20, 2, COL_TEXT);
        }
    }
    for (int i = 0; i < 4; i++)
        fill_rect(248 + i * 28, 28, 24, 16, brush_sizes[i] == brush_sizes[size_idx] ? COL_BTN_ON : COL_BTN);
    /* current colour chip */
    fill_rect(372, 28, 32, 16, palette[color_idx]);
    fill_rect(CV_X - 2, CV_Y - 2, CV_W + 4, 2, COL_BORDER);
    fill_rect(CV_X - 2, CV_Y + CV_H, CV_W + 4, 2, COL_BORDER);
    fill_rect(CV_X - 2, CV_Y, 2, CV_H, COL_BORDER);
    fill_rect(CV_X + CV_W, CV_Y, 2, CV_H, COL_BORDER);
    fill_rect(0, STATUS_Y - 4, WW, 28, COL_TOOLBAR);
    push_canvas_all();
}
static void draw_text(void) {
    for (int i = 0; i < 5; i++)
        text2(gwin, tool_btn_x[i] + 8, 8, 16, COL_TEXT, tool_labels[i]);
    text2(gwin, 302, 8, 16, COL_TEXT, "Undo");
    text2(gwin, 352, 8, 16, COL_TEXT, "Clear");
    text2(gwin, 406, 8, 16, COL_TEXT, "Save");
    text2(gwin, 456, 8, 16, COL_TEXT, "Open");
    text2(gwin, 212, 31, 16, COL_TEXT, "Size:");
    for (int i = 0; i < 4; i++) {
        char b[4]; int n = 0; cat_s(b, &n, size_labels[i]);
        text2(gwin, 248 + i * 28 + 7, 31, 16, COL_TEXT, b);
    }
    text2(gwin, 412, 31, 16, COL_DIM, "BMP only");
    char st[120]; int n = 0;
    cat_s(st, &n, "tool ");
    cat_s(st, &n, tool_names[tool]);
    cat_s(st, &n, " | color ");
    cat_s(st, &n, palette_names[color_idx]);
    cat_s(st, &n, " | size ");
    cat_i(st, &n, brush_sizes[size_idx]);
    cat_s(st, &n, " | undo ");
    cat_i(st, &n, undo_n);
    if (cur_x >= 0) {
        cat_s(st, &n, " | (");
        cat_i(st, &n, cur_x);
        cat_s(st, &n, ",");
        cat_i(st, &n, cur_y);
        cat_s(st, &n, ")");
    }
    if (has_save_msg) { cat_s(st, &n, " | "); cat_s(st, &n, save_msg); }
    text2(gwin, 8, STATUS_Y, 16, COL_TEXT, st);
}
static void draw_all(void) {
    draw_rects();
    canvas_show(gwin);
    draw_text();
}

/* ---- actions ---- */
enum {
    A_NONE = 0, A_TOOL, A_UNDO, A_CLEAR, A_SAVE, A_OPEN, A_COLOR, A_SIZE
};
static int hit(int x, int y, int *kind, int *param) {
    if (y >= 4 && y < 24) {
        for (int i = 0; i < 5; i++)
            if (x >= tool_btn_x[i] && x < tool_btn_x[i] + tool_btn_w[i]) {
                *kind = A_TOOL; *param = i; return 1;
            }
        if (x >= 296 && x < 344) { *kind = A_UNDO; *param = 0; return 1; }
        if (x >= 348 && x < 396) { *kind = A_CLEAR; *param = 0; return 1; }
        if (x >= 400 && x < 448) { *kind = A_SAVE; *param = 0; return 1; }
        if (x >= 452 && x < 500) { *kind = A_OPEN; *param = 0; return 1; }
        return 0;
    }
    if (y >= 28 && y < 44) {
        for (int i = 0; i < 8; i++)
            if (x >= 8 + i * 24 && x < 8 + i * 24 + 16) {
                *kind = A_COLOR; *param = i; return 1;
            }
        for (int i = 0; i < 4; i++)
            if (x >= 248 + i * 28 && x < 248 + i * 28 + 24) {
                *kind = A_SIZE; *param = i; return 1;
            }
        return 0;
    }
    return 0;
}
static void mark_saved(const char *msg) {
    int i = 0; while (msg[i] && i < 60) { save_msg[i] = msg[i]; i++; } save_msg[i] = 0;
    has_save_msg = 1;
}
static void do_undo(void) {
    int rx, ry, rw, rh;
    if (undo_pop(cv, CV_W, &rx, &ry, &rw, &rh) == 0) {
        char b[64]; int n = 0;
        cat_s(b, &n, "PAINT-UNDO ok ");
        cat_i(b, &n, rx); cat_s(b, &n, ",");
        cat_i(b, &n, ry); cat_s(b, &n, " ");
        cat_i(b, &n, rw); cat_s(b, &n, "x");
        cat_i(b, &n, rh); cat_s(b, &n, "\n");
        puts1(b);
        push_canvas_rect(rx, ry, rw, rh);
        canvas_show(gwin);
    } else {
        puts1("PAINT-UNDO empty\n");
    }
}
static void do_clear(void) {
    int r = undo_push(cv, CV_W, 0, 0, CV_W, CV_H);
    buf_fill(cv, CV_W, CV_H, COL_WHITE);
    push_canvas_all();
    canvas_show(gwin);
    if (r == 0) puts1("PAINT-CLEAR ok\n");
    else puts1("PAINT-CLEAR ok noun do\n");
}
static void do_save(void) {
    long n = save_bmp("/PAINT.BMP");
    char b[64]; int m = 0;
    if (n > 0) {
        cat_s(b, &m, "PAINT-SAVE ok ");
        cat_i(b, &m, (int)n);
        cat_s(b, &m, " bytes\n");
        puts1(b);
        mark_saved("saved /PAINT.BMP");
    } else {
        cat_s(b, &m, "PAINT-SAVE err ");
        cat_i(b, &m, (int)n);
        cat_s(b, &m, "\n");
        puts1(b);
        mark_saved("save failed");
    }
}
static void do_open(void) {
    int w = 0, h = 0;
    int r = load_bmp("/PAINT.BMP", &w, &h);
    char b[64]; int m = 0;
    if (r == 0) {
        undo_reset();
        cat_s(b, &m, "PAINT-OPEN ok ");
        cat_i(b, &m, w); cat_s(b, &m, "x");
        cat_i(b, &m, h); cat_s(b, &m, "\n");
        puts1(b);
        mark_saved("opened /PAINT.BMP");
        push_canvas_all();
        canvas_show(gwin);
    } else {
        cat_s(b, &m, "PAINT-OPEN err ");
        cat_i(b, &m, r);
        cat_s(b, &m, "\n");
        puts1(b);
        mark_saved("open failed");
    }
}
static void do_action(int kind, int param) {
    if (kind == A_TOOL) {
        tool = param;
        char b[48]; int n = 0;
        cat_s(b, &n, "PAINT-TOOL ");
        cat_s(b, &n, tool_names[tool]);
        cat_s(b, &n, "\n");
        puts1(b);
    } else if (kind == A_COLOR) {
        color_idx = param;
        char b[48]; int n = 0;
        cat_s(b, &n, "PAINT-COLOR ");
        cat_s(b, &n, palette_names[color_idx]);
        cat_s(b, &n, "\n");
        puts1(b);
    } else if (kind == A_SIZE) {
        size_idx = param;
        char b[48]; int n = 0;
        cat_s(b, &n, "PAINT-SIZE ");
        cat_i(b, &n, brush_sizes[size_idx]);
        cat_s(b, &n, "\n");
        puts1(b);
    } else if (kind == A_UNDO) do_undo();
    else if (kind == A_CLEAR) do_clear();
    else if (kind == A_SAVE) do_save();
    else if (kind == A_OPEN) do_open();
}

/* keycode.h enum values (user code carries no kernel headers) */
#define KC_A 1
#define KC_C 3
#define KC_E 5
#define KC_O 15
#define KC_S 19
#define KC_U 21
#define KC_1 27
#define KC_2 28
#define KC_3 29
#define KC_4 30
#define KC_5 31
#define KC_MINUS 42
#define KC_EQUAL 43
static void on_key(u32 code, u32 mods) {
    (void)mods;
    if (code >= KC_1 && code <= KC_5) { do_action(A_TOOL, (int)code - KC_1); return; }
    if (code == KC_U) { do_action(A_UNDO, 0); return; }
    if (code == KC_C) { do_action(A_CLEAR, 0); return; }
    if (code == KC_S) { do_action(A_SAVE, 0); return; }
    if (code == KC_O) { do_action(A_OPEN, 0); return; }
    if (code == KC_E) { do_action(A_TOOL, T_ERASER); return; }
    if (code == KC_MINUS || code == KC_EQUAL) {
        int d = (code == KC_EQUAL) ? 1 : -1;
        size_idx += d;
        if (size_idx < 0) size_idx = 0;
        if (size_idx > 3) size_idx = 3;
        do_action(A_SIZE, size_idx);
    }
}

/* ---- pointer drag state machine ---- */
static void press_canvas(int cx, int cy) {
    mem_cpy(cv_base, cv, (u32)(CV_W * CV_H * 4));
    dragging = 1;
    drag_tool = tool;
    drag_x0 = cx; drag_y0 = cy;
    drag_x1 = cx; drag_y1 = cy;
    last_x = cx; last_y = cy;
    if (drag_tool == T_PEN || drag_tool == T_ERASER) {
        u32 col = drag_tool == T_ERASER ? COL_WHITE : palette[color_idx];
        buf_stamp(cv, CV_W, CV_H, cx, cy, brush_sizes[size_idx], col);
        push_canvas_rect(cx - 6, cy - 6, 13, 13);
    }
}
static void move_canvas(int cx, int cy) {
    cur_x = cx; cur_y = cy;
    if (!dragging) return;
    if (drag_tool == T_PEN || drag_tool == T_ERASER) {
        u32 col = drag_tool == T_ERASER ? COL_WHITE : palette[color_idx];
        int sz = brush_sizes[size_idx];
        buf_line(cv, CV_W, CV_H, last_x, last_y, cx, cy, sz, col);
        int bx0 = last_x < cx ? last_x : cx, by0 = last_y < cy ? last_y : cy;
        int bx1 = last_x > cx ? last_x : cx, by1 = last_y > cy ? last_y : cy;
        push_canvas_rect(bx0 - sz - 1, by0 - sz - 1,
                         (bx1 - bx0 + 1) + 2 * (sz + 1), (by1 - by0 + 1) + 2 * (sz + 1));
        last_x = cx; last_y = cy;
    } else {
        drag_x1 = cx; drag_y1 = cy;
        preview_shape();
    }
}
static void release_canvas(int cx, int cy) {
    if (!dragging) return;
    dragging = 0;
    if (drag_tool == T_PEN || drag_tool == T_ERASER) {
        int bx0 = drag_x0 < last_x ? drag_x0 : last_x;
        int by0 = drag_y0 < last_y ? drag_y0 : last_y;
        int bx1 = drag_x0 > last_x ? drag_x0 : last_x;
        int by1 = drag_y0 > last_y ? drag_y0 : last_y;
        int sz = brush_sizes[size_idx];
        int r = undo_push(cv_base, CV_W, bx0 - sz - 1, by0 - sz - 1,
                          (bx1 - bx0 + 1) + 2 * (sz + 1), (by1 - by0 + 1) + 2 * (sz + 1));
        char b[64]; int n = 0;
        cat_s(b, &n, "PAINT-STROKE ");
        cat_s(b, &n, tool_names[drag_tool]);
        cat_s(b, &n, " undo=");
        cat_i(b, &n, r);
        cat_s(b, &n, "\n");
        puts1(b);
    } else {
        drag_x1 = cx; drag_y1 = cy;
        int bx0 = drag_x0 < drag_x1 ? drag_x0 : drag_x1;
        int by0 = drag_y0 < drag_y1 ? drag_y0 : drag_y1;
        int bx1 = drag_x0 > drag_x1 ? drag_x0 : drag_x1;
        int by1 = drag_y0 > drag_y1 ? drag_y0 : drag_y1;
        int sz = brush_sizes[size_idx];
        int r = undo_push(cv_base, CV_W, bx0 - sz - 2, by0 - sz - 2,
                          (bx1 - bx0 + 1) + 2 * (sz + 2), (by1 - by0 + 1) + 2 * (sz + 2));
        commit_shape();
        char b[64]; int n = 0;
        cat_s(b, &n, "PAINT-SHAPE ");
        cat_s(b, &n, tool_names[drag_tool]);
        cat_s(b, &n, " undo=");
        cat_i(b, &n, r);
        cat_s(b, &n, "\n");
        puts1(b);
    }
}

/* ---- self-test (real code paths; scratch buffer, undo state saved) ---- */
static u32 tst[64 * 64];
static u32 tst_dec[16];
static u8 tst_bmp[256];
static int st_pass, st_total;
static void st(const char *name, int cond) {
    st_total++;
    if (cond) st_pass++;
    else { puts1("PAINT-SELFTEST FAIL "); puts1(name); puts1("\n"); }
}
static void selftest(void) {
    st_pass = 0; st_total = 0;
    u32 R = 0xD23B2Eu, G = 0x2E9E4Fu;
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_line(tst, 64, 64, 0, 0, 9, 0, 1, R);
    st("line-h", buf_count(tst, 64, 64, R) == 10);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_line(tst, 64, 64, 0, 0, 0, 9, 1, R);
    st("line-v", buf_count(tst, 64, 64, R) == 10);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_line(tst, 64, 64, 0, 0, 5, 5, 1, R);
    st("line-diag", buf_count(tst, 64, 64, R) == 6);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_line(tst, 64, 64, 0, 0, 2, 9, 1, R);
    st("line-steep", buf_count(tst, 64, 64, R) == 10);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_line(tst, 64, 64, 9, 0, 0, 0, 1, R);
    st("line-neg", buf_count(tst, 64, 64, R) == 10);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_line(tst, 64, 64, 5, 5, 0, 0, 1, R);
    st("line-revdiag", buf_count(tst, 64, 64, R) == 6);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_line(tst, 64, 64, 3, 3, 3, 3, 1, R);
    st("line-point", buf_count(tst, 64, 64, R) == 1);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_line(tst, 64, 64, 0, 5, 9, 5, 3, R);
    /* 11 wide: the size-3 stamp extends one px past each endpoint */
    st("line-thick3", buf_count(tst, 64, 64, R) == 33);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_rect(tst, 64, 64, 0, 0, 9, 9, 1, R);
    st("rect", buf_count(tst, 64, 64, R) == 36);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_rect(tst, 64, 64, 9, 9, 0, 0, 1, R);
    st("rect-swapped", buf_count(tst, 64, 64, R) == 36);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_rect(tst, 64, 64, 2, 2, 2, 8, 1, R);
    st("rect-thinline", buf_count(tst, 64, 64, R) == 7);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_circle(tst, 64, 64, 20, 20, 5, 1, R);
    st("circle-cardinal", buf_get(tst, 64, 25, 20) == R && buf_get(tst, 64, 15, 20) == R &&
        buf_get(tst, 64, 20, 25) == R && buf_get(tst, 64, 20, 15) == R);
    st("circle-hollow", buf_get(tst, 64, 20, 20) != R);
    { int c = buf_count(tst, 64, 64, R); st("circle-count", c >= 20 && c <= 48); }
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_circle(tst, 64, 64, 20, 20, 0, 1, R);
    st("circle-r0", buf_get(tst, 64, 20, 20) == R);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_stamp(tst, 64, 64, 10, 10, 1, R);
    st("stamp1", buf_count(tst, 64, 64, R) == 1);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_stamp(tst, 64, 64, 10, 10, 3, R);
    st("stamp3", buf_count(tst, 64, 64, R) == 9);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_stamp(tst, 64, 64, 10, 10, 5, R);
    st("stamp5", buf_count(tst, 64, 64, R) == 25);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_stamp(tst, 64, 64, 10, 10, 9, R);
    st("stamp9", buf_count(tst, 64, 64, R) == 81);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_line(tst, 64, 64, -5, 5, 5, 5, 1, R);
    st("clip-line", buf_count(tst, 64, 64, R) == 6);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_stamp(tst, 64, 64, -1, -1, 3, R);
    st("clip-stamp", buf_count(tst, 64, 64, R) == 1);
    buf_fill(tst, 64, 64, COL_WHITE);
    buf_line(tst, 64, 64, 70, 70, 80, 80, 1, R);
    st("clip-offscreen", buf_count(tst, 64, 64, R) == 0);
    buf_fill(tst, 64, 64, COL_WHITE);
    st("fill-count", buf_count(tst, 64, 64, COL_WHITE) == 4096);
    buf_set(tst, 64, 7, 9, G);
    st("set-get", buf_get(tst, 64, 7, 9) == G && buf_get(tst, 64, 8, 9) == COL_WHITE);
    st("get-oob", buf_get(tst, 64, 99, 99) == 0);
    /* BMP round-trip on a 4x3 image with distinct colours */
    {
        u32 img[12] = { 0xFF0000u, 0x00FF00u, 0x0000FFu, 0xFFFFFFu,
                        0x000000u, 0x123456u, 0xABCDEFu, 0x808080u,
                        0xD23B2Eu, 0x2E9E4Fu, 0x2B6FD6u, 0xE8B93Cu };
        long n = bmp_encode(tst_bmp, sizeof(tst_bmp), img, 4, 3);
        st("bmp-size", n == 90);
        st("bmp-magic", tst_bmp[0] == 'B' && tst_bmp[1] == 'M');
        st("bmp-hdr", r32(tst_bmp + 18) == 4 && r32(tst_bmp + 22) == 3 && r16(tst_bmp + 28) == 24);
        st("bmp-bgr", tst_bmp[54] == 0x2E && tst_bmp[55] == 0x3B && tst_bmp[56] == 0xD2);
        int w = 0, h = 0;
        int r = bmp_decode(tst_bmp, (unsigned long)n, tst_dec, 4, 3, &w, &h);
        st("bmp-decode", r == 0 && w == 4 && h == 3);
        int same = 1;
        for (int i = 0; i < 12; i++) if (tst_dec[i] != img[i]) same = 0;
        st("bmp-roundtrip", same);
        u8 bad[64];
        mem_cpy(bad, tst_bmp, 64);
        bad[0] = 'X';
        st("bmp-badmagic", bmp_decode(bad, 90, tst_dec, 4, 3, &w, &h) == -1);
        mem_cpy(bad, tst_bmp, 64);
        w16(bad + 28, 32);
        st("bmp-badbpp", bmp_decode(bad, 90, tst_dec, 4, 3, &w, &h) == -2);
        st("bmp-toobig", bmp_decode(tst_bmp, 90, tst_dec, 2, 2, &w, &h) == -3);
        st("bmp-short", bmp_decode(tst_bmp, 40, tst_dec, 4, 3, &w, &h) == -1);
        st("bmp-cap", bmp_encode(tst_bmp, 60, img, 4, 3) == -1);
    }
    /* undo: save/restore the live stack around the test */
    {
        int saved_n = undo_n; u32 saved_head = undo_head;
        undo_reset();
        buf_fill(tst, 64, 64, COL_WHITE);
        buf_line(tst, 64, 64, 0, 0, 9, 0, 1, R);
        st("undo-push", undo_push(tst, 64, 0, 0, 10, 1) == 0);
        buf_fill(tst, 64, 64, COL_WHITE);
        st("undo-modified", buf_count(tst, 64, 64, R) == 0);
        int rx, ry, rw, rh;
        st("undo-pop", undo_pop(tst, 64, &rx, &ry, &rw, &rh) == 0 &&
            rx == 0 && ry == 0 && rw == 10 && rh == 1);
        st("undo-restored", buf_count(tst, 64, 64, R) == 10);
        st("undo-empty", undo_pop(tst, 64, &rx, &ry, &rw, &rh) == -1);
        buf_fill(tst, 64, 64, COL_WHITE);
        buf_rect(tst, 64, 64, 0, 0, 9, 9, 1, R);
        undo_push(tst, 64, 0, 0, 10, 10);
        buf_fill(tst, 64, 64, G);
        buf_line(tst, 64, 64, 20, 20, 29, 20, 1, R);
        undo_push(tst, 64, 20, 20, 10, 1);
        buf_fill(tst, 64, 64, COL_WHITE);
        undo_pop(tst, 64, &rx, &ry, &rw, &rh);
        st("undo-lifo1", buf_count(tst, 64, 64, R) == 10 && rx == 20);
        undo_pop(tst, 64, &rx, &ry, &rw, &rh);
        st("undo-lifo2", buf_count(tst, 64, 64, R) == 46 && rx == 0);
        st("undo-toobig", undo_push(tst, 2000, 0, 0, 2000, 200) == -1);
        undo_n = saved_n; undo_head = saved_head;
    }
    char b[64]; int n = 0;
    if (st_pass == st_total) {
        cat_s(b, &n, "PAINT-SELFTEST PASS ");
        cat_i(b, &n, st_pass); cat_s(b, &n, "/");
        cat_i(b, &n, st_total); cat_s(b, &n, "\n");
    } else {
        cat_s(b, &n, "PAINT-SELFTEST FAIL ");
        cat_i(b, &n, st_pass); cat_s(b, &n, "/");
        cat_i(b, &n, st_total); cat_s(b, &n, "\n");
    }
    puts1(b);
}

static void init_canvas(void) {
    buf_fill(cv, CV_W, CV_H, COL_WHITE);
    mem_cpy(cv_base, cv, (u32)(CV_W * CV_H * 4));
    undo_reset();
    cv_ready = 1;
}

static void flush_canvas(void) {
    canvas_show(gwin);
    draw_text();
}

#ifndef HOST_TEST
void _start(void) {
    puts1("PAINT start\n");
    selftest();
    /* explicit state init (never trust .bss on this boot chain) */
    tool = T_PEN; color_idx = 0; size_idx = 1;
    dragging = 0; cur_x = -1; cur_y = -1; has_save_msg = 0;
    init_canvas();
    int win = gui_open("Paint", 330, 80, WW, WH);
    if (win < 0) { puts1("PAINT nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("PAINT canvas fail\n");
    draw_all();
    puts1("PAINT-OK window open\n");
    u32 ev[4];
    int r = 0;
    for (;;) {
        r = evwait(win, ev, 10);   /* 100 ms tick */
        if (r < 0 || r == 5) break;
        if (r == 4) {
            int ex = (int)ev[1], ey = (int)ev[2];
            int btns = (int)ev[3] & 1;
            if (btns) {
                int cx = ex - CV_X, cy = ey - CV_Y;
                if (in_canvas(cx, cy)) {
                    if (!dragging) press_canvas(cx, cy);
                    else move_canvas(cx, cy);
                    flush_canvas();
                } else {
                    int kind, param;
                    if (hit(ex, ey, &kind, &param)) { do_action(kind, param); draw_all(); }
                }
            } else {
                if (dragging) {
                    int cx = ex - CV_X, cy = ey - CV_Y;
                    if (cx < 0) cx = 0; if (cx >= CV_W) cx = CV_W - 1;
                    if (cy < 0) cy = 0; if (cy >= CV_H) cy = CV_H - 1;
                    release_canvas(cx, cy);
                    flush_canvas();
                } else {
                    int cx = ex - CV_X, cy = ey - CV_Y;
                    int nx = in_canvas(cx, cy) ? cx : -1;
                    int ny = in_canvas(cx, cy) ? cy : -1;
                    if (nx != cur_x || ny != cur_y) {
                        cur_x = nx; cur_y = ny;
                        draw_all();
                    }
                }
            }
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
        const char *p = "PAINT break r=";
        while (*p) b[n++] = *p++;
        char t[12]; udec(t, r); for (int i = 0; t[i]; i++) b[n++] = t[i];
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
    }
    puts1("PAINT closed\n");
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
