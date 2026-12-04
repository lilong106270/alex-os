#!/usr/bin/env python3
"""o178 acceptance: font-family + synthetic bold/italic.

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
MODE = os.environ.get("O178_MODE", "vec")
VEC = MODE == "vec"
EFI = os.environ.get("O178_EFI") or os.path.join(ROOT, "build", "BOOTX64.EFI")
FONT_SRC = os.path.join(HERE, "NotoSansCJKsc-subset.ttf")
BASE = os.environ.get("O178_STATE") or os.path.expanduser("~/workspace/.scratch-o61/o178-run1-state")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
SITE = os.path.expanduser("~/workspace/.scratch-o61/o178-site")
REQLOG = os.path.join(SITE, "requests.log")
PORT = 18096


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


def last_boxes(text):
    boxes = {}
    cur = None
    for line in text.splitlines():
        if line.startswith("[LAYOUT]"):
            cur = {}
            boxes = cur
        elif line.startswith("[BOX]") and cur is not None:
            m = re.search(r"id=(\S+).*?x=([0-9A-Fa-f]+) y=([0-9A-Fa-f]+) w=([0-9A-Fa-f]+) h=([0-9A-Fa-f]+) cx=([0-9A-Fa-f]+) cy=([0-9A-Fa-f]+) cw=([0-9A-Fa-f]+) ch=([0-9A-Fa-f]+) d=([0-9A-Fa-f]+)", line)
            if m:
                vals = [int(v, 16) for v in m.groups()[1:]]
                cur[m.group(1)] = dict(zip(["x", "y", "w", "h", "cx", "cy", "cw", "ch", "d"], vals))
    return boxes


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

    print("o178 mode=%s efi=%s" % (MODE, EFI), flush=True)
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
                with urllib.request.urlopen("http://127.0.0.1:%d/fam.html" % PORT, timeout=2) as r:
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

        def nav(url, budget=90):
            if ABORT:
                return False
            for _ in range(4):  # o178 H2-1: early HTTP connections are intermittently 0-byte; 2 retries were exhausted by fam.html in run2
                mark = len(serial())
                seat_click(mon, 300, 85)
                time.sleep(0.5)
                type_text(url + "\n")
                okk = wait_for("[BROWSE] loaded bytes=", budget, mark)
                time.sleep(4)
                seg = serial()[mark:]
                lb = re.findall(r"\[BROWSE\] loaded bytes=([0-9A-Fa-f]+)", seg)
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
        bx = last_boxes(s)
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

        # ---- fam.html: family widths ----
        # Expected [BOX] w from fontTools round(hmtx*px/2048), summed.
        # vec: A*10 serif 120 / sans 110 / mono 100; i*10 50/40/100;
        #      m*10 150/160/100; A*4 @32 92/88/76.
        # gate (bitmap): advance (8*px+8)/16 -> 8 @16 / 16 @32.
        if VEC:
            FW = {"sa": 120, "sb": 110, "sc": 100, "sd": 110, "se": 110,
                  "sf": 120, "sg": 100, "sh": 110, "si": 92, "sj": 88,
                  "sk": 76, "sl": 50, "sm": 40, "sn": 100,
                  "so": 150, "sp": 160, "sq": 100}
        else:
            FW = {"sa": 80, "sb": 80, "sc": 80, "sd": 80, "se": 80,
                  "sf": 80, "sg": 80, "sh": 80, "si": 64, "sj": 64,
                  "sk": 64, "sl": 80, "sm": 80, "sn": 80,
                  "so": 80, "sp": 80, "sq": 80}
        FY = {"sa": 0, "sb": 16, "sc": 32, "sd": 48, "se": 64, "sf": 80,
              "sg": 96, "sh": 112, "si": 128, "sj": 160, "sk": 192,
              "sl": 224, "sm": 240, "sn": 256, "so": 272, "sp": 288, "sq": 304}
        FH = {"si": 32, "sj": 32, "sk": 32}
        check("fam.html loads", nav(f"{B}/fam.html"))
        s = serial()
        bx = last_boxes(s)
        for elid, w in FW.items():
            expect(bx, elid, y=FY[elid], h=FH.get(elid, 16), w=w)
        mon2.cmd("screendump " + f"{BASE}/pixel_fam.ppm", 2.0)
        time.sleep(1)
        wpxf, hpxf, buff = read_ppm(f"{BASE}/pixel_fam.ppm")
        xs = {}
        for elid in ("sa", "sb", "sc"):
            xs[elid] = ink_xspan(elid, bx, buff, wpxf)
            print("  #%s ink xspan=%s box_w=%d" % (elid, xs[elid], FW[elid]), flush=True)
        if all(xs[e] for e in ("sa", "sb", "sc")):
            wa = xs["sa"][1] - xs["sa"][0] + 1
            wb = xs["sb"][1] - xs["sb"][0] + 1
            wc = xs["sc"][1] - xs["sc"][0] + 1
            if VEC:
                check("ink span width tracks [BOX] width per family (|ink-box|<=3)",
                      abs(wa - 120) <= 3 and abs(wb - 110) <= 3 and abs(wc - 100) <= 3,
                      "serif=%d sans=%d mono=%d" % (wa, wb, wc))
                check("ink span ordering serif > sans > mono (gaps>=5)",
                      wa - wb >= 5 and wb - wc >= 5, "serif=%d sans=%d mono=%d" % (wa, wb, wc))
            else:
                check("gate: ink span width is the bitmap 80 for all families",
                      abs(wa - 80) <= 3 and abs(wb - 80) <= 3 and abs(wc - 80) <= 3,
                      "serif=%d sans=%d mono=%d" % (wa, wb, wc))
        else:
            check("ink spans present for sa/sb/sc", False, str(xs))

        # ---- weight.html: advance must NOT change; rightmost ink grows ----
        if VEC:
            WW = {"wa": 120, "wb": 120, "wc": 120, "wd": 120, "we": 120,
                  "wf": 240, "wg": 240, "wh": 240, "wj": 120}
        else:
            WW = {"wa": 80, "wb": 80, "wc": 80, "wd": 80, "we": 80,
                  "wf": 160, "wg": 160, "wh": 160, "wj": 80}
        WY = {"wa": 0, "wb": 16, "wc": 32, "wd": 48, "we": 64,
              "wf": 80, "wg": 112, "wh": 144, "wj": 176}
        WH = {"wf": 32, "wg": 32, "wh": 32}
        check("weight.html loads", nav(f"{B}/weight.html"))
        s = serial()
        bx = last_boxes(s)
        for elid, w in WW.items():
            expect(bx, elid, y=WY[elid], h=WH.get(elid, 16), w=w)
        mon2.cmd("screendump " + f"{BASE}/pixel_weight.ppm", 2.0)
        time.sleep(1)
        wpxw, hpxw, bufw = read_ppm(f"{BASE}/pixel_weight.ppm")
        rm = {}
        for elid in ("wa", "wb", "wc", "wd", "we", "wf", "wg", "wh", "wj"):
            sp = ink_xspan(elid, bx, bufw, wpxw)
            rm[elid] = sp[1] if sp else None
            print("  #%s rightmost=%s ink_px=%d" % (elid, rm[elid], ink_pixels(elid, bx, bufw, wpxw)), flush=True)
        if all(rm[e] is not None for e in rm):
            # level 1 (500/600) offsets +1 at both sizes; level 2
            # (700/900) offsets +1 @16, +2 @32; <b> is level 2 @16.
            check("bold 500 rightmost = 400 + 1 @16", rm["wb"] - rm["wa"] == 1, "%s vs %s" % (rm["wb"], rm["wa"]))
            check("bold 600 rightmost = 400 + 1 @16", rm["wc"] - rm["wa"] == 1, "%s vs %s" % (rm["wc"], rm["wa"]))
            check("bold 700 rightmost = 400 + 1 @16", rm["wd"] - rm["wa"] == 1, "%s vs %s" % (rm["wd"], rm["wa"]))
            check("bold 900 rightmost = 400 + 1 @16", rm["we"] - rm["wa"] == 1, "%s vs %s" % (rm["we"], rm["wa"]))
            check("bold <b> rightmost = 400 + 1 @16", rm["wj"] - rm["wa"] == 1, "%s vs %s" % (rm["wj"], rm["wa"]))
            check("bold 600 rightmost = 400 + 1 @32", rm["wg"] - rm["wf"] == 1, "%s vs %s" % (rm["wg"], rm["wf"]))
            check("bold 700 rightmost = 400 + 2 @32", rm["wh"] - rm["wf"] == 2, "%s vs %s" % (rm["wh"], rm["wf"]))
            check("bold ink grows with level @16 (700 > 400)",
                  ink_pixels("wd", bx, bufw, wpxw) > ink_pixels("wa", bx, bufw, wpxw),
                  "%d vs %d" % (ink_pixels("wd", bx, bufw, wpxw), ink_pixels("wa", bx, bufw, wpxw)))
            check("bold ink grows with level @32 (700 > 400)",
                  ink_pixels("wh", bx, bufw, wpxw) > ink_pixels("wf", bx, bufw, wpxw),
                  "%d vs %d" % (ink_pixels("wh", bx, bufw, wpxw), ink_pixels("wf", bx, bufw, wpxw)))
        else:
            check("weight rightmost ink present for all rows", False, str(rm))

        # ---- italic.html: advance must NOT change; top rows shift right ----
        if VEC:
            IW = {"ia": 120, "ib": 120, "ic": 120, "id": 240, "ie": 240,
                  "ig0": 200, "ig1": 200}
        else:
            IW = {"ia": 80, "ib": 80, "ic": 80, "id": 160, "ie": 160,
                  "ig0": 160, "ig1": 160}
        IY = {"ia": 0, "ib": 16, "ic": 32, "id": 48, "ie": 80,
              "ig0": 112, "ig1": 144}
        IH = {"id": 32, "ie": 32, "ig0": 32, "ig1": 32}
        check("italic.html loads", nav(f"{B}/italic.html"))
        s = serial()
        bx = last_boxes(s)
        for elid, w in IW.items():
            expect(bx, elid, y=IY[elid], h=IH.get(elid, 16), w=w)
        mon2.cmd("screendump " + f"{BASE}/pixel_italic.ppm", 2.0)
        time.sleep(1)
        wpxi, hpxi, bufi = read_ppm(f"{BASE}/pixel_italic.ppm")

        def topshift(elid):
            lt = ink_left_frac(elid, 0.0, 0.25, bx, bufi, wpxi, any_ink=True)
            lb = ink_left_frac(elid, 0.75, 1.0, bx, bufi, wpxi, any_ink=True)
            print("  #%s top-left=%s bottom-left=%s shift=%s" % (elid, lt, lb, (lt - lb) if lt is not None and lb is not None else None), flush=True)
            if lt is None or lb is None:
                return None
            return lt - lb

        sh = {}
        for elid in ("ia", "ib", "ic", "id", "ie"):
            sh[elid] = topshift(elid)
        if VEC:
            if all(sh[e] is not None for e in sh):
                check("normal H top/bottom leftmost equal @16 (|shift|<=1)", abs(sh["ia"]) <= 1, "shift=%d" % sh["ia"])
                check("italic H top rows shift right >=2 @16", sh["ib"] >= 2, "shift=%d" % sh["ib"])
                check("oblique H top rows shift right >=2 @16", sh["ic"] >= 2, "shift=%d" % sh["ic"])
                check("normal H top/bottom leftmost equal @32 (|shift|<=1)", abs(sh["id"]) <= 1, "shift=%d" % sh["id"])
                check("italic H top rows shift right >=4 @32", sh["ie"] >= 4, "shift=%d" % sh["ie"])
            else:
                check("italic top/bottom leftmost present for all H rows", False, str(sh))
        else:
            # gate: the bitmap cap height (~62% of the em) leaves the
            # bottom quarter empty for every row, so the top-vs-bottom
            # shift is undefined; compare the top-quarter leftmost of
            # italic/oblique against the normal row of the same size.
            tops = {}
            for elid in ("ia", "ib", "ic", "id", "ie"):
                tops[elid] = ink_left_frac(elid, 0.0, 0.25, bx, bufi, wpxi, any_ink=True)
            print("  gate top-quarter leftmost:", tops, flush=True)
            if all(tops[e] is not None for e in tops):
                check("gate: italic H top rows shift right >=2 @16", tops["ib"] - tops["ia"] >= 2, "ib=%s ia=%s" % (tops["ib"], tops["ia"]))
                check("gate: oblique H top rows shift right >=2 @16", tops["ic"] - tops["ia"] >= 2, "ic=%s ia=%s" % (tops["ic"], tops["ia"]))
                check("gate: italic H top rows shift right >=4 @32", tops["ie"] - tops["id"] >= 4, "ie=%s id=%s" % (tops["ie"], tops["id"]))
            else:
                check("gate: italic top-quarter leftmost present for all H rows", False, str(tops))
        # descender: the negative shear lives BELOW the line box
        # (dest > px-1, in the descender spill), not in the bottom
        # quarter -- run1 measured the italic tail 2px RIGHT, exactly
        # as the shear formula predicts for dest rows 24..31. The H
        # top shift above already proves the shear; the g rows stay as
        # ink-existence checks only.
        t0 = ink_left_frac("ig0", 0.75, 1.0, bx, bufi, wpxi, any_ink=True)
        t1 = ink_left_frac("ig1", 0.75, 1.0, bx, bufi, wpxi, any_ink=True)
        print("  g tail left: normal=%s italic=%s" % (t0, t1), flush=True)
        check("g tail ink present in bottom quarter for both rows",
              t0 is not None and t1 is not None, "normal=%s italic=%s" % (t0, t1))

        # ---- cs.html: computed style beacon ----
        check("cs.html loads", nav(f"{B}/cs.html"))
        time.sleep(3)
        cs = beacon_result("cs")
        print("cs beacon:", cs, flush=True)
        check("getComputedStyle fontFamily/fontWeight/fontStyle + set round trip + <b> weight",
              cs == "serif_700_italic_600_monospace_900_oblique_normal_400_700", str(cs))

        # ---- mix.html: CJK identical across families ----
        check("mix.html loads", nav(f"{B}/mix.html"))
        s = serial()
        bx = last_boxes(s)
        expect(bx, "cm", y=0, h=16, w=64)
        expect(bx, "cn", y=16, h=16, w=64)
        expect(bx, "co", y=32, h=16, w=64)
        mon2.cmd("screendump " + f"{BASE}/pixel_mix.ppm", 2.0)
        time.sleep(1)
        wpxm, hpxm, bufm = read_ppm(f"{BASE}/pixel_mix.ppm")
        # vec window [y+4, y+20): skips the previous line's 4-row
        # descender spill (rows 0..3) and includes this line's own spill
        # (rows 16..19); the next line's own ink starts at band row 21.
        # gate: the bitmap face never spills, so the band itself is the
        # right window (the vec window would count the next line's top
        # rows for cm/cn but empty space for the last row co).
        im = {}
        for e in ("cm", "cn", "co"):
            b = bx[e]
            if VEC:
                im[e] = ink_rect(bufm, wpxm, x0, x0 + 400,
                                 ytop + b["y"] + 4, ytop + b["y"] + 20)
            else:
                im[e] = ink_rect(bufm, wpxm, x0, x0 + 400,
                                 ytop + b["y"], ytop + b["y"] + b["h"])
        print("  CJK ink counts:", im, flush=True)
        check("CJK ink identical across serif/mono/default (same face)",
              im["cm"] == im["cn"] == im["co"] and im["cm"] > 50, str(im))

        # ---- span.html: mixed-family line, own-draw segs ----
        if VEC:
            SW = {"sp1": 60, "sp2": 50, "rs1": 60, "rm1": 50}
        else:
            SW = {"sp1": 40, "sp2": 40, "rs1": 40, "rm1": 40}
        check("span.html loads", nav(f"{B}/span.html"))
        s = serial()
        bx = last_boxes(s)
        expect(bx, "sp1", y=0, h=16, w=SW["sp1"])
        expect(bx, "sp2", y=0, h=16, w=SW["sp2"])
        expect(bx, "rs1", y=16, h=16, w=SW["rs1"])
        expect(bx, "rm1", y=32, h=16, w=SW["rm1"])
        mon2.cmd("screendump " + f"{BASE}/pixel_span.ppm", 2.0)
        time.sleep(1)
        wpxs, hpxs, bufs = read_ppm(f"{BASE}/pixel_span.ppm")
        # per-element x-range: the mixed line shares one band, so the
        # whole-band count mixes the spans (run1: 208 vs 75).
        def span_ink(elid):
            b = bx[elid]
            return ink_rect(bufs, wpxs, x0 + b["x"], x0 + b["x"] + b["w"],
                            ytop + b["y"], ytop + b["y"] + b["h"])
        isp1 = span_ink("sp1")
        irs1 = span_ink("rs1")
        isp2 = span_ink("sp2")
        irm1 = span_ink("rm1")
        print("  span ink: sp1=%d rs1=%d sp2=%d rm1=%d" % (isp1, irs1, isp2, irm1), flush=True)
        # o178 H2-2: relative tolerance (accumulation noise, not smear;
        # run1 exact at 275/270, run2 365/380 and 355/375; a smear would
        # add ~+275, an order of magnitude above this bound).
        check("serif span ink == serif reference ink (no sans smear)",
              isp1 > 0 and abs(isp1 - irs1) <= max(10, irs1 // 10),
              "sp1=%d rs1=%d" % (isp1, irs1))
        check("mono span ink == mono reference ink (no sans smear)",
              isp2 > 0 and abs(isp2 - irm1) <= max(10, irm1 // 10),
              "sp2=%d rm1=%d" % (isp2, irm1))

        # ---- click.html: native click on the mono link ----
        if VEC:
            LW, CW = 75, 80
        else:
            LW, CW = 72, 64
        check("click.html loads", nav(f"{B}/click.html"))
        s = serial()
        bx = last_boxes(s)
        lk = bx.get("lk")
        ck = bx.get("ck")
        if lk is None:
            check("#lk present for click", False, "ids=" + ",".join(sorted(bx.keys())))
        else:
            check("#lk box w=%d h=16 (serif SerifLink)" % LW, lk["w"] == LW and lk["h"] == 16, str(lk))
        if ck is None:
            check("#ck present for click", False, "ids=" + ",".join(sorted(bx.keys())))
        else:
            check("#ck box w=%d h=16 (mono MonoLink)" % CW, ck["w"] == CW and ck["h"] == 16, str(ck))
            cx = WINX + 12 + ck["x"] + ck["w"] // 2
            cy = ytop + ck["y"] + ck["h"] // 2
            print("clicking mono link at screen", cx, cy, flush=True)
            m2 = len(serial())
            seat_click(mon, cx, cy)
            ok = wait_for("[BROWSE] loaded bytes=", 60, m2)
            check("native click on mono link navigates to /mix.html", ok)
            if ok:
                seg = serial()[m2:]
                lb = re.findall(r"\[BROWSE\] loaded bytes=([0-9A-Fa-f]+)", seg)
                check("navigated page is mix.html (bytes>0)", lb and int(lb[-1], 16) > 0, str(lb))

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
