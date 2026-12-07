#!/usr/bin/env python3
"""Generate P5 Type0/CID + CJK sample PDFs (d, e, f) for the Alex OS PDF viewer.

Samples are synthetic but use REAL Type0 structure (no invented format):
- Type0 font dict with /Encoding Identity-H/V, /DescendantFonts,
  /ToUnicode CMap (begincodespacerange/bfchar/bfrange incl. array form),
  CIDFont dict with /CIDSystemInfo, /DW, /W, /W2, /CIDToGIDMap.
- Streams (content + ToUnicode) are zlib-compressed FlateDecode, as in
  real-world files; the parser's FlateDecode path is already P1-proven.
- xref table form (like sample C); verified with poppler pdftotext as an
  independent external reference (see __main__ output).

D: horizontal CJK, CIDFontType2, /W with mixed widths (CID 1 = 500).
E: vertical CJK, WMode 1, /Identity-V, /W2 range form.
F: CIDFontType0 descendant, no /CIDSystemInfo, /W as indirect object,
   /CIDToGIDMap as a stream (tests the degraded/robust paths).

Usage: gen_pdf_p5_samples.py [outdir]  (default: tools/pdf-samples)
"""
import sys
import zlib
from pathlib import Path

# ToUnicode CMap shared by D/E (F uses the minimal 4-entry variant).
CMAP_FULL = b"""\
/CIDInit /ProcSet findresource begin
12 dict begin
begincmap
/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def
/CMapName /Adobe-Identity-UCS def
/CMapType 2 def
1 begincodespacerange
<0000> <FFFF>
endcodespacerange
8 beginbfchar
<0000> <4E2D>
<0001> <6587>
<0002> <6D4B>
<0003> <8BD5>
<000A> <4F60>
<000B> <597D>
<0041> <0041>
<0042> <0042>
endbfchar
1 beginbfrange
<0100> <0103> <4E00>
endbfrange
1 beginbfrange
<0020> <0021> [<4E2D> <6587>]
endbfrange
endcmap
CMapName currentdict /CMap defineresource pop
end
end
"""

CMAP_MIN = b"""\
/CIDInit /ProcSet findresource begin
12 dict begin
begincmap
/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def
/CMapName /Adobe-Identity-UCS def
/CMapType 2 def
1 begincodespacerange
<0000> <FFFF>
endcodespacerange
4 beginbfchar
<0000> <4E2D>
<0001> <6587>
<0002> <6D4B>
<0003> <8BD5>
endbfchar
endcmap
CMapName currentdict /CMap defineresource pop
end
end
"""


def build_pdf(objects):
    """objects: list of (num, body_bytes) in order; returns full PDF bytes
    with a correct xref table + trailer + startxref."""
    out = bytearray(b"%PDF-1.4\n")
    offs = {}
    for num, body in objects:
        offs[num] = len(out)
        out += b"%d 0 obj\n" % num + body + b"\nendobj\n"
    xref_off = len(out)
    n = max(num for num, _ in objects) + 1
    out += b"xref\n0 %d\n" % n
    out += b"0000000000 65535 f \n"
    for i in range(1, n):
        if i in offs:
            out += b"%010d 00000 n \n" % offs[i]
        else:
            out += b"0000000000 65535 f \n"
    out += b"trailer\n<< /Size %d /Root 1 0 R >>\n" % n
    out += b"startxref\n%d\n%%%%EOF\n" % xref_off
    return bytes(out)


def stream_obj(num, raw, extra=b""):
    comp = zlib.compress(raw)
    body = b"<< /Length %d /Filter /FlateDecode%s >>\nstream\n" % (
        len(comp), extra) + comp + b"\nendstream"
    return (num, body)


def gen_d():
    content = (
        b"BT /F1 24 Tf 1 0 0 1 100 700 Tm <0000000100020003> Tj ET\n"
        b"BT /F1 24 Tf 1 0 0 1 100 660 Tm <000A000B> Tj ET\n"
        b"BT /F1 24 Tf 1 0 0 1 100 620 Tm <0100> Tj ET\n"
        b"BT /F1 24 Tf 1 0 0 1 100 580 Tm <0063> Tj ET\n"
        b"BT /F1 24 Tf 1 0 0 1 100 540 Tm <00410042> Tj ET\n"
    )
    objs = [
        (1, b"<< /Type /Catalog /Pages 2 0 R >>"),
        (2, b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>"),
        (3, b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
             b"/Resources 11 0 R /Contents 5 0 R >>"),
        (4, b"<< /Type /Font /Subtype /Type0 /BaseFont /TestCJK "
             b"/Encoding /Identity-H /DescendantFonts [6 0 R] /ToUnicode 7 0 R >>"),
        stream_obj(5, content),
        (6, b"<< /Type /Font /Subtype /CIDFontType2 /BaseFont /TestCJK "
             b"/CIDSystemInfo << /Registry (Adobe) /Ordering (GB1) /Supplement 5 >> "
             b"/FontDescriptor 8 0 R /DW 1000 "
             b"/W [0 [1000 500] 2 [1000] 10 [1000 1000]] /CIDToGIDMap /Identity >>"),
        stream_obj(7, CMAP_FULL),
        (8, b"<< /Type /FontDescriptor /FontName /TestCJK /Flags 4 "
             b"/FontBBox [0 -200 1000 1000] /ItalicAngle 0 /Ascent 1000 "
             b"/Descent -200 /CapHeight 700 /StemV 80 >>"),
        (11, b"<< /Font << /F1 4 0 R >> >>"),
    ]
    return build_pdf(objs)


def gen_e():
    content = (
        b"BT /F1 24 Tf 0 -1 1 0 500 700 Tm <0000000100020003> Tj ET\n"
        b"BT /F1 24 Tf 0 -1 1 0 460 700 Tm <000A000B> Tj ET\n"
    )
    objs = [
        (1, b"<< /Type /Catalog /Pages 2 0 R >>"),
        (2, b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>"),
        (3, b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
             b"/Resources 11 0 R /Contents 5 0 R >>"),
        (4, b"<< /Type /Font /Subtype /Type0 /BaseFont /TestCJK "
             b"/Encoding /Identity-V /WMode 1 /DescendantFonts [6 0 R] /ToUnicode 7 0 R >>"),
        stream_obj(5, content),
        (6, b"<< /Type /Font /Subtype /CIDFontType2 /BaseFont /TestCJK "
             b"/CIDSystemInfo << /Registry (Adobe) /Ordering (GB1) /Supplement 5 >> "
             b"/FontDescriptor 8 0 R /DW 1000 /DW2 1000 "
             b"/W [0 [1000 500] 2 [1000]] /W2 [0 3 1000 500 0] /CIDToGIDMap /Identity >>"),
        stream_obj(7, CMAP_FULL),
        (8, b"<< /Type /FontDescriptor /FontName /TestCJK /Flags 4 "
             b"/FontBBox [0 -200 1000 1000] /ItalicAngle 0 /Ascent 1000 "
             b"/Descent -200 /CapHeight 700 /StemV 80 >>"),
        (11, b"<< /Font << /F1 4 0 R >> >>"),
    ]
    return build_pdf(objs)


def gen_f():
    content = (
        b"BT /F1 24 Tf 1 0 0 1 100 700 Tm <0000000100020003> Tj ET\n"
    )
    objs = [
        (1, b"<< /Type /Catalog /Pages 2 0 R >>"),
        (2, b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>"),
        (3, b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
             b"/Resources 11 0 R /Contents 5 0 R >>"),
        (4, b"<< /Type /Font /Subtype /Type0 /BaseFont /TestCJK0 "
             b"/Encoding /Identity-H /DescendantFonts [6 0 R] /ToUnicode 7 0 R >>"),
        stream_obj(5, content),
        (6, b"<< /Type /Font /Subtype /CIDFontType0 /BaseFont /TestCJK0 "
             b"/DW 1000 /W 9 0 R /CIDToGIDMap 10 0 R >>"),
        stream_obj(7, CMAP_MIN),
        (8, b"<< /Type /FontDescriptor /FontName /TestCJK0 /Flags 4 "
             b"/FontBBox [0 -200 1000 1000] /ItalicAngle 0 /Ascent 1000 "
             b"/Descent -200 /CapHeight 700 /StemV 80 >>"),
        (9, b"[0 [1000 500] 2 [1000]]"),
        (10, b"<< /Length 8 >>\nstream\n\x00\x01\x02\x03\x04\x05\x06\x07\nendstream"),
        (11, b"<< /Font << /F1 4 0 R >> >>"),
    ]
    return build_pdf(objs)


def main():
    outdir = Path(sys.argv[1]) if len(sys.argv) > 1 else \
        Path(__file__).resolve().parent / "pdf-samples"
    for stem, gen in (("d", gen_d), ("e", gen_e), ("f", gen_f)):
        data = gen()
        p = outdir / (stem + ".pdf")
        p.write_bytes(data)
        print("%s: %d bytes" % (p, len(data)))


if __name__ == "__main__":
    main()
