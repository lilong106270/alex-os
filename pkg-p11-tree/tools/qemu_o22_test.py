#!/usr/bin/env python3
"""QEMU O22 acceptance: lock screen + notification tray.
Boot lands on the lock cover (taskbar clock stays alive); the
first keystrokes both unlock and still reach the kernel shell.
`notify` posts a toast + tray badge; clicking the toast dismisses
it, clicking the tray clears, and a third toast expires on its
own. The launcher's new Lock button re-locks; a click unlocks."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o22-", dir="/tmp")
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                       "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
LOG = f"{TMP}/serial.log"
SOCK = f"{TMP}/mon.sock"
checks = []
LOCK_FILL = (0x0a, 0x10, 0x18)
PANEL = (0x18, 0x24, 0x2e)
ACCENT = (0x00, 0xc8, 0xc8)
BAR_FILL = (0x14, 0x1f, 0x28)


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


class Mon:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.connect(path)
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

    def key(self, k, hold=200):
        self.cmd(f"sendkey {k} {hold}", 0.1)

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


def key_of(ch):
    if ch == "\n": return "ret"
    if ch == " ": return "spc"
    if ch == "/": return "slash"
    if ch == ".": return "dot"
    if ch == "-": return "minus"
    if ch.isupper(): return "shift-" + ch.lower()
    return ch


def main():
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-cpu", "qemu64", "-m", "512",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
        "-device", "nvme,drive=d1,serial=LONGOSO22",
        "-device", "rtl8139,netdev=n0", "-netdev", "user,id=n0",
        "-display", "none", "-vga", "std", "-serial", f"file:{LOG}",
        "-monitor", f"unix:{SOCK},server=on,wait=off", "-no-reboot"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    mon = Mon(SOCK)

    def type_text(text):
        for ch in text:
            mon.key(key_of(ch))

    def shot(name):
        mon.cmd(f"screendump {TMP}/{name}.ppm", 1.2)
        return f"{TMP}/{name}.ppm"

    try:
        check("BOOT_READY", wait_for("[NVMe STORAGE] READY", 180))
        time.sleep(3)
        d = shot("lock")
        check("LOCK_INK", pixel(d, 300, 300) == LOCK_FILL)
        check("TASKBAR_ALIVE", pixel(d, 1000, 785) == BAR_FILL)
        m = len(serial())
        type_text("gui files\n")                 # first keys unlock AND deliver
        check("UNLOCK_BY_KEY", wait_for("[WM] unlock", 15, m))
        check("KEYS_DELIVERED", wait_for("[WM] open files", 15, m))
        time.sleep(1)
        mon.move_to(1000, 200)                   # park near the toast zone first
        m = len(serial())
        type_text("notify TEST-MSG-1\n")
        check("NOTIFY_LOG", wait_for("[WM] notify TEST-MSG-1", 15, m))
        m = len(serial())
        mon.click(1100, 56)                      # dismiss it inside its 8 s life
        check("TOAST_DISMISS", wait_for("[WM] notify dismiss", 15, m))
        m = len(serial())
        type_text("notify SECOND\n")
        check("NOTIFY2", wait_for("[WM] notify SECOND", 15, m))
        time.sleep(1)
        d = shot("toast")
        check("TOAST_INK", pixel(d, 1050, 74) == PANEL)
        check("BADGE_INK", pixel(d, 1084, 790) == ACCENT)
        m = len(serial())
        mon.click(1050, 785)                     # tray zone clears all
        check("TRAY_CLEAR", wait_for("[WM] notify clear", 15, m))
        time.sleep(1)
        d = shot("cleared")
        check("BADGE_GONE", pixel(d, 1084, 790) == BAR_FILL)
        m = len(serial())
        type_text("notify THIRD\n")
        check("NOTIFY3", wait_for("[WM] notify THIRD", 15, m))
        t0 = time.time()                         # toast expires by itself (~8 guest s)
        expired = False
        while time.time() - t0 < 90:
            time.sleep(4)
            d = shot("exp")
            if pixel(d, 1050, 74) != PANEL:
                expired = True
                break
        check("TOAST_EXPIRED", expired)
        mon.click(48, 785)                       # launcher
        time.sleep(1)
        m = len(serial())
        mon.click(239, 736)                      # Lock button (middle of three)
        check("RELOCK", wait_for("[WM] lock", 15, m))
        time.sleep(1)
        d = shot("lock2")
        check("LOCK2_INK", pixel(d, 300, 300) == LOCK_FILL)
        m = len(serial())
        mon.click(640, 300)                      # click unlocks (falls into Files)
        check("UNLOCK_BY_CLICK", wait_for("[WM] unlock", 15, m))
        time.sleep(1)
        mon.click(300, 100)                      # kernel focus for the shell
        time.sleep(1)
        m = len(serial())
        type_text("storagetest\n")
        check("STORAGE_PASS", wait_for("[NVMe STORAGE TEST] PASS", 60, m))
        print(f"artifacts: {TMP}")
    finally:
        p.terminate()
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill()
    ok = all(checks)
    print(f"QEMU O22 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
