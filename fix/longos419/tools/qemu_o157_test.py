#!/usr/bin/env python3
"""o157: JS DOM events + XHR (P10 queue item 6).
Boots the virtio-gpu rig, opens the native browser, and drives the o150
test site's DOM/XHR pages:
  D1: /dom.html el.click() in a timer -> beacon test=dom result=pass.
  D2: /domclick.html native seat_click on the button -> beacon test=domclick result=pass.
  X1: /xhr2.html new XMLHttpRequest GET /api/echo -> beacon test=xhr2 result=pass.
Verdict printed as RESULT: n/n.
"""
import os, re, shutil, socket, subprocess, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/o157-state")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
SITE = os.path.expanduser("~/workspace/.scratch-o61/o150-site")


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


def main():
    os.environ["LONGOS_QEMU_LOG_DIR"] = BASE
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
        "-device", "nvme,serial=LONGOSO157,id=nv0",
        "-device", "nvme-ns,drive=d1,bus=nv0,nsid=1",
        "-device", "virtio-gpu-pci",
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

    def type_text(text, pace=0.30):
        for ch in text:
            mon.key(key_of(ch))
            time.sleep(pace)

    server = subprocess.Popen(["python3", os.path.join(SITE, "server.py")],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    checks = []
    def beacons():
        try:
            return open(os.path.join(SITE, "requests.log")).read()
        except OSError:
            return ""
    def nav(url, budget=40):
        m = len(serial())
        seat_click(mon, 300, 85)          # address bar
        time.sleep(0.5)
        type_text(url + "\n")
        # o200 harness8: the open line carries the URL, so it cannot
        # match the previous test's beacon-page loaded line (which
        # lands after `m` and used to fake a load here).
        ok = wait_for("[BROWSE] open " + url, budget, m)
        if ok:
            ok = wait_for("[BROWSE] loaded bytes=", budget, m)
        time.sleep(4)
        return ok
    def beacon_result(test):
        for line in beacons().splitlines():
            if "BEACON" in line and f"test={test} " in line:
                return line.split("result=", 1)[1]
        return None
    def wait_beacon(test, timeout=30):
        # o200 harness8: poll instead of a fixed 3s sleep + single
        # read (the beacon round-trip through the async pump can
        # exceed 3s under load; the product did the work).
        t0 = time.time()
        while time.time() - t0 < timeout:
            r = beacon_result(test)
            if r is not None:
                return r
            time.sleep(1)
        return None
    try:
        ok = wait_for("[NVMe STORAGE] READY: GPT/ext2 writable", 480)
        print("boot READY:", ok, flush=True)
        checks.append(ok)
        time.sleep(5)
        mon.click(640, 400)
        print("unlock:", wait_for("[WM] unlock", 30), flush=True)
        time.sleep(2.5)
        mon.click(400, 500)
        time.sleep(1.5)
        type_text("gui browser\n")
        ok = wait_for("[BROWSE] open", 30)
        if not ok:
            # o200 harness8: one retry (chain 2b failed here under load).
            mon.click(400, 500)
            time.sleep(1.5)
            type_text("gui browser\n")
            ok = wait_for("[BROWSE] open", 30)
        print("browser open:", ok, flush=True)
        time.sleep(2)
        B = "http://10.0.2.2:18099"
        # D1: JS el.click() (fires from a setTimeout inside the page)
        print("D1 nav /dom.html:", nav(f"{B}/dom.html"), flush=True)
        print("D1 dom beacon:", wait_beacon("dom"), flush=True)
        checks.append(beacon_result("dom") == "pass")
        # D2: native click on the button (button on line 2, y=160; [CLICK] diag showed
        # the h1 spans lines 0-1 so y=144 only hit the h1, not the button)
        print("D2 nav /domclick.html:", nav(f"{B}/domclick.html"), flush=True)
        seat_click(mon, 150, 184)  # o199: +24px, tab bar moved content down (ctop 34->58)
        print("D2 domclick beacon:", wait_beacon("domclick"), flush=True)
        checks.append(beacon_result("domclick") == "pass")
        # X1: XMLHttpRequest GET
        print("X1 nav /xhr2.html:", nav(f"{B}/xhr2.html"), flush=True)
        print("X1 xhr2 beacon:", wait_beacon("xhr2"), flush=True)
        checks.append(beacon_result("xhr2") == "pass")
        print(f"RESULT: {sum(checks)}/{len(checks)} PASS", flush=True)
    finally:
        server.terminate()
        try:
            p.terminate()
        except Exception:
            pass
        time.sleep(1)
        try:
            p.kill()
        except Exception:
            pass


if __name__ == "__main__":
    main()
