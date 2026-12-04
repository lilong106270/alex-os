#!/usr/bin/env python3
"""QEMU O13 stage-D acceptance: Settings window, themes, persistence.
Boot 1 (fresh data disk): open Settings, click the gold swatch (the
active window title must turn gold-theme), toggle seconds off (the
taskbar clock shrinks), power off cleanly. Boot 2 (same disk): open
Settings again - the gold title and the seconds-off clock must both
have survived via /SYS.CFG."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o13d-", dir="/tmp")
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                       "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
checks = []


def check(name, ok):
    checks.append(ok)
    print(f"{name}: {ok}", flush=True)


class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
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
        try:
            self.drain()
        except OSError:
            pass

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.1)


def read_ppm(path):
    with open(path, "rb") as fh:
        data = fh.read()
    parts = data.split(b"\n", 3)
    w, h = (int(v) for v in parts[1].split())
    return w, h, parts[3]


def px(img, w, x, y):
    o = (y * w + x) * 3
    return tuple(img[o:o + 3])


def clock_lit(img, w):
    bg = px(img, w, 1150, 799)
    n = 0
    for y in range(772, 799):
        for x in range(1112, 1273):
            if px(img, w, x, y) != bg:
                n += 1
    return n


def key_of(ch):
    if ch == "\n": return "ret"
    if ch == " ": return "spc"
    if ch == "/": return "slash"
    if ch == ".": return "dot"
    if ch.isupper(): return "shift-" + ch.lower()
    return ch


class Boot:
    def __init__(self, tag):
        self.log = f"{TMP}/serial-{tag}.log"
        self.sock = f"{TMP}/mon-{tag}.sock"
        self.p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
            "-cpu", "qemu64", "-m", "512",
            "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
            "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
            "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
            "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
            "-device", "nvme,drive=d1,serial=LONGOSO13D",
            "-display", "none", "-vga", "std", "-serial", f"file:{self.log}",
            "-monitor", f"unix:{self.sock},server=on,wait=off", "-no-reboot"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(1)
        self.mon = Mon(self.sock)
        self.pos = [640, 400]

    def serial(self):
        try:
            with open(self.log, "rb") as fh:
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

    def type_text(self, text):
        for ch in text:
            self.mon.key(key_of(ch))

    def click(self, x, y):
        self.mon.cmd(f"mouse_move {x - self.pos[0]} {y - self.pos[1]}", 0.35)
        self.pos = [x, y]
        self.mon.cmd("mouse_button 1", 0.3)
        self.mon.cmd("mouse_button 0", 0.5)

    def shot(self, name):
        path = f"{TMP}/{name}.ppm"
        self.mon.cmd(f"screendump {path}", 1.2)
        return read_ppm(path)

    def stop(self):
        self.p.terminate()
        try:
            self.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.p.kill()


GOLD_TITLE = (0x6e, 0x54, 0x10)


def main():
    b = Boot("1")
    try:
        check("BOOT1_READY", b.wait_for("[SCHED] preemptive", 180))
        time.sleep(2)
        m = len(b.serial())
        b.type_text("gui settings\n")
        check("SETTINGS_OPEN", b.wait_for("[WM] open settings", 15, m))
        time.sleep(1)
        w, h, img = b.shot("b1-before")
        lit_full = clock_lit(img, w)
        m = len(b.serial())
        b.click(672, 267)                   # gold swatch (O21 paged Settings at 470,190, content x+124)
        check("THEME_SET", b.wait_for("[WM] theme set", 10, m))
        time.sleep(1)
        w, h, img = b.shot("b1-gold")
        check("TITLE_GOLD", px(img, w, 600, 196) == GOLD_TITLE)
        m = len(b.serial())
        b.click(601, 347)                   # seconds checkbox (O21 layout)
        check("SECONDS_OFF", b.wait_for("[WM] clock seconds", 10, m))
        time.sleep(1.5)
        w, h, img = b.shot("b1-nosec")
        lit_short = clock_lit(img, w)
        check("CLOCK_SHRANK", lit_full - lit_short >= 200)
        b.type_text("poweroff\n")
        check("POWEROFF", b.wait_for("[POWER] poweroff via ACPI S5", 20))
        time.sleep(3)
    finally:
        b.stop()
    b = Boot("2")
    try:
        check("BOOT2_READY", b.wait_for("[SCHED] preemptive", 180))
        time.sleep(2)
        m = len(b.serial())
        b.type_text("gui settings\n")
        check("SETTINGS_OPEN2", b.wait_for("[WM] open settings", 15, m))
        time.sleep(1.5)
        w, h, img = b.shot("b2")
        check("THEME_PERSISTED", px(img, w, 600, 196) == GOLD_TITLE)
        check("SECONDS_PERSISTED", clock_lit(img, w) <= lit_short + 60)
        print(f"artifacts: {TMP}")
    finally:
        b.stop()
    ok = all(checks)
    print(f"QEMU O13D TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
