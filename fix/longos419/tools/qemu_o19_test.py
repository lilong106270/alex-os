#!/usr/bin/env python3
"""QEMU O19 acceptance: the user tty is a real Terminal window.
Open at boot where the old fixed panel lived; ush runs inside it.
Drag by the title bar, maximize/restore, taskbar minimize/reopen,
close (session persists: output buffers in the grid) and reopen
from the launcher, then exit back to the kernel shell."""
import os, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
TMP = tempfile.mkdtemp(prefix="longos419-o19-", dir="/tmp")
subprocess.check_call(["python3", os.path.join(HERE, "make_uefi_disk.py"),
                       "--efi", os.path.join(ROOT, "build", "BOOTX64.EFI"),
                       "--out", f"{TMP}/boot.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["python3", os.path.join(HERE, "make_nvme_test_disk.py"),
                       "--out", f"{TMP}/nvme-data.raw"], stdout=subprocess.DEVNULL)
subprocess.check_call(["cp", "/usr/share/OVMF/OVMF_VARS_4M.fd", f"{TMP}/vars.fd"])
LOG = f"{TMP}/serial.log"
SOCK = f"{TMP}/mon.sock"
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
        # PS/2 movement packets drain slowly through the guest's poll
        # loop; one giant mouse_move can still be in flight seconds
        # later (measured: 1108 px not done after 8 s). Walk in
        # <=500 px segments and let each settle.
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
    if ch.isupper(): return "shift-" + ch.lower()
    return ch


def main():
    p = subprocess.Popen(["qemu-system-x86_64", "-machine", "q35,accel=tcg",
        "-cpu", "qemu64", "-m", "512",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd",
        "-drive", f"if=pflash,format=raw,file={TMP}/vars.fd",
        "-drive", f"if=ide,index=0,media=disk,format=raw,file={TMP}/boot.raw",
        "-drive", f"if=none,id=d1,format=raw,file={TMP}/nvme-data.raw",
        "-device", "nvme,drive=d1,serial=LONGOSO19",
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
        check("BOOT_READY", wait_for("[SCHED] preemptive", 180))
        time.sleep(2)
        mon.click(600, 500)                      # O22: dismiss the lock screen first
        time.sleep(1)
        d = shot("boot")
        bg = pixel(d, 900, 200)
        check("TERM_WIN_AT_BOOT", pixel(d, 600, 378) != bg)
        type_text("ush\n")
        check("USH_RUNNING", wait_for("ush: ring-3 shell", 30))
        time.sleep(1)
        m = len(serial())
        type_text("echo termok\n")
        check("TERM_ECHO", wait_for("termok", 20, m))
        m = len(serial())
        mon.click(600, 560)                      # inside the terminal content
        check("TERM_FOCUS", wait_for("[WM] focus term", 15, m))
        # drag by the title bar: (300,380) -> (+80,+50); x clamps to 28.
        # (Dragging up would slide the title buttons under the desktop
        # icon column, whose hit-test runs before windows.)
        mon.move_to(300, 380)
        mon.cmd("mouse_button 1", 0.3)
        time.sleep(0.8)
        mon.move_to(380, 430)
        time.sleep(0.8)
        m = len(serial())
        mon.cmd("mouse_button 0", 0.3)
        check("TERM_DRAG", wait_for("[WM] drag term", 15, m))
        time.sleep(1)
        d = shot("dragged")
        check("TERM_MOVED", pixel(d, 680, 428) != bg and pixel(d, 600, 378) == bg)
        # maximize, then restore (window now at (28,418), 1252x348)
        m = len(serial())
        mon.click(1211, 430)                     # maximize box
        check("TERM_MAX", wait_for("[WM] maximize", 15, m))
        time.sleep(1)
        d = shot("maxed")
        check("TERM_MAXED_INK", pixel(d, 640, 34) != bg)
        m = len(serial())
        mon.click(1207, 40)                      # maximize box while maxed
        check("TERM_RESTORE", wait_for("[WM] restore", 15, m))
        time.sleep(1)
        # taskbar toggle: minimize, then reopen
        m = len(serial())
        mon.click(155, 785)
        check("TERM_MIN", wait_for("[WM] minimize term", 15, m))
        time.sleep(1)
        d = shot("min")
        check("TERM_MIN_INK", pixel(d, 680, 428) == bg)
        m = len(serial())
        mon.click(155, 785)
        check("TERM_REOPEN", wait_for("[WM] open term", 15, m))
        time.sleep(1)
        # close the window; the ush session must persist
        m = len(serial())
        mon.click(1263, 430)                     # close box
        check("TERM_CLOSE", wait_for("[WM] close term", 15, m))
        time.sleep(1)
        mon.click(48, 785)                       # launcher
        time.sleep(1)
        m = len(serial())
        mon.click(84, 539)                       # Terminal tile
        check("TERM_LAUNCHER_REOPEN", wait_for("[WM] open term", 15, m))
        time.sleep(1)
        m = len(serial())
        type_text("echo persist\n")
        check("TERM_PERSIST", wait_for("persist", 20, m))
        type_text("exit\n")
        time.sleep(2)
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
    print(f"QEMU O19 TEST: {'PASS' if ok else 'FAIL'} ({sum(checks)}/{len(checks)} checks)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
