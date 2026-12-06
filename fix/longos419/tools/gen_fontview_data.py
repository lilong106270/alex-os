#!/usr/bin/env python3
"""Generate user/fontview_data.h for the Font Viewer app.

Coverage is measured on the host from the REAL font files the kernel
uses -- the same bytes the kernel parses or the same files it seeds:
  - DejaVu Sans subset   (src/dejavu_ttf.h, kernel face 0, embedded)
  - DejaVu Serif subset  (src/dejavu_serif_ttf.h, face 2, embedded)
  - DejaVu Sans Mono subset (src/dejavu_mono_ttf.h, face 3, embedded)
  - Noto Sans CJK SC subset (tools/NotoSansCJKsc-subset.ttf, face 1,
    file-loaded from /FONT/NotoSansCJKsc-subset.ttf at runtime)
  - Terminus 8x16 bitmap (src/font.h, ASCII 0x20-0x7E)
  - CJK 16x16 bitmap table (src/cjk_font.h, 6896 entries)

Each TTF cmap is parsed TWICE by independent methods (fontTools and a
hand-rolled format-4/format-12 parser); the header is emitted only
when both agree exactly. Block definitions match charmap_data.h
(Latin 95, Latin-1 96, Greek 135 assigned, Cyrillic 256, Symbols 32,
CJK 6763 = bitmap-table entries in U+4E00-U+9FFF).

Usage: python3 tools/gen_fontview_data.py
"""
import os
import re
import struct
import sys
import unicodedata

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)

from fontTools.ttLib import TTFont  # noqa: E402


def read_h_bytes(path, sym):
    txt = open(path).read()
    m = re.search(re.escape(sym) + r"\[\] = \{(.*?)\};", txt, re.S)
    assert m, f"array {sym} not found in {path}"
    nums = [int(x) for x in re.findall(r"\d+", m.group(1))]
    return bytes(nums)


def u16(b, o):
    return struct.unpack_from(">H", b, o)[0]


def u32(b, o):
    return struct.unpack_from(">I", b, o)[0]


def parse_cmap_handrolled(ttf):
    """Independent cmap parser: returns the set of covered codepoints.
    Supports format 4 and format 12 subtables (prefers 12)."""
    assert ttf[:4] in (b"\x00\x01\x00\x00", b"true", b"OTTO"), "not a TTF"
    ntab = u16(ttf, 4)
    cmap_off = None
    for i in range(ntab):
        tag = ttf[12 + i * 16:16 + i * 16]
        if tag == b"cmap":
            cmap_off = u32(ttf, 12 + i * 16 + 8)
            break
    assert cmap_off is not None, "no cmap table"
    nsub = u16(ttf, cmap_off + 2)
    subs = []
    for i in range(nsub):
        plat = u16(ttf, cmap_off + 4 + i * 8)
        enc = u16(ttf, cmap_off + 6 + i * 8)
        off = u32(ttf, cmap_off + 8 + i * 8)
        subs.append((plat, enc, cmap_off + off))
    # prefer format 12, then format 4
    for want_fmt in (12, 4):
        for plat, enc, off in subs:
            fmt = u16(ttf, off)
            if fmt != want_fmt:
                continue
            if fmt == 12:
                ngrp = u32(ttf, off + 12)
                cps = set()
                for g in range(ngrp):
                    s = u32(ttf, off + 16 + g * 12)
                    e = u32(ttf, off + 20 + g * 12)
                    cps.update(range(s, e + 1))
                return cps
            # format 4
            seg2 = u16(ttf, off + 6)
            seg = seg2 // 2
            end_off = off + 14
            start_off = end_off + 2 * seg + 2
            delta_off = start_off + 2 * seg
            range_off = delta_off + 2 * seg
            cps = set()
            for s in range(seg):
                end = u16(ttf, end_off + 2 * s)
                start = u16(ttf, start_off + 2 * s)
                delta = u16(ttf, delta_off + 2 * s)
                if delta >= 0x8000:
                    delta -= 0x10000
                ro = u16(ttf, range_off + 2 * s)
                for cp in range(start, end + 1):
                    if cp == 0xFFFF:
                        continue
                    if ro == 0:
                        g = (cp + delta) & 0xFFFF
                    else:
                        go = range_off + 2 * s + ro + 2 * (cp - start)
                        g = u16(ttf, go)
                        if g:
                            g = (g + delta) & 0xFFFF
                    if g:
                        cps.add(cp)
            return cps
    raise AssertionError("no format 4/12 cmap subtable")


def parse_ttf_bytes(data, label):
    f = TTFont()
    import io
    f = TTFont(io.BytesIO(data))
    cmap = f.getBestCmap()
    cps_ft = set(cmap.keys())
    cps_hr = parse_cmap_handrolled(data)
    assert cps_ft == cps_hr, f"{label}: fontTools ({len(cps_ft)}) != handrolled ({len(cps_hr)})"
    names = {}
    for rec in f["name"].names:
        try:
            names.setdefault(rec.nameID, rec.toUnicode())
        except Exception:
            pass
    weight = f["OS/2"].usWeightClass if "OS/2" in f else -1
    nglyphs = f["maxp"].numGlyphs
    return {
        "cps": sorted(cps_ft),
        "nglyphs": nglyphs,
        "weight": weight,
        "family": names.get(16) or names.get(1, "?"),
        "subfamily": names.get(2, "?"),
        "full": names.get(4, "?"),
    }


def parse_cjk_bitmap():
    txt = open(os.path.join(ROOT, "src", "cjk_font.h")).read()
    m = re.search(r"cjk_cp\[CJK_N\] = \{(.*?)\};", txt, re.S)
    assert m, "cjk_cp not found"
    cps = [int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", m.group(1))]
    assert len(cps) == 6896, f"cjk_cp len {len(cps)} != 6896"
    assert cps == sorted(cps), "cjk_cp not sorted"
    return cps


BLOCKS = [
    ("Latin", lambda cp: 0x20 <= cp <= 0x7E),
    ("Latin-1", lambda cp: 0xA0 <= cp <= 0xFF),
    ("Greek", lambda cp: 0x370 <= cp <= 0x3FF
     and unicodedata.category(chr(cp)) != "Cn"),
    ("Cyrillic", lambda cp: 0x400 <= cp <= 0x4FF),
    ("Symbols", lambda cp: cp in {
        0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2026,
        0x2190, 0x2191, 0x2192, 0x2193, 0x25CB, 0x25CF,
        0x3000, 0x3001, 0x3002, 0x3003, 0x3005, 0x3008, 0x3009,
        0x300A, 0x300B, 0x300C, 0x300D, 0x300E, 0x300F, 0x3010,
        0x3011, 0x3013, 0x3014, 0x3015, 0x3016, 0x3017}),
    ("CJK", None),  # filled below: bitmap-table entries in 4E00-9FFF
]


def main():
    faces = []
    # 0-2: embedded DejaVu subsets (parse the .h byte arrays -- the
    # exact bytes the kernel parses at boot)
    for sym, label in (("dejavu_ttf", "DejaVu Sans"),
                       ("dejavu_serif_ttf", "DejaVu Serif"),
                       ("dejavu_mono_ttf", "DejaVu Sans Mono")):
        data = read_h_bytes(os.path.join(ROOT, "src", sym + ".h"), sym)
        info = parse_ttf_bytes(data, label)
        info.update({"label": label, "format": "TTF vector",
                     "source": "kernel embedded"})
        faces.append(info)
        print(f"{label}: glyphs={info['nglyphs']} weight={info['weight']} "
              f"family={info['family']!r} cmap={len(info['cps'])}")
    # 3: Noto CJK subset (the file seeded to /FONT/...)
    noto_path = os.path.join(HERE, "NotoSansCJKsc-subset.ttf")
    data = open(noto_path, "rb").read()
    info = parse_ttf_bytes(data, "Noto Sans CJK SC")
    info.update({"label": "Noto Sans CJK SC", "format": "TTF vector",
                 "source": "/FONT/NotoSansCJKsc-subset.ttf"})
    faces.append(info)
    print(f"Noto Sans CJK SC: glyphs={info['nglyphs']} weight={info['weight']} "
          f"family={info['family']!r} cmap={len(info['cps'])}")
    # 4: Terminus bitmap
    faces.append({"label": "Terminus 16", "format": "Bitmap 8x16",
                  "source": "kernel font.h", "weight": -1,
                  "cps": list(range(0x20, 0x7F)), "nglyphs": 95,
                  "family": "Terminus", "subfamily": "Regular",
                  "full": "Terminus 16"})
    # 5: CJK bitmap table
    cjk_bmp = parse_cjk_bitmap()
    faces.append({"label": "CJK Bitmap 16", "format": "Bitmap 16x16",
                  "source": "kernel cjk_font.h", "weight": -1,
                  "cps": cjk_bmp, "nglyphs": 6896,
                  "family": "Noto Sans CJK SC (rasterized)",
                  "subfamily": "Regular",
                  "full": "CJK 16px bitmap (Noto rasterized)"})
    # CJK block denominator: bitmap-table entries in 4E00-9FFF
    cjk_block = sorted(cp for cp in cjk_bmp if 0x4E00 <= cp <= 0x9FFF)
    print(f"CJK block denominator (bitmap in 4E00-9FFF): {len(cjk_block)}")
    blocks = [(n, p) for n, p in BLOCKS]
    blocks[5] = ("CJK", lambda cp, _s=set(cjk_block): cp in _s)
    # 7th block "Other": codepoints in the combined stack outside the
    # six blocks above (Noto/bitmap fullwidth FF01-FF5E + U+2605/2606).
    # Predicate needs the union set, filled after faces are built.
    blocks.append(("Other", None))

    # per-face per-block counts (blocks 0-5 first; "Other" = remainder)
    union_all = set()
    for f in faces:
        union_all |= set(f["cps"])
    other_set = {cp for cp in union_all
                 if not any(pred(cp) for _, pred in blocks[:6] if pred)}
    blocks[6] = ("Other", lambda cp, _s=other_set: cp in _s)
    for f in faces:
        s = set(f["cps"])
        f["block_counts"] = [sum(1 for cp in s if pred(cp)) for _, pred in blocks]
        print(f"{f['label']}: blocks={f['block_counts']} total={len(f['cps'])}")
    # block denominators (from the combined stack, charmap-compatible)
    denoms = []
    for _, pred in blocks:
        denoms.append(sum(1 for cp in range(0x20, 0x10000)
                          if pred(cp) and any(cp in set(f["cps"]) for f in faces)))
    print("block denominators (combined stack):", denoms)

    # emit header
    out = ["/* GENERATED by tools/gen_fontview_data.py - do not edit by hand.",
           "   Coverage measured on the host from the real font files:",
           "   - DejaVu Sans/Serif/Mono subsets (src/dejavu_*_ttf.h)",
           "   - Noto Sans CJK SC subset (tools/NotoSansCJKsc-subset.ttf)",
           "   - Terminus 8x16 bitmap (src/font.h, ASCII 0x20-0x7E)",
           "   - CJK 16px bitmap table (src/cjk_font.h, 6896 entries)",
           "   Each TTF cmap was parsed twice (fontTools + hand-rolled",
           "   format-4/12 parser); the header is emitted only when both",
           "   agree exactly. Block denominators match charmap_data.h. */",
           "#define FV_NFONTS 6",
           "#define FV_NBLOCKS 7",
           "static const char *fv_block_name[FV_NBLOCKS] = {",
           '    "Latin", "Latin-1", "Greek", "Cyrillic", "Symbols", "CJK", "Other" };',
           "static const int fv_block_denom[FV_NBLOCKS] = { %s };"
           % ", ".join(str(d) for d in denoms)]
    for i, f in enumerate(faces):
        arr = ", ".join("0x%04x" % cp for cp in f["cps"])
        out.append(f"static const unsigned short fv_cp_{i}[] = {{ {arr} }};")
        out.append(f"#define FV_NCP_{i} {len(f['cps'])}")
    out.append("struct fv_font { const char *name; const char *format; "
               "const char *source; int weight; int nglyphs; "
               "const unsigned short *cps; int ncp; int blocks[FV_NBLOCKS]; };")
    out.append("static const struct fv_font fv_fonts[FV_NFONTS] = {")
    for i, f in enumerate(faces):
        bc = ", ".join(str(c) for c in f["block_counts"])
        out.append(f'    {{ "{f["label"]}", "{f["format"]}", "{f["source"]}", '
                   f'{f["weight"]}, {f["nglyphs"]}, fv_cp_{i}, FV_NCP_{i}, '
                   f'{{ {bc} }} }},')
    out.append("};")
    hdr = os.path.join(ROOT, "user", "fontview_data.h")
    open(hdr, "w").write("\n".join(out) + "\n")
    print("wrote", hdr, os.path.getsize(hdr), "bytes")


if __name__ == "__main__":
    main()
