#!/usr/bin/env python3
"""o168 acceptance: box model foundation + real cascade.

Rig mirrors qemu_o153_test.py (HMP monitors, sendkey typing) EXCEPT the
virtio-gpu device is removed: GOP-only boot, so screendump shows the
real framebuffer and border pixels can be asserted (the o167 rule:
never assert pixels on the virtio-gpu rig).

Pages served by ~/workspace/.scratch-o61/o168-site/server.py (:18098):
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
BASE = os.path.expanduser("~/workspace/.scratch-o61/o168-state")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
SHOT = f"{BASE}/box.ppm"
SITE = os.path.expanduser("~/workspace/.scratch-o61/o168-site")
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
    subprocess.run(["pkill", "-f", "o168-site/server.py"], capture_output=True)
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
        B = "http://10.0.2.2:18098"

        # ---- box geometry page ----
        ok = nav(f"{B}/box.html")
        check("box.html loads", ok)
        time.sleep(2)
        s = serial()
        bx = last_boxes(s)
        outer, inner = bx.get("outer"), bx.get("inner")
        check("[BOX] dump has #outer and #inner", outer is not None and inner is not None,
              "ids=" + ",".join(sorted(bx.keys())))
        if outer:
            exp = {"x": 40, "y": 32, "w": 432, "h": 92, "cx": 68, "cy": 52, "cw": 400}
            bad = {k: (outer[k], v) for k, v in exp.items() if outer[k] != v}
            check("#outer geometry", not bad, str(bad))
        if inner:
            exp = {"x": 84, "y": 84, "w": 220, "h": 36, "cx": 94, "cy": 94, "cw": 200}
            bad = {k: (inner[k], v) for k, v in exp.items() if inner[k] != v}
            check("#inner geometry", not bad, str(bad))
        check("[LAYOUT] timing printed", "[LAYOUT] ms=" in s)
        mon2.cmd("screendump " + SHOT, 2.0)
        time.sleep(1)
        try:
            reds, greens = ppm_pixels(SHOT)
            check("outer border (red) drawn", len(reds) > 800, "red=%d" % len(reds))
            check("inner border (green) drawn", len(greens) > 400, "green=%d" % len(greens))
            if reds and greens:
                dx = min(g[0] for g in greens) - min(r[0] for r in reds)
                dy = min(g[1] for g in greens) - min(r[1] for r in reds)
                check("border offsets dx=44 dy=52", (dx, dy) == (44, 52), "dx=%d dy=%d" % (dx, dy))
                topy = min(r[1] for r in reds)
                run = sum(1 for r in reds if r[1] == topy)
                check("outer top edge ~432px", run >= 400, "run=%d" % run)
        except Exception as e:
            check("screenshot parse", False, str(e))

        # ---- cascade page ----
        ok = nav(f"{B}/cascade.html")
        check("cascade.html loads", ok)
        okb = wait_req("c=ff0000,ffff00,0000ff,ff00ff,112233", 60)
        beacons = [l for l in reqlog().splitlines() if "beacon" in l]
        check("cascade tag<class<compound<id, !important>id, inherit", okb,
              beacons[-1] if beacons else "no beacon")

        # ---- big stylesheet page ----
        ok = nav(f"{B}/bigcss.html")
        check("bigcss.html loads", ok)
        okb = wait_req("c=123456", 60)
        check("bigcss: rule past 64KiB/128-rule limits applies", okb)
        mrules = [int(v, 16) for v in re.findall(r"\[CSS\] rules ([0-9A-Fa-f]+)", serial())]
        mpool = [int(v, 16) for v in re.findall(r"\[CSS\] rules [0-9A-Fa-f]+ pool ([0-9A-Fa-f]+)", serial())]
        check("bigcss: >1000 rules parsed", bool(mrules) and max(mrules) > 1000,
              "rules max=%s pool max=%s" % (max(mrules) if mrules else "none", max(mpool) if mpool else "none"))

        # ---- flex/grid degraded accounting ----
        ok = nav(f"{B}/flex.html")
        check("flex.html loads", ok)
        time.sleep(2)
        s = serial()
        check("display:flex/grid recorded degraded",
              "display:flex degraded=00000001" in s and "display:grid degraded=00000001" in s)
        bx = last_boxes(s)
        f1, g1 = bx.get("f1"), bx.get("g1")
        check("flex/grid boxes carry d=3/d=4", bool(f1 and g1 and f1["d"] == 3 and g1["d"] == 4),
              "f1=%s g1=%s" % (f1 and f1["d"], g1 and g1["d"]))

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
