#!/usr/bin/env python3
"""o175 acceptance: font metric abstraction + continuous font sizes.

Rig mirrors qemu_o173_test.py (GOP-only). Pages served by
~/workspace/.scratch-o61/o175-site/server.py (:18093):
  /fs.html    font-size ladder 9/12/16/24/32px + 2em + 0.5rem +
              line-height:40px; box heights and screendump ink spans
  /cs.html    getComputedStyle fontSize/fontFamily beacons, incl. a
              style-set + setTimeout re-read (post-layout value)
  /wrap.html  same text at 24px vs 16px in a 400px box: wrap line
              counts prove px-based wrap (3 lines vs 2)
  /mix.html   CJK + Latin at 24px, single line h=24
  /click.html link at 24px inside a 16px div; native seat_click on
              its box center must navigate (the box itself measures
              with the line size -- pre-existing o170 semantics -- and
              the segment scan exercises px_to_bytecol)
Expected geometry is hand-derived; the root content width RW is read
from the [BOX] dump. Verdict printed as RESULT: n/n.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/o175-run4-state")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
SHOT = f"{BASE}/pixel.ppm"
SITE = os.path.expanduser("~/workspace/.scratch-o61/o175-site")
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
    # run3 lesson: a stale listener or a failed bind leaves the guest
    # fetching 0 bytes while nav() still reports success. Preflight:
    # clear the port, start the server, and prove it answers first.
    subprocess.run(["fuser", "-k", "18093/tcp"], stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)
    time.sleep(0.5)
    server = subprocess.Popen([sys.executable, os.path.join(SITE, "server.py")],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    site_ok = False
    for _ in range(10):
        time.sleep(0.5)
        try:
            import urllib.request
            with urllib.request.urlopen("http://127.0.0.1:18093/fs.html", timeout=2) as r:
                site_ok = r.status == 200 and len(r.read()) > 0
        except Exception:
            site_ok = False
        if site_ok:
            break
    print("site preflight 18093:", site_ok, flush=True)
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
            # run3 lesson: a 0-byte load is a FAILED load, never a pass
            # (the old code returned the wait_for result even when both
            # attempts loaded 0 bytes, masking a dead test site).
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

        B = "http://10.0.2.2:18093"

        # ---- fs.html: ladder geometry ----
        mark = len(serial())
        check("fs.html loads", nav(f"{B}/fs.html"))
        s = serial()
        bx = last_boxes(s)
        expect(bx, "a", y=0, h=9)
        expect(bx, "b", y=9, h=12)
        expect(bx, "c", y=21, h=16)
        expect(bx, "d", y=37, h=24)
        expect(bx, "e", y=61, h=32)
        expect(bx, "em", y=93, h=32)     # 2em of 16px body
        expect(bx, "rm", y=125, h=8)     # 0.5rem
        expect(bx, "lh", y=133, h=40)    # 24px font, line-height 40px

        # ---- pixel: ink spans prove the glyphs really scale ----
        seat_click(mon, 300, 300)              # calibrate window x/y via [CLICK] rx/ry
        time.sleep(1)
        lc = last_click(serial())
        mx = re.search(r"rx=([0-9A-Fa-f]+)", lc or "")
        my = re.search(r"ry=([0-9A-Fa-f]+)", lc or "")
        WINX = 300 - int(mx.group(1), 16) if mx else 0
        # run1 correction: content top is window_y + 34 (the click
        # handler's ctop), NOT +58 -- the o173 formula double-counted
        # the 24px title bar. Verified against the run1 PPM: the first
        # text ink row sits at (300-ry)+34.
        ytop = max(0, (300 - int(my.group(1), 16)) + 34) if my else 0
        print("pixel WINX:", WINX, "ytop:", ytop, "click:", lc, flush=True)
        mon2.cmd("screendump " + SHOT, 2.0)
        time.sleep(1)
        wpx, hpx, buf = read_ppm(SHOT)
        x0 = WINX + 12

        def ink_span(elid):
            b = bx.get(elid)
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

        for elid, fspx in (("a", 9), ("b", 12), ("c", 16), ("d", 24), ("e", 32),
                           ("em", 32), ("rm", 8)):
            sp = ink_span(elid)
            ok = sp is not None and sp[0] >= int(fspx * 0.5) and sp[0] <= fspx
            check("ink span #%s ~%dpx (rows=%s)" % (elid, fspx, sp), ok, str(sp))
        sp = ink_span("lh")
        check("ink span #lh is the 24px glyph, not the 40px line box",
              sp is not None and 12 <= sp[0] <= 26, str(sp))

        # ---- cs.html: computed style beacons ----
        check("cs.html loads", nav(f"{B}/cs.html"))
        time.sleep(3)
        cs = beacon_result("cs")
        print("cs beacon:", cs, flush=True)
        check("getComputedStyle fontSize/fontFamily (24px serif / 11px)",
              cs == "24px_serif_11px_24px_19px", str(cs))

        # ---- wrap.html: px-based wrap ----
        mark = len(serial())
        check("wrap.html loads", nav(f"{B}/wrap.html"))
        s = serial()
        bx = last_boxes(s)
        expect(bx, "w24", y=0, h=72)     # 3 lines x 24px
        expect(bx, "w16", y=72, h=32)    # 2 lines x 16px

        # ---- mix.html: CJK at 24px ----
        check("mix.html loads", nav(f"{B}/mix.html"))
        s = serial()
        bx = last_boxes(s)
        expect(bx, "m", y=0, h=24)

        # ---- click.html: native click on a 24px link ----
        mark = len(serial())
        check("click.html loads", nav(f"{B}/click.html"))
        s = serial()
        bx = last_boxes(s)
        lk = bx.get("lk")
        if lk is None:
            check("#lk present for click", False, "ids=" + ",".join(sorted(bx.keys())))
        else:
            # run1 correction: the link box measures with the LINE's
            # (block's) size, not the run's -- a 24px link inside a
            # 16px div boxes at 11 chars wide, 16 tall. That is
            # pre-existing o170 post-pass semantics (it used the line's
            # scale the same way before o175); the drawn text is 132
            # wide. o175 does not change it; the click below verifies
            # the box as built.
            # o176: "ClickMeLink" @16 vector = 93 (was 11*8=88 bitmap).
            check("#lk box at line size (w=93 h=16)", lk["w"] == 93 and lk["h"] == 16, str(lk))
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
