/* ttf.h - minimal TrueType parser + scanline rasterizer (o176/o177).
   Two vector faces for the browser: cmap (format 4/12), glyf
   (simple + composite, quadratic Beziers), hmtx advances, and a
   (face,cp,px) LRU glyph cache. No hinting, no WOFF, no CFF, no kerning.
   Face 0 (Latin): the embedded DejaVu Sans subset in dejavu_ttf.h
   (ASCII + Latin-1 + Greek + Cyrillic, 52,768 B).
   Faces 2/3 (o178): the embedded DejaVu Serif / DejaVu Sans Mono
   subsets (dejavu_serif_ttf.h 47,812 B, dejavu_mono_ttf.h 32,068 B;
   same codepoint coverage as face 0). Cursive/fantasy have no face
   and fall back to face 0 (see fontm.c); the CJK face is shared by
   all families (no serif CJK face exists in this step).
   Face 1 (CJK, o177): Noto Sans CJK SC subset, loaded at runtime
   from TTF_CJK_PATH on the system volume (install-seeded, see
   install.c font_seed()); missing/unparseable -> the bitmap CJK
   face (cjk_font.h) is the fallback, never a crash.
   FONT_VECTOR is the compile-time gate (same #define-gate pattern
   as D36_OVERLAY / USB_DIAG_OVERLAY): 0 falls back to the o175
   bitmap faces everywhere (fontm.c checks it too). */
#ifndef TTF_H
#define TTF_H
#include "types.h"

#ifndef FONT_VECTOR
#define FONT_VECTOR 1
#endif

/* Runtime CJK vector face: install-seeded file on the system volume.
   Shared with install.c (font_seed) and tools/make_ext2_root.py. */
#define TTF_CJK_PATH "/FONT/NotoSansCJKsc-subset.ttf"
/* Read cap for the CJK face file: the GB2312 subset is ~1.95 MB;
   the cap leaves headroom for a larger subset without touching the
   parser (a file over the cap fails the load, bitmap fallback). */
#define TTF_CJK_CAP (4u * 1024u * 1024u)

/* Parse the embedded Latin face once (magic-cookie guarded); 1 if usable. */
int ttf_ready(void);
/* ---- Serif / Mono faces (o178) ---- */
/* Parse the embedded Serif / Mono face once (magic-cookie guarded);
   1 if usable. Advance / glyph: same contract as the Latin pair. */
int ttf_serif_ready(void);
int ttf_serif_advance(u32 cp, int px);
const u8 *ttf_serif_glyph(u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv);
int ttf_mono_ready(void);
int ttf_mono_advance(u32 cp, int px);
const u8 *ttf_mono_glyph(u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv);
/* hmtx advance of cp at font size px (px clamped 1..64), or -1 when
   the face has no glyph for cp. Pure table lookup, no rasterizing. */
int ttf_advance(u32 cp, int px);
/* Rasterized grayscale glyph, levels 0..7, row-major w*h bytes.
   NULL iff cp has no glyph (caller falls back to the bitmap '?').
   Empty glyphs (e.g. space) return a non-NULL sentinel with
   w==0/h==0 (no ink, valid advance). bx/by = bitmap origin offset from the pen
   position at the line top (bx/by may be negative); adv = advance. */
const u8 *ttf_glyph(u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv);

/* ---- CJK face (o177) ---- */
/* Lazy-load the CJK face on first call (kernel: fs_read_file the
   seeded file once; a missing/unparseable file logs one line and
   stays failed, so the bitmap fallback is stable). Host test:
   returns whether a face was attached. 1 if usable. */
int ttf_cjk_ready(void);
/* Parse an in-memory TTF buffer as the CJK face (host test entry;
   the kernel uses the lazy file load instead). 1 on success. */
int ttf_cjk_attach(const u8 *buf, u64 len);
/* CJK-face advance / glyph: same contract as the Latin pair, -1 /
   NULL when the CJK face has no glyph for cp (caller falls back). */
int ttf_cjk_advance(u32 cp, int px);
const u8 *ttf_cjk_glyph(u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv);

/* ---- Web fonts (o179) ---- */
/* Registry of @font-face faces: up to TTF_WEB_MAX heap-owned TTF
   buffers parsed by the same face_parse() as the system faces.
   Face ids TTF_FACE_WEB_BASE..: the glyph cache keys on face id,
   so a web face never aliases a system face. The registry is
   process-lifetime (not per-document): a font loaded for one page
   stays usable under the same family name on later pages; a later
   @font-face with the same (name,weight,style) but different bytes
   takes a fresh slot and lookup prefers the newest, so the cache
   can never serve glyphs rasterized from superseded bytes. */
#define TTF_FACE_WEB_BASE 4
#define TTF_WEB_MAX 8
/* Single web-font file cap (o175 assessment): over-cap files are
   refused at fetch time and the page falls back to system faces. */
#define TTF_WEB_CAP (1024u * 1024u)
/* Parse buf (heap-owned by the caller; kept for the face's
   lifetime, never freed -- same as the CJK face) as a web face
   named `name` with @font-face weight/style (0 = unspecified).
   Returns the face id (TTF_FACE_WEB_BASE..), or -1 when the
   registry is full, the file does not parse, or FONT_VECTOR=0.
   Name is matched case-insensitively; truncated to 47 chars. */
int ttf_web_attach(const char *name, int weight, int style, const u8 *buf, u64 len);
/* Find the best face for (name, weight, style): exact weight+style,
   then weight-only, then style-only, then any face of that name;
   most recently attached wins inside a tier. Returns the face id
   or -1. *wexact / *sexact (when non-NULL) report whether the match
   was exact on that axis -- the renderer suppresses synthetic
   bold/italic only on an exact match (a true bold/italic face). */
int ttf_web_lookup(const char *name, int weight, int style, int *wexact, int *sexact);
int ttf_web_advance(int face_id, u32 cp, int px);
const u8 *ttf_web_glyph(int face_id, u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv);
int ttf_web_count(void);

/* Print "[FONT] vec ..." stats (hex, codebase style) iff the
   counters changed since the last print. */
void ttf_stats_print(void);
u32 ttf_cache_hits(void);
u32 ttf_cache_miss(void);
u32 ttf_cache_bytes(void);

/* N4 (developer platform v1): the glyph cache + rasterizer scratch in
   ttf.c are single static instances, and face_glyph returns a pointer
   into a cache entry that a concurrent caller can evict (kfree). The
   browser's draw_text_run (shell-thread family) and the desktop's
   gui_text2 (native-process syscall context) are two genuinely
   concurrent consumers, so both wrap their glyph consumption in this
   leaf spinlock. IRQ-saving; never held across a sleep (console pixel
   writes only touch the framebuffer + dirty marks). No-op in the
   TTF_HOST_TEST build. */
u64 ttf_lock(void);
void ttf_unlock(u64 flags);

#endif
