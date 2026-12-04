/* fontm.c - font metrics abstraction (o175/o176/o177).
   All metrics derive from the font faces; the layout code
   (browser.c) never hard-codes 8/16/16xscale again. The selection
   rule mirrors the old draw_text_run exactly: cp < 0x800 goes to
   the Latin table (out-of-range -> '?'), otherwise the CJK table
   (miss -> '?' Latin); since o176/o177 the vector faces are tried
   first (family face, then sans, then CJK), with the bitmap faces
   as fallback. o178 adds the Serif/Mono faces. */
#include "types.h"
#include "font.h"
#include "fontm.h"
#include "ttf.h"   /* o176: vector face */

extern const unsigned char *console_cjk_glyph(unsigned int cp);

const unsigned char *font_glyph(u32 cp, int *gw, int *is_cjk) {
    if (cp < 0x800) {
        if (gw) *gw = 8;
        if (is_cjk) *is_cjk = 0;
        return font8x16[(cp >= 32 && cp <= 126) ? (int)cp - 32 : '?' - 32];
    }
    const unsigned char *g = console_cjk_glyph(cp);
    if (g) {
        if (gw) *gw = 16;
        if (is_cjk) *is_cjk = 1;
        return g;
    }
    if (gw) *gw = 8;
    if (is_cjk) *is_cjk = 0;
    return font8x16['?' - 32];
}

#if FONT_VECTOR
/* o178: the Latin-side face for a family. -1 when the face has no
   glyph for cp (e.g. some Greek/Cyrillic codepoints the Serif/Mono
   subsets lack); the caller falls through to the sans face. */
static int font_lat_advance_fam(u32 cp, int px, int fam) {
    if (fam == 1) return ttf_serif_advance(cp, px);
    if (fam == 3) return ttf_mono_advance(cp, px);
    return ttf_advance(cp, px);
}
/* o179: famx decode. The web face id rides bits 8..15; the generic
   family code is the low byte (0 behaves as sans, as before). */
static int font_web_face(int famx) {
    int web = (famx >> 8) & 0xFF;
    if (web >= TTF_FACE_WEB_BASE && web < TTF_FACE_WEB_BASE + TTF_WEB_MAX)
        return web;
    return 0;
}
#endif

int font_advance_fam(u32 cp, int px, int fam) {
    if (px < 1) px = 1;
#if FONT_VECTOR
    /* o179: a resolved web face is tried first for every codepoint
       (it may be a CJK web font too); a miss falls through to the
       generic chain below. fam here is a famx: low byte = generic
       family code, bits 8..15 = web face id. */
    {
        int web = font_web_face(fam);
        if (web) { int a = ttf_web_advance(web, cp, px); if (a >= 0) return a; }
        fam = fam & 0xFF;
    }
    /* o176/o177/o178: vector advance from hmtx when a face covers
       the codepoint. cp < 0x800: family face, then sans face, then
       CJK (it covers symbols the Latin subsets lack, e.g. U+2014).
       cp >= 0x800: CJK vector first (family-independent).
       A miss on every vector face falls through to the bitmap
       advance (same '?' fallback geometry as before). */
    if (cp < 0x800) {
        int a = font_lat_advance_fam(cp, px, fam);
        if (a >= 0) return a;
        if (fam == 1 || fam == 3) { a = ttf_advance(cp, px); if (a >= 0) return a; }
        a = ttf_cjk_advance(cp, px);
        if (a >= 0) return a;
    } else {
        int a = ttf_cjk_advance(cp, px);
        if (a >= 0) return a;
    }
#endif
    if (cp < 0x800) return (8 * px + 8) / 16;
    if (console_cjk_glyph(cp)) return px;
    return (8 * px + 8) / 16;
}

int font_advance(u32 cp, int px) {
    return font_advance_fam(cp, px, 2);
}

#if FONT_VECTOR
static const u8 *font_lat_glyph_fam(u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv, int fam) {
    if (fam == 1) return ttf_serif_glyph(cp, px, w, h, bx, by, adv);
    if (fam == 3) return ttf_mono_glyph(cp, px, w, h, bx, by, adv);
    return ttf_glyph(cp, px, w, h, bx, by, adv);
}

const u8 *font_vec_glyph_fam(u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv, int fam) {
    const u8 *g;
    /* o179: web face first (any codepoint); fam is a famx here. */
    {
        int web = font_web_face(fam);
        if (web) { g = ttf_web_glyph(web, cp, px, w, h, bx, by, adv); if (g) return g; }
        fam = fam & 0xFF;
    }
    /* o177/o178: same dispatch order as font_advance -- family
       face, then sans face, then CJK for cp < 0x800; CJK directly
       for cp >= 0x800. NULL means no vector face covers cp and the
       caller falls back to bitmap. */
    if (cp < 0x800) {
        g = font_lat_glyph_fam(cp, px, w, h, bx, by, adv, fam);
        if (g) return g;
        if (fam == 1 || fam == 3) { g = ttf_glyph(cp, px, w, h, bx, by, adv); if (g) return g; }
        return ttf_cjk_glyph(cp, px, w, h, bx, by, adv);
    }
    return ttf_cjk_glyph(cp, px, w, h, bx, by, adv);
}

const u8 *font_vec_glyph(u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv) {
    return font_vec_glyph_fam(cp, px, w, h, bx, by, adv, 2);
}
#else
const u8 *font_vec_glyph_fam(u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv, int fam) {
    (void)cp; (void)px; (void)w; (void)h; (void)bx; (void)by; (void)adv; (void)fam;
    return 0;
}

const u8 *font_vec_glyph(u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv) {
    (void)cp; (void)px; (void)w; (void)h; (void)bx; (void)by; (void)adv;
    return 0;
}
#endif

int font_lineheight(int px) {
    return px < 1 ? 1 : px;
}

int font_scale_for(int px) {
    return px >= 22 ? 2 : 1;
}

int font_cols_px(int cols, int px) {
    if (px < 1) px = 1;
    return cols * px / 2;
}
