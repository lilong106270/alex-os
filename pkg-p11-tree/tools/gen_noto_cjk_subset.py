#!/usr/bin/env python3
"""o177: generate the Noto Sans CJK SC subset for the CJK vector face.

Charset: tools/build_cjk_font.py charset() (GB2312-encodable hanzi
U+4E00..U+9FFF + CJK punctuation + fullwidth forms + common symbols,
6896 codepoints -- the same coverage as the bitmap cjk_font.h table).
Source: /usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc,
font-number 2 = SC face (same face build_cjk_font.py uses).

Outputs:
  - tools/NotoSansCJKsc-subset.ttf : full GB2312 subset (~2 MB),
    the file the installer seeds as /FONT/NotoSansCJKsc-subset.ttf
    and make_ext2_root.py copies onto test disks.
  - ~/workspace/.scratch-o61/o177/noto-cjk-pilot.ttf : first 300
    codepoints of the charset, pipeline pilot only.
Also prints table inventory (cmap formats, loca format, max glyph
point count) so the o176 parser's caps (npts<=1024,
TTF_MAX_EDGES 2048) can be checked before the guest run.

NOTE (o177 finding): Noto Sans CJK is CFF-flavoured (OTTO, 'CFF '
table, no 'glyf') -- pyftsubset preserves CFF outlines, which the
o176 kernel parser cannot read (glyf only, by assessment design:
OTF-CFF is a declared not-do). So this generator converts the
subset CFF -> TrueType glyf host-side with fontTools Cu2QuPen
(cubic -> quadratic, maxErr 1.0 font unit = 0.016 px at 16 px --
invisible). The shipped file is a real TTF (sfntVersion 1.0).
"""
import subprocess, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from build_cjk_font import charset  # noqa: E402

TTC = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"
HERE = os.path.dirname(os.path.abspath(__file__))
OUT_FULL = os.path.join(HERE, "NotoSansCJKsc-subset.ttf")
OUT_PILOT = os.path.expanduser("~/workspace/.scratch-o61/o177/noto-cjk-pilot.ttf")


def subset(cps, out):
    uni = ",".join("U+%04X" % cp for cp in cps)
    tmp = out + ".cff"
    # --layout-features='': drop GSUB/GPOS lookups BEFORE subsetting,
    # so their closure does not drag in thousands of vertical-variant
    # glyphs (the first full run kept 12,710 glyphs for 6,897 cps and
    # 3.75 MB -- too big to ride the 8 MiB producer image).
    subprocess.check_call([sys.executable, "-m", "fontTools.subset", TTC,
                           "--font-number=2",
                           "--output-file=" + tmp,
                           "--unicodes=" + uni, "--no-hinting",
                           "--layout-features="])
    cff_to_ttf(tmp, out)
    os.remove(tmp)
    return os.path.getsize(out)


def cff_to_ttf(src, dst):
    """Convert a CFF-flavoured subset to TrueType (glyf) outlines."""
    from fontTools.ttLib import TTFont, newTable
    from fontTools.pens.ttGlyphPen import TTGlyphPen
    from fontTools.pens.cu2quPen import Cu2QuPen
    font = TTFont(src)
    assert "CFF " in font, "expected CFF outlines in subset"
    glyph_set = font.getGlyphSet()
    glyf = newTable("glyf")
    glyf.glyphs = {}
    glyf.glyphOrder = font.getGlyphOrder()
    for name in font.getGlyphOrder():
        pen = TTGlyphPen(glyph_set)
        glyph_set[name].draw(Cu2QuPen(pen, 1.0))
        glyf.glyphs[name] = pen.glyph()
    font["glyf"] = glyf
    font["loca"] = newTable("loca")  # glyf compile writes offsets here
    del font["CFF "]
    font.sfntVersion = "\x00\x01\x00\x00"
    for tag in ("GPOS", "GSUB", "VORG", "vhea", "vmtx"):
        if tag in font:
            del font[tag]
    font.recalcBBoxes = True  # flag honored at save(): recompute head bbox
    maxp = font["maxp"]
    max_points = max_contours = 0
    for g in glyf.glyphs.values():
        if g.isComposite():
            continue
        n = len(getattr(g, "coordinates", []) or [])
        max_points = max(max_points, n)
        max_contours = max(max_contours, g.numberOfContours)
    maxp.maxPoints = max_points
    maxp.maxContours = max_contours
    maxp.maxCompositePoints = 0
    maxp.maxCompositeContours = 0
    maxp.maxZones = 2
    maxp.maxTwilightPoints = 0
    maxp.maxStorage = 0
    maxp.maxFunctionDefs = 0
    maxp.maxInstructionDefs = 0
    maxp.maxStackElements = 0
    maxp.maxSizeOfInstructions = 0
    maxp.maxComponentElements = 0
    maxp.maxComponentDepth = 0
    font.save(dst)


def inventory(path):
    from fontTools.ttLib import TTFont
    f = TTFont(path)
    assert f.sfntVersion == "\x00\x01\x00\x00", "not a TrueType sfnt"
    assert "glyf" in f and "CFF " not in f, "conversion failed"
    cmap = f["cmap"]
    fmts = sorted({t.format for t in cmap.tables})
    loca_fmt = f["head"].indexToLocFormat
    glyf = f["glyf"]
    maxpts = 0
    worst = None
    ncomp = 0
    nglyph = len(f.getGlyphOrder())
    for name in f.getGlyphOrder():
        g = glyf[name]
        if g.isComposite():
            ncomp += 1
            continue
        n = len(g.coordinates) if hasattr(g, "coordinates") else 0
        if n > maxpts:
            maxpts = n
            worst = name
    print(f"{os.path.basename(path)}: bytes={os.path.getsize(path)} "
          f"glyphs={nglyph} composites={ncomp} cmap_formats={fmts} "
          f"loca_fmt={loca_fmt} max_simple_points={maxpts} ({worst}) "
          f"upem={f['head'].unitsPerEm} ascent={f['hhea'].ascent} "
          f"descent={f['hhea'].descent}")
    return nglyph


def main():
    cps = charset()
    print(f"charset: {len(cps)} codepoints")
    pilot = cps[:300]
    sz = subset(pilot, OUT_PILOT)
    print(f"pilot: {len(pilot)} cps -> {OUT_PILOT} ({sz} bytes)")
    inventory(OUT_PILOT)
    sz = subset(cps, OUT_FULL)
    print(f"full: {len(cps)} cps -> {OUT_FULL} ({sz} bytes)")
    inventory(OUT_FULL)


if __name__ == "__main__":
    main()
