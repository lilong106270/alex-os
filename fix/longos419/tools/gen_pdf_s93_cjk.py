#!/usr/bin/env python3
"""Real CJK Type0 sample: subset Noto Serif CJK SC (TTC) with fontTools,
embed as CIDFontType2 + Identity-H + ToUnicode. Text: 中文测试中国人民
+ Latin line. This is the structure real producers (Word/Chrome print)
emit, unlike the synthetic P5 twin (no embedded font program)."""
import io, zlib
from fontTools import subset
from fontTools.ttLib import TTFont

TEXT = "中文测试中国人民"
font = TTFont("/usr/share/fonts/opentype/noto/NotoSerifCJK-Bold.ttc", fontNumber=2)  # SC
opts = subset.Options()
opts.layout_features = []
opts.name_IDs = []
opts.notdef_outline = True
opts.recalc_bounds = True
ss = subset.Subsetter(options=opts)
ss.populate(text=TEXT)
ss.subset(font)
cmap = font.getBestCmap()
glyph_order = font.getGlyphOrder()
gid = {ch: glyph_order.index(cmap[ord(ch)]) for ch in TEXT}
print("gids", gid, "glyphs", len(glyph_order))
buf = io.BytesIO()
font.flavor = None
font.save(buf)
font_bytes = buf.getvalue()
print("subset font bytes", len(font_bytes))

def stream(data, extra=b""):
    comp = zlib.compress(data)
    return b"<< /Length %d /Filter /FlateDecode %s >>\nstream\n" % (len(comp), extra) + comp + b"\nendstream"

# CID = GID (Identity), ToUnicode maps CID->Unicode
bf = []
for ch in TEXT:
    bf.append("<%04X> <%04X>" % (gid[ch], ord(ch)))
cmap_text = ("/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n"
    "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n"
    "/CMapName /Adobe-Identity-UCS def\n/CMapType 2 def\n"
    "1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n"
    f"{len(bf)} beginbfchar\n" + "\n".join(bf) + "\nendbfchar\nendcmap\n"
    "CMapName currentdict /CMap defineresource pop\nend\nend\n").encode()

hextext = "".join("%04X" % gid[ch] for ch in TEXT)
content = (f"BT /F1 36 Tf 72 720 Td <{hextext}> Tj ET\n"
           "BT /F2 14 Tf 72 680 Td (Real CJK Type0 sample s93) Tj ET\n").encode()

objs = {}
objs[1] = b"<< /Type /Catalog /Pages 2 0 R >>"
objs[2] = b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>"
objs[3] = b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources 4 0 R /Contents 5 0 R >>"
objs[4] = b"<< /Font << /F1 6 0 R /F2 11 0 R >> >>"
objs[5] = stream(content)
objs[6] = (b"<< /Type /Font /Subtype /Type0 /BaseFont /NotoSerifCJKsc-Bold "
           b"/Encoding /Identity-H /DescendantFonts [7 0 R] /ToUnicode 10 0 R >>")
objs[7] = (b"<< /Type /Font /Subtype /CIDFontType2 /BaseFont /NotoSerifCJKsc-Bold "
           b"/CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> "
           b"/FontDescriptor 8 0 R /DW 1000 /CIDToGIDMap /Identity >>")
objs[8] = (b"<< /Type /FontDescriptor /FontName /NotoSerifCJKsc-Bold /Flags 4 "
           b"/FontBBox [0 -200 1000 900] /ItalicAngle 0 /Ascent 880 /Descent -120 "
           b"/CapHeight 700 /StemV 80 /FontFile2 9 0 R >>")
objs[9] = stream(font_bytes, b"/Length1 %d" % len(font_bytes))
objs[10] = stream(cmap_text)
objs[11] = b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"

out = bytearray(b"%PDF-1.5\n%\xe2\xe3\xcf\xd3\n")
offs = {}
for i in sorted(objs):
    offs[i] = len(out)
    out += b"%d 0 obj\n" % i + objs[i] + b"\nendobj\n"
xref = len(out)
n = max(objs) + 1
out += b"xref\n0 %d\n0000000000 65535 f \n" % n
for i in range(1, n):
    out += b"%010d 00000 n \n" % offs[i]
out += b"trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n" % (n, xref)
open("/tmp/s93/i.pdf", "wb").write(out)
print("i.pdf", len(out))
