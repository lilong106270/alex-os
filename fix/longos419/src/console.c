#include "types.h"
#include "font.h"
#include "cjk_font.h"

/* CJK glyph lookup: binary search the sorted codepoint table. */
static const unsigned char *cjk_lookup(unsigned int cp) {
    int lo = 0, hi = CJK_N - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (cjk_cp[mid] == cp) return cjk_bits[mid];
        if (cjk_cp[mid] < cp) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}

static volatile u32 *fb;
static u64 pitch, width, height;
static u32 bg_color = 0x00101820;
/* Some firmware offers only RGB GOP modes (PixelFormat 0) while the
   kernel's color constants are BGR (format 1, the common case). When
   efi_main finds itself on an RGB framebuffer it sets this flag and
   every pixel write swaps R/B once per call (all writers take a
   single color). bg_color is stored pre-swapped via set_bg/clear so
   console_text's cell fill stays consistent. */
static bool fb_swap;
void console_set_fb_swap(bool on) { fb_swap = on; }
/* o148/o149: damage tracking. Every writer marks the rect it
   touched; virtio_gpu_flush() transfers only those rects (or skips
   when empty). o149: a dirty-rect LIST, not one bounding box -
   o148's single box unioned the clock strip, the terminal cursor
   cell and the taskbar clock (scattered across the screen) into one
   880x798 rect, so idle beats still transferred 69-98% of the
   frame. Separate rects stay separate: the same beat now transfers
   3 small rects. Slots merge when they overlap or touch; on
   overflow the list collapses to one bounding box (correct, just
   coarser). Updates are plain u64 stores (single-word stores are
   atomic on x86-64); a concurrent expansion can in theory lose one
   side's update, and take-and-clear can in theory clear a mark that
   landed mid-flush - both self-heal within one desktop beat. */
#define DIRTY_MAX 16
typedef struct { u64 x0, y0, x1, y1; } drect_t;
static drect_t d_rects[DIRTY_MAX]; static u32 d_n;
static bool rects_overlap(u64 ax0, u64 ay0, u64 ax1, u64 ay1, u64 bx0, u64 by0, u64 bx1, u64 by1) {
    return !(ax1 + 1 < bx0 || bx1 + 1 < ax0 || ay1 + 1 < by0 || by1 + 1 < ay0);
}
static void mark_dirty(u64 x, u64 y, u64 w, u64 h) {
    if (!w || !h || x >= width || y >= height) return;
    u64 x1 = x + w - 1, y1 = y + h - 1;
    if (x1 >= width) x1 = width - 1;
    if (y1 >= height) y1 = height - 1;
    for (u32 i = 0; i < d_n; i++) {
        drect_t *r = &d_rects[i];
        if (rects_overlap(r->x0, r->y0, r->x1, r->y1, x, y, x1, y1)) {
            if (x < r->x0) r->x0 = x; if (y < r->y0) r->y0 = y;
            if (x1 > r->x1) r->x1 = x1; if (y1 > r->y1) r->y1 = y1;
            return;
        }
    }
    if (d_n < DIRTY_MAX) { d_rects[d_n].x0 = x; d_rects[d_n].y0 = y; d_rects[d_n].x1 = x1; d_rects[d_n].y1 = y1; d_n++; return; }
    drect_t *r = &d_rects[0];
    if (x < r->x0) r->x0 = x; if (y < r->y0) r->y0 = y;
    if (x1 > r->x1) r->x1 = x1; if (y1 > r->y1) r->y1 = y1;
    for (u32 i = 1; i < d_n; i++) {
        if (d_rects[i].x0 < r->x0) r->x0 = d_rects[i].x0;
        if (d_rects[i].y0 < r->y0) r->y0 = d_rects[i].y0;
        if (d_rects[i].x1 > r->x1) r->x1 = d_rects[i].x1;
        if (d_rects[i].y1 > r->y1) r->y1 = d_rects[i].y1;
    }
    d_n = 1;
}
/* o149: scroll a pixel region up by dy pixels (for the tty newline
   path, which used to repaint every visible row). The memmove is
   done in-place top-down (source rows are above the destination
   rows, so no overlap hazard), the vacated bottom strip is filled
   with bg, and the whole region is marked damaged once. */
void console_scroll_up(u64 x, u64 y, u64 w, u64 h, u64 dy) {
    if (!fb || dy >= h || !w || !h) return;
    mark_dirty(x, y, w, h);
    u64 stride = pitch / 4;
    for (u64 yy = y; yy + dy < y + h; ++yy)
        for (u64 xx = x; xx < x + w && xx < width; ++xx)
            fb[yy * stride + xx] = fb[(yy + dy) * stride + xx];
    for (u64 yy = y + h - dy; yy < y + h && yy < height; ++yy)
        for (u64 xx = x; xx < x + w && xx < width; ++xx)
            fb[yy * stride + xx] = bg_color;
}
u32 console_take_dirty(u64 *xs, u64 *ys, u64 *ws, u64 *hs, u32 max) {
    u32 n = d_n < max ? d_n : max;
    for (u32 i = 0; i < n; i++) {
        if (xs) xs[i] = d_rects[i].x0; if (ys) ys[i] = d_rects[i].y0;
        if (ws) ws[i] = d_rects[i].x1 - d_rects[i].x0 + 1;
        if (hs) hs[i] = d_rects[i].y1 - d_rects[i].y0 + 1;
    }
    d_n = 0; return n;
}
static u32 swz(u32 c) { return fb_swap ? (c & 0xff00ff00u) | ((c & 0xffu) << 16) | ((c >> 16) & 0xffu) : c; }

void console_init(u64 base, u64 p, u64 w, u64 h) {
    fb = (volatile u32 *)(uptr)base;
    pitch = p;
    width = w;
    height = h;
    mark_dirty(0, 0, w, h);   /* first flush after repoint is a full frame */
}

u32 console_bg(void) { return swz(bg_color); }   /* stored swapped; report logical */
void console_set_bg(u32 color) { bg_color = swz(color); }
const unsigned char *console_cjk_glyph(unsigned int cp) { return cjk_lookup(cp); }
u64 console_width(void) { return width; }
u64 console_height(void) { return height; }

void console_clear(u32 color) {
    if (!fb) return;
    mark_dirty(0, 0, width, height);
    bg_color = swz(color);
    u64 stride = pitch / 4;
    for (u64 y = 0; y < height; ++y)
        for (u64 x = 0; x < width; ++x)
            fb[y * stride + x] = bg_color;
}

/* Filled rectangle (desktop/gfx primitive). */
void console_fill_rect(u64 x, u64 y, u64 w, u64 h, u32 color) {
    if (!fb) return;
    mark_dirty(x, y, w, h);
    color = swz(color);
    u64 stride = pitch / 4;
    for (u64 yy = y; yy < y + h && yy < height; ++yy)
        for (u64 xx = x; xx < x + w && xx < width; ++xx)
            fb[yy * stride + xx] = color;
}

u32 console_get_pixel(u64 x, u64 y) {
    if (!fb || x >= width || y >= height) return 0;
    return fb[y * (pitch / 4) + x];
}
void console_put_pixel(u64 x, u64 y, u32 color) {
    if (!fb || x >= width || y >= height) return;
    mark_dirty(x, y, 1, 1);
    fb[y * (pitch / 4) + x] = swz(color);
}
/* Step 3 (sandbox-lx): copy one row of logical 0x00RRGGBB pixels
   into the framebuffer. The caller passes pixels already in logical
   colour space (same as img_t.px); swz() is applied per pixel, as in
   console_fill_rect. Clips the row to the screen; marks dirty once. */
void console_blit_row(u64 x, u64 y, u64 w, const u32 *px) {
    u64 stride, i, n;
    if (!fb || y >= height || !w || !px) return;
    if (x >= width) return;
    n = w;
    if (x + n > width) n = width - x;
    stride = pitch / 4;
    mark_dirty(x, y, n, 1);
    for (i = 0; i < n; i++) fb[y * stride + x + i] = swz(px[i]);
}

/* o176: blend one antialiased glyph pixel over the background.
   level 0..7 (0 = transparent, 7 = solid fg). Blending is done in
   logical colour space: the stored pixel is swz()ed back to logical,
   mixed per channel, then swz()ed again for storage. */
void console_blend_pixel(u64 x, u64 y, u32 color, int level) {
    if (!fb || x >= width || y >= height || level <= 0) return;
    if (level >= 7) { console_put_pixel(x, y, color); return; }
    {
        u64 stride = pitch / 4;
        u32 bg = swz(fb[y * stride + x]);   /* stored -> logical */
        u32 r = ((color >> 16) & 0xffu) * (u32)level + ((bg >> 16) & 0xffu) * (u32)(7 - level);
        u32 g = ((color >> 8) & 0xffu) * (u32)level + ((bg >> 8) & 0xffu) * (u32)(7 - level);
        u32 b = (color & 0xffu) * (u32)level + (bg & 0xffu) * (u32)(7 - level);
        u32 out = (((r / 7) & 0xffu) << 16) | (((g / 7) & 0xffu) << 8) | ((b / 7) & 0xffu);
        mark_dirty(x, y, 1, 1);
        fb[y * stride + x] = swz(out);
    }
}

/* Real 8x16 Terminus glyphs, cell advance 8, background-filled cells.
   O12: UTF-8 sequences decode to codepoints and draw from the 16x16
   CJK bitmap font (advance 16); unknown codepoints and malformed
   sequences fall back to '?' at advance 8. Pure-ASCII strings render
   exactly as before. */
void console_text(u64 x, u64 y, const char *s, u32 color) {
    if (!fb || !s) return;
    { u64 x0 = x, n = 0; while (s[n]) { n += ((u8)s[n] >= 0x80) ? 16 : 8; } mark_dirty(x0, y, n, 16); }
    u64 stride = pitch / 4;
    u32 fg = swz(color);
    while (*s) {
        u8 ch = (u8)*s;
        if (ch >= 0x80) {
            u32 cp = 0; int n = 1; bool ok = true;
            if ((ch & 0xE0) == 0xC0) { cp = ch & 0x1F; n = 2; }
            else if ((ch & 0xF0) == 0xE0) { cp = ch & 0x0F; n = 3; }
            else if ((ch & 0xF8) == 0xF0) { cp = ch & 0x07; n = 4; }
            else ok = false;
            for (int i = 1; i < n && ok; i++) {
                u8 c2 = (u8)s[i];
                if ((c2 & 0xC0) != 0x80) ok = false;
                else cp = (cp << 6) | (c2 & 0x3F);
            }
            const unsigned char *g = ok ? cjk_lookup(cp) : 0;
            if (g) {
                for (u64 yy = 0; yy < 16; ++yy) {
                    if (y + yy >= height) break;
                    u32 row = ((u32)g[yy * 2] << 8) | g[yy * 2 + 1];
                    for (u64 xx = 0; xx < 16; ++xx) {
                        if (x + xx >= width) break;
                        fb[(y + yy) * stride + x + xx] = (row & (0x8000u >> xx)) ? fg : bg_color;
                    }
                }
                s += n; x += 16;
                continue;
            }
            ch = '?';   /* malformed or not in the font: one '?' per byte */
        }
        s++;
        const unsigned char *g = (ch >= 32 && ch <= 126) ? font8x16[ch - 32] : font8x16['?' - 32];
        for (u64 yy = 0; yy < 16; ++yy) {
            if (y + yy >= height) break;
            u8 bits = g[yy];
            for (u64 xx = 0; xx < 8; ++xx) {
                if (x + xx >= width) break;
                fb[(y + yy) * stride + x + xx] = (bits & (0x80 >> xx)) ? fg : bg_color;
            }
        }
        x += 8;
    }
}
