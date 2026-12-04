/* ttf.c - minimal TrueType parser + scanline rasterizer (o176/o177).
   Design (see results/o176-report.md for the full account):
   - Two faces share one parser/rasterizer/cache (o177): face 0 is
     the embedded DejaVu Sans subset (dejavu_ttf.h); face 1 is the
     Noto Sans CJK SC subset, loaded at runtime from TTF_CJK_PATH
     (install-seeded /FONT file; missing/unparseable -> the caller
     falls back to the o175 bitmap faces, fail-safe, no crash path).
     Per-face state lives in ttf_face_t; the rasterizer edge buffer
     and the glyph cache are shared (the cache is keyed by
     (face,cp,px), so the two faces can never alias an entry).
   - Scale is px/unitsPerEm; the baseline sits at line-top +
     ascent*px/upem.
   - Grayscale is 8 levels (0..7): 3 vertical sub-rows per pixel
     row, exact horizontal coverage per sub-row, non-zero winding.
   - Cache: (face,cp,px) -> rasterized bitmap, LRU, bitmap bytes capped
     at 1 MiB. Rasterizing happens once per (face,cp,px); rendering is a
     plain blit afterwards. All table reads are bounds-checked;
     any parse failure makes the face's ready() 0 and the browser falls
     back to the o175 bitmap faces (fail-safe, no crash path).
   - No floating point anywhere: device coordinates are integers
     in 1/64 px units. No hinting, no kerning, no WOFF/CFF. */
#include "types.h"
#include "dejavu_ttf.h"
#include "dejavu_serif_ttf.h" /* o178 */
#include "dejavu_mono_ttf.h"  /* o178 */
#include "ttf.h"

#ifdef TTF_HOST_TEST
#include <stdlib.h>
#include <stdio.h>
static void *kmalloc(u64 n) { return malloc((size_t)n); }
static void kfree(void *p) { free(p); }
static u64 sched_ticks_count(void) { return 0; }
static void serial_text(const char *s) { fputs(s, stdout); }
static void serial_hex32(u32 v) { printf("%08X", v); }
#else
#include "memory.h"
#include "serial.h"
#include "sched.h"
#include "fs.h"
#include "spinlock.h"
static spinlock_t ttf_vec_lock;
#ifndef SBX_LX
u64 ttf_lock(void) { return spin_lock(&ttf_vec_lock); }
void ttf_unlock(u64 flags) { spin_unlock(&ttf_vec_lock, flags); }
#endif
#endif
#if defined(TTF_HOST_TEST) || defined(SBX_LX)
/* SBX_LX (userspace LX renderer): the IRQ-save spinlock's cli/sti is
   privileged in ring 3 -- a fresh renderer build faulted #GP at the
   first text draw (atom-crash-hunt ctrl-1, 2026-11-24). In the LX
   process all ttf use is the renderer's own draw path under js_lock,
   and the pre-lock renderer ran lock-free, so the no-op is correct
   there; the kernel build keeps the real spinlock. */
u64 ttf_lock(void) { return 0; }
void ttf_unlock(u64 flags) { (void)flags; }
#endif

/* ---- big-endian readers (bounds-checked) ---- */
static int rd16(const u8 *p, u64 off, u64 len, u32 *out) {
    if (off + 2 > len) return 0;
    *out = ((u32)p[off] << 8) | p[off + 1];
    return 1;
}
static int rd16s(const u8 *p, u64 off, u64 len, int *out) {
    u32 v;
    if (!rd16(p, off, len, &v)) return 0;
    *out = (int)(short)v;
    return 1;
}
static int rd32(const u8 *p, u64 off, u64 len, u32 *out) {
    if (off + 4 > len) return 0;
    *out = ((u32)p[off] << 24) | ((u32)p[off + 1] << 16) |
           ((u32)p[off + 2] << 8) | p[off + 3];
    return 1;
}
static int rdtag(const u8 *p, u64 off, u64 len, u32 *out) {
    return rd32(p, off, len, out);
}

/* ---- parsed face state (o177: two faces, one parser) ---- */
/* .data magic: the loader copies .data but .bss is NOT guaranteed
   zeroed on this boot chain (o139), so the "parsed?" state lives
   behind an explicit magic cookie, same pattern as o165 sf_win.
   The face structs carry their magic in .data via the explicit
   initializers below (a bare static struct would land in .bss). */
#define TTF_MAGIC_UNTRIED 0x46544C54u /* "FTLT" */
#define TTF_MAGIC_PARSED  0x46544C55u
#define TTF_MAGIC_FAILED  0x46544C46u

typedef struct {
    const u8 *base;
    u64 len;
    u32 upem, ascent, descent, num_glyphs;
    u32 idx_to_loc_fmt, num_hmetrics;
    u64 cmap, head, maxp, hhea, hmtx, loca, glyf;
    u64 cmap4, cmap12; /* 0 when the format is absent */
    u32 magic;
} ttf_face_t;

static ttf_face_t ttf_lat = { .magic = TTF_MAGIC_UNTRIED };
static ttf_face_t ttf_cjk = { .magic = TTF_MAGIC_UNTRIED };
static ttf_face_t ttf_serif = { .magic = TTF_MAGIC_UNTRIED }; /* o178 */
static ttf_face_t ttf_mono = { .magic = TTF_MAGIC_UNTRIED };  /* o178 */
#define TTF_FACE_LAT 0
#define TTF_FACE_CJK 1
#define TTF_FACE_SERIF 2 /* o178 */
#define TTF_FACE_MONO 3  /* o178 */

/* Find a table by tag; returns 0 when missing/out of range. */
static int face_find_table(ttf_face_t *f, u32 tag, u64 *off_out) {
    u32 ntab;
    if (!rd16(f->base, 4, f->len, &ntab)) return 0;
    if (ntab > 64) return 0;
    for (u32 i = 0; i < ntab; i++) {
        u64 rec = 12 + (u64)i * 16;
        u32 t, off, len;
        if (!rdtag(f->base, rec, f->len, &t)) return 0;
        if (!rd32(f->base, rec + 8, f->len, &off)) return 0;
        if (!rd32(f->base, rec + 12, f->len, &len)) return 0;
        if (t == tag) {
            if ((u64)off + len > f->len) return 0;
            *off_out = off;
            return 1;
        }
    }
    return 0;
}

static int face_parse(ttf_face_t *f, const u8 *base, u64 len) {
    u32 v;
    f->base = base;
    f->len = len;
    f->cmap4 = f->cmap12 = 0;
    if (!rd32(f->base, 0, f->len, &v) || v != 0x00010000u) return 0;
    if (!face_find_table(f, 0x68656164u /*head*/, &f->head)) return 0;
    if (!face_find_table(f, 0x6D617870u /*maxp*/, &f->maxp)) return 0;
    if (!face_find_table(f, 0x68686561u /*hhea*/, &f->hhea)) return 0;
    if (!face_find_table(f, 0x686D7478u /*hmtx*/, &f->hmtx)) return 0;
    if (!face_find_table(f, 0x6C6F6361u /*loca*/, &f->loca)) return 0;
    if (!face_find_table(f, 0x676C7966u /*glyf*/, &f->glyf)) return 0;
    if (!face_find_table(f, 0x636D6170u /*cmap*/, &f->cmap)) return 0;
    if (!rd16(f->base, f->head + 18, f->len, &f->upem) || !f->upem) return 0;
    if (!rd16(f->base, f->head + 50, f->len, &f->idx_to_loc_fmt)) return 0;
    if (f->idx_to_loc_fmt > 1) return 0;
    if (!rd16(f->base, f->maxp + 4, f->len, &f->num_glyphs)) return 0;
    if (!f->num_glyphs) return 0;
    if (!rd16(f->base, f->hhea + 4, f->len, &f->ascent)) return 0;
    if (!rd16(f->base, f->hhea + 6, f->len, &f->descent)) return 0;
    if (!rd16(f->base, f->hhea + 34, f->len, &f->num_hmetrics)) return 0;
    if (!f->num_hmetrics) return 0;
    /* cmap: scan subtables, prefer format 12, else format 4. */
    {
        u32 nsub;
        if (!rd16(f->base, f->cmap + 2, f->len, &nsub)) return 0;
        if (nsub > 32) return 0;
        for (u32 i = 0; i < nsub; i++) {
            u64 rec = f->cmap + 4 + (u64)i * 8;
            u32 suboff;
            u16 fmt;
            u32 fl;
            if (!rd32(f->base, rec + 4, f->len, &suboff)) return 0;
            if (f->cmap + suboff + 2 > f->len) continue;
            if (!rd16(f->base, f->cmap + suboff, f->len, &fl)) continue;
            fmt = (u16)fl;
            if (fmt == 12 && !f->cmap12) f->cmap12 = f->cmap + suboff;
            if (fmt == 4 && !f->cmap4) f->cmap4 = f->cmap + suboff;
        }
    }
    if (!f->cmap4 && !f->cmap12) return 0;
    return 1;
}

int ttf_ready(void) {
    if (ttf_lat.magic == TTF_MAGIC_UNTRIED) {
        int ok = face_parse(&ttf_lat, dejavu_ttf, dejavu_ttf_len);
        ttf_lat.magic = ok ? TTF_MAGIC_PARSED : TTF_MAGIC_FAILED;
    }
    return ttf_lat.magic == TTF_MAGIC_PARSED;
}

/* ---- CJK face load (o177) ---- */
static u8 *ttf_cjk_buf; /* heap-owned file bytes; never freed (face lifetime = boot) */
static u64 ttf_cjk_buflen;

int ttf_cjk_attach(const u8 *buf, u64 len) {
    if (!buf || !len) return 0;
    int ok = face_parse(&ttf_cjk, buf, len);
    ttf_cjk.magic = ok ? TTF_MAGIC_PARSED : TTF_MAGIC_FAILED;
    return ok;
}

int ttf_cjk_ready(void) {
    if (ttf_cjk.magic == TTF_MAGIC_PARSED) return 1;
    if (ttf_cjk.magic != TTF_MAGIC_UNTRIED) return 0;
#ifdef TTF_HOST_TEST
    /* Host test drives the face via ttf_cjk_attach(); no file load. */
    return 0;
#else
    /* Kernel: one lazy load attempt from the install-seeded file.
       Missing/unparseable/oversize stays FAILED (bitmap fallback);
       the attempt is never retried, so the fallback is stable.
       The read runs in browser (layout/render) context, which
       already calls fs_read_file for file:// pages (browser.c),
       so the fs_lock nesting matches existing practice. */
    ttf_cjk.magic = TTF_MAGIC_FAILED; /* attempted from here on */
    ttf_cjk_buf = (u8 *)kmalloc(TTF_CJK_CAP);
    if (!ttf_cjk_buf) {
        serial_text("[FONT] cjk unavailable (no heap, bitmap fallback)\r\n");
        return 0;
    }
    {
        u64 got = 0;
        if (!fs_read_file(TTF_CJK_PATH, ttf_cjk_buf, TTF_CJK_CAP, &got) || !got) {
            kfree(ttf_cjk_buf); ttf_cjk_buf = 0;
            serial_text("[FONT] cjk unavailable (no file, bitmap fallback)\r\n");
            return 0;
        }
        ttf_cjk_buflen = got;
    }
    if (!face_parse(&ttf_cjk, ttf_cjk_buf, ttf_cjk_buflen)) {
        kfree(ttf_cjk_buf); ttf_cjk_buf = 0;
        serial_text("[FONT] cjk parse failed (bitmap fallback)\r\n");
        return 0;
    }
    ttf_cjk.magic = TTF_MAGIC_PARSED;
    serial_text("[FONT] cjk loaded bytes=");
    serial_hex32((u32)ttf_cjk_buflen);
    serial_text(" glyphs=");
    serial_hex32(ttf_cjk.num_glyphs);
    serial_text("\r\n");
    return 1;
#endif
}

/* ---- Web-font registry (o179) ---- */
/* Forward declarations: the registry sits above the face helpers. */
static int face_advance(ttf_face_t *f, u32 cp, int px);
static const u8 *face_glyph(ttf_face_t *f, int face_id, u32 cp, int px,
                            int *w, int *h, int *bx, int *by, int *adv);
typedef struct {
    char name[48];
    short weight, style; /* 0 = unspecified in the @font-face rule */
    const u8 *buf;
    u64 len;
    ttf_face_t face;
    u32 magic;
} ttf_web_t;
/* .data magic per slot (same .bss-is-not-zeroed discipline as the
   system faces): a slot is usable only with magic == PARSED. */
static ttf_web_t ttf_web[TTF_WEB_MAX] = {
    { .magic = TTF_MAGIC_UNTRIED }, { .magic = TTF_MAGIC_UNTRIED },
    { .magic = TTF_MAGIC_UNTRIED }, { .magic = TTF_MAGIC_UNTRIED },
    { .magic = TTF_MAGIC_UNTRIED }, { .magic = TTF_MAGIC_UNTRIED },
    { .magic = TTF_MAGIC_UNTRIED }, { .magic = TTF_MAGIC_UNTRIED },
};

static int web_name_eq(const char *a, const char *b) {
    int i = 0;
    while (a[i] && b[i]) {
        char ca = a[i], cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) return 0;
        i++;
    }
    return a[i] == b[i];
}

static int web_bytes_eq(const u8 *a, const u8 *b, u64 len) {
    u64 i;
    for (i = 0; i < len; i++) if (a[i] != b[i]) return 0;
    return 1;
}

/* o179: FNV-1a 32-bit hash of a font file, for attach/dedup forensics
   (run1: re-fetched bytes may differ from the first fetch -- Type I). */
static u32 web_fnv(const u8 *b, u64 len) {
    u32 h = 2166136261u;
    u64 i;
    for (i = 0; i < len; i++) { h ^= b[i]; h *= 16777619u; }
    return h;
}

int ttf_web_count(void) {
    int n = 0, i;
    for (i = 0; i < TTF_WEB_MAX; i++)
        if (ttf_web[i].magic == TTF_MAGIC_PARSED) n++;
    return n;
}

int ttf_web_attach(const char *name, int weight, int style, const u8 *buf, u64 len) {
    int i, slot = -1;
    if (!name || !name[0] || !buf || !len) return -1;
#if !FONT_VECTOR
    (void)weight; (void)style;
    return -1; /* gate build: web fonts are inert, bitmap fallback */
#else
    if (weight < 0) weight = 0;
    if (weight > 900) weight = 900;
    if (style < 0) style = 0;
    if (style > 3) style = 3;
    /* CSS descriptor defaults: no font-weight -> 400, no
       font-style -> normal(1); normalize so exact matching works. */
    if (!weight) weight = 400;
    if (!style) style = 1;
    /* Same key + same bytes: reuse the slot (a page re-declaring its
       fonts on every navigation must not churn the registry). */
    for (i = 0; i < TTF_WEB_MAX; i++) {
        if (ttf_web[i].magic != TTF_MAGIC_PARSED) continue;
        if (ttf_web[i].weight != weight || ttf_web[i].style != style) continue;
        if (!web_name_eq(ttf_web[i].name, name)) continue;
        if (ttf_web[i].len == len && web_bytes_eq(ttf_web[i].buf, buf, len)) {
            serial_text("[FONT] webfont reuse name=");
            serial_text(name);
            serial_text(" face=");
            serial_hex32((u32)(TTF_FACE_WEB_BASE + i));
            serial_text(" hash=");
            serial_hex32(web_fnv(buf, len));
            serial_text("\r\n");
            return TTF_FACE_WEB_BASE + i;
        }
        if (web_name_eq(ttf_web[i].name, name) && ttf_web[i].weight == weight
                && ttf_web[i].style == style) {
            /* same key, different bytes: the re-fetch was corrupted in
               transit (Type I) -- the old slot stays, a fresh slot is
               taken below, and the hash pair proves which it was. */
            serial_text("[FONT] webfont bytes-differ name=");
            serial_text(name);
            serial_text(" face=");
            serial_hex32((u32)(TTF_FACE_WEB_BASE + i));
            serial_text(" oldhash=");
            serial_hex32(web_fnv(ttf_web[i].buf, ttf_web[i].len));
            serial_text(" newhash=");
            serial_hex32(web_fnv(buf, len));
            serial_text("\r\n");
        }
    }
    for (i = 0; i < TTF_WEB_MAX; i++)
        if (ttf_web[i].magic != TTF_MAGIC_PARSED) { slot = i; break; }
    if (slot < 0) {
        serial_text("[FONT] webfont full (registry full, keeping old faces)\r\n");
        return -1;
    }
    {
        int k = 0;
        while (name[k] && k < 47) { ttf_web[slot].name[k] = name[k]; k++; }
        ttf_web[slot].name[k] = 0;
    }
    ttf_web[slot].weight = (short)weight;
    ttf_web[slot].style = (short)style;
    ttf_web[slot].buf = buf;
    ttf_web[slot].len = len;
    if (!face_parse(&ttf_web[slot].face, buf, len)) {
        ttf_web[slot].face.magic = TTF_MAGIC_FAILED;
        ttf_web[slot].magic = TTF_MAGIC_UNTRIED; /* slot stays free */
        serial_text("[FONT] webfont fail parse name=");
        serial_text(name);
        serial_text("\r\n");
        return -1;
    }
    ttf_web[slot].face.magic = TTF_MAGIC_PARSED;
    ttf_web[slot].magic = TTF_MAGIC_PARSED;
    serial_text("[FONT] webfont name=");
    serial_text(name);
    serial_text(" face=");
    serial_hex32((u32)(TTF_FACE_WEB_BASE + slot));
    serial_text(" bytes=");
    serial_hex32((u32)len);
    serial_text(" glyphs=");
    serial_hex32(ttf_web[slot].face.num_glyphs);
    serial_text(" hash=");
    serial_hex32(web_fnv(buf, len));
    serial_text("\r\n");
    return TTF_FACE_WEB_BASE + slot;
#endif
}

int ttf_web_lookup(const char *name, int weight, int style, int *wexact, int *sexact) {
    int tier, i, best = -1;
    if (wexact) *wexact = 0;
    if (sexact) *sexact = 0;
    if (!name || !name[0]) return -1;
    /* o179: unset (0) is normal/400 -- style_resolve leaves 0 and the
       attach side normalizes the same way; without this, tier 0 never
       matches a stored style-1 face and tier 1 (most-recent-wins)
       wrongly prefers the italic face of the same weight. */
    if (!weight) weight = 400;
    if (!style) style = 1;
    /* Tiers: exact -> weight-only -> style-only -> any name match;
       most recently attached wins inside a tier (scan high to low). */
    for (tier = 0; tier < 4 && best < 0; tier++) {
        for (i = TTF_WEB_MAX - 1; i >= 0; i--) {
            ttf_web_t *w = &ttf_web[i];
            if (w->magic != TTF_MAGIC_PARSED) continue;
            if (!web_name_eq(w->name, name)) continue;
            if (tier == 0 && !(w->weight == weight && w->style == style)) continue;
            if (tier == 1 && w->weight != weight) continue;
            if (tier == 2 && w->style != style) continue;
            /* tier 3: any face of this name */
            best = TTF_FACE_WEB_BASE + i;
            if (wexact) *wexact = (w->weight == weight) ? 1 : 0;
            if (sexact) *sexact = (w->style == style) ? 1 : 0;
            break;
        }
    }
    return best;
}

int ttf_web_advance(int face_id, u32 cp, int px) {
    int i = face_id - TTF_FACE_WEB_BASE;
    if (i < 0 || i >= TTF_WEB_MAX) return -1;
    if (ttf_web[i].magic != TTF_MAGIC_PARSED) return -1;
    return face_advance(&ttf_web[i].face, cp, px);
}

const u8 *ttf_web_glyph(int face_id, u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv) {
    int i = face_id - TTF_FACE_WEB_BASE;
    if (i < 0 || i >= TTF_WEB_MAX) return 0;
    if (ttf_web[i].magic != TTF_MAGIC_PARSED) return 0;
    return face_glyph(&ttf_web[i].face, face_id, cp, px, w, h, bx, by, adv);
}

/* ---- cmap lookup ---- */
static int face_cmap4_gid(ttf_face_t *f, u32 cp, u32 *gid_out) {
    u32 segx2, nseg, i;
    if (!f->cmap4) return 0;
    if (!rd16(f->base, f->cmap4 + 6, f->len, &segx2)) return 0;
    nseg = segx2 / 2;
    /* o177: the CJK subset's format-4 cmap has 3,567 segments
       (one per codepoint run); the o176 cap of 256 only fit the
       582-entry Latin face. Segments are read straight from the
       table with bounds checks, so a larger cap is safe. */
    if (!nseg || nseg > 8192) return 0;
    /* binary search endCode[] for the first segment with end >= cp */
    {
        u32 lo = 0, hi = nseg;
        while (lo < hi) {
            u32 mid = (lo + hi) / 2, ec;
            if (!rd16(f->base, f->cmap4 + 14 + (u64)mid * 2, f->len, &ec)) return 0;
            if (ec < cp) lo = mid + 1; else hi = mid;
        }
        if (lo >= nseg) return 0;
        i = lo;
    }
    {
        u32 sc, ec, delta, roff;
        u64 base = f->cmap4 + 14 + (u64)nseg * 2 + 2; /* startCode[] */
        if (!rd16(f->base, base + (u64)i * 2, f->len, &sc)) return 0;
        if (!rd16(f->base, f->cmap4 + 14 + (u64)i * 2, f->len, &ec)) return 0;
        if (cp < sc || cp > ec) return 0;
        if (!rd16(f->base, base + (u64)nseg * 2 + (u64)i * 2, f->len, &delta)) return 0;
        if (!rd16(f->base, base + (u64)nseg * 4 + (u64)i * 2, f->len, &roff)) return 0;
        if (roff == 0) {
            *gid_out = (cp + delta) & 0xFFFFu;
            return 1;
        }
        {
            u64 addr = base + (u64)nseg * 4 + (u64)i * 2 + roff + (u64)(cp - sc) * 2;
            u32 g;
            if (!rd16(f->base, addr, f->len, &g)) return 0;
            if (!g) return 0;
            *gid_out = (g + delta) & 0xFFFFu;
            return 1;
        }
    }
}

static int face_cmap12_gid(ttf_face_t *f, u32 cp, u32 *gid_out) {
    u32 ngrp;
    if (!f->cmap12) return 0;
    if (!rd32(f->base, f->cmap12 + 12, f->len, &ngrp)) return 0;
    if (!ngrp || ngrp > 4096) return 0;
    {
        u32 lo = 0, hi = ngrp;
        while (lo < hi) {
            u32 mid = (lo + hi) / 2, sc, ec, sg;
            u64 rec = f->cmap12 + 16 + (u64)mid * 12;
            if (!rd32(f->base, rec, f->len, &sc)) return 0;
            if (!rd32(f->base, rec + 4, f->len, &ec)) return 0;
            if (!rd32(f->base, rec + 8, f->len, &sg)) return 0;
            if (cp < sc) hi = mid;
            else if (cp > ec) lo = mid + 1;
            else { *gid_out = sg + (cp - sc); return 1; }
        }
    }
    return 0;
}

static int face_cmap_gid(ttf_face_t *f, u32 cp, u32 *gid_out) {
    if (f->cmap12 && face_cmap12_gid(f, cp, gid_out)) return 1;
    if (f->cmap4 && face_cmap4_gid(f, cp, gid_out)) return 1;
    return 0;
}

/* ---- hmtx advance (font units) ---- */
static int face_hmtx_adv(ttf_face_t *f, u32 gid, u32 *adv_out) {
    u32 idx = gid < f->num_hmetrics ? gid : f->num_hmetrics - 1;
    u32 a;
    if (!rd16(f->base, f->hmtx + (u64)idx * 4, f->len, &a)) return 0;
    *adv_out = a;
    return 1;
}

static int clamp_px(int px) {
    if (px < 1) return 1;
    if (px > 64) return 64;
    return px;
}

static int face_advance(ttf_face_t *f, u32 cp, int px) {
    u32 gid, adv;
    px = clamp_px(px);
    if (!face_cmap_gid(f, cp, &gid)) return -1;
    if (!face_hmtx_adv(f, gid, &adv)) return -1;
    /* round(adv * px / upem) */
    return (int)((adv * (u32)px + f->upem / 2) / f->upem);
}

int ttf_advance(u32 cp, int px) {
    if (!ttf_ready()) return -1;
    return face_advance(&ttf_lat, cp, px);
}

/* ---- Serif / Mono faces (o178): same embedded-face pattern ---- */
int ttf_serif_ready(void) {
    if (ttf_serif.magic == TTF_MAGIC_UNTRIED) {
        int ok = face_parse(&ttf_serif, dejavu_serif_ttf, dejavu_serif_ttf_len);
        ttf_serif.magic = ok ? TTF_MAGIC_PARSED : TTF_MAGIC_FAILED;
    }
    return ttf_serif.magic == TTF_MAGIC_PARSED;
}

int ttf_mono_ready(void) {
    if (ttf_mono.magic == TTF_MAGIC_UNTRIED) {
        int ok = face_parse(&ttf_mono, dejavu_mono_ttf, dejavu_mono_ttf_len);
        ttf_mono.magic = ok ? TTF_MAGIC_PARSED : TTF_MAGIC_FAILED;
    }
    return ttf_mono.magic == TTF_MAGIC_PARSED;
}

int ttf_cjk_advance(u32 cp, int px) {
    if (!ttf_cjk_ready()) return -1;
    return face_advance(&ttf_cjk, cp, px);
}

/* ---- glyf outlines -> device-space edges (1/64 px units) ---- */
#define TTF_MAX_EDGES 2048
typedef struct { int x0, y0, x1, y1; } ttf_edge_t;
static ttf_edge_t ttf_edges[TTF_MAX_EDGES];
static int ttf_nedges;
static int ttf_edge_overflow;

static void ttf_add_edge(int x0, int y0, int x1, int y1) {
    if (y0 == y1) return; /* horizontal edges never cross a scanline */
    if (ttf_nedges >= TTF_MAX_EDGES) { ttf_edge_overflow = 1; return; }
    ttf_edges[ttf_nedges].x0 = x0; ttf_edges[ttf_nedges].y0 = y0;
    ttf_edges[ttf_nedges].x1 = x1; ttf_edges[ttf_nedges].y1 = y1;
    ttf_nedges++;
}

/* Glyph-space -> device-space transform. (m00 m01 / m10 m11) is the
   2x2 matrix in F2DOT14 (identity = 16384,0,0,16384); (ox64,oy64)
   is the device-space origin in 1/64 px. The top-level transform
   is the identity matrix; composite components compose into it.
   dev_x = ((g . M)_x * px * 64 / upem) + ox64;
   dev_y = oy64 - ((g . M)_y * px * 64 / upem)  (font y is up).
   ox64/oy64 is the device-space position of font (0,0); the top
   level sets oy64 to the baseline row. All integer math. */
typedef struct {
    int px;
    int upem;
    int m00, m01, m10, m11;
    int ox64, oy64;
} ttf_xf_t;

static void ttf_devpt(ttf_xf_t *xf, int gx, int gy, int *dx, int *dy) {
    long long fx = ((long long)gx * xf->m00 + (long long)gy * xf->m01) / 16384;
    long long fy = ((long long)gx * xf->m10 + (long long)gy * xf->m11) / 16384;
    *dx = (int)(fx * xf->px * 64 / (long long)xf->upem) + xf->ox64;
    /* font y is up, device y is down: subtract the scaled font y
       from the device-space baseline (xf->oy64). */
    *dy = xf->oy64 - (int)(fy * xf->px * 64 / (long long)xf->upem);
}

/* Recursive quadratic flattening (device space); flatness < 0.25px
   (16 units). Depth capped at 12: worst case still terminates. */
static void ttf_quad(int x0, int y0, int cx, int cy, int x1, int y1, int depth) {
    int mx = (x0 + 2 * cx + x1) / 4, my = (y0 + 2 * cy + y1) / 4;
    int dx = mx - (x0 + x1) / 2, dy = my - (y0 + y1) / 2;
    int dev = dx < 0 ? -dx : dx, devy = dy < 0 ? -dy : dy;
    if (dev > devy) devy = dev;
    if (devy < 16 || depth >= 12) { ttf_add_edge(x0, y0, x1, y1); return; }
    {
        int ax = (x0 + cx) / 2, ay = (y0 + cy) / 2;
        int bx = (cx + x1) / 2, by = (cy + y1) / 2;
        ttf_quad(x0, y0, ax, ay, mx, my, depth + 1);
        ttf_quad(mx, my, bx, by, x1, y1, depth + 1);
    }
}

/* Emit one contour as edges. Walk the points cyclically from the
   first on-curve point (or the midpoint of last/first when the
   contour is all off-curve); consecutive off-curve points imply an
   on-curve midpoint. Segments are lines or single quadratics. */
static void ttf_emit_contour(ttf_xf_t *xf, const int *xs, const int *ys,
                             const u8 *on, int n) {
    int s = -1, i, visited;
    int cx, cy, sx, sy, have_ctrl = 0, ctrlx = 0, ctrly = 0;
    if (n < 2) return;
    for (i = 0; i < n; i++) if (on[i]) { s = i; break; }
    if (s < 0) {
        int mx = (xs[n - 1] + xs[0]) / 2, my = (ys[n - 1] + ys[0]) / 2;
        ttf_devpt(xf, mx, my, &cx, &cy);
        sx = cx; sy = cy;
        i = 0;
    } else {
        ttf_devpt(xf, xs[s], ys[s], &cx, &cy);
        sx = cx; sy = cy;
        i = (s + 1) % n;
    }
    for (visited = 0; visited < n; visited++) {
        if (on[i]) {
            int nx, ny;
            ttf_devpt(xf, xs[i], ys[i], &nx, &ny);
            if (have_ctrl) ttf_quad(cx, cy, ctrlx, ctrly, nx, ny, 0);
            else ttf_add_edge(cx, cy, nx, ny);
            cx = nx; cy = ny; have_ctrl = 0;
        } else {
            int px, py;
            ttf_devpt(xf, xs[i], ys[i], &px, &py);
            if (have_ctrl) {
                int mx = (ctrlx + px) / 2, my = (ctrly + py) / 2;
                ttf_quad(cx, cy, ctrlx, ctrly, mx, my, 0);
                cx = mx; cy = my;
            }
            ctrlx = px; ctrly = py; have_ctrl = 1;
        }
        i = (i + 1) % n;
    }
    if (have_ctrl) ttf_quad(cx, cy, ctrlx, ctrly, sx, sy, 0);
    else if (cx != sx || cy != sy) ttf_add_edge(cx, cy, sx, sy);
}

/* loca offsets for a glyph id; 0 when empty/missing. */
static int face_glyph_range(ttf_face_t *f, u32 gid, u64 *o0, u64 *o1) {
    u64 lo, hi;
    if (gid >= f->num_glyphs) return 0;
    if (f->idx_to_loc_fmt == 0) {
        u32 a, b;
        if (!rd16(f->base, f->loca + (u64)gid * 2, f->len, &a)) return 0;
        if (!rd16(f->base, f->loca + (u64)(gid + 1) * 2, f->len, &b)) return 0;
        lo = (u64)a * 2; hi = (u64)b * 2;
    } else {
        u32 a, b;
        if (!rd32(f->base, f->loca + (u64)gid * 4, f->len, &a)) return 0;
        if (!rd32(f->base, f->loca + (u64)(gid + 1) * 4, f->len, &b)) return 0;
        lo = a; hi = b;
    }
    if (lo > hi || f->glyf + hi > f->len) return 0;
    *o0 = f->glyf + lo; *o1 = f->glyf + hi;
    return 1;
}

/* Collect the outline of glyph gid into ttf_edges (device space).
   depth guards composite recursion (subset nests at most 2 deep).
   Returns 0 on any parse error (caller falls back to '?'). */
static int face_collect(ttf_face_t *f, u32 gid, ttf_xf_t *xf, int depth) {
    u64 o0, o1;
    int ncont;
    if (depth > 4) return 0;
    if (!face_glyph_range(f, gid, &o0, &o1)) return 0;
    if (o1 - o0 < 10) return 1; /* empty glyph (e.g. space): no ink */
    if (!rd16s(f->base, o0, f->len, &ncont)) return 0;
    if (ncont >= 0) {
        /* ---- simple glyph ---- */
        u16 npts = 0;
        u64 p = o0 + 10;
        int i, j;
        if (p + (u64)ncont * 2 > o1) return 0;
        {
            u32 last;
            if (!rd16(f->base, p + (u64)(ncont - 1) * 2, f->len, &last)) return 0;
            npts = (u16)(last + 1);
        }
        p += (u64)ncont * 2;
        {
            u32 ilen;
            if (!rd16(f->base, p, f->len, &ilen)) return 0;
            p += 2 + ilen;
            if (p > o1) return 0;
        }
        if (npts > 1024) return 0;
        {
            static u8 fl[1024];
            static int xs[1024], ys[1024];
            static u8 on[1024];
            int n = 0;
            u64 fp = p;
            while (n < npts) {
                u32 flg;
                if (fp >= o1) return 0;
                flg = f->base[fp++];
                fl[n] = (u8)flg;
                if (flg & 0x08) {
                    u32 rep;
                    if (fp >= o1) return 0;
                    rep = f->base[fp++];
                    while (rep-- && n + 1 < npts) { n++; fl[n] = (u8)flg; }
                }
                n++;
            }
            {
                int x = 0;
                for (i = 0; i < npts; i++) {
                    u32 flg = fl[i];
                    if (flg & 0x02) {
                        u32 d;
                        if (fp >= o1) return 0;
                        d = f->base[fp++];
                        x += (flg & 0x10) ? (int)d : -(int)d;
                    } else if (!(flg & 0x10)) {
                        int d;
                        if (!rd16s(f->base, fp, f->len, &d)) return 0;
                        fp += 2;
                        x += d;
                    }
                    xs[i] = x;
                }
            }
            {
                int y = 0;
                for (i = 0; i < npts; i++) {
                    u32 flg = fl[i];
                    if (flg & 0x04) {
                        u32 d;
                        if (fp >= o1) return 0;
                        d = f->base[fp++];
                        y += (flg & 0x20) ? (int)d : -(int)d;
                    } else if (!(flg & 0x20)) {
                        int d;
                        if (!rd16s(f->base, fp, f->len, &d)) return 0;
                        fp += 2;
                        y += d;
                    }
                    ys[i] = y;
                }
            }
            for (i = 0; i < npts; i++) on[i] = (fl[i] & 0x01) ? 1 : 0;
            {
                int start = 0;
                for (j = 0; j < ncont; j++) {
                    u32 end;
                    if (!rd16(f->base, o0 + 10 + (u64)j * 2, f->len, &end)) return 0;
                    if ((int)end + 1 > npts) return 0;
                    ttf_emit_contour(xf, xs + start, ys + start, on + start,
                                     (int)end + 1 - start);
                    start = (int)end + 1;
                }
            }
        }
        return 1;
    }
    /* ---- composite glyph ---- */
    {
        u64 p = o0 + 10;
        int guard = 0;
        while (guard++ < 64) {
            u32 flags, cgid;
            int arg1, arg2;
            int a = 16384, b = 0, c = 0, d = 16384; /* component 2x2 */
            ttf_xf_t cxf;
            if (p + 4 > o1) return 0;
            if (!rd16(f->base, p, f->len, &flags)) return 0;
            if (!rd16(f->base, p + 2, f->len, &cgid)) return 0;
            p += 4;
            if (flags & 0x0001) {
                int x, y;
                if (!rd16s(f->base, p, f->len, &x)) return 0;
                if (!rd16s(f->base, p + 2, f->len, &y)) return 0;
                arg1 = x; arg2 = y; p += 4;
            } else {
                if (p + 2 > o1) return 0;
                arg1 = (signed char)f->base[p];
                arg2 = (signed char)f->base[p + 1];
                p += 2;
            }
            if (!(flags & 0x0002)) return 0; /* point matching: not supported */
            if (flags & 0x0008) {
                int s;
                if (!rd16s(f->base, p, f->len, &s)) return 0;
                a = d = s; p += 2;
            } else if (flags & 0x0040) {
                int x, y;
                if (!rd16s(f->base, p, f->len, &x)) return 0;
                if (!rd16s(f->base, p + 2, f->len, &y)) return 0;
                a = x; d = y; p += 4;
            } else if (flags & 0x0080) {
                if (!rd16s(f->base, p, f->len, &a)) return 0;
                if (!rd16s(f->base, p + 2, f->len, &b)) return 0;
                if (!rd16s(f->base, p + 4, f->len, &c)) return 0;
                if (!rd16s(f->base, p + 6, f->len, &d)) return 0;
                p += 8;
            }
            /* Compose: child = parent o component. The component
               offset lives in parent font units; it is scaled by
               the component matrix unless UNSCALED_COMPONENT_OFFSET
               (0x1000) is set (DejaVu sets it on every component;
               the spec default is scaled). USE_MY_METRICS (0x0200)
               is ignored: the subset's hmtx already agrees with
               the first component's advance (verified host-side). */
            {
                int ox = arg1, oy = arg2;
                int px, py;
                if (!(flags & 0x1000)) {
                    ox = (int)(((long long)arg1 * a + (long long)arg2 * b) / 16384);
                    oy = (int)(((long long)arg1 * c + (long long)arg2 * d) / 16384);
                }
                ttf_devpt(xf, ox, oy, &px, &py);
                cxf.px = xf->px;
                cxf.upem = xf->upem;
                cxf.m00 = (int)(((long long)xf->m00 * a + (long long)xf->m01 * c) / 16384);
                cxf.m01 = (int)(((long long)xf->m00 * b + (long long)xf->m01 * d) / 16384);
                cxf.m10 = (int)(((long long)xf->m10 * a + (long long)xf->m11 * c) / 16384);
                cxf.m11 = (int)(((long long)xf->m10 * b + (long long)xf->m11 * d) / 16384);
                cxf.ox64 = px;
                cxf.oy64 = py;
            }
            if (!face_collect(f, cgid, &cxf, depth + 1)) return 0;
            if (flags & 0x0100) {
                u32 ilen;
                if (!rd16(f->base, p, f->len, &ilen)) return 0;
                p += 2 + ilen;
                if (p > o1) return 0;
            }
            if (!(flags & 0x0020)) break;
        }
        return 1;
    }
}

/* ---- scanline rasterizer (non-zero winding, 8 gray levels) ---- */
/* One pixel row, 3 vertical sub-rows; horizontal coverage per
   sub-row is exact. level = round(covered * 7), covered in [0,1]. */
static void ttf_rasterize(u8 *bits, int w, int h) {
    int py, sy, e;
    for (py = 0; py < h; py++) {
        int cov[256];
        for (e = 0; e < w; e++) cov[e] = 0;
        for (sy = 0; sy < 3; sy++) {
            int y = py * 64 + (64 * (2 * sy + 1)) / 6;
            /* collect crossings: (x, dir), insertion-sorted by x */
            int xs[512], ds[512], nc = 0, i;
            for (e = 0; e < ttf_nedges; e++) {
                int x0 = ttf_edges[e].x0, y0 = ttf_edges[e].y0;
                int x1 = ttf_edges[e].x1, y1 = ttf_edges[e].y1;
                int x, dir;
                if (y0 <= y && y < y1) dir = 1;
                else if (y1 <= y && y < y0) dir = -1;
                else continue;
                x = x0 + (int)(((long long)(y - y0) * (x1 - x0)) / (y1 - y0));
                if (nc >= 512) break;
                /* insertion sort by x */
                i = nc;
                while (i > 0 && xs[i - 1] > x) { xs[i] = xs[i - 1]; ds[i] = ds[i - 1]; i--; }
                xs[i] = x; ds[i] = dir; nc++;
            }
            /* walk spans with non-zero winding */
            {
                int wind = 0;
                for (i = 0; i + 1 < nc; i++) {
                    int xa, xb, p0, p1, p;
                    wind += ds[i];
                    if (!wind) continue;
                    xa = xs[i]; xb = xs[i + 1];
                    if (xb <= 0 || xa >= w * 64) continue;
                    if (xa < 0) xa = 0;
                    if (xb > w * 64) xb = w * 64;
                    p0 = xa / 64; p1 = (xb - 1) / 64;
                    if (p0 < 0) p0 = 0;
                    if (p1 >= w) p1 = w - 1;
                    for (p = p0; p <= p1; p++) {
                        int lo = xa > p * 64 ? xa : p * 64;
                        int hi = xb < (p + 1) * 64 ? xb : (p + 1) * 64;
                        if (hi > lo) cov[p] += hi - lo;
                    }
                }
            }
        }
        for (e = 0; e < w; e++)
            bits[py * w + e] = (u8)((cov[e] * 7 + 96) / 192);
    }
}

/* ---- glyph cache ---- */
#define TTF_CACHE_N 256
#define TTF_CACHE_BYTES_MAX (1024 * 1024)
typedef struct {
    int used;
    int face; /* face id (LAT/CJK/SERIF/MONO): the faces share the
                 cache, but an entry belongs to exactly one face. */
    u32 cp;
    int px, w, h, bx, by, adv;
    u8 *bits;
    u32 bytes;
    u32 tick;
} ttf_cent_t;
static ttf_cent_t ttf_cache[TTF_CACHE_N];
static u32 ttf_tick, ttf_hits, ttf_miss, ttf_bytes_total, ttf_raster_ms;
static const u8 ttf_empty_bits[1] = { 0 }; /* empty-glyph sentinel */
static u32 ttf_stats_printed_total = 0xFFFFFFFFu;

static int ttf_div_floor(int a, int b) { /* b > 0 */
    int q = a / b;
    if ((a % b) != 0 && ((a < 0) != (b < 0))) q--;
    return q;
}
static int ttf_round_div(long long a, long long b) { /* b > 0 */
    if (a >= 0) return (int)((a + b / 2) / b);
    return (int)-(((-a) + b / 2) / b);
}

static void ttf_cache_evict_oldest(void) {
    int i, worst = -1;
    u32 wt = 0xFFFFFFFFu;
    for (i = 0; i < TTF_CACHE_N; i++) {
        if (ttf_cache[i].used && ttf_cache[i].tick < wt) {
            wt = ttf_cache[i].tick; worst = i;
        }
    }
    if (worst < 0) return;
    if (ttf_cache[worst].bits) kfree(ttf_cache[worst].bits);
    ttf_bytes_total -= ttf_cache[worst].bytes;
    ttf_cache[worst].used = 0;
    ttf_cache[worst].bits = 0;
}

static const u8 *face_glyph(ttf_face_t *f, int face_id, u32 cp, int px,
                            int *w, int *h, int *bx, int *by, int *adv) {
    u32 gid, advu;
    int i, slot = -1;
    u64 o0, o1;
    int xmin, ymin, xmax, ymax;
    int gw, gh, gbx, gby, gadv;
    u64 t0;
    u8 *bits;
    ttf_xf_t xf;
    px = clamp_px(px);
    ttf_tick++;
    for (i = 0; i < TTF_CACHE_N; i++) {
        if (ttf_cache[i].used && ttf_cache[i].face == face_id &&
            ttf_cache[i].cp == cp && ttf_cache[i].px == px) {
            ttf_cache[i].tick = ttf_tick;
            ttf_hits++;
            if (w) *w = ttf_cache[i].w;
            if (h) *h = ttf_cache[i].h;
            if (bx) *bx = ttf_cache[i].bx;
            if (by) *by = ttf_cache[i].by;
            if (adv) *adv = ttf_cache[i].adv;
            /* empty glyphs store bits==NULL; return the sentinel so
               callers can tell "valid, no ink" from "no glyph". */
            return ttf_cache[i].bits ? ttf_cache[i].bits : ttf_empty_bits;
        }
    }
    ttf_miss++;
    if (!face_cmap_gid(f, cp, &gid)) return 0;
    if (!face_hmtx_adv(f, gid, &advu)) return 0;
    gadv = (int)((advu * (u32)px + f->upem / 2) / f->upem);
    if (!face_glyph_range(f, gid, &o0, &o1)) return 0;
    if (o1 - o0 < 10) {
        /* empty glyph (space): valid advance, no ink */
        for (i = 0; i < TTF_CACHE_N; i++) if (!ttf_cache[i].used) { slot = i; break; }
        if (slot < 0) { ttf_cache_evict_oldest(); slot = 0; for (i = 0; i < TTF_CACHE_N; i++) if (!ttf_cache[i].used) { slot = i; break; } }
        ttf_cache[slot].used = 1; ttf_cache[slot].face = face_id;
        ttf_cache[slot].cp = cp; ttf_cache[slot].px = px;
        ttf_cache[slot].w = 0; ttf_cache[slot].h = 0;
        ttf_cache[slot].bx = 0; ttf_cache[slot].by = 0; ttf_cache[slot].adv = gadv;
        ttf_cache[slot].bits = 0; ttf_cache[slot].bytes = 0; ttf_cache[slot].tick = ttf_tick;
        if (w) *w = 0;
        if (h) *h = 0;
        if (bx) *bx = 0;
        if (by) *by = 0;
        if (adv) *adv = gadv;
        return ttf_empty_bits;
    }
    if (!rd16s(f->base, o0 + 2, f->len, &xmin)) return 0;
    if (!rd16s(f->base, o0 + 4, f->len, &ymin)) return 0;
    if (!rd16s(f->base, o0 + 6, f->len, &xmax)) return 0;
    if (!rd16s(f->base, o0 + 8, f->len, &ymax)) return 0;
    {
        long long up = (long long)f->upem;
        int baseline64 = ttf_round_div((long long)f->ascent * px * 64, up);
        int top64 = baseline64 - ttf_round_div((long long)ymax * px * 64, up);
        int bot64 = baseline64 - ttf_round_div((long long)ymin * px * 64, up);
        int left64 = ttf_round_div((long long)xmin * px * 64, up);
        int right64 = ttf_round_div((long long)xmax * px * 64, up);
        gbx = ttf_div_floor(left64, 64);
        gby = ttf_div_floor(top64, 64);
        gw = (right64 - gbx * 64 + 63) / 64;
        gh = (bot64 - gby * 64 + 63) / 64;
        if (gw <= 0 || gh <= 0 || gw > 256 || gh > 256) return 0;
        xf.px = px;
        xf.upem = (int)f->upem;
        xf.m00 = 16384; xf.m01 = 0; xf.m10 = 0; xf.m11 = 16384;
        xf.ox64 = -gbx * 64;
        xf.oy64 = baseline64 - gby * 64;
    }
    t0 = sched_ticks_count();
    ttf_nedges = 0;
    ttf_edge_overflow = 0;
    if (!face_collect(f, gid, &xf, 0)) return 0;
    if (ttf_edge_overflow) return 0;
    bits = (u8 *)kmalloc((u64)gw * (u64)gh);
    if (!bits) return 0;
    ttf_rasterize(bits, gw, gh);
    ttf_raster_ms += (u32)(sched_ticks_count() - t0) * 10;
    while (ttf_bytes_total + (u32)(gw * gh) > TTF_CACHE_BYTES_MAX)
        ttf_cache_evict_oldest();
    slot = -1;
    for (i = 0; i < TTF_CACHE_N; i++) if (!ttf_cache[i].used) { slot = i; break; }
    if (slot < 0) { ttf_cache_evict_oldest(); slot = 0; for (i = 0; i < TTF_CACHE_N; i++) if (!ttf_cache[i].used) { slot = i; break; } }
    ttf_cache[slot].used = 1; ttf_cache[slot].face = face_id;
    ttf_cache[slot].cp = cp; ttf_cache[slot].px = px;
    ttf_cache[slot].w = gw; ttf_cache[slot].h = gh;
    ttf_cache[slot].bx = gbx; ttf_cache[slot].by = gby; ttf_cache[slot].adv = gadv;
    ttf_cache[slot].bits = bits; ttf_cache[slot].bytes = (u32)(gw * gh);
    ttf_cache[slot].tick = ttf_tick;
    ttf_bytes_total += (u32)(gw * gh);
    if (w) *w = gw;
    if (h) *h = gh;
    if (bx) *bx = gbx;
    if (by) *by = gby;
    if (adv) *adv = gadv;
    return bits;
}

const u8 *ttf_glyph(u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv) {
    if (!ttf_ready()) return 0;
    return face_glyph(&ttf_lat, TTF_FACE_LAT, cp, px, w, h, bx, by, adv);
}

int ttf_serif_advance(u32 cp, int px) {
    if (!ttf_serif_ready()) return -1;
    return face_advance(&ttf_serif, cp, px);
}

const u8 *ttf_serif_glyph(u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv) {
    if (!ttf_serif_ready()) return 0;
    return face_glyph(&ttf_serif, TTF_FACE_SERIF, cp, px, w, h, bx, by, adv);
}

int ttf_mono_advance(u32 cp, int px) {
    if (!ttf_mono_ready()) return -1;
    return face_advance(&ttf_mono, cp, px);
}

const u8 *ttf_mono_glyph(u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv) {
    if (!ttf_mono_ready()) return 0;
    return face_glyph(&ttf_mono, TTF_FACE_MONO, cp, px, w, h, bx, by, adv);
}

const u8 *ttf_cjk_glyph(u32 cp, int px, int *w, int *h, int *bx, int *by, int *adv) {
    if (!ttf_cjk_ready()) return 0;
    return face_glyph(&ttf_cjk, TTF_FACE_CJK, cp, px, w, h, bx, by, adv);
}

void ttf_stats_print(void) {
    u32 tot = ttf_hits + ttf_miss;
    if (tot == ttf_stats_printed_total) return;
    ttf_stats_printed_total = tot;
    serial_text("[FONT] vec hits=");
    serial_hex32(ttf_hits);
    serial_text(" miss=");
    serial_hex32(ttf_miss);
    serial_text(" bytes=");
    serial_hex32(ttf_bytes_total);
    serial_text(" rasterms=");
    serial_hex32(ttf_raster_ms);
    serial_text("\r\n");
}

u32 ttf_cache_hits(void) { return ttf_hits; }
u32 ttf_cache_miss(void) { return ttf_miss; }
u32 ttf_cache_bytes(void) { return ttf_bytes_total; }
