#!/usr/bin/env python3
"""PDF P1 reference extractor — generates golden text files for the C host test.

Implements the P1 documented extraction rule (see results/pdf-viewer-p1-report.md):
- xref table + xref stream (/W, /Index, /Prev chain), object streams (ObjStm)
- FlateDecode content streams (zlib), uncompressed streams as-is
- Content stream: BT/ET, Tf, Td/TD/Tm/T*, Tj/TJ/'/", Tc/Tw/Tz/TL
- Text: literal/hex strings mapped via /ToUnicode (bfchar + bfrange, 1- or 2-byte
  codes); no ToUnicode -> WinAnsi-ish fallback (ASCII self, 0xA0-0xFF Latin-1,
  0x80-0x9F via 32-entry WinAnsi table); unmapped code -> U+FFFD
- Separators: TJ number <= -250 -> ' '; Td/TD/Tm with a y move -> newline;
  Td/TD horizontal-only -> ' '; T*/'/" -> newline; ET -> newline
- All positions in milli-units (fixed point); line-break threshold fontsize/2
- Unknown operators are skipped and counted, never fatal

Golden layout: one file per sample, pages separated by "\\x1ePAGE <n>\\n".
Usage: pdf_ref.py <sample.pdf> ...  (writes <name>.golden next to the sample,
or --out DIR). Also prints a per-page summary for eyeballing.
"""
import re, sys, zlib
from pathlib import Path

WINANSI_HI = {  # 0x80..0x9F -> Unicode (WinAnsiEncoding high control range)
    0x80: 0x20AC, 0x81: 0xFFFD, 0x82: 0x201A, 0x83: 0x0192, 0x84: 0x201E,
    0x85: 0x2026, 0x86: 0x2020, 0x87: 0x2021, 0x88: 0x02C6, 0x89: 0x2030,
    0x8A: 0x0160, 0x8B: 0x2039, 0x8C: 0x0152, 0x8D: 0xFFFD, 0x8E: 0x017D,
    0x8F: 0xFFFD, 0x90: 0xFFFD, 0x91: 0x2018, 0x92: 0x2019, 0x93: 0x201C,
    0x94: 0x201D, 0x95: 0x2022, 0x96: 0x2013, 0x97: 0x2014, 0x98: 0x02DC,
    0x99: 0x2122, 0x9A: 0x0161, 0x9B: 0x203A, 0x9C: 0x0153, 0x9D: 0xFFFD,
    0x9E: 0x017E, 0x9F: 0x0178,
}


class PdfError(Exception):
    pass


class PDF:
    def __init__(self, data):
        self.d = data
        self.entries = {}   # num -> ('file', off) | ('objstm', stm, idx) | ('free', 0)
        self.trailer = b''
        self._osc = {}
        m = re.search(rb'startxref\s*(\d+)', data)
        if not m:
            raise PdfError('no startxref')
        self._xref_at(int(m.group(1)), 0)

    def parse_indirect(self, off):
        m = re.match(rb'(\d+)\s+(\d+)\s+obj\b', self.d[off:])
        if not m:
            raise PdfError('bad indirect obj at %d' % off)
        return int(m.group(1)), self.d[off + m.end():self.d.find(b'endobj', off)]

    def stream_data(self, body):
        m = re.search(rb'stream\r?\n', body)
        if not m:
            return None, None
        return body[:m.start()], body[m.end():body.find(b'endstream', m.end())].rstrip(b'\r\n')

    def _xref_at(self, off, depth):
        if depth > 16 or off < 0 or off >= len(self.d):
            raise PdfError('xref chain too deep / bad offset')
        if self.d[off:off + 4] == b'xref':
            pos = off + 4
            while True:
                m = re.match(rb'\s*(\d+)\s+(\d+)\s*\n', self.d[pos:])
                if not m:
                    break
                first, n = int(m.group(1)), int(m.group(2))
                pos += m.end()
                for i in range(n):
                    line = self.d[pos:pos + 20]
                    pos += 20
                    mm = re.match(rb'(\d{10}) (\d{5}) ([nf])', line)
                    if not mm:
                        raise PdfError('bad xref entry')
                    if mm.group(3) == b'n':
                        self.entries.setdefault(first + i, ('file', int(mm.group(1))))
                    else:
                        self.entries.setdefault(first + i, ('free', 0))
            tm = re.search(rb'trailer\s*<<(.*?)>>', self.d[pos:], re.S)
            if not tm:
                raise PdfError('no trailer dict')
            self.trailer = tm.group(1)
            pm = re.search(rb'/Prev\s+(\d+)', self.trailer)
            if pm:
                self._xref_at(int(pm.group(1)), depth + 1)
        else:
            num, body = self.parse_indirect(off)
            dic, raw = self.stream_data(body)
            if dic is None or b'/Type' not in dic or b'/XRef' not in dic:
                raise PdfError('xref object is not an xref stream')
            dec = self._inflate(dic, raw)
            W = [int(x) for x in re.search(rb'/W\s*\[\s*([^\]]+)\]', dic).group(1).split()]
            idxm = re.search(rb'/Index\s*\[\s*([^\]]+)\]', dic)
            size = int(re.search(rb'/Size\s+(\d+)', dic).group(1))
            idx = [int(x) for x in idxm.group(1).split()] if idxm else [0, size]
            pos = 0
            for s in range(0, len(idx), 2):
                start, cnt = idx[s], idx[s + 1]
                for i in range(cnt):
                    vals = []
                    for w in W:
                        v = 0
                        for k in range(w):
                            v = (v << 8) | dec[pos + k]
                        pos += w
                        vals.append(v)
                    f1 = vals[0] if W[0] else 1
                    if f1 == 1:
                        self.entries.setdefault(start + i, ('file', vals[1]))
                    elif f1 == 2:
                        self.entries.setdefault(start + i, ('objstm', vals[1], vals[2]))
                    else:
                        self.entries.setdefault(start + i, ('free', 0))
            self.trailer = dic
            pm = re.search(rb'/Prev\s+(\d+)', dic)
            if pm:
                self._xref_at(int(pm.group(1)), depth + 1)

    def _inflate(self, dic, raw):
        if raw is None:
            raise PdfError('stream without data')
        m = re.search(rb'/Filter\s*(\/\w+|\[)', dic)
        if not m:
            return raw
        filt = m.group(1)
        if filt == b'/FlateDecode' or filt.startswith(b'['):
            if filt.startswith(b'[') and b'/FlateDecode' not in filt:
                raise PdfError('unsupported filter %r' % filt)
            if re.search(rb'/DecodeParms\s*<<[^>]*?/Predictor\s+([2-9]|1[0-5])', dic):
                raise PdfError('FlateDecode with Predictor unsupported in P1')
            try:
                return zlib.decompress(raw)
            except zlib.error as e:
                raise PdfError('inflate failed: %s' % e)
        raise PdfError('unsupported filter %r' % filt)

    def get_obj(self, n):
        k = self.entries.get(n)
        if not k:
            return None
        if k[0] == 'file':
            _, b = self.parse_indirect(k[1])
            return b
        if k[0] == 'objstm':
            _, sn, ix = k
            if sn not in self._osc:
                _, b = self.parse_indirect(self.entries[sn][1])
                sdic, sraw = self.stream_data(b)
                sdec = self._inflate(sdic, sraw)
                N = int(re.search(rb'/N\s+(\d+)', sdic).group(1))
                First = int(re.search(rb'/First\s+(\d+)', sdic).group(1))
                hdr = [int(x) for x in sdec[:First].decode('latin1').split()]
                pairs = sorted([(hdr[2 * j + 1], hdr[2 * j]) for j in range(N)])
                objs = {}
                for kk, (ofo, on) in enumerate(pairs):
                    end = pairs[kk + 1][0] if kk + 1 < len(pairs) else len(sdec) - First
                    objs[on] = sdec[First + ofo:First + end]
                self._osc[sn] = objs
            return self._osc[sn].get(n)
        return None

    def pages(self):
        root = int(re.search(rb'/Root\s+(\d+)\s+0\s+R', self.trailer).group(1))
        cat = self.get_obj(root)
        pages_n = int(re.search(rb'/Pages\s+(\d+)\s+0\s+R', cat).group(1))
        out = []

        def walk(n, res_ref):
            o = self.get_obj(n)
            if o is None:
                raise PdfError('missing page tree node %d' % n)
            rm = re.search(rb'/Resources\s+(\d+)\s+0\s+R', o)
            if rm:
                res_ref = int(rm.group(1))
            if b'/Type /Page' in o and b'/Type /Pages' not in o:
                out.append((n, res_ref))
                return
            km = re.search(rb'/Kids\s*\[(.*?)\]', o, re.S)
            if not km:
                raise PdfError('page tree node %d has no Kids' % n)
            for kid in re.findall(rb'(\d+)\s+\d+\s+R', km.group(1)):
                walk(int(kid), res_ref)

        walk(pages_n, None)
        return out


def dict_ref(body, key):
    m = re.search(re.escape(key) + rb'\s+(\d+)\s+\d+\s+R', body)
    return int(m.group(1)) if m else None


def dict_int(body, key):
    m = re.search(re.escape(key) + rb'\s+(-?\d+)', body)
    return int(m.group(1)) if m else None


def _utf16be_units(hexstr):
    """Decode a hex string of UTF-16BE code units -> list of Unicode scalars
    (surrogate pairs combined; lone surrogates -> U+FFFD)."""
    raw = bytes.fromhex(hexstr)
    units = []
    for i in range(0, len(raw) - 1, 2):
        units.append((raw[i] << 8) | raw[i + 1])
    out = []
    i = 0
    while i < len(units):
        u = units[i]
        if 0xD800 <= u <= 0xDBFF and i + 1 < len(units) and 0xDC00 <= units[i + 1] <= 0xDFFF:
            out.append(0x10000 + ((u - 0xD800) << 10) + (units[i + 1] - 0xDC00))
            i += 2
        elif 0xD800 <= u <= 0xDFFF:
            out.append(0xFFFD)
            i += 1
        else:
            out.append(u)
            i += 1
    return out


def parse_tounicode(data):
    """data: decoded ToUnicode CMap stream bytes -> ({code:int -> str}, codelen).
    codelen comes from begincodespacerange (max endpoint byte length), capped
    at 2 for P1; destinations are UTF-16BE strings (ligatures map one code to
    several scalars, e.g. <02> -> "fi")."""
    txt = data.decode('latin1')
    mapping = {}
    codelen = 1
    for m in re.finditer(r'begincodespacerange(.*?)endcodespacerange', txt, re.S):
        for lo, hi in re.findall(r'<([0-9A-Fa-f]+)>\s*<([0-9A-Fa-f]+)>', m.group(1)):
            codelen = max(codelen, (len(lo) + 1) // 2, (len(hi) + 1) // 2)
    if codelen > 2:
        codelen = 2  # P1 cap; fonts needing 3-4 byte codes are unsupported (see Font)
    for m in re.finditer(r'beginbfchar(.*?)endbfchar', txt, re.S):
        for src, dst in re.findall(r'<([0-9A-Fa-f]+)>\s*<([0-9A-Fa-f]+)>', m.group(1)):
            code = int(src, 16)
            mapping[code] = ''.join(chr(u) for u in _utf16be_units(dst))
    for m in re.finditer(r'beginbfrange(.*?)endbfrange', txt, re.S):
        for lo, hi, dst in re.findall(r'<([0-9A-Fa-f]+)>\s*<([0-9A-Fa-f]+)>\s*<([0-9A-Fa-f]+)>', m.group(1)):
            lo, hi = int(lo, 16), int(hi, 16)
            units = _utf16be_units(dst)
            prefix = ''.join(chr(u) for u in units[:-1])
            last = units[-1]
            for c in range(lo, hi + 1):
                mapping[c] = prefix + chr(last + (c - lo))
        for lo, hi, arr in re.findall(r'<([0-9A-Fa-f]+)>\s*<([0-9A-Fa-f]+)>\s*\[(.*?)\]', m.group(1), re.S):
            lo, hi = int(lo, 16), int(hi, 16)
            dsts = re.findall(r'<([0-9A-Fa-f]+)>', arr)
            for j, dstr in enumerate(dsts):
                if lo + j <= hi:
                    mapping[lo + j] = ''.join(chr(u) for u in _utf16be_units(dstr))
    return mapping, codelen


def parse_w_array(arr_bytes, vert):
    """Parse a /W or /W2 array (bytes, outer brackets included or not) into
    [(first, last, w)] (cap 256). Grammar (PDF 32000-1:2008 Tables 120/121):
    /W:  [c [w1 w2 ...] cfirst clast w ...]
    /W2: [c [w1 vx1 vy1 ...] cfirst clast w vx vy ...]; only w is kept.
    Malformed entries are skipped, never fatal. Mirrors pdf_parse_w in
    user/pdfparse.inc."""
    toks = []
    i, n = 0, len(arr_bytes)
    while i < n:
        c = arr_bytes[i:i + 1]
        if c in b' \t\r\n':
            i += 1
        elif c == b'[':
            toks.append('[')
            i += 1
        elif c == b']':
            toks.append(']')
            i += 1
        elif c == b'-' or c == b'+' or (b'0' <= c <= b'9'):
            m = re.match(rb'[+-]?\d+', arr_bytes[i:])
            toks.append(int(m.group(0)))
            i += m.end()
        else:
            i += 1
    out = []
    j = 0
    if toks and toks[0] == '[':
        j = 1
    while j < len(toks) and len(out) < 256:
        if toks[j] == ']':
            break
        if not isinstance(toks[j], int):
            j += 1
            continue
        c = toks[j]
        j += 1
        if c < 0:
            continue
        if j < len(toks) and toks[j] == '[':
            j += 1
            cid = c
            while j < len(toks) and toks[j] != ']':
                if not isinstance(toks[j], int):
                    j += 1
                    continue
                w = toks[j]
                j += 1
                if vert:
                    if j < len(toks) and isinstance(toks[j], int):
                        j += 1
                    if j < len(toks) and isinstance(toks[j], int):
                        j += 1
                if 0 < w < 65536:
                    out.append((cid, cid, w))
                cid += 1
            if j < len(toks) and toks[j] == ']':
                j += 1
        elif j + 1 < len(toks) and isinstance(toks[j], int) and isinstance(toks[j + 1], int):
            clast, w = toks[j], toks[j + 1]
            j += 2
            if vert:
                if j < len(toks) and isinstance(toks[j], int):
                    j += 1
                if j < len(toks) and isinstance(toks[j], int):
                    j += 1
            if 0 < w < 65536 and clast >= c:
                out.append((c, clast, w))
        # else: malformed entry, best-effort skip
    return out


def width_lookup(tab, cid):
    for (a, b, w) in tab:
        if a <= cid <= b:
            return w
    return 0


class Font:
    def __init__(self, pdf, objnum):
        self.objnum = objnum
        body = pdf.get_obj(objnum)
        self.mapping = {}
        self.codelen = 1
        # P5: Type0/CID fields (defaults = simple font)
        self.is_type0 = False
        self.wmode = 0
        self.enc_identity = False
        self.desc_type = 0  # 0 unknown, 1 CIDFontType0, 2 CIDFontType2
        self.dw = 1000
        self.dw2 = 1000
        self.wtab = []
        self.w2tab = []
        self.has_csi = False
        self.csi_ok = False
        self.gidmap = 0  # 0 absent, 1 /Identity, 2 stream/indirect
        self.reg = ''
        self.ord = ''
        self.suppl = 0
        if body:
            self._load_type0(pdf, body)
        tu = dict_ref(body, b'/ToUnicode') if body else None
        if tu is not None:
            tref = pdf.get_obj(tu)
            if tref is not None:
                tdic, traw = pdf.stream_data(tref)
                try:
                    tdec = pdf._inflate(tdic, traw)
                    self.mapping, self.codelen = parse_tounicode(tdec)
                except PdfError:
                    pass
        self.has_tounicode = bool(self.mapping)
        if self.is_type0 and self.codelen < 2:
            self.codelen = 2

    def _load_type0(self, pdf, body):
        m = re.search(rb'/Subtype\s+/(\w+)', body)
        if not m or m.group(1) != b'Type0':
            return
        self.is_type0 = True
        m = re.search(rb'/Encoding\s+/([\w-]+)', body)
        if m and m.group(1) in (b'Identity-H', b'Identity-V'):
            self.enc_identity = True
        wm = dict_int(body, b'/WMode')
        self.wmode = 1 if wm == 1 else 0
        dm = re.search(rb'/DescendantFonts\s*\[(.*?)\]', body, re.S)
        if not dm:
            return
        refs = re.findall(rb'(\d+)\s+\d+\s+R', dm.group(1))
        if not refs:
            return
        cbody = pdf.get_obj(int(refs[0]))
        if cbody is None:
            return
        m = re.search(rb'/Subtype\s+/(\w+)', cbody)
        if m:
            if m.group(1) == b'CIDFontType0':
                self.desc_type = 1
            elif m.group(1) == b'CIDFontType2':
                self.desc_type = 2
        dw = dict_int(cbody, b'/DW')
        if dw is not None and 0 < dw < 65536:
            self.dw = dw
        dw2 = dict_int(cbody, b'/DW2')
        if dw2 is not None and 0 < dw2 < 65536:
            self.dw2 = dw2
        self._load_csi(pdf, cbody)
        m = re.search(rb'/CIDToGIDMap\s+/(\w+)', cbody)
        if m:
            self.gidmap = 1 if m.group(1) == b'Identity' else 2
        elif re.search(rb'/CIDToGIDMap\s+\d+\s+\d+\s+R', cbody):
            self.gidmap = 2
        self.wtab = self._load_w(pdf, cbody, b'/W')
        self.w2tab = self._load_w(pdf, cbody, b'/W2')

    def _load_csi(self, pdf, cbody):
        m = re.search(rb'/CIDSystemInfo\s*<<(.*?)>>', cbody, re.S)
        dic = None
        if m:
            dic = m.group(1)
        else:
            rm = re.search(rb'/CIDSystemInfo\s+(\d+)\s+\d+\s+R', cbody)
            if rm:
                o = pdf.get_obj(int(rm.group(1)))
                if o is not None:
                    mm = re.search(rb'<<(.*?)>>', o, re.S)
                    dic = mm.group(1) if mm else None
        if dic is None:
            return
        self.has_csi = True
        m = re.search(rb'/Registry\s*(?:/([\w-]+)|\(([^)]*)\))', dic)
        if m:
            self.reg = (m.group(1) or m.group(2) or b'').decode('latin1')
        m = re.search(rb'/Ordering\s*(?:/([\w-]+)|\(([^)]*)\))', dic)
        if m:
            self.ord = (m.group(1) or m.group(2) or b'').decode('latin1')
        s = dict_int(dic, b'/Supplement')
        if s is not None:
            self.suppl = s
        self.csi_ok = bool(self.reg and self.ord)

    def _load_w(self, pdf, cbody, key):
        # direct array (balanced brackets) or indirect object holding it
        m = re.search(re.escape(key) + rb'\s*\[', cbody)
        if m:
            start = m.end() - 1  # at '['
            depth = 0
            j = start
            while j < len(cbody):
                if cbody[j:j + 1] == b'[':
                    depth += 1
                elif cbody[j:j + 1] == b']':
                    depth -= 1
                    if depth == 0:
                        break
                j += 1
            return parse_w_array(cbody[start:j + 1], vert=(key == b'/W2'))
        rm = re.search(re.escape(key) + rb'\s+(\d+)\s+\d+\s+R', cbody)
        if rm:
            o = pdf.get_obj(int(rm.group(1)))
            if o is not None:
                return parse_w_array(o, vert=(key == b'/W2'))
        return []

    def map_code(self, code):
        """-> str (usually one char; ligatures give several)."""
        if code in self.mapping:
            return self.mapping[code]
        if self.is_type0:
            # CID, not a Latin-1 codepoint: no honest mapping without ToUnicode
            return '\ufffd'
        if 0x20 <= code <= 0x7E or 0xA0 <= code <= 0xFF:
            return chr(code)
        if 0x80 <= code <= 0x9F:
            return chr(WINANSI_HI.get(code, 0xFFFD))
        return '\ufffd'


# ---- content stream tokenizer ----
def tokenize(s):
    """Yield tokens: ('num', int-milli), ('name', bytes), ('str', bytes),
    ('hex', bytes), ('op', bytes), ('arr_start',), ('arr_end',), ('dict', bytes)."""
    i, n = 0, len(s)
    while i < n:
        c = s[i:i + 1]
        if c in b' \t\r\n\x00\x0c':
            i += 1
        elif c == b'%':
            j = s.find(b'\n', i)
            i = n if j < 0 else j + 1
        elif c == b'(':
            depth, j, out = 1, i + 1, bytearray()
            while j < n and depth:
                ch = s[j]
                if ch == 0x5C:  # backslash
                    j += 1
                    if j >= n:
                        break
                    e = s[j]
                    if e in b'nrtbf':
                        out.append({ord('n'): 10, ord('r'): 13, ord('t'): 9,
                                    ord('b'): 8, ord('f'): 12}[e])
                        j += 1
                    elif e in b'()\\':
                        out.append(e)
                        j += 1
                    elif 0x30 <= e <= 0x37:
                        v, k = 0, 0
                        while k < 3 and j < n and 0x30 <= s[j] <= 0x37:
                            v = v * 8 + (s[j] - 0x30)
                            j += 1
                            k += 1
                        out.append(v & 0xFF)
                    elif e in (10, 13):
                        j += 1
                        if e == 13 and j < n and s[j] == 10:
                            j += 1
                    else:
                        out.append(e)
                        j += 1
                elif ch == 0x28:
                    depth += 1
                    out.append(ch)
                    j += 1
                elif ch == 0x29:
                    depth -= 1
                    if depth:
                        out.append(ch)
                    j += 1
                else:
                    out.append(ch)
                    j += 1
            yield ('str', bytes(out))
            i = j
        elif c == b'<':
            if s[i:i + 2] == b'<<':
                depth, j = 2, i + 2
                while j < n and depth:
                    if s[j:j + 2] == b'<<':
                        depth += 1
                        j += 2
                    elif s[j:j + 2] == b'>>':
                        depth -= 1
                        j += 2
                    else:
                        j += 1
                yield ('dict', s[i:j])
                i = j
            else:
                j = s.find(b'>', i)
                hx = re.sub(rb'\s+', b'', s[i + 1:j])
                if len(hx) % 2:
                    hx += b'0'
                yield ('hex', bytes.fromhex(hx.decode('latin1')))
                i = j + 1
        elif c == b'[':
            yield ('arr_start',)
            i += 1
        elif c == b']':
            yield ('arr_end',)
            i += 1
        elif c == b'/':
            m = re.match(rb'/[^\s\[\]()<>/%]+', s[i:])
            yield ('name', m.group(0)[1:])
            i += m.end()
        elif c == b'-' or c == b'+' or c == b'.' or (b'0' <= c <= b'9'):
            m = re.match(rb'[+-]?(\d+\.?\d*|\.\d+)', s[i:])
            yield ('num', parse_num(m.group(0)))
            i += m.end()
        else:
            m = re.match(rb"[A-Za-z0-9*'\"']+", s[i:])
            if m:
                yield ('op', m.group(0))
                i += m.end()
            else:
                i += 1


def parse_num(tok):
    tok = tok.decode('latin1')
    if '.' in tok:
        ip, _, fp = tok.partition('.')
        sign = -1 if ip.startswith('-') else 1
        ip = ip.lstrip('+-')
        return sign * (int(ip or '0') * 1000 + int((fp + '000')[:3]))
    return int(tok) * 1000


def est_adv(cp, size):
    """P3 intra-run advance estimate (milli-points), identical rule to
    pdf_est_adv_milli in user/pdfparse.inc and the guest viewer: Latin
    3/5 of fontsize, CJK 1x fontsize. NOT a /Widths metric advance."""
    return size * 3 // 5 if cp < 0x80 else size


def adv_h(font, cid, uni_cp, size):
    """P5 horizontal advance (milli-points) for one codepoint: /W table
    when the font is Type0 with an Identity encoding (code == CID), else
    /DW, else the P3 estimate. Mirrors pdf_adv_h in user/pdfparse.inc."""
    if font is not None and font.is_type0:
        if font.enc_identity and font.wtab:
            w = width_lookup(font.wtab, cid)
            if w:
                return w * size // 1000
        return font.dw * size // 1000
    return est_adv(uni_cp, size)


def adv_v(font, cid, uni_cp, size):
    """P5 vertical advance (WMode 1): /W2 table, else /DW2, else P3
    estimate. Mirrors pdf_adv_v in user/pdfparse.inc."""
    if font is not None and font.is_type0:
        if font.enc_identity and font.w2tab:
            w = width_lookup(font.w2tab, cid)
            if w:
                return w * size // 1000
        return font.dw2 * size // 1000
    return est_adv(uni_cp, size)


def jpeg_markers(data):
    """JPEG marker codes before SOS/EOI (mirrors pdf_jpeg_is_progressive
    in user/pdfparse.inc): 0xC0 = baseline SOF0, 0xC2 = progressive SOF2."""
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
        pos += 2 + ((data[pos + 2] << 8) | data[pos + 3])
    return out


def image_status(pdf, objnum):
    """Classify an image XObject dict WITHOUT decoding pixels.
    Returns None when the object is not an image / not classifiable (the
    caller counts the Do as skipped, no marker), else
    (width, height, cs, status) with cs 0 unknown / 1 DeviceGray /
    2 DeviceRGB / 3 other, status 0 ok / 1 colorspace / 2 filter-bpc /
    3 decode-fail / 4 too big / 5 progressive JPEG.
    Mirrors pdf_image_classify in user/pdfparse.inc exactly (same order
    of checks, same caps: W/H <= 2048, W*H <= 2_000_000)."""
    body = pdf.get_obj(objnum)
    if body is None:
        return None
    dic, raw = pdf.stream_data(body)
    if dic is None:
        return None
    sm = re.search(rb'/Subtype\s*/(\w+)', dic)
    if not sm or sm.group(1) != b'Image':
        return None
    if re.search(rb'/ImageMask\s+true', dic):
        w = dict_int(dic, b'/Width')
        h = dict_int(dic, b'/Height')
        if w is None or h is None or w <= 0 or h <= 0:
            return None
        return (w, h, 0, 2)
    w = dict_int(dic, b'/Width')
    h = dict_int(dic, b'/Height')
    if w is None or h is None or w <= 0 or h <= 0:
        return None
    if w > 2048 or h > 2048 or w * h > 2000000:
        return (w, h, 0, 4)
    # colorspace: first name in the value (name or array form)
    cs = 0
    cm = re.search(rb'/ColorSpace\s*(\/\w+|\[)', dic)
    if cm:
        if cm.group(1).startswith(b'/'):
            csname = cm.group(1)[1:].decode('latin1')
        else:
            nm = re.search(rb'/(\w+)', dic[cm.start():])
            csname = nm.group(1).decode('latin1') if nm else ''
        if csname == 'DeviceGray':
            cs = 1
        elif csname == 'DeviceRGB':
            cs = 2
        elif csname == 'DeviceCMYK':
            cs = 4
        else:
            cs = 3
    if cs == 0 or cs == 3:
        return (w, h, cs, 1)
    bpc = dict_int(dic, b'/BitsPerComponent')
    if bpc is None:
        return (w, h, cs, 2)
    if cs == 1 and bpc not in (1, 8):
        return (w, h, cs, 2)
    if cs == 2 and bpc != 8:
        return (w, h, cs, 2)
    if cs == 4 and bpc != 8:
        return (w, h, cs, 2)
    # /Decode arity + range (absent = default; wrong = unsupported)
    dm = re.search(rb'/Decode\s*\[([^\]]*)\]', dic)
    if dm:
        try:
            vals = [float(x) for x in dm.group(1).split()]
        except ValueError:
            return (w, h, cs, 2)
        want = 2 if cs == 1 else 8 if cs == 4 else 6
        if len(vals) != want or any(v < 0.0 or v > 1.0 for v in vals):
            return (w, h, cs, 2)
    # filters: exactly one of DCTDecode / FlateDecode / none
    fm = re.search(rb'/Filter\s*(\/\w+|\[[^\]]*\])', dic)
    filt = None
    if fm:
        names = re.findall(rb'/(\w+)', fm.group(1))
        if len(names) != 1:
            return (w, h, cs, 2)
        filt = names[0].decode('latin1')
    if re.search(rb'/DecodeParms\s*<<[^>]*?/Predictor\s+([2-9]|1[0-5])', dic):
        return (w, h, cs, 2)
    if filt is None or filt == 'FlateDecode':
        return (w, h, cs, 0)
    if filt == 'DCTDecode':
        if raw is None or len(raw) < 2 or raw[0] != 0xFF or raw[1] != 0xD8:
            return (w, h, cs, 3)
        marks = jpeg_markers(raw)
        if 0xC2 in marks or 0xC0 in marks:   # s93: progressive supported
            return (w, h, cs, 0)
        return (w, h, cs, 3)
    return (w, h, cs, 2)


def extract_page_text(pdf, page_obj, res_ref, runs_out=None, images_out=None):
    """Extract page text; when runs_out is a list, append one run tuple
    (byte_off, byte_len, x, y, size_milli) per emitted string, in order.
    x/y/size are the true text-space pen/fontsize at emission (milli).
    When images_out is a list, append one image tuple per image Do:
    (byte_off, byte_len, x, y, w, h, wpx, hpx, cs, status) -- the marker
    bytes in the text plus the CTM placement rect (milli-points). The
    marker text itself ('[图片 N: WxH]') is part of the extracted text,
    exactly as in user/pdfparse.inc (P6)."""
    res = pdf.get_obj(res_ref) if res_ref else None
    fonts = {}
    xobjects = {}
    if res:
        fm = re.search(rb'/Font\s*<<(.*?)>>', res, re.S)
        if fm:
            for name, num in re.findall(rb'/(F\w+)\s+(\d+)\s+\d+\s+R', fm.group(1)):
                fonts[name.decode('latin1')] = Font(pdf, int(num))
        xm = re.search(rb'/XObject\s*<<(.*?)>>', res, re.S)
        if xm:
            for name, num in re.findall(rb'/(\w+)\s+(\d+)\s+\d+\s+R', xm.group(1)):
                xobjects[name.decode('latin1')] = int(num)
    page = pdf.get_obj(page_obj)
    cont = re.search(rb'/Contents\s*\[(.*?)\]', page, re.S)
    refs = []
    if cont:
        refs = [int(x) for x in re.findall(rb'(\d+)\s+\d+\s+R', cont.group(1))]
    else:
        r = dict_ref(page, b'/Contents')
        if r is not None:
            refs = [r]
    out = []
    skipped_ops = {}
    # byte length of the text so far (runs use byte offsets, like the C
    # guest's `out` buffer). Separators are 1 byte each; string bytes are
    # counted from the appended str's UTF-8 encoding.
    blen = [0]

    def put_space():
        if out and out[-1] not in (' ', '\n'):
            out.append(' ')
            blen[0] += 1

    def put_nl():
        if out and out[-1] != '\n':
            out.append('\n')
            blen[0] += 1

    # text state (milli units)
    font = None
    fontsize = 12000
    leading = 0
    penx, peny = 0, 0
    last_y = None
    # graphics state (milli units): CTM + save/restore stack (P6)
    ctm = [1000, 0, 0, 1000, 0, 0]
    gstack = []
    img_idx = 0
    for ref in refs:
        cbody = pdf.get_obj(ref)
        if cbody is None:
            raise PdfError('missing content stream %d' % ref)
        cdic, craw = pdf.stream_data(cbody)
        dec = pdf._inflate(cdic, craw) if cdic is not None else craw
        stack = []
        for tok in tokenize(dec):
            kind = tok[0]
            if kind in ('num', 'name', 'str', 'hex'):
                stack.append(tok)
                if len(stack) > 1024:
                    # Operand stack bound (not an array): a TJ array with a
                    # long dot leader holds ~70 elements; the old cap of 64
                    # silently dropped the leading elements of such arrays
                    # (e.g. "4.5" and "4.7 Rolling C" on crc p1). Arrays
                    # are collected on the stack too, so the cap must clear
                    # any real TJ array (max seen: 71 tokens).
                    stack = stack[-1024:]
                continue
            if kind == 'arr_start':
                stack.append(('arr', []))
                continue
            if kind == 'arr_end':
                arr = []
                while stack and stack[-1][0] != 'arr':
                    arr.append(stack.pop())
                if stack:
                    stack.pop()
                arr.reverse()
                stack.append(('arr', arr))
                continue
            if kind == 'dict':
                stack.append(('dict', tok[1]))
                continue
            op = tok[1]
            args = stack
            stack = []
            if op == b'BT':
                penx, peny, last_y = 0, 0, None
            elif op == b'ET':
                put_nl()
            elif op == b'Tf':
                if len(args) >= 2 and args[-2][0] == 'name' and args[-1][0] == 'num':
                    font = fonts.get(args[-2][1].decode('latin1'))
                    fontsize = args[-1][1]
            elif op == b'Td':
                if len(args) >= 2:
                    tx, ty = args[-2][1], args[-1][1]
                    if ty != 0:
                        put_nl()
                    elif tx != 0:
                        put_space()
                    penx += tx
                    peny += ty
                    last_y = peny
            elif op == b'TD':
                if len(args) >= 2:
                    tx, ty = args[-2][1], args[-1][1]
                    leading = -ty
                    if ty != 0:
                        put_nl()
                    elif tx != 0:
                        put_space()
                    penx += tx
                    peny += ty
                    last_y = peny
            elif op == b'Tm':
                if len(args) >= 6:
                    e, f = args[-2][1], args[-1][1]
                    if last_y is None or abs(f - last_y) > fontsize // 2:
                        put_nl()
                    elif abs(e - penx) > fontsize // 2:
                        put_space()
                    penx, peny, last_y = e, f, f
            elif op == b'T*':
                peny -= leading
                put_nl()
                last_y = peny
            elif op == b'TL':
                if args and args[-1][0] == 'num':
                    leading = args[-1][1]
            elif op in (b'Tj', b'TJ', b"'", b'"'):
                if op in (b"'", b'"'):
                    put_nl()
                if not args:
                    continue
                show = args[-1]
                def _emit(raw):
                    nonlocal penx, peny
                    glyphs = append_string(raw, font)  # [(code, text)]
                    if not glyphs:
                        return
                    if font is not None and font.is_type0:
                        # P5: one run per glyph at the true pen; the pen
                        # then advances by the font's width table. In
                        # vertical mode a newline follows each glyph so
                        # the flow layout shows the run as a column.
                        for (code, gtext) in glyphs:
                            if not gtext:
                                continue
                            if runs_out is not None:
                                runs_out.append((blen[0], len(gtext.encode('utf-8')),
                                                 penx, peny, fontsize))
                            out.extend(gtext)
                            blen[0] += len(gtext.encode('utf-8'))
                            cp = ord(gtext[0])
                            if font.wmode:
                                peny -= adv_v(font, code, cp, fontsize)
                                out.append('\n')
                                blen[0] += 1
                            else:
                                penx += adv_h(font, code, cp, fontsize)
                    else:
                        stext = ''.join(t for (_c, t) in glyphs)
                        if stext:
                            if runs_out is not None:
                                runs_out.append((blen[0], len(stext.encode('utf-8')),
                                                 penx, peny, fontsize))
                            out.extend(stext)
                            blen[0] += len(stext.encode('utf-8'))
                if op == b'Tj' and show[0] in ('str', 'hex'):
                    _emit(show[1])
                elif op == b'TJ' and show[0] == 'arr':
                    for el in show[1]:
                        if el[0] in ('str', 'hex'):
                            _emit(el[1])
                        elif el[0] == 'num' and el[1] <= -250000:
                            put_space()
                elif op in (b"'", b'"') and show[0] in ('str', 'hex'):
                    _emit(show[1])
            elif op == b'q':
                if len(gstack) < 16:
                    gstack.append(list(ctm))
            elif op == b'Q':
                if gstack:
                    ctm = gstack.pop()
            elif op == b'cm':
                if len(args) >= 6 and all(a[0] == 'num' for a in args[-6:]):
                    a, b, c, d, e, f = [x[1] for x in args[-6:]]
                    A, B, C, D, E, F = ctm
                    ctm = [(a * A + c * B) // 1000, (b * A + d * B) // 1000,
                           (a * C + c * D) // 1000, (b * C + d * D) // 1000,
                           (a * E + c * F) // 1000 + e, (b * E + d * F) // 1000 + f]
            elif op == b'Do':
                if args and args[-1][0] == 'name':
                    name = args[-1][1].decode('latin1')
                    if name in xobjects:
                        info = image_status(pdf, xobjects[name])
                        if info is not None:
                            img_idx += 1
                            wpx, hpx, cs, status = info
                            a, b, c, d, e, f = ctm
                            xs = [e, a + e, c + e, a + c + e]
                            ys = [f, b + f, d + f, b + d + f]
                            ix, iy = min(xs), min(ys)
                            iw, ih = max(xs) - ix, max(ys) - iy
                            marker = '[图片 %d: %dx%d]' % (img_idx, wpx, hpx)
                            mb = marker.encode('utf-8')
                            if out and out[-1] != '\n':
                                out.append('\n')
                                blen[0] += 1
                            if images_out is not None:
                                images_out.append((blen[0], len(mb), ix, iy, iw, ih,
                                                   wpx, hpx, cs, status))
                            out.extend(marker)
                            blen[0] += len(mb)
                            out.append('\n')
                            blen[0] += 1
                        else:
                            skipped_ops['Do'] = skipped_ops.get('Do', 0) + 1
                    else:
                        skipped_ops['Do'] = skipped_ops.get('Do', 0) + 1
            elif op in (b'Tc', b'Tw', b'Tz', b'TL', b'Tr', b'Ts'):
                pass
            else:
                skipped_ops[op.decode('latin1', 'replace')] = skipped_ops.get(op.decode('latin1', 'replace'), 0) + 1
    return ''.join(out), skipped_ops


def append_string(raw, font):
    """Decode one content string to a list of (code, text) pairs, one per
    character code (usually one char; ligatures give several; unmapped
    gives U+FFFD). Callers join for simple fonts; Type0 fonts consume
    per-glyph (runs + pen advance). (P3: callers extend `out` themselves
    so run byte offsets stay exact.)"""
    chars = []
    if font is None:
        # no font selected: fall back to Latin-1 passthrough
        for b in raw:
            chars.append((b, chr(b)))
        return chars
    cl = font.codelen
    i = 0
    while i < len(raw):
        if cl == 2 and i + 1 < len(raw):
            code = (raw[i] << 8) | raw[i + 1]
            i += 2
        else:
            code = raw[i]
            i += 1
        chars.append((code, font.map_code(code)))
    return chars


def search_doc(pdf, query):
    """Full-document byte search. Returns (total, hits) where each hit is
    (page, byte_off, x_milli, y_milli, size_milli); x is the run start plus
    the est-advance of the codepoints before the hit inside its run."""
    q = query.encode('utf-8')
    total = 0
    hits = []
    for pi, (pobj, res) in enumerate(pdf.pages()):
        runs = []
        text, _sk = extract_page_text(pdf, pobj, res, runs_out=runs)
        tb = text.encode('utf-8')
        # char index -> byte offset map (runs use byte offsets)
        cmap = [0] * (len(text) + 1)
        b = 0
        for ci, ch in enumerate(text):
            cmap[ci] = b
            b += len(ch.encode('utf-8'))
        cmap[len(text)] = b
        start = 0
        while True:
            ci = text.find(query, start)
            if ci < 0:
                break
            total += 1
            boff = cmap[ci]
            # locate the run holding this byte offset
            x = y = size = 0
            for (roff, rlen, rx, ry, rs) in runs:
                if roff <= boff < roff + rlen:
                    x = rx
                    y = ry
                    size = rs
                    # sum est advance over the run's chars before the hit
                    rtext = tb[roff:roff + rlen].decode('utf-8', 'replace')
                    upto = boff - roff
                    adv = 0
                    bi = 0
                    for ch in rtext:
                        cb = len(ch.encode('utf-8'))
                        if bi >= upto:
                            break
                        adv += est_adv(ord(ch), rs)
                        bi += cb
                    x = rx + adv
                    break
            hits.append((pi, boff, x, y, size))
            start = ci + len(query)
    return total, hits


def main():
    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument('pdfs', nargs='+')
    ap.add_argument('--out', default=None)
    ap.add_argument('--runs-out', default=None,
                    help='write <stem>.runs files (one run per line: off len x y size)')
    ap.add_argument('--images-out', default=None,
                    help='write <stem>.images files (one image per line: page idx off len x y w h wpx hpx cs status)')
    ap.add_argument('--search', default=None,
                    help='query string: print SEARCH total + HIT lines')
    a = ap.parse_args()
    for path in a.pdfs:
        data = Path(path).read_bytes()
        pdf = PDF(data)
        plist = pdf.pages()
        print('%s: pages=%d entries=%d' % (path, len(plist), len(pdf.entries)))
        golden = []
        for pi, (pobj, res) in enumerate(plist):
            text, skipped = extract_page_text(pdf, pobj, res)
            golden.append('\x1ePAGE %d\n' % pi + text)
            print('  p%-3d obj=%-4d chars=%-5d lines=%-3d skipped=%s' % (
                pi, pobj, len(text), text.count('\n'), skipped))
        if a.out:
            outp = Path(a.out) / (Path(path).stem + '.golden')
            outp.write_text(''.join(golden), encoding='utf-8')
            print('  golden ->', outp)
        if a.runs_out:
            rdir = Path(a.runs_out)
            rdir.mkdir(parents=True, exist_ok=True)
            lines = []
            for pi, (pobj, res) in enumerate(plist):
                runs = []
                extract_page_text(pdf, pobj, res, runs_out=runs)
                lines.append('\x1ePAGE %d\n' % pi)
                for (off, ln, x, y, sz) in runs:
                    lines.append('%d %d %d %d %d\n' % (off, ln, x, y, sz))
            rp = rdir / (Path(path).stem + '.runs')
            rp.write_text(''.join(lines), encoding='utf-8')
            print('  runs ->', rp)
        if a.images_out:
            idir = Path(a.images_out)
            idir.mkdir(parents=True, exist_ok=True)
            # line format: page idx off len x y w h wpx hpx cs status;
            # idx is the 1-based image index on the page
            lines = []
            for pi, (pobj, res) in enumerate(plist):
                imgs = []
                extract_page_text(pdf, pobj, res, images_out=imgs)
                for ii, (off, ln, x, y, w, h, wpx, hpx, cs, status) in enumerate(imgs, 1):
                    lines.append('%d %d %d %d %d %d %d %d %d %d %d %d\n' % (
                        pi, ii, off, ln, x, y, w, h, wpx, hpx, cs, status))
            ip = idir / (Path(path).stem + '.images')
            ip.write_text(''.join(lines), encoding='utf-8')
            print('  images ->', ip)
        if a.search:
            total, hits = search_doc(pdf, a.search)
            print('SEARCH %s %s total=%d' % (Path(path).stem, a.search, total))
            for (pi, boff, x, y, sz) in hits:
                print('HIT %d %d %d %d %d' % (pi, boff, x, y, sz))


if __name__ == '__main__':
    main()
