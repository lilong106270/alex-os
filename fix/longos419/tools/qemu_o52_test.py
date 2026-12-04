#!/usr/bin/env python3
"""QEMU O52 acceptance: Geph system integration (the phase after the
O51 connect probe). The NVMe data disk carries GEPH.BIN (official
geph4-client v4.99.32, musl static PIE) and an empty /CACHE.

Phase 1 drives the real UI: Settings -> Network, the Credentials
form (two prompt steps) writes /GEPH.CFG with probe/probe, the Geph
toggle spawns the client through the supervisor, the supervisor's
own "[GEPH] socks5 up" marker must follow the client's listener,
the tray dot must turn green, and toggling off must terminate the
process group ("[GEPH] exited code=").

Phase 2 reboots on the same disks: the credentials must have
persisted, so the toggle alone starts Geph again.
"""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o52-", dir=os.environ.get("LONGOS_QEMU_LOG_DIR", "/tmp"))
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_geph_disk.py"),
                       "--bin", os.path.expanduser("~/workspace/geph-build/geph-stripped"),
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
            "-device", "nvme,drive=d1,serial=LONGOSO52",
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


def main():
    b = Boot("1")
    try:
        check("BOOT_READY", b.wait_for("[NVMe STORAGE] READY", 180))
        time.sleep(2)
        m = len(b.serial())
        b.type_text("gui settings\n")
        check("SETTINGS_OPEN", b.wait_for("[WM] open settings", 15, m) or b.wait_for("[WM] focus settings", 5, m))
        time.sleep(1)
        b.click(528, 294)      # sidebar item 2: Network
        check("NET_PAGE", b.wait_for("settings page 2", 10, m))
        time.sleep(1)
        b.click(679, 525)      # Credentials button
        check("GEPH_PROMPT", b.wait_for("[WM] geph prompt", 10, m))
        time.sleep(1)
        b.type_text("probe\n")
        check("GEPH_STEP", b.wait_for("[WM] geph step", 10, m))
        time.sleep(1)
        b.type_text("probe\n")
        check("GEPH_CREDS_SET", b.wait_for("[WM] geph creds set", 10, m))
        check("GEPH_CFG_SAVED", b.wait_for("[GEPH] config saved", 10, m))
        time.sleep(1)
        m = len(b.serial())
        b.click(700, 469)      # Geph toggle row
        check("GEPH_START", b.wait_for("[GEPH] start", 90, m))
        check("CONNECT_MODE", b.wait_for("connect mode starting", 120, m))
        check("DATABASE", b.wait_for("INITIALIZING DATABASE", 60, m))
        check("SOCKS5_UP", b.wait_for("[GEPH] socks5 up", 90, m))
        time.sleep(2)
        img = read_ppm(b.shot("tray"))
        w, h, _ = img
        r, g, bl = pixel(img, w - 346 + 5, h - 30 + 15)   # tray Geph dot centre
        check("TRAY_GREEN", abs(r - 0) <= 30 and abs(g - 200) <= 35 and abs(bl - 83) <= 35)
        m = len(b.serial())
        b.click(700, 469)      # toggle off
        check("GEPH_STOP_REQ", b.wait_for("[GEPH] stop requested", 20, m))
        check("GEPH_EXITED", b.wait_for("[GEPH] exited code=", 60, m))
        check("NO_TRIPLE", "triple" not in b.serial().lower())
        with open(f"{TMP}/serial-phase1.log", "w") as fh:
            fh.write(b.serial())
    finally:
        b.stop()
    # second boot on the same disks: credentials persisted -> one click starts Geph
    b = Boot("2")
    try:
        check("BOOT2_READY", b.wait_for("[NVMe STORAGE] READY", 180))
        time.sleep(2)
        m = len(b.serial())
        b.type_text("gui settings\n")
        check("SETTINGS2_OPEN", b.wait_for("[WM] open settings", 15, m) or b.wait_for("[WM] focus settings", 5, m))
        time.sleep(1)
        b.click(528, 294)
        check("NET_PAGE2", b.wait_for("settings page 2", 10, m))
        time.sleep(1)
        m = len(b.serial())
        b.click(700, 469)
        check("GEPH2_START", b.wait_for("[GEPH] start", 90, m))
        check("SOCKS5_UP2", b.wait_for("[GEPH] socks5 up", 120, m))
    finally:
        b.stop()
    bad = checks.count(False)
    print(f"QEMU O52 TEST: {'PASS' if bad == 0 else 'FAIL'} ({len(checks) - bad}/{len(checks)} checks)")
    print(f"artifacts: {TMP}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
