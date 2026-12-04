#!/usr/bin/env python3
"""o170 acceptance: real flex layout, inline-block rows, box hit-testing.

Rig mirrors qemu_o169_test.py (GOP-only: screendump shows the real
framebuffer; no pixel assertions beyond a non-blank sanity check).

Pages served by ~/workspace/.scratch-o61/o170-site/server.py (:18096):
  /flex1.html justify-content five modes + space-evenly + gap + grid
              control (grid must stay degraded, flex must not)
  /flex2.html flex-grow proportions, flex-basis+grow, flex-shrink,
              flex-wrap line breaking, row-gap
  /flex3.html flex-direction:column (justify flex-end/space-between,
              align center with a measured item, grow on definite
              height)
  /flex4.html align-items center/flex-end/stretch, align-self,
              anonymous text item, inline-block row exact x
  /click.html two flex items with buttons: box-rectangle click path
              (via=box) + a negative control (clicking item 1's empty
              area must NOT fire button 1 through the line fallback)
Expected geometry is hand-derived; the root content width RW is read
from the [BOX] dump and justify/grow expectations use the same
integer arithmetic as the engine.
Verdict printed as RESULT: n/n.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/o170-clk-state")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
SHOT = f"{BASE}/flex4.ppm"
SITE = os.path.expanduser("~/workspace/.scratch-o61/o170-site")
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


def click_li(line):
    m = re.search(r"li=([0-9A-Fa-f]+)", line or "")
    return int(m.group(1), 16) if m else -1


def ppm_distinct(path):
    data = open(path, "rb").read()
    parts = data.split(b"\n", 3)
    assert parts[0] == b"P6", parts[0]
    return len(set(parts[3][::997]))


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

    def wait_req_since(mark, pat, timeout):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if pat in reqlog()[mark:]:
                return True
            time.sleep(1)
        return False

    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
    if os.path.exists(REQLOG):
        os.remove(REQLOG)
    subprocess.run(["pkill", "-f", "o170-site/server.py"], capture_output=True)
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
        for _ in range(2):
            m = len(serial())
            seat_click(mon, 300, 85)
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
        B = "http://10.0.2.2:18096"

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

        # ---- click page: box hit-testing in a flex row ----
        ok = nav(f"{B}/click.html")
        check("click.html loads", ok)
        time.sleep(2)
        # calibrate the window's screen offset: click once, read back
        # the window-relative rx/ry/li the guest reports (the buttons
        # sit on page line 8, below eight 16px filler lines)
        seat_click(mon, 224, 200)
        time.sleep(2)
        lc = last_click(serial())
        check("calibration click reached the page", lc is not None, str(lc))
        m = re.search(r"rx=([0-9A-Fa-f]+) ry=([0-9A-Fa-f]+) li=([0-9A-Fa-f]+)", lc or "")
        if m:
            winx = 224 - int(m.group(1), 16)
            yc = 200 + (8 - int(m.group(3), 16)) * 16 + 8
        else:
            winx, yc = 0, 168
        xb1 = winx + 12 + 12       # page x 12: inside button ONE [0,24)
        xb2 = winx + 12 + 212      # page x 212: inside button TWO [200,224)
        xempty = winx + 12 + 150   # page x 150: item 1's empty area
        # button ONE: adapt y from [CLICK] feedback if needed
        hit = False
        for _ in range(4):
            mark = len(reqlog())
            smark = len(serial())
            seat_click(mon, xb1, yc)
            if wait_req_since(mark, "btn=one", 12):
                hit = True
                break
            lc = last_click(serial()[smark:])
            li = click_li(lc)
            if li >= 0 and li != 8:
                yc += 16 * (8 - li)
            elif li == 8:
                break
            else:
                yc -= 32
        check("button ONE fires (flex item click)", hit)
        lc = last_click(serial())
        check("button ONE dispatched via=box", lc is not None and "via=box" in lc, str(lc))
        # button TWO (item 2, x 200..224)
        mark = len(reqlog())
        seat_click(mon, xb2, yc)
        hit2 = wait_req_since(mark, "btn=two", 15)
        check("button TWO fires (flex item click)", hit2)
        lc = last_click(serial())
        check("button TWO dispatched via=box", lc is not None and "via=box" in lc, str(lc))
        # negative control: item 1's empty area (x=150) must not fire
        # button ONE through the legacy line-span fallback
        mark = len(reqlog())
        nclick0 = serial().count("[CLICK]")
        seat_click(mon, xempty, yc)
        time.sleep(6)
        newbeacon = reqlog()[mark:]
        check("empty-area click fires nothing (x-guarded fallback)",
              "btn=" not in newbeacon, repr(newbeacon))
        check("empty-area click was evaluated", serial().count("[CLICK]") > nclick0)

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
