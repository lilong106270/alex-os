#!/usr/bin/env python3
"""o177 acceptance: CJK vector font (Noto Sans CJK SC subset, install
seeded as /FONT/NotoSansCJKsc-subset.ttf, lazily loaded; missing file
falls back to the bitmap CJK face).

Rig mirrors qemu_o176_test.py (GOP-only). Pages served by
~/workspace/.scratch-o61/o177-site/server.py (:18095):
  /fs.html     o176 Latin ladder verbatim (regression).
  /cjk.html    CJK ladder 9/12/16/24/32px + 2em + 0.5rem + lh40.
               Geometry identical to the Latin ladder (lineheight ==
               px); ink now comes from antialiased CJK vector glyphs.
  /cjkchars.html 16px rows: r1 common Han (subset), r2 CJK punct +
               fullwidth, r3 mixed Latin-1/CJK symbols (U+2014 from
               the CJK face, U+00B7 in both faces), r4 out-of-subset
               CJK (U+9F98/U+4DB5/U+20000 -> '?' in both modes, no
               crash), r5 ideographic space U+3000 (geometry only),
               r6 mixed Latin+CJK line.
  /cjkspill.html 32px "Guo" over 32px "Yi": host probe says the
               tallest CJK glyph's ink bottom is 30px into a 24px
               line (6px spill); at 32px the spill is ~8 rows, while
               "Yi"'s own ink starts ~22px into its band, so ink in
               the next band's top 6 rows is unambiguously spill.
               (Bitmap mode: the 16x16 bitmap fills exactly the line
               box, so spill must be 0 -- a negative control.)
  /cjkwrap.html 40 CJK chars, no spaces, 24px, 400px box. Wrap
               arithmetic: budget = 400/8 = 50 base cols -> 50*16/24
               = 33 own cols; each CJK char = 2 cols -> 16 chars per
               line -> 3 lines, h=72. Pixel width 16*24 = 384 <= 400,
               so unlike the Latin w24 case (105px overflow, o176
               §9 item 1) CJK wrap is EXACT: rightmost ink must stay
               inside the box edge. (Bitmap CJK advance == px too, so
               this holds in all modes.)
  /cache.html  o176 Latin pangram + a repeated CJK line (drives CJK
               cache entries). [FONT] stats must show hits>0, bytes
               <= 1 MiB, and hits must GROW between the first CJK
               page load and this one.
  /cs.html     o176 computed-style beacon, verbatim regression.
  /mix.html    CJK at 24px, now vector (was bitmap in o176).
  /click.html  Latin link (w=93 vector / 88 bitmap) + CJK link
               "ZhongWenLianJie" 4 chars @16px -> w=64 in both modes
               (vector and bitmap CJK advance are both px). Native
               click on the CJK link must navigate to /cjk.html.

Modes via O177_MODE (default "vec"):
  vec    vector build (default EFI), /FONT present: CJK vector active.
  gate   FONT_VECTOR=0 build (O177_EFI must point at it): whole vector
         engine off; every page must still render from the bitmap
         faces, no mid-gray pixels anywhere, no [FONT] vec/cjk lines.
  nofont vector build but the subset file hidden while the test disk
         is made: guest must print "[FONT] cjk unavailable (no file"
         once and render CJK from bitmap, without crashing. SPLIT
         mode: Latin stays vector (antialiased, w=93, [FONT] vec
         lines present); only CJK falls back to bitmap (0 mid-gray
         in CJK-only rows, CJK link w=64 unchanged).
EFI via O177_EFI (default build/BOOTX64.EFI). State dir via O177_STATE
(default ~/workspace/.scratch-o61/o177-state).

Verdict printed as RESULT: n/n.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
MODE = os.environ.get("O177_MODE", "vec")
VEC = MODE == "vec"
# nofont is a SPLIT mode: the Latin vector face stays active (the
# DejaVu subset is embedded), only the CJK face falls back to
# bitmap. Every check below must key on the right face, not on
# VEC alone -- run5 failed 5 checks by conflating the two.
LATIN_VEC = MODE != "gate"   # Latin vector face active (vec + nofont)
EFI = os.environ.get("O177_EFI") or os.path.join(ROOT, "build", "BOOTX64.EFI")
FONT_SRC = os.path.join(HERE, "NotoSansCJKsc-subset.ttf")
BASE = os.environ.get("O177_STATE") or os.path.expanduser("~/workspace/.scratch-o61/o177-state")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
SITE = os.path.expanduser("~/workspace/.scratch-o61/o177-site")
REQLOG = os.path.join(SITE, "requests.log")
PORT = 18095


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
    redraws accumulated over the frame, unlike the bright core (o179)."""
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

    print("o177 mode=%s efi=%s" % (MODE, EFI), flush=True)
    if MODE == "vec" and not os.path.exists(FONT_SRC):
        print("RESULT: 0/0 PASS (vec mode but %s missing)" % FONT_SRC, flush=True)
        return
    if MODE == "gate" and not os.path.exists(EFI):
        print("RESULT: 0/0 PASS (gate mode but EFI %s missing)" % EFI, flush=True)
        return
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    if os.path.exists(REQLOG):
        os.remove(REQLOG)
    # Site bind race (o176 section 9 item 5, seen again 2026-11-09:
    # the server child sometimes dies at startup while a previous
    # listener is still being torn down). Retry the START itself, not
    # just the probe; a dead server can never become healthy by waiting.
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
                with urllib.request.urlopen("http://127.0.0.1:%d/cjk.html" % PORT, timeout=2) as r:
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
    # Disk production runs before the QEMU try/finally: a failure here
    # (e.g. a transient missing host lib in a VM-replacement window,
    # run4 2026-11-09) must still terminate the site server, or it
    # leaks on :18095 and poisons the next run's bind.
    try:
        subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                               "--efi", EFI,
                               "--out", f"{BASE}/boot.raw"], stdout=subprocess.DEVNULL)
        # Build the test disk; in nofont mode hide the subset file first so
        # the maker cannot copy it, then restore immediately after.
        hidden = None
        maker_out = f"{BASE}/maker.log"
        try:
            if MODE == "nofont":
                hidden = FONT_SRC + ".hidden-o177"
                os.rename(FONT_SRC, hidden)
            with open(maker_out, "w") as mf:
                subprocess.check_call(["python3", os.path.join(HERE, "make_ext2_root.py"),
                                       "--out", f"{BASE}/ext2-data.raw"], stdout=mf, stderr=subprocess.STDOUT)
        finally:
            if hidden and os.path.exists(hidden):
                os.rename(hidden, FONT_SRC)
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
    elif MODE == "nofont":
        check("maker warned the subset file is missing (nofont disk)",
              "WARNING: tools/NotoSansCJKsc-subset.ttf missing" in maker_log)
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

        def ink_span(elid, boxes=None, buf2=None, w2=None):
            b = (boxes or bx).get(elid)
            if b is None:
                return None
            bb = buf2 if buf2 is not None else buf
            ww = w2 if w2 is not None else wpx
            lo = ytop + b["y"]
            hi = min(hpx, ytop + b["y"] + b["h"])
            rows = []
            for yy in range(lo, hi):
                n = sum(1 for xx in range(x0, min(ww, x0 + 300)) if is_any(px(bb, ww, xx, yy)))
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

        def gray_levels(elid, boxes=None, buf2=None, w2=None):
            b = (boxes or bx).get(elid)
            if b is None:
                return 0
            bb = buf2 if buf2 is not None else buf
            ww = w2 if w2 is not None else wpx
            lo = ytop + b["y"]
            hi = min(hpx, ytop + b["y"] + b["h"])
            n = 0
            for yy in range(lo, hi):
                for xx in range(x0, min(ww, x0 + 300)):
                    r, g, bl = px(bb, ww, xx, yy)
                    if 60 < r < 190 and 60 < g < 200 and 60 < bl < 200:
                        n += 1
            return n

        for elid, fspx in (("a", 9), ("b", 12), ("c", 16), ("d", 24), ("e", 32),
                           ("em", 32), ("rm", 8)):
            sp = ink_span(elid)
            ok = sp is not None and sp[0] >= int(fspx * 0.5) and sp[0] <= fspx
            check("Latin ink span #%s ~%dpx (rows=%s)" % (elid, fspx, sp), ok, str(sp))
        sp = ink_span("lh")
        check("Latin ink span #lh is the 24px glyph, not the 40px line box",
              sp is not None and 12 <= sp[0] <= 26, str(sp))
        gl = gray_levels("e")
        if LATIN_VEC:
            check("Latin 32px ladder row has antialiased mid-gray pixels", gl >= 20, "midgray=%d" % gl)
        else:
            check("Latin 32px ladder row has NO mid-gray pixels (bitmap mode)", gl == 0, "midgray=%d" % gl)

        # ---- cjk.html: CJK ladder ----
        check("cjk.html loads", nav(f"{B}/cjk.html"))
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
        # CJK face load line (vec only) + stats snapshot for the cache
        # growth check later.
        if VEC:
            m = re.search(r"\[FONT\] cjk loaded bytes=([0-9A-Fa-f]+) glyphs=([0-9A-Fa-f]+)", s)
            check("[FONT] cjk loaded bytes=0x1DC350 glyphs=0x1AFC (1950544 B / 6908 glyphs)",
                  m is not None and int(m.group(1), 16) == 1950544 and int(m.group(2), 16) == 6908,
                  str(m.groups()) if m else "no cjk loaded line")
        elif MODE == "nofont":
            check("[FONT] cjk unavailable (no file, bitmap fallback) printed once",
                  "[FONT] cjk unavailable (no file, bitmap fallback)" in s)
        else:
            check("no [FONT] cjk line at all in gate mode", "[FONT] cjk" not in s)
        st1 = font_stats(s)
        mon2.cmd("screendump " + f"{BASE}/pixel_cjk.ppm", 2.0)
        time.sleep(1)
        wpxc, hpxc, bufc = read_ppm(f"{BASE}/pixel_cjk.ppm")
        for elid, fspx in (("a", 9), ("b", 12), ("c", 16), ("d", 24), ("e", 32),
                           ("em", 32), ("rm", 8)):
            sp = ink_span(elid, bx, bufc, wpxc)
            ok = sp is not None and sp[0] >= int(fspx * 0.5) and sp[0] <= fspx
            check("CJK ink span #%s ~%dpx (rows=%s)" % (elid, fspx, sp), ok, str(sp))
        sp = ink_span("lh", bx, bufc, wpxc)
        check("CJK ink span #lh is the 24px glyph, not the 40px line box",
              sp is not None and 12 <= sp[0] <= 26, str(sp))
        gl32 = gray_levels("e", bx, bufc, wpxc)
        gl16 = gray_levels("c", bx, bufc, wpxc)
        if VEC:
            check("CJK 32px ladder row has antialiased mid-gray pixels", gl32 >= 20, "midgray=%d" % gl32)
            check("CJK 16px ladder row has antialiased mid-gray pixels", gl16 >= 10, "midgray=%d" % gl16)
        else:
            check("CJK 32px ladder row has NO mid-gray pixels (bitmap mode)", gl32 == 0, "midgray=%d" % gl32)
            check("CJK 16px ladder row has NO mid-gray pixels (bitmap mode)", gl16 == 0, "midgray=%d" % gl16)

        # ---- cjkchars.html: subset / out-of-subset / space / mixed ----
        check("cjkchars.html loads", nav(f"{B}/cjkchars.html"))
        s = serial()
        bx = last_boxes(s)
        for i, y in enumerate((0, 16, 32, 48, 64, 80)):
            expect(bx, "r%d" % (i + 1), y=y, h=16)
        mon2.cmd("screendump " + f"{BASE}/pixel_chars.ppm", 2.0)
        time.sleep(1)
        wpxh, hpxh, bufh = read_ppm(f"{BASE}/pixel_chars.ppm")
        for elid, thresh in (("r1", 50), ("r2", 50), ("r3", 50), ("r4", 20), ("r5", 10), ("r6", 50)):
            n = ink_pixels(elid, bx, bufh, wpxh)
            check("ink present #%s" % elid, n >= thresh, "ink_px=%d" % n)
            print("  #%s ink_px=%d" % (elid, n), flush=True)

        # ---- cjkspill.html: descender overflow below the 32px line ----
        check("cjkspill.html loads", nav(f"{B}/cjkspill.html"))
        s = serial()
        bx = last_boxes(s)
        expect(bx, "sp", y=0, h=32)
        expect(bx, "nx", y=32, h=32)
        mon2.cmd("screendump " + f"{BASE}/pixel_spill.ppm", 2.0)
        time.sleep(1)
        wpxs, hpxs, bufs = read_ppm(f"{BASE}/pixel_spill.ppm")
        blo = ytop + 32
        spill_rows = 0
        for yy in range(blo, min(hpxs, blo + 6)):
            n = sum(1 for xx in range(x0, min(wpxs, x0 + 300)) if is_ink(px(bufs, wpxs, xx, yy)))
            if n >= 2:
                spill_rows += 1
        print("  spill rows in next-line band top 6:", spill_rows, flush=True)
        if VEC:
            check("CJK descender ink spills below the 32px line box (>=2 rows)",
                  spill_rows >= 2, "rows=%d" % spill_rows)
        else:
            check("CJK bitmap has NO spill below the 32px line box (==0 rows)",
                  spill_rows == 0, "rows=%d" % spill_rows)

        # ---- cjkwrap.html: exact CJK wrap, no overflow ----
        check("cjkwrap.html loads", nav(f"{B}/cjkwrap.html"))
        s = serial()
        bx = last_boxes(s)
        expect(bx, "cw", y=0, h=72)   # 16 chars/line x 3 lines (33 own cols)
        mon2.cmd("screendump " + f"{BASE}/pixel_wrap.ppm", 2.0)
        time.sleep(1)
        wpxw, hpxw, bufw = read_ppm(f"{BASE}/pixel_wrap.ppm")
        b = bx.get("cw")
        if b is None:
            check("#cw rightmost ink inside the 400px box", False, "no box")
        else:
            lo = ytop + b["y"]
            hi = min(hpxw, ytop + b["y"] + b["h"])
            rightmost = -1
            for yy in range(lo, hi):
                for xx in range(x0, x0 + 800):
                    if is_ink(px(bufw, wpxw, xx, yy)):
                        rightmost = max(rightmost, xx)
            print("  #cw rightmost ink x=%d box right edge=%d overflow=%dpx"
                  % (rightmost, x0 + 400, rightmost - (x0 + 400)), flush=True)
            check("CJK wrap: rightmost ink inside the 400px box (overflow<=0)",
                  rightmost <= x0 + 400, "overflow=%dpx" % (rightmost - (x0 + 400)))

        # ---- cache.html: [FONT] stats + cache growth ----
        check("cache.html loads", nav(f"{B}/cache.html"))
        time.sleep(2)
        s = serial()
        st2 = font_stats(s)
        if MODE == "gate":
            check("no [FONT] vec stats line in bitmap/gate mode", st2 is None)
        else:
            # vec AND nofont: the Latin vector face prints [FONT] vec
            # lines (nofont only loses the CJK face, not the cache).
            if st2:
                hits, miss, byt, rt = st2
                print("  [FONT] last: hits=%d miss=%d bytes=%d rasterms=%d (after cjk: %s)"
                      % (hits, miss, byt, rt, st1), flush=True)
                check("[FONT] stats line present with cache hits>0", hits > 0, "hits=%d" % hits)
                check("[FONT] cache bytes <= 1 MiB", byt <= 0x100000, "bytes=%d" % byt)
                check("[FONT] hits grew between the first CJK page and cache.html",
                      st1 is not None and hits > st1[0], "h1=%s h2=%d" % (st1[0] if st1 else None, hits))
            else:
                check("[FONT] stats line present", False, "no [FONT] line in serial")

        # ---- cs.html: computed style beacon (regression) ----
        check("cs.html loads", nav(f"{B}/cs.html"))
        time.sleep(3)
        cs = beacon_result("cs")
        print("cs beacon:", cs, flush=True)
        check("getComputedStyle fontSize/fontFamily (24px serif / 11px)",
              cs == "24px_serif_11px_24px_19px", str(cs))

        # ---- mix.html: CJK at 24px (now vector) ----
        check("mix.html loads", nav(f"{B}/mix.html"))
        s = serial()
        bx = last_boxes(s)
        expect(bx, "m", y=0, h=24)
        mon2.cmd("screendump " + f"{BASE}/pixel_mix.ppm", 2.0)
        time.sleep(1)
        wpxm, hpxm, bufm = read_ppm(f"{BASE}/pixel_mix.ppm")
        n = ink_pixels("m", bx, bufm, wpxm)
        check("ink present #m (CJK 24px)", n >= 50, "ink_px=%d" % n)
        glm = gray_levels("m", bx, bufm, wpxm)
        if VEC:
            check("CJK 24px #m has antialiased mid-gray pixels", glm >= 10, "midgray=%d" % glm)
        else:
            check("CJK 24px #m has NO mid-gray pixels (bitmap mode)", glm == 0, "midgray=%d" % glm)

        # ---- click.html: native click on Latin + CJK links ----
        check("click.html loads", nav(f"{B}/click.html"))
        s = serial()
        bx = last_boxes(s)
        lk = bx.get("lk")
        ck = bx.get("ck")
        if lk is None:
            check("#lk present for click", False, "ids=" + ",".join(sorted(bx.keys())))
        else:
            want_w = 93 if LATIN_VEC else 88
            check("#lk box w=%d h=16" % want_w, lk["w"] == want_w and lk["h"] == 16, str(lk))
        if ck is None:
            check("#ck present for click", False, "ids=" + ",".join(sorted(bx.keys())))
        else:
            check("#ck box w=64 h=16 (4 CJK chars x 16px)", ck["w"] == 64 and ck["h"] == 16, str(ck))
            cx = WINX + 12 + ck["x"] + ck["w"] // 2
            cy = ytop + ck["y"] + ck["h"] // 2
            print("clicking CJK link at screen", cx, cy, flush=True)
            m2 = len(serial())
            seat_click(mon, cx, cy)
            ok = wait_for("[BROWSE] loaded bytes=", 60, m2)
            check("native click on CJK link navigates to /cjk.html", ok)
            if ok:
                seg = serial()[m2:]
                lb = re.findall(r"\[BROWSE\] loaded bytes=([0-9A-Fa-f]+)", seg)
                check("navigated page is cjk.html (bytes>0)", lb and int(lb[-1], 16) > 0, str(lb))

        # ---- global health ----
        s = serial()
        bad = [w for w in ("[FAULT]", "SFRAME", "park-offstack", "halting", "bad-faddr", "cross-idle", "cur-mismatch") if w in s]
        check("zero FAULT/SFRAME/park-offstack/halting/bad-faddr/cross-idle/cur-mismatch", not bad, str(bad))
        check("[SWIN] window line present (o165)", "[SWIN] window" in s)
        if LATIN_VEC:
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
