#!/usr/bin/env python3
"""QEMU O21 acceptance: paged Settings center.
Sidebar pages (Appearance / Display / Network / About) switch with
serial logs; the Display page's background swatch recolors the
Terminal window body at once; after a power cycle both the new
background and a theme change persist from /SYS.CFG."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o21-", dir="/tmp")
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                       "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
LOG = f"{TMP}/serial.log"
checks = []


def check(name, ok):
    checks.append(ok)
    print(f"{name}: {ok}", flush=True)


def pixel(path, x, y):
    with open(path, "rb") as fh:
        data = fh.read()
    parts = data.split(b"\n", 3)
    w = int(parts[1].split()[0])
    pix = parts[3]
    o = (y * w + x) * 3
    return (pix[o], pix[o + 1], pix[o + 2])


def region(path, x0, y0, x1, y1):
    with open(path, "rb") as fh:
        data = fh.read()
    parts = data.split(b"\n", 3)
    w = int(parts[1].split()[0])
    pix = parts[3]
    out = bytearray()
    for y in range(y0, y1):
        o = (y * w + x0) * 3
        out += pix[o:o + (x1 - x0) * 3]
    return bytes(out)


class Boot:
    def __init__(self, tag):
        self.tag = tag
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
            "-device", "nvme,drive=d1,serial=LONGOSO21",
            "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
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

    def wait_for(self, needle, timeout, since=0):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if needle in self.serial()[since:]:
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
            elif ch.isupper(): self.key("shift-" + ch.lower())
            else: self.key(ch)

    def move_to(self, tx, ty):
        while self.pos != [tx, ty]:
            dx = tx - self.pos[0]; dy = ty - self.pos[1]
            dist = abs(dx) + abs(dy)
            if dist <= 500:
                sx, sy = tx, ty
            else:
                f = 500.0 / dist
                sx = self.pos[0] + int(dx * f); sy = self.pos[1] + int(dy * f)
            self.cmd(f"mouse_move {sx - self.pos[0]} {sy - self.pos[1]}", 0.35)
            self.pos = [sx, sy]
            time.sleep(2.2)

    def click(self, tx, ty):
        self.move_to(tx, ty)
        self.cmd("mouse_button 1", 0.25)
        time.sleep(0.4)
        self.cmd("mouse_button 0", 0.25)
        time.sleep(0.4)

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


def main():
    gold_title = None
    b = Boot("1")
    try:
        check("BOOT1_READY", b.wait_for("[NVMe STORAGE] READY", 180))  # the [SCHED] line races shell-thread serial writes and drops intermittently
        time.sleep(2)
        b.click(300, 600)                        # O22: dismiss the lock screen (focus terminal)
        time.sleep(1)
        d = b.shot("base")
        term_bg_before = pixel(d, 100, 500)      # Terminal window body = console bg
        m = len(b.serial())
        b.type_text("gui settings\n")
        check("SETTINGS_OPEN", b.wait_for("[WM] open settings", 15, m))
        time.sleep(1)
        d = b.shot("appearance")
        check("SIDEBAR_INK", pixel(d, 500, 243) != pixel(d, 640, 60))
        m = len(b.serial())
        b.click(528, 265)                        # Display page (O26 sidebar)
        check("PAGE_DISPLAY", b.wait_for("[WM] settings page 1", 15, m))
        time.sleep(1)
        m = len(b.serial())
        b.click(728, 331)                        # background swatch 2 (warm gray)
        check("BG_SET", b.wait_for("[WM] bg set", 15, m))
        time.sleep(1)
        d = b.shot("bg")
        check("BG_APPLIED", pixel(d, 100, 500) != term_bg_before)
        net_shot = None
        m = len(b.serial())
        b.click(528, 294)                        # Network page (O26 sidebar)
        check("PAGE_NETWORK", b.wait_for("[WM] settings page 2", 15, m))
        time.sleep(1)
        net_shot = b.shot("network")
        m = len(b.serial())
        b.click(528, 555)                        # About page (O28 sidebar)
        check("PAGE_ABOUT", b.wait_for("[WM] settings page 11", 15, m))
        time.sleep(1)
        d = b.shot("about")
        check("PAGES_DIFFER", region(d, 600, 220, 900, 460) != region(net_shot, 600, 220, 900, 460))
        m = len(b.serial())
        b.click(528, 236)                        # back to Appearance (O26 sidebar)
        check("PAGE_BACK", b.wait_for("[WM] settings page 0", 15, m))
        time.sleep(1)
        m = len(b.serial())
        b.click(672, 267)                        # gold theme swatch
        check("THEME_SET", b.wait_for("[WM] theme set", 15, m))
        time.sleep(1)
        d = b.shot("gold")
        gold_title = pixel(d, 600, 196)
        b.type_text("poweroff\n")
        check("POWEROFF", b.wait_for("[POWER] poweroff via ACPI S5", 30))
        time.sleep(3)
    finally:
        b.stop()
    b = Boot("2")
    try:
        check("BOOT2_READY", b.wait_for("[NVMe STORAGE] READY", 180))
        time.sleep(2)
        b.click(300, 600)                        # O22: dismiss the lock screen
        time.sleep(1)
        d = b.shot("base")
        check("BG_PERSISTED", pixel(d, 100, 500) != term_bg_before)
        m = len(b.serial())
        b.type_text("gui settings\n")
        check("SETTINGS_OPEN2", b.wait_for("[WM] open settings", 15, m))
        time.sleep(1)
        d = b.shot("again")
        check("THEME_PERSISTED", pixel(d, 600, 196) == gold_title)
        print(f"artifacts: {TMP}")
    finally:
        b.stop()
    ok = all(checks)
    print(f"QEMU O21 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
