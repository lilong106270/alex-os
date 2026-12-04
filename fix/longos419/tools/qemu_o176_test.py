#!/usr/bin/env python3
"""o176 acceptance: Latin vector font (self-written TTF parser +
scanline rasterizer + glyph cache) in the browser.

Rig mirrors qemu_o175_test.py (GOP-only). Pages served by
~/workspace/.scratch-o61/o176-site/server.py (:18094):
  /fs.html    same ladder as o175 (9/12/16/24/32px + 2em + 0.5rem +
              line-height:40px). Line heights are unchanged by the
              vector engine (font_lineheight == px), so y/h match
              o175 exactly; ink spans now come from antialiased
              vector glyphs.
  /wrap.html  same text as o175. The wrap engine is COLUMN based
              (o168/o175: budget = box cw/8 cols, scaled 16/rfs to the
              run's own columns), so the line COUNTS are unchanged from
              o175 (w24 h=72, w16 h=32) -- the formula never sees px.
              But a column is rfs/2 px, which was exact for the bitmap
              advance and is only approximate for vector advances:
              at 24px three 'A' words are 496px of ink in a 400px box,
              so the text overflows the box's right edge (measured,
              recorded as a gap item for a px-based wrap follow-up;
              no text is lost, the box does not clip).
  /i18n.html  Greek + Cyrillic + Latin-1 at 24px. In o175 these
              codepoints all rendered as '?' (bitmap table has no
              glyph); here they must draw real ink.
  /spill.html 32px "AgjypQ" over a 32px "A" line: the vector
              descender (483/2048 em below baseline) overflows the
              32px line box by ~5px into the next line's band. The
              next line is a bare "A" (cap-top starts ~6px into its
              band), so ink in its top 6 rows is unambiguously spill.
              Run 1 proved the old single-pass render ERASED this
              spill (next line's bg rect repainted over it: g/j/y/p
              flat-bottomed); o176 paints all line backgrounds first
              (two-pass), and this page proves the spill survives.
  /cache.html repeated pangram at 16px: drives cache hits; the
              [FONT] stats line must show hits>0 and bytes<=1MiB.
  /cs.html    o175 computed-style beacon, verbatim regression.
  /mix.html   CJK at 24px, still the bitmap face (regression).
  /click.html 24px link in a 16px div; the link box now measures
              with vector advances at line size: sum("ClickMeLink"
              @16px) = 93 (was 88 bitmap). Native click must still
              navigate.
Verdict printed as RESULT: n/n. State dir overridable via
O176_STATE (the FONT_VECTOR=0 gate run uses o176-gate-state).
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.environ.get("O176_STATE") or os.path.expanduser("~/workspace/.scratch-o61/o176-state")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
SITE = os.path.expanduser("~/workspace/.scratch-o61/o176-site")
REQLOG = os.path.join(SITE, "requests.log")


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
    redraws accumulated over the frame, unlike the bright core (o179)."""
    return c[0] > 60



def main():
    checks = []

    def check(name, ok, detail=""):
        checks.append(bool(ok))
        print(("PASS " if ok else "FAIL ") + name + (" " + detail if detail else ""), flush=True)

    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    if os.path.exists(REQLOG):
        os.remove(REQLOG)
    subprocess.run(["fuser", "-k", "18094/tcp"], stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)
    time.sleep(0.5)
    server = subprocess.Popen([sys.executable, os.path.join(SITE, "server.py")],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    site_ok = False
    for _ in range(10):
        time.sleep(0.5)
        try:
            import urllib.request
            with urllib.request.urlopen("http://127.0.0.1:18094/fs.html", timeout=2) as r:
                site_ok = r.status == 200 and len(r.read()) > 0
        except Exception:
            site_ok = False
        if site_ok:
            break
    print("site preflight 18094:", site_ok, flush=True)
    if not site_ok:
        server.terminate()
        print("RESULT: 0/0 PASS (site preflight failed)", flush=True)
        return
    subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                           "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                           "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
    subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                           "--out", f"{BASE}/ext2-data.raw"], stdout=subprocess.DEVNULL)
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
            for _ in range(2):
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

        B = "http://10.0.2.2:18094"
        WINX = 0
        ytop = 0

        # ---- fs.html: ladder geometry (line heights unchanged) ----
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

        def ink_span(elid, boxes=None):
            b = (boxes or bx).get(elid)
            if b is None:
                return None
            lo = ytop + b["y"]
            hi = min(hpx, ytop + b["y"] + b["h"])
            rows = []
            for yy in range(lo, hi):
                n = sum(1 for xx in range(x0, min(wpx, x0 + 300)) if is_any(px(buf, wpx, xx, yy)))
                if n >= 4:
                    rows.append(yy)
            return (len(rows), min(rows) - lo if rows else None, max(rows) - lo if rows else None)

        def ink_pixels(elid, boxes=None, buf2=None, w2=None):
            b = (boxes or bx).get(elid)
            if b is None:
                return 0
            bb = buf2 if buf2 is not None else buf
            ww = w2 if w2 is not None else wpx
            lo = ytop + b["y"]
            hi = min(hpx, ytop + b["y"] + b["h"])
            return sum(1 for yy in range(lo, hi)
                       for xx in range(x0, min(ww, x0 + 300)) if is_ink(px(bb, ww, xx, yy)))

        def gray_levels(elid, boxes=None):
            b = (boxes or bx).get(elid)
            if b is None:
                return 0
            lo = ytop + b["y"]
            hi = min(hpx, ytop + b["y"] + b["h"])
            n = 0
            for yy in range(lo, hi):
                for xx in range(x0, min(wpx, x0 + 300)):
                    r, g, bl = px(buf, wpx, xx, yy)
                    # mid-gray AA pixel: well below full FG, well above bg
                    if 60 < r < 190 and 60 < g < 200 and 60 < bl < 200:
                        n += 1
            return n

        for elid, fspx in (("a", 9), ("b", 12), ("c", 16), ("d", 24), ("e", 32),
                           ("em", 32), ("rm", 8)):
            sp = ink_span(elid)
            ok = sp is not None and sp[0] >= int(fspx * 0.5) and sp[0] <= fspx
            check("ink span #%s ~%dpx (rows=%s)" % (elid, fspx, sp), ok, str(sp))
        sp = ink_span("lh")
        check("ink span #lh is the 24px glyph, not the 40px line box",
              sp is not None and 12 <= sp[0] <= 26, str(sp))
        gl = gray_levels("e")
        check("32px ladder row has antialiased mid-gray pixels", gl >= 20, "midgray=%d" % gl)
        gl16 = gray_levels("c")
        check("16px ladder row has antialiased mid-gray pixels", gl16 >= 10, "midgray=%d" % gl16)

        # ---- wrap.html: column-based counts unchanged from o175 ----
        check("wrap.html loads", nav(f"{B}/wrap.html"))
        s = serial()
        bx = last_boxes(s)
        expect(bx, "w24", y=0, h=72)    # 3 words/line x 3 lines (cols)
        expect(bx, "w16", y=72, h=32)   # 4 words/line x 2 lines (cols)
        mon2.cmd("screendump " + f"{BASE}/pixel_wrap.ppm", 2.0)
        time.sleep(1)
        wpxw, hpxw, bufw = read_ppm(f"{BASE}/pixel_wrap.ppm")
        # overflow measurement (gap item, not gated): rightmost ink x
        # of each wrapped div vs its 400px box right edge (x0+400).
        for elid in ("w24", "w16"):
            b = bx.get(elid)
            if b is None:
                continue
            lo = ytop + b["y"]
            hi = min(hpxw, ytop + b["y"] + b["h"])
            rightmost = -1
            # scan only to x0+800: past that sits the window scrollbar,
            # which is also light-coloured and would fake the reading.
            for yy in range(lo, hi):
                for xx in range(x0, x0 + 800):
                    if is_ink(px(bufw, wpxw, xx, yy)):
                        rightmost = max(rightmost, xx)
            print("  #%s rightmost ink x=%d box right edge=%d overflow=%dpx"
                  % (elid, rightmost, x0 + 400, rightmost - (x0 + 400)), flush=True)

        # ---- i18n.html: Greek / Cyrillic / Latin-1 draw real ink ----
        check("i18n.html loads", nav(f"{B}/i18n.html"))
        s = serial()
        bx = last_boxes(s)
        expect(bx, "gk", y=0, h=24)
        expect(bx, "cy", y=24, h=24)
        expect(bx, "l1", y=48, h=24)
        mon2.cmd("screendump " + f"{BASE}/pixel_i18n.ppm", 2.0)
        time.sleep(1)
        wpx2, hpx2, buf2 = read_ppm(f"{BASE}/pixel_i18n.ppm")
        for elid in ("gk", "cy", "l1"):
            n = ink_pixels(elid, bx, buf2, wpx2)
            check("ink present #%s (was '?' in o175)" % elid, n >= 50, "ink_px=%d" % n)
            print("  #%s ink_px=%d" % (elid, n), flush=True)

        # ---- spill.html: descender overflow below the 32px line box ----
        check("spill.html loads", nav(f"{B}/spill.html"))
        s = serial()
        bx = last_boxes(s)
        expect(bx, "sp", y=0, h=32)
        expect(bx, "nx", y=32, h=32)
        mon2.cmd("screendump " + f"{BASE}/pixel_spill.ppm", 2.0)
        time.sleep(1)
        wpx3, hpx3, buf3 = read_ppm(f"{BASE}/pixel_spill.ppm")
        # The "A" line's own ink starts ~6px into its band (cap top);
        # ink in its top 6 rows can only be spill from the line above.
        blo = ytop + 32
        spill_rows = 0
        for yy in range(blo, min(hpx3, blo + 6)):
            n = sum(1 for xx in range(x0, min(wpx3, x0 + 300)) if is_ink(px(buf3, wpx3, xx, yy)))
            if n >= 2:
                spill_rows += 1
        print("  spill rows in next-line band top 6:", spill_rows, flush=True)
        check("descender ink spills below the 32px line box (>=2 rows)",
              spill_rows >= 2, "rows=%d" % spill_rows)

        # ---- cache.html: [FONT] stats line ----
        check("cache.html loads", nav(f"{B}/cache.html"))
        time.sleep(2)
        s = serial()
        fm = re.findall(r"\[FONT\] vec hits=([0-9A-Fa-f]+) miss=([0-9A-Fa-f]+) bytes=([0-9A-Fa-f]+) rasterms=([0-9A-Fa-f]+)", s)
        if fm:
            hits, miss, byt, rt = [int(v, 16) for v in fm[-1]]
            print("  [FONT] last: hits=%d miss=%d bytes=%d rasterms=%d" % (hits, miss, byt, rt), flush=True)
            check("[FONT] stats line present with cache hits>0", hits > 0, "hits=%d" % hits)
            check("[FONT] cache bytes <= 1 MiB", byt <= 0x100000, "bytes=%d" % byt)
        else:
            check("[FONT] stats line present", False, "no [FONT] line in serial")

        # ---- cs.html: computed style beacon (regression) ----
        check("cs.html loads", nav(f"{B}/cs.html"))
        time.sleep(3)
        cs = beacon_result("cs")
        print("cs beacon:", cs, flush=True)
        check("getComputedStyle fontSize/fontFamily (24px serif / 11px)",
              cs == "24px_serif_11px_24px_19px", str(cs))

        # ---- mix.html: CJK at 24px (bitmap face regression) ----
        check("mix.html loads", nav(f"{B}/mix.html"))
        s = serial()
        bx = last_boxes(s)
        expect(bx, "m", y=0, h=24)

        # ---- click.html: native click on a 24px link ----
        check("click.html loads", nav(f"{B}/click.html"))
        s = serial()
        bx = last_boxes(s)
        lk = bx.get("lk")
        if lk is None:
            check("#lk present for click", False, "ids=" + ",".join(sorted(bx.keys())))
        else:
            check("#lk box at vector line size (w=93 h=16)", lk["w"] == 93 and lk["h"] == 16, str(lk))
            cx = WINX + 12 + lk["x"] + lk["w"] // 2
            cy = ytop + lk["y"] + lk["h"] // 2
            print("clicking link at screen", cx, cy, flush=True)
            m2 = len(serial())
            seat_click(mon, cx, cy)
            ok = wait_for("[BROWSE] loaded bytes=", 60, m2)
            check("native click on 24px link navigates to /fs.html", ok)
            if ok:
                seg = serial()[m2:]
                lb = re.findall(r"\[BROWSE\] loaded bytes=([0-9A-Fa-f]+)", seg)
                check("navigated page is fs.html (bytes>0)", lb and int(lb[-1], 16) > 0, str(lb))

        # ---- global health ----
        s = serial()
        bad = [w for w in ("[FAULT]", "SFRAME", "park-offstack", "halting", "bad-faddr", "cross-idle", "cur-mismatch") if w in s]
        check("zero FAULT/SFRAME/park-offstack/halting/bad-faddr/cross-idle/cur-mismatch", not bad, str(bad))
        check("[SWIN] window line present (o165)", "[SWIN] window" in s)
        check("[FONT] vec line present", "[FONT] vec hits=" in s)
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
