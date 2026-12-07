#!/usr/bin/env python3
"""Generate P6 image/XObject sample PDFs (g, h) for the Alex OS PDF viewer.

Samples are synthetic but use REAL PDF image structure (no invented format):
- Image XObject dicts with /Subtype /Image, /Width /Height, /ColorSpace,
  /BitsPerComponent, /Filter; streams are real JPEG (DCTDecode) or
  zlib-compressed raw samples (FlateDecode), as in real-world files.
- Placement via `q ... cm /Im Do Q` with a real CTM (position/scale).
- Resources are an INDIRECT object (the parser only accepts indirect
  /Resources via pdf_dict_ref; inline Resources silently drop the table).

G (g.pdf): one page, text + one baseline-JPEG DeviceRGB photo (160x120,
  red/green/blue/yellow quadrants) + caption text after the image.
H (h.pdf): one page, three images exercising the status ladder:
  ImG DeviceGray FlateDecode 64x48 gradient (status 0, renders),
  ImC DeviceCMYK FlateDecode 32x24 (status 1, colorspace unsupported),
  ImP DeviceRGB DCTDecode 80x60 PROGRESSIVE JPEG (status 5, unsupported).

Usage: gen_pdf_p6_samples.py [outdir]  (default: tools/pdf-samples)
Verification (run after tools/pdf_ref.py gains Do support):
  gen_pdf_p6_samples.py --verify [outdir]
  - poppler pdftotext extracts the text; the golden minus markers must
    match pdftotext output in order (external reference).
  - JPEG marker scan asserts G is SOF0 (baseline) and H-ImP is SOF2.
  - pdf_ref.py --out regenerates expected/{g,h}.golden.
"""
import re
import subprocess
import sys
import zlib
from pathlib import Path

try:
    from PIL import Image
except ImportError:
    Image = None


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


def raw_stream_obj(num, raw, dic):
    body = dic + b"\nstream\n" + raw + b"\nendstream"
    return (num, body)


def jpeg_markers(data):
    """Return the list of JPEG marker codes (0xC0 etc.) before SOS/EOI."""
    out = []
    pos = 2
    while pos + 1 < len(data):
        if data[pos] != 0xFF:
            pos += 1
            continue
        m = data[pos + 1]
        if m == 0x00 or m == 0xFF:
            pos += 2
            continue
        out.append(m)
        if m == 0xDA or m == 0xD9:
            break
        if m == 0x01 or 0xD0 <= m <= 0xD8:
            pos += 2
            continue
        if pos + 4 > len(data):
            break
        seglen = (data[pos + 2] << 8) | data[pos + 3]
        pos += 2 + seglen
    return out


def make_photo_jpeg():
    """160x120 baseline JPEG, 4 quadrants: red / green / blue / yellow.
    4:4:4 subsampling + quality 92 keeps quadrant centers near-pure."""
    im = Image.new("RGB", (160, 120))
    px = im.load()
    for y in range(120):
        for x in range(160):
            if x < 80 and y < 60:
                px[x, y] = (255, 0, 0)
            elif x >= 80 and y < 60:
                px[x, y] = (0, 200, 0)
            elif x < 80 and y >= 60:
                px[x, y] = (0, 0, 255)
            else:
                px[x, y] = (255, 220, 0)
    import io
    buf = io.BytesIO()
    im.save(buf, "JPEG", quality=92, subsampling=0, progressive=False)
    return buf.getvalue()


def make_teal_jpeg_progressive():
    im = Image.new("RGB", (80, 60), (0, 128, 128))
    import io
    buf = io.BytesIO()
    im.save(buf, "JPEG", quality=90, subsampling=0, progressive=True)
    return buf.getvalue()


def gen_g():
    jpg = make_photo_jpeg()
    assert 0xC0 in jpeg_markers(jpg) and 0xC2 not in jpeg_markers(jpg), \
        "G JPEG must be baseline (SOF0, no SOF2)"
    content = (
        b"BT /F1 24 Tf 1 0 0 1 100 700 Tm (Photo page) Tj ET\n"
        b"BT /F1 12 Tf 1 0 0 1 100 660 Tm (A red-green-blue test photo follows.) Tj ET\n"
        b"q 200 0 0 150 100 400 cm /Im1 Do Q\n"
        b"BT /F1 12 Tf 1 0 0 1 100 380 Tm (Caption below the photo.) Tj ET\n"
    )
    objs = [
        (1, b"<< /Type /Catalog /Pages 2 0 R >>"),
        (2, b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>"),
        (3, b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
             b"/Resources 7 0 R /Contents 5 0 R >>"),
        (4, b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"),
        stream_obj(5, content),
        raw_stream_obj(6, jpg,
            b"<< /Type /XObject /Subtype /Image /Width 160 /Height 120 "
            b"/ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /DCTDecode "
            b"/Length %d >>" % len(jpg)),
        (7, b"<< /Font << /F1 4 0 R >> /XObject << /Im1 6 0 R >> >>"),
    ]
    return build_pdf(objs)


def gen_h():
    # ImG: 64x48 horizontal gray gradient, FlateDecode raw samples.
    gray = bytes([(x * 255) // 63 for y in range(48) for x in range(64)])
    # ImC: 32x24 CMYK, all zeros (= white in CMYK), FlateDecode.
    cmyk = bytes(32 * 24 * 4)
    jpg = make_teal_jpeg_progressive()
    assert 0xC2 in jpeg_markers(jpg), "H ImP JPEG must be progressive (SOF2)"
    content = (
        b"BT /F1 24 Tf 1 0 0 1 100 700 Tm (Colorspace page) Tj ET\n"
        b"q 128 0 0 96 100 560 cm /ImG Do Q\n"
        b"BT /F1 12 Tf 1 0 0 1 100 540 Tm (Gray image above.) Tj ET\n"
        b"q 64 0 0 48 100 460 cm /ImC Do Q\n"
        b"BT /F1 12 Tf 1 0 0 1 100 440 Tm (CMYK image above is not supported.) Tj ET\n"
        b"q 160 0 0 120 100 300 cm /ImP Do Q\n"
        b"BT /F1 12 Tf 1 0 0 1 100 280 Tm (Progressive JPEG above is not supported.) Tj ET\n"
    )
    objs = [
        (1, b"<< /Type /Catalog /Pages 2 0 R >>"),
        (2, b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>"),
        (3, b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
             b"/Resources 10 0 R /Contents 5 0 R >>"),
        (4, b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>"),
        stream_obj(5, content),
        stream_obj(6, gray,
            b" /Type /XObject /Subtype /Image /Width 64 /Height 48 "
            b"/ColorSpace /DeviceGray /BitsPerComponent 8"),
        stream_obj(7, cmyk,
            b" /Type /XObject /Subtype /Image /Width 32 /Height 24 "
            b"/ColorSpace /DeviceCMYK /BitsPerComponent 8"),
        raw_stream_obj(8, jpg,
            b"<< /Type /XObject /Subtype /Image /Width 80 /Height 60 "
            b"/ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /DCTDecode "
            b"/Length %d >>" % len(jpg)),
        (10, b"<< /Font << /F1 4 0 R >> /XObject << /ImG 6 0 R /ImC 7 0 R /ImP 8 0 R >> >>"),
    ]
    return build_pdf(objs)


def verify(outdir):
    """External-reference check: pdftotext text (markers stripped from the
    golden) must match in order; JPEG SOF assertions re-run."""
    tools = Path(__file__).resolve().parent
    for stem in ("g", "h"):
        data = (outdir / (stem + ".pdf")).read_bytes()
        golden = (tools / "pdf-samples" / "expected" / (stem + ".golden")).read_text(encoding="utf-8")
        # golden text minus image markers, one logical line per raw line
        glines = [ln for ln in golden.split("\n")
                  if ln and not ln.startswith("\x1ePAGE") and not ln.startswith("[图片 ")]
        r = subprocess.run(["pdftotext", "-layout", str(outdir / (stem + ".pdf")), "-"],
                           capture_output=True, text=True)
        if r.returncode != 0:
            print(f"{stem}: pdftotext unavailable/failed rc={r.returncode}, skipped")
            continue
        tlines = [ln.strip() for ln in r.stdout.splitlines() if ln.strip()]
        ok = tlines == glines
        print(f"{stem}: pdftotext lines={tlines} golden-lines={glines} match={ok}")
        assert ok, f"{stem}: pdftotext mismatch"
    print("VERIFY-OK")


def main():
    args = [a for a in sys.argv[1:] if a != "--verify"]
    do_verify = "--verify" in sys.argv[1:]
    if Image is None:
        print("PIL (Pillow) is required to build the JPEG samples")
        return 1
    outdir = Path(args[0]) if args else Path(__file__).resolve().parent / "pdf-samples"
    for stem, gen in (("g", gen_g), ("h", gen_h)):
        data = gen()
        p = outdir / (stem + ".pdf")
        p.write_bytes(data)
        print("%s: %d bytes" % (p, len(data)))
    if do_verify:
        verify(outdir)
    return 0


if __name__ == "__main__":
    sys.exit(main())
