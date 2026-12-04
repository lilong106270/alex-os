#!/usr/bin/env python3
"""QEMU O53 acceptance: O37 flat UI. The window chrome loses its
pseudo-3D dressing while geometry and hit areas stay put:

  - no drop shadow beside/below an open window (the pixels the old
    +6-offset shadow silhouette painted must be plain desktop bg),
  - the title bar is one solid colour end to end,
  - minimize/maximize are bare glyphs on the title bar (the old
    raised PANEL button boxes are gone from those spots),
  - Close keeps its flat dark-red block,
  - the desktop Files folder icon lost its top-light band (solid
    gold body now),
  - and the window still closes through the same click spot.
"""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o53-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
_geph5 = os.path.expanduser("~/workspace/geph-build/geph5-stripped")
_geph4 = os.path.expanduser("~/workspace/geph-build/geph-stripped")
subprocess.check_call(["python3", os.path.join(HERE, "make_geph_disk.py"),
                       "--bin", _geph5 if os.path.exists(_geph5) else _geph4,
                       "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
for _n in ("usb-xhci.raw", "usb-ehci.raw"):
    with open(f"{TMP}/{_n}", "wb") as _f:
        _f.truncate(64 * 1024 * 1024)
LOG = f"{TMP}/serial.log"
checks = []


def check(name, ok):
    checks.append(ok)
    print(f"{name}: {ok}", flush=True)


class Boot:
    def __init__(self, tag, speed=1):
        self.tag = tag
        self.speed = speed
        self.sock = f"{TMP}/mon-{tag}.sock"
        subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars-{tag}.fd"])
        if os.path.exists(LOG):
            os.remove(LOG)
        self.p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
            "-cpu", "qemu64", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars-{tag}.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
            "-device", "nvme,drive=d1,serial=LONGOSO53",
            "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
            "-device", "qemu-xhci,id=xhci",
            "-drive", f"if=none,id=ux,format=raw,file={TMP}/usb-xhci.raw",
            "-device", "usb-storage,drive=ux,bus=xhci.0",
            "-device", "ich9-usb-ehci1,id=ehci",
            "-drive", f"if=none,id=ue,format=raw,file={TMP}/usb-ehci.raw",
            "-device", "usb-storage,drive=ue,bus=ehci.0",
            "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
            "-monitor", f"unix:{self.sock},server=on,wait=off", "-no-reboot"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1)
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(self.sock)
        self.drain()
        self.pos = [640, 400]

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
        try:
            self.drain()
        except OSError:
            pass

    def serial(self):
        try:
            with open(LOG, "rb") as fh:
                return fh.read().decode("utf-8", errors="replace")
        except OSError:
            return ""

    def wait_for(self, needle, timeout, since=0, count=1):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if self.serial()[since:].count(needle) >= count:
                return True
            time.sleep(0.4)
        return False

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.1)

    def type_text(self, text):
        for ch in text:
            if ch == "\n": self.key("ret")
            elif ch == " ": self.key("spc")
            elif ch == "/": self.key("slash")
            elif ch == ".": self.key("dot")
            elif ch == "-": self.key("minus")
            elif ch == "_": self.key("shift-minus")
            elif ch.isupper(): self.key("shift-" + ch.lower())
            else: self.key(ch)

    def move_to(self, tx, ty):
        while True:
            dx = tx - self.pos[0]; dy = ty - self.pos[1]
            if abs(dx) <= 1 and abs(dy) <= 1:
                break
            dist = abs(dx) + abs(dy)
            if dist <= 260:
                gx, gy = tx, ty
            else:
                f = 260.0 / dist
                gx = self.pos[0] + int(dx * f); gy = self.pos[1] + int(dy * f)
            sdx = gx - self.pos[0]; sdy = gy - self.pos[1]
            qx = int(round(sdx / self.speed)); qy = int(round(sdy / self.speed))
            if qx == 0 and qy == 0:
                break
            self.cmd(f"mouse_move {qx} {qy}", 0.35)
            self.pos = [self.pos[0] + qx * self.speed, self.pos[1] + qy * self.speed]
            time.sleep(2.6)

    def click(self, tx, ty):
        self.move_to(tx, ty)
        time.sleep(1.0)
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.4)
        self.cmd("mouse_button 0", 0.25)

    def shot(self, name):
        path = f"{TMP}/{self.tag}-{name}.ppm"
        self.cmd(f"screendump {path}", 1.2)
        return path

    def stop(self):
        self.p.terminate()
        try:
            self.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.p.kill()


def read_ppm(path):
    with open(path, "rb") as fh:
        data = fh.read()
    parts = data.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]


def pixel(img, x, y):
    w, h, px = img
    o = (y * w + x) * 3
    return (px[o], px[o + 1], px[o + 2])


DESK_BG = (0x10, 0x18, 0x20)   # default desktop background (bg preset 0)
GOLD = (0xC8, 0xA0, 0x28)
TITLE_ACT = (0x00, 0x5F, 0x73)
CLOSE_RED = (0x7A, 0x2A, 0x2A)
BAND_OLD = (0xE0, 0xB0, 0x40)
PANEL = (0x1C, 0x2A, 0x36)
SHADOW = (0x08, 0x0C, 0x12)


def near(p, q, tol=6):
    return all(abs(a - b) <= tol for a, b in zip(p, q))


def main():
    b = Boot("1")
    try:
        check("BOOT_READY", b.wait_for("[NVMe STORAGE] READY", 180))
        time.sleep(3)
        b.click(60, 400)       # boot lands on the lock cover; a click unlocks (o22)
        check("UNLOCKED", b.wait_for("[WM] unlock", 15))
        time.sleep(2)
        img = read_ppm(b.shot("desk"))
        w, h, _ = img
        # Files desktop icon (icon 2): folder body band row must be gold now
        ix, iy = w - 104, 44 + 2 * 80
        band = pixel(img, ix + 41, iy + 16)
        check("FOLDER_FLAT", near(band, GOLD) and not near(band, BAND_OLD))
        m = len(b.serial())
        b.type_text("gui settings\n")
        check("SETTINGS_OPEN", b.wait_for("[WM] open settings", 15, m) or b.wait_for("[WM] focus settings", 5, m))
        time.sleep(2)
        img = read_ppm(b.shot("win"))
        w, h, _ = img
        wx, wy, ww, wh = 470, 190, 560, 496   # Settings window geometry
        t1 = pixel(img, wx + 200, wy + 6)
        t2 = pixel(img, wx + 430, wy + 6)
        check("TITLE_SOLID", near(t1, TITLE_ACT) and near(t2, TITLE_ACT))
        pr = pixel(img, wx + ww + 3, wy + 210)          # right of the window
        pb = pixel(img, wx + ww + 4, wy + wh + 4)       # below-right corner zone
        check("NO_SHADOW", near(pr, DESK_BG, 3) and near(pb, DESK_BG, 3)
              and not near(pr, SHADOW, 3) and not near(pb, SHADOW, 3))
        pmin = pixel(img, wx + ww - 36, wy + 18)        # inside the old min box
        pmax = pixel(img, wx + ww - 75, wy + 6)         # inside the old max box
        check("BTN_BOXES_GONE", near(pmin, TITLE_ACT) and near(pmax, TITLE_ACT)
              and not near(pmin, PANEL) and not near(pmax, PANEL))
        pclose = pixel(img, wx + ww - 24, wy + 6)       # close block, left of the X glyph
        check("CLOSE_RED_KEPT", near(pclose, CLOSE_RED))
        m = len(b.serial())
        b.click(wx + ww - 17, wy + 12)                  # close box centre (same hit spot as before)
        check("CLOSE_WORKS", b.wait_for("[WM] close settings", 15, m))
        check("NO_TRIPLE", "triple" not in b.serial().lower())
    finally:
        b.stop()
    print(f"O53 RESULT: {sum(checks)}/{len(checks)} PASS")
    return 0 if all(checks) else 1


if __name__ == "__main__":
    sys.exit(main())
