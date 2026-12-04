#!/usr/bin/env python3
"""o169 acceptance: CSS units + display semantics + real table layout.

Rig mirrors qemu_o153_test.py (HMP monitors, sendkey typing) EXCEPT the
virtio-gpu device is removed: GOP-only boot, so screendump shows the
real framebuffer and border pixels can be asserted (the o167 rule:
never assert pixels on the virtio-gpu rig).

Pages served by ~/workspace/.scratch-o61/o169-site/server.py (:18097):
  /box.html     nested boxes -> [BOX] geometry assertions + border pixels
  /cascade.html specificity / compound / !important / inheritance (beacon)
  /bigcss.html  ~92KiB stylesheet, 1002 rules: rule past the old
                64KiB pool / 128-rule limits must apply (beacon)
  /flex.html    display:flex/grid recorded as degraded, boxes carry d=3/4
Verdict printed as RESULT: n/n.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/o169-state")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
SHOT = f"{BASE}/units.ppm"
SITE = os.path.expanduser("~/workspace/.scratch-o61/o169-site")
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


def ppm_pixels(path):
    data = open(path, "rb").read()
    parts = data.split(b"\n", 3)
    assert parts[0] == b"P6", parts[0]
    w, h = [int(v) for v in parts[1].split()]
    pix = parts[3]
    reds, greens = [], []
    for yy in range(h):
        base = yy * w * 3
        for xx in range(w):
            o = base + xx * 3
            r, g, b = pix[o], pix[o + 1], pix[o + 2]
            if r == 255 and g == 0 and b == 0:
                reds.append((xx, yy))
            elif r == 0 and g == 255 and b == 0:
                greens.append((xx, yy))
    return reds, greens


def main():
    checks = []

    def check(name, ok, detail=""):
        checks.append(bool(ok))
        print(("PASS " if ok else "FAIL ") + name + (" " + detail if detail else ""), flush=True)

    def reqlog():
        try:
            return open(REQLOG).read()
        except OSError:
            return ""

    def wait_req(pat, timeout):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if pat in reqlog():
                return True
            time.sleep(1)
        return False

    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE   # maker staging must not land in /tmp
    if os.path.exists(REQLOG):
        os.remove(REQLOG)
    subprocess.run(["pkill", "-f", "o169-site/server.py"], capture_output=True)
    time.sleep(1)
    server = subprocess.Popen([sys.executable, os.path.join(SITE, "server.py")],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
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

    def nav(url, budget=90):
        # one retry: the slirp fetch can drop (http 000) on a contended
        # host (known o157b receive-stall behavior); assertions unchanged
        for _ in range(2):
            m = len(serial())
            seat_click(mon, 300, 85)          # address bar
            time.sleep(0.5)
            type_text(url + "\n")
            ok = wait_for("[BROWSE] loaded bytes=", budget, m)
            time.sleep(4)
            seg = serial()[m:]
            lb = re.findall(r"\[BROWSE\] loaded bytes=([0-9A-Fa-f]+)", seg)
            if ok and lb and int(lb[-1], 16) > 0:
                return True
        return ok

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
        B = "http://10.0.2.2:18097"

        def rootw(text):
            m = re.search(r"\[BOX\] i=00000000 .*?cw=([0-9A-Fa-f]+)", text.split("[LAYOUT]")[-1])
            return int(m.group(1), 16) if m else 800

        def expect(bx, elid, **exp):
            b = bx.get(elid)
            if b is None:
                check("#%s present" % elid, False, "ids=" + ",".join(sorted(bx.keys())))
                return
            bad = {k: (b[k], v) for k, v in exp.items() if b[k] != v}
            check("#%s geometry %s" % (elid, exp), not bad, str(bad))

        # ---- units page (root content width 800, line height 16) ----
        ok = nav(f"{B}/units.html")
        check("units.html loads", ok)
        time.sleep(2)
        bx = last_boxes(serial())
        RW = rootw(serial())
        print("root content width:", RW, flush=True)
        expect(bx, "u1", x=0, y=0, cw=RW // 2, w=RW // 2)  # width:50%
        expect(bx, "u2", y=16, cw=RW // 4)                 # width:25vw
        expect(bx, "u3", y=32, cw=200)                     # width:10em at fs 20
        expect(bx, "u4c", y=52, cw=100)                    # o175: u3 line 20px now, so u4 starts at 52; width:10em at inherited fs 10
        expect(bx, "u5", y=62, cw=180)                     # o175: u3 20 + u4 10 = -2 vs old 16+16; min-width wins over 100px
        expect(bx, "u6", y=78, cw=150)                     # o175: -2; max-width wins over 300px
        expect(bx, "u7", y=94, x=(RW - 200) // 2, cw=200)  # o175: -2; margin auto centers
        expect(bx, "u8", y=110, cw=300)                    # o175: -2; width:50vh of 600
        expect(bx, "u9", y=126, cx=RW * 100 // 1000, cw=RW - RW * 100 // 1000)  # o175: -2; padding-left:10%
        expect(bx, "u10", y=142, cw=RW // 2)              # o175: -2
        expect(bx, "u10c", y=142, cw=RW // 4)              # o175: -2; nested % of %
        expect(bx, "u11", y=158, cw=96)                    # o175: -2; 72pt = 96px
        expect(bx, "u12", y=174, cw=100, ch=50, h=50)      # o175: -2; definite height
        expect(bx, "u13", y=224, cw=160)                   # o175: -2; 10rem at root fs 16
        expect(bx, "u14", y=240, h=32)                     # o175: -2; font-size:2em = 32px line (same height, shifted up)
        expect(bx, "u15", y=272, x=RW // 4, cw=100)        # o175: -2; margin-left:25%
        expect(bx, "u16", y=288, x=(RW - 204) // 2, w=204)  # o175: -2; margin:0 auto + 2px border
        mon2.cmd("screendump " + SHOT, 2.0)
        time.sleep(1)
        try:
            reds, greens = ppm_pixels(SHOT)
            topy = min((r[1] for r in reds), default=-1)
            run = sum(1 for r in reds if r[1] == topy)
            check("u16 border drawn (top edge ~204px, window-offset independent)", len(reds) > 400 and run >= 190,
                  "reds=%d toprun=%d" % (len(reds), run))
        except Exception as e:
            check("screenshot parse", False, str(e))

        # ---- tables page ----
        ok = nav(f"{B}/tables.html")
        check("tables.html loads", ok)
        time.sleep(2)
        bx = last_boxes(serial())
        expect(bx, "t1", x=0, y=0, cw=600, w=600, h=48)    # 600px table, rows 32+16
        expect(bx, "a1", x=0, y=0, cw=150, w=150, h=32)    # 150px col, wraps to 2 lines
        expect(bx, "b1", x=150, y=0, cw=150, h=32)         # 25% of 600 = 150, row height shared
        expect(bx, "c1", x=300, y=0, cw=300, h=32)         # auto col gets the rest
        expect(bx, "d1", x=0, y=32, cw=150, h=16)          # second row below first
        expect(bx, "e1", x=150, y=32, cw=150, h=16)
        expect(bx, "f1", x=300, y=32, cw=300, h=16)
        expect(bx, "t2", y=48, h=16)
        RW2 = rootw(serial())
        expect(bx, "g1", x=0, y=48, cw=RW2 // 2, h=16)     # all-auto table splits evenly
        expect(bx, "h1", x=RW2 // 2, y=48, cw=RW2 - RW2 // 2, h=16)
        expect(bx, "t3", y=64, cw=600, h=16)
        expect(bx, "s1", x=0, y=64, cw=400, w=400)          # colspan=2 over 200+200
        expect(bx, "t1c", x=400, y=64, cw=200)             # definite 200px third column

        # ---- display page ----
        ok = nav(f"{B}/display.html")
        check("display.html loads", ok)
        time.sleep(2)
        s = serial()
        bx = last_boxes(s)
        expect(bx, "ib1", cw=120, w=120, d=2)              # inline-block spec width wins
        expect(bx, "ib2", cw=53, w=53, d=2)                # o176: vector advance H12+E10+L9+L9+O13=53 (was 40 = 5x8 bitmap)
        expect(bx, "ib3", cw=60, w=60, d=2)                # spec 60 beats 64px of text
        check("#gone (display:none) has no box", "gone" not in bx,
              "ids=" + ",".join(sorted(bx.keys())))
        expect(bx, "fx", d=3)
        expect(bx, "gr", d=4)
        # o175: retired -- flex/grid have been real layout since o170/o173,
        # so the degraded counters are 0 (this check was stale since o170;
        # o169 was never re-run after o170). Assert nothing degrades now.
        check("display:flex/grid no longer degraded (real since o170/o173)",
              "display:flex degraded=00000000" in s and "display:grid degraded=00000000" in s)

        # ---- global health ----
        s = serial()
        bad = [w for w in ("[FAULT]", "SFRAME", "park-offstack", "halting") if w in s]
        check("zero FAULT/SFRAME/park-offstack/halting", not bad, str(bad))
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
