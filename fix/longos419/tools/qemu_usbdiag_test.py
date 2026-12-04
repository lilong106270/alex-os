#!/usr/bin/env python3
"""usb-diag gate acceptance (2026-11-08): release build must draw NO
usb_diag overlay text on screen while the serial [USB ...] lines stay.

Rig mirrors qemu_o171_test.py (GOP-only: screendump shows the real
framebuffer). Flow: boot -> select the USB HID mouse via mouse_set ->
unlock -> open terminal -> "gui browser" (many USB KEY events) ->
type/backspace in the address bar -> USB mouse moves + clicks ->
screendump. Verdict:
  * serial contains [USB KEY] OK and [USB MOUSE] OK lines (diag kept)
  * framebuffer contains ZERO pixels of the overlay colours
    green 0xAAFF00 / red 0xFF4040 (the exact colours usb_diag used)
  * zero FAULT/SFRAME/park-offstack/halting, [SWIN] present
Verdict printed as RESULT: n/n.
"""
import os, re, shutil, socket, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = os.path.expanduser("~/workspace/.scratch-o61/usbdiag-state")
if os.path.isdir(BASE):
    shutil.rmtree(BASE)
os.makedirs(BASE)
LOG = f"{BASE}/serial.log"
SOCK1 = f"{BASE}/mon1.sock"
SOCK2 = f"{BASE}/mon2.sock"
SHOT = f"{BASE}/final.ppm"


class Mon:
    def __init__(self, path, tries=40):
        self.s = None
        for _ in range(tries):
            try:
                self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                self.s.connect(path)
                break
            except OSError:
                if self.s:
                    self.s.close()
                self.s = None
                time.sleep(0.5)
        if self.s is None:
            raise OSError("monitor connect failed: " + path)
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

    def query(self, c, wait=0.6):
        self.drain()
        self.s.sendall((c + "\n").encode())
        time.sleep(wait)
        out = b""
        self.s.settimeout(0.3)
        try:
            while True:
                d = self.s.recv(65536)
                if not d:
                    break
                out += d
                if out.rstrip().endswith(b"(qemu)"):
                    break
        except OSError:
            pass
        txt = out.decode("utf-8", errors="replace")
        txt = re.sub(r"\x1b\[[0-9;]*[A-Za-z]", "", txt)
        return txt

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.08)

    def click(self, x, y):
        px, py = self.pos
        self.cmd(f"mouse_move {x - px} {y - py}", 0.4)
        self.pos = (x, y)
        time.sleep(1.2)
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.35)
        self.cmd("mouse_button 0", 0.25)
        time.sleep(0.5)

    def move(self, x, y):
        px, py = self.pos
        self.cmd(f"mouse_move {x - px} {y - py}", 0.3)
        self.pos = (x, y)
        time.sleep(0.4)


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
      ":": "shift-semicolon", "_": "shift-minus"}


def key_of(ch):
    if ch in KM:
        return KM[ch]
    if ch.isupper():
        return "shift-" + ch.lower()
    return ch


def ppm_pixels(path):
    data = open(path, "rb").read()
    parts = data.split(b"\n", 3)
    assert parts[0] == b"P6", parts[0]
    w, h = map(int, parts[1].split())
    body = parts[3]
    return w, h, body


def count_color(body, w, h, rgb, xmax=None):
    r, g, b = rgb
    n = 0
    lim = w if xmax is None else min(w, xmax)
    for yy in range(h):
        row = yy * w * 3
        for xx in range(lim):
            o = row + xx * 3
            if body[o] == r and body[o + 1] == g and body[o + 2] == b:
                n += 1
    return n


def main():
    checks = []

    def check(name, ok, detail=""):
        checks.append(bool(ok))
        print(("PASS " if ok else "FAIL ") + name + (" " + detail if detail else ""), flush=True)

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
        "-device", "nvme,serial=LONGOSUSBDIAG,id=nv0",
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

        # select the USB HID mouse so moves/clicks generate USB reports
        mice = mon.query("info mice")
        print("info mice:", mice.replace("\n", " | "), flush=True)
        idx = None
        for line in mice.splitlines():
            if "USB" in line.upper() and "MOUSE" in line.upper():
                m = re.search(r"#(\d+)", line)
                if m:
                    idx = int(m.group(1))
        if idx is None:
            for line in mice.splitlines():
                if "HID" in line.upper():
                    m = re.search(r"#(\d+)", line)
                    if m:
                        idx = int(m.group(1))
        check("USB mouse found in info mice", idx is not None, f"idx={idx}")
        if idx is not None:
            mon.cmd(f"mouse_set {idx}", 0.3)
            mon2.cmd(f"mouse_set {idx}", 0.3)

        # unlock with the USB mouse
        mon.click(640, 400)
        unlocked = wait_for("[WM] unlock", 30)
        check("unlock via USB mouse click", unlocked)
        time.sleep(2.5)

        # terminal focus + open the browser: many USB KEY events
        mon.click(400, 500)
        time.sleep(1.5)
        type_text("gui browser\n")
        opened = wait_for("[BROWSE] open", 40)
        check("browser open via USB keyboard", opened)
        time.sleep(2)

        # more typing (address-bar text + backspaces): more KEY events
        mon.click(300, 85)
        time.sleep(0.5)
        type_text("alexos-usb-diag-check", pace=0.18)
        for _ in range(10):
            mon.key("backspace")
            time.sleep(0.15)

        # USB mouse exercise: sweeps + clicks around the desktop/window
        for (x, y) in [(200, 200), (900, 300), (500, 650), (1100, 700), (300, 400)]:
            mon.move(x, y)
        for (x, y) in [(640, 400), (250, 250), (1000, 600)]:
            mon.click(x, y)
        time.sleep(2)

        mon2.cmd("screendump " + SHOT, 2.0)
        time.sleep(1)

        s = serial()
        n_key = len(re.findall(r"\[USB KEY\] OK", s))
        n_mouse = len(re.findall(r"\[USB MOUSE\] OK", s))
        n_boot = len(re.findall(r"\[USB BOOT\] OK", s))
        n_all = len(re.findall(r"\[USB ", s))
        print(f"serial [USB] lines: all={n_all} boot={n_boot} key={n_key} mouse={n_mouse}", flush=True)
        check("serial [USB BOOT] OK present", n_boot >= 1, f"n={n_boot}")
        check("serial [USB KEY] OK lines present (typing happened)", n_key >= 20, f"n={n_key}")
        check("serial [USB MOUSE] OK lines present (USB mouse used)", n_mouse >= 5, f"n={n_mouse}")

        w, h, body = ppm_pixels(SHOT)
        distinct = len(set(body[::997]))
        check("screendump non-blank (desktop rendered)", distinct > 20, f"{w}x{h} distinct={distinct}")
        green_all = count_color(body, w, h, (0xAA, 0xFF, 0x00))
        green_band = count_color(body, w, h, (0xAA, 0xFF, 0x00), xmax=420)
        red_all = count_color(body, w, h, (0xFF, 0x40, 0x40))
        print(f"overlay pixels: green_all={green_all} green_leftband={green_band} red_all={red_all}", flush=True)
        check("ZERO overlay-green pixels in left band (x<420)", green_band == 0, f"n={green_band}")
        check("ZERO overlay-green pixels in whole frame", green_all == 0, f"n={green_all}")
        check("ZERO overlay-red pixels in whole frame", red_all == 0, f"n={red_all}")

        bad = [t for t in ("[FAULT]", "SFRAME", "park-offstack", "halting") if t in s]
        check("zero FAULT/SFRAME/park-offstack/halting", not bad, str(bad))
        check("[SWIN] window line present (o165)", "[SWIN] window" in s)
    finally:
        p.terminate()
        try:
            p.wait(timeout=10)
        except Exception:
            p.kill()
    npass = sum(checks)
    print("RESULT: %d/%d PASS" % (npass, len(checks)), flush=True)


if __name__ == "__main__":
    main()
