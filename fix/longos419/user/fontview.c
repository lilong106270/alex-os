/* fontview.c - Font Viewer (Alex OS app queue, batch 2 item 5).
   Lists the system's real fonts and previews sample text.
   Fonts are the kernel's real faces (see tools/gen_fontview_data.py,
   which measured coverage from the same files the kernel parses):
     0 DejaVu Sans       TTF vector, kernel embedded (default UI face)
     1 DejaVu Serif      TTF vector, kernel embedded
     2 DejaVu Sans Mono  TTF vector, kernel embedded
     3 Noto Sans CJK SC  TTF vector, /FONT/NotoSansCJKsc-subset.ttf
     4 Terminus 16       bitmap 8x16, kernel font.h
     5 CJK Bitmap 16     bitmap 16x16, kernel cjk_font.h (fallback)
   Honest limits (shown in the UI, not hidden):
   - text2 (syscall 83) always renders the DEFAULT sans face; there is
     no font-select syscall for user apps, so the vector preview shows
     sample text in the system default face at the chosen size. What
     IS per-font and real: the coverage table (baked from the real
     cmaps) and the per-sample coverage counts.
   - The Terminus bitmap face IS previewed in its true glyphs: the app
     draws them itself from a verbatim copy of src/font.h via
     canvas_write (terminus_table.h).
   - Noto CJK is file-loaded: the app probes /FONT/... at startup and
     reports present/absent. On the slim test disk the file is absent
     and CJK renders through the bitmap fallback (still real glyphs).
   Drawing: layered from the first line (rects -> canvas_show -> text;
   expose repaints TEXT ONLY). Window 600x520 at (330,80): the close
   button lands at x~904..922, clear of the row-0 desktop icon rect
   (x>=968); all content stays above content y=476 (the passkeys
   round's WM content-height quirk: visible content is ~WH-25). */
#include "fontview_data.h"
#include "terminus_table.h"

/* preview sizes (text2 clamps 6..64; 32 shows scaling clearly) */
static const int fv_sizes[4] = { 12, 16, 24, 32 };
#define FV_SIZES_N 4

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;
typedef long i64;

#ifdef HOST_TEST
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
static void udec(char *d, int v) {
    char t[12]; int tn = 0;
    if (!v) t[tn++] = '0';
    while (v) { t[tn++] = (char)('0' + v % 10); v /= 10; }
    int n = 0; while (tn) d[n++] = t[--tn];
    d[n] = 0;
}
static int utf8_encode(u32 cp, char *out) {
    if (cp < 0x80) { out[0] = (char)cp; out[1] = 0; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3F)); out[2] = 0; return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12)); out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F)); out[3] = 0; return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18)); out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[3] = (char)(0x80 | (cp & 0x3F)); out[4] = 0;
    return 4;
}
static int utf8_decode(const char *s, u32 *cp_out) {
    u8 b0 = (u8)s[0];
    if (b0 < 0x80) { *cp_out = b0; return 1; }
    if ((b0 & 0xE0) == 0xC0) {
        u8 b1 = (u8)s[1];
        if ((b1 & 0xC0) != 0x80) return -1;
        u32 cp = ((b0 & 0x1F) << 6) | (b1 & 0x3F);
        if (cp < 0x80) return -1;
        *cp_out = cp; return 2;
    }
    if ((b0 & 0xF0) == 0xE0) {
        u8 b1 = (u8)s[1], b2 = (u8)s[2];
        if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80) return -1;
        u32 cp = ((b0 & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F);
        if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) return -1;
        *cp_out = cp; return 3;
    }
    return -1;
}

/* ---- font data access ---- */
static int fv_has(int face, u32 cp) {
    const unsigned short *a = fv_fonts[face].cps;
    int lo = 0, hi = fv_fonts[face].ncp - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (a[mid] == cp) return 1;
        if (a[mid] < cp) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}
/* block predicates (same definitions as the generator) */
static int in_greek(u32 cp) {
    static const u32 unass[9] = { 0x378, 0x379, 0x380, 0x381, 0x382, 0x383, 0x38B, 0x38D, 0x3A2 };
    if (cp < 0x370 || cp > 0x3FF) return 0;
    for (int i = 0; i < 9; i++) if (cp == unass[i]) return 0;
    return 1;
}
static int in_symbols(u32 cp) {
    static const u32 sym[32] = {
        0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2026,
        0x2190, 0x2191, 0x2192, 0x2193, 0x25CB, 0x25CF,
        0x3000, 0x3001, 0x3002, 0x3003, 0x3005, 0x3008, 0x3009,
        0x300A, 0x300B, 0x300C, 0x300D, 0x300E, 0x300F, 0x3010,
        0x3011, 0x3013, 0x3014, 0x3015, 0x3016, 0x3017 };
    for (int i = 0; i < 32; i++) if (cp == sym[i]) return 1;
    return 0;
}
static int in_block(int b, u32 cp) {
    switch (b) {
    case 0: return cp >= 0x20 && cp <= 0x7E;
    case 1: return cp >= 0xA0 && cp <= 0xFF;
    case 2: return in_greek(cp);
    case 3: return cp >= 0x400 && cp <= 0x4FF;
    case 4: return in_symbols(cp);
    case 5: return cp >= 0x4E00 && cp <= 0x9FFF && fv_has(5, cp);
    case 6: {
        /* Other: in the combined stack but in no block above */
        if (in_block(0, cp) || in_block(1, cp) || in_block(2, cp) ||
            in_block(3, cp) || in_block(4, cp) || in_block(5, cp)) return 0;
        for (int f = 0; f < FV_NFONTS; f++) if (fv_has(f, cp)) return 1;
        return 0;
    }
    }
    return 0;
}
/* distinct-codepoint coverage of a UTF-8 string by one face */
static int sample_cov(int face, const char *s, int *hit, int *tot) {
    int h = 0, t = 0;
    u32 seen[64]; int nseen = 0;
    int i = 0;
    while (s[i]) {
        u32 cp; int adv = utf8_decode(s + i, &cp);
        if (adv < 0) break;
        i += adv;
        int dup = 0;
        for (int k = 0; k < nseen; k++) if (seen[k] == cp) dup = 1;
        if (dup) continue;
        if (nseen < 64) seen[nseen++] = cp;
        t++;
        if (fv_has(face, cp)) h++;
    }
    *hit = h; *tot = t;
    return h;
}
static const u32 smp_greek[8] = { 0x391, 0x3B1, 0x392, 0x3B2, 0x393, 0x3B3, 0x394, 0x3B4 };
static const u32 smp_cjk[6] = { 0x4E2D, 0x6587, 0x6D4B, 0x8BD5, 0x5B57, 0x4F53 };
static void build_sample(char *dst, const u32 *cps, int n) {
    int o = 0;
    for (int i = 0; i < n; i++) o += utf8_encode(cps[i], dst + o);
    dst[o] = 0;
}

/* ---- self-test (runs on the real paths: table lookup, block
   recompute, sample coverage) ---- */
static int st_n, st_ok;
static void st_check(const char *name, int cond) {
    st_n++;
    if (cond) st_ok++;
    else { puts1("FONTVIEW-SELFTEST FAIL "); puts1(name); puts1("\n"); }
}
static void selftest(void) {
    static const int exp_ncp[FV_NFONTS] = { 582, 516, 487, 6897, 95, 6896 };
    st_n = 0; st_ok = 0;
    st_check("nfonts", FV_NFONTS == 6);
    for (int f = 0; f < FV_NFONTS; f++) {
        st_check("ncp", fv_fonts[f].ncp == exp_ncp[f]);
        /* arrays sorted (binary-search invariant) */
        int sorted = 1;
        for (int i = 1; i < fv_fonts[f].ncp; i++)
            if (fv_fonts[f].cps[i] <= fv_fonts[f].cps[i - 1]) sorted = 0;
        st_check("sorted", sorted);
        /* block counts recomputed from the baked arrays */
        for (int b = 0; b < FV_NBLOCKS; b++) {
            int c = 0;
            for (int i = 0; i < fv_fonts[f].ncp; i++)
                if (in_block(b, fv_fonts[f].cps[i])) c++;
            st_check("blocks", c == fv_fonts[f].blocks[b]);
        }
    }
    /* membership spot checks (values verified host-side with fontTools) */
    st_check("serif-no-coptic", !fv_has(1, 0x03E2));
    st_check("mono-no-0370", !fv_has(2, 0x0370));
    st_check("serif-has-0400", fv_has(1, 0x0400));
    st_check("mono-has-0401", fv_has(2, 0x0401));
    st_check("sans-has-03d0", fv_has(0, 0x03D0));
    st_check("dejavu-no-euro", !fv_has(0, 0x20AC) && !fv_has(1, 0x20AC) && !fv_has(2, 0x20AC));
    st_check("noto-has-ff5c", fv_has(3, 0xFF5C));
    st_check("bitmap-no-ff5c", !fv_has(5, 0xFF5C));
    st_check("noto-has-4e2d", fv_has(3, 0x4E2D));
    st_check("terminus-has-A", fv_has(4, 0x0041));
    st_check("terminus-no-e9", !fv_has(4, 0x00E9));
    /* sample coverage */
    {
        int h, t;
        char gb[64], cb[64];
        build_sample(gb, smp_greek, 8);
        build_sample(cb, smp_cjk, 6);
        sample_cov(0, "AaBbCcDdEe 0123456789", &h, &t);
        st_check("smp-latin-sans", h == 21 && t == 21);
        sample_cov(0, gb, &h, &t);
        st_check("smp-greek-sans", h == 8 && t == 8);
        sample_cov(3, cb, &h, &t);
        st_check("smp-cjk-noto", h == 6 && t == 6);
        sample_cov(3, "AaBbCcDdEe 0123456789", &h, &t);
        st_check("smp-latin-noto0", h == 0 && t == 21);
        sample_cov(0, cb, &h, &t);
        st_check("smp-cjk-sans0", h == 0 && t == 6);
    }
    /* sizes */
    st_check("sizes", FV_SIZES_N == 4 && fv_sizes[0] == 12 && fv_sizes[1] == 16 &&
             fv_sizes[2] == 24 && fv_sizes[3] == 32);
    /* Terminus table spot checks (verbatim from src/font.h) */
    st_check("term-A", fv_terminus[0x41 - 0x20][2] == 0x3C);
    st_check("term-space", fv_terminus[0][0] == 0x00 && fv_terminus[0][15] == 0x00);
    {
        char b[64]; int n = 0; const char *p = "FONTVIEW-SELFTEST ";
        while (*p) b[n++] = *p++;
        if (st_ok == st_n) { p = "PASS "; while (*p) b[n++] = *p++; }
        else { p = "FAIL "; while (*p) b[n++] = *p++; }
        char t[12]; udec(t, st_ok); for (int i = 0; t[i]; i++) b[n++] = t[i];
        b[n++] = '/'; udec(t, st_n); for (int i = 0; t[i]; i++) b[n++] = t[i];
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
    }
}

/* ---- GUI (logs pattern: canvas fill_rect + text2, layered) ---- */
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
/* s91: native case 86 text2 with family (1 serif, 2 sans, 3 mono) */
static int text2fam(int win, int x, int y, int size, u32 color, const char *s, int fam) {
    struct { int x, y, size; u32 color; int fam; char s[120]; } rq;
    rq.x = x; rq.y = y; rq.size = size; rq.color = color; rq.fam = fam;
    int i = 0; while (s[i] && i < 119) { rq.s[i] = s[i]; i++; } rq.s[i] = 0;
    return (int)sc2(86, (u64)win, (u64)&rq);
}
static int fam_of(int sel) { return sel == 1 ? 1 : sel == 2 ? 3 : 2; }
static int gui_close(int win) { return (int)sc1(44, (u64)win); }
static int file_open_ro(const char *path) { return (int)sc3(4, 0, (u64)path, 0); }
static int file_close(int fd) { return (int)sc1(6, (u64)fd); }

/* Window 600x520 at (330,80): close button lands at x~904..922, well
   clear of the row-0 desktop icon rect (x>=968). All content stays
   at content y<=476 (WM content-height quirk: visible content is
   ~WH-25). */
#define WW 600
#define WH 520
#define LIST_Y 34
#define LIST_ROW 27
#define DETAIL_Y 202
#define PREV_Y 312
#define SAMP_Y 340
#define STRIP_Y 448
static u32 band[WW * 16];
static int gwin;
static int sel = 0;          /* selected font 0..5 */
static int size_i = 1;       /* index into fv_sizes, default 16 */
static int cjk_file = -1;    /* 1 = /FONT/NotoSansCJKsc-subset.ttf present */
static void fill_rect(int x, int y, int w, int h, u32 color) {
    for (int yy = 0; yy < h; yy += 16) {
        int bh = h - yy > 16 ? 16 : h - yy;
        for (int i = 0; i < w * bh; i++) band[i] = color;
        canvas_write(gwin, x, y + yy, w, bh, band);
    }
}
static int text_w(const char *s, int size) { return slen(s) * (size * 3 / 5 + 1); }

/* Terminus bitmap strip (canvas layer): the Latin sample drawn from
   fv_terminus at 2x (16px glyphs -> 32px). One canvas_write per glyph
   row band; the strip background is the panel color. */
static void draw_bitmap_strip(void) {
    static const char *s = "AaBbCcDdEe 0123456789";
    int x0 = 12, y0 = STRIP_Y, scale = 2;
    int nch = slen(s);
    int w = nch * 8 * scale;
    fill_rect(x0, y0, w + 4, 32, 0x11181f);
    for (int row = 0; row < 16; row++) {
        /* one band: scale rows tall, w wide */
        for (int yy = 0; yy < scale; yy++) {
            for (int xx = 0; xx < w; xx++) {
                int ci = xx / (8 * scale);
                int bx = (xx / scale) % 8;
                u8 g = 0;
                if (ci < nch) {
                    unsigned char ch = (unsigned char)s[ci];
                    if (ch >= 0x20 && ch <= 0x7E) g = fv_terminus[ch - 0x20][row];
                }
                band[yy * w + xx] = (g & (0x80u >> bx)) ? 0xFFFFFFu : 0x11181Fu;
            }
        }
        canvas_write(gwin, x0 + 2, y0 + row * scale, w, scale, band);
    }
}

/* Two-layer paint: rects -> canvas_show -> text; expose repaints TEXT
   ONLY. The bitmap strip lives in the canvas (rect layer) so it
   survives render_all. */
static void draw_rects(void) {
    fill_rect(0, 0, WW, WH, 0x1a222c);
    for (int f = 0; f < FV_NFONTS; f++)
        fill_rect(12, LIST_Y + f * LIST_ROW, WW - 24, LIST_ROW - 2,
                  f == sel ? 0x1f7a4d : 0x2b3644);
    fill_rect(12, DETAIL_Y, WW - 24, 104, 0x232e3a);
    for (int i = 0; i < FV_SIZES_N; i++)
        fill_rect(12 + i * 56, PREV_Y, 48, 22, i == size_i ? 0x1f7a4d : 0x2b3644);
    fill_rect(500, PREV_Y, 88, 22, 0x2b3644);
    if (sel == 4) draw_bitmap_strip();
}
static void fmt_cov(char *d, int face, const char *s) {
    int h, t;
    sample_cov(face, s, &h, &t);
    char tmp[12];
    udec(tmp, h); int n = 0; while (tmp[n]) d[n] = tmp[n], n++;
    d[n++] = '/'; udec(tmp, t); for (int i = 0; tmp[i]; i++) d[n++] = tmp[i];
    d[n] = 0;
}
static void draw_text(void) {
    if (gwin <= 0) return;
    text2(gwin, 12, 8, 16, 0xffffff, "Font Viewer");
    text2(gwin, WW - 12 - text_w("6 fonts - preview: family face", 13), 10, 13, 0x9fb6c2,
          "6 fonts - preview: family face");
    for (int f = 0; f < FV_NFONTS; f++) {
        int y = LIST_Y + f * LIST_ROW;
        text2(gwin, 20, y + 5, 14, 0xffffff, fv_fonts[f].name);
        text2(gwin, WW - 20 - text_w(fv_fonts[f].format, 13), y + 6, 13, 0x9fb6c2,
              fv_fonts[f].format);
    }
    {
        char b[120];
        const struct fv_font *fp = &fv_fonts[sel];
        int n = 0; const char *p;
        p = fp->name; while (*p) b[n++] = *p++;
        p = "  |  "; while (*p) b[n++] = *p++;
        p = fp->format; while (*p) b[n++] = *p++;
        p = "  |  Regular 400"; while (*p) b[n++] = *p++;
        b[n] = 0;
        text2(gwin, 20, DETAIL_Y + 8, 13, 0xffffff, b);
        n = 0; p = "Source: "; while (*p) b[n++] = *p++;
        p = fp->source; while (*p) b[n++] = *p++;
        if (sel == 3) {
            p = cjk_file == 1 ? "  (file: present)" : cjk_file == 0 ? "  (file: absent - bitmap fallback)" : "  (file: ?)";
            while (*p) b[n++] = *p++;
        }
        b[n] = 0;
        text2(gwin, 20, DETAIL_Y + 28, 13, 0xd7dee5, b);
        n = 0; p = "Glyphs: "; while (*p) b[n++] = *p++;
        char t[12]; udec(t, fp->nglyphs); for (int i = 0; t[i]; i++) b[n++] = t[i];
        p = " (cmap "; while (*p) b[n++] = *p++;
        udec(t, fp->ncp); for (int i = 0; t[i]; i++) b[n++] = t[i];
        b[n++] = ')'; b[n] = 0;
        text2(gwin, 20, DETAIL_Y + 48, 13, 0xd7dee5, b);
        /* block coverage, two lines */
        n = 0;
        for (int k = 0; k < 4; k++) {
            if (k) { p = "   "; while (*p) b[n++] = *p++; }
            p = fv_block_name[k]; while (*p) b[n++] = *p++;
            b[n++] = ' '; udec(t, fp->blocks[k]); for (int i = 0; t[i]; i++) b[n++] = t[i];
            b[n++] = '/'; udec(t, fv_block_denom[k]); for (int i = 0; t[i]; i++) b[n++] = t[i];
        }
        b[n] = 0;
        text2(gwin, 20, DETAIL_Y + 68, 13, 0xd7dee5, b);
        n = 0;
        for (int k = 4; k < FV_NBLOCKS; k++) {
            if (k > 4) { p = "   "; while (*p) b[n++] = *p++; }
            p = fv_block_name[k]; while (*p) b[n++] = *p++;
            b[n++] = ' '; udec(t, fp->blocks[k]); for (int i = 0; t[i]; i++) b[n++] = t[i];
            b[n++] = '/'; udec(t, fv_block_denom[k]); for (int i = 0; t[i]; i++) b[n++] = t[i];
        }
        b[n] = 0;
        text2(gwin, 20, DETAIL_Y + 88, 13, 0xd7dee5, b);
    }
    {
        for (int i = 0; i < FV_SIZES_N; i++) {
            char t[12]; udec(t, fv_sizes[i]);
            text2(gwin, 12 + i * 56 + 14, PREV_Y + 4, 13, 0xffffff, t);
        }
        text2(gwin, 500 + 24, PREV_Y + 4, 13, 0xffffff, "Close");
    }
    /* sample lines at the selected size (text2 = default sans face),
       each suffixed with this font's coverage of that sample */
    {
        int sz = fv_sizes[size_i];
        char gb[64], cb[64];
        build_sample(gb, smp_greek, 8);
        build_sample(cb, smp_cjk, 6);
        char c1[16], c2[16], c3[16];
        fmt_cov(c1, sel, "AaBbCcDdEe 0123456789");
        fmt_cov(c2, sel, gb);
        fmt_cov(c3, sel, cb);
        char b[120]; int n = 0; const char *p;
        p = "AaBbCcDdEe 0123456789  "; while (*p) b[n++] = *p++;
        for (int i = 0; c1[i]; i++) b[n++] = c1[i];
        b[n] = 0;
        text2fam(gwin, 12, SAMP_Y, sz, 0xffffff, b, fam_of(sel));
        n = 0;
        for (int i = 0; gb[i]; i++) b[n++] = gb[i];
        p = "  "; while (*p) b[n++] = *p++;
        for (int i = 0; c2[i]; i++) b[n++] = c2[i];
        b[n] = 0;
        text2fam(gwin, 12, SAMP_Y + sz + 4, sz, 0xffffff, b, fam_of(sel));
        n = 0;
        for (int i = 0; cb[i]; i++) b[n++] = cb[i];
        p = "  "; while (*p) b[n++] = *p++;
        for (int i = 0; c3[i]; i++) b[n++] = c3[i];
        b[n] = 0;
        text2(gwin, 12, SAMP_Y + 2 * (sz + 4), sz, 0xffffff, b);
        if (sel == 4)
            text2(gwin, 360, STRIP_Y + 8, 13, 0x9fb6c2, "Terminus 16 bitmap, 2x");
        else
            text2(gwin, 12, STRIP_Y + 8, 13, 0x9fb6c2, "Bitmap preview: select Terminus above");
    }
}
static void draw_all(void) {
    if (gwin <= 0) return;
    draw_rects();
    canvas_show(gwin);
    draw_text();
}

/* ---- hit testing ---- */
#define A_FONT 1
#define A_SIZE 2
#define A_CLOSE 3
static int hit(int mx, int my, int *kind, int *param) {
    if (my >= LIST_Y && my < LIST_Y + FV_NFONTS * LIST_ROW && mx >= 12 && mx < WW - 12) {
        int f = (my - LIST_Y) / LIST_ROW;
        if (f >= 0 && f < FV_NFONTS) { *kind = A_FONT; *param = f; return 1; }
        return 0;
    }
    if (my >= PREV_Y && my < PREV_Y + 22) {
        for (int i = 0; i < FV_SIZES_N; i++) {
            int x = 12 + i * 56;
            if (mx >= x && mx < x + 48) { *kind = A_SIZE; *param = i; return 1; }
        }
        if (mx >= 500 && mx < 588) { *kind = A_CLOSE; *param = 0; return 1; }
        return 0;
    }
    return 0;
}

static void print_select(void) {
    char b[96]; int n = 0; const char *p = "FONTVIEW-SELECT ";
    while (*p) b[n++] = *p++;
    p = fv_fonts[sel].name; while (*p) b[n++] = *p++;
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}
static void print_size(void) {
    char b[48]; int n = 0; const char *p = "FONTVIEW-SIZE ";
    while (*p) b[n++] = *p++;
    char t[12]; udec(t, fv_sizes[size_i]); for (int i = 0; t[i]; i++) b[n++] = t[i];
    b[n++] = '\n'; b[n] = 0;
    puts1(b);
}
static int do_action(int kind, int param) {
    if (kind == A_FONT && param >= 0 && param < FV_NFONTS) {
        if (param != sel) { sel = param; print_select(); return 1; }
        return 0;
    }
    if (kind == A_SIZE && param >= 0 && param < FV_SIZES_N) {
        if (param != size_i) { size_i = param; print_size(); return 1; }
        return 0;
    }
    if (kind == A_CLOSE) return 2;
    return 0;
}

/* keycode.h enum values (user code carries no kernel headers) */
#define KC_1 27
#define KC_2 28
#define KC_3 29
#define KC_4 30
#define KC_ENTER 37
#define KC_ESC 38
#define KC_UP 69
#define KC_DOWN 68

static void on_key(u32 code, u32 mods, int *close_req) {
    (void)mods;
    if (code == KC_UP) { if (sel > 0) { sel--; print_select(); } return; }
    if (code == KC_DOWN) { if (sel < FV_NFONTS - 1) { sel++; print_select(); } return; }
    if (code >= KC_1 && code <= KC_4) { do_action(A_SIZE, (int)(code - KC_1)); return; }
    if (code == KC_ESC) { *close_req = 1; return; }
}

#ifndef HOST_TEST
void _start(void) {
    puts1("FONTVIEW start\n");
    selftest();
    /* runtime probe: Noto CJK is file-loaded; the slim test disk does
       not seed /FONT, the install disk does. Report the truth. */
    {
        int fd = file_open_ro("/FONT/NotoSansCJKsc-subset.ttf");
        if (fd < 0) { cjk_file = 0; puts1("FONTVIEW-CJK-FILE absent\n"); }
        else { cjk_file = 1; file_close(fd); puts1("FONTVIEW-CJK-FILE present\n"); }
    }
    int win = gui_open("Font Viewer", 330, 80, WW, WH);
    if (win < 0) { puts1("FONTVIEW nowin\n"); sc1(0, 1); for (;;) { } }
    gwin = win;
    if (canvas_set(win, WW, WH) != 0) puts1("FONTVIEW canvas fail\n");
    draw_all();
    puts1("FONTVIEW-OK window open\n");
    print_select();
    u32 ev[4];
    int r = 0;
    for (;;) {
        r = evwait(win, ev, 10);   /* 100 ms tick */
        if (r < 0 || r == 5) break;
        int acted = 0;
        int close_req = 0;
        if (r == 4 && (ev[3] & 1)) {
            int kind, param;
            if (hit((int)ev[1], (int)ev[2], &kind, &param)) {
                int a = do_action(kind, param);
                if (a == 2) { r = 5; break; }
                acted = a;
            }
        } else if (r == 3 && ev[1] == 1) {
            int before_sel = sel, before_size = size_i;
            on_key(ev[3], ev[2], &close_req);
            if (close_req) { r = 5; break; }
            acted = (sel != before_sel || size_i != before_size) ? 1 : 0;
        }
        if (r == 1) draw_text();
        if (acted) draw_all();
    }
    gui_close(win);
    {
        char b[32]; int n = 0;
        const char *p = "FONTVIEW break r=";
        while (*p) b[n++] = *p++;
        char t[12]; udec(t, r); for (int i = 0; t[i]; i++) b[n++] = t[i];
        b[n++] = '\n'; b[n] = 0;
        puts1(b);
    }
    puts1("FONTVIEW closed\n");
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
