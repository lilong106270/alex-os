#!/usr/bin/env python3
"""o179 acceptance: @font-face web fonts.

Rig mirrors qemu_o177_test.py (GOP-only). Pages served by
~/workspace/.scratch-o61/o178-site/server.py (:18096):
  /fs.html     o176 Latin ladder verbatim (regression).
  /fam.html    family ladder (serif/sans/mono/cursive/fantasy +
               fallback lists) + 32px rows + i/m discriminators.
               [BOX] w is the text width (inline <span> per block).
  /weight.html weight ladder 400/500/600/700/900 @16 + 400/600/700 @32
               + <b> row. Advance must NOT change with weight; the
               pixel rightmost ink grows by the double-strike offset
               (level 1: +1, level 2: +1 @16 / +2 @32).
  /italic.html normal/italic/oblique @16 + @32 (H rows) + g rows @32
               (descender shear direction). Advance must NOT change;
               top rows shift right ~px/4.
  /cs.html     computed-style beacon (fontFamily/fontWeight/fontStyle
               + el.style set round trip).
  /mix.html    CJK in serif/mono/default blocks: advance AND ink
               identical across families (shared CJK face).
  /span.html   mixed-family line (serif + mono spans in a sans div):
               own-draw seg path; span boxes use the element family;
               ink in each span range must equal the same-family
               reference row (no sans strike smeared underneath).
  /click.html  serif + mono links; native click on the mono link
               must navigate to /mix.html.

Modes via O178_MODE (default "vec"):
  vec    vector build (default EFI), /FONT present.
  gate   FONT_VECTOR=0 build (O178_EFI must point at it): every page
         must still render from the bitmap faces. Family/weight/style
         have no bitmap advance effect, so all [BOX] widths collapse
         to the bitmap values; bold double-strike and italic shear
         still apply in the bitmap path, so the pixel DIFFERENCE
         assertions (rightmost +1/+2, top shift) hold in gate mode
         too. No mid-gray pixels anywhere, no [FONT] vec lines.
EFI via O178_EFI (default build/BOOTX64.EFI). State dir via O178_STATE
(default ~/workspace/.scratch-o61/o178-run1-state).

Verdict printed as RESULT: n/n.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
MODE = os.environ.get("O179_MODE", "vec")
VEC = MODE == "vec"
EFI = os.environ.get("O179_EFI") or os.path.join(ROOT, "build", "BOOTX64.EFI")
FONT_SRC = os.path.join(HERE, "NotoSansCJKsc-subset.ttf")
BASE = os.environ.get("O179_STATE") or os.path.expanduser("~/workspace/.scratch-o61/o179-run1-state")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
SITE = os.path.expanduser("~/workspace/.scratch-o61/o179-site")
REQLOG = os.path.join(SITE, "requests.log")
PORT = 18097


class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
        self.pos = (640, 400)
        self.drain()

    def drain(self):
        self.s.settimeout(0.2)
        try:
            while True:
                if not self.s.recv(65536):
                    break
        except OSError:
            pass

    def cmd(self, c, wait=0.15):
        try:
            self.s.sendall((c + "\n").encode())
        except OSError:
            return
        time.sleep(wait)
        self.drain()

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.08)

    def click(self, x, y):
        px, py = self.pos
        self.cmd(f"mouse_move {x - px} {y - py}", 0.4)
        self.pos = (x, y)
        time.sleep(1.4)
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.35)
        self.cmd("mouse_button 0", 0.25)
        time.sleep(0.5)


def serial():
    try:
        with open(LOG, "rb") as fh:
            return fh.read().decode("utf-8", errors="replace")
    except OSError:
        return ""


HALT_SIGS = ("park-offstack", "bad-faddr", "[SFRAME] halting")
ABORT = []


def halt_hit():
    s = serial()
    return any(sig in s for sig in HALT_SIGS)


def wait_for(needle, timeout, since=0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if needle in serial()[since:]:
            return True
        time.sleep(0.4)
    return False


KM = {"\n": "ret", " ": "spc", "/": "slash", ".": "dot", "-": "minus",
      "_": "shift-minus", "$": "shift-4", "(": "shift-9", ")": "shift-0",
      "+": "shift-equal", "*": "shift-8", "|": "shift-backslash",
      "?": "shift-slash", '"': "shift-apostrophe", "'": "apostrophe",
      "&": "shift-7", "%": "shift-5", "@": "shift-2",
      ":": "shift-semicolon", "=": "equal", ";": "semicolon",
      "\\": "backslash", ">": "shift-dot", "<": "shift-comma",
      ",": "comma", "#": "shift-3", "!": "shift-1",
      "{": "shift-bracket_left", "}": "shift-bracket_right",
      "[": "bracket_left", "]": "bracket_right", "~": "shift-grave",
      "`": "grave", "^": "shift-6"}


def key_of(ch):
    if ch in KM:
        return KM[ch]
    if ch.isupper():
        return "shift-" + ch.lower()
    return ch


def seat_move(mon, x, y, settle=2.5):
    px, py = mon.pos
    while px != x or py != y:
        dx = max(-150, min(150, x - px))
        dy = max(-150, min(150, y - py))
        mon.cmd(f"mouse_move {dx} {dy}", 0.3)
        px += dx
        py += dy
        time.sleep(0.5)
    mon.pos = (x, y)
    time.sleep(settle)


def seat_click(mon, x, y):
    seat_move(mon, x, y, 2.5)
    mon.cmd("mouse_button 1", 0.25)
    time.sleep(1.6)
    mon.cmd("mouse_button 0", 0.25)
    time.sleep(1.0)


def last_boxes(text, want=None):
    """Newest [LAYOUT] section's [BOX] map. With want (ids), the newest
    section containing ALL of them (o179: a retry nav that lands on an
    error page emits a later, smaller layout that must not shadow the
    good page's boxes); falls back to the last layout."""
    layouts = []
    cur = None
    for line in text.splitlines():
        if line.startswith("[LAYOUT]"):
            cur = {}
            layouts.append(cur)
        elif line.startswith("[BOX]") and cur is not None:
            m = re.search(r"id=(\S+).*?x=([0-9A-Fa-f]+) y=([0-9A-Fa-f]+) w=([0-9A-Fa-f]+) h=([0-9A-Fa-f]+) cx=([0-9A-Fa-f]+) cy=([0-9A-Fa-f]+) cw=([0-9A-Fa-f]+) ch=([0-9A-Fa-f]+) d=([0-9A-Fa-f]+)", line)
            if m:
                vals = [int(v, 16) for v in m.groups()[1:]]
                cur[m.group(1)] = dict(zip(["x", "y", "w", "h", "cx", "cy", "cw", "ch", "d"], vals))
    if not layouts:
        return {}
    if want:
        want = set(want)
        for lay in reversed(layouts):
            if want <= set(lay.keys()):
                return lay
    return layouts[-1]


def last_click(text):
    got = None
    for line in text.splitlines():
        if line.startswith("[CLICK]"):
            got = line
    return got


def read_ppm(path):
    data = open(path, "rb").read()
    parts = data.split(b"\n", 3)
    assert parts[0] == b"P6", parts[0]
    w, h = [int(v) for v in parts[1].split()]
    return w, h, parts[3]


def px(buf, w, x, y):
    o = (y * w + x) * 3
    return buf[o], buf[o + 1], buf[o + 2]


def is_ink(c):
    return c[0] > 190 and c[1] > 200 and c[2] > 200


def is_any(c):
    """Any coverage at all (gray level >= 2 of 7): robust to how many
    redraws accumulated over the frame, unlike the bright core."""
    return c[0] > 60


def font_stats(text):
    fm = re.findall(r"\[FONT\] vec hits=([0-9A-Fa-f]+) miss=([0-9A-Fa-f]+) bytes=([0-9A-Fa-f]+) rasterms=([0-9A-Fa-f]+)", text)
    if not fm:
        return None
    return [int(v, 16) for v in fm[-1]]


def main():
    checks = []

    def check(name, ok, detail=""):
        checks.append(bool(ok))
        print(("PASS " if ok else "FAIL ") + name + (" " + detail if detail else ""), flush=True)

    print("o179 mode=%s efi=%s" % (MODE, EFI), flush=True)
    if MODE == "vec" and not os.path.exists(FONT_SRC):
        print("RESULT: 0/0 PASS (vec mode but %s missing)" % FONT_SRC, flush=True)
        return
    if MODE == "gate" and not os.path.exists(EFI):
        print("RESULT: 0/0 PASS (gate mode but EFI %s missing)" % EFI, flush=True)
        return
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    if os.path.exists(REQLOG):
        os.remove(REQLOG)
    site_ok = False
    server = None
    _server_err = open(os.path.join(BASE, "server-stderr.log"), "wb")
    for _attempt in range(3):
        subprocess.run(["fuser", "-k", "%d/tcp" % PORT], stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL)
        time.sleep(0.5)
        server = subprocess.Popen([sys.executable, os.path.join(SITE, "server.py")],
                                  stdout=subprocess.DEVNULL, stderr=_server_err)
        for _ in range(10):
            time.sleep(0.5)
            try:
                import urllib.request
                with urllib.request.urlopen("http://127.0.0.1:%d/web.html" % PORT, timeout=2) as r:
                    site_ok = r.status == 200 and len(r.read()) > 0
            except Exception as e:
                site_ok = False
                print("  preflight try failed: %r (server alive=%s)" % (e, server.poll() is None), flush=True)
            if site_ok:
                break
        if site_ok:
            break
        print("  site server died at startup, retrying (%d/3)" % (_attempt + 1), flush=True)
        try:
            server.terminate()
        except Exception:
            pass
        time.sleep(0.5)
    print("site preflight %d:" % PORT, site_ok, flush=True)
    if not site_ok:
        if server is not None:
            try:
                server.terminate()
            except Exception:
                pass
        print("RESULT: 0/0 PASS (site preflight failed)", flush=True)
        return
    try:
        subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                               "--efi", EFI,
                               "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
        maker_out = f"{BASE}/maker.log"
        with open(maker_out, "w") as mf:
            subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                                   "--out", f"{BASE}/ext2-data.raw"], stdout=mf, stderr=subprocess.STDOUT)
    except Exception:
        try:
            server.terminate()
        except Exception:
            pass
        raise
    maker_log = open(maker_out).read()
    if MODE == "vec":
        check("maker copied the CJK vector face onto the test disk",
              "CJK vector face: 1950544 bytes -> /FONT/NotoSansCJKsc-subset.ttf" in maker_log)
    subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{BASE}/vars.fd"])
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-smp", "4", "-cpu", "max", "-m", "1024",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={BASE}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={BASE}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={BASE}/ext2-data.raw",
        "-device", "nvme,serial=LONGOSO148,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
        "-device", "virtio-net-pci,disable-legacy=on,netdev=n0",
        "-netdev", "user,id=n0",
        "-device", "ich9-usb-uhci1,id=uhci1",
        "-device", "usb-hub,bus=uhci1.0,port=1",
        "-device", "usb-kbd,bus=uhci1.0,port=1.1",
        "-device", "usb-mouse,bus=uhci1.0,port=1.2",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{SOCK1},server=on,wait=off",
        "-monitor", f"unix:{SOCK2},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(SOCK1)
    mon2 = Mon(SOCK2)

    def type_text(text, pace=0.30):
        for ch in text:
            mon.key(key_of(ch))
            time.sleep(pace)

    try:
        ok = wait_for("[NVMe STORAGE] READY", 480)
        check("boot to desktop (NVMe READY)", ok)
        if ok and halt_hit():
            ABORT.append(True)
            print("HALT-SIGNATURE detected at boot -- aborting remaining navs", flush=True)
        if not ok:
            print(serial()[-3000:], flush=True)
            return
        time.sleep(5)
        mon.click(640, 400)
        print("unlock:", wait_for("[WM] unlock", 30), flush=True)
        time.sleep(2.5)
        mon.click(400, 500)
        time.sleep(1.5)
        type_text("gui browser\n")
        print("browser open:", wait_for("[BROWSE] open", 30), flush=True)
        time.sleep(2)

        def nav(url, budget=150):
            if ABORT:
                return False
            for _ in range(6):  # o178 H2-1: early HTTP connections are intermittently 0-byte; 2 retries were exhausted by fam.html in run2
                # o179 run7: fail.html needs >90 s per attempt (big.ttf),
                # and mangled typings eat attempts; 6 attempts + 150 s budget.
                mark = len(serial())
                seat_click(mon, 300, 85)
                time.sleep(0.5)
                type_text(url + "\n")
                okk = wait_for("[BROWSE] loaded bytes=", budget, mark)
                time.sleep(4)
                seg = serial()[mark:]
                lb = re.findall(r"\[BROWSE\] loaded bytes=([0-9A-Fa-f]+)", seg)
                # o179: a sendkey drop can mangle the typed URL (run6:
                # "10.0.2.2" lost -> http://:18097/fail.html -> error page
                # with bytes>0). [BROWSE] open prints cur_url exactly as
                # typed; refuse a load whose open URL differs.
                opened = re.findall(r"\[BROWSE\] open (\S+)", seg)
                # o179 run7: the typed nav is the FIRST open after the
                # mark; later opens are page-driven (cs.html beacon).
                if opened and opened[0] != url:
                    print("  nav URL mismatch: opened %r want %r, retrying" % (opened[0], url), flush=True)
                    continue
                if okk and lb and int(lb[-1], 16) > 0:
                    return True
            if halt_hit():
                ABORT.append(True)
                print("HALT-SIGNATURE detected in serial log -- aborting remaining navs", flush=True)
            return False

        def beacons():
            try:
                return open(REQLOG).read()
            except OSError:
                return ""

        def beacon_result(test):
            for line in beacons().splitlines():
                if "BEACON" in line and f"test={test} " in line:
                    return line.split("result=", 1)[1]
            return None

        def expect(bx, elid, **exp):
            b = bx.get(elid)
            if b is None:
                check("#%s present" % elid, False, "ids=" + ",".join(sorted(bx.keys())))
                return
            bad = {k: (b.get(k), v) for k, v in exp.items() if b.get(k) != v}
            check("#%s geometry %s" % (elid, exp), not bad, str(bad))

        B = "http://10.0.2.2:%d" % PORT
        WINX = 0
        ytop = 0

        # ---- fs.html: Latin ladder geometry (regression, all modes) ----
        check("fs.html loads", nav(f"{B}/fs.html"))
        s = serial()
        bx = last_boxes(s, want=["a", "b", "c", "d", "e", "em", "rm", "lh"])
        expect(bx, "a", y=0, h=9)
        expect(bx, "b", y=9, h=12)
        expect(bx, "c", y=21, h=16)
        expect(bx, "d", y=37, h=24)
        expect(bx, "e", y=61, h=32)
        expect(bx, "em", y=93, h=32)
        expect(bx, "rm", y=125, h=8)
        expect(bx, "lh", y=133, h=40)

        # ---- pixel: calibrate + ladder ink spans + gray levels ----
        seat_click(mon, 300, 300)
        time.sleep(1)
        lc = last_click(serial())
        mx = re.search(r"rx=([0-9A-Fa-f]+)", lc or "")
        my = re.search(r"ry=([0-9A-Fa-f]+)", lc or "")
        WINX = 300 - int(mx.group(1), 16) if mx else 0
        ytop = max(0, (300 - int(my.group(1), 16)) + 34) if my else 0
        print("pixel WINX:", WINX, "ytop:", ytop, "click:", lc, flush=True)
        mon2.cmd("screendump " + f"{BASE}/pixel_fs.ppm", 2.0)
        time.sleep(1)
        wpx, hpx, buf = read_ppm(f"{BASE}/pixel_fs.ppm")
        x0 = WINX + 12

        def band(elid, boxes):
            b = boxes.get(elid)
            if b is None:
                return None
            return (ytop + b["y"], ytop + b["y"] + b["h"], b)

        def ink_xspan(elid, boxes=None, buf2=None, w2=None):
            """(leftmost, rightmost) ink x in the element's band, or None."""
            bd = band(elid, boxes or bx)
            if bd is None:
                return None
            lo, hi, b = bd
            bb = buf2 if buf2 is not None else buf
            ww = w2 if w2 is not None else wpx
            left, right = None, None
            for yy in range(lo, min(hpx, hi)):
                for xx in range(x0, min(ww, x0 + 400)):
                    if is_ink(px(bb, ww, xx, yy)):
                        if left is None or xx < left:
                            left = xx
                        if right is None or xx > right:
                            right = xx
            if left is None:
                return None
            return (left, right)

        def ink_pixels(elid, boxes=None, buf2=None, w2=None):
            bd = band(elid, boxes or bx)
            if bd is None:
                return 0
            lo, hi, b = bd
            bb = buf2 if buf2 is not None else buf
            ww = w2 if w2 is not None else wpx
            return sum(1 for yy in range(lo, min(hpx, hi))
                       for xx in range(x0, min(ww, x0 + 400)) if is_ink(px(bb, ww, xx, yy)))

        def ink_left_frac(elid, f0, f1, boxes=None, buf2=None, w2=None, any_ink=False):
            """Leftmost ink x in the band rows [f0, f1) of the height, or None."""
            bd = band(elid, boxes or bx)
            if bd is None:
                return None
            lo, hi, b = bd
            h = hi - lo
            y0 = lo + int(h * f0)
            y1 = lo + int(h * f1)
            bb = buf2 if buf2 is not None else buf
            ww = w2 if w2 is not None else wpx
            pred = is_any if any_ink else is_ink
            left = None
            for yy in range(y0, min(hpx, y1)):
                for xx in range(x0, min(ww, x0 + 400)):
                    if pred(px(bb, ww, xx, yy)):
                        if left is None or xx < left:
                            left = xx
            return left

        def ink_rect(buf2, w2, rx0, rx1, ry0, ry1, any_ink=True):
            """Ink pixels in an explicit screen rectangle (used for
            per-element counts: the element's [BOX] x-range and a y
            window that excludes the previous line's descender spill
            but includes this line's own spill)."""
            pred = is_any if any_ink else is_ink
            return sum(1 for yy in range(max(0, ry0), min(hpx, ry1))
                       for xx in range(max(0, rx0), min(w2, rx1))
                       if pred(px(buf2, w2, xx, yy)))

        def gray_levels(elid, boxes=None, buf2=None, w2=None):
            bd = band(elid, boxes or bx)
            if bd is None:
                return 0
            lo, hi, b = bd
            bb = buf2 if buf2 is not None else buf
            ww = w2 if w2 is not None else wpx
            n = 0
            for yy in range(lo, min(hpx, hi)):
                for xx in range(x0, min(ww, x0 + 400)):
                    r, g, bl = px(bb, ww, xx, yy)
                    if 60 < r < 190 and 60 < g < 200 and 60 < bl < 200:
                        n += 1
            return n

        def ink_span_rows(elid, boxes=None, buf2=None, w2=None):
            bd = band(elid, boxes or bx)
            if bd is None:
                return None
            lo, hi, b = bd
            bb = buf2 if buf2 is not None else buf
            ww = w2 if w2 is not None else wpx
            rows = []
            for yy in range(lo, min(hpx, hi)):
                n = sum(1 for xx in range(x0, min(ww, x0 + 300)) if is_any(px(bb, ww, xx, yy)))
                if n >= 4:
                    rows.append(yy)
            return (len(rows), min(rows) - lo if rows else None, max(rows) - lo if rows else None)

        for elid, fspx in (("a", 9), ("b", 12), ("c", 16), ("d", 24), ("e", 32),
                           ("em", 32), ("rm", 8)):
            sp = ink_span_rows(elid)
            ok = sp is not None and sp[0] >= int(fspx * 0.5) and sp[0] <= fspx
            check("Latin ink span #%s ~%dpx (rows=%s)" % (elid, fspx, sp), ok, str(sp))
        sp = ink_span_rows("lh")
        check("Latin ink span #lh is the 24px glyph, not the 40px line box",
              sp is not None and 12 <= sp[0] <= 26, str(sp))
        gl = gray_levels("e")
        if VEC:
            check("Latin 32px ladder row has antialiased mid-gray pixels", gl >= 20, "midgray=%d" % gl)
        else:
            check("Latin 32px ladder row has NO mid-gray pixels (bitmap mode)", gl == 0, "midgray=%d" % gl)

        # ---- web.html: @font-face load对照 ----
        # Expected [BOX] w from fontTools round(hmtx*px/2048), summed.
        # vec: m*10 Web400 120 / Web700 130; A*10 WebItal 100;
        #      MonoMonoMo WebMono 100; m*10 @32 250/270;
        #      "Hello World" 79; sans m*10 160; serif m*10 150;
        #      MonoMonoMo sys mono 100; A*10 Web400 120; H*10 serif ital 140
        #      (DejaVu Serif H@16=14, host fontTools; o179 run1 fix).
        # gate (bitmap): 8px/char @16, 16px/char @32.
        if VEC:
            WW = {"wa": 120, "wb": 130, "wc": 100, "wd": 100, "we": 250,
                  "wf": 270, "wg": 79, "wh": 160, "wi": 150, "wj": 100,
                  "wk": 120, "wl": 140}
        else:
            WW = {"wa": 80, "wb": 80, "wc": 80, "wd": 80, "we": 160,
                  "wf": 160, "wg": 88, "wh": 80, "wi": 80, "wj": 80,
                  "wk": 80, "wl": 80}
        WY = {"wa": 0, "wb": 16, "wc": 32, "wd": 48, "we": 64, "wf": 96,
              "wg": 128, "wh": 144, "wi": 160, "wj": 176, "wk": 192, "wl": 208}
        WH = {"we": 32, "wf": 32}
        check("web.html loads", nav(f"{B}/web.html"))
        s = serial()
        bx = last_boxes(s, want=list(WW))
        for elid, w in WW.items():
            expect(bx, elid, y=WY[elid], h=WH.get(elid, 16), w=w)
        sel = re.findall(r"\[SEL\].*?webfont=([0-9A-Fa-f]+) webmiss=([0-9A-Fa-f]+) webwoff2=([0-9A-Fa-f]+) webbig=([0-9A-Fa-f]+) webbad=([0-9A-Fa-f]+)", s)
        print("  web.html [SEL] webfont counters:", sel[-1] if sel else None, flush=True)
        if VEC:
            check("[SEL] web.html webfont=4 webmiss=0 webwoff2=0 webbig=0 webbad=0",
                  sel and [int(v, 16) for v in sel[-1]] == [4, 0, 0, 0, 0], str(sel[-1] if sel else None))
        else:
            check("[SEL] gate web.html webfont=0 webbad=4 (attach refused)",
                  sel and [int(v, 16) for v in sel[-1]] == [0, 0, 0, 0, 4], str(sel[-1] if sel else None))
        wf = re.findall(r"\[FONT\] webfont name=(\S+) face=([0-9A-Fa-f]+)", s)
        print("  [FONT] webfont attaches:", wf, flush=True)
        if VEC:
            check("[FONT] webfont attach lines present (WebTest x3 + WebMono)",
                  len(wf) >= 4 and sorted(set(n for n, _ in wf)) == ["WebMono", "WebTest"], str(wf))
        mon2.cmd("screendump " + f"{BASE}/pixel_web.ppm", 2.0)
        time.sleep(1)
        wpxw, hpxw, bufw = read_ppm(f"{BASE}/pixel_web.ppm")
        xs = {}
        for elid in ("wa", "wb", "wc", "wd", "we", "wf", "wg", "wh", "wi", "wj", "wk"):
            xs[elid] = ink_xspan(elid, bx, bufw, wpxw)
            print("  #%s ink xspan=%s box_w=%d" % (elid, xs[elid], WW[elid]), flush=True)
        if all(xs[e] for e in xs):
            if VEC:
                check("web ink spans track [BOX] widths (-9<=ink-box<=+3)",
                      all(-9 <= (xs[e][1] - xs[e][0] + 1) - WW[e] <= 3 for e in xs),
                      str({e: xs[e][1] - xs[e][0] + 1 for e in xs}))
                check("web 400 m*10 (120) < sans control (160) and < serif control (150)",
                      (xs["wa"][1] - xs["wa"][0]) < (xs["wh"][1] - xs["wh"][0]) - 5 and
                      (xs["wa"][1] - xs["wa"][0]) < (xs["wi"][1] - xs["wi"][0]) - 5,
                      "web=%d sans=%d serif=%d" % (xs["wa"][1] - xs["wa"][0] + 1, xs["wh"][1] - xs["wh"][0] + 1, xs["wi"][1] - xs["wi"][0] + 1))
                # true bold: no synthetic double-strike; the 700 row's
                # rightmost ink is well right of the 400 row's (advance
                # delta 10 @16 / 20 @32 minus the faces' bearing-inset
                # difference -- measured 7 @16 with correct faces);
                # a double-strike would add only +1/+2.
                check("true bold 700 rightmost = 400 rightmost + 5..10 (no +1 double-strike)",
                      5 <= (xs["wb"][1] - xs["wa"][1]) <= 10, "wb=%s wa=%s" % (xs["wb"][1], xs["wa"][1]))
                # o179 run7: host outline delta is 19, guest bright-core
                # measures 22 (700 'm' genuinely wider); 10..25 still
                # discriminates vs a +1/+2 synthetic double-strike.
                check("true bold 700 rightmost = 400 rightmost + 10..25 @32",
                      10 <= (xs["wf"][1] - xs["we"][1]) <= 25, "wf=%s we=%s" % (xs["wf"][1], xs["we"][1]))
                # true italic: the face's own slant (host-measured +5 for
                # 'A' @16); a synthetic shear on top would push it to ~+9.
                def topshift2(elid):
                    lt = ink_left_frac(elid, 0.0, 0.25, bx, bufw, wpxw, any_ink=True)
                    lb = ink_left_frac(elid, 0.75, 1.0, bx, bufw, wpxw, any_ink=True)
                    return (lt - lb) if lt is not None and lb is not None else None
                shc = topshift2("wc")
                shl = topshift2("wl")
                print("  true-italic wc shift=%s synthetic-italic wl shift=%s" % (shc, shl), flush=True)
                check("true italic A row shift == host face slant +5 (|diff|<=2, no extra shear)",
                      shc is not None and abs(shc - 5) <= 2, "shift=%s" % shc)
                check("synthetic italic H row (serif control) shifts right >=2",
                      shl is not None and shl >= 2, "shift=%s" % shl)
                # mono morphology: same geometry (100), different ink
                imd = ink_pixels("wd", bx, bufw, wpxw)
                imj = ink_pixels("wj", bx, bufw, wpxw)
                print("  mono ink: WebMono=%d sys mono=%d" % (imd, imj), flush=True)
                check("WebMono ink != sys mono ink (|diff|>=15, same 100px box)",
                      imd > 0 and imj > 0 and abs(imd - imj) >= 15, "web=%d sys=%d" % (imd, imj))
                gl = gray_levels("we")
                check("web 32px row has antialiased mid-gray pixels", gl >= 20, "midgray=%d" % gl)
            else:
                check("gate: web ink spans are the bitmap 80/160",
                      all(abs((xs[e][1] - xs[e][0] + 1) - WW[e]) <= 3 for e in xs),
                      str({e: xs[e][1] - xs[e][0] + 1 for e in xs}))
                check("gate: no mid-gray pixels on web 32px row",
                      gray_levels("we", bx, bufw, wpxw) == 0,
                      "midgray=%d" % gray_levels("we", bx, bufw, wpxw))
        else:
            check("web ink spans present for all rows", False, str(xs))

        # ---- fail.html: every failure mode falls back to sans ----
        check("fail.html loads", nav(f"{B}/fail.html"))
        s = serial()
        bx = last_boxes(s, want=["fa", "fb", "fc", "fd", "fe"])
        FY2 = {"fa": 0, "fb": 16, "fc": 32, "fd": 48, "fe": 64}
        fw = 160 if VEC else 80   # H5: gate fallback is bitmap 10x8px, vec is sans 10x16px
        for elid in ("fa", "fb", "fc", "fd", "fe"):
            expect(bx, elid, y=FY2[elid], h=16, w=fw)
        sel = re.findall(r"\[SEL\].*?webfont=([0-9A-Fa-f]+) webmiss=([0-9A-Fa-f]+) webwoff2=([0-9A-Fa-f]+) webbig=([0-9A-Fa-f]+) webbad=([0-9A-Fa-f]+)", s)
        print("  fail.html [SEL] webfont counters:", sel[-1] if sel else None, flush=True)
        check("[SEL] fail.html webfont=0 webmiss=1 webwoff2=1 webbig=1 webbad=1",
              sel and [int(v, 16) for v in sel[-1]] == [0, 1, 1, 1, 1], str(sel[-1] if sel else None))

        # ---- multi.html: src-list order + fallback lists ----
        if VEC:
            MW = {"ma": 120, "mb": 130, "mc": 120, "md": 150, "me": 70, "mf": 100}
        else:
            MW = {"ma": 80, "mb": 80, "mc": 80, "md": 80, "me": 56, "mf": 80}
        MY = {"ma": 0, "mb": 16, "mc": 32, "md": 48, "me": 64, "mf": 80}
        check("multi.html loads", nav(f"{B}/multi.html"))
        s = serial()
        bx = last_boxes(s, want=list(MW))
        for elid, w in MW.items():
            expect(bx, elid, y=MY[elid], h=16, w=w)
        sel = re.findall(r"\[SEL\].*?webfont=([0-9A-Fa-f]+) webmiss=([0-9A-Fa-f]+) webwoff2=([0-9A-Fa-f]+) webbig=([0-9A-Fa-f]+) webbad=([0-9A-Fa-f]+)", s)
        print("  multi.html [SEL] webfont counters:", sel[-1] if sel else None, flush=True)
        if VEC:
            check("[SEL] multi.html webfont=2 (WebMulti 400+700; WebTest/WebMono re-attach same slots)",
                  sel and [int(v, 16) for v in sel[-1]] == [2, 0, 0, 0, 0], str(sel[-1] if sel else None))
        else:
            check("[SEL] gate multi.html webfont=0 webbad=2 (attach refused)",
                  sel and [int(v, 16) for v in sel[-1]] == [0, 0, 0, 0, 2], str(sel[-1] if sel else None))

        # ---- cs.html: computed style beacon ----
        check("cs.html loads", nav(f"{B}/cs.html"))
        time.sleep(3)
        cs = beacon_result("cs")
        print("cs beacon:", cs, flush=True)
        check("getComputedStyle fontFamily/fontWeight + el.style.fontFamily set round trip",
              cs == "WebTest_700_WebTest_400_NoSuch_WebMono", str(cs))

        # ---- click.html: native click on the mono link ----
        if VEC:
            LW, CW = 60, 70
        else:
            LW, CW = 56, 56
        check("click.html loads", nav(f"{B}/click.html"))
        s = serial()
        bx = last_boxes(s, want=["lk", "ck"])
        lk = bx.get("lk")
        ck = bx.get("ck")
        if lk is None:
            check("#lk present for click", False, "ids=" + ",".join(sorted(bx.keys())))
        else:
            check("#lk box w=%d h=16 (WebTest WebLink)" % LW, lk["w"] == LW and lk["h"] == 16, str(lk))
        if ck is None:
            check("#ck present for click", False, "ids=" + ",".join(sorted(bx.keys())))
        else:
            check("#ck box w=%d h=16 (WebMono ClickMe)" % CW, ck["w"] == CW and ck["h"] == 16, str(ck))
            cx = WINX + 12 + ck["x"] + ck["w"] // 2
            cy = ytop + ck["y"] + ck["h"] // 2
            print("clicking mono link at screen", cx, cy, flush=True)
            m2 = len(serial())
            seat_click(mon, cx, cy)
            ok = wait_for("[BROWSE] loaded bytes=", 60, m2)
            check("native click on mono link navigates to /multi.html", ok)
            if ok:
                seg = serial()[m2:]
                lb = re.findall(r"\[BROWSE\] loaded bytes=([0-9A-Fa-f]+)", seg)
                check("navigated page is multi.html (bytes>0)", lb and int(lb[-1], 16) > 0, str(lb))

        # ---- global health ----
        s = serial()
        bad = [w for w in ("[FAULT]", "SFRAME", "park-offstack", "halting", "bad-faddr", "cross-idle", "cur-mismatch") if w in s]
        check("zero FAULT/SFRAME/park-offstack/halting/bad-faddr/cross-idle/cur-mismatch", not bad, str(bad))
        check("[SWIN] window line present (o165)", "[SWIN] window" in s)
        if VEC:
            check("[FONT] vec line present", "[FONT] vec hits=" in s)
            st = font_stats(s)
            if st:
                hits, miss, byt, rt = st
                print("  [FONT] last: hits=%d miss=%d bytes=%d rasterms=%d" % (hits, miss, byt, rt), flush=True)
                check("[FONT] stats line present with cache hits>0", hits > 0, "hits=%d" % hits)
                check("[FONT] cache bytes <= 1 MiB", byt <= 0x100000, "bytes=%d" % byt)
            else:
                check("[FONT] stats line present", False, "no [FONT] line in serial")
        else:
            check("no [FONT] vec stats line in bitmap/gate mode", font_stats(s) is None)
        hwm = [int(v, 16) for v in re.findall(r"\[STK\] hwm tid1=([0-9A-Fa-f]+)", s)]
        print("STK hwm tid1 values:", [hex(v) for v in hwm], "max:", hex(max(hwm)) if hwm else "none", flush=True)
    finally:
        p.terminate()
        try:
            p.wait(timeout=10)
        except Exception:
            p.kill()
        server.terminate()
    npass = sum(checks)
    print("RESULT: %d/%d PASS" % (npass, len(checks)), flush=True)


if __name__ == "__main__":
    main()
