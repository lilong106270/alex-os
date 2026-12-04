/* fontm.h - font metrics abstraction (o175).
   The browser's text metrics (advance, line height, glyph source)
   used to be hard-coded as "Latin 8px, CJK 16px, line height
   16 x scale 1/2" all over browser.c. This layer is the single
   place that knows the bitmap faces; later steps (o176+) swap the
   backend for vector faces without touching the layout code.
   Backend today: Latin font8x16 (8x16 bitmap), CJK cjk table
   (16x16 bitmap). px = font size in px (continuous); the bitmap
   glyphs are nearest-neighbour scaled to (advance x px). */
#ifndef FONTM_H
#define FONTM_H
#include "types.h"
#include "ttf.h"   /* o176: FONT_VECTOR gate + vector glyph API */

/* Advance width in px of one codepoint at font size px. Latin
   (cp < 0x800, incl. the '?' fallback) scales from 8px, CJK from
   16px; a CJK codepoint with no table entry falls back to '?'. */
int font_advance(u32 cp, int px);
/* Line height in px for font size px (== px, clamped >= 1). */
int font_lineheight(int px);
/* Legacy bitmap render scale: px >= 22 ? 2 : 1. Kept for the
   bold double-strike offset and other 1/2-quantized paths. */
int font_scale_for(int px);
/* px width of `cols` half-em columns at font size px (== cols*px/2).
   Columns are the layout unit; this is the single cols->px rule. */
int font_cols_px(int cols, int px);
/* Bitmap glyph for a codepoint (same selection rule as the old
   draw_text_run): Latin table for cp < 0x800, CJK table otherwise,
   '?' fallback. Returns the bitmap rows pointer; *gw = base width
   (8 or 16), *is_cjk = 1 only for a real CJK glyph. */
const unsigned char *font_glyph(u32 cp, int *gw, int *is_cjk);
/* o176: vector glyph for a codepoint at font size px. Returns the
   8-level gray bitmap, or NULL when the codepoint is not vector
   covered (CJK, or not in the Latin subset) -- the caller then
   falls back to the bitmap path. Empty glyphs (space) return a
   non-NULL pointer with *w == 0. *bx/*by = bitmap origin offset
   from the pen position at the line top. FONT_VECTOR=0 builds
   return NULL for everything. */
const u8 *font_vec_glyph(u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv);
/* o178: family-aware variants. fam is the cdelta fam code (1 serif,
   2 sans-serif, 3 monospace; 0/4/5/6 behave as sans). The old names
   are sans-default wrappers for callers with no family context.
   o179: callers pass a famx, not a bare fam code: low byte = the
   generic family code, bits 8..15 = the resolved web-font face id
   (TTF_FACE_WEB_BASE.., 0 = none), bit 16 = weight-exact, bit 17 =
   style-exact. The exactness bits are for draw_text_run (synthesis
   suppression); fontm masks them off. A web face is tried first for
   every codepoint and falls through to the generic chain on a miss. */
int font_advance_fam(u32 cp, int px, int fam);
const u8 *font_vec_glyph_fam(u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv, int fam);

#endif
